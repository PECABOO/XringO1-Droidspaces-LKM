#!/usr/bin/env python3
"""Add anonymous detached-copy lifetime tests to the real-tree VM fixture."""
import hashlib
import json
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / 'userns-mnttree'
out = root / 'userns-mntanon'
snapshot = root / 'artifacts/userns-mnttree-native/fs-namespace.c'
origin = json.loads((source / 'mnttree-origin.json').read_text())
expected = origin['native_source_sha256']['fs/namespace.c']
if hashlib.sha256(snapshot.read_bytes()).hexdigest() != expected:
    raise SystemExit('the mnttree native snapshot hash no longer matches its manifest')
native = snapshot.read_text()


def get_function(signature):
    if native.count(signature) != 1:
        raise SystemExit('native source anchor changed: ' + signature)
    start = native.index(signature)
    return native[start:native.index('\n}', start) + 2]


shutil.copytree(source, out, dirs_exist_ok=True)
anon_functions = '\n\n'.join(get_function(sig) for sig in (
    'static struct mnt_namespace *get_detached_copy(const struct path *path, bool recursive)\n{',
    'static struct file *open_detached_copy(struct path *path, bool recursive)\n{',
    'void dissolve_on_fput(struct vfsmount *mnt)\n{',
))
for name in ('get_detached_copy', 'open_detached_copy', 'dissolve_on_fput'):
    anon_functions = re.sub(r'\b' + name + r'\b', 'ds_mtt_' + name, anon_functions)
for name in ('alloc_mnt_ns', 'mnt_add_to_ns', 'next_mnt'):
    anon_functions = re.sub(r'\b' + name + r'\b', 'ds_mtt_' + name, anon_functions)
anon_functions = anon_functions.replace(
    '\t\tlock_mount_hash();\n\t\tumount_tree(m, UMOUNT_CONNECTED);\n\t\tunlock_mount_hash();',
    '\t\tguard(mount_writer)();\n\t\tumount_tree(m, UMOUNT_CONNECTED);')
for signature in ('static struct mnt_namespace *ds_mtt_get_detached_copy(',
                  'static struct file *ds_mtt_open_detached_copy('):
    if anon_functions.count(signature) != 1:
        raise SystemExit('anonymous helper linkage changed: ' + signature)
    anon_functions = anon_functions.replace(signature, signature.removeprefix('static '), 1)
anon_functions = anon_functions.replace(
    '\t\tif (!anon_ns_root(m))\n\t\t\treturn;\n\n\t\temptied_ns = m->mnt_ns;',
    '\t\tif (!anon_ns_root(m))\n\t\t\treturn;\n\n'
    '\t\tif (m->mnt_ns->ns.ops == &ds_mtt_operations) {\n'
    '\t\t\tatomic_inc(&anon_dissolutions);\n'
    '\t\t\twake_up_all(&anon_dissolution_wait);\n'
    '\t\t}\n'
    '\t\temptied_ns = m->mnt_ns;')
tree_path = out / 'mnttree.c'
tree = tree_path.read_text()
tree = tree.replace('#include <linux/user_namespace.h>',
    '#include <linux/user_namespace.h>\n#include <linux/wait.h>')
tree = tree.replace('static atomic_t tree_objects = ATOMIC_INIT(0);',
    'static atomic_t tree_objects = ATOMIC_INIT(0);\n'
    'static atomic_t anon_dissolutions = ATOMIC_INIT(0);\n'
    'static DECLARE_WAIT_QUEUE_HEAD(anon_dissolution_wait);')
tree = tree.replace('int ds_mtt_live(void) { return atomic_read(&tree_objects); }',
    'int ds_mtt_live(void) { return atomic_read(&tree_objects); }\n'
    'int ds_mtt_anon_dissolutions(void) { return atomic_read(&anon_dissolutions); }\n'
    'int ds_mtt_anon_wait(unsigned long target) {\n'
    '    return wait_event_timeout(anon_dissolution_wait, atomic_read(&anon_dissolutions) >= target, 5 * HZ) ? 0 : -ETIMEDOUT;\n'
    '}')
tree = tree.replace('if (ns->ns.ops == &ds_mtt_operations) atomic_dec(&tree_objects);',
    'if (ns->ns.ops == &ds_mtt_operations) {\n'
    '            atomic_dec(&tree_objects);\n'
    '        }')
tree_path.write_text(tree)
with tree_path.open('a') as stream:
    stream.write('\n\n/* Exact native anonymous detached-tree and FD-dissolve paths. */\n')
    stream.write('extern struct mount *__do_loopback(const struct path *, int);\n')
    stream.write(anon_functions + '\n')

header = out / 'mnttree.h'
text = header.read_text()
text = text.replace('bool ds_mtt_symbols_ready(void);',
    'struct file;\nstruct path;\nstruct vfsmount;\n'
    'bool ds_mtt_symbols_ready(void);\n'
    'struct file *ds_mtt_open_detached_copy(struct path *, bool);\n'
    'void ds_mtt_dissolve_on_fput(struct vfsmount *);\n'
    'int ds_mtt_anon_dissolutions(void);\n'
    'int ds_mtt_anon_wait(unsigned long);')
