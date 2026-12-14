/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_FSCONTEXT_H
#define DS_FSCONTEXT_H
#include <linux/fs_context.h>
struct fs_context *ds_fsc_alloc_fs_context(struct file_system_type *, struct dentry *,
        unsigned int, unsigned int, enum fs_context_purpose);
struct fs_context *ds_fsc_fs_context_for_mount(struct file_system_type *, unsigned int);
struct fs_context *ds_fsc_fs_context_for_submount(struct file_system_type *, struct dentry *);
struct fs_context *ds_fsc_fs_context_for_reconfigure(struct dentry *, unsigned int, unsigned int);
struct fs_context *ds_fsc_vfs_dup_fs_context(struct fs_context *);
void ds_fsc_put_fs_context(struct fs_context *);
bool ds_fsc_fixture_type(const struct file_system_type *);
int ds_fsc_fixture_init(void);
#endif
