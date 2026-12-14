// SPDX-License-Identifier: GPL-2.0-only
/* Generated native allocation/release only. No mount tree or task uses these
 * private empty namespaces. Native stat/listmount cleanup is NOT redirected. */
#include <linux/cred.h>
#include <linux/fsnotify.h>
#include <linux/nstree.h>
#include <linux/proc_ns.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include "fs/mount.h"
#include "mntlife.h"
static atomic_t mount_objects = ATOMIC_INIT(0);
int ds_mnl_live(void) { return atomic_read(&mount_objects); }

void ds_mnl_mnt_ns_release(struct mnt_namespace *ns)
{
	/* keep alive for {list,stat}mount() */
	if (ns && refcount_dec_and_test(&ns->passive)) {
		fsnotify_mntns_delete(ns);
		put_user_ns(ns->user_ns);
		atomic_dec(&mount_objects);
		kfree(ns);
	}
}

static void ds_mnl_mnt_ns_release_rcu(struct rcu_head *rcu)
{
	ds_mnl_mnt_ns_release(container_of(rcu, struct mnt_namespace, ns.ns_rcu));
}

static void ds_mnl_mnt_ns_tree_remove(struct mnt_namespace *ns)
{
	/* remove from global mount namespace list */
	if (ns_tree_active(ns))
		ns_tree_remove(ns);

	call_rcu(&ns->ns.ns_rcu, ds_mnl_mnt_ns_release_rcu);
}

static struct ucounts *ds_mnl_inc_mnt_namespaces(struct user_namespace *ns)
{
	return inc_ucount(ns, current_euid(), UCOUNT_MNT_NAMESPACES);
}

static void ds_mnl_dec_mnt_namespaces(struct ucounts *ucounts)
{
	dec_ucount(ucounts, UCOUNT_MNT_NAMESPACES);
}

void ds_mnl_free_mnt_ns(struct mnt_namespace *ns)
{
	if (!is_anon_ns(ns))
		ns_common_free(ns);
	ds_mnl_dec_mnt_namespaces(ns->ucounts);
	ds_mnl_mnt_ns_tree_remove(ns);
}

struct mnt_namespace *ds_mnl_alloc_mnt_ns(struct user_namespace *user_ns, bool anon)
{
	struct mnt_namespace *new_ns;
	struct ucounts *ucounts;
	int ret;

	ucounts = ds_mnl_inc_mnt_namespaces(user_ns);
	if (!ucounts)
		return ERR_PTR(-ENOSPC);

	new_ns = kzalloc(sizeof(struct mnt_namespace), GFP_KERNEL_ACCOUNT);
	if (!new_ns) {
		ds_mnl_dec_mnt_namespaces(ucounts);
		return ERR_PTR(-ENOMEM);
	}

	if (anon)
		ret = ns_common_init_inum(new_ns, MNT_NS_ANON_INO);
	else
		ret = ns_common_init(new_ns);
	if (ret) {
		kfree(new_ns);
		ds_mnl_dec_mnt_namespaces(ucounts);
		return ERR_PTR(ret);
	}
	if (!anon)
		ns_tree_gen_id(&new_ns->ns);
	refcount_set(&new_ns->passive, 1);
	new_ns->mounts = RB_ROOT;
	init_waitqueue_head(&new_ns->poll);
	new_ns->user_ns = get_user_ns(user_ns);
	new_ns->ucounts = ucounts;
	atomic_inc(&mount_objects);
	return new_ns;
}
