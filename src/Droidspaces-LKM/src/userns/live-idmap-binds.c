// SPDX-License-Identifier: GPL-2.0-only
/*
 * T54-4 experimental prototype: opt-in MOUNT_ATTR_IDMAP / mnt_idmap support
 * for GKI 6.18.21 (CONFIG_USER_NS=n).
 *
 * Background (empirically verified against g284-vmlinux.btf & kernel-src):
 *   - struct mnt_idmap (136 B) and struct uid_gid_map (64 B) ARE preserved.
 *   - alloc_mnt_idmap() DOES copy uid_map / gid_map into mnt_idmap.
 *   - HOWEVER, include/linux/uidgid.h:139-198 compiles make_kuid, make_kgid,
 *     from_kuid, from_kgid, map_id_down, map_id_range_up, map_id_up to static
 *     inline identity stubs under !CONFIG_USER_NS.
 *   - Consequently, the kernel's compiled make_vfsuid(), make_vfsgid(),
 *     from_vfsuid(), from_vfsgid(), and statmount_mnt_idmap() perform NO
 *     actual UID/GID remapping (only invalid_mnt_idmap returns INVALID_*).
 *
 * This prototype is strictly opt-in (default false) and NOT hooked into
 * src/port618/hooks.c yet because kallsyms-g284.txt has zeroed addresses
 * and vmlinux prologue byte lengths have not been verified.
 */
#include <linux/build_bug.h>
#include <linux/capability.h>
#include <linux/cred.h>
#include <linux/errno.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/mnt_idmapping.h>
#include <linux/moduleparam.h>
#include <linux/namei.h>
#include <linux/nsfs.h>
#include <linux/proc_fs.h>
#include <linux/proc_ns.h>
#include <linux/stddef.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include <uapi/linux/mount.h>
#include "fs/mount.h"
#include "live.h"
#include "live-idmap-binds.h"

extern unsigned long kallsyms_name_to_addr(const char *name);
extern struct rw_semaphore namespace_sem;

#define DS_VFSUIDT_INIT_RAW(v) ((vfsuid_t){ .val = (v) })
#define DS_VFSGIDT_INIT_RAW(v) ((vfsgid_t){ .val = (v) })

/* Mirror enum mount_kattr_flags_t from fs/namespace.c (internal). */
#define DS_MOUNT_KATTR_IDMAP_REPLACE (1U << 1)

/* Verify exact g284-vmlinux.btf offsets at compile time. */
static_assert(sizeof(struct ds_mnt_idmap_layout) == 136);
static_assert(offsetof(struct ds_mnt_idmap_layout, uid_map) == 0);
static_assert(offsetof(struct ds_mnt_idmap_layout, gid_map) == 64);
static_assert(offsetof(struct ds_mnt_idmap_layout, count) == 128);

bool ds_userns_idmap_binds;
module_param(ds_userns_idmap_binds, bool, 0444);
MODULE_PARM_DESC(ds_userns_idmap_binds,
		 "Opt-in MOUNT_ATTR_IDMAP / mnt_idmap VFS translation hooks (default false)");

static inline bool ds_idmap_initial(const struct user_namespace *ns)
{
	return !ns || ns == &init_user_ns;
}

static inline const struct ds_mnt_idmap_layout *
ds_idmap_view(const struct mnt_idmap *idmap)
{
	return (const struct ds_mnt_idmap_layout *)idmap;
}

/*
 * Because live-names.h + names.h are force-included under USERNS=1 with
 * -DCONFIG_USER_NS=1, calls to from_kuid(), make_kuid(), from_kgid(),
 * make_kgid(), map_id_down(), and map_id_up() resolve to the LKM's real
 * implementations in user_namespace.c (ds_un_*).
 */
