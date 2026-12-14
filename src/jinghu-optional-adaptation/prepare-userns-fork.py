#!/usr/bin/env python3
"""Extend the VM-only task experiment with native credential copying on fork."""
import os
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
source = root / "userns-task"
out = root / "userns-fork"
shutil.copytree(source, out, dirs_exist_ok=True)
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)

main = (source / "main.c").read_text()
main = main.replace("/* VM-only first task attachment. Other namespace/exec paths stay unsupported. */",
                    "/* VM-only fork/credential stage; exec and new namespace paths remain blocked. */")
main = main.replace("static struct hk_redir lifecycle[32];", "static struct hk_redir lifecycle[40];")
old = '''    /* Full fork/mm and PID integration is deliberately not exposed yet. */
    if (current_user_ns() != &init_user_ns || args->flags & CLONE_NEWUSER)
        return -EOPNOTSUPP;
'''
new = '''    /* VM-only: ordinary fork/threads share existing namespaces. New
     * namespace owners and exec-created mm objects are a later stage. */
    unsigned long namespace_flags = CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID |
        CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWNET | CLONE_NEWCGROUP | CLONE_NEWTIME;
    if ((args->flags & CLONE_NEWUSER) ||
        (current_user_ns() != &init_user_ns && args->flags & namespace_flags))
        return -EOPNOTSUPP;
'''
if main.count(old) != 1:
    raise SystemExit("unexpected clone gate; refusing transformation")
main = main.replace(old, new)
main = main.replace('{"prepare_creds", (unsigned long)prepare_creds},',
                    '{"prepare_creds", (unsigned long)prepare_creds},\n        {"copy_creds", (unsigned long)copy_creds},', 1)
main = main.replace("stage=task-only", "stage=fork-only")
main = main.replace("USERNS_TASK_ACTIVE: VM-only task stage; fork/exec/other namespace integration pending",
                    "USERNS_FORK_ACTIVE: VM-only fork stage; exec/other namespace integration pending")
main = main.replace('MODULE_DESCRIPTION("VM-only 6.18 user namespace task lifecycle experiment");',
                    'MODULE_DESCRIPTION("VM-only 6.18 user namespace fork/credential lifecycle experiment");')
(out / "main.c").write_text(main)

cred = (kernel / "kernel/cred.c").read_text()
body = cred[cred.index("int copy_creds("):cred.index("static bool cred_cap_issubset(")]
body, count = re.subn(r'\t\tkdebug\("share_creds\(.*?;\n', "", body, flags=re.S)
if count != 1:
    raise SystemExit("unexpected credential debug macro")
body = body.replace("set_cred_ucounts(new)", "ds_task_set_ucounts(new)")
includes = '''// SPDX-License-Identifier: GPL-2.0-or-later
/* Native prepared 6.18.21 copy_creds, compiled with USER_NS mappings. */
#include <linux/cred.h>
#include <linux/security.h>
#include <linux/sched/task.h>
#include <linux/user_namespace.h>
#include <linux/key.h>
#include <linux/key-type.h>
#include <linux/keyctl.h>
extern int install_thread_keyring_to_cred(struct cred *);
extern int ds_task_set_ucounts(struct cred *);
'''
(out / "fork-credentials.c").write_text(includes + body)
make = (source / "Makefile").read_text().replace("ds_userns_task_test", "ds_userns_fork_test")
make = make.replace("main.o user_namespace.o", "main.o fork-credentials.o user_namespace.o")
(out / "Makefile").write_text(make)
print("Prepared VM-only ordinary fork/threads; exec and new namespace paths still blocked")
