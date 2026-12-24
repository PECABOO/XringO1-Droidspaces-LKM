// SPDX-License-Identifier: GPL-2.0-only
/*
 * v1.2.5 fix B: LKM-side NULL guards for cgroup rstat.
 *
 * Two field cold resets (15:12 and 16:49 on 2026-12-08) crashed with a
 * semantically identical Oops inside css_rstat_flush():
 *
 *	Unable to handle kernel NULL pointer dereference at virtual address 0x20
 *	ESR = 0x96000005, FSC = 0x05 level 1 translation fault, WnR = 0
 *	Workqueue: cgroup_release css_release_work_fn
 *	pc : css_rstat_flush+0x4f8/0x4f8	lr : css_rstat_flush+0x158/0x4f8
 *	x0 = 0, x2 = 7
 *	Code: 54000081 1400000c d4210000 14000005 (f940118a)
 *
 * 0xf940118a = `ldr x10, [x12, #0x20]` with x12 == 0, i.e. the load of
 * css->rstat_cpu (struct cgroup_subsys_state +0x20 per the device BTF) with a
 * NULL `struct cgroup_subsys_state *`.  The flush *argument* is excluded (the
 * function dereferences css->cgroup/+0x00 and css->ss/+0x08 before anything
 * else); the NULL pointer comes out of rstat's own bookkeeping through the two
 * unguarded css_rstat_cpu() call sites:
 *
 *	A) rstat.c:307 css_rstat_updated_list(): a *nextp == NULL in the
 *	   parent-terminated ->updated_children walk (~60%),
 *	B) rstat.c:132 __css_process_update_tree() reached via the per-cpu
 *	   backlog llist with rstatc->owner == NULL (~30%).
 *
 * A css whose css_rstat_exit() already freed ->rstat_cpu (NULL) makes
 * per_cpu_ptr(NULL) resolve to __per_cpu_offset[cpu]; reading garbage there
 * yields updated_next == 0 and the very next iteration dereferences NULL.
 *
 * This file transcribes the native 6.18.21 implementation (kernel-src/
 * kernel/cgroup/rstat.c, the device build has no vendor patch there) and
 * installs entry replacements for css_rstat_flush() and css_rstat_updated()
 * via the v35 typeid-aware inline hook engine.  The guards convert the fatal
 * Oops (panic_on_oops=1 -> cold reset) into a pr_warn_ratelimited plus a
 * hit counter, exactly as rstat-fix-proposal.patch proposes for the in-tree
 * copy; all normal (well-formed tree) paths take the native shape.
 *
 * Guard placement notes:
 * - css_release_work_fn() sets CSS_RELEASED *before* calling
 *   css_rstat_flush(css), so the flush root is NEVER skipped for being
 *   released: that is the required native release path.  CSS_RELEASED is only
 *   intercepted for css's *encountered inside* the update tree/backlog, whose
 *   ->rstat_cpu may already be freed.
 * - css_rstat_updated() guards a NULL css (css_is_self would fault at +0x00),
 *   a released css and a css with ->rstat_cpu == NULL before touching any
 *   per-cpu state.
 */
#define pr_fmt(fmt) "droidspaces_ns: " fmt
#include "kernel/cgroup/cgroup-internal.h"

#include <linux/sched/cputime.h>
#include <linux/bpf.h>
#include <trace/events/cgroup.h>

/*
 * Static state of the native rstat.c.  Both symbols are visible in the device
 * kernel's /proc/kallsyms ('b' rstat_base_lock, 'd' rstat_backlog_list) and
 * are resolved by the KallRecon loader like the other internal imports.
 */
extern spinlock_t rstat_base_lock;
DECLARE_PER_CPU(struct llist_head, rstat_backlog_list);

/* The native __weak BPF hook; present in /proc/kallsyms ('W'). */
extern void bpf_rstat_flush(struct cgroup *cgrp, struct cgroup *parent,
			    int cpu);