vfsuid_t ds_userns_make_vfsuid(struct mnt_idmap *idmap,
			       struct user_namespace *fs_userns,
			       kuid_t kuid)
{
	const struct ds_mnt_idmap_layout *m;
	uid_t uid;

	if (!idmap || idmap == &nop_mnt_idmap)
		return VFSUIDT_INIT(kuid);
	if (idmap == &invalid_mnt_idmap)
		return INVALID_VFSUID;
	if (!READ_ONCE(ds_userns_idmap_binds))
		return VFSUIDT_INIT(kuid);

	if (ds_idmap_initial(fs_userns))
		uid = __kuid_val(kuid);
	else
		uid = from_kuid(fs_userns, kuid);
	if (uid == (uid_t)-1)
		return INVALID_VFSUID;

	m = ds_idmap_view(idmap);
	return DS_VFSUIDT_INIT_RAW(map_id_up((struct uid_gid_map *)&m->uid_map, uid));
}

vfsgid_t ds_userns_make_vfsgid(struct mnt_idmap *idmap,
			       struct user_namespace *fs_userns,
			       kgid_t kgid)
{
	const struct ds_mnt_idmap_layout *m;
	gid_t gid;

	if (!idmap || idmap == &nop_mnt_idmap)
		return VFSGIDT_INIT(kgid);
	if (idmap == &invalid_mnt_idmap)
		return INVALID_VFSGID;
	if (!READ_ONCE(ds_userns_idmap_binds))
		return VFSGIDT_INIT(kgid);

	if (ds_idmap_initial(fs_userns))
		gid = __kgid_val(kgid);
	else
		gid = from_kgid(fs_userns, kgid);
	if (gid == (gid_t)-1)
		return INVALID_VFSGID;

	m = ds_idmap_view(idmap);
	return DS_VFSGIDT_INIT_RAW(map_id_up((struct uid_gid_map *)&m->gid_map, gid));
}

kuid_t ds_userns_from_vfsuid(struct mnt_idmap *idmap,
			     struct user_namespace *fs_userns,
			     vfsuid_t vfsuid)
{
	const struct ds_mnt_idmap_layout *m;
	uid_t uid;

	if (!idmap || idmap == &nop_mnt_idmap)
		return AS_KUIDT(vfsuid);
	if (idmap == &invalid_mnt_idmap)
		return INVALID_UID;
	if (!READ_ONCE(ds_userns_idmap_binds))
		return AS_KUIDT(vfsuid);

	m = ds_idmap_view(idmap);
	uid = map_id_down((struct uid_gid_map *)&m->uid_map, __vfsuid_val(vfsuid));
	if (uid == (uid_t)-1)
		return INVALID_UID;
	if (ds_idmap_initial(fs_userns))
		return KUIDT_INIT(uid);
	return make_kuid(fs_userns, uid);
}

kgid_t ds_userns_from_vfsgid(struct mnt_idmap *idmap,
			     struct user_namespace *fs_userns,
			     vfsgid_t vfsgid)
{
	const struct ds_mnt_idmap_layout *m;
	gid_t gid;

	if (!idmap || idmap == &nop_mnt_idmap)
		return AS_KGIDT(vfsgid);
	if (idmap == &invalid_mnt_idmap)
		return INVALID_GID;
	if (!READ_ONCE(ds_userns_idmap_binds))
		return AS_KGIDT(vfsgid);

	m = ds_idmap_view(idmap);
	gid = map_id_down((struct uid_gid_map *)&m->gid_map, __vfsgid_val(vfsgid));
	if (gid == (gid_t)-1)
		return INVALID_GID;
	if (ds_idmap_initial(fs_userns))
		return KGIDT_INIT(gid);
	return make_kgid(fs_userns, gid);
}

int ds_userns_build_mount_idmapped(const struct mount_attr *attr,
				   size_t usize,
				   unsigned int kflags,
				   struct user_namespace **out_mnt_userns,
				   struct mnt_idmap **out_mnt_idmap)
{
	struct file *f;
	struct ns_common *ns;
	struct user_namespace *mnt_userns;

