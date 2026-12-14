/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_MOUNT_TREE_UAPI_H
#define DS_MOUNT_TREE_UAPI_H
#include <linux/ioctl.h>
#include <linux/types.h>
struct ds_mtt_info {
    __u64 namespace_id, root_mount_id, root_device, pwd_device;
    __u32 active_refs, passive_refs, nr_mounts, tree_published;
    __u32 owner_is_current, owner_is_initial, owner_uid, path_refs_in_tree;
    __u32 locked_mounts, shared_mounts, slave_mounts, atime_locked_mounts;
#ifdef DS_SBOWNER_STAGE
    __u32 sb_owner_is_current, sb_owner_is_initial, sb_owner_uid, reserved;
#endif
};
#define DS_MTT_COPY         _IO('T', 1)
#define DS_MTT_INFO         _IOR('T', 2, struct ds_mtt_info)
#define DS_MTT_PASSIVE_GET  _IO('T', 3)
#define DS_MTT_ACTIVE_PUT   _IO('T', 4)
#define DS_MTT_PASSIVE_PUT  _IO('T', 5)
#define DS_MTT_OPEN_NS      _IO('T', 6)
#define DS_MTT_FAIL_COPY    _IO('T', 7)
#define DS_MTT_QUOTA_PROBE  _IO('T', 8)
#define DS_MTT_ACTIVE_GET   _IO('T', 9)
#define DS_MTT_QUERY_ARM    _IO('T', 10)
#define DS_MTT_QUERY_WAIT   _IO('T', 11)
#define DS_MTT_QUERY_RESUME _IO('T', 12)
struct ds_mtt_anon_info { __s32 fd; struct ds_mtt_info info; };
#define DS_MTT_ANON_COPY _IO('T', 13)
#define DS_MTT_ANON_INFO_FD _IOWR('T', 14, struct ds_mtt_anon_info)
#define DS_MTT_ANON_WAIT _IO('T', 15)
#define DS_MTT_SAME_OWNER   1UL
#endif
