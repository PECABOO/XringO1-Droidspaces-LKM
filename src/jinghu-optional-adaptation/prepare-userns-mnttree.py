#!/usr/bin/env python3
"""Native real mount topology fixture; no installation in a task."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / 'userns-mntlife'
out = root / 'userns-mnttree'
cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('--native-snapshot', type=Path,
                 help='Use the already recorded exact native snapshot for offline regeneration.')
args = cli.parse_args()


def native_file(name):
    if args.native_snapshot:
        return args.native_snapshot / name.replace('/', '-')
    ksrc = os.environ.get("DS_KERNEL_SRC") or (
        os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
    )
    if not ksrc:
        raise SystemExit("Set DS_KERNEL_SRC / DS_KERNEL_TREE or pass --native-snapshot.")
    return Path(ksrc) / name


if args.native_snapshot:
    recorded = json.loads((out / 'mnttree-origin.json').read_text())['native_source_sha256']
    for name, expected in recorded.items():
        if hashlib.sha256(native_file(name).read_bytes()).hexdigest() != expected:
            raise SystemExit('native snapshot hash changed: ' + name)
native_path = native_file('fs/namespace.c')
native = native_path.read_text()


def once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit('unexpected source anchor: ' + old[:120])
    return text.replace(old, new, 1)


def function(signature):
    if native.count(signature) != 1:
        raise SystemExit('native signature changed: ' + signature)
    start = native.index(signature)
    return native[start:native.index('\n}', start) + 2]


shutil.copytree(source, out, dirs_exist_ok=True)
signatures = (
    'static void mnt_ns_release(struct mnt_namespace *ns)\n{',
    'static void mnt_ns_release_rcu(struct rcu_head *rcu)\n{',
    'static void mnt_ns_tree_remove(struct mnt_namespace *ns)\n{',
    'static struct mnt_namespace *lookup_mnt_ns(u64 mnt_ns_id)\n{',
    'static void namespace_unlock(void)\n{',
    'static inline struct mount *node_to_mount(struct rb_node *node)\n{',
    'static void mnt_add_to_ns(struct mnt_namespace *ns, struct mount *mnt)\n{',
    'static struct mount *next_mnt(struct mount *p, struct mount *root)\n{',
    'static struct mount *skip_mnt_tree(struct mount *p)\n{',
    'static void lock_mnt_tree(struct mount *mnt)\n{',
    'static struct ucounts *inc_mnt_namespaces(struct user_namespace *ns)\n{',
    'static void dec_mnt_namespaces(struct ucounts *ucounts)\n{',
    'static void free_mnt_ns(struct mnt_namespace *ns)\n{',
    'static struct mnt_namespace *alloc_mnt_ns(struct user_namespace *user_ns, bool anon)\n{',
    'struct mnt_namespace *copy_mnt_ns(u64 flags, struct mnt_namespace *ns,\n\t\tstruct user_namespace *user_ns, struct fs_struct *new_fs)\n{',
    'void put_mnt_ns(struct mnt_namespace *ns)\n{',
)
functions = [function(sig) for sig in signatures]
body = '\n\n'.join(functions)
# Only fixture objects use our ops. Never decrement this counter for a native
# object whose final passive reference happens to be dropped by a query.
body = once(body, '\t\tkfree(ns);',
            '\t\tif (ns->ns.ops == &ds_mtt_operations) atomic_dec(&tree_objects);\n\t\tkfree(ns);')
body = once(body, '\tnew_ns->ucounts = ucounts;\n\treturn new_ns;',
            '\tnew_ns->ucounts = ucounts;\n\tnew_ns->ns.ops = &ds_mtt_operations;\n'
            '\tatomic_inc(&tree_objects);\n\treturn new_ns;')
# Deterministic post-copy error: the whole newly allocated topology is rolled
# back through the same host umount/unmounted/namespace_unlock domain. This is
# not claimed as allocation-failure coverage inside native copy_tree.
body = once(body, '\tif (IS_ERR(new)) {\n\t\temptied_ns = new_ns;',
            '\tif (!IS_ERR(new) && ds_mtt_fail_after_copy()) {\n'
            '\t\tguard(mount_writer)();\n\t\tumount_tree(new, UMOUNT_SYNC);\n'
            '\t\tnew = ERR_PTR(-ENOMEM);\n\t}\n'
            '\tif (IS_ERR(new)) {\n\t\temptied_ns = new_ns;')
names = ('mnt_ns_release_rcu', 'mnt_ns_tree_remove', 'mnt_ns_release',
         'lookup_mnt_ns', 'namespace_unlock', 'mnt_add_to_ns', 'next_mnt',
         'skip_mnt_tree', 'lock_mnt_tree', 'inc_mnt_namespaces', 'dec_mnt_namespaces',
         'free_mnt_ns', 'alloc_mnt_ns', 'copy_mnt_ns', 'put_mnt_ns')
for name in names:
    body = re.sub(r'\b' + name + r'\b', 'ds_mtt_' + name, body)
body = once(body, 'static void ds_mtt_namespace_unlock(void)\n{',
            'static noinline void ds_mtt_namespace_unlock(void)\n{')
# Keep implementation-private helpers local; expose only fixture entry points.
for name in ('copy_mnt_ns', 'put_mnt_ns'):
    assert f'ds_mtt_{name}(' in body

includes = '''// SPDX-License-Identifier: GPL-2.0-only
/* Generated from the exact prepared tree. All real topology mutations use
 * HOST locks, lists and native copy_tree/umount_tree. No private mount domain. */
#include <linux/syscalls.h>
#include <linux/cred.h>
#include <linux/fs_struct.h>
#include <linux/fsnotify.h>
#include <linux/file.h>
#include <linux/namei.h>
#include <linux/mnt_idmapping.h>
#include <linux/nstree.h>
#include <linux/nsfs.h>
#include <linux/proc_fs.h>
#include <linux/proc_ns.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include <uapi/linux/mount.h>
#include "fs/pnode.h"
#include "fs/internal.h"
#include "mnttree.h"
extern struct rw_semaphore namespace_sem;
extern struct hlist_head unmounted;
extern struct list_head ex_mountpoints;
extern struct mnt_namespace *emptied_ns;
extern void notify_mnt_list(void);
enum umount_tree_flags { UMOUNT_SYNC = 1, UMOUNT_PROPAGATE = 2, UMOUNT_CONNECTED = 4 };
extern void umount_tree(struct mount *, enum umount_tree_flags);
static atomic_t tree_objects = ATOMIC_INIT(0);
int ds_mtt_live(void) { return atomic_read(&tree_objects); }
static void ds_mtt_free_mnt_ns(struct mnt_namespace *);
static bool need_notify_mnt_list(void) { return !list_empty(&notify_list); }
static inline void namespace_lock(void) { down_write(&namespace_sem); }
static void ds_mtt_namespace_unlock(void);
DEFINE_LOCK_GUARD_0(namespace_excl, namespace_lock(), ds_mtt_namespace_unlock())
DEFINE_LOCK_GUARD_0(namespace_shared, down_read(&namespace_sem), up_read(&namespace_sem))
DEFINE_FREE(mntput, struct vfsmount *, if (!IS_ERR(_T)) mntput(_T))
'''
query_start = native.index('struct kstatmount {')
query_syscalls = native[query_start:native.index('\nstruct mnt_namespace init_mnt_ns = {', query_start)]
# Device kallsyms confirms native query helpers are inlined and have no symbol.
# Compile the complete exact query implementation, including all __free exits.
query_helpers = '\n\n'.join(function(sig) for sig in (
    'static struct mount *mnt_find_id_at(struct mnt_namespace *ns, u64 mnt_id)\n{',
    'static struct mount *mnt_find_id_at_reverse(struct mnt_namespace *ns, u64 mnt_id)\n{',
    'static struct vfsmount *lookup_mnt_in_ns(u64 id, struct mnt_namespace *ns)\n{',
))
for name in ('lookup_mnt_ns', 'mnt_ns_release'):
    query_syscalls = re.sub(r'\b' + name + r'\b', 'ds_mtt_' + name, query_syscalls)
query_syscalls = query_syscalls.replace('SYSCALL_DEFINE4(statmount,', 'SYSCALL_DEFINE4(ds_mtt_statmount,')
query_syscalls = query_syscalls.replace('SYSCALL_DEFINE4(listmount,', 'SYSCALL_DEFINE4(ds_mtt_listmount,')
query_syscalls = once(query_syscalls, '\tif (kreq.mnt_ns_id && (ns != current->nsproxy->mnt_ns)',
                      '\tds_mtt_query_pause(ns, 1);\n\tif (kreq.mnt_ns_id && (ns != current->nsproxy->mnt_ns)')
query_syscalls = once(query_syscalls, '\tif (kreq.mnt_ns_id && (kls.ns != current->nsproxy->mnt_ns)',
                      '\tds_mtt_query_pause(kls.ns, 2);\n\tif (kreq.mnt_ns_id && (kls.ns != current->nsproxy->mnt_ns)')
query_preamble = '''
#define MNT_UNIQUE_ID_OFFSET (1ULL << 31)
'''
(out / 'mnttree.c').write_text(includes + '\n' + body + '\n' + query_preamble + '\n' + query_helpers +
    '\nDEFINE_FREE(ds_mtt_mnt_ns_release, struct mnt_namespace *, if (!IS_ERR(_T)) ds_mtt_mnt_ns_release(_T))\n' +
    '\n' + query_syscalls + '\n' + '''
void ds_mtt_passive_put(struct mnt_namespace *ns) { ds_mtt_mnt_ns_release(ns); }
''')
for name in ('mnttree.h', 'mnttree-uapi.h', 'mnttree-fixture.c'):
    shutil.copyfile(root / 'vm' / name, out / name)
main = (source / 'main.c').read_text()
main = once(main, '#include "mntlife.h"', '#include "mntlife.h"\n#include "mnttree.h"')
main = once(main, 'static unsigned int initial_userns_refs;', '''static unsigned int initial_userns_refs;
static struct hk_redir statmount_hook, listmount_hook;
extern long __arm64_sys_ds_mtt_statmount(const struct pt_regs *);
extern long __arm64_sys_ds_mtt_listmount(const struct pt_regs *);''')
main = once(main, '    if (!resolve("legacy_init_fs_context")', '''    if (!ds_mtt_symbols_ready()) return -ENOENT;
    if (!resolve("legacy_init_fs_context")''')
main = once(main, '    ret = install(&ns_ioctl_hook,', '''    ret = install(&statmount_hook, "__arm64_sys_statmount", (unsigned long)__arm64_sys_ds_mtt_statmount);
    if (!ret) ret = install(&listmount_hook, "__arm64_sys_listmount", (unsigned long)__arm64_sys_ds_mtt_listmount);
    if (ret) { pr_err("userns-mnttree: query activation failed %d\\n", ret); return 0; }
    ret = install(&ns_ioctl_hook,''')
main = once(main, '        ready = true;', '        ret = ds_mtt_fixture_init();\n        if (ret) return 0;\n        ready = true;')
main = main.replace('stage=empty-mount-lifetime', 'stage=real-mount-topology-fixture')
main = main.replace('USERNS_MNTLIFE_ACTIVE: VM-only empty mount namespace lifetimes; topology/tasks blocked',
                    'USERNS_MNTTREE_ACTIVE: VM-only real topology fixture; task installation/mutation blocked')
main = main.replace('VM-only 6.18 empty mount namespace lifetimes; no task or topology installation',
                    'VM-only 6.18 real mount topology fixture; no task installation')
(out / 'main.c').write_text(main)
make = (source / 'Makefile').read_text().replace('ds_userns_mntlife_test', 'ds_userns_mnttree_test')
make = once(make, 'mntlife-debug.o', 'mntlife-debug.o mnttree.o mnttree-fixture.o')
(out / 'Makefile').write_text(make)
evidence = root / 'artifacts/userns-mnttree-native'
evidence.mkdir(exist_ok=True)
native_hashes = {}
for path in ('fs/namespace.c', 'fs/mount.h', 'fs/pnode.h', 'kernel/nsproxy.c'):
    data = native_file(path).read_bytes()
    (evidence / path.replace('/', '-')).write_bytes(data)
    native_hashes[path] = hashlib.sha256(data).hexdigest()
(out / 'mnttree-origin.json').write_text(json.dumps({
    'native_source_sha256': native_hashes, 'functions': names,
    'vm_only': True, 'task_installation': False, 'syscall_gates_retained': True,
    'shared_host_state': ['namespace_sem', 'unmounted', 'ex_mountpoints', 'emptied_ns', 'notify_list', 'mount_lock'],
    'transformations': ['private function prefixes and fixture counters',
        'fixture-specific namespace ops reject setns and release via native USER_NS-aware put',
        'explicit post-copy failure injection before tree publication',
        'native statmount/listmount syscall bodies and complete passive cleanup compiled with USER_NS',
        'entire native query implementation rebuilt because native helpers are inlined; current/ID/FD selectors retained'],
    'not_covered': ['task/nsproxy installation', 'native allocation failure inside copy_tree',
                    'anonymous detach/attach/fsmount ownership', 'superblock/VFS identity conversions'],
}, indent=2) + '\n')
print('Prepared real topology fixture with shared HOST mount state; task installation remains blocked')
