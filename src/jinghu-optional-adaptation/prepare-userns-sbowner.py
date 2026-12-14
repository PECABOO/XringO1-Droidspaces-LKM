#!/usr/bin/env python3
"""Restore child-owned tmpfs superblock refs and test native fsmount in QEMU."""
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
source = root / 'userns-mntanon'
out = root / 'userns-sbowner'
shutil.copytree(source, out, dirs_exist_ok=True)


def native(name):
    path = kernel / name
    data = path.read_bytes()
    destination = root / 'artifacts/userns-sbowner-native' / name.replace('/', '-')
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)
    return path, path.read_text(), hashlib.sha256(data).hexdigest()


super_path, super_source, super_hash = native('fs/super.c')
namespace_path, namespace_source, namespace_hash = native('fs/namespace.c')
fsopen_path, fsopen_source, fsopen_hash = native('fs/fsopen.c')


def function(text, signature):
    if text.count(signature) != 1:
        raise SystemExit('native function anchor changed: ' + signature)
    start = text.index(signature)
    return text[start:text.index('\n}', start) + 2]


def function_prefix(text, prefix):
    if text.count(prefix) != 1:
        raise SystemExit('native function prefix changed: ' + prefix)
    start = text.index(prefix)
    return text[start:text.index('\n}', start) + 2]


super_parts = '\n\n'.join(function(super_source, signature) for signature in (
    'static void destroy_super_work(struct work_struct *work)\n{',
    'static void destroy_unused_super(struct super_block *s)\n{',
)) + '\n\n' + function_prefix(super_source, 'static struct super_block *alloc_super(')
for old, new in (('destroy_super_work', 'ds_sbo_destroy_super_work'),
                 ('destroy_unused_super', 'ds_sbo_destroy_unused_super'),
                 ('alloc_super', 'ds_sbo_alloc_super')):
    super_parts = re.sub(r'\b' + old + r'\b', new, super_parts)
for signature in ('static void ds_sbo_destroy_super_work(',
                  'static struct super_block *ds_sbo_alloc_super('):
    if super_parts.count(signature) != 1:
        raise SystemExit('private replacement linkage changed: ' + signature)
    super_parts = super_parts.replace(signature, signature.removeprefix('static '), 1)
super_parts = re.sub(r'\bsuper_cache_scan\b', 'ds_sbo_super_cache_scan', super_parts)
super_parts = re.sub(r'\bsuper_cache_count\b', 'ds_sbo_super_cache_count', super_parts)
super_parts = super_parts.replace('super_unlock_excl(s);', 'up_write(&s->s_umount);')
super_preamble = '''// SPDX-License-Identifier: GPL-2.0-only
/* Native superblock lifecycle with USER_NS-aware owner refs. */
#include <linux/backing-dev.h>
#include <linux/cleancache.h>
#include <linux/fscrypt.h>
#include <linux/fsnotify.h>
#include <linux/lockdep.h>
#include <linux/rculist_bl.h>
#include <linux/security.h>
#include <linux/shrinker.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include <linux/writeback.h>
#include "fs/internal.h"
#include "superowner.h"

static char *sb_writers_name[SB_FREEZE_LEVELS] = {
    "sb_writers", "sb_pagefaults", "sb_internal",
};
extern unsigned long ds_sbo_super_cache_scan(struct shrinker *, struct shrink_control *) __asm__("super_cache_scan");
extern unsigned long ds_sbo_super_cache_count(struct shrinker *, struct shrink_control *) __asm__("super_cache_count");
'''
(out / 'superowner.c').write_text(super_preamble + '\n' + super_parts + '\n')

namespace_functions = '\n\n'.join(function(namespace_source, signature) for signature in (
    'static unsigned int attr_flags_to_mnt_flags(u64 attr_flags)\n{',
    'static void warn_mandlock(void)\n{',
    'SYSCALL_DEFINE3(fsmount, int, fs_fd, unsigned int, flags,\n\t\tunsigned int, attr_flags)\n{',
))
for old, new in (('attr_flags_to_mnt_flags', 'ds_sbo_attr_flags_to_mnt_flags'),
                 ('warn_mandlock', 'ds_sbo_warn_mandlock'),
                 ('mount_too_revealing', 'ds_sbo_mount_too_revealing'),
                 ('fsmount', 'ds_sbo_fsmount'),
                 ('alloc_mnt_ns', 'ds_mtt_alloc_mnt_ns'),
                 ('mnt_add_to_ns', 'ds_mtt_mnt_add_to_ns'),
                 ('dissolve_on_fput', 'ds_mtt_dissolve_on_fput')):
    namespace_functions = re.sub(r'\b' + old + r'\b', new, namespace_functions)
