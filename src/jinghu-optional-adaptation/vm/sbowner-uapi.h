/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_SUPER_OWNER_UAPI_H
#define DS_SUPER_OWNER_UAPI_H
#include "mnttree-uapi.h"
struct ds_sbo_info {
    __u64 namespace_id, root_mount_id, root_device, pwd_device;
    __u32 active_refs, passive_refs, nr_mounts, tree_published;
    __u32 owner_is_current, owner_is_initial, owner_uid, path_refs_in_tree;
    __u32 locked_mounts, shared_mounts, slave_mounts, atime_locked_mounts;
    __u32 sb_owner_is_current, sb_owner_is_initial, sb_owner_uid, reserved;
};
struct ds_sbo_anon_info { __s32 fd; struct ds_sbo_info info; };
#undef DS_MTT_ANON_INFO_FD
#define DS_MTT_ANON_INFO_FD _IOWR('T', 14, struct ds_sbo_anon_info)
#endif
