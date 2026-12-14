/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_NSFS_HANDLES_H
#define DS_NSFS_HANDLES_H
#include <linux/fs.h>
struct ns_common;
int open_related_ns(struct ns_common *, struct ns_common *(*)(struct ns_common *));
struct dentry *ds_nsf_proc_ns_dir_lookup(struct inode *, struct dentry *, unsigned int);
int ds_nsf_proc_ns_dir_readdir(struct file *, struct dir_context *);
long ds_nsf_ioctl(struct file *, unsigned int, unsigned long);
long ds_nsf_ioctl_original(struct file *, unsigned int, unsigned long);
#endif