/* Guard hit counters; incremented before printing, so every hit is counted
 * even when the ratelimiter suppresses the line. */
static atomic64_t ds_rstat_flush_null_css;
static atomic64_t ds_rstat_updated_null_css;
static atomic64_t ds_rstat_updated_released_css;
static atomic64_t ds_rstat_backlog_owner_null;
static atomic64_t ds_rstat_walk_null_link;
static atomic64_t ds_rstat_push_null_css;
static atomic64_t ds_rstat_pos_released_css;
static atomic64_t ds_rstat_pos_invalid_css;
static atomic64_t ds_rstat_null_rstat_cpu;

/* Dump all counters; exported for diagnostics tooling. */
void ds_rstat_guard_dump(void)
{
	pr_info("rstat guard counters: flush_null_css=%lld updated_null_css=%lld updated_released=%lld backlog_owner_null=%lld walk_null_link=%lld push_null_css=%lld pos_released=%lld pos_invalid=%lld null_rstat_cpu=%lld\n",
		atomic64_read(&ds_rstat_flush_null_css),
		atomic64_read(&ds_rstat_updated_null_css),
		atomic64_read(&ds_rstat_updated_released_css),
		atomic64_read(&ds_rstat_backlog_owner_null),
		atomic64_read(&ds_rstat_walk_null_link),
		atomic64_read(&ds_rstat_push_null_css),
		atomic64_read(&ds_rstat_pos_released_css),
		atomic64_read(&ds_rstat_pos_invalid_css),
		atomic64_read(&ds_rstat_null_rstat_cpu));
}

/* Deferred warning recorded inside an IRQ-disabled rstat lock and emitted
 * only after spin_unlock_irq() re-enables local IRQs. */
struct ds_rstat_pending {
	const char *site;
	u64 total;
};

static void ds_rstat_warn(const char *site, int cpu, u64 total)
{
	pr_warn_ratelimited("rstat guard %s: inconsistent rstat css rejected on cpu=%d, total_hits=%llu; oops suppressed\n",
			    site, cpu, total);
}

static void ds_rstat_record(struct ds_rstat_pending *pend, const char *site,
			    atomic64_t *ctr)
{
	u64 total = atomic64_add_return(1, ctr);

	if (pend && !pend->site) {
		pend->site = site;
		pend->total = total;
	}
}

static void ds_rstat_hit(const char *site, int cpu, atomic64_t *ctr)
{
	u64 total = atomic64_add_return(1, ctr);

	if (!irqs_disabled())
		ds_rstat_warn(site, cpu, total);
}

/* kernel/cgroup/rstat.c:36 */
static inline bool ds_css_uses_rstat(struct cgroup_subsys_state *css)
{
	return css_is_self(css) || (css->ss && css->ss->css_rstat_flush != NULL);
}

/* kernel/cgroup/rstat.c:42 */
static inline struct css_rstat_cpu *ds_css_rstat_cpu(
		struct cgroup_subsys_state *css, int cpu)
{
	struct css_rstat_cpu __percpu *rstat_cpu = READ_ONCE(css->rstat_cpu);

	if (unlikely(!rstat_cpu))
		return NULL;
	return per_cpu_ptr(rstat_cpu, cpu);
}

/* kernel/cgroup/rstat.c:51 */
static inline struct cgroup_rstat_base_cpu *ds_cgroup_rstat_base_cpu(
		struct cgroup *cgrp, int cpu)
{
	struct cgroup_rstat_base_cpu __percpu *base_cpu =
		READ_ONCE(cgrp->rstat_base_cpu);

	if (unlikely(!base_cpu))
		return NULL;
	return per_cpu_ptr(base_cpu, cpu);
}

/* kernel/cgroup/rstat.c:56 */
static inline spinlock_t *ds_ss_rstat_lock(struct cgroup_subsys *ss)
{
	if (ss)
		return &ss->rstat_ss_lock;

	return &rstat_base_lock;
}

