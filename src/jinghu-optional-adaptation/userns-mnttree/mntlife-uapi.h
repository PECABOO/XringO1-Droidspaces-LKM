/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_MOUNT_LIFETIME_UAPI_H
#define DS_MOUNT_LIFETIME_UAPI_H
#include <linux/ioctl.h>
#include <linux/types.h>
struct ds_mnl_info {
    __u32 active_refs, passive_refs, owner_is_current, owner_is_initial;
    __u32 anon, tree_published, namespace_type, owner_uid;
    __u64 namespace_id;
};
#define DS_MNL_CREATE       _IO('M', 1)
#define DS_MNL_INFO         _IOR('M', 2, struct ds_mnl_info)
#define DS_MNL_ACTIVE_GET   _IO('M', 3)
#define DS_MNL_ACTIVE_PUT   _IO('M', 4)
#define DS_MNL_PASSIVE_GET  _IO('M', 5)
#define DS_MNL_PASSIVE_PUT  _IO('M', 6)
#define DS_MNL_QUOTA_PROBE  _IO('M', 7)
#define DS_MNL_ANON 1UL
#endif
