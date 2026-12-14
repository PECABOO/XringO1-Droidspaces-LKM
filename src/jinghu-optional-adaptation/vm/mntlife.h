/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_MOUNT_LIFETIME_H
#define DS_MOUNT_LIFETIME_H
struct user_namespace;
struct mnt_namespace;
struct seq_file;
struct cred;
struct mm_struct;
struct mnt_namespace *ds_mnl_alloc_mnt_ns(struct user_namespace *, bool);
void ds_mnl_free_mnt_ns(struct mnt_namespace *);
void ds_mnl_mnt_ns_release(struct mnt_namespace *);
int ds_mnl_live(void);
int ds_mnl_fixture_init(void);
void ds_mnl_track_userns(struct user_namespace *, bool);
void ds_mnl_track_cred(struct cred *, bool);
void ds_mnl_track_mm(struct mm_struct *, bool);
void ds_mnl_dump_refs(struct seq_file *);
#endif