/* kernel/cgroup/rstat.c:65 */
static inline struct llist_head *ds_ss_lhead_cpu(struct cgroup_subsys *ss,
						 int cpu)
{
	if (ss) {
		struct llist_head __percpu *lhead = READ_ONCE(ss->lhead);

		if (unlikely(!lhead))
			return NULL;
		return per_cpu_ptr(lhead, cpu);
	}
	return per_cpu_ptr(&rstat_backlog_list, cpu);
}

/*
 * kernel/cgroup/rstat.c:128 __css_process_update_tree(), with a NULL guard on
 * the walk head (candidate B, defense in depth behind the backlog guard).
 */
static void ds_css_update_tree(struct cgroup_subsys_state *css, int cpu,
			       struct ds_rstat_pending *pend)
{
	/* put @css and all ancestors on the corresponding updated lists */
	while (true) {
		struct css_rstat_cpu *rstatc;
		struct cgroup_subsys_state *parent;
		struct css_rstat_cpu *prstatc;

		if (unlikely(!css)) {
			ds_rstat_record(pend, "update_tree_null_css",
					&ds_rstat_backlog_owner_null);
			return;
		}

		rstatc = ds_css_rstat_cpu(css, cpu);
		if (unlikely(!rstatc)) {
			ds_rstat_record(pend, "update_tree_null_rstat_cpu",
					&ds_rstat_null_rstat_cpu);
			return;
		}
		parent = css->parent;

		/*
		 * Both additions and removals are bottom-up.  If a cgroup
		 * is already in the tree, all ancestors are.
		 */
		if (rstatc->updated_next)
			break;

		/* Root has no parent to link it to, but mark it busy */
		if (!parent) {
			rstatc->updated_next = css;
			break;
		}

		prstatc = ds_css_rstat_cpu(parent, cpu);
		if (unlikely(!prstatc)) {
			ds_rstat_record(pend, "update_tree_parent_null_rstat_cpu",
					&ds_rstat_null_rstat_cpu);
			return;
		}
		rstatc->updated_next = prstatc->updated_children;
		prstatc->updated_children = css;

		css = parent;
	}
}

/* kernel/cgroup/rstat.c:157 css_process_update_tree(), with the owner NULL
 * guard (candidate B: a stale/zeroed per-cpu backlog node). */
static void ds_css_process_update_tree(struct cgroup_subsys *ss, int cpu,
				       struct ds_rstat_pending *pend)
{
	struct llist_head *lhead = ds_ss_lhead_cpu(ss, cpu);
	struct llist_node *lnode;

	if (unlikely(!lhead)) {
		ds_rstat_record(pend, "process_tree_null_lhead",
				&ds_rstat_null_rstat_cpu);
		return;
	}

	while ((lnode = llist_del_first_init(lhead))) {
		struct css_rstat_cpu *rstatc;
		struct cgroup_subsys_state *owner;

		rstatc = container_of(lnode, struct css_rstat_cpu, lnode);
		owner = rstatc->owner;

		if (unlikely(!owner)) {
			ds_rstat_record(pend, "backlog_owner_null",
					&ds_rstat_backlog_owner_null);
			continue;
		}

		ds_css_update_tree(owner, cpu, pend);
	}
}

/*
 * kernel/cgroup/rstat.c:192 css_rstat_push_children(), with guards against
 * NULL links inside the ->updated_children / ->updated_next chains (native
 * would fault at css + 0x20 or 0xc8).
 */
static struct cgroup_subsys_state *ds_css_rstat_push_children(
		struct cgroup_subsys_state *head,
		struct cgroup_subsys_state *child, int cpu,
		struct ds_rstat_pending *pend)
{
	struct cgroup_subsys_state *cnext = child;	/* Next head of child css level */
	struct cgroup_subsys_state *ghead = NULL;	/* Head of grandchild css level */
	struct cgroup_subsys_state *parent, *grandchild;
	struct css_rstat_cpu *crstatc;

	child->rstat_flush_next = NULL;

