/*
  FUSE: Filesystem in Userspace
  Copyright (C) 2001-2008  Miklos Szeredi <miklos@szeredi.hu>

  This program can be distributed under the terms of the GNU GPL.
  See the file COPYING.
*/

#include "fs/fuse/fuse_i.h"
#include "fs/fuse/dev_uring_i.h"
#ifdef DS_USERNS_LIVE
#include "../userns/live-fuse.h"
#endif

#include <linux/dax.h>
#include <linux/pagemap.h>
#include <linux/slab.h>
#include <linux/file.h>
#include <linux/seq_file.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/fs_context.h>
#include <linux/fs_parser.h>
#include <linux/statfs.h>
#include <linux/random.h>
#include <linux/sched.h>
#include <linux/exportfs.h>
#include <linux/posix_acl.h>
#include <linux/pid_namespace.h>
#include <linux/vmalloc.h>
#include <uapi/linux/magic.h>
#include <asm/memory.h>
#include "pid-ref-trace.h"

#define FUSE_DEFAULT_MAX_BACKGROUND 12
#define FUSE_DEFAULT_CONGESTION_THRESHOLD (FUSE_DEFAULT_MAX_BACKGROUND * 3 / 4)

static void fuse_iqueue_init(struct fuse_iqueue *fiq,
			     const struct fuse_iqueue_ops *ops,
			     void *priv)
{
	memset(fiq, 0, sizeof(struct fuse_iqueue));
	spin_lock_init(&fiq->lock);
	init_waitqueue_head(&fiq->waitq);
	INIT_LIST_HEAD(&fiq->pending);
	INIT_LIST_HEAD(&fiq->interrupts);
	fiq->forget_list_tail = &fiq->forget_list_head;
	fiq->connected = 1;
	fiq->ops = ops;
	fiq->priv = priv;
}

extern unsigned int fuse_max_pages_limit;

struct user_namespace *ds_fuse_normalize_user_ns(struct user_namespace *user_ns)
{
	phys_addr_t initial_phys, user_phys;

	if (!user_ns)
		return NULL;
	initial_phys = __pa_symbol(&init_user_ns);
	if (user_ns == &init_user_ns || READ_ONCE(user_ns->level) == 0)
		return &init_user_ns;
	/* FUSE can carry a vmalloc alias of a user namespace. __pa() only handles
	 * the linear map or kernel image, so translate vmalloc aliases through
	 * their backing page and use the canonical direct-map address. */
	if (is_vmalloc_addr(user_ns)) {
		struct page *page = vmalloc_to_page(user_ns);
		void *linear;

		if (!page)
			return NULL;
		user_phys = page_to_phys(page) + offset_in_page(user_ns);
		if (user_phys == initial_phys)
			return &init_user_ns;
		linear = page_address(page);
		if (!linear)
			return NULL;
		linear += offset_in_page(user_ns);
		if (!virt_addr_valid(linear))
			return NULL;
		return linear;
	} else {
		user_phys = __pa(user_ns);
	}
	if (user_phys == initial_phys) {
		pr_warn_once("initial user namespace alias has unexpected level=%d; canonicalizing\n",
			     READ_ONCE(user_ns->level));
		return &init_user_ns;
	}
	if (!virt_addr_valid(user_ns))
		return NULL;
	return user_ns;
}

static struct user_namespace *ds_fuse_get_user_ns(struct user_namespace *user_ns)
{
	user_ns = ds_fuse_normalize_user_ns(user_ns);
	if (!user_ns || user_ns == &init_user_ns)
		return user_ns;
	return get_user_ns(user_ns);
}