	(void)usize;
	*out_mnt_userns = NULL;
	*out_mnt_idmap = NULL;

	if (!((attr->attr_set | attr->attr_clr) & MOUNT_ATTR_IDMAP))
		return 0;

	if (!READ_ONCE(ds_userns_idmap_binds))
		return -EOPNOTSUPP;

	if (attr->attr_clr & MOUNT_ATTR_IDMAP) {
		if (!(kflags & DS_MOUNT_KATTR_IDMAP_REPLACE))
			return -EINVAL;
		if (!(attr->attr_set & MOUNT_ATTR_IDMAP)) {
			*out_mnt_idmap = &nop_mnt_idmap;
			return 0;
		}
	}

	if (attr->userns_fd > INT_MAX)
		return -EINVAL;

	f = fget((int)attr->userns_fd);
	if (!f)
		return -EBADF;

	if (!proc_ns_file(f)) {
		fput(f);
		return -EINVAL;
	}

	ns = get_proc_ns(file_inode(f));
	if (ns->ns_type != CLONE_NEWUSER) {
		fput(f);
		return -EINVAL;
	}

	mnt_userns = container_of(ns, struct user_namespace, ns);
	if (mnt_userns == &init_user_ns) {
		fput(f);
		return -EPERM;
	}

	if (!capable(CAP_SYS_ADMIN) && !ns_capable(mnt_userns, CAP_SYS_ADMIN)) {
		fput(f);
		return -EPERM;
	}

	*out_mnt_userns = get_user_ns(mnt_userns);
	fput(f);
	return 0;
}

int ds_userns_can_idmap_mount(struct mount *mnt,
			      struct user_namespace *mnt_userns,
			      struct mnt_idmap *mnt_idmap,
			      unsigned int kflags)
{
	struct vfsmount *m = &mnt->mnt;
	struct user_namespace *fs_userns = m->mnt_sb->s_user_ns;

	if (!mnt_idmap)
		return 0;

	if (!READ_ONCE(ds_userns_idmap_binds))
		return -EOPNOTSUPP;

	if (mnt_userns == fs_userns)
		return -EINVAL;

	if (!(kflags & DS_MOUNT_KATTR_IDMAP_REPLACE) && is_idmapped_mnt(m))
		return -EPERM;

	if (!(m->mnt_sb->s_type->fs_flags & FS_ALLOW_IDMAP))
		return -EINVAL;

	if (m->mnt_sb->s_iflags & SB_I_NOIDMAP)
		return -EINVAL;

	if (!ns_capable(fs_userns, CAP_SYS_ADMIN))
		return -EPERM;

	if (!is_anon_ns(mnt->mnt_ns))
		return -EINVAL;

	return 0;
}

static struct mnt_idmap *(*ds_alloc_mnt_idmap_fn)(struct user_namespace *);