	/*
	 * The subsystem rstat lock must be held for the whole duration from
	 * here as the rstat_flush_next list is being constructed to when
	 * it is consumed later in css_rstat_flush().
	 */
	lockdep_assert_held(ds_ss_rstat_lock(head->ss));

next_level:
	while (cnext) {
		child = cnext;
		cnext = child->rstat_flush_next;
		parent = child->parent;

		/* updated_next is parent cgroup terminated if !NULL */
		while (child != parent) {
			crstatc = ds_css_rstat_cpu(child, cpu);
			if (unlikely(!crstatc)) {
				ds_rstat_record(pend, "push_null_rstat_cpu",
						&ds_rstat_null_rstat_cpu);
				break;
			}
			child->rstat_flush_next = head;
			head = child;
			grandchild = crstatc->updated_children;
			if (unlikely(!grandchild)) {
				ds_rstat_record(pend, "push_null_grandchild",
						&ds_rstat_push_null_css);
			} else if (grandchild != child) {
				/* Push the grand child to the next level */
				crstatc->updated_children = child;
				grandchild->rstat_flush_next = ghead;
				ghead = grandchild;
			}
			child = crstatc->updated_next;
			if (unlikely(!child && parent)) {
				/* A truncated chain: stop instead of dereferencing
				 * child->rstat_flush_next in the loop header. */
				ds_rstat_record(pend, "push_null_child",
						&ds_rstat_walk_null_link);
				break;
			}
			crstatc->updated_next = NULL;
		}
	}

	if (ghead) {
		cnext = ghead;
		ghead = NULL;
		goto next_level;
	}
	return head;
}

/*
 * kernel/cgroup/rstat.c:281 css_rstat_updated_list(), with the *nextp == NULL
 * guard (candidate A, the primary fault site).  Returning NULL is the
 * function's existing "subtree not on list" contract, so the caller's loop
 * and __css_rstat_unlock() behave exactly as for an empty list and no lock is
 * leaked (the guard sits inside the already-locked region).
 */
static struct cgroup_subsys_state *ds_css_rstat_updated_list(
		struct cgroup_subsys_state *root, int cpu,
		struct ds_rstat_pending *pend)
{
	struct css_rstat_cpu *rstatc = ds_css_rstat_cpu(root, cpu);
	struct cgroup_subsys_state *head = NULL, *parent, *child;

	ds_css_process_update_tree(root->ss, cpu, pend);

	if (unlikely(!rstatc)) {
		ds_rstat_record(pend, "updated_list_root_null_rstat_cpu",
				&ds_rstat_null_rstat_cpu);
		return NULL;
	}

	/* Return NULL if this subtree is not on-list */
	if (!rstatc->updated_next)
		return NULL;

	/*
	 * Unlink @root from its parent. As the updated_children list is
	 * singly linked, we have to walk it to find the removal point.
	 */
	parent = root->parent;
	if (parent) {
		struct css_rstat_cpu *prstatc;
		struct cgroup_subsys_state **nextp;

		prstatc = ds_css_rstat_cpu(parent, cpu);
		if (unlikely(!prstatc)) {
			ds_rstat_record(pend, "updated_list_parent_null_rstat_cpu",
					&ds_rstat_null_rstat_cpu);
			return NULL;
		}
		nextp = &prstatc->updated_children;
		while (*nextp != root) {
			struct css_rstat_cpu *nrstatc;

			/* Guard (candidate A): a NULL link in a documented
			 * parent-terminated chain is a torn-down css. */
			if (unlikely(!*nextp)) {
				ds_rstat_record(pend, "updated_children_null_link",
						&ds_rstat_walk_null_link);
				return NULL;
			}
			nrstatc = ds_css_rstat_cpu(*nextp, cpu);
			if (unlikely(!nrstatc)) {
				ds_rstat_record(pend, "updated_list_next_null_rstat_cpu",
						&ds_rstat_null_rstat_cpu);
				return NULL;
			}
			WARN_ON_ONCE(*nextp == parent);
			nextp = &nrstatc->updated_next;
		}
		*nextp = rstatc->updated_next;
	}

