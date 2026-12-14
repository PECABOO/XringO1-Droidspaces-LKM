/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_USERNS_TASK_H
#define DS_USERNS_TASK_H
#include <linux/fs.h>
int ds_userns_proc_prepare(void);
void ds_userns_proc_cleanup(void);
struct dentry *ds_userns_tgid_lookup(struct inode *, struct dentry *, unsigned int);
struct dentry *ds_userns_tid_lookup(struct inode *, struct dentry *, unsigned int);
int ds_userns_tgid_readdir(struct file *, struct dir_context *);
int ds_userns_tid_readdir(struct file *, struct dir_context *);
void ds_userns_put_cred_rcu(struct rcu_head *);
int ds_task_set_ucounts(struct cred *);
#endif
