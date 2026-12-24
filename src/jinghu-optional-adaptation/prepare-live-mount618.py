#!/usr/bin/env python3
"""Generate the live 6.18 mount namespace core from the audited mnttree port."""
from pathlib import Path
import re

adaptation = Path(__file__).resolve().parent
source = adaptation / "userns-mnttree" / "mnttree.c"
destination = adaptation.parent / "Droidspaces-LKM" / "src" / "userns" / "live-mount-618.c"
text = source.read_text(encoding="utf-8")

text = text.replace('#include "mnttree.h"',
                    '''#include "live.h"
#include <linux/module.h>
#include <linux/kstrtox.h>
#include <linux/spinlock.h>
#include <linux/nsproxy.h>
#include <linux/pid.h>
#include <linux/sched/task.h>
extern const struct proc_ns_operations mntns_operations;
extern bool ds_userns_trace;
static void ds_userns_mnt_ns_release_raw(struct mnt_namespace *);

static DEFINE_SPINLOCK(ds_userns_trace_lock);
static struct mnt_namespace *ds_userns_trace_target;
static int ds_userns_trace_target_pid;

int ds_userns_trace_pid_set(const char *value, const struct kernel_param *param)
{
\tstruct mnt_namespace *new_ns = NULL, *old_ns;
\tstruct task_struct *task = NULL;
\tstruct pid *pid;
\tint host_pid, ret;
\tunsigned long flags;

\t(void)param;
\tret = kstrtoint(value, 0, &host_pid);
\tif (ret)
\t\treturn ret;
\tif (host_pid < 0)
\t\treturn -EINVAL;
\tif (host_pid) {
\t\tpid = find_get_pid(host_pid);
\t\tif (!pid)
\t\t\treturn -ESRCH;
\t\ttask = get_pid_task(pid, PIDTYPE_PID);
\t\tput_pid(pid);
\t\tif (!task)
\t\t\treturn -ESRCH;
\t\ttask_lock(task);
\t\tif (task->nsproxy && task->nsproxy->mnt_ns) {
\t\t\tnew_ns = task->nsproxy->mnt_ns;
\t\t\trefcount_inc(&new_ns->passive);
\t\t}
\t\ttask_unlock(task);
\t\tput_task_struct(task);
\t\tif (!new_ns)
\t\t\treturn -ESRCH;
\t}
\tspin_lock_irqsave(&ds_userns_trace_lock, flags);
\told_ns = ds_userns_trace_target;
\tWRITE_ONCE(ds_userns_trace_target, new_ns);
\tWRITE_ONCE(ds_userns_trace_target_pid, host_pid);
\tspin_unlock_irqrestore(&ds_userns_trace_lock, flags);
\tif (old_ns)
\t\tds_userns_mnt_ns_release(old_ns);
\tpr_info("trace target pid=%d mnt=%p\\n", host_pid, new_ns);
\treturn 0;
}

int ds_userns_trace_pid_get(char *buffer, const struct kernel_param *param)
{
\t(void)param;
\treturn scnprintf(buffer, PAGE_SIZE, "%d\\n",
\t\t\t READ_ONCE(ds_userns_trace_target_pid));
}

void ds_userns_trace_mnt(const char *event, struct mnt_namespace *ns)
{
\tstruct mnt_namespace *target;
\tunsigned long flags;

\tif (!READ_ONCE(ds_userns_trace) || !ns)
\t\treturn;
\tspin_lock_irqsave(&ds_userns_trace_lock, flags);
\ttarget = ds_userns_trace_target;
\tif (target == ns && !refcount_inc_not_zero(&target->passive))
\t\ttarget = NULL;
\tspin_unlock_irqrestore(&ds_userns_trace_lock, flags);
\tif (target != ns)
\t\treturn;
\tpr_info("trace mnt event=%s task=%d comm=%s ns=%p id=%llu refs=%d passive=%d mounts=%u root=%p\\n",
\t\tevent, current->pid, current->comm, ns,
\t\t(unsigned long long)ns->ns.ns_id, ns_ref_read(ns),
\t\trefcount_read(&ns->passive), ns->nr_mounts, ns->root);
\tds_userns_mnt_ns_release_raw(target);
}''')
text = text.replace("ds_mtt_", "ds_userns_")
text = re.sub(r"static atomic_t tree_objects = ATOMIC_INIT\(0\);\n"
              r"int ds_userns_live\(void\) \{ return atomic_read\(&tree_objects\); \}\n", "", text)
text = text.replace("\t\tif (ns->ns.ops == &ds_userns_operations) atomic_dec(&tree_objects);\n", "")
text = text.replace("\tatomic_inc(&tree_objects);\n", "")
text = text.replace("new_ns->ns.ops = &ds_userns_operations;", "new_ns->ns.ops = &mntns_operations;")
text = text.replace("static void ds_userns_mnt_ns_release(struct mnt_namespace *ns)\n{\n\t/* keep alive for {list,stat}mount() */",
                    "static void ds_userns_mnt_ns_release_raw(struct mnt_namespace *ns)\n{\n\t/* keep alive for {list,stat}mount() */")
