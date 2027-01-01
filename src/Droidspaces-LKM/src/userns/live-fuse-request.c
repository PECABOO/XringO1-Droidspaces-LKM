/* SPDX-License-Identifier: GPL-2.0-only */
/* FUSE user-namespace paths from the pinned android16-6.12 DDK.
 * Copyright (C) 2001-2008 Miklos Szeredi <miklos@szeredi.hu>
 */
#include "fs/fuse/fuse_i.h"
#include "fs/mount.h"
#include <linux/file.h>
#include <linux/moduleparam.h>
#include <linux/nsproxy.h>
#include <linux/slab.h>
#include <linux/user_namespace.h>
#include "live-fuse.h"

#ifndef FUSE_CTL_SUPER_MAGIC
#define FUSE_CTL_SUPER_MAGIC 0x65735543
#endif

/*
 * Host opt-in for FUSE_PASSTHROUGH in child user namespaces.
 * Default false: behavior is identical to Wave 4A (FUSE_PASSTHROUGH is
 * stripped from FUSE_INIT and ds_userns_fuse_backing_open() returns -EPERM
 * for every child userns connection).
 */
bool ds_fuse_child_passthrough;
module_param(ds_fuse_child_passthrough, bool, 0444);
MODULE_PARM_DESC(ds_fuse_child_passthrough,
		 "Allow opt-in FUSE_PASSTHROUGH in child userns with zero-TOCTOU backing_open checks");

#include <linux/sched/signal.h>
extern struct kmem_cache *fuse_req_cachep;
extern void fuse_put_request(struct fuse_req *);
#define fuse_get_req ds_userns_fuse_get_req
static void fuse_request_init(struct fuse_mount *fm, struct fuse_req *req)
{
	INIT_LIST_HEAD(&req->list);
	INIT_LIST_HEAD(&req->intr_entry);
	init_waitqueue_head(&req->waitq);
	refcount_set(&req->count, 1);
	__set_bit(FR_PENDING, &req->flags);
	req->fm = fm;
}


static struct fuse_req *fuse_request_alloc(struct fuse_mount *fm, gfp_t flags)
{
	struct fuse_req *req = kmem_cache_zalloc(fuse_req_cachep, flags);
	if (req)
		fuse_request_init(fm, req);

	return req;
}


static bool fuse_block_alloc(struct fuse_conn *fc, bool for_background)
{
	return !fc->initialized || (for_background && fc->blocked);
}


static void fuse_drop_waiting(struct fuse_conn *fc)
{
	/*
	 * lockess check of fc->connected is okay, because atomic_dec_and_test()
	 * provides a memory barrier matched with the one in fuse_wait_aborted()
	 * to ensure no wake-up is missed.
	 */
	if (atomic_dec_and_test(&fc->num_waiting) &&
	    !READ_ONCE(fc->connected)) {
		/* wake up aborters */
		wake_up_all(&fc->blocked_waitq);
	}
}


struct fuse_req *fuse_get_req(struct mnt_idmap *idmap,
				     struct fuse_mount *fm,
				     bool for_background)
{
	struct fuse_conn *fc = fm->fc;
	struct fuse_req *req;
	bool no_idmap = !fm->sb || (fm->sb->s_iflags & SB_I_NOIDMAP);
	kuid_t fsuid;
	kgid_t fsgid;
	int err;

	atomic_inc(&fc->num_waiting);

	if (fuse_block_alloc(fc, for_background)) {
		err = -EINTR;
		if (wait_event_killable_exclusive(fc->blocked_waitq,
				!fuse_block_alloc(fc, for_background)))
			goto out;
	}
	/* Matches smp_wmb() in fuse_set_initialized() */
	smp_rmb();

	err = -ENOTCONN;
	if (!fc->connected)
		goto out;

	err = -ECONNREFUSED;
	if (fc->conn_error)
		goto out;

	req = fuse_request_alloc(fm, GFP_KERNEL);
	err = -ENOMEM;
	if (!req) {
		if (for_background)
			wake_up(&fc->blocked_waitq);
		goto out;
	}

	req->in.h.pid = pid_nr_ns(task_pid(current), fc->pid_ns);

	__set_bit(FR_WAITING, &req->flags);
	if (for_background)
		__set_bit(FR_BACKGROUND, &req->flags);

	/*
	 * Keep the old behavior when idmappings support was not
	 * declared by a FUSE server.
	 *
	 * For those FUSE servers who support idmapped mounts,
	 * we send UID/GID only along with "inode creation"
	 * fuse requests, otherwise idmap == &invalid_mnt_idmap and
	 * req->in.h.{u,g}id will be equal to FUSE_INVALID_UIDGID.
	 */
	fsuid = no_idmap ? current_fsuid() : mapped_fsuid(idmap, fc->user_ns);
	fsgid = no_idmap ? current_fsgid() : mapped_fsgid(idmap, fc->user_ns);
	req->in.h.uid = from_kuid(fc->user_ns, fsuid);
	req->in.h.gid = from_kgid(fc->user_ns, fsgid);

	if (no_idmap && unlikely(req->in.h.uid == ((uid_t)-1) ||
				 req->in.h.gid == ((gid_t)-1))) {
		fuse_put_request(req);
		return ERR_PTR(-EOVERFLOW);
	}

	return req;

 out:
	fuse_drop_waiting(fc);
	return ERR_PTR(err);
}