int ds_userns_fuse_ref_preflight(void)
{
	struct user_namespace *image = &init_user_ns;
	struct user_namespace *linear = __va(__pa_symbol(&init_user_ns));
	struct user_namespace *normalized_image, *normalized_linear;
	struct user_namespace *probe_ns, *normalized_probe;
	phys_addr_t image_phys = __pa_symbol(image);
	struct page *page;
	void *alias_base;
	struct user_namespace *vmalloc_alias;

	page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!page)
		return -ENOMEM;
	probe_ns = page_address(page);
	probe_ns->level = 1;
	alias_base = vmap(&page, 1, VM_MAP, PAGE_KERNEL_RO);
	if (!alias_base) {
		__free_page(page);
		return -ENOMEM;
	}
	vmalloc_alias = alias_base;
	normalized_image = ds_fuse_normalize_user_ns(image);
	normalized_linear = ds_fuse_normalize_user_ns(linear);
	normalized_probe = ds_fuse_normalize_user_ns(vmalloc_alias);
	vunmap(alias_base);
	__free_page(page);

	if (normalized_image != &init_user_ns ||
	    normalized_linear != &init_user_ns ||
	    normalized_probe != probe_ns) {
		pr_err("FUSE namespace alias preflight failed image=%px linear=%px vmalloc=%px normalized=%px/%px/%px probe=%px/%px\n",
		       image, linear, vmalloc_alias, normalized_image,
		       normalized_linear, normalized_probe, vmalloc_alias, probe_ns);
		return -EFAULT;
	}
	pr_info("FUSE namespace alias preflight passed: init_phys=%pa image=%px linear=%px; read-only vmalloc child alias maps to writable backing page\n",
		&image_phys, image, linear);
	return 0;
}

void ds_fuse_conn_init(struct fuse_conn *, struct fuse_mount *,
	struct user_namespace *, const struct fuse_iqueue_ops *, void *);
void ds_fuse_conn_init(struct fuse_conn *fc, struct fuse_mount *fm,
		    struct user_namespace *user_ns,
		    const struct fuse_iqueue_ops *fiq_ops, void *fiq_priv)
{
	memset(fc, 0, sizeof(*fc));
	spin_lock_init(&fc->lock);
	spin_lock_init(&fc->bg_lock);
	init_rwsem(&fc->killsb);
	refcount_set(&fc->count, 1);
	atomic_set(&fc->dev_count, 1);
	atomic_set(&fc->epoch, 1);
	init_waitqueue_head(&fc->blocked_waitq);
	fuse_iqueue_init(&fc->iq, fiq_ops, fiq_priv);
	INIT_LIST_HEAD(&fc->bg_queue);
	INIT_LIST_HEAD(&fc->entry);
	INIT_LIST_HEAD(&fc->devices);
	atomic_set(&fc->num_waiting, 0);
	fc->max_background = FUSE_DEFAULT_MAX_BACKGROUND;
	fc->congestion_threshold = FUSE_DEFAULT_CONGESTION_THRESHOLD;
	atomic64_set(&fc->khctr, 0);
	fc->polled_files = RB_ROOT;
	fc->blocked = 0;
	fc->initialized = 0;
	fc->connected = 1;
	atomic64_set(&fc->attr_version, 1);
	atomic64_set(&fc->evict_ctr, 1);
	get_random_bytes(&fc->scramble_key, sizeof(fc->scramble_key));
	fc->pid_ns = get_pid_ns(task_active_pid_ns(current));
	fc->user_ns = ds_fuse_get_user_ns(user_ns);
	fc->max_pages = FUSE_DEFAULT_MAX_PAGES_PER_REQ;
	fc->max_pages_limit = fuse_max_pages_limit;
	fc->name_max = FUSE_NAME_LOW_MAX;
	fc->timeout.req_timeout = 0;

	if (IS_ENABLED(CONFIG_FUSE_PASSTHROUGH))
		fuse_backing_files_init(fc);

	INIT_LIST_HEAD(&fc->mounts);
	list_add(&fm->fc_entry, &fc->mounts);
	fm->fc = fc;
}
void ds_fuse_delayed_release(struct rcu_head *p);
void ds_fuse_delayed_release(struct rcu_head *p)
{
	struct fuse_conn *fc = container_of(p, struct fuse_conn, rcu);
	fuse_uring_destruct(fc);
	put_pid_ns(fc->pid_ns);
	put_user_ns(fc->user_ns);
	fc->release(fc);
}
