// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 dere3046
 */

#ifndef LKMHOOK_HK_EXEC_NX_H
#define LKMHOOK_HK_EXEC_NX_H

#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif

#define HK_NX_LEAF	(1ULL << 53)
#define HK_NX_TABLE	(1ULL << 59)
#define HK_NX_LEVELS	5
#define HK_NX_SCAN_MAX	65536U

typedef unsigned long long hk_nx_desc_t;

struct hk_ptable_geom {
	unsigned int page_shift;
	unsigned int va_bits;
	unsigned int root_shift;
	unsigned int levels;
};

static inline int hk_ptable_geom_from_tcr(unsigned long long tcr,
					  unsigned int expected_page_shift,
					  struct hk_ptable_geom *out)
{
	unsigned int tg1;
	unsigned int page_shift;
	unsigned int va_bits;
	unsigned int levels;

	if (!out) {
		return -EINVAL;
	}
	tg1 = (unsigned int)((tcr >> 30) & 3U);
	if (!tg1) {
		return -EINVAL;
	}
	page_shift = tg1 == 2 ? 12 : (tg1 == 1 ? 14 : 16);
	if (expected_page_shift && page_shift != expected_page_shift) {
		return -EINVAL;
	}
	va_bits = 64U - (unsigned int)((tcr >> 16) & 63U);
	if (va_bits <= page_shift || (va_bits - page_shift) % 9) {
		return -EINVAL;
	}
	levels = (va_bits - page_shift + 8) / 9;
	if (levels < 2 || levels > HK_NX_LEVELS) {
		return -EINVAL;
	}
	out->page_shift = page_shift;
	out->va_bits = va_bits;
	out->root_shift = va_bits - 9;
	out->levels = levels;
	return 0;
}

#ifdef __KERNEL__
#ifdef __aarch64__
#include <asm/page.h>
#include <asm/sysreg.h>

static inline int hk_ptable_geom_read(struct hk_ptable_geom *out)
{
	return hk_ptable_geom_from_tcr(read_sysreg(tcr_el1), PAGE_SHIFT, out);
}
#endif
#endif

struct hk_nx_ops {
	hk_nx_desc_t (*read)(void *entry);
	void *(*child)(hk_nx_desc_t desc);
	void *(*entry)(void *table, unsigned int index);
	int (*write)(void *entry, hk_nx_desc_t desc);
	void (*flush)(void);
};

struct hk_nx_step {
	void *entry;
	hk_nx_desc_t old;
	hk_nx_desc_t mask;
	unsigned int shift;
};

struct hk_nx_request {
	const struct hk_nx_ops *ops;
	void *root;
	hk_nx_desc_t addr;
	unsigned int root_shift;
	unsigned int page_shift;
	unsigned int cleared;
	unsigned int tables_cleared;
	int rollback_error;
	int eio_stage;
};

/* ignore parent pxn and verify every other valid sibling stays non exec */
static inline int hk_nx_neighbours(const struct hk_nx_ops *ops, void *table,
				   unsigned int shift, unsigned int page_shift,
				   void *target, unsigned int *budget)
{
	unsigned int i;
	unsigned int entries = 1U << (page_shift - 3);
	void *entry;
	hk_nx_desc_t desc;
	int ret;

	if (!table) {
		return -EFAULT;
	}
	for (i = 0; i < entries; i++) {
		entry = ops->entry(table, i);
		if (!*budget) {
			return -E2BIG;
		}
		--*budget;
		desc = ops->read(entry);
		if (!(desc & 1) || entry == target) {
			continue;
		}
		if (shift == page_shift || (desc & 3) == 1) {
			if (!(desc & HK_NX_LEAF)) {
				return -EPERM;
			}
			continue;
		}
		if (desc & HK_NX_TABLE) {
			continue;
		}
		ret = hk_nx_neighbours(ops, ops->child(desc),
				       shift - (page_shift - 3), page_shift,
				       target, budget);
		if (ret) {
			return ret;
		}
	}
	return 0;
}

static inline int hk_nx_clear_page(struct hk_nx_request *req)
{
	struct hk_nx_step path[HK_NX_LEVELS];
	const struct hk_nx_ops *ops;
	unsigned int depth = 0;
	unsigned int shift;
	unsigned int stride;
	unsigned int entries;
	unsigned int changed = 0;
	unsigned int budget;
	unsigned int i;
	void *entry;
	void *table;
	hk_nx_desc_t desc;
	hk_nx_desc_t want;
	int ret = 0;
	int err;

	if (!req || !req->ops) {
		return -EINVAL;
	}
	ops = req->ops;
	shift = req->root_shift;
	entry = req->root;
	req->cleared = 0;
	req->tables_cleared = 0;
	req->rollback_error = 0;
	req->eio_stage = 0;
	if (req->page_shift < 12 || req->page_shift > 16 ||
	    shift < req->page_shift || shift >= 64) {
		return -EINVAL;
	}
	stride = req->page_shift - 3;
	if ((shift - req->page_shift) % stride ||
	    (req->addr & ((1ULL << req->page_shift) - 1))) {
		return -EINVAL;
	}
	entries = 1U << stride;
	for (;;) {
		if (!entry || depth == HK_NX_LEVELS) {
			return -EFAULT;
		}
		desc = ops->read(entry);
		if ((desc & 3) != 3) {
			return -EFAULT;
		}
		path[depth].entry = entry;
		path[depth].old = desc;
		path[depth].mask = shift == req->page_shift ?
			HK_NX_LEAF : HK_NX_TABLE;
		path[depth++].shift = shift;
		if (shift == req->page_shift) {
			break;
		}
		table = ops->child(desc);
		if (!table) {
			return -EFAULT;
		}
		shift -= stride;
		entry = ops->entry(table, (req->addr >> shift) & (entries - 1));
	}

	budget = HK_NX_SCAN_MAX;
	for (i = 0; i + 1 < depth; i++) {
		if (!(path[i].old & HK_NX_TABLE)) {
			continue;
		}
		ret = hk_nx_neighbours(ops, ops->child(path[i].old),
				       path[i].shift - stride, req->page_shift,
				       entry, &budget);
		if (ret) {
			return ret;
		}
	}

	/* clear from leaf toward root */
	for (i = depth; i-- > 0;) {
		want = path[i].old & ~path[i].mask;
		if (want == path[i].old) {
			continue;
		}
		changed |= 1U << i;
		ret = ops->write(path[i].entry, want);
		if (!ret && ops->read(path[i].entry) != want) {
			ret = -EIO;
		}
		if (ret) {
			req->eio_stage = 1;
			goto rollback;
		}
		req->cleared++;
		if (i + 1 < depth) {
			req->tables_cleared++;
		}
	}
	if (changed) {
		ops->flush();
	}
	for (i = 0; i < depth; i++) {
		if (ops->read(path[i].entry) !=
		    (path[i].old & ~path[i].mask)) {
			req->eio_stage = 2;
			ret = -EIO;
			goto rollback;
		}
	}
	return 0;

rollback:
	/* restore parent restrictions first */
	for (i = 0; i < depth; i++) {
		if (!(changed & (1U << i))) {
			continue;
		}
		err = ops->write(path[i].entry, path[i].old);
		if (!err && ops->read(path[i].entry) != path[i].old) {
			err = -EIO;
		}
		if (err && !req->rollback_error) {
			req->rollback_error = err;
		}
	}
	if (changed) {
		ops->flush();
	}
	return ret;
}

#endif
