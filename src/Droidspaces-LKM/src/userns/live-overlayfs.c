// SPDX-License-Identifier: GPL-2.0-only
/*
 * T54-3: Opt-in userxattr-only native overlayfs support for child user
 * namespaces on GKI 6.18.21 (CONFIG_USER_NS=n).
 *
 * Disabled by default (ds_userns_overlayfs=0). When disabled, child userns
 * overlay mounts are rejected with -EOPNOTSUPP in both
 * ds_userns_alloc_fs_context() and ds_userns_ovl_fill_super(), matching the
 * existing fuse-overlayfs fallback behavior 100%.
 *
 * When explicitly enabled (ds_userns_overlayfs=1):
 *   - Only userxattr mounts are permitted in child user namespaces.
 *   - Mounting without userxattr is strictly rejected with -EPERM (never
 *     forges trusted.overlay.* write privileges or relabels to init_user_ns).
 *   - Requires ns_capable(fc->user_ns, CAP_SYS_ADMIN) and matching
 *     current_cred()->user_ns == fc->user_ns == sb->s_user_ns.
 *   - Initial-userns mounts pass straight through untouched.
 */
#include <linux/build_bug.h>
#include <linux/capability.h>
#include <linux/cred.h>
#include <linux/fs.h>
#include <linux/fs_context.h>
#include <linux/moduleparam.h>
#include <linux/ratelimit.h>
#include <linux/user_namespace.h>
#include "fs/overlayfs/ovl_entry.h"
#include "fs/overlayfs/params.h"
#include "live.h"

/* OVL_REDIRECT_NOFOLLOW from fs/overlayfs/params.h (GKI 6.18.21). */
#define DS_OVL_REDIRECT_NOFOLLOW 2

bool ds_userns_overlayfs;
module_param(ds_userns_overlayfs, bool, 0444);
MODULE_PARM_DESC(ds_userns_overlayfs,
		 "Allow opt-in userxattr-only native overlayfs mounts in child user namespaces");

extern int ds_userns_ovl_fill_super_original(struct super_block *sb,
					     struct fs_context *fc);
extern void ovl_free_fs(struct ovl_fs *ofs);
extern const struct xattr_handler * const *ovl_xattr_handlers(struct ovl_fs *ofs);

/*
 * Verify critical struct layouts match g284-vmlinux.btf exactly.
 */
static void __attribute__((unused)) ds_ovl_btf_layout_check(void)
{
	BUILD_BUG_ON(sizeof(struct ovl_config) != 64);
	BUILD_BUG_ON(offsetof(struct ovl_config, userxattr) != 53);
	BUILD_BUG_ON(sizeof(struct ovl_fs) != 232);
	BUILD_BUG_ON(offsetof(struct ovl_fs, config) != 56);
	BUILD_BUG_ON(offsetof(struct ovl_fs, creator_cred) != 120);
	BUILD_BUG_ON(offsetof(struct ovl_fs, noxattr) != 129);
	BUILD_BUG_ON(sizeof(struct ovl_fs_context) != 88);
	BUILD_BUG_ON(offsetof(struct ovl_fs_context, set) != 56);
}

int ds_userns_overlayfs_check_mount(struct user_namespace *user_ns)
{
	if (!READ_ONCE(ds_userns_overlayfs))
		return -EOPNOTSUPP;
	if (!user_ns || user_ns == &init_user_ns)
		return 0;
	if (!ns_capable(user_ns, CAP_SYS_ADMIN))
		return -EPERM;
	return 0;
}

