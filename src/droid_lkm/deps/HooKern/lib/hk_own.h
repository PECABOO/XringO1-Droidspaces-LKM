// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 dere3046
 */

#ifndef LKMHOOK_HK_OWN_H
#define LKMHOOK_HK_OWN_H

#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/types.h>

enum hk_own_kind {
	HK_OWN_TEXT = 0,
	HK_OWN_SLOT,
	HK_OWN_PAGE,
	HK_OWN_TRAMP,
	HK_OWN_CUSTOM,
};

enum hk_own_state {
	HK_OWN_ACTIVE = 0,
	HK_OWN_RELEASING,
};

struct hk_own_info {
	u32 kind;
	enum hk_own_state state;
	unsigned long start;
	size_t len;
	const void *owner;
	const char *name;
};

struct hk_own_table {
	struct list_head head;
	spinlock_t lock;
};

typedef int (*hk_own_audit_fn)(const struct hk_own_info *info, void *arg);

#ifdef HK_NO_OWN
static inline void hk_own_table_init(struct hk_own_table *tbl)
{
	(void)tbl;
}

static inline unsigned int hk_own_pending(struct hk_own_table *tbl)
{
	(void)tbl;
	return 0;
}
#else
void hk_own_table_init(struct hk_own_table *tbl);
int hk_own_claim(struct hk_own_table *tbl, u32 kind, unsigned long start,
		 size_t len, const void *owner, const char *name,
		 struct hk_own_info *conflict);
int hk_own_begin_release(struct hk_own_table *tbl, u32 kind,
			 unsigned long start, const void *owner);
int hk_own_finish_release(struct hk_own_table *tbl, u32 kind,
			  unsigned long start, const void *owner);
int hk_own_query(struct hk_own_table *tbl, u32 kind, unsigned long start,
		 size_t len, struct hk_own_info *out);
unsigned int hk_own_pending(struct hk_own_table *tbl);
int hk_own_audit(struct hk_own_table *tbl, hk_own_audit_fn cb, void *arg);
#endif

#endif
