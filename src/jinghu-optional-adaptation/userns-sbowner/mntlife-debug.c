// SPDX-License-Identifier: GPL-2.0-only
/* Non-owning VM-only observations. Never acquire an extra userns reference. */
#include <linux/cred.h>
#include <linux/mm_types.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/user_namespace.h>
#include "mntlife.h"

#define SLOTS 512
static DEFINE_SPINLOCK(observation_lock);
static void *users[SLOTS], *creds[SLOTS], *mms[SLOTS];
static unsigned long dropped;

static void observe(void **array, void *object, bool add)
{
    unsigned long flags;
    unsigned i;
    spin_lock_irqsave(&observation_lock, flags);
    for (i = 0; i < SLOTS; ++i) {
        if ((!add && array[i] == object) || (add && !array[i])) {
            array[i] = add ? object : NULL;
            break;
        }
    }
    if (add && i == SLOTS) ++dropped;
    spin_unlock_irqrestore(&observation_lock, flags);
}
void ds_mnl_track_userns(struct user_namespace *ns, bool add) { observe(users, ns, add); }
void ds_mnl_track_cred(struct cred *cred, bool add) { observe(creds, cred, add); }
void ds_mnl_track_mm(struct mm_struct *mm, bool add) { observe(mms, mm, add); }

void ds_mnl_dump_refs(struct seq_file *seq)
{
    unsigned long flags;
    unsigned i, j;
    spin_lock_irqsave(&observation_lock, flags);
    for (i = 0; i < SLOTS; ++i) {
        struct user_namespace *ns = users[i];
        if (!ns) continue;
        seq_printf(seq, "observed-userns inum=%u refs=%u level=%u\n",
                   ns->ns.inum, ns_ref_read(ns), ns->level);
        for (j = 0; j < SLOTS; ++j) {
            struct cred *cred = creds[j];
            struct mm_struct *mm = mms[j];
            if (cred && cred->user_ns == ns)
                seq_printf(seq, " observed-cred refs=%ld uid=%u euid=%u\n",
                           atomic_long_read(&cred->usage), __kuid_val(cred->uid), __kuid_val(cred->euid));
            if (mm && mm->user_ns == ns)
                seq_printf(seq, " observed-mm users=%d count=%d\n",
                           atomic_read(&mm->mm_users), atomic_read(&mm->mm_count));
        }
    }
    if (dropped) seq_printf(seq, "observation-overflow=%lu\n", dropped);
    spin_unlock_irqrestore(&observation_lock, flags);
}
