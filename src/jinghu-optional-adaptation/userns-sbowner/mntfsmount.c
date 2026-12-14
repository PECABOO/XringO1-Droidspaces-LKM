
#include <linux/capability.h>
#include <linux/anon_inodes.h>
#include <linux/cred.h>
#include <linux/fs_context.h>
#include <linux/file.h>
#include <linux/mnt_idmapping.h>
#include <linux/namei.h>
#include <linux/nsproxy.h>
#include <linux/security.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include <uapi/linux/mount.h>
#include "fs/mount.h"
#include "fs/internal.h"
#include "fscontext.h"
#include "superowner.h"
#define FSMOUNT_VALID_FLAGS (MOUNT_ATTR_RDONLY | MOUNT_ATTR_NOSUID | MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR__ATIME | MOUNT_ATTR_NODIRATIME | MOUNT_ATTR_NOSYMFOLLOW)
extern struct rw_semaphore namespace_sem;
extern const struct file_operations fscontext_fops;
extern struct vfsmount *vfs_create_mount(struct fs_context *);
extern void vfs_clean_context(struct fs_context *);
extern bool ds_sbo_mount_too_revealing(const struct super_block *, int *) __asm__("mount_too_revealing");
extern struct mnt_namespace *ds_mtt_alloc_mnt_ns(struct user_namespace *, bool);
extern void ds_mtt_mnt_add_to_ns(struct mnt_namespace *, struct mount *);
extern void ds_mtt_dissolve_on_fput(struct vfsmount *);

static unsigned int ds_sbo_attr_flags_to_mnt_flags(u64 attr_flags)
{
	unsigned int mnt_flags = 0;

	if (attr_flags & MOUNT_ATTR_RDONLY)
		mnt_flags |= MNT_READONLY;
	if (attr_flags & MOUNT_ATTR_NOSUID)
		mnt_flags |= MNT_NOSUID;
	if (attr_flags & MOUNT_ATTR_NODEV)
		mnt_flags |= MNT_NODEV;
	if (attr_flags & MOUNT_ATTR_NOEXEC)
		mnt_flags |= MNT_NOEXEC;
	if (attr_flags & MOUNT_ATTR_NODIRATIME)
		mnt_flags |= MNT_NODIRATIME;
	if (attr_flags & MOUNT_ATTR_NOSYMFOLLOW)
		mnt_flags |= MNT_NOSYMFOLLOW;

	return mnt_flags;
}

static void ds_sbo_warn_mandlock(void)
{
	pr_warn_once("=======================================================\n"
		     "WARNING: The mand mount option has been deprecated and\n"
		     "         and is ignored by this kernel. Remove the mand\n"
		     "         option from the mount to silence this warning.\n"
		     "=======================================================\n");
}

long ds_sbo_fsmount(const struct pt_regs *regs)
{
	int fs_fd = regs->regs[0];
	unsigned int flags = regs->regs[1];
	unsigned int attr_flags = regs->regs[2];
	struct mnt_namespace *ns;
	struct fs_context *fc;
	struct file *file;
	struct path newmount;
	struct mount *mnt;
	unsigned int mnt_flags = 0;
	long ret;

	if (!ns_capable(current_cred()->user_ns, CAP_SYS_ADMIN))
		return -EPERM;

	if ((flags & ~(FSMOUNT_CLOEXEC)) != 0)
		return -EINVAL;

	if (attr_flags & ~FSMOUNT_VALID_FLAGS)
		return -EINVAL;

	mnt_flags = ds_sbo_attr_flags_to_mnt_flags(attr_flags);

	switch (attr_flags & MOUNT_ATTR__ATIME) {
	case MOUNT_ATTR_STRICTATIME:
		break;
	case MOUNT_ATTR_NOATIME:
		mnt_flags |= MNT_NOATIME;
		break;
	case MOUNT_ATTR_RELATIME:
		mnt_flags |= MNT_RELATIME;
		break;
	default:
		return -EINVAL;
	}

	CLASS(fd, f)(fs_fd);
	if (fd_empty(f))
		return -EBADF;

	if (fd_file(f)->f_op != &fscontext_fops)
		return -EINVAL;

	fc = fd_file(f)->private_data;
	if (!ds_sbo_allowed_fs_context(fc->fs_type, FS_CONTEXT_FOR_MOUNT) ||
	    fc->user_ns != current_user_ns()) { ret = -EOPNOTSUPP; goto err_unlock; }

	ret = mutex_lock_interruptible(&fc->uapi_mutex);
	if (ret < 0)
		return ret;

	/* There must be a valid superblock or we can't mount it */
	ret = -EINVAL;
	if (!fc->root)
		goto err_unlock;

	ret = -EPERM;
	if (ds_sbo_mount_too_revealing(fc->root->d_sb, &mnt_flags)) {
		errorfcp(fc, "VFS", "Mount too revealing");
		goto err_unlock;
	}

	ret = -EBUSY;
	if (fc->phase != FS_CONTEXT_AWAITING_MOUNT)
		goto err_unlock;



	newmount.mnt = vfs_create_mount(fc);
	if (IS_ERR(newmount.mnt)) {
		ret = PTR_ERR(newmount.mnt);
		goto err_unlock;
	}
	newmount.dentry = dget(fc->root);
	newmount.mnt->mnt_flags = mnt_flags;

	/* We've done the mount bit - now move the file context into more or
	 * less the same state as if we'd done an fspick().  We don't want to
	 * do any memory allocation or anything like that at this point as we
	 * don't want to have to handle any errors incurred.
	 */
	vfs_clean_context(fc);

	ns = ds_mtt_alloc_mnt_ns(current->nsproxy->mnt_ns->user_ns, true);
	if (IS_ERR(ns)) {
		ret = PTR_ERR(ns);
		goto err_path;
	}
	mnt = real_mount(newmount.mnt);
	ns->root = mnt;
	ns->nr_mounts = 1;
	ds_mtt_mnt_add_to_ns(ns, mnt);
	mntget(newmount.mnt);

	/* Attach to an apparent O_PATH fd with a note that we need to unmount
	 * it, not just simply put it.
	 */
	file = dentry_open(&newmount, O_PATH, fc->cred);
	if (IS_ERR(file)) {
		ds_mtt_dissolve_on_fput(newmount.mnt);
		ret = PTR_ERR(file);
		goto err_path;
	}
	file->f_mode |= FMODE_NEED_UNMOUNT;

	ret = get_unused_fd_flags((flags & FSMOUNT_CLOEXEC) ? O_CLOEXEC : 0);
	if (ret >= 0)
		fd_install(ret, file);
	else
		fput(file);

err_path:
	path_put(&newmount);
err_unlock:
	mutex_unlock(&fc->uapi_mutex);
	return ret;
}

