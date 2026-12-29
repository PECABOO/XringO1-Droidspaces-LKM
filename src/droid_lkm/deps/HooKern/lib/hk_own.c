// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 dere3046
 */

#include <linux/errno.h>
#include <linux/list.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/types.h>

#include "hk_own.h"

struct hk_own_node {
	struct list_head list;
	struct hk_own_info info;
};

static bool hk_own_overlap(unsigned long a_start, size_t a_len,
			   unsigned long b_start, size_t b_len)
{
	unsigned long a_end = a_start + a_len;
	unsigned long b_end = b_start + b_len;

	return a_start < b_end && b_start < a_end;
}

static bool hk_own_range_ok(unsigned long start, size_t len)
{
	if (!len) {
		return false;
	}
	if (start + len < start) {
		return false;
	}
	return true;
}

void hk_own_table_init(struct hk_own_table *tbl)
{
	if (!tbl) {
		return;
	}
	INIT_LIST_HEAD(&tbl->head);
	spin_lock_init(&tbl->lock);
}

int hk_own_claim(struct hk_own_table *tbl, u32 kind, unsigned long start,
		 size_t len, const void *owner, const char *name,
		 struct hk_own_info *conflict)
{
	struct hk_own_node *ent;
	struct hk_own_node *node;
	unsigned long flags;

	if (!tbl || !owner || !hk_own_range_ok(start, len)) {
		return -EINVAL;
	}
	node = kzalloc(sizeof(*node), GFP_ATOMIC);
	if (!node) {
		return -ENOMEM;
	}
	node->info.kind = kind;
	node->info.state = HK_OWN_ACTIVE;
	node->info.start = start;
	node->info.len = len;
	node->info.owner = owner;
	node->info.name = name;

	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		if (ent->info.kind != kind) {
			continue;
		}
		if (!hk_own_overlap(start, len, ent->info.start, ent->info.len)) {
			continue;
		}
		if (conflict) {
			*conflict = ent->info;
		}
		spin_unlock_irqrestore(&tbl->lock, flags);
		kfree(node);
		return -EBUSY;
	}
	list_add(&node->list, &tbl->head);
	spin_unlock_irqrestore(&tbl->lock, flags);
	return 0;
}

int hk_own_begin_release(struct hk_own_table *tbl, u32 kind,
			 unsigned long start, const void *owner)
{
	struct hk_own_node *ent;
	unsigned long flags;

	if (!tbl || !owner) {
		return -EINVAL;
	}
	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		if (ent->info.kind != kind || ent->info.start != start) {
			continue;
		}
		if (ent->info.owner != owner) {
			spin_unlock_irqrestore(&tbl->lock, flags);
			return -EPERM;
		}
		if (ent->info.state == HK_OWN_RELEASING) {
			spin_unlock_irqrestore(&tbl->lock, flags);
			return -EBUSY;
		}
		/* keep node listed until finish to block concurrent claims */
		ent->info.state = HK_OWN_RELEASING;
		spin_unlock_irqrestore(&tbl->lock, flags);
		return 0;
	}
	spin_unlock_irqrestore(&tbl->lock, flags);
	return -ENOENT;
}

int hk_own_finish_release(struct hk_own_table *tbl, u32 kind,
			  unsigned long start, const void *owner)
{
	struct hk_own_node *ent;
	struct hk_own_node *found = NULL;
	unsigned long flags;

	if (!tbl || !owner) {
		return -EINVAL;
	}
	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		if (ent->info.kind != kind || ent->info.start != start) {
			continue;
		}
		if (ent->info.owner != owner) {
			spin_unlock_irqrestore(&tbl->lock, flags);
			return -EPERM;
		}
		found = ent;
		list_del(&ent->list);
		break;
	}
	spin_unlock_irqrestore(&tbl->lock, flags);
	if (!found) {
		return -ENOENT;
	}
	kfree(found);
	return 0;
}

int hk_own_query(struct hk_own_table *tbl, u32 kind, unsigned long start,
		 size_t len, struct hk_own_info *out)
{
	struct hk_own_node *ent;
	unsigned long flags;

	if (!tbl || !hk_own_range_ok(start, len)) {
		return -EINVAL;
	}
	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		if (ent->info.kind != kind) {
			continue;
		}
		if (!hk_own_overlap(start, len, ent->info.start, ent->info.len)) {
			continue;
		}
		if (out) {
			*out = ent->info;
		}
		spin_unlock_irqrestore(&tbl->lock, flags);
		return 0;
	}
	spin_unlock_irqrestore(&tbl->lock, flags);
	return -ENOENT;
}

unsigned int hk_own_pending(struct hk_own_table *tbl)
{
	struct hk_own_node *ent;
	unsigned long flags;
	unsigned int count = 0;

	if (!tbl) {
		return 0;
	}
	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		count++;
	}
	spin_unlock_irqrestore(&tbl->lock, flags);
	return count;
}

__nocfi int hk_own_audit(struct hk_own_table *tbl, hk_own_audit_fn cb, void *arg)
{
	struct hk_own_node *ent;
	struct hk_own_info info;
	unsigned long flags;
	int ret = 0;

	if (!tbl || !cb) {
		return -EINVAL;
	}
	spin_lock_irqsave(&tbl->lock, flags);
	list_for_each_entry(ent, &tbl->head, list) {
		info = ent->info;
		ret = cb(&info, arg);
		if (ret) {
			break;
		}
	}
	spin_unlock_irqrestore(&tbl->lock, flags);
	return ret;
}