text = text.replace("static void ds_userns_mnt_ns_release_raw(struct mnt_namespace *ns)\n{\n\t/* keep alive for {list,stat}mount() */\n\tif (ns && refcount_dec_and_test(&ns->passive)) {\n\t\tfsnotify_mntns_delete(ns);\n\t\tput_user_ns(ns->user_ns);\n\t\tkfree(ns);\n\t}\n}\n",
                    "static void ds_userns_mnt_ns_release_raw(struct mnt_namespace *ns)\n{\n\t/* keep alive for {list,stat}mount() */\n\tif (ns && refcount_dec_and_test(&ns->passive)) {\n\t\tfsnotify_mntns_delete(ns);\n\t\tput_user_ns(ns->user_ns);\n\t\tkfree(ns);\n\t}\n}\n\nvoid ds_userns_mnt_ns_release(struct mnt_namespace *ns)\n{\n\tds_userns_trace_mnt(\\\"passive-release\\\", ns);\n\tds_userns_mnt_ns_release_raw(ns);\n}\n")
text = text.replace("void ds_userns_namespace_unlock(void)\n{\n\tstruct hlist_head head;",
                    "void ds_userns_namespace_unlock(void)\n{\n\tstruct hlist_head head;")
text = text.replace("\tstruct mnt_namespace *ns = emptied_ns;\n\tLIST_HEAD(list);",
                    "\tstruct mnt_namespace *ns = emptied_ns;\n\tLIST_HEAD(list);\n\tds_userns_trace_mnt(\\\"namespace-unlock\\\", ns);")
text = text.replace("void ds_userns_free_mnt_ns(struct mnt_namespace *ns)\n{\n\tif (!is_anon_ns(ns))",
                    "void ds_userns_free_mnt_ns(struct mnt_namespace *ns)\n{\n\tds_userns_trace_mnt(\\\"free-mnt-ns\\\", ns);\n\tif (!is_anon_ns(ns))")
text = text.replace("\tif (likely(!(flags & CLONE_NEWNS))) {\n\t\tget_mnt_ns(ns);",
                    "\tif (likely(!(flags & CLONE_NEWNS))) {\n\t\tds_userns_trace_mnt(\\\"copy-share\\\", ns);\n\t\tget_mnt_ns(ns);")
text = text.replace("\tBUG_ON(!ns);\n\n\tif (likely(!(flags & CLONE_NEWNS))) {",
                    "\tBUG_ON(!ns);\n\tds_userns_trace_mnt(\\\"copy-request\\\", ns);\n\n\tif (likely(!(flags & CLONE_NEWNS))) {")
text = text.replace("void ds_userns_put_mnt_ns(struct mnt_namespace *ns)\n{\n\tif (!ns_ref_put(ns))",
                    "void ds_userns_put_mnt_ns(struct mnt_namespace *ns)\n{\n\tds_userns_trace_mnt(\\\"put-mnt-ns\\\", ns);\n\tif (!ns_ref_put(ns))")
text = text.replace("static void ds_userns_namespace_unlock(void);",
                    "void ds_userns_namespace_unlock(void);")
text = re.sub(r"\n\tif \(!IS_ERR\(new\) && ds_userns_fail_after_copy\(\)\) \{\n"
              r"\t\tguard\(mount_writer\)\(\);\n"
              r"\t\tumount_tree\(new, UMOUNT_SYNC\);\n"
              r"\t\tnew = ERR_PTR\(-ENOMEM\);\n"
              r"\t\}\n", "\n", text)
text = re.sub(r"\n\s*ds_userns_query_pause\([^;]+;", "", text)
text = re.sub(r"\nvoid ds_userns_passive_put\(struct mnt_namespace \*ns\) \{[^\n]*\}\n?\s*$", "\n", text)

for old, new in (
    ("static void ds_userns_mnt_ns_release(", "void ds_userns_mnt_ns_release("),
    ("static void ds_userns_mnt_ns_release_rcu(", "void ds_userns_mnt_ns_release_rcu("),
    ("static void ds_userns_mnt_ns_tree_remove(", "void ds_userns_mnt_ns_tree_remove("),
    ("static noinline void ds_userns_namespace_unlock(", "noinline void ds_userns_namespace_unlock("),
    ("static void ds_userns_free_mnt_ns(", "void ds_userns_free_mnt_ns("),
    ("static struct mnt_namespace *ds_userns_alloc_mnt_ns(", "struct mnt_namespace *ds_userns_alloc_mnt_ns("),
):
    text = text.replace(old, new)

text = text.replace("SYSCALL_DEFINE4(ds_userns_statmount,", "SYSCALL_DEFINE4(ds_statmount,")
text = text.replace("SYSCALL_DEFINE4(ds_userns_listmount,", "SYSCALL_DEFINE4(ds_listmount,")
text += """

bool ds_userns_mnt_may_suid(struct vfsmount *mnt)
{
\treturn !(mnt->mnt_flags & MNT_NOSUID) &&
\t       real_mount(mnt)->mnt_ns == current->nsproxy->mnt_ns &&
\t       current_in_userns(mnt->mnt_sb->s_user_ns);
}
"""
# The injected C lives inside a Python string. Emit real indentation and plain
# quote delimiters before handing the generated translation unit to Clang.
text = text.replace("\\t", "\t").replace('\\"', '"')
if "ds_userns_operations" in text or "tree_objects" in text or "ds_userns_query_pause" in text:
    raise SystemExit("test-only mount namespace state remains in generated source")
if "ds_userns_fail_after_copy" in text or "ds_userns_passive_put" in text:
    raise SystemExit("test-only fixture hook remains in generated source")
if "new_ns->ns.ops = &mntns_operations;" not in text:
    raise SystemExit("native mount namespace operations were not assigned")

destination.write_text(text, encoding="utf-8", newline="\n")
print(f"generated {destination} from {source}")