namespace_functions = namespace_functions.replace(
    '\t\tif (mount_too_revealing(fc->root->d_sb, &mnt_flags)) {',
    '\t\tif (current->nsproxy->mnt_ns->user_ns != &init_user_ns &&\n'
    '\t\t    mount_too_revealing(fc->root->d_sb, &mnt_flags)) {')
namespace_functions = namespace_functions.replace('if (!may_mount())\n\t\treturn -EPERM;',
    'if (!ns_capable(current_cred()->user_ns, CAP_SYS_ADMIN))\n\t\treturn -EPERM;')
namespace_functions = namespace_functions.replace(
    '\tif (fc->sb_flags & SB_MANDLOCK)\n\t\tds_sbo_warn_mandlock();',
    '\tif (fc->sb_flags & SB_MANDLOCK)\n\t\tds_sbo_warn_mandlock();')
# fsmount is exposed only to tmpfs fs_contexts in the child and cannot attach
# its result. Omit mount-visibility policy that is solely about attaching into
# a non-initial mount namespace, while retaining all subsequent VFS checks.
namespace_functions = namespace_functions.replace(
    '\tret = -EPERM;\n\tif (current->nsproxy->mnt_ns->user_ns != &init_user_ns &&\n'
    '\t    mount_too_revealing(fc->root->d_sb, &mnt_flags)) {\n'
    '\t\terrorfcp(fc, "VFS", "Mount too revealing");\n'
    '\t\tgoto err_unlock;\n\t}', '')
namespace_functions = namespace_functions.replace('\tif (fc->sb_flags & SB_MANDLOCK)\n\t\tds_sbo_warn_mandlock();', '')
if namespace_functions.count('fc = fd_file(f)->private_data;') != 1:
    raise SystemExit('fsmount filesystem-context anchor changed')
namespace_functions = namespace_functions.replace(
    'fc = fd_file(f)->private_data;',
    'fc = fd_file(f)->private_data;\n'
    '\tif (!ds_sbo_allowed_fs_context(fc->fs_type, FS_CONTEXT_FOR_MOUNT) ||\n'
    '\t    fc->user_ns != current_user_ns()) { ret = -EOPNOTSUPP; goto err_unlock; }', 1)
namespace_functions = namespace_functions.replace(
    '\t\tfc = fd_file(f)->private_data;\n',
    '\t\tfc = fd_file(f)->private_data;\n'
    '\t\tif (!ds_sbo_allowed_fs_context(fc->fs_type, FS_CONTEXT_FOR_MOUNT) ||\n'
    '\t\t    fc->user_ns != current_user_ns()) { ret = -EOPNOTSUPP; goto err_unlock; }\n')
namespace_functions = namespace_functions.replace(
    'SYSCALL_DEFINE3(ds_sbo_fsmount, int, fs_fd, unsigned int, flags,\n'
    '\t\tunsigned int, attr_flags)\n{',
    'long ds_sbo_fsmount(const struct pt_regs *regs)\n{\n'
    '\tint fs_fd = regs->regs[0];\n'
    '\tunsigned int flags = regs->regs[1];\n'
    '\tunsigned int attr_flags = regs->regs[2];')
if 'SYSCALL_DEFINE3(ds_sbo_fsmount' in namespace_functions:
    raise SystemExit('native fsmount syscall extraction changed')
namespace_functions = namespace_functions.replace(
    '\tif (!ns_capable(current_cred()->user_ns, CAP_SYS_ADMIN))\n\t\treturn -EPERM;',
    '\tif (!ns_capable(current_cred()->user_ns, CAP_SYS_ADMIN))\n\t\treturn -EPERM;')