/* Native forced requests inline !USER_NS credential conversion.  Child
 * connections use private queue operations so this conversion is performed
 * exactly once, after construction and before handing the request to FUSE.
 * Normal requests were already mapped by ds_userns_fuse_get_req(). */
extern void process_init_reply(struct fuse_mount *, struct fuse_args *, int);
static void ds_fuse_init_reply(struct fuse_mount *fm, struct fuse_args *args,
			      int error)
{
	struct fuse_init_out *out = args->out_args[0].value;
	u64 flags = out->flags | (u64)out->flags2 << 32;
	u64 strip = FUSE_ALLOW_IDMAP;

	if (!READ_ONCE(ds_fuse_child_passthrough))
		strip |= FUSE_PASSTHROUGH;

	flags &= ~strip;
	out->flags = flags;
	out->flags2 = flags >> 32;
	process_init_reply(fm, args, error);
}

#ifdef DS_PORT_618
#define DS_FUSE_SYNC_PARAM
#define DS_FUSE_SYNC_ARG
#else
#define DS_FUSE_SYNC_PARAM , bool sync
#define DS_FUSE_SYNC_ARG , sync
#endif

static void ds_fuse_queue_req(struct fuse_iqueue *fiq, struct fuse_req *req
			      DS_FUSE_SYNC_PARAM)
{
	struct fuse_conn *fc = req->fm->fc;
	struct fuse_args *args = req->args;

	if (test_bit(FR_FORCE, &req->flags) && !args->nocreds) {
		req->in.h.uid = from_kuid_munged(fc->user_ns,
					      KUIDT_INIT(req->in.h.uid));
		req->in.h.gid = from_kgid_munged(fc->user_ns,
					      KGIDT_INIT(req->in.h.gid));
	}
	if (args->opcode == FUSE_INIT) {
		struct fuse_init_in *in = (void *)args->in_args[0].value;
		u64 flags = in->flags | (u64)in->flags2 << 32;
		u64 strip = FUSE_ALLOW_IDMAP;

		if (!READ_ONCE(ds_fuse_child_passthrough))
			strip |= FUSE_PASSTHROUGH;

		flags &= ~strip;
		in->flags = flags;
		in->flags2 = flags >> 32;
		args->end = ds_fuse_init_reply;
	}
	fuse_dev_fiq_ops.send_req(fiq, req DS_FUSE_SYNC_ARG);
}

static void ds_fuse_queue_forget(struct fuse_iqueue *fiq,
				 struct fuse_forget_link *forget DS_FUSE_SYNC_PARAM)
{
	fuse_dev_fiq_ops.send_forget(fiq, forget DS_FUSE_SYNC_ARG);
}

static void ds_fuse_queue_interrupt(struct fuse_iqueue *fiq,
				    struct fuse_req *req DS_FUSE_SYNC_PARAM)
{
	fuse_dev_fiq_ops.send_interrupt(fiq, req DS_FUSE_SYNC_ARG);
}

const struct fuse_iqueue_ops ds_userns_fuse_iq_ops = {
	.send_req = ds_fuse_queue_req,
	.send_forget = ds_fuse_queue_forget,
	.send_interrupt = ds_fuse_queue_interrupt,
};

extern ssize_t ds_userns_fuse_simple_request_original(struct mnt_idmap *,
					struct fuse_mount *, struct fuse_args *);
ssize_t ds_userns_fuse_simple_request(struct mnt_idmap *idmap,
				      struct fuse_mount *fm, struct fuse_args *args)
{
	unsigned int saved_size = 0;
	bool plain_lookup = false;
	ssize_t ret;

	if (fm->fc->user_ns != &init_user_ns) {
		if (args->opcode == FUSE_CANONICAL_PATH)
			return -EOPNOTSUPP;
		/* Do not accept Android's extra backing-file/BPF reply payload.
		 * The native copy-out path rejects oversized replies before it
		 * resolves any supplied backing fd. Plain LOOKUP remains valid. */
		plain_lookup = args->opcode == FUSE_LOOKUP && args->out_numargs == 2;
		if (plain_lookup) {
			saved_size = args->out_args[1].size;
			args->out_args[1].size = 0;
		}
	}
	ret = ds_userns_fuse_simple_request_original(idmap, fm, args);
	if (plain_lookup)
		args->out_args[1].size = saved_size;
	return ret;
}

