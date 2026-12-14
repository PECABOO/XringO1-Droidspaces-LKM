// SPDX-License-Identifier: GPL-2.0-only
/* Empty, unpublished native objects only; never install a task or mount tree. */
#include <linux/cred.h>
#include <linux/mutex.h>
#include <linux/nstree.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include "fs/mount.h"
#include "mntlife.h"
#include "mntlife-uapi.h"

struct mnl_handle {
    struct mutex lock;
    struct mnt_namespace *ns;
    unsigned active, passive;
    bool anon;
};

/* Native put_mnt_ns also detaches a real mount tree under namespace_sem. This
 * fixture intentionally has no topology. Only its native post-emptying free
 * sequence is exercised; do not confuse this with native task integration. */
static void empty_active_put(struct mnt_namespace *ns)
{
    if (!ns_ref_put(ns)) return;
    if (WARN_ON(ns->root || !mnt_ns_empty(ns) || ns_tree_active(ns))) return;
    ds_mnl_free_mnt_ns(ns);
}

static int mnl_open(struct inode *inode, struct file *file)
{
    struct mnl_handle *h = kzalloc(sizeof(*h), GFP_KERNEL);
    if (!h) return -ENOMEM;
    mutex_init(&h->lock);
    file->private_data = h;
    return 0;
}

static int mnl_release(struct inode *inode, struct file *file)
{
    struct mnl_handle *h = file->private_data;
    while (h->active) { --h->active; empty_active_put(h->ns); }
    while (h->passive) { --h->passive; ds_mnl_mnt_ns_release(h->ns); }
    kfree(h);
    return 0;
}

static long mnl_locked_ioctl(struct mnl_handle *h, unsigned int command, unsigned long arg)
{
    struct mnt_namespace *ns = h->ns;
    struct ds_mnl_info info;
    switch (command) {
    case DS_MNL_CREATE:
        if (ns) return -EBUSY;
        if (arg & ~DS_MNL_ANON) return -EINVAL;
        h->anon = !!(arg & DS_MNL_ANON);
        ns = ds_mnl_alloc_mnt_ns(current_user_ns(), h->anon);
        if (IS_ERR(ns)) return PTR_ERR(ns);
        h->ns = ns; h->active = 1;
        return 0;
    case DS_MNL_QUOTA_PROBE: {
        struct user_namespace *owner = current_user_ns();
        unsigned long saved;
        if (ns) return -EBUSY;
        /* This is fault injection for the private fixture only, not a global
         * sysctl or host namespace policy change. No child creates real mntns. */
        if (owner == &init_user_ns) return -EOPNOTSUPP;
        saved = READ_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES]);
        WRITE_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES], 0);
        ns = ds_mnl_alloc_mnt_ns(owner, false);
        WRITE_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES], saved);
        if (IS_ERR(ns)) return PTR_ERR(ns);
        empty_active_put(ns);
        return -EINVAL;
    }
    case DS_MNL_INFO:
        if (!ns) return -ENODATA;
        info = (struct ds_mnl_info){
            .active_refs = ns_ref_read(ns), .passive_refs = refcount_read(&ns->passive),
            .owner_is_current = ns->user_ns == current_user_ns(),
            .owner_is_initial = ns->user_ns == &init_user_ns, .anon = h->anon,
            .namespace_type = ns->ns.ns_type,
            .owner_uid = from_kuid_munged(current_user_ns(), ns->user_ns->owner),
        };
        /* ns_id/tree share their storage with the scheduled RCU callback. */
        if (h->active) {
            info.namespace_id = ns->ns.ns_id;
            info.tree_published = ns_tree_active(ns);
        }
        return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
    case DS_MNL_ACTIVE_GET:
        if (!ns) return -ENODATA;
        if (!ns_ref_get(ns)) return -ESHUTDOWN;
        ++h->active;
        return 0;
    case DS_MNL_ACTIVE_PUT:
        if (!h->active) return -EINVAL;
        --h->active;
        if (!h->active && !h->passive) h->ns = NULL;
        empty_active_put(ns);
        return 0;
    case DS_MNL_PASSIVE_GET:
        if (!ns) return -ENODATA;
        refcount_inc(&ns->passive); ++h->passive;
        return 0;
    case DS_MNL_PASSIVE_PUT:
        if (!h->passive) return -EINVAL;
        --h->passive;
        if (!h->active && !h->passive) h->ns = NULL;
        ds_mnl_mnt_ns_release(ns);
        return 0;
    default:
        return -ENOTTY;
    }
}

static long mnl_ioctl(struct file *file, unsigned int command, unsigned long arg)
{
    struct mnl_handle *h = file->private_data;
    long ret;
    mutex_lock(&h->lock);
    ret = mnl_locked_ioctl(h, command, arg);
    mutex_unlock(&h->lock);
    return ret;
}

static ssize_t mnl_read(struct file *file, char __user *buffer, size_t length, loff_t *off)
{
    char state[64];
    int size = scnprintf(state, sizeof(state), "mount_objects=%d\n", ds_mnl_live());
    return simple_read_from_buffer(buffer, length, off, state, size);
}

static const struct proc_ops mnl_ops = {
    .proc_open = mnl_open, .proc_release = mnl_release,
    .proc_ioctl = mnl_ioctl, .proc_read = mnl_read,
};

int ds_mnl_fixture_init(void)
{
    return proc_create("ds_userns_mntlife", 0666, NULL, &mnl_ops) ? 0 : -ENOMEM;
}
