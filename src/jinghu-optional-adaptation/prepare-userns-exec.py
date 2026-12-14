#!/usr/bin/env python3
"""VM-only ordinary exec stage; privileged files and new namespaces stay denied."""
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / "userns-fork"
out = root / "userns-exec"
shutil.copytree(source, out, dirs_exist_ok=True)
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)

main = (source / "main.c").read_text()
main = main.replace("/* VM-only fork/credential stage; exec and new namespace paths remain blocked. */",
                    "/* VM-only ordinary exec stage; new namespaces and privileged files remain blocked. */")
main = main.replace("#include <linux/fs_struct.h>", "#include <linux/fs_struct.h>\n#include <linux/mm_types.h>\n#include <linux/binfmts.h>")
main = main.replace("static struct hk_redir lifecycle[40];", '''static struct hk_redir lifecycle[40];
static struct hk_redir mm_init_hook, mmdrop_hook;
extern int ds_exec_cap_bprm_creds_from_file(struct linux_binprm *, const struct file *);

static struct mm_struct *__nocfi ds_exec_mm_init(struct mm_struct *mm,
        struct task_struct *task, struct user_namespace *unused)
{
    /* USER_NS=n optimized away the third argument; never inspect it. */
    struct user_namespace *owner = get_user_ns(mm->user_ns ? mm->user_ns : current_user_ns());
    struct mm_struct *ret = ((struct mm_struct *(*)(struct mm_struct *, struct task_struct *,
        struct user_namespace *))mm_init_hook.orig)(mm, task, NULL);
    if (ret) ret->user_ns = owner;
    else put_user_ns(owner);
    return ret;
}

static void __nocfi ds_exec_mmdrop(struct mm_struct *mm)
{
    struct user_namespace *owner = mm->user_ns;
    ((void (*)(struct mm_struct *))mmdrop_hook.orig)(mm);
    put_user_ns(owner);
}
''')
main = main.replace("    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;\n", "")
main = main.replace('{"copy_creds", (unsigned long)copy_creds},', '''{"copy_creds", (unsigned long)copy_creds},
        {"cap_bprm_creds_from_file", (unsigned long)ds_exec_cap_bprm_creds_from_file},''')
main = main.replace('ret = install(&clone_hook, "kernel_clone", (unsigned long)task_clone);', '''ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);
    if (!ret) ret = install(&mmdrop_hook, "__mmdrop", (unsigned long)ds_exec_mmdrop);
    if (!ret) ret = install(&clone_hook, "kernel_clone", (unsigned long)task_clone);''')
main = main.replace("stage=fork-only", "stage=ordinary-exec")
main = main.replace("USERNS_FORK_ACTIVE: VM-only fork stage; exec/other namespace integration pending",
                    "USERNS_EXEC_ACTIVE: VM-only ordinary exec; privileged files/other namespace integration pending")
main = main.replace("VM-only 6.18 user namespace fork/credential lifecycle experiment",
                    "VM-only 6.18 user namespace ordinary exec/mm lifecycle experiment")
(out / "main.c").write_text(main)

cap = (kernel / "security/commoncap.c").read_text()
cap = cap[:cap.index("#ifdef CONFIG_SECURITY\n\nstatic const struct lsm_id")]
globals_ = re.findall(r"^int ((?:cap_\w+|get_vfs_caps_from_disk))\(", cap, re.M)
prefix = "".join(f"#define {name} ds_exec_{name}\n" for name in globals_)
declarations = "".join(f"extern typeof({name}) ds_exec_{name};\n" for name in globals_)
anchor = "int cap_bprm_creds_from_file(struct linux_binprm *bprm, const struct file *file)\n{\n"
if cap.count(anchor) != 1:
    raise SystemExit("unexpected native capability exec hook")
guard = '''    /* Staged VM boundary: do not expose set-ID or file-capability exec
     * before all VFS/LSM mapping paths have been integrated and tested. */
    if (current_user_ns() != &init_user_ns) {
        ssize_t size;
        if (file_inode(file)->i_mode & (S_ISUID | S_ISGID))
            return -EPERM;
        size = vfs_getxattr(file_mnt_idmap(file), file->f_path.dentry,
                           XATTR_NAME_CAPS, NULL, 0);
        if (size >= 0)
            return -EPERM;
        if (size != -ENODATA && size != -EOPNOTSUPP)
            return size;
    }
'''
cap = cap.replace(anchor, anchor + guard, 1)
last_include = list(re.finditer(r"^#include [^\n]+\n", cap, re.M))[-1].end()
cap = cap[:last_include] + "\n" + declarations + prefix + "\n" + cap[last_include:]
(out / "exec-capabilities.c").write_text(cap)
make = (source / "Makefile").read_text().replace("ds_userns_fork_test", "ds_userns_exec_test")
make = make.replace("fork-credentials.o", "fork-credentials.o exec-capabilities.o")
(out / "Makefile").write_text(make)
print("Prepared VM-only ordinary exec, mm namespace references and native capability calculation")