header.write_text(text)

fixture_path = out / 'mnttree-fixture.c'
fixture = fixture_path.read_text()
fixture = fixture.replace('#include <linux/fs_struct.h>',
    '#include <linux/fs_struct.h>\n#include <linux/file.h>\n#include <linux/fdtable.h>\n'
    '#include <linux/namei.h>\n#include <linux/rwsem.h>')
fixture = fixture.replace('"mnttree-uapi.h"', '"mnttree-uapi.h"')
fixture = fixture.replace('struct mtt_handle {', 'extern struct rw_semaphore namespace_sem;\n\nstruct mtt_handle {')
fixture = fixture.replace('extern const struct proc_ns_operations ds_mtt_operations;',
    'extern const struct proc_ns_operations ds_mtt_operations;\n'
    'extern struct mnt_namespace *ds_mtt_get_detached_copy(const struct path *, bool);\n'
    'extern struct file *ds_mtt_open_detached_copy(struct path *, bool);')
fixture = fixture.replace('        "__arm64_sys_statmount", "__arm64_sys_listmount",',
    '        "__arm64_sys_statmount", "__arm64_sys_listmount", "__do_loopback", "dissolve_on_fput",')

insert = r'''
static long mtt_anon_copy(struct mtt_handle *h, const char __user *filename)
{
    struct path path __free(path_put) = {};
    struct file *file;
    struct mnt_namespace *ns;
    int ret;

    if (h->ns) return -EBUSY;
    ret = user_path_at(AT_FDCWD, filename, LOOKUP_FOLLOW | LOOKUP_AUTOMOUNT, &path);
    if (ret) return ret;
    file = ds_mtt_open_detached_copy(&path, true);
    if (IS_ERR(file)) return PTR_ERR(file);
    ret = get_unused_fd_flags(O_CLOEXEC);
    if (ret < 0) { fput(file); return ret; }
    ns = real_mount(file->f_path.mnt)->mnt_ns;
    if (!ns || ns->ns.ops != &ds_mtt_operations) {
        put_unused_fd(ret); fput(file); return -EINVAL;
    }
    refcount_inc(&ns->passive);
    h->ns = ns;
    h->passive = 1;
    fd_install(ret, file);
    return ret;
}

static long mtt_anon_info_fd(struct ds_mtt_anon_info __user *request)
{
    struct ds_mtt_anon_info info_request;
    struct file *file;
    struct mnt_namespace *ns;
    struct ds_mtt_info info = {};
    struct rb_node *node;

    if (copy_from_user(&info_request, request, sizeof(info_request))) return -EFAULT;
    /* Detached mount descriptors are O_PATH, and fget() explicitly filters
     * FMODE_PATH. fget_raw() pins the descriptor for this read-only inspection. */
    file = fget_raw(info_request.fd);
    if (!file) return -EBADF;
    if (!(file->f_mode & FMODE_NEED_UNMOUNT)) { fput(file); return -EINVAL; }
    ns = real_mount(file->f_path.mnt)->mnt_ns;
    if (!ns || ns->ns.ops != &ds_mtt_operations || !is_anon_ns(ns)) {
        fput(file); return -EINVAL;
    }
    down_read(&namespace_sem);
    info.active_refs = ns_ref_read(ns);
    info.passive_refs = refcount_read(&ns->passive);
    info.owner_is_current = ns->user_ns == current_user_ns();
    info.owner_is_initial = ns->user_ns == &init_user_ns;
    info.owner_uid = from_kuid_munged(current_user_ns(), ns->user_ns->owner);
    info.root_mount_id = ns->root->mnt_id_unique;
    info.nr_mounts = ns->nr_mounts;
    info.tree_published = ns_tree_active(ns);
    info.root_device = ns->root->mnt.mnt_sb->s_dev;
    info.path_refs_in_tree = real_mount(file->f_path.mnt)->mnt_ns == ns;
    for (node = rb_first(&ns->mounts); node; node = rb_next(node)) {
        struct mount *mnt = rb_entry(node, struct mount, mnt_node);
        if (mnt->mnt.mnt_flags & MNT_LOCKED) ++info.locked_mounts;
        if (mnt->mnt.mnt_flags & MNT_LOCK_ATIME) ++info.atime_locked_mounts;
        if (IS_MNT_SHARED(mnt)) ++info.shared_mounts;
        if (IS_MNT_SLAVE(mnt)) ++info.slave_mounts;
    }
    up_read(&namespace_sem);
    fput(file);
    info_request.info = info;
    return copy_to_user(request, &info_request, sizeof(info_request)) ? -EFAULT : 0;
}
'''
# Keep the control structure pointer and target fd separate in the ioctl ABI.
fixture = fixture.replace('static long mtt_locked_ioctl(struct mtt_handle *h, unsigned command, unsigned long arg)\n{',
                          insert + '\nstatic long mtt_locked_ioctl(struct mtt_handle *h, unsigned command, unsigned long arg)\n{')
