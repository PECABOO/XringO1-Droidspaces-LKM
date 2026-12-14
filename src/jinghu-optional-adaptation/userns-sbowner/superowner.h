/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_SUPER_OWNER_H
#define DS_SUPER_OWNER_H
struct super_block;
struct file_system_type;
struct user_namespace;
struct pt_regs;
struct work_struct;
struct super_block *ds_sbo_alloc_super(struct file_system_type *, int, struct user_namespace *);
void ds_sbo_destroy_super_work(struct work_struct *);
bool ds_sbo_allowed_fs_context(struct file_system_type *, unsigned int);
long ds_sbo_fsopen(const struct pt_regs *);
bool ds_sbo_fsconfig_allowed(const struct pt_regs *);
long ds_sbo_fsmount(const struct pt_regs *);
#endif
