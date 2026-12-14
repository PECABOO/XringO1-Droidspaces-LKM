#!/usr/bin/env python3
"""Prepare a VM-only task integration stage. This is not a device sandbox."""
import os
from pathlib import Path
import re

root = Path(__file__).resolve().parent
out = root / 'userns-task'
out.mkdir(exist_ok=True)
core = root / 'userns-core'
reference = root.parent / 'Droidspaces-LKM/src/userns'
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)

for name in ('user_namespace.c', 'names.h', 'test.h'):
    (out / name).write_bytes((core / name).read_bytes())
text = (out / 'names.h').read_text().replace('#define init_ucounts ds_un_init_ucounts\n', '')
(out / 'names.h').write_text(text)
text = (out / 'user_namespace.c').read_text()
text = text.replace('} while (ns_ref_put(parent));',
                    '} while (parent != &init_user_ns && ns_ref_put(parent));')
(out / 'user_namespace.c').write_text(text)

# Existing initial-namespace objects have no USER_NS reference to release.
header = (kernel / 'include/linux/user_namespace.h').read_text()
header = header.replace('if (ns)\n\t\tns_ref_inc(ns);',
                        'if (ns && ns != &init_user_ns)\n\t\tns_ref_inc(ns);')
header = header.replace('if (ns && ns_ref_put(ns))',
                        'if (ns && ns != &init_user_ns && ns_ref_put(ns))')
compat = out / 'compat/linux'
compat.mkdir(parents=True, exist_ok=True)
(compat / 'user_namespace.h').write_text(header)

names = (reference / 'live-names.h').read_text()
# UTS/mount/exec integration belongs to the later combined namespace build.
names = names[:names.index('#define put_fs_context')]
(out / 'live-names.h').write_text(names)
(out / 'credentials.c').write_bytes((reference / 'credentials.c').read_bytes())

ucount = (kernel / 'kernel/ucount.c').read_text()
first = ucount.index('#ifdef CONFIG_SYSCTL\nstatic struct ctl_table_set *')
last = ucount.index('static struct ucounts *find_ucounts')
ucount = ucount[:first] + ucount[last:]
ucount = ucount[:ucount.index('static __init int user_namespace_sysctl_init(void)')]
ucount = ucount.replace('static DEFINE_SPINLOCK(ucounts_lock);',
                        'extern spinlock_t ucounts_lock;')
ucount = re.sub(r'static struct hlist_nulls_head ucounts_hashtable\[[^;]+;',
               'extern struct hlist_nulls_head ucounts_hashtable[1 << UCOUNTS_HASHTABLE_BITS];', ucount)
# Keep the native initial ucount object in the shared hash table.
start = ucount.index('struct ucounts init_ucounts =')
end = ucount.index('\n};', start) + len('\n};')
ucount = ucount[:start] + 'extern struct ucounts init_ucounts;' + ucount[end:]
(out / 'ucount.c').write_text(ucount)

proc = (reference / 'live-proc.c').read_text().replace('#include "live.h"', '#include "task.h"')
(out / 'proc.c').write_text(proc)
(out / 'identity.c').write_bytes((reference / 'live-syscalls.c').read_bytes())

# CONFIG_USER_NS=n inlines identity mappings into the original syscalls.
# Compile the native 6.18 implementations with namespace mappings enabled.
sys = (kernel / 'kernel/sys.c').read_text()
body = sys[sys.index('long __sys_setregid('):sys.index('#endif /* CONFIG_MULTIUSER */')]
setters = ('setregid', 'setgid', 'setreuid', 'setuid', 'setresuid', 'getresuid',
           'setresgid', 'getresgid', 'setfsuid', 'setfsgid')
for name in setters:
    body = re.sub(r'(SYSCALL_DEFINE\d\()' + name + r'\b', r'\1ds_' + name, body)
    body = re.sub(r'\b__sys_' + name + r'\b', 'ds_task_' + name, body)
body = body.replace('set_cred_ucounts(new)', 'ds_task_set_ucounts(new)')
includes = '''// SPDX-License-Identifier: GPL-2.0
/* Native 6.18 identity conversion, VM-only task experiment. */
#include <linux/cred.h>
#include <linux/security.h>
#include <linux/syscalls.h>
#include <linux/user_namespace.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>
#include <trace/hooks/sys.h>
extern int ds_task_set_ucounts(struct cred *);
'''
(out / 'setids.c').write_text(includes + body)

groups = (kernel / 'kernel/groups.c').read_text()
helpers = groups[groups.index('static int groups_to_user'):groups.index('static int gid_cmp')]
body = groups[groups.index('SYSCALL_DEFINE2(getgroups'):groups.index('/*\n * Check whether')]
for name in ('getgroups', 'setgroups'):
    body = body.replace('SYSCALL_DEFINE2(' + name + ',', 'SYSCALL_DEFINE2(ds_' + name + ',')
body = re.sub(r'\bmay_setgroups\b', 'ds_task_may_setgroups', body)
(out / 'groups.c').write_text(includes + helpers + body)

capabilities = (kernel / 'security/commoncap.c').read_text()
start = capabilities.index('static inline void cap_emulate_setxuid(')
end = capabilities.index('\n/**', capabilities.index('int cap_task_fix_setuid(', start))
body = capabilities[start:end].replace('int cap_task_fix_setuid(', 'int ds_task_cap_fix_setuid(')
(out / 'capabilities.c').write_text(includes + '#include <linux/securebits.h>\n' + body)
print('Prepared VM-only credentials, 6.18 accounting, proc maps and identity syscalls')
