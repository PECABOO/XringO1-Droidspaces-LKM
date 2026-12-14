#!/usr/bin/env python3
"""Prepare VM-only namespace handles; child mounts and setns remain blocked."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / "userns-fscontext"
out = root / "userns-nsfs"
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)


def once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit("unexpected source anchor: " + old[:100])
    return text.replace(old, new, 1)


# Inspect exact native inputs before creating a candidate directory.
native_path = kernel / "fs/proc/namespaces.c"
native = native_path.read_text()
for anchor in ("static int proc_ns_dir_readdir(",
               "static struct dentry *proc_ns_dir_lookup(",
               "#ifdef CONFIG_USER_NS\n\t&userns_operations,\n#endif"):
    if native.count(anchor) != 1:
        raise SystemExit("unexpected proc namespace implementation: " + anchor)
syscall_table = (kernel / "scripts/syscall.tbl").read_text()
entry = re.search(r"^([0-9]+)\s+common\s+open_tree_attr\s+sys_open_tree_attr\s*$",
                  syscall_table, re.M)
if not entry or int(entry.group(1)) != 467:
    raise SystemExit("open_tree_attr differs from the recorded AArch64 device UAPI")

shutil.copytree(source, out, dirs_exist_ok=True)
userns = (source / "user_namespace.c").read_text()
install_start = userns.index("static int userns_install(struct nsset *nsset, struct ns_common *ns)\n{")
install_end = userns.index("\n}", install_start) + 2
userns = userns[:install_start] + """static int userns_install(struct nsset *nsset, struct ns_common *ns)
{
    /* Exposing nsfs must not expose the old, unvalidated credential-switch
     * implementation through initial-namespace callers or setns(fd, 0). */
    return -EOPNOTSUPP;
}""" + userns[install_end:]
(out / "user_namespace.c").write_text(userns)
last_include = list(re.finditer(r"^#include [^\n]+\n", native, re.M))[-1].end()
headers, body = native[:last_include], native[last_include:]
for name in ("proc_ns_dir_lookup", "proc_ns_dir_readdir", "proc_ns_dir_operations",
             "proc_ns_dir_inode_operations"):
    body = re.sub(r"\b" + name + r"\b", "ds_nsf_" + name, body)
body = once(body, "static int ds_nsf_proc_ns_dir_readdir(", "int ds_nsf_proc_ns_dir_readdir(")
body = once(body, "static struct dentry *ds_nsf_proc_ns_dir_lookup(",
            "struct dentry *ds_nsf_proc_ns_dir_lookup(")
# Retain the original UTS implementation instead of the old core fixture alias.
(out / "proc-namespaces.c").write_text(
    "/* Generated native namespace entries; USER_NS=1, UTS unchanged. */\n"
    "#undef utsns_operations\n" + headers + '\n#include "nsfs.h"\n' + body)
for name in ("nsfs.c", "nsfs.h"):
    shutil.copyfile(root / "vm" / name, out / name)

main = (source / "main.c").read_text()
main = once(main, '#include "fscontext.h"', '#include "fscontext.h"\n#include "nsfs.h"')
main = once(main, "static struct hk_redir mm_init_hook, mmdrop_hook;", """static struct hk_redir mm_init_hook, mmdrop_hook;
static struct hk_redir ns_ioctl_hook, fs_open_tree_attr_hook, setns_hook;
static unsigned int initial_userns_refs;

long __nocfi ds_nsf_ioctl_original(struct file *file, unsigned int cmd, unsigned long arg)
{
    return ((long (*)(struct file *, unsigned int, unsigned long))ns_ioctl_hook.orig)(file, cmd, arg);
}

static long __nocfi ds_nsf_sys_open_tree_attr(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_open_tree_attr_hook.orig)(regs);
}

static long __nocfi ds_nsf_sys_setns(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))setns_hook.orig)(regs);
}
""")
main = once(main, '        {"copy_creds", (unsigned long)copy_creds},', """        {"copy_creds", (unsigned long)copy_creds},
        {"proc_ns_dir_lookup", (unsigned long)ds_nsf_proc_ns_dir_lookup},
        {"proc_ns_dir_readdir", (unsigned long)ds_nsf_proc_ns_dir_readdir},""")
main = once(main, '        {"__arm64_sys_chroot", &fs_chroot_hook, (unsigned long)ds_fsc_sys_chroot},', """        {"__arm64_sys_chroot", &fs_chroot_hook, (unsigned long)ds_fsc_sys_chroot},
        {"__arm64_sys_open_tree_attr", &fs_open_tree_attr_hook, (unsigned long)ds_nsf_sys_open_tree_attr},
        {"__arm64_sys_setns", &setns_hook, (unsigned long)ds_nsf_sys_setns},""")
main = once(main, '    if (!resolve("legacy_init_fs_context")) return -ENOENT;', """    if (!resolve("legacy_init_fs_context") || !resolve("ns_ioctl")) return -ENOENT;
    if (READ_ONCE(init_user_ns.ns.ops) || init_user_ns.ns.ns_type != CLONE_NEWUSER)
        return -EOPNOTSUPP;""")
main = once(main, "    __module_get(THIS_MODULE);", """    __module_get(THIS_MODULE);
    /* Pin before publishing module-owned operations. USER_NS=n left ops NULL.
     * Keep the initial namespace permanent; never rewrite its reference count. */
    initial_userns_refs = ns_ref_read(&init_user_ns);
    WRITE_ONCE(init_user_ns.ns.ops, &userns_operations);
    smp_wmb();""")
main = once(main, '    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);', """    ret = install(&ns_ioctl_hook, "ns_ioctl", (unsigned long)ds_nsf_ioctl);
    if (ret) { pr_err("userns-nsfs: ioctl activation failed %d\\n", ret); return 0; }
    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);""")
main = once(main,
    'seq_printf(seq, "userns=%d ready=%d stage=fscontext-ownership vm-only=1\\n", ds_userns_core_live(), ready);',
    'seq_printf(seq, "userns=%d ready=%d stage=nsfs-handles initial-ref=%u initial-ref-baseline=%u vm-only=1\\n", ds_userns_core_live(), ready, ns_ref_read(&init_user_ns), initial_userns_refs);')
main = main.replace("USERNS_FSCONTEXT_ACTIVE: VM-only ownership; real child filesystems/mounts blocked",
                    "USERNS_NSFS_ACTIVE: VM-only namespace handles; child mounts/setns blocked")
main = main.replace("VM-only 6.18 fs_context ownership; no child-owned real filesystems",
                    "VM-only 6.18 namespace handles; child mounts and setns blocked")
(out / "main.c").write_text(main)
make = (source / "Makefile").read_text().replace("ds_userns_fscontext_test", "ds_userns_nsfs_test")
make = once(make, "fscontext-fixture.o", "fscontext-fixture.o proc-namespaces.o nsfs.o")
(out / "Makefile").write_text(make)
(out / "nsfs-origin.json").write_text(json.dumps({
    "native_source": "fs/proc/namespaces.c",
    "source_sha256": hashlib.sha256(native_path.read_bytes()).hexdigest(),
    "open_tree_attr_number": int(entry.group(1)), "vm_only": True,
    "guard": "Child mounts, other namespaces and setns remain unsupported.",
    "initial_namespace": "Publish operations only after pinning; keep reference count unchanged.",
    "setns": "USER_NS operations.install always returns EOPNOTSUPP, including initial-namespace callers.",
    "namespace_ids": "USER_NS tree publication is pending; USER_NS NS_GET_ID is explicitly unsupported.",
}, indent=2) + "\n")
print("Prepared VM-only proc user namespace handles and nsfs owner ioctls")