namespace_preamble = '''
#include <linux/capability.h>
#include <linux/anon_inodes.h>
#include <linux/cred.h>
#include <linux/fs_context.h>
#include <linux/file.h>
#include <linux/mnt_idmapping.h>
#include <linux/namei.h>
#include <linux/nsproxy.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include <uapi/linux/mount.h>
#include "fs/mount.h"
#include "fs/internal.h"
#include "fscontext.h"
#include "superowner.h"
#define FSMOUNT_VALID_FLAGS (MOUNT_ATTR_RDONLY | MOUNT_ATTR_NOSUID | MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR__ATIME | MOUNT_ATTR_NODIRATIME | MOUNT_ATTR_NOSYMFOLLOW)
extern struct rw_semaphore namespace_sem;
extern const struct file_operations fscontext_fops;
extern struct vfsmount *vfs_create_mount(struct fs_context *);
extern void vfs_clean_context(struct fs_context *);
extern bool ds_sbo_mount_too_revealing(const struct super_block *, int *) __asm__("mount_too_revealing");
extern struct mnt_namespace *ds_mtt_alloc_mnt_ns(struct user_namespace *, bool);
extern void ds_mtt_mnt_add_to_ns(struct mnt_namespace *, struct mount *);
extern void ds_mtt_dissolve_on_fput(struct vfsmount *);
'''
fsopen_helpers = r'''

bool ds_sbo_allowed_fs_context(struct file_system_type *type, unsigned int purpose)
{
    return current_user_ns() != &init_user_ns && type &&
           !strcmp(type->name, "tmpfs") && purpose == FS_CONTEXT_FOR_MOUNT;
}

long ds_sbo_fsopen(const struct pt_regs *regs)
{
    const char __user *user_name = (const char __user *)regs->regs[0];
    unsigned int flags = regs->regs[1];
    struct file_system_type *type;
    struct fs_context *fc;
    char *name;
    int fd;

    if (!ns_capable(current_user_ns(), CAP_SYS_ADMIN)) return -EPERM;
    if (flags & ~FSOPEN_CLOEXEC) return -EINVAL;
    name = strndup_user(user_name, PAGE_SIZE);
    if (IS_ERR(name)) return PTR_ERR(name);
    if (strcmp(name, "tmpfs")) { kfree(name); return -EOPNOTSUPP; }
    type = get_fs_type(name);
    kfree(name);
    if (!type) return -ENODEV;
    fc = ds_fsc_fs_context_for_mount(type, 0);
    put_filesystem(type);
    if (IS_ERR(fc)) return PTR_ERR(fc);
    fc->phase = FS_CONTEXT_CREATE_PARAMS;
    fc->log.log = kzalloc(sizeof(*fc->log.log), GFP_KERNEL);
    if (!fc->log.log) { ds_fsc_put_fs_context(fc); return -ENOMEM; }
    refcount_set(&fc->log.log->usage, 1);
    fc->log.log->owner = fc->fs_type->owner;
    fd = anon_inode_getfd("[fscontext]", &fscontext_fops, fc,
                          O_RDWR | (flags & FSOPEN_CLOEXEC ? O_CLOEXEC : 0));
    if (fd < 0) ds_fsc_put_fs_context(fc);
    return fd;
}

bool ds_sbo_fsconfig_allowed(const struct pt_regs *regs)
{
    int fd = regs->regs[0];
    unsigned int cmd = regs->regs[1];
    struct fd context;
    struct fs_context *fc;
    char *key;
    bool allowed = false;

    if (cmd == FSCONFIG_CMD_CREATE)
        allowed = !regs->regs[2] && !regs->regs[3] && !regs->regs[4];
    else if (cmd == FSCONFIG_SET_STRING && regs->regs[2] && regs->regs[3] && !regs->regs[4]) {
        key = strndup_user((const char __user *)regs->regs[2], 256);
        if (IS_ERR(key)) return false;
        allowed = !strcmp(key, "size") || !strcmp(key, "mode");
        kfree(key);
    }
    if (!allowed) return false;
    context = fdget(fd);
    if (fd_empty(context)) return false;
    if (fd_file(context)->f_op != &fscontext_fops) { fdput(context); return false; }
    fc = fd_file(context)->private_data;
    allowed = fc && fc->fs_type && !strcmp(fc->fs_type->name, "tmpfs") &&
              fc->user_ns == current_user_ns();
    fdput(context);
    return allowed;
}
'''
(out / 'mntfsmount.c').write_text(namespace_preamble + '\n' + namespace_functions + fsopen_helpers + '\n')