fixture = fixture.replace('    case DS_MTT_COPY: case DS_MTT_FAIL_COPY: case DS_MTT_QUOTA_PROBE:',
    '    case DS_MTT_ANON_COPY:\n        return mtt_anon_copy(h, (const char __user *)arg);\n'
    '    case DS_MTT_ANON_INFO_FD:\n'
    '        return mtt_anon_info_fd((struct ds_mtt_anon_info __user *)arg);\n'
    '    case DS_MTT_ANON_WAIT:\n'
    '        return ds_mtt_anon_wait(h->anon_target);\n'
    '    case DS_MTT_COPY: case DS_MTT_FAIL_COPY: case DS_MTT_QUOTA_PROBE:')
# ANON_INFO_FD carries the target fd in the handle, set by ANON_COPY and kept
# until the caller asks for information. No file or mount reference is added.
fixture = fixture.replace('    unsigned active, passive;\n};', '    unsigned active, passive;\n    unsigned anon_target;\n};')
fixture = fixture.replace('    h->ns = ns;\n    h->passive = 1;',
    '    h->ns = ns;\n    h->passive = 1;\n    h->anon_target = ds_mtt_anon_dissolutions() + 1;')
fixture_path.write_text(fixture)

uapi = out / 'mnttree-uapi.h'
text = uapi.read_text().replace('#define DS_MTT_QUERY_RESUME _IO(\'T\', 12)',
    '#define DS_MTT_QUERY_RESUME _IO(\'T\', 12)\n'
    '#define DS_MTT_ANON_COPY _IO(\'T\', 13)\n'
    '#define DS_MTT_ANON_INFO_FD _IOWR(\'T\', 14, struct ds_mtt_anon_info)\n'
    '#define DS_MTT_ANON_WAIT _IO(\'T\', 15)')
text = text.replace('#define DS_MTT_ANON_COPY',
    'struct ds_mtt_anon_info { __s32 fd; struct ds_mtt_info info; };\n'
    '#define DS_MTT_ANON_COPY')
uapi.write_text(text)

main_path = out / 'main.c'
main = main_path.read_text().replace('#include "mnttree.h"', '#include "mnttree.h"\n#include "fs/mount.h"')
main = main.replace('static struct hk_redir statmount_hook, listmount_hook;',
    'static struct hk_redir statmount_hook, listmount_hook, dissolve_hook;\n'
    'extern void __nocfi ds_mtt_dissolve_dispatch(struct vfsmount *);')
main = main.replace('long __nocfi ds_nsf_ioctl_original', '''void __nocfi ds_mtt_dissolve_dispatch(struct vfsmount *mnt)
{
    struct mnt_namespace *ns = real_mount(mnt)->mnt_ns;
    if (ns && !IS_ERR(ns) && READ_ONCE(ns->ns.ops) == &ds_mtt_operations)
        ds_mtt_dissolve_on_fput(mnt);
    else
        ((void (*)(struct vfsmount *))dissolve_hook.orig)(mnt);
}

long __nocfi ds_nsf_ioctl_original''')
main = main.replace('    ret = install(&statmount_hook,',
    '    ret = install(&dissolve_hook, "dissolve_on_fput", (unsigned long)ds_mtt_dissolve_dispatch);\n'
    '    if (ret) { pr_err("userns-mntanon: dissolve hook activation failed %d\\n", ret); return 0; }\n'
    '    ret = install(&statmount_hook,')
main = main.replace('USERNS_MNTTREE_ACTIVE: VM-only real topology fixture; task installation/mutation blocked',
    'USERNS_MNTANON_ACTIVE: VM-only anonymous detached-tree FD dissolve fixture; task installation blocked')
main = main.replace('stage=real-mount-topology-fixture', 'stage=anonymous-detached-tree')
main = main.replace('VM-only 6.18 real mount topology fixture; no task installation',
    'VM-only 6.18 anonymous detached mount tree lifecycle; no task installation')
main_path.write_text(main)

make = out / 'Makefile'
make.write_text(make.read_text().replace('ds_userns_mnttree_test', 'ds_userns_mntanon_test'))

(out / 'mntanon-origin.json').write_text(json.dumps({
    'native_source': 'fs/namespace.c',
    'native_source_sha256': expected,
    'exact_functions': {
        'get_detached_copy': 'static struct mnt_namespace *get_detached_copy(const struct path *, bool)',
        'open_detached_copy': 'static struct file *open_detached_copy(struct path *, bool)',
        'dissolve_on_fput': 'void dissolve_on_fput(struct vfsmount *)',
    },
    'device_btf_note': 'The two detached-copy helpers are static and absent from device BTF. The candidate compiles the exact matching prepared-tree source snapshot. dissolve_on_fput has a device BTF prototype audit.',
    'vm_only': True,
    'fd_semantics': 'FMODE_NEED_UNMOUNT dispatches candidate anonymous namespace ops through the native dissolve body compiled into the fixture. Topology teardown uses shared HOST namespace_sem, mount_lock, emptied_ns, ex_mountpoints and unmounted state.',
}, ensure_ascii=False, indent=2) + '\n')

print('Prepared native anonymous detached-copy and FMODE_NEED_UNMOUNT cleanup fixture')
