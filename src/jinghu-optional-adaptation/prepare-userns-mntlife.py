#!/usr/bin/env python3
"""Prepare native empty mount-namespace lifetimes; no task/topology installation."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)
source = root / 'userns-nsfs'
out = root / 'userns-mntlife'


def once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit('unexpected source anchor: ' + old[:100])
    return text.replace(old, new, 1)


native_path = kernel / 'fs/namespace.c'
native = native_path.read_text()
signatures = (
    'static void mnt_ns_release(struct mnt_namespace *ns)\n{',
    'static void mnt_ns_release_rcu(struct rcu_head *rcu)\n{',
    'static void mnt_ns_tree_remove(struct mnt_namespace *ns)\n{',
    'static struct ucounts *inc_mnt_namespaces(struct user_namespace *ns)\n{',
    'static void dec_mnt_namespaces(struct ucounts *ucounts)\n{',
    'static void free_mnt_ns(struct mnt_namespace *ns)\n{',
    'static struct mnt_namespace *alloc_mnt_ns(struct user_namespace *user_ns, bool anon)\n{',
)
functions = []
for sig in signatures:
    if native.count(sig) != 1:
        raise SystemExit('native mount lifetime changed: ' + sig)
    start = native.index(sig)
    functions.append(native[start:native.index('\n}', start) + 2])
body = '\n\n'.join(functions) + '\n'
body = once(body, '\t\tkfree(ns);', '\t\tatomic_dec(&mount_objects);\n\t\tkfree(ns);')
body = once(body, '\treturn new_ns;', '\tatomic_inc(&mount_objects);\n\treturn new_ns;')
names = ('mnt_ns_release_rcu', 'mnt_ns_tree_remove', 'mnt_ns_release',
         'inc_mnt_namespaces', 'dec_mnt_namespaces', 'free_mnt_ns', 'alloc_mnt_ns')
for name in names:
    body = re.sub(r'\b' + name + r'\b', 'ds_mnl_' + name, body)
for sig in ('static void ds_mnl_mnt_ns_release(', 'static void ds_mnl_free_mnt_ns(',
            'static struct mnt_namespace *ds_mnl_alloc_mnt_ns('):
    body = once(body, sig, sig.removeprefix('static '))

shutil.copytree(source, out, dirs_exist_ok=True)
includes = '''// SPDX-License-Identifier: GPL-2.0-only
/* Generated native allocation/release only. No mount tree or task uses these
 * private empty namespaces. Native stat/listmount cleanup is NOT redirected. */
#include <linux/cred.h>
#include <linux/fsnotify.h>
#include <linux/nstree.h>
#include <linux/proc_ns.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include "fs/mount.h"
#include "mntlife.h"
static atomic_t mount_objects = ATOMIC_INIT(0);
int ds_mnl_live(void) { return atomic_read(&mount_objects); }
'''
(out / 'mntlife.c').write_text(includes + '\n' + body)
for name in ('mntlife.h', 'mntlife-uapi.h', 'mntlife-fixture.c', 'mntlife-debug.c'):
    shutil.copyfile(root / 'vm' / name, out / name)

userns = (source / 'user_namespace.c').read_text()
userns = once(userns, '#include "test.h"', '#include "test.h"\n#include "mntlife.h"')
userns = once(userns, '\tatomic_inc(&live_namespaces);',
              '\tatomic_inc(&live_namespaces);\n\tds_mnl_track_userns(ns, true);')
userns = once(userns, '\t\tretire_userns_sysctls(ns);',
              '\t\tds_mnl_track_userns(ns, false);\n\t\tretire_userns_sysctls(ns);')
(out / 'user_namespace.c').write_text(userns)
credentials = (source / 'credentials.c').read_text()
credentials = once(credentials, '#include "test.h"', '#include "test.h"\n#include "mntlife.h"')
credentials = once(credentials, '\tsecurity_cred_free(cred);',
                   '\tds_mnl_track_cred(cred, false);\n\tsecurity_cred_free(cred);')
credentials = once(credentials, '\tget_user_ns(new->user_ns);',
                   '\tget_user_ns(new->user_ns);\n\tds_mnl_track_cred(new, true);')
(out / 'credentials.c').write_text(credentials)

main = (source / 'main.c').read_text()
main = once(main, '#include "nsfs.h"', '#include "nsfs.h"\n#include "mntlife.h"')
main = once(main, '    if (ret) ret->user_ns = owner;',
            '    if (ret) { ret->user_ns = owner; ds_mnl_track_mm(ret, true); }')
main = once(main, '    struct user_namespace *owner = mm->user_ns;',
            '    struct user_namespace *owner = mm->user_ns;\n    ds_mnl_track_mm(mm, false);')
main = once(main, 'initial_userns_refs);', 'initial_userns_refs);\n    ds_mnl_dump_refs(seq);')
main = once(main, '        ready = true;', '        ret = ds_mnl_fixture_init();\n        if (ret) return 0;\n        ready = true;')
main = main.replace('stage=nsfs-handles', 'stage=empty-mount-lifetime')
main = main.replace('USERNS_NSFS_ACTIVE: VM-only namespace handles; child mounts/setns blocked',
                    'USERNS_MNTLIFE_ACTIVE: VM-only empty mount namespace lifetimes; topology/tasks blocked')
main = main.replace('VM-only 6.18 namespace handles; child mounts and setns blocked',
                    'VM-only 6.18 empty mount namespace lifetimes; no task or topology installation')
(out / 'main.c').write_text(main)
make = (source / 'Makefile').read_text().replace('ds_userns_nsfs_test', 'ds_userns_mntlife_test')
make = once(make, 'nsfs.o', 'nsfs.o mntlife.o mntlife-fixture.o mntlife-debug.o')
(out / 'Makefile').write_text(make)

uapi = kernel / 'include/uapi/linux/mount.h'
shutil.copyfile(uapi, root / 'vm/mntlife-native-mount.h')
table = (kernel / 'scripts/syscall.tbl').read_text()
for name, number in (('statmount', 457), ('listmount', 458)):
    match = re.search(r'^([0-9]+)\s+common\s+' + name + r'\s+sys_' + name + r'\s*$', table, re.M)
    if not match or int(match.group(1)) != number:
        raise SystemExit('unexpected syscall: ' + name)
(out / 'mntlife-origin.json').write_text(json.dumps({
    'native_source': 'fs/namespace.c',
    'source_sha256': hashlib.sha256(native_path.read_bytes()).hexdigest(),
    'uapi_source': 'include/uapi/linux/mount.h',
    'uapi_sha256': hashlib.sha256(uapi.read_bytes()).hexdigest(),
    'functions': names, 'vm_only': True,
    'transformations': ['prefix private functions', 'expose allocation/free/passive release to fixture',
                        'count successful allocations and final object frees'],
    'restriction': 'Unpublished empty namespaces only. Active put enters native free only after last reference. '
                   'No copy_mnt_ns/namespace_unlock/statmount/listmount hooks and no real child mounts.',
}, indent=2) + '\n')
print('Prepared VM-only native empty mount namespace allocation, quota and passive/RCU release')
