// SPDX-License-Identifier: GPL-2.0-only
#include <linux/slab.h>
#include <linux/rcupdate.h>
#include <linux/ipc.h>
#include <linux/msg.h>
#include <linux/proc_ns.h>
#include "ipc-backend.h"
#include "ipc-util.h"

static DEFINE_HASHTABLE(task_states, 8);
static DEFINE_SPINLOCK(task_states_lock);
atomic_t ds_ipc_task_live = ATOMIC_INIT(0);
bool ds_ipc_active;

struct ds_ipc_task *ds_ipc_task_find(struct task_struct *task)
{
	struct ds_ipc_task *state;
	unsigned long flags;
	if (likely(atomic_read_acquire(&ds_ipc_task_live) == 0))
		return NULL;
	spin_lock_irqsave(&task_states_lock, flags);
	hash_for_each_possible(task_states, state, node, (unsigned long)task) {
		if (state->task == task) {
			spin_unlock_irqrestore(&task_states_lock, flags);
			return state;
		}
	}
	spin_unlock_irqrestore(&task_states_lock, flags);
	return NULL;
}

void ds_ipc_task_install(struct ds_ipc_task *state, struct task_struct *task)
{
	unsigned long flags;

	/* Task state is keyed by @task and released from its exit path.
	 * Called either by @task itself (ds_ipc_task_get_current) or by its
	 * parent for a freshly forked TASK_NEW child before wake_up_new_task()
	 * (ds_kernel_clone).  Reject NULL pointers or an already-running
	 * foreign task whose exit path may race or have already passed.
	 */
	if (WARN_ON_ONCE(!state || !task))
		return;
	WARN_ON_ONCE(task != current && READ_ONCE(task->__state) != TASK_NEW);
	state->task = task;
	INIT_LIST_HEAD(&state->shm_clist);
	spin_lock_irqsave(&task_states_lock, flags);
	/* Publish non-zero count before exposing the entry so concurrent
	 * do_exit() can never skip the lock while an entry is live. */
	atomic_inc(&ds_ipc_task_live);
	smp_mb__after_atomic();
	hash_add(task_states, &state->node, (unsigned long)task);
	spin_unlock_irqrestore(&task_states_lock, flags);
}

struct ds_ipc_task *ds_ipc_task_get_current(void)
{
	struct ds_ipc_task *state = ds_ipc_task_find(current);
	if (state)
		return state;
	state = kzalloc(sizeof(*state), GFP_KERNEL_ACCOUNT);
	if (state)
		ds_ipc_task_install(state, current);
	return state;
}

void ds_ipc_task_release(struct task_struct *task)
{
	struct ds_ipc_task *state;
	unsigned long flags;
	if (likely(atomic_read_acquire(&ds_ipc_task_live) == 0))
		return;
	state = ds_ipc_task_find(task);
	if (!state)
		return;
	WARN_ON(state->undo_list || !list_empty(&state->shm_clist));
	spin_lock_irqsave(&task_states_lock, flags);
	hash_del(&state->node);
	atomic_dec(&ds_ipc_task_live);
	spin_unlock_irqrestore(&task_states_lock, flags);
	kfree(state);
}

int ds_ipc_backend_init(void)
{
	int ret = ns_common_init(&init_ipc_ns);
	if (ret) {
		pr_err("initial IPC ns_common_init failed: %d\n", ret);
		return ret;
	}
	ret = msg_init_ns(&init_ipc_ns);
	if (ret) {
		pr_err("initial message queue table initialization failed: %d\n", ret);
		return ret;
	}
	sem_init_ns(&init_ipc_ns);
	shm_init_ns(&init_ipc_ns);
	if (!setup_ipc_sysctls(&init_ipc_ns)) {
		pr_err("initial IPC sysctl registration failed\n");
		ret = -ENOMEM;
		goto fail;
	}
	ret = ds_mqueue_init();
	if (ret) {
		pr_err("POSIX mqueue namespace initialization failed: %d\n", ret);
		retire_ipc_sysctls(&init_ipc_ns);
		goto fail;
	}
	ret = ds_ipc_proc_init();
	if (ret) {
		pr_err("IPC proc namespace initialization failed: %d\n", ret);
		ds_mqueue_exit();
		retire_ipc_sysctls(&init_ipc_ns);
		goto fail;
	}
	return 0;
fail:
	sem_exit_ns(&init_ipc_ns);
	msg_exit_ns(&init_ipc_ns);
	shm_exit_ns(&init_ipc_ns);
	return ret;
}

void ds_ipc_backend_exit(void)
{
	ds_ipc_proc_exit();
	ds_mqueue_exit();
	retire_ipc_sysctls(&init_ipc_ns);
	sem_exit_ns(&init_ipc_ns);
	msg_exit_ns(&init_ipc_ns);
	shm_exit_ns(&init_ipc_ns);
	rcu_barrier();
	WARN_ON(!hash_empty(task_states));
}
