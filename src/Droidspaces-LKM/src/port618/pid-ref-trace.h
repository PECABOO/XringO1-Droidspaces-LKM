/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_PORT618_PID_REF_TRACE_H
#define DS_PORT618_PID_REF_TRACE_H

#include <linux/pid_namespace.h>
#include <linux/sched.h>

extern bool ds_pid_ref_trace;

static inline struct pid_namespace *ds_pidns_get_trace(
	struct pid_namespace *ns, const char *caller)
{
	struct pid_namespace *result = ns;

	if (ns && ns != &init_pid_ns)
		ns_ref_inc(ns);

	if (unlikely(ds_pid_ref_trace && ns && ns != &init_pid_ns &&
	     READ_ONCE(ns->level) == 1))
		pr_info("PIDNS_REF_GET_CALL ns=%px ref=%u caller=%s task=%s/%d\n",
			ns, ns_ref_read(ns), caller, current->comm, current->pid);
	return result;
}

#define get_pid_ns(ns) ds_pidns_get_trace((ns), __func__)

#endif