/*
 * T54-1: Zero-TOCTOU opt-in FUSE_PASSTHROUGH guard for child userns.
 * Android 6.18.21 #if 0'd out the !fc->passthrough and !capable(CAP_SYS_ADMIN)
 * checks in fs/fuse/backing.c:fuse_backing_open(), allowing
 * FUSE_DEV_IOC_BACKING_OPEN even when FUSE_PASSTHROUGH is stripped from
 * FUSE_INIT.
 *
 * When ds_fuse_child_passthrough is false (default), fail closed (-EPERM)
 * for every child userns connection (identical to Wave 4A).
 * When ds_fuse_child_passthrough is true, validate child userns backing opens
 * on a single fget_raw() reference (zero TOCTOU):
 *  - fc->passthrough, ns_capable(fc_ns, CAP_SYS_ADMIN), and matching user_ns
 *  - non-O_PATH fd contained in current->nsproxy->mnt_ns
 *  - regular file, no FUSE-on-FUSE nesting (FUSE_SUPER_MAGIC /
 *    FUSE_CTL_SUPER_MAGIC), and s_stack_depth < fc->max_stack_depth
 *  - caller creds captured via prepare_creds() with NULL/OOM cleanup
 *
 * Native backing-open semantics are preserved verbatim for init_user_ns
 * (Android MediaProvider / /storage/emulated/0).
 *
 * Hooked directly via HOOK() (no trampoline): fuse_backing_open() is only
 * direct-called from fuse_dev_ioctl_backing_open(), so it may lack a kCFI
 * typeid prefix word, and direct entry replacement avoids relocating any
 * unverified prologue instructions while keeping strict kCFI intact.
 */
static void ds_fuse_backing_free(struct fuse_backing *fb)
{
	if (fb->file)
		fput(fb->file);
	put_cred(fb->cred);
	kfree_rcu(fb, rcu);
}

static int ds_fuse_backing_id_alloc(struct fuse_conn *fc,
				    struct fuse_backing *fb)
{
	int id;

	idr_preload(GFP_KERNEL);
	spin_lock(&fc->lock);
	id = idr_alloc_cyclic(&fc->backing_files_map, fb, 1, 0, GFP_ATOMIC);
	spin_unlock(&fc->lock);
	idr_preload_end();

	WARN_ON_ONCE(id == 0);
	return id;
}

int ds_userns_fuse_backing_open(struct fuse_conn *fc,
				struct fuse_backing_map *map)
{
	struct user_namespace *fc_ns;
	struct file *file;
	struct super_block *backing_sb;
	struct fuse_backing *fb;
	bool is_child;
	int res;

	if (!fc)
		return -EPERM;

	fc_ns = ds_fuse_normalize_user_ns(fc->user_ns);
	is_child = (fc_ns != &init_user_ns);
	if (is_child) {
		if (!READ_ONCE(ds_fuse_child_passthrough) ||
		    !fc->passthrough ||
		    !ns_capable(fc_ns, CAP_SYS_ADMIN) ||
		    ds_fuse_normalize_user_ns(current_cred()->user_ns) != fc_ns)
			return -EPERM;
	}

	if (map->flags || map->padding)
		return -EINVAL;

	file = fget_raw(map->fd);
	if (!file)
		return -EBADF;

	if (is_child) {
		struct mount *mnt = real_mount(file->f_path.mnt);

		if ((file->f_mode & FMODE_PATH) ||
		    !current->nsproxy ||
		    !current->nsproxy->mnt_ns ||
		    READ_ONCE(mnt->mnt_ns) != current->nsproxy->mnt_ns) {
			res = -EPERM;
			goto out_fput;
		}
	}

	res = d_is_dir(file->f_path.dentry) ? -EISDIR : -EINVAL;
	if (!d_is_reg(file->f_path.dentry))
		goto out_fput;

	backing_sb = file_inode(file)->i_sb;
	if (is_child &&
	    (backing_sb->s_magic == FUSE_SUPER_MAGIC ||
	     backing_sb->s_magic == FUSE_CTL_SUPER_MAGIC)) {
		res = -ELOOP;
		goto out_fput;
	}

	res = -ELOOP;
	if (backing_sb->s_stack_depth >= fc->max_stack_depth)
		goto out_fput;

	fb = kzalloc(sizeof(struct fuse_backing), GFP_KERNEL);
	res = -ENOMEM;
	if (!fb)
		goto out_fput;

	fb->file = file;
	fb->cred = prepare_creds();
	if (!fb->cred) {
		kfree(fb);
		goto out_fput;
	}
	refcount_set(&fb->count, 1);

	res = ds_fuse_backing_id_alloc(fc, fb);
	if (res < 0)
		ds_fuse_backing_free(fb);

	return res;

out_fput:
	fput(file);
	return res;
}