	rstatc->updated_next = NULL;

	/* Push @root to the list first before pushing the children */
	head = root;
	root->rstat_flush_next = NULL;
	child = rstatc->updated_children;
	rstatc->updated_children = root;
	if (child && child != root)
		head = ds_css_rstat_push_children(head, child, cpu, pend);

	return head;
}

/* kernel/cgroup/rstat.c:362 __css_rstat_lock() */
static inline void ds_css_rstat_lock(struct cgroup_subsys_state *css,
				     int cpu_in_loop)
{
	struct cgroup *cgrp = css->cgroup;
	spinlock_t *lock;
	bool contended;

	lock = ds_ss_rstat_lock(css->ss);
	contended = !spin_trylock_irq(lock);
	if (contended) {
		trace_cgroup_rstat_lock_contended(cgrp, cpu_in_loop, contended);
		spin_lock_irq(lock);
	}
	trace_cgroup_rstat_locked(cgrp, cpu_in_loop, contended);
}

/* kernel/cgroup/rstat.c:380 __css_rstat_unlock() */
static inline void ds_css_rstat_unlock(struct cgroup_subsys_state *css,
				       int cpu_in_loop)
{
	struct cgroup *cgrp = css->cgroup;
	spinlock_t *lock;

	lock = ds_ss_rstat_lock(css->ss);
	trace_cgroup_rstat_unlock(cgrp, cpu_in_loop, false);
	spin_unlock_irq(lock);
}

/* kernel/cgroup/rstat.c:518 cgroup_base_stat_add() */
static void ds_cgroup_base_stat_add(struct cgroup_base_stat *dst_bstat,
				    struct cgroup_base_stat *src_bstat)
{
	dst_bstat->cputime.utime += src_bstat->cputime.utime;
	dst_bstat->cputime.stime += src_bstat->cputime.stime;
	dst_bstat->cputime.sum_exec_runtime +=
		src_bstat->cputime.sum_exec_runtime;
	dst_bstat->ntime += src_bstat->ntime;
}

/* kernel/cgroup/rstat.c:527 cgroup_base_stat_sub() */
static void ds_cgroup_base_stat_sub(struct cgroup_base_stat *dst_bstat,
				    struct cgroup_base_stat *src_bstat)
{
	dst_bstat->cputime.utime -= src_bstat->cputime.utime;
	dst_bstat->cputime.stime -= src_bstat->cputime.stime;
	dst_bstat->cputime.sum_exec_runtime -=
		src_bstat->cputime.sum_exec_runtime;
	dst_bstat->ntime -= src_bstat->ntime;
}

/* kernel/cgroup/rstat.c:537 cgroup_base_stat_flush().  @cgrp is guarded by the
 * caller (a NULL pos->cgroup never reaches the +0x390 rstat_base_cpu load). */
static void ds_cgroup_base_stat_flush(struct cgroup *cgrp, int cpu,
				      struct ds_rstat_pending *pend)
{
	struct cgroup_rstat_base_cpu *rstatbc = ds_cgroup_rstat_base_cpu(cgrp, cpu);
	struct cgroup *parent = cgroup_parent(cgrp);
	struct cgroup_rstat_base_cpu *prstatbc;
	struct cgroup_base_stat delta;
	unsigned seq;

	/* Root-level stats are sourced from system-wide CPU stats */
	if (!parent)
		return;

	if (unlikely(!rstatbc)) {
		ds_rstat_record(pend, "base_stat_null_rstat_base_cpu",
				&ds_rstat_null_rstat_cpu);
		return;
	}

	/* fetch the current per-cpu values */
	do {
		seq = __u64_stats_fetch_begin(&rstatbc->bsync);
		delta = rstatbc->bstat;
	} while (__u64_stats_fetch_retry(&rstatbc->bsync, seq));