static int ds_sync_mount_attrs(struct mount *mnt,
			       const struct mount_attr *attr)
{
	unsigned int clr_flags = 0;
	unsigned int set_flags = 0;
	unsigned int mnt_flags = READ_ONCE(mnt->mnt.mnt_flags);

	if ((attr->attr_set | attr->attr_clr) & MOUNT_ATTR_NOSYMFOLLOW)
		return -EOPNOTSUPP;

	if (attr->attr_clr & MOUNT_ATTR_RDONLY)
		clr_flags |= MNT_READONLY;
	if (attr->attr_clr & MOUNT_ATTR_NOSUID)
		clr_flags |= MNT_NOSUID;
	if (attr->attr_clr & MOUNT_ATTR_NODEV)
		clr_flags |= MNT_NODEV;
	if (attr->attr_clr & MOUNT_ATTR_NOEXEC)
		clr_flags |= MNT_NOEXEC;
	if (attr->attr_clr & MOUNT_ATTR_NODIRATIME)
		clr_flags |= MNT_NODIRATIME;

	if (attr->attr_set & MOUNT_ATTR_RDONLY)
		set_flags |= MNT_READONLY;
	if (attr->attr_set & MOUNT_ATTR_NOSUID)
		set_flags |= MNT_NOSUID;
	if (attr->attr_set & MOUNT_ATTR_NODEV)
		set_flags |= MNT_NODEV;
	if (attr->attr_set & MOUNT_ATTR_NOEXEC)
		set_flags |= MNT_NOEXEC;
	if (attr->attr_set & MOUNT_ATTR_NODIRATIME)
		set_flags |= MNT_NODIRATIME;

	if (attr->attr_clr & MOUNT_ATTR__ATIME) {
		clr_flags |= MNT_NOATIME | MNT_RELATIME;
		switch (attr->attr_set & MOUNT_ATTR__ATIME) {
		case MOUNT_ATTR_RELATIME:
			set_flags |= MNT_RELATIME;
			break;
		case MOUNT_ATTR_NOATIME:
			set_flags |= MNT_NOATIME;
			break;
		case MOUNT_ATTR_STRICTATIME:
			/* strictatime clears MNT_NOATIME | MNT_RELATIME */
			break;
		default:
			return -EINVAL;
		}
	}

	if (!clr_flags && !set_flags)
		return 0;

	/* Mirror fs/namespace.c lock checks: never clear MNT_LOCK_* flags. */
	if ((mnt_flags & MNT_LOCK_READONLY) &&
	    (clr_flags & MNT_READONLY) && !(set_flags & MNT_READONLY))
		return -EPERM;
	if ((mnt_flags & MNT_LOCK_NOSUID) &&
	    (clr_flags & MNT_NOSUID) && !(set_flags & MNT_NOSUID))
		return -EPERM;
	if ((mnt_flags & MNT_LOCK_NODEV) &&
	    (clr_flags & MNT_NODEV) && !(set_flags & MNT_NODEV))
		return -EPERM;
	if ((mnt_flags & MNT_LOCK_NOEXEC) &&
	    (clr_flags & MNT_NOEXEC) && !(set_flags & MNT_NOEXEC))
		return -EPERM;
	if ((mnt_flags & MNT_LOCK_ATIME) &&
	    (clr_flags & (MNT_NOATIME | MNT_RELATIME)))
		return -EPERM;

	mnt_flags = (mnt_flags & ~clr_flags) | set_flags;
	WRITE_ONCE(mnt->mnt.mnt_flags, mnt_flags);
	return 0;
}

int ds_userns_idmap_binds_prepare(void)
{
	unsigned long addr = kallsyms_name_to_addr("alloc_mnt_idmap");

	if (!addr)
		return -ENOENT;
	ds_alloc_mnt_idmap_fn = (struct mnt_idmap *(*)(struct user_namespace *))addr;
	return 0;
}