bool ds_sbo_allowed_fs_context(struct file_system_type *type, unsigned int purpose)
{
    return current_user_ns() != &init_user_ns && type &&
           !strcmp(type->name, "tmpfs") && purpose == FS_CONTEXT_FOR_MOUNT;
}

long ds_sbo_fsopen(const struct pt_regs *regs)
{
    const char __user *user_name = (const char __user *)regs->regs[0];
    unsigned int flags = regs->regs[1];
    struct file_system_type *type;
    struct fs_context *fc;
    char *name;
    int fd;

    if (!ns_capable(current_user_ns(), CAP_SYS_ADMIN)) return -EPERM;
    if (flags & ~FSOPEN_CLOEXEC) return -EINVAL;
    name = strndup_user(user_name, PAGE_SIZE);
    if (IS_ERR(name)) return PTR_ERR(name);
    if (strcmp(name, "tmpfs")) { kfree(name); return -EOPNOTSUPP; }
    type = get_fs_type(name);
    kfree(name);
    if (!type) return -ENODEV;
    fc = ds_fsc_fs_context_for_mount(type, 0);
    put_filesystem(type);
    if (IS_ERR(fc)) return PTR_ERR(fc);
    fc->phase = FS_CONTEXT_CREATE_PARAMS;
    fc->log.log = kzalloc(sizeof(*fc->log.log), GFP_KERNEL);
    if (!fc->log.log) { ds_fsc_put_fs_context(fc); return -ENOMEM; }
    refcount_set(&fc->log.log->usage, 1);
    fc->log.log->owner = fc->fs_type->owner;
    fd = anon_inode_getfd("[fscontext]", &fscontext_fops, fc,
                          O_RDWR | (flags & FSOPEN_CLOEXEC ? O_CLOEXEC : 0));
    if (fd < 0) ds_fsc_put_fs_context(fc);
    return fd;
}

bool ds_sbo_fsconfig_allowed(const struct pt_regs *regs)
{
    int fd = regs->regs[0];
    unsigned int cmd = regs->regs[1];
    struct fd context;
    struct fs_context *fc;
    char *key;
    bool allowed = false;

    if (cmd == FSCONFIG_CMD_CREATE)
        allowed = !regs->regs[2] && !regs->regs[3] && !regs->regs[4];
    else if (cmd == FSCONFIG_SET_STRING && regs->regs[2] && regs->regs[3] && !regs->regs[4]) {
        key = strndup_user((const char __user *)regs->regs[2], 256);
        if (IS_ERR(key)) return false;
        allowed = !strcmp(key, "size") || !strcmp(key, "mode");
        kfree(key);
    }
    if (!allowed) return false;
    context = fdget(fd);
    if (fd_empty(context)) return false;
    if (fd_file(context)->f_op != &fscontext_fops) { fdput(context); return false; }
    fc = fd_file(context)->private_data;
    allowed = fc && fc->fs_type && !strcmp(fc->fs_type->name, "tmpfs") &&
              fc->user_ns == current_user_ns();
    fdput(context);
    return allowed;
}

