#!/usr/bin/env python3
"""Prepare VM-only fs_context ownership; child-owned real filesystems stay blocked."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / "userns-exec"
out = root / "userns-fscontext"
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)
shutil.copytree(source, out, dirs_exist_ok=True)


def once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit("unexpected source anchor: " + old[:100])
    return text.replace(old, new, 1)


native_path = kernel / "fs/fs_context.c"
native = native_path.read_text()
functions = []
for signature in (
    "static struct fs_context *alloc_fs_context(",
    "struct fs_context *fs_context_for_mount(",
    "struct fs_context *fs_context_for_reconfigure(",
    "struct fs_context *fs_context_for_submount(",
    "struct fs_context *vfs_dup_fs_context(",
    "static void put_fc_log(",
    "void put_fs_context(",
):
    start = native.index(signature)
    # These native functions have column-zero closing braces only at the end.
    end = native.index("\n}", start) + 2
    functions.append(native[start:end])

body = "\n\n".join(functions) + "\n"
body = once(body, "\tfc = kzalloc(sizeof(struct fs_context), GFP_KERNEL_ACCOUNT);", """\t/* No real child-owned filesystem reaches an unadapted superblock/VFS.
\t * The private fixture has no mountable root or registered filesystem. */
\tif (current_user_ns() != &init_user_ns && !ds_fsc_fixture_type(fs_type))
\t\treturn ERR_PTR(-EOPNOTSUPP);

\tfc = kzalloc(sizeof(struct fs_context), GFP_KERNEL_ACCOUNT);""")
names = ("alloc_fs_context", "fs_context_for_mount", "fs_context_for_reconfigure",
         "fs_context_for_submount", "vfs_dup_fs_context", "put_fs_context")
for name in names:
    body = re.sub(r"\b" + name + r"\b", "ds_fsc_" + name, body)
body = body.replace("static struct fs_context *ds_fsc_alloc_fs_context(",
                    "struct fs_context *ds_fsc_alloc_fs_context(")
includes = """// SPDX-License-Identifier: GPL-2.0-or-later
/* Generated from the prepared 6.18.21 tree; see origin.json. */
#include <linux/fs_context.h>
#include <linux/fs.h>
#include <linux/nsproxy.h>
#include <linux/slab.h>
#include <linux/security.h>
#include <linux/user_namespace.h>
#include <net/net_namespace.h>
#include "fscontext.h"
extern int legacy_init_fs_context(struct fs_context *);
"""
(out / "fscontext.c").write_text(includes + "\n" + body)
for name in ("fscontext.h", "fscontext-fixture.c", "fscontext-uapi.h"):
    shutil.copyfile(root / "vm" / name, out / name)

main = (source / "main.c").read_text()
main = once(main, '#include "task.h"', '#include "task.h"\n#include "fscontext.h"')
main = once(main, "static struct hk_redir lifecycle[40];", "static struct hk_redir lifecycle[48];")
fs_syscalls = ("mount", "umount2", "fsopen", "fsconfig", "fsmount", "fspick",
               "open_tree", "move_mount", "mount_setattr", "pivot_root", "chroot")
gates = "\n/* Staged boundary: inherited real fs_context FDs must not reach native\n * USER_NS=n parameter parsing, superblock creation, or mount mutation. */\n"
for name in fs_syscalls:
    gates += f"""static struct hk_redir fs_{name}_hook;
static long __nocfi ds_fsc_sys_{name}(const struct pt_regs *regs)
{{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_{name}_hook.orig)(regs);
}}
"""
main = once(main, "static struct hk_redir mm_init_hook, mmdrop_hook;",
            "static struct hk_redir mm_init_hook, mmdrop_hook;\n" + gates)
main = once(main, '        {"copy_creds", (unsigned long)copy_creds},', """        {"copy_creds", (unsigned long)copy_creds},
        {"alloc_fs_context", (unsigned long)ds_fsc_alloc_fs_context},
        {"fs_context_for_mount", (unsigned long)ds_fsc_fs_context_for_mount},
        {"fs_context_for_submount", (unsigned long)ds_fsc_fs_context_for_submount},
        {"fs_context_for_reconfigure", (unsigned long)ds_fsc_fs_context_for_reconfigure},
        {"vfs_dup_fs_context", (unsigned long)ds_fsc_vfs_dup_fs_context},
        {"put_fs_context", (unsigned long)ds_fsc_put_fs_context},""")
main = once(main, '    ret = hk_init(&cfg);', '    if (!resolve("legacy_init_fs_context")) return -ENOENT;\n    ret = hk_init(&cfg);')
table = "    struct { const char *name; struct hk_redir *hook; unsigned long replacement; } fs_hooks[] = {\n"
for name in fs_syscalls:
    # AArch64's UAPI umount2 dispatches to SYSCALL_DEFINE2(umount).
    entry_name = "umount" if name == "umount2" else name
    table += f'        {{"__arm64_sys_{entry_name}", &fs_{name}_hook, (unsigned long)ds_fsc_sys_{name}}},\n'
table += "    };\n"
main = once(main, "    int ret;\n    unsigned i;", table + "    int ret;\n    unsigned i;")
main = once(main, "    ret = hk_init(&cfg);", """    for (i = 0; i < ARRAY_SIZE(fs_hooks); ++i)
        if (!resolve(fs_hooks[i].name)) return -ENOENT;
    ret = hk_init(&cfg);""")
main = once(main, '    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);', """    for (i = 0; i < ARRAY_SIZE(fs_hooks); ++i) {
        ret = install(fs_hooks[i].hook, fs_hooks[i].name, fs_hooks[i].replacement);
        if (ret) { pr_err("userns-fscontext: gate %s failed %d\\n", fs_hooks[i].name, ret); return 0; }
    }
    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);""")
main = once(main, "        ready = true;", "        ret = ds_fsc_fixture_init();\n        if (ret) return 0;\n        ready = true;")
main = main.replace("stage=ordinary-exec", "stage=fscontext-ownership")
main = main.replace("USERNS_EXEC_ACTIVE: VM-only ordinary exec; privileged files/other namespace integration pending",
                    "USERNS_FSCONTEXT_ACTIVE: VM-only ownership; real child filesystems/mounts blocked")
main = main.replace("VM-only 6.18 user namespace ordinary exec/mm lifecycle experiment",
                    "VM-only 6.18 fs_context ownership; no child-owned real filesystems")
(out / "main.c").write_text(main)
make = (source / "Makefile").read_text().replace("ds_userns_exec_test", "ds_userns_fscontext_test")
make = once(make, "exec-capabilities.o", "exec-capabilities.o fscontext.o fscontext-fixture.o")
(out / "Makefile").write_text(make)
(out / "origin.json").write_text(json.dumps({
    "native_source": "fs/fs_context.c", "source_sha256": hashlib.sha256(native_path.read_bytes()).hexdigest(),
    "functions": names + ("put_fc_log",), "vm_only": True,
    "child_blocked_syscalls": fs_syscalls,
    "guard": "Child user namespaces may create only the non-mountable private fixture context.",
}, indent=2) + "\n")
print("Prepared VM-only native fs_context ownership, duplication and release; real child filesystems blocked")