long __arm64_sys_ds_mount_setattr(const struct pt_regs *regs)
{
	int dfd = (int)regs->regs[0];
	const char __user *upath = (const char __user *)regs->regs[1];
	unsigned int flags = (unsigned int)regs->regs[2];
	struct mount_attr __user *uattr = (struct mount_attr __user *)regs->regs[3];
	size_t usize = (size_t)regs->regs[4];
	unsigned int lookup_flags = LOOKUP_AUTOMOUNT | LOOKUP_FOLLOW;
	struct mount_attr attr;
	struct user_namespace *mnt_userns = NULL;
	struct mnt_idmap *mnt_idmap = NULL;
	struct mnt_idmap *old_idmap;
	struct path target;
	struct mount *mnt;
	int err;

	if (!READ_ONCE(ds_userns_idmap_binds))
		return ds_userns_mount_setattr_original(regs);

	if (unlikely(usize > PAGE_SIZE))
		return -E2BIG;
	if (unlikely(usize < MOUNT_ATTR_SIZE_VER0))
		return -EINVAL;

	if (flags & ~(AT_EMPTY_PATH |
		      AT_RECURSIVE |
		      AT_SYMLINK_NOFOLLOW |
		      AT_NO_AUTOMOUNT))
		return -EINVAL;

	err = copy_struct_from_user(&attr, sizeof(attr), uattr, usize);
	if (err)
		return err;

	/* Forward all non-idmap mount_setattr calls to the native syscall. */
	if (!((attr.attr_set | attr.attr_clr) & MOUNT_ATTR_IDMAP))
		return ds_userns_mount_setattr_original(regs);

	if (flags & AT_RECURSIVE)
		return -EINVAL;
	if (attr.propagation)
		return -EINVAL;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	if (flags & AT_NO_AUTOMOUNT)
		lookup_flags &= ~LOOKUP_AUTOMOUNT;
	if (flags & AT_SYMLINK_NOFOLLOW)
		lookup_flags &= ~LOOKUP_FOLLOW;
	if (flags & AT_EMPTY_PATH)
		lookup_flags |= LOOKUP_EMPTY;

	err = ds_userns_build_mount_idmapped(&attr, usize, 0,
					     &mnt_userns, &mnt_idmap);
	if (err)
		return err;

	if (!mnt_userns) {
		err = -EINVAL;
		goto out_put;
	}

	if (!ds_alloc_mnt_idmap_fn) {
		err = -EOPNOTSUPP;
		goto out_put;
	}

	/* Require non-empty uid_map and gid_map before calling alloc_mnt_idmap. */
	if (!READ_ONCE(mnt_userns->uid_map.nr_extents) ||
	    !READ_ONCE(mnt_userns->gid_map.nr_extents)) {
		err = -EINVAL;
		goto out_put;
	}

	mnt_idmap = ds_alloc_mnt_idmap_fn(mnt_userns);
	if (IS_ERR(mnt_idmap)) {
		err = PTR_ERR(mnt_idmap);
		mnt_idmap = NULL;
		goto out_put;
	}

	err = user_path_at(dfd, upath, lookup_flags, &target);
	if (err)
		goto out_put;

	if (target.dentry != target.mnt->mnt_root) {
		err = -EINVAL;
		goto out_path;
	}

	mnt = real_mount(target.mnt);

	/*
	 * Hold namespace_sem (write) and mount_lock (write seqlock) across
	 * validation, mount-flag updates, and mnt_idmap installation (matching
	 * fs/namespace.c:do_mount_setattr). This prevents races with
	 * concurrent mount_setattr() or move_mount() on the anonymous clone.
	 */
	down_write(&namespace_sem);
	write_seqlock(&mount_lock);
	err = ds_userns_can_idmap_mount(mnt, mnt_userns, mnt_idmap, 0);
	if (err)
		goto out_unlock;

	old_idmap = READ_ONCE(mnt->mnt.mnt_idmap);
	if (old_idmap && old_idmap != &nop_mnt_idmap) {
		err = -EPERM;
		goto out_unlock;
	}

	err = ds_sync_mount_attrs(mnt, &attr);
	if (err)
		goto out_unlock;

	/*
	 * old_idmap is verified to be NULL or &nop_mnt_idmap under the locks,
	 * so no live allocated mnt_idmap is dropped here (no RCU UAF). On
	 * umount, the native kernel calls mnt_idmap_put() and frees it.
	 */
	WRITE_ONCE(mnt->mnt.mnt_idmap, mnt_idmap_get(mnt_idmap));
	err = 0;

out_unlock:
	write_sequnlock(&mount_lock);
	up_write(&namespace_sem);

out_path:
	path_put(&target);
out_put:
	if (mnt_idmap)
		mnt_idmap_put(mnt_idmap);
	if (mnt_userns)
		put_user_ns(mnt_userns);
	return err;
}