header = out / 'superowner.h'
header.write_text('''/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_SUPER_OWNER_H
#define DS_SUPER_OWNER_H
struct super_block;
struct file_system_type;
struct user_namespace;
struct pt_regs;
struct work_struct;
struct super_block *ds_sbo_alloc_super(struct file_system_type *, int, struct user_namespace *);
void ds_sbo_destroy_super_work(struct work_struct *);
bool ds_sbo_allowed_fs_context(struct file_system_type *, unsigned int);
long ds_sbo_fsopen(const struct pt_regs *);
bool ds_sbo_fsconfig_allowed(const struct pt_regs *);
long ds_sbo_fsmount(const struct pt_regs *);
#endif
''')

context_path = out / 'fscontext.c'
context = context_path.read_text()
context = context.replace('#include "fscontext.h"', '#include "fscontext.h"\n#include "superowner.h"')
context = context.replace('if (current_user_ns() != &init_user_ns && !ds_fsc_fixture_type(fs_type))',
    'if (current_user_ns() != &init_user_ns && !ds_fsc_fixture_type(fs_type) &&\n'
    '            !ds_sbo_allowed_fs_context(fs_type, purpose))')
context_path.write_text(context)

tree_path = out / 'mnttree.c'
tree_text = tree_path.read_text()
old_helper = 'static void ds_mtt_mnt_add_to_ns('
if tree_text.count(old_helper) != 1:
    raise SystemExit('private native namespace tree insertion helper changed')
tree_text = tree_text.replace(old_helper, 'void ds_mtt_mnt_add_to_ns(', 1)
old_alloc = 'static struct mnt_namespace *ds_mtt_alloc_mnt_ns('
if tree_text.count(old_alloc) != 1:
    raise SystemExit('private native mount namespace allocator changed')
tree_path.write_text(tree_text.replace(old_alloc, 'struct mnt_namespace *ds_mtt_alloc_mnt_ns(', 1))

main_path = out / 'main.c'
main = main_path.read_text()
main = main.replace('#include "fs/mount.h"', '#include "fs/mount.h"\n#include "superowner.h"')
main = main.replace('static struct hk_redir statmount_hook, listmount_hook, dissolve_hook;',
    'static struct hk_redir statmount_hook, listmount_hook, dissolve_hook;\n'
    'static struct hk_redir alloc_super_hook, destroy_super_work_hook;')
main = main.replace('static struct hk_redir fs_mount_hook;', 'static struct hk_redir fs_mount_hook;')
main = main.replace('long __nocfi ds_nsf_ioctl_original', '''static struct super_block *__nocfi ds_sbo_alloc_super_dispatch(
        struct file_system_type *type, int flags, struct user_namespace *user_ns)
{
    /* With CONFIG_USER_NS=n, native alloc_super's owner argument is not a
     * reliable namespace pointer. Select the bounded child tmpfs case from
     * the caller's credential and retain the original allocator otherwise. */
    if (current_user_ns() != &init_user_ns && type &&
        !strcmp(type->name, "tmpfs"))
        return ds_sbo_alloc_super(type, flags, current_user_ns());
    return ((struct super_block *(*)(struct file_system_type *, int, struct user_namespace *))
            alloc_super_hook.orig)(type, flags, user_ns);
}

static void __nocfi ds_sbo_destroy_super_work_dispatch(struct work_struct *work)
{
    struct super_block *sb = container_of(work, struct super_block, destroy_work);
    if (sb->s_user_ns && sb->s_user_ns->parent)
        ds_sbo_destroy_super_work(work);
    else
        ((void (*)(struct work_struct *))destroy_super_work_hook.orig)(work);
}

long __nocfi ds_nsf_ioctl_original''')
main = main.replace('if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;\n    return ((long (*)(const struct pt_regs *))fs_fsopen_hook.orig)(regs);',
    'if (current_user_ns() != &init_user_ns) return ds_sbo_fsopen(regs);\n'
    '    return ((long (*)(const struct pt_regs *))fs_fsopen_hook.orig)(regs);', 1)
main = main.replace('if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;\n    return ((long (*)(const struct pt_regs *))fs_fsconfig_hook.orig)(regs);',
    'if (current_user_ns() != &init_user_ns && !ds_sbo_fsconfig_allowed(regs)) return -EOPNOTSUPP;\n'
    '    return ((long (*)(const struct pt_regs *))fs_fsconfig_hook.orig)(regs);', 1)
