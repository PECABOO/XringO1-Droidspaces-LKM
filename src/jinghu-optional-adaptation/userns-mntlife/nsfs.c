// SPDX-License-Identifier: GPL-2.0-only
/* Preserve native nsfs ioctls; restore only the USER_NS-dependent branches. */
#include <linux/cred.h>
#include <linux/nsfs.h>
#include <linux/proc_ns.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include "nsfs.h"

long ds_nsf_ioctl(struct file *file, unsigned int request, unsigned long arg)
{
    struct ns_common *ns = get_proc_ns(file_inode(file));
    /* USER_NS tree publication is pending; zero is not a unique ID. */
    if (request == NS_GET_ID && ns->ns_type == CLONE_NEWUSER)
        return -EOPNOTSUPP;
    if (request == NS_GET_USERNS)
        return open_related_ns(ns, ns_get_owner);
    if (request == NS_GET_OWNER_UID) {
        struct user_namespace *owner;
        uid_t uid;
        if (ns->ns_type != CLONE_NEWUSER) return -EINVAL;
        owner = container_of(ns, struct user_namespace, ns);
        uid = from_kuid_munged(current_user_ns(), owner->owner);
        return put_user(uid, (uid_t __user *)arg);
    }
    return ds_nsf_ioctl_original(file, request, arg);
}