	/* propagate per-cpu delta to cgroup and per-cpu global statistics */
	ds_cgroup_base_stat_sub(&delta, &rstatbc->last_bstat);
	ds_cgroup_base_stat_add(&cgrp->bstat, &delta);
	ds_cgroup_base_stat_add(&rstatbc->last_bstat, &delta);
	ds_cgroup_base_stat_add(&rstatbc->subtree_bstat, &delta);

	/* propagate cgroup and per-cpu global delta to parent (unless root) */
	if (cgroup_parent(parent)) {
		delta = cgrp->bstat;
		ds_cgroup_base_stat_sub(&delta, &cgrp->last_bstat);
		ds_cgroup_base_stat_add(&parent->bstat, &delta);
		ds_cgroup_base_stat_add(&cgrp->last_bstat, &delta);

		prstatbc = ds_cgroup_rstat_base_cpu(parent, cpu);
		if (unlikely(!prstatbc)) {
			ds_rstat_record(pend,
					"base_stat_parent_null_rstat_base_cpu",
					&ds_rstat_null_rstat_cpu);
			return;
		}
		delta = rstatbc->subtree_bstat;
		ds_cgroup_base_stat_sub(&delta, &rstatbc->last_subtree_bstat);
		ds_cgroup_base_stat_add(&prstatbc->subtree_bstat, &delta);
		ds_cgroup_base_stat_add(&rstatbc->last_subtree_bstat, &delta);
	}
}

/*
 * kernel/cgroup/rstat.c:400 css_rstat_flush(), transcribed with the guards.
 * The replacement must keep the exact native prototype so the module's kCFI
 * typeid matches the kernel's for every (direct and BPF kfunc) caller.
 */
void ds_css_rstat_flush(struct cgroup_subsys_state *css)
{
	int cpu;
	bool is_self;

	/* Guard: native css_is_self() dereferences css->cgroup (+0x00) first;
	 * a NULL css or NULL css->cgroup would fault before rstat is entered. */
	if (unlikely(!css || !css->cgroup)) {
		ds_rstat_hit("flush_null_css", -1, &ds_rstat_flush_null_css);
		return;
	}

	/* NOTE: css_release_work_fn() sets CSS_RELEASED *before* the flush, so
	 * the flush root is deliberately NOT skipped for being released. */

	is_self = css_is_self(css);

	/*
	 * Since bpf programs can call this function, prevent access to
	 * uninitialized rstat pointers.
	 */
	if (!ds_css_uses_rstat(css))
		return;

	might_sleep();
	for_each_possible_cpu(cpu) {
		struct cgroup_subsys_state *pos;
		struct ds_rstat_pending pend = { };

		/* Reacquire for each CPU to avoid disabling IRQs too long */
		ds_css_rstat_lock(css, cpu);
		pos = ds_css_rstat_updated_list(css, cpu, &pend);
		for (; pos; pos = pos->rstat_flush_next) {
			/* Guards: a css inside the flushed subtree whose
			 * release already started (or whose rstat state is
			 * gone) must not be flushed - and, with
			 * css->rstat_cpu freed, css_rstat_cpu(pos, cpu) inside
			 * the callbacks resolves to garbage percpu memory that
			 * produced the field NULLs in the first place. */
			if (unlikely(!pos->cgroup || (!pos->ss && !is_self))) {
				ds_rstat_record(&pend, "pos_invalid_css",
						&ds_rstat_pos_invalid_css);
				continue;
			}
			if (unlikely(pos != css && (pos->flags & CSS_RELEASED))) {
				ds_rstat_record(&pend, "pos_released_css",
						&ds_rstat_pos_released_css);
				continue;
			}
			if (is_self) {
				ds_cgroup_base_stat_flush(pos->cgroup, cpu, &pend);
				bpf_rstat_flush(pos->cgroup,
						cgroup_parent(pos->cgroup), cpu);
			} else {
				if (unlikely(!pos->ss->css_rstat_flush)) {
					ds_rstat_record(&pend, "pos_null_flush_cb",
							&ds_rstat_pos_invalid_css);
					continue;
				}
				pos->ss->css_rstat_flush(pos, cpu);
			}
		}
		ds_css_rstat_unlock(css, cpu);
		if (unlikely(pend.site))
			ds_rstat_warn(pend.site, cpu, pend.total);
		if (!cond_resched())
			cpu_relax();
	}
}

