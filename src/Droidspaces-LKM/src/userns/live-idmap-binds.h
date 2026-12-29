/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_USERNS_LIVE_IDMAP_BINDS_H
#define DS_USERNS_LIVE_IDMAP_BINDS_H

#include <linux/mnt_idmapping.h>
#include <linux/types.h>
#include <uapi/linux/mount.h>

struct mount;
struct pt_regs;
struct user_namespace;

/* Host opt-in module parameter (default false). */
extern bool ds_userns_idmap_binds;

/*
 * Exact g284 6.18.21 BTF layout of struct mnt_idmap (136 B):
 *   uid_map (+0), gid_map (+64), count (+128).
 */
struct ds_mnt_idmap_layout {
	struct uid_gid_map uid_map;
	struct uid_gid_map gid_map;
	refcount_t count;
};

/*
 * VFS translation wrappers bypassing CONFIG_USER_NS=n identity stubs
 * in include/linux/uidgid.h:139-198 by routing through ds_un_map_id_down /
 * ds_un_map_id_up / ds_un_from_kuid / ds_un_make_kuid / ds_un_from_kgid /
 * ds_un_make_kgid.
 *
 * Prototype only: NOT wired into src/port618/hooks.c until vmlinux
 * prologue byte lengths are disassembled and verified.
 */
vfsuid_t ds_userns_make_vfsuid(struct mnt_idmap *idmap,
			       struct user_namespace *fs_userns,
			       kuid_t kuid);
vfsgid_t ds_userns_make_vfsgid(struct mnt_idmap *idmap,
			       struct user_namespace *fs_userns,
			       kgid_t kgid);
kuid_t ds_userns_from_vfsuid(struct mnt_idmap *idmap,
			     struct user_namespace *fs_userns,
			     vfsuid_t vfsuid);
kgid_t ds_userns_from_vfsgid(struct mnt_idmap *idmap,
			     struct user_namespace *fs_userns,
			     vfsgid_t vfsgid);

/*
 * MOUNT_ATTR_IDMAP validation prototypes for wants_mount_setattr /
 * do_mount_setattr.
 */
int ds_userns_build_mount_idmapped(const struct mount_attr *attr,
				   size_t usize,
				   unsigned int kflags,
				   struct user_namespace **out_mnt_userns,
				   struct mnt_idmap **out_mnt_idmap);
int ds_userns_can_idmap_mount(struct mount *mnt,
			      struct user_namespace *mnt_userns,
			      struct mnt_idmap *mnt_idmap,
			      unsigned int kflags);
int ds_userns_idmap_binds_prepare(void);
long __arm64_sys_ds_mount_setattr(const struct pt_regs *regs);
extern long ds_userns_mount_setattr_original(const struct pt_regs *regs);

#endif /* DS_USERNS_LIVE_IDMAP_BINDS_H */