int ds_userns_ovl_fill_super(struct super_block *sb, struct fs_context *fc)
{
	struct ovl_fs *ofs = sb->s_fs_info;
	struct ovl_fs_context *ctx = fc ? fc->fs_private : NULL;
	struct user_namespace *child_ns;
	int err;

	if (!fc || !fc->user_ns || fc->user_ns == &init_user_ns)
		return ds_userns_ovl_fill_super_original(sb, fc);

	child_ns = fc->user_ns;

	if (!READ_ONCE(ds_userns_overlayfs)) {
		err = -EOPNOTSUPP;
		goto reject;
	}

	if (child_ns != current_user_ns() ||
	    current_cred()->user_ns != child_ns ||
	    sb->s_user_ns != child_ns) {
		pr_info_ratelimited("droidspaces_ns: child userns overlayfs user_ns mismatch\n");
		err = -EPERM;
		goto reject;
	}

	if (!ns_capable(child_ns, CAP_SYS_ADMIN)) {
		err = -EPERM;
		goto reject;
	}

	if (!ofs)
		return -EINVAL;

	/*
	 * Strict userxattr-only enforcement: never permit child userns mounts
	 * to fall back to trusted.overlay.* or forge init_user_ns privileges.
	 */
	if (!ofs->config.userxattr) {
		pr_info_ratelimited("droidspaces_ns: child userns overlayfs requires userxattr\n");
		err = -EPERM;
		goto reject;
	}

	/*
	 * Reject explicit options incompatible with userxattr-only child userns
	 * mounts. Note: when CONFIG_OVERLAY_FS_REDIRECT_ALWAYS_FOLLOW=y,
	 * ovl_init_fs_context() defaults redirect_mode to OVL_REDIRECT_FOLLOW
	 * and ovl_fs_params_verify() silently lowers it to OVL_REDIRECT_NOFOLLOW
	 * for userxattr mounts unless ctx->set.redirect is explicitly set.
	 */
	if (ofs->config.metacopy || ofs->config.nfs_export ||
	    ofs->config.index ||
	    (ctx && ctx->set.redirect &&
	     ofs->config.redirect_mode != DS_OVL_REDIRECT_NOFOLLOW)) {
		pr_info_ratelimited("droidspaces_ns: child userns overlayfs rejected incompatible option\n");
		err = -EINVAL;
		goto reject;
	}

	/*
	 * Ensure creator_cred (if overridden via override_creds) belongs to
	 * the same child user namespace as fc->user_ns.
	 */
	if (ofs->creator_cred && ofs->creator_cred->user_ns != child_ns) {
		pr_info_ratelimited("droidspaces_ns: child userns overlayfs creator_cred user_ns mismatch\n");
		err = -EPERM;
		goto reject;
	}

	/*
	 * On GKI 6.18.21 (CONFIG_USER_NS=n), vmlinux inlines current_user_ns()
	 * as &init_user_ns, so fs/overlayfs/super.c:1385 trips
	 * WARN_ON(fc->user_ns != current_user_ns()) and returns -EIO.
	 * That line is the sole access to fc->user_ns / current_user_ns() in
	 * ovl_fill_super(); prepare_creds() clones current->cred (verified to
	 * carry child_ns above), never init_cred. Temporarily present
	 * &init_user_ns only across the native call, and always restore
	 * child_ns immediately on return.
	 */
	WRITE_ONCE(fc->user_ns, &init_user_ns);
	err = ds_userns_ovl_fill_super_original(sb, fc);
	WRITE_ONCE(fc->user_ns, child_ns);
	if (err) {
		/*
		 * Native ovl_fill_super() frees ofs and clears sb->s_fs_info
		 * on error (fs/overlayfs/super.c:1564-1566). Do not double-free.
		 */
		return err;
	}

	/*
	 * Post-mount sanity invariants: confirm userxattr remained active,
	 * sb->s_xattr points to ovl_user_xattr_handlers (never trusted), and
	 * neither sb->s_user_ns nor ofs->creator_cred escaped child_ns.
	 */
	ofs = sb->s_fs_info;
	if (WARN_ON_ONCE(!ofs || !ofs->config.userxattr ||
			 sb->s_xattr != ovl_xattr_handlers(ofs) ||
			 sb->s_user_ns != child_ns ||
			 !ofs->creator_cred ||
			 ofs->creator_cred->user_ns != child_ns)) {
		pr_err_ratelimited("droidspaces_ns: child userns overlayfs post-mount invariant failed; rejecting\n");
		/*
		 * Do NOT jump to reject: ovl_fill_super() already set sb->s_root
		 * and sb->s_op, so generic_shutdown_super() will call ovl_sync_fs()
		 * and ovl_put_super() -> ovl_free_fs(ofs) on return -EPERM.
		 */
		return -EPERM;
	}
	return 0;

reject:
	if (ofs) {
		ovl_free_fs(ofs);
		sb->s_fs_info = NULL;
	}
	return err;
}
