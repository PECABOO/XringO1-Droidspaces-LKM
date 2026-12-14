/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_MOUNT_TREE_H
#define DS_MOUNT_TREE_H
struct mnt_namespace;
struct user_namespace;
struct fs_struct;
struct proc_ns_operations;
extern const struct proc_ns_operations ds_mtt_operations;
struct mnt_namespace *ds_mtt_copy_mnt_ns(u64, struct mnt_namespace *, struct user_namespace *, struct fs_struct *);
void ds_mtt_put_mnt_ns(struct mnt_namespace *);
void ds_mtt_passive_put(struct mnt_namespace *);
bool ds_mtt_fail_after_copy(void);
void ds_mtt_query_pause(struct mnt_namespace *, unsigned);
struct file;
struct path;
struct vfsmount;
bool ds_mtt_symbols_ready(void);
struct file *ds_mtt_open_detached_copy(struct path *, bool);
void ds_mtt_dissolve_on_fput(struct vfsmount *);
int ds_mtt_anon_dissolutions(void);
int ds_mtt_anon_wait(unsigned long);
int ds_mtt_live(void);
int ds_mtt_fixture_init(void);
#endif