main = main.replace('    if (!resolve("legacy_init_fs_context")',
    '    if (!resolve("legacy_init_fs_context")')
main = main.replace('if (!resolve("kernel_clone") || !resolve("__arm64_sys_unshare") ||',
    'if (!resolve("alloc_super") || !resolve("destroy_super_work") ||\n'
    '        !resolve("super_cache_scan") || !resolve("super_cache_count") ||\n'
    '        !resolve("kernel_clone") || !resolve("__arm64_sys_unshare") ||')
main = main.replace('if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;\n    return ((long (*)(const struct pt_regs *))fs_fsmount_hook.orig)(regs);',
    'if (current_user_ns() != &init_user_ns) return ds_sbo_fsmount(regs);\n'
    '    return ((long (*)(const struct pt_regs *))fs_fsmount_hook.orig)(regs);', 1)
main = main.replace('    ret = install(&dissolve_hook,',
    '    ret = install(&alloc_super_hook, "alloc_super", (unsigned long)ds_sbo_alloc_super_dispatch);\n'
    '    if (!ret) ret = install(&destroy_super_work_hook, "destroy_super_work", (unsigned long)ds_sbo_destroy_super_work_dispatch);\n'
    '    if (ret) { pr_err("userns-sbowner: superblock activation failed %d\\n", ret); return 0; }\n'
    '    ret = install(&dissolve_hook,')
main = main.replace('USERNS_MNTANON_ACTIVE: VM-only anonymous detached-tree FD dissolve fixture; task installation blocked',
    'USERNS_SBOWNER_ACTIVE: VM-only child-owned tmpfs superblock and fsmount fixture; attachment blocked')
main = main.replace('stage=anonymous-detached-tree', 'stage=child-tmpfs-superblock-owner')
main = main.replace('VM-only 6.18 anonymous detached mount tree lifecycle; no task installation',
    'VM-only 6.18 tmpfs superblock owner/fsmount lifecycle; no task installation')
main_path.write_text(main)

fixture_path = out / 'mnttree-fixture.c'
fixture = fixture_path.read_text()
fixture = fixture.replace('    info.root_device = ns->root->mnt.mnt_sb->s_dev;',
    '    info.root_device = ns->root->mnt.mnt_sb->s_dev;\n'
    '    info.sb_owner_is_current = ns->root->mnt.mnt_sb->s_user_ns == current_user_ns();\n'
    '    info.sb_owner_is_initial = ns->root->mnt.mnt_sb->s_user_ns == &init_user_ns;\n'
    '    info.sb_owner_uid = from_kuid_munged(current_user_ns(), ns->root->mnt.mnt_sb->s_user_ns->owner);')
fixture_path.write_text(fixture)

makefile = out / 'Makefile'
make = makefile.read_text().replace('ds_userns_mntanon_test', 'ds_userns_sbowner_test')
make = make.replace('mnttree.o mnttree-fixture.o',
                    'mnttree.o mnttree-fixture.o superowner.o mntfsmount.o')
makefile.write_text(make)
uapi = out / 'mnttree-uapi.h'
uapi.write_text(uapi.read_text().replace('__u32 locked_mounts, shared_mounts, slave_mounts, atime_locked_mounts;',
    '__u32 locked_mounts, shared_mounts, slave_mounts, atime_locked_mounts;\n'
    '    __u32 sb_owner_is_current, sb_owner_is_initial, sb_owner_uid, reserved;'))

(out / 'superowner-origin.json').write_text(json.dumps({
    'source_sha256': {'fs/super.c': super_hash, 'fs/namespace.c': namespace_hash, 'fs/fsopen.c': fsopen_hash},
    'functions': ['destroy_super_work', 'destroy_unused_super', 'alloc_super', 'attr_flags_to_mnt_flags',
                  'warn_mandlock', 'fsmount'],
    'scope': 'VM-only tmpfs fs_context creation and detached fsmount; only tmpfs SET_STRING size/mode and CREATE are allowed from child userns; mount/umount/open_tree/move_mount/pivot/chroot stay denied.',
    'native_owner_rules': 's_user_ns is obtained with USER_NS-aware module get_user_ns before security_sb_alloc; child-owned superblocks preserve NODEV and release via USER_NS-aware put_user_ns in delayed destroy work.',
}, indent=2) + '\n')
print('Prepared VM-only child-owned tmpfs superblock and native fsmount lifecycle')