/*
 * kernel/cgroup/rstat.c:70 css_rstat_updated(), transcribed with the guards.
 * Guarded before any dereference: css_is_self() would fault at +0x00 and
 * css->ss at +0x08 for a NULL css.
 */
void ds_css_rstat_updated(struct cgroup_subsys_state *css, int cpu)
{
	struct llist_head *lhead;
	struct css_rstat_cpu *rstatc;
	struct llist_node *self;

	/* Guard: NULL css or NULL css->cgroup on the update path. */
	if (unlikely(!css || !css->cgroup)) {
		ds_rstat_hit("updated_null_css", cpu,
			     &ds_rstat_updated_null_css);
		return;
	}

	/* Guard: a css in (or past) release whose ->rstat_cpu was already
	 * freed by css_rstat_exit() must not be re-linked into the per-cpu
	 * backlog; per_cpu_ptr(NULL) would read garbage and poison the very
	 * walk that faults in css_rstat_flush(). */
	if (unlikely(css->flags & CSS_RELEASED)) {
		ds_rstat_hit("updated_released_css", cpu,
			     &ds_rstat_updated_released_css);
		return;
	}

	/*
	 * Since bpf programs can call this function, prevent access to
	 * uninitialized rstat pointers.
	 */
	if (!ds_css_uses_rstat(css))
		return;

	lockdep_assert_preemption_disabled();

	/*
	 * For archs withnot nmi safe cmpxchg or percpu ops support, ignore
	 * the requests from nmi context.
	 */
	if ((!IS_ENABLED(CONFIG_ARCH_HAVE_NMI_SAFE_CMPXCHG) ||
	     !IS_ENABLED(CONFIG_ARCH_HAS_NMI_SAFE_THIS_CPU_OPS)) && in_nmi())
		return;

	rstatc = ds_css_rstat_cpu(css, cpu);
	if (unlikely(!rstatc)) {
		ds_rstat_hit("updated_null_rstat_cpu", cpu,
			     &ds_rstat_null_rstat_cpu);
		return;
	}
	/*
	 * If already on list return. This check is racy and smp_mb() is needed
	 * to pair it with the smp_mb() in css_process_update_tree() if the
	 * guarantee that the updated stats are visible to concurrent flusher is
	 * needed.
	 */
	if (llist_on_list(&rstatc->lnode))
		return;

	lhead = ds_ss_lhead_cpu(css->ss, cpu);
	if (unlikely(!lhead)) {
		ds_rstat_hit("updated_null_lhead", cpu,
			     &ds_rstat_null_rstat_cpu);
		return;
	}

	/*
	 * This function can be renentered by irqs and nmis for the same cgroup
	 * and may try to insert the same per-cpu lnode into the llist. Note
	 * that llist_add() does not protect against such scenarios. In addition
	 * this same per-cpu lnode can be modified through init_llist_node()
	 * from css_rstat_flush() running on a different CPU.
	 *
	 * To protect against such stacked contexts of irqs/nmis, we use the
	 * fact that lnode points to itself when not on a list and then use
	 * try_cmpxchg() to atomically set to NULL to select the winner
	 * which will call llist_add(). The losers can assume the insertion is
	 * successful and the winner will eventually add the per-cpu lnode to
	 * the llist.
	 *
	 * Please note that we can not use this_cpu_cmpxchg() here as on some
	 * archs it is not safe against modifications from multiple CPUs.
	 */
	self = &rstatc->lnode;
	if (!try_cmpxchg(&rstatc->lnode.next, &self, NULL))
		return;

	llist_add(&rstatc->lnode, lhead);
}
