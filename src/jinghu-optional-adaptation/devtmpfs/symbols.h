/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_DEVTMPFS_SYMBOLS_H
#define DS_DEVTMPFS_SYMBOLS_H
#include <linux/fs.h>
#include <linux/fs_context.h>
#include <linux/fs_struct.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/shmem_fs.h>
#include "drivers/base/base.h"

#define DS_DEVTMPFS_FUNCTIONS(X) \
	X(device_get_devnode) \
	X(fs_context_for_reconfigure) \
	X(get_fs_type) \
	X(kill_litter_super) \
	X(put_filesystem) \
	X(set_fs_pwd) \
	X(set_fs_root) \
	X(shmem_init_fs_context) \
	X(start_removing_path) \
	X(unshare_fs_struct) \
	X(vfs_kern_mount)

#define DS_DECLARE(name) extern typeof(&name) ds_##name;
DS_DEVTMPFS_FUNCTIONS(DS_DECLARE)
DS_DECLARE(block_class)
#undef DS_DECLARE
int ds_resolve_vfs_symbols(void);

#define device_get_devnode ds_device_get_devnode
#define fs_context_for_reconfigure ds_fs_context_for_reconfigure
#define get_fs_type ds_get_fs_type
#define kill_litter_super ds_kill_litter_super
#define put_filesystem ds_put_filesystem
#define set_fs_pwd ds_set_fs_pwd
#define set_fs_root ds_set_fs_root
#define shmem_init_fs_context ds_shmem_init_fs_context
#define start_removing_path ds_start_removing_path
#define unshare_fs_struct ds_unshare_fs_struct
#define vfs_kern_mount ds_vfs_kern_mount
/* base.h defines this inline before the dynamic data pointer is declared. */
#define is_blockdev(dev) ((dev)->class == ds_block_class)
#endif
