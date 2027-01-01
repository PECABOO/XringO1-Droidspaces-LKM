// SPDX-License-Identifier: GPL-2.0-only
/* Experimental entry replacements for the validated target kernel. */
#define pr_fmt(fmt) "droidspaces_ns: " fmt
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/stop_machine.h>
#include <linux/kallsyms.h>
#include <linux/pid_namespace.h>
#include <linux/nstree.h>
#include <linux/proc_ns.h>
#include <linux/proc_fs.h>
#include <linux/fs_context.h>
#include <linux/mnt_namespace.h>
#include <linux/file.h>
#include <uapi/linux/mount.h>
#include <asm/text-patching.h>
#include <asm/insn.h>
#include <asm/ptrace.h>
#include <asm/unistd.h>
#include <linux/sched/task.h>
#include <linux/bpf.h>
#include <linux/perf_event.h>
#include "fs/fuse/fuse_i.h"
#include "fs/mount.h"
#include "core.h"
#include "port.h"
#include "ipc-backend.h"
#ifdef DS_USERNS_LIVE
#include "../userns/live.h"
#include "../userns/live-fuse.h"
#include "../userns/live-idmap-binds.h"
#include <linux/user_namespace.h>
#include <linux/utsname.h>
extern u32 ds_userns_fuse_simple_request_original[];
extern u32 ds_userns_fuse_do_set_acl_original[];
extern u32 ds_userns_fuse_do_get_acl_original[];
extern u32 ds_userns_mm_init_original[];
extern u32 ds_userns_ns_ioctl_original[];
extern u32 ds_userns_sk_getsockopt_original[];
extern u32 ds_userns_fuse_get_tree_original[];
extern u32 ds_userns_ovl_fill_super_original[];
extern u32 ds_userns_fuse_conn_init_original[];
extern u32 ds_userns_memfd_create_original[];
extern long __arm64_sys_ds_reboot(const struct pt_regs *regs);
extern void ds_bpf_fini_seq_pidns(void *);
/*
 * T55 audit: fini_seq_pidns stays on a kprobe.  Measured on the g284 target
 * codegen (6.18.21 source, CONFIG_PID_NS=n, clang 21 -O2,
 * -mbranch-protection=pac-ret+bti, no CONFIG_FUNCTION_TRACER):
 *
 *   fini_seq_pidns:  bti c ; ret          <- 8 bytes; put_pid_ns() is an
 *                                            empty inline without PID_NS
 *   task_seq_start:  next kallsyms symbol, address-taken through task_seq_ops
 *
 * kCFI puts the 4-byte typeid of task_seq_start directly in front of it and
 * kallsyms folds it into the preceding size, so sprint_symbol() reports
 * 8 + 4 = 12 bytes and patch_limit(12) = 8.  That fits neither the 20-byte
 * literal-pool stub (needs 20) nor the 16-byte adrp/add/br stub (needs 16).
 * Only the 8-byte "bti c; b <module>" entry would fit, and it would replace
 * the native fini instead of running ahead of it.  Do not convert without
 * re-measuring the size on the exact target image.
 */
static int ds_userns_fini_seq_pre_handler(struct kprobe *probe,
						 struct pt_regs *regs)
{
	ds_bpf_fini_seq_pidns((void *)regs->regs[0]);
	return 0;
}
static struct kprobe ds_userns_fini_seq_kprobe = {
	.symbol_name = "fini_seq_pidns",
	.pre_handler = ds_userns_fini_seq_pre_handler,
};

#endif

extern const struct file_operations ds_proc_ns_dir_operations;
extern const struct inode_operations ds_proc_ns_dir_inode_operations;
extern long __arm64_sys_ds_setns(const struct pt_regs *regs);
extern void ds_delayed_put_pid(struct rcu_head *rcu);
extern int ds_proc_init_fs_context(struct fs_context *fc);
extern void ds_proc_kill_sb(struct super_block *sb);
extern pid_t ds_kernel_clone(struct kernel_clone_args *args);
extern int ds_ksys_unshare(unsigned long flags);
extern long ds_pidfd_ioctl(struct file *, unsigned int, unsigned long);
extern long (*ds_native_memfd_create)(const struct pt_regs *);
extern void ds_fuse_conn_init(struct fuse_conn *, struct fuse_mount *,
	struct user_namespace *, const struct fuse_iqueue_ops *, void *);
extern void ds_fuse_delayed_release(struct rcu_head *);
extern void *ds_cgroup_pidlist_start(struct seq_file *, loff_t *);
extern int ds_bpf_init_seq_pidns(void *, struct bpf_iter_aux_info *);
extern void ds_bpf_fini_seq_pidns(void *);
extern struct perf_event *ds_perf_event_alloc(struct perf_event_attr *, int,
	struct task_struct *, struct perf_event *, struct perf_event *,
	perf_overflow_handler_t, void *, int);
extern void ds_perf_free_event_rcu(struct rcu_head *);
extern u32 ds_perf_alloc_original[], ds_perf_free_original[], ds_pidfd_original[];

struct ds_pointer_hook {
	unsigned long *slot;
	unsigned long saved, replacement;
};
#ifndef DS_USERNS_LIVE
static struct ds_pointer_hook bpf_hooks[6];
#endif

static bool matching_cfi(unsigned long native, unsigned long replacement)
{
	u32 host_type, module_type;

	if (!IS_ENABLED(CONFIG_CFI))
		return true;
	return !safe_read(&host_type, (void *)(native - sizeof(u32)), sizeof(u32)) &&
		!safe_read(&module_type, (void *)(replacement - sizeof(u32)), sizeof(u32)) &&
		host_type == module_type;
}

#ifndef DS_USERNS_LIVE
static int write_pointer(unsigned long *slot, unsigned long value)
{
	u32 *words = (u32 *)slot;
	int ret = aarch64_insn_patch_text_nosync(words, lower_32_bits(value));
	return ret ? ret : aarch64_insn_patch_text_nosync(words + 1, upper_32_bits(value));
}
#endif

static int prepare_bpf_hooks(void)
{
#ifdef DS_USERNS_LIVE
	/* USER_NS builds replace the callback function entries directly. The
	 * callback slots live in const kernel data and are never text-patched. */
	return 0;
#else
	static const char *const names[] = { "task_seq_info", "task_file_seq_info", "task_vma_seq_info" };
	unsigned int i;
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		struct bpf_iter_seq_info *info = (void *)kallsyms_name_to_addr(names[i]);
		struct ds_pointer_hook *init = &bpf_hooks[i * 2], *fini = init + 1;
		if (!info)
			return -ENOENT;
		init->slot = (void *)&info->init_seq_private;
		fini->slot = (void *)&info->fini_seq_private;
		if (safe_read(&init->saved, init->slot, sizeof(init->saved)) ||
		    safe_read(&fini->saved, fini->slot, sizeof(fini->saved)) ||
		    init->saved != kallsyms_name_to_addr("init_seq_pidns") ||
		    fini->saved != kallsyms_name_to_addr("fini_seq_pidns"))
			return -EINVAL;
		init->replacement = (unsigned long)ds_bpf_init_seq_pidns;
		fini->replacement = (unsigned long)ds_bpf_fini_seq_pidns;
		if (!matching_cfi(init->saved, init->replacement) ||
		    !matching_cfi(fini->saved, fini->replacement))
			return -EPROTOTYPE;
	}
	return 0;
#endif
}

#define DECLARE_IPC_SYSCALL(name) extern long __arm64_sys_ds_##name(const struct pt_regs *)
DECLARE_IPC_SYSCALL(msgget);
DECLARE_IPC_SYSCALL(msgctl);
DECLARE_IPC_SYSCALL(msgsnd);
DECLARE_IPC_SYSCALL(msgrcv);
DECLARE_IPC_SYSCALL(semget);
DECLARE_IPC_SYSCALL(semctl);
DECLARE_IPC_SYSCALL(semop);
DECLARE_IPC_SYSCALL(semtimedop);
DECLARE_IPC_SYSCALL(shmget);
DECLARE_IPC_SYSCALL(shmctl);
DECLARE_IPC_SYSCALL(shmat);
DECLARE_IPC_SYSCALL(shmdt);
DECLARE_IPC_SYSCALL(mq_open);
DECLARE_IPC_SYSCALL(mq_unlink);
DECLARE_IPC_SYSCALL(mq_timedsend);
DECLARE_IPC_SYSCALL(mq_timedreceive);
DECLARE_IPC_SYSCALL(mq_notify);
DECLARE_IPC_SYSCALL(mq_getsetattr);
DECLARE_IPC_SYSCALL(reboot);
DECLARE_IPC_SYSCALL(memfd_create);
#ifdef DS_USERNS_LIVE
static bool ds_userns_reboot_kprobe_active;

static int ds_userns_reboot_pre_handler(struct kprobe *probe,
						struct pt_regs *regs)
{
	if (!READ_ONCE(ds_userns_reboot_kprobe_active) ||
	    task_active_pid_ns(current) == &init_pid_ns)
		return 0;

	/* Run the namespaced handler after leaving the kprobe exception context. */
	instruction_pointer_set(regs,
				(unsigned long)__arm64_sys_ds_reboot);
	return 1;
}

static struct kprobe ds_userns_reboot_kprobe = {
	.symbol_name = "__arm64_sys_reboot",
	.pre_handler = ds_userns_reboot_pre_handler,
};

int ds_userns_reboot_kprobe_preflight(void)
{
	int ret = register_kprobe(&ds_userns_reboot_kprobe);

	if (ret) {
		pr_err("reboot kprobe preflight failed: %d\n", ret);
		return ret;
	}
	unregister_kprobe(&ds_userns_reboot_kprobe);
	pr_info("reboot kprobe preflight passed\n");
	return 0;
}
#endif
#ifdef DS_USERNS_LIVE
extern long __arm64_sys_ds_chroot(const struct pt_regs *);
extern long __arm64_sys_ds_statmount(const struct pt_regs *);
extern long __arm64_sys_ds_listmount(const struct pt_regs *);
extern long __arm64_sys_ds_newfstat(const struct pt_regs *);
extern long __arm64_sys_ds_newfstatat(const struct pt_regs *);
extern long __arm64_sys_ds_setregid(const struct pt_regs *);
extern long __arm64_sys_ds_setgid(const struct pt_regs *);
extern long __arm64_sys_ds_setreuid(const struct pt_regs *);
extern long __arm64_sys_ds_setuid(const struct pt_regs *);
extern long __arm64_sys_ds_setresuid(const struct pt_regs *);
extern long __arm64_sys_ds_getresuid(const struct pt_regs *);
extern long __arm64_sys_ds_setresgid(const struct pt_regs *);
extern long __arm64_sys_ds_getresgid(const struct pt_regs *);
extern long __arm64_sys_ds_setfsuid(const struct pt_regs *);
extern long __arm64_sys_ds_setfsgid(const struct pt_regs *);
extern long __arm64_sys_ds_getgroups(const struct pt_regs *);
extern long __arm64_sys_ds_setgroups(const struct pt_regs *);
extern long __arm64_sys_ds_getuid(const struct pt_regs *);
extern long __arm64_sys_ds_geteuid(const struct pt_regs *);
extern long __arm64_sys_ds_getgid(const struct pt_regs *);
extern long __arm64_sys_ds_getegid(const struct pt_regs *);
#endif

#ifdef DS_USERNS_LIVE
#endif

#ifdef DS_USERNS_LIVE
struct ds_live_syscall_hook {
	const char *name;
	unsigned int nr;
	unsigned long replacement;
	unsigned long saved;
	u32 *original;
};

#define LIVE_SYSCALL(name, trampoline) { "__arm64_sys_" #name, __NR_##name, \
	(unsigned long)__arm64_sys_ds_##name, 0, trampoline }
static struct ds_live_syscall_hook live_syscalls[] = {
	LIVE_SYSCALL(memfd_create, ds_userns_memfd_create_original),
};
#undef LIVE_SYSCALL
static unsigned long *live_syscall_table;

static int prepare_live_syscalls(void)
{
	unsigned int i;

	live_syscall_table = (void *)kallsyms_name_to_addr("sys_call_table");
	if (!live_syscall_table)
		return -ENOENT;
	for (i = 0; i < ARRAY_SIZE(live_syscalls); i++) {
		struct ds_live_syscall_hook *hook = &live_syscalls[i];
		unsigned long native = kallsyms_name_to_addr(hook->name);

		if (!native || !hook->original || safe_read(&hook->saved,
					 &live_syscall_table[hook->nr],
					 sizeof(hook->saved)) || hook->saved != native) {
			pr_err("syscall %u no longer points to native %s\n",
			       hook->nr, hook->name);
			return -EOPNOTSUPP;
		}
		if (!matching_cfi(hook->saved, hook->replacement)) {
			pr_err("CFI type mismatch for syscall %s\n", hook->name);
			return -EPROTOTYPE;
		}
		if (!strcmp(hook->name, "__arm64_sys_memfd_create"))
			ds_native_memfd_create = (void *)hook->original;
	}
	return 0;
}
#endif

struct ds_hook {
	const char *name;
	unsigned long replacement;
	unsigned long address;
	u32 saved[5];
	u32 patch[5];
	u32 *original;
	unsigned int patch_words;
};

#define HOOK(name, target) { name, (unsigned long)(target), 0, { 0 }, { 0 }, NULL, 5 }
#define HOOK_ORIGINAL(name, target, original) { name, (unsigned long)(target), 0, { 0 }, { 0 }, original, 5 }
static struct ds_hook hooks[] = {
#ifdef DS_USERNS_LIVE
	HOOK_ORIGINAL("fuse_get_tree", ds_userns_fuse_get_tree, ds_userns_fuse_get_tree_original),
	HOOK_ORIGINAL("ovl_fill_super", ds_userns_ovl_fill_super, ds_userns_ovl_fill_super_original),
	HOOK_ORIGINAL("fuse_conn_init", ds_userns_fuse_conn_init_native,
		ds_userns_fuse_conn_init_original),
	HOOK_ORIGINAL("__fuse_simple_request", ds_userns_fuse_simple_request, ds_userns_fuse_simple_request_original),
	HOOK("fuse_backing_open", ds_userns_fuse_backing_open),
	HOOK("fuse_get_req", ds_userns_fuse_get_req),
	HOOK("fuse_parse_param", ds_userns_fuse_parse_param),
	HOOK("fuse_show_options", ds_userns_fuse_show_options),
	/*
	 * v1.2.3-exp fix #2 (audit section 7): the next three entry takeovers are
	 * unrelated to userns semantics and their bodies come from the
	 * android16-6.12 DDK, so they mismatch 6.18 in both prototype and
	 * semantics. Leave them to the native 6.18 implementation:
	 *
	 *   fuse_change_attributes_common  6.12 takes 5 args, 6.18 takes 6
	 *                                  (adds evict_ctr) -> lost inval_mask guard
	 *   fuse_fillattr                  depends on the cached_i_blkbits above
	 *   fuse_update_get_attr           cache-hit branch omits stat->blksize
	 *
	 * HOOK("fuse_change_attributes_common", ds_userns_fuse_change_attributes_common),
	 * HOOK("fuse_fillattr", ds_userns_fuse_fillattr),
	 */
	HOOK("fuse_allow_current_process", ds_userns_fuse_allow_current_process),
	HOOK("fuse_do_setattr", ds_userns_fuse_do_setattr),
	HOOK("fuse_get_acl", ds_userns_fuse_get_acl),
	HOOK("fuse_get_inode_acl", ds_userns_fuse_get_inode_acl),
	HOOK("fuse_set_acl", ds_userns_fuse_set_acl),
	HOOK("get_create_ext", ds_userns_fuse_get_create_ext),
	HOOK("fuse_permission", ds_userns_fuse_permission),
	HOOK("fuse_setattr", ds_userns_fuse_setattr),
	HOOK("fuse_getattr", ds_userns_fuse_getattr),
	/* v1.2.3-exp fix #2: see above.
	 * HOOK("fuse_update_get_attr", ds_userns_fuse_update_get_attr),
	 */
	HOOK_ORIGINAL("do_set_acl", ds_userns_fuse_do_set_acl, ds_userns_fuse_do_set_acl_original),
	HOOK_ORIGINAL("do_get_acl", ds_userns_fuse_do_get_acl, ds_userns_fuse_do_get_acl_original),
	HOOK_ORIGINAL("sk_getsockopt", ds_userns_sk_getsockopt, ds_userns_sk_getsockopt_original),
	HOOK("netlink_recvmsg", ds_userns_netlink_recvmsg),
	/*
	 * v1.2.3-exp fix #3 (audit section 7): drop the __scm_send takeover.
	 *
	 * The v35 body carries 6.12 semantics and loses the 6.18
	 * scm_replace_pid() -> pidfs_register_pid() contract, so a struct pid
	 * passed over SCM_CREDENTIALS/SCM_PIDFD never gets a pidfs attr. Later
	 * pidfs_alloc_file() then trips VFS_WARN_ON_ONCE(!pid->attr), and
	 * pidfs_coredump() dereferences attr->__pei unguarded.
	 *
	 * pidfs_register_pid is linkage=static on g284, so the module cannot
	 * link it and cannot repair this in place. The only userns work the body
	 * did was make_kuid(current_user_ns(), ...), which native __scm_send
	 * already does identically. Removing the hook is therefore lossless.
	 *
	 * HOOK("__scm_send", ds_userns_scm_send),
	 */
	HOOK("unix_dgram_recvmsg", ds_userns_unix_dgram_recvmsg_entry),
	HOOK("unix_seqpacket_recvmsg", ds_userns_unix_seqpacket_recvmsg),
	HOOK("__unix_dgram_recvmsg", ds_userns_unix_dgram_recvmsg),
	HOOK("unix_stream_read_generic", ds_userns_unix_stream_read_generic),
	HOOK("cgroup_init_fs_context", ds_userns_cgroup_init_fs_context),
	HOOK("copy_cgroup_ns", ds_userns_copy_cgroup_ns),
	HOOK("free_cgroup_ns", ds_userns_free_cgroup_ns),
	HOOK("css_rstat_flush", ds_css_rstat_flush),
	HOOK("css_rstat_updated", ds_css_rstat_updated),
	HOOK("copy_time_ns", ds_userns_copy_time_ns),
	HOOK("timens_put", ds_userns_timens_put),
	HOOK("timens_install", ds_userns_timens_install),
	HOOK("timens_on_fork", ds_userns_timens_on_fork),
	HOOK("free_time_ns", ds_userns_free_time_ns),
	HOOK("sysfs_init_fs_context", ds_userns_sysfs_init_fs_context),
	HOOK_ORIGINAL("ns_ioctl", ds_userns_ns_ioctl, ds_userns_ns_ioctl_original),
	HOOK("net_ns_get_ownership", ds_userns_net_ns_get_ownership),
	HOOK_ORIGINAL("mm_init", ds_userns_mm_init, ds_userns_mm_init_original),
	HOOK("__mmdrop", ds_userns_mmdrop),
	HOOK("begin_new_exec", ds_userns_begin_new_exec),
	HOOK("would_dump", ds_userns_would_dump),
	HOOK("cap_task_fix_setuid", ds_userns_cap_task_fix_setuid),
	HOOK("cap_task_prctl", ds_userns_cap_task_prctl),
	HOOK("cap_bprm_creds_from_file", ds_userns_cap_bprm_creds_from_file),
	HOOK("cap_inode_getsecurity", ds_userns_cap_inode_getsecurity),
	HOOK("cap_convert_nscap", ds_userns_cap_convert_nscap),
	HOOK("get_vfs_caps_from_disk", ds_userns_get_vfs_caps_from_disk),
	HOOK("mnt_may_suid", ds_userns_mnt_may_suid),
	HOOK("do_faccessat", ds_userns_do_faccessat),
	HOOK("chown_common", ds_userns_chown_common),
	HOOK("privileged_wrt_inode_uidgid", ds_userns_privileged_wrt_inode_uidgid),
	HOOK("capable_wrt_inode_uidgid", ds_userns_capable_wrt_inode_uidgid),
	HOOK("inode_owner_or_capable", ds_userns_inode_owner_or_capable),
	HOOK("set_is_seen", ds_userns_set_is_seen),
	HOOK("set_lookup", ds_userns_set_lookup),
	HOOK("proc_pid_status", ds_userns_proc_pid_status),
	HOOK("cp_statx", ds_userns_cp_statx),
	HOOK("alloc_fs_context", ds_userns_alloc_fs_context),
	HOOK("vfs_dup_fs_context", ds_userns_vfs_dup_fs_context),
	HOOK("put_fs_context", ds_userns_put_fs_context),
	HOOK("alloc_super", ds_userns_alloc_super),
	HOOK("destroy_super_work", ds_userns_destroy_super_work),
	HOOK("sget_fc", ds_userns_sget_fc),
	HOOK("sget", ds_userns_sget),
	HOOK("alloc_mnt_ns", ds_userns_alloc_mnt_ns),
	HOOK("copy_mnt_ns", ds_userns_copy_mnt_ns),
	HOOK("put_mnt_ns", ds_userns_put_mnt_ns),
	HOOK("namespace_unlock", ds_userns_namespace_unlock),
	HOOK("mnt_ns_release_rcu", ds_userns_mnt_ns_release_rcu),
	HOOK("mnt_ns_tree_remove", ds_userns_mnt_ns_tree_remove),
	HOOK("mnt_ns_release", ds_userns_mnt_ns_release),
	HOOK("free_mnt_ns", ds_userns_free_mnt_ns),
	HOOK("prepare_creds", ds_userns_prepare_creds),
	HOOK("prepare_kernel_cred", ds_userns_prepare_kernel_cred),
	HOOK("__put_cred", ds_userns_put_cred),
	HOOK("put_cred_rcu", ds_userns_put_cred_rcu),
	HOOK("copy_creds", ds_userns_copy_creds),
	HOOK("key_change_session_keyring", ds_userns_key_change_session_keyring),
	HOOK("alloc_ucounts", ds_un_alloc_ucounts),
	HOOK("put_ucounts", ds_un_put_ucounts),
	HOOK("inc_ucount", ds_un_inc_ucount),
	HOOK("dec_ucount", ds_un_dec_ucount),
	HOOK("inc_rlimit_ucounts", ds_un_inc_rlimit_ucounts),
	HOOK("dec_rlimit_ucounts", ds_un_dec_rlimit_ucounts),
	HOOK("inc_rlimit_get_ucounts", ds_un_inc_rlimit_get_ucounts),
	HOOK("dec_rlimit_put_ucounts", ds_un_dec_rlimit_put_ucounts),
	HOOK("is_rlimit_overlimit", ds_un_is_rlimit_overlimit),
	HOOK("copy_utsname", ds_un_copy_utsname),
	HOOK("free_uts_ns", ds_un_free_uts_ns),
	HOOK("proc_tgid_base_lookup", ds_userns_tgid_lookup),
	HOOK("proc_tid_base_lookup", ds_userns_tid_lookup),
	HOOK("proc_tgid_base_readdir", ds_userns_tgid_readdir),
	HOOK("proc_tid_base_readdir", ds_userns_tid_readdir),
	HOOK("init_seq_pidns", ds_bpf_init_seq_pidns),
#define USERNS_SYSCALL(name) HOOK("__arm64_sys_" #name, __arm64_sys_ds_##name)
	USERNS_SYSCALL(chroot),
	USERNS_SYSCALL(newfstat), USERNS_SYSCALL(newfstatat),
	USERNS_SYSCALL(setregid), USERNS_SYSCALL(setgid), USERNS_SYSCALL(setreuid),
	USERNS_SYSCALL(setuid), USERNS_SYSCALL(setresuid), USERNS_SYSCALL(getresuid),
	USERNS_SYSCALL(setresgid), USERNS_SYSCALL(getresgid), USERNS_SYSCALL(setfsuid),
	USERNS_SYSCALL(setfsgid), USERNS_SYSCALL(getgroups), USERNS_SYSCALL(setgroups),
	USERNS_SYSCALL(getuid), USERNS_SYSCALL(geteuid), USERNS_SYSCALL(getgid),
	USERNS_SYSCALL(getegid),
#undef USERNS_SYSCALL
	HOOK_ORIGINAL("__arm64_sys_memfd_create", __arm64_sys_ds_memfd_create,
		ds_userns_memfd_create_original),
	HOOK("__arm64_sys_msgget", __arm64_sys_ds_msgget),
	HOOK("__arm64_sys_msgctl", __arm64_sys_ds_msgctl),
	HOOK("__arm64_sys_msgsnd", __arm64_sys_ds_msgsnd),
	HOOK("__arm64_sys_msgrcv", __arm64_sys_ds_msgrcv),
	HOOK("__arm64_sys_semget", __arm64_sys_ds_semget),
	HOOK("__arm64_sys_semctl", __arm64_sys_ds_semctl),
	HOOK("__arm64_sys_semop", __arm64_sys_ds_semop),
	HOOK("__arm64_sys_semtimedop", __arm64_sys_ds_semtimedop),
	HOOK("__arm64_sys_shmget", __arm64_sys_ds_shmget),
	HOOK("__arm64_sys_shmctl", __arm64_sys_ds_shmctl),
	HOOK("__arm64_sys_shmat", __arm64_sys_ds_shmat),
	HOOK("__arm64_sys_shmdt", __arm64_sys_ds_shmdt),
	HOOK("__arm64_sys_mq_open", __arm64_sys_ds_mq_open),
	HOOK("__arm64_sys_mq_unlink", __arm64_sys_ds_mq_unlink),
	HOOK("__arm64_sys_mq_timedsend", __arm64_sys_ds_mq_timedsend),
	HOOK("__arm64_sys_mq_timedreceive", __arm64_sys_ds_mq_timedreceive),
	HOOK("__arm64_sys_mq_notify", __arm64_sys_ds_mq_notify),
	HOOK("__arm64_sys_mq_getsetattr", __arm64_sys_ds_mq_getsetattr),
	HOOK("__arm64_sys_statmount", __arm64_sys_ds_statmount),
	HOOK("__arm64_sys_listmount", __arm64_sys_ds_listmount),
#endif
	HOOK_ORIGINAL("perf_event_alloc", ds_perf_event_alloc, ds_perf_alloc_original),
	HOOK_ORIGINAL("free_event_rcu", ds_perf_free_event_rcu, ds_perf_free_original),
	HOOK("delayed_release", ds_fuse_delayed_release),
	HOOK("cgroup_pidlist_start", ds_cgroup_pidlist_start),
	HOOK_ORIGINAL("pidfd_ioctl", ds_pidfd_ioctl, ds_pidfd_original),
	HOOK("kernel_clone", ds_kernel_clone),
	HOOK("ksys_unshare", ds_ksys_unshare),
	HOOK("do_exit", ds_do_exit),
	HOOK("put_pid", ds_put_pid),
	HOOK("delayed_put_pid", ds_delayed_put_pid),
	HOOK("alloc_pid", ds_alloc_pid),
	HOOK("free_nsproxy", ds_free_nsproxy),
	HOOK("copy_namespaces", ds_copy_namespaces),
	HOOK("unshare_nsproxy_namespaces", ds_unshare_nsproxy_namespaces),
	HOOK("exec_task_namespaces", ds_exec_task_namespaces),
	HOOK("__arm64_sys_setns", __arm64_sys_ds_setns),
	HOOK("proc_init_fs_context", ds_proc_init_fs_context),
	HOOK("proc_kill_sb", ds_proc_kill_sb),
};
static bool hooks_prepared;

static struct ds_hook proc_hooks[2];
#ifdef DS_USERNS_LIVE
static struct ds_hook idmap_hooks[] = {
	HOOK("make_vfsuid", ds_userns_make_vfsuid),
	HOOK("make_vfsgid", ds_userns_make_vfsgid),
	HOOK("from_vfsuid", ds_userns_from_vfsuid),
	HOOK("from_vfsgid", ds_userns_from_vfsgid),
	HOOK_ORIGINAL("__arm64_sys_mount_setattr", __arm64_sys_ds_mount_setattr,
		      (u32 *)ds_userns_mount_setattr_original),
};
static bool idmap_hooks_active;
#endif

static bool movable_prologue(u32 op)
{
	/* NOP/PACIASP; stack allocation/frame pointer; stack stores, no PC operands. */
	return op == 0xd503201f || op == 0xd503233f || op == 0xd503245f ||
		op == 0xf800865e || /* SCS: str x30,[x18],#8 */
		(op & 0x7f800000) == 0x52800000 || /* MOVZ W/Xd, immediate */
		(op & 0x7f800000) == 0x72800000 || /* MOVK W/Xd, immediate */
		(op & 0x1f000000) == 0x11000000 || /* ADD/SUB immediate, no PC operands */
		(op & 0xffc003ff) == 0x910003fd ||
		(op & 0xffc003e0) == 0xf90003e0 || /* STR xN,[sp,#imm] */
		(op & 0xff8003e0) == 0xa90003e0 ||
		(op & 0xff8003e0) == 0xa98003e0;
}

#ifdef DS_USERNS_LIVE
/* Preserve the observed HMA UID Fake detour while replacing only the native
 * resume body. Other entry shapes fail the complete preflight. */
static int setuid_chain_offset(struct ds_hook *hook)
{
	unsigned long stub, original, inline_hook, target;
	u32 code[4], stub_code[2];
	s64 delta;

	if (strcmp(hook->name, "cap_task_fix_setuid") ||
	    (hook->saved[0] & 0xfc000000) != 0x14000000)
		return 0;
	stub = module_kallsyms_lookup_name("hma_uidfake:uf_setuid_stub");
	original = module_kallsyms_lookup_name("hma_uidfake:uf_setuid_orig");
	inline_hook = module_kallsyms_lookup_name("hma_uidfake:uf_setuid_inline_hook");
	delta = sign_extend64(hook->saved[0] & 0x03ffffff, 25) * 4;
	target = hook->address + delta;
	if (!stub || !original || !inline_hook || target != stub ||
	    safe_read(code, (void *)original, sizeof(code)) ||
	    safe_read(stub_code, (void *)stub, sizeof(stub_code)) ||
	    code[0] != 0x51000448 || (code[1] & 0xfc000000) != 0x14000000 ||
	    code[2] || code[3] || stub_code[0] != 0xd50324df ||
	    (stub_code[1] & 0xfc000000) != 0x14000000 ||
	    !matching_cfi(hook->address, hook->replacement) ||
	    !matching_cfi(inline_hook, hook->replacement))
		return -EOPNOTSUPP;
	delta = sign_extend64(code[1] & 0x03ffffff, 25) * 4;
	if (original + 4 + delta != hook->address + 4)
		return -EOPNOTSUPP;
	delta = sign_extend64(stub_code[1] & 0x03ffffff, 25) * 4;
	if (stub + 4 + delta != inline_hook)
		return -EOPNOTSUPP;
	pr_info("preserving HMA setuid entry; replacing native resume body\n");
	return 4;
}
#endif

/*
 * kCFI puts a 4-byte type hash immediately in front of every address-taken
 * function, and kallsyms folds those bytes into the *preceding* symbol's size.
 * A stub therefore must never write into the last 4 bytes of the reported
 * range: that word belongs to the next symbol, and overwriting it turns every
 * kCFI-checked indirect call to that neighbour into
 *
 *     CFI failure at <caller> (target: <neighbour>; expected type: 0x...)
 *     Internal error: Oops - CFI
 *
 * which is fatal (panic_on_oops=1 -> panic -> cold reset).  Observed in the
 * field: set_lookup (kernel/ucount.c) is exactly 20 bytes away from
 * set_permissions, so a 20-byte stub replaced the type hash of
 * set_permissions with the high half of the module address (0xffffffe8).
 */
static unsigned long patch_limit(unsigned long size)
{
	return size > sizeof(u32) ? size - sizeof(u32) : 0;
}

/*
 * 16-byte stub for symbols that are too close to the next type hash for the
 * 20-byte literal-pool stub:
 *
 *     bti c
 *     adrp x16, <replacement>
 *     add  x16, x16, #:lo12:<replacement>
 *     br   x16
 *
 * The kernel's own prefix (including the type hash at -4) is left intact.
 */
static int build_adrp_stub(struct ds_hook *hook)
{
	unsigned long pc = hook->address + 4;
	long pages = ((long)(hook->replacement & ~0xfffUL) -
		      (long)(pc & ~0xfffUL)) >> 12;
	u32 immlo, immhi;

	if (pages < -(1L << 20) || pages >= (1L << 20))
		return -ERANGE;
	immlo = (u32)pages & 0x3;
	immhi = ((u32)pages >> 2) & 0x7ffff;

	hook->patch[0] = 0xd503245f;					/* bti c */
	hook->patch[1] = 0x90000010 | (immlo << 29) | (immhi << 5);	/* adrp x16 */
	hook->patch[2] = 0x91000210 |
		((u32)(hook->replacement & 0xfff) << 10);		/* add x16,x16,#lo12 */
	hook->patch[3] = 0xd61f0200;					/* br x16 */
	hook->patch_words = 4;
	return 0;
}

static int prepare_hook(struct ds_hook *hook)
{
	char symbol[KSYM_SYMBOL_LEN];
	char *start, *end;
	unsigned long offset, size, limit;
	int entry_offset = 0;

	hook->address = kallsyms_name_to_addr(hook->name);
	if (!hook->address || (hook->address & 3) ||
	    safe_read(hook->saved, (void *)hook->address, sizeof(hook->saved)))
		return -ENOENT;
#ifdef DS_USERNS_LIVE
	if (hook->original) {
		u32 native_type_hash, trampoline_type_hash;

		if (safe_read(&native_type_hash, (void *)(hook->address - sizeof(u32)),
			      sizeof(native_type_hash)) ||
		    safe_read(&trampoline_type_hash, (void *)&hook->original[-1],
			      sizeof(trampoline_type_hash)))
			return -EFAULT;
		if (IS_ENABLED(CONFIG_CFI) && native_type_hash != trampoline_type_hash) {
			pr_err("trampoline CFI hash mismatch for %s native=%08x trampoline=%08x\n",
			       hook->name, native_type_hash, trampoline_type_hash);
			return -EPROTOTYPE;
		}
		if (!matching_cfi(hook->address, hook->replacement)) {
			pr_err("CFI type mismatch for original trampoline %s\n", hook->name);
			return -EPROTOTYPE;
		}
	}
#endif
#ifdef DS_USERNS_LIVE
	entry_offset = setuid_chain_offset(hook);
	if (entry_offset < 0)
		return entry_offset;
	if (entry_offset) {
		hook->address += entry_offset;
		if (safe_read(hook->saved, (void *)hook->address, sizeof(hook->saved)))
			return -EFAULT;
	}
#endif
	/* Direct entry branches preserve the host prefix. Local direct-call-only
	 * functions can lack a KCFI word; compare hashes only for pointer slots.
	 */
	sprint_symbol(symbol, hook->address);
	start = strchr(symbol, '+');
	if (!start) {
		pr_err("cannot parse hook symbol %s: %s\n", hook->name, symbol);
		return -EINVAL;
	}
	offset = simple_strtoul(start + 1, &end, 0);
	if (end == start + 1 || *end != '/') {
		pr_err("cannot parse hook offset %s: %s\n", hook->name, symbol);
		return -EINVAL;
	}
	start = end + 1;
	size = simple_strtoul(start, &end, 0);
	if (end == start || offset != entry_offset) {
		pr_err("hook range rejected %s symbol=%s offset=%lu adjusted=%d size=%lu patch=%zu\n",
		       hook->name, symbol, offset, entry_offset, size, sizeof(hook->saved));
		return -EINVAL;
	}
	limit = patch_limit(size);
	if (limit < entry_offset + sizeof(hook->saved)) {
		/* Too close to the next symbol's type hash for the 20-byte stub.
		 * A 16-byte adrp/add/br stub needs no literal pool. */
		if (!hook->original && !entry_offset && limit >= 16 &&
		    !build_adrp_stub(hook)) {
			pr_info("hook %s: 16-byte adrp stub (size=%lu limit=%lu) to keep the next symbol's kCFI type hash intact\n",
				hook->name, size, limit);
			return 0;
		}
		/* Preserve the function's indirect-call BTI landing pad and replace
		 * its first body instruction with a direct B to the module. */
		long distance = (long)hook->replacement - (long)(hook->address + 4);
		if (hook->original || entry_offset || limit < 8 ||
		    (hook->saved[0] & 0xffffff3f) != 0xd503241f ||
		    distance < -SZ_128M || distance >= SZ_128M || (distance & 3)) {
			pr_err("short hook entry is unsupported: %s size=%lu limit=%lu words=%08x %08x %08x %08x\n",
			       hook->name, size, limit, hook->saved[0], hook->saved[1],
			       hook->saved[2], hook->saved[3]);
			return -EOPNOTSUPP;
		}
		hook->patch[0] = hook->saved[0];
		hook->patch[1] = aarch64_insn_gen_branch_imm(hook->address + 4,
				hook->replacement, AARCH64_INSN_BRANCH_NOLINK);
		hook->patch_words = 2;
		return 0;
	}
	if (hook->original) {
		unsigned int i;
		long distance = (long)(hook->address + sizeof(hook->saved)) - (long)&hook->original[5];
		if (distance < -SZ_128M || distance >= SZ_128M || (distance & 3))
			return -ERANGE;
		for (i = 0; i < ARRAY_SIZE(hook->saved); i++) {
			if (!movable_prologue(hook->saved[i])) {
				pr_err("unsupported original prologue %s symbol=%s word=%u instructions=%08x %08x %08x %08x %08x\n",
				       hook->name, symbol, i, hook->saved[0],
				       hook->saved[1], hook->saved[2], hook->saved[3],
				       hook->saved[4]);
				return -EOPNOTSUPP;
			}
		}
	}
	/* Preserve a BTI landing pad and the preceding KCFI type hash. */
	hook->patch[0] = 0xd503245f;
	hook->patch[1] = 0x58000050;
	hook->patch[2] = 0xd61f0200;
	hook->patch[3] = lower_32_bits(hook->replacement);
	hook->patch[4] = upper_32_bits(hook->replacement);
	return 0;
}

static int write_hook(struct ds_hook *hook, bool restore)
{
	unsigned int i;
	int ret;

	for (i = 0; i < hook->patch_words; i++) {
		ret = aarch64_insn_patch_text_nosync((void *)(hook->address + i * 4),
					 restore ? hook->saved[i] : hook->patch[i]);
		if (ret) {
			pr_err("text patch %s word %u failed: %d\n", hook->name, i, ret);
			return ret;
		}
	}
	return 0;
}

/*
 * Trampolines live in module .text and nothing executes them until the
 * matching function entry is replaced inside the stop_machine transaction,
 * so they are filled in before it.  Every aarch64_insn_patch_text_nosync()
 * call takes patch_lock, maps a fixmap page (TLB flush), writes one word,
 * unmaps it (second TLB flush) and cleans the D-cache line; moving the
 * 10-word trampoline copies (12 trampolines = 120 of the ~900 writes) out
 * of the transaction shortens the window in which every other CPU is
 * halted without changing what the window has to contain.
 */
static int prepare_trampolines(void)
{
	unsigned int i, j;
	unsigned int main_done = 0;
#ifdef DS_USERNS_LIVE
	unsigned int idmap_done = 0;
#endif
	int ret;

	pr_info("activation stage: trampoline preparation (outside stop_machine)\n");
	for (i = 0; i < ARRAY_SIZE(hooks); i++) {
		struct ds_hook *h = &hooks[i];
		u32 code[10];

		if (!h->original)
			continue;
		memcpy(code, h->saved, sizeof(h->saved));
		code[5] = aarch64_insn_gen_branch_imm((unsigned long)&h->original[5],
			h->address + sizeof(h->saved), AARCH64_INSN_BRANCH_NOLINK);
		code[6] = code[7] = code[8] = code[9] = 0xd4200000;
		for (j = 0; j < ARRAY_SIZE(code); j++) {
			ret = aarch64_insn_patch_text_nosync(&h->original[j], code[j]);
			if (ret) {
				pr_err("trampoline patch %s word %u failed: %d\n",
				       h->name, j, ret);
				main_done = i + 1;
				goto rollback;
			}
		}
		main_done = i + 1;
	}
#ifdef DS_USERNS_LIVE
	if (idmap_hooks_active) {
		for (i = 0; i < ARRAY_SIZE(idmap_hooks); i++) {
			struct ds_hook *h = &idmap_hooks[i];
			u32 code[10];

			if (!h->original)
				continue;
			memcpy(code, h->saved, sizeof(h->saved));
			code[5] = aarch64_insn_gen_branch_imm((unsigned long)&h->original[5],
				h->address + sizeof(h->saved), AARCH64_INSN_BRANCH_NOLINK);
			code[6] = code[7] = code[8] = code[9] = 0xd4200000;
			for (j = 0; j < ARRAY_SIZE(code); j++) {
				ret = aarch64_insn_patch_text_nosync(&h->original[j], code[j]);
				if (ret) {
					pr_err("idmap trampoline patch %s word %u failed: %d\n",
					       h->name, j, ret);
					idmap_done = i + 1;
					goto rollback;
				}
			}
			idmap_done = i + 1;
		}
	}
#endif
	return 0;

rollback:
	/* No entry references a trampoline yet: put the BRK fill back. */
#ifdef DS_USERNS_LIVE
	for (i = idmap_done; i-- > 0;) {
		struct ds_hook *h = &idmap_hooks[i];

		if (!h->original)
			continue;
		for (j = 0; j < 10; j++)
			if (aarch64_insn_patch_text_nosync(&h->original[j], 0xd4200000))
				pr_err("idmap trampoline rollback %s word %u failed\n",
				       h->name, j);
	}
#endif
	for (i = main_done; i-- > 0;) {
		struct ds_hook *h = &hooks[i];

		if (!h->original)
			continue;
		for (j = 0; j < 10; j++)
			if (aarch64_insn_patch_text_nosync(&h->original[j], 0xd4200000))
				pr_err("trampoline rollback %s word %u failed\n",
				       h->name, j);
	}
	return ret;
}

static int install_stopped(void *unused)
{
	unsigned int i;
	int ret;

	pr_info("activation stage: function entry replacement\n");
	for (i = 0; i < ARRAY_SIZE(hooks); i++) {
		ret = write_hook(&hooks[i], false);
		if (ret)
			goto rollback;
	}
	pr_info("activation stage: procfs and namespace operations\n");
	for (i = 0; i < ARRAY_SIZE(proc_hooks); i++) {
		ret = write_hook(&proc_hooks[i], false);
		if (ret)
			goto rollback;
	}
#ifdef DS_USERNS_LIVE
	if (idmap_hooks_active) {
		for (i = 0; i < ARRAY_SIZE(idmap_hooks); i++) {
			ret = write_hook(&idmap_hooks[i], false);
			if (ret)
				goto rollback;
		}
	}
#endif
	WRITE_ONCE(init_pid_ns.ns.ops, &pidns_operations);
	WRITE_ONCE(ds_ipc_active, true);
#ifndef DS_USERNS_LIVE
	for (i = 0; i < ARRAY_SIZE(bpf_hooks); i++) {
		ret = write_pointer(bpf_hooks[i].slot, bpf_hooks[i].replacement);
		if (ret) {
			WRITE_ONCE(ds_ipc_active, false);
			WRITE_ONCE(init_pid_ns.ns.ops, NULL);
			goto rollback;
		}
	}
#endif
#ifdef DS_USERNS_LIVE
	WRITE_ONCE(init_user_ns.ns.ops, &userns_operations);
	ns_tree_add(&init_user_ns);
#endif
	/* The initial namespaces become discoverable only after activation is complete. */
	ns_tree_add(&init_pid_ns);
	ns_tree_add(&init_ipc_ns);
	return 0;

rollback:
#ifdef DS_USERNS_LIVE
	if (init_user_ns.ns.ns_id)
		ns_tree_remove(&init_user_ns);
	WRITE_ONCE(init_user_ns.ns.ops, NULL);
#endif
#ifndef DS_USERNS_LIVE
	for (i = 0; i < ARRAY_SIZE(bpf_hooks); i++)
		if (write_pointer(bpf_hooks[i].slot, bpf_hooks[i].saved))
			panic("droidspaces_ns: BPF rollback failed");
#endif
	/* Do not resume CPUs with an incomplete set of lifecycle replacements. */
	for (i = 0; i < ARRAY_SIZE(hooks); i++)
		if (write_hook(&hooks[i], true))
			panic("droidspaces_ns: hook rollback failed");
	for (i = 0; i < ARRAY_SIZE(proc_hooks); i++)
		if (write_hook(&proc_hooks[i], true))
			panic("droidspaces_ns: proc hook rollback failed");
#ifdef DS_USERNS_LIVE
	if (idmap_hooks_active) {
		for (i = 0; i < ARRAY_SIZE(idmap_hooks); i++)
			if (write_hook(&idmap_hooks[i], true))
				panic("droidspaces_ns: idmap hook rollback failed");
	}
#endif
	return ret;
}

int ds_hooks_prepare(void)
{
	unsigned int i;
	int ret;

	if (init_pid_ns.ns.ops || init_pid_ns.ns.ns_id
#ifdef DS_USERNS_LIVE
	    || init_user_ns.ns.ops || init_user_ns.ns.ns_id
#endif
	   )
		return -EOPNOTSUPP;
	ret = prepare_bpf_hooks();
	if (ret)
		return ret;
#ifdef DS_USERNS_LIVE
	ret = prepare_live_syscalls();
	if (ret)
		return ret;
#endif
	proc_hooks[0] = (struct ds_hook)HOOK("proc_ns_dir_readdir",
					ds_proc_ns_dir_operations.iterate_shared);
	proc_hooks[1] = (struct ds_hook)HOOK("proc_ns_dir_lookup",
					ds_proc_ns_dir_inode_operations.lookup);
	for (i = 0; i < ARRAY_SIZE(hooks); i++) {
		ret = prepare_hook(&hooks[i]);
		if (ret) {
			pr_err("cannot prepare hook %s: %d\n", hooks[i].name, ret);
			return ret;
		}
	}
	for (i = 0; i < ARRAY_SIZE(proc_hooks); i++) {
		ret = prepare_hook(&proc_hooks[i]);
		if (ret)
			return ret;
	}
#ifdef DS_USERNS_LIVE
	idmap_hooks_active = READ_ONCE(ds_userns_idmap_binds);
	if (idmap_hooks_active) {
		ret = ds_userns_idmap_binds_prepare();
		if (ret) {
			pr_err("cannot resolve alloc_mnt_idmap: %d\n", ret);
			idmap_hooks_active = false;
			return ret;
		}
		for (i = 0; i < ARRAY_SIZE(idmap_hooks); i++) {
			ret = prepare_hook(&idmap_hooks[i]);
			if (ret) {
				pr_err("cannot prepare idmap hook %s: %d\n",
				       idmap_hooks[i].name, ret);
				idmap_hooks_active = false;
				return ret;
			}
			if (IS_ENABLED(CONFIG_CFI) &&
			    !matching_cfi(idmap_hooks[i].address,
					  idmap_hooks[i].replacement)) {
				pr_err("CFI type mismatch for idmap hook %s\n",
				       idmap_hooks[i].name);
				idmap_hooks_active = false;
				return -EPROTOTYPE;
			}
		}
		pr_info("idmap_binds opt-in armed: %zu hooks prepared (prologue+kCFI verified)\n",
			ARRAY_SIZE(idmap_hooks));
	}
#endif
	pr_info("entry preflight passed: %zu functions; no patches written\n",
		ARRAY_SIZE(hooks) + ARRAY_SIZE(proc_hooks)
#ifdef DS_USERNS_LIVE
		+ (idmap_hooks_active ? ARRAY_SIZE(idmap_hooks) : 0)
#endif
	);
	hooks_prepared = true;
	return 0;
}

int ds_hooks_install(void)
{
	int ret;

#ifdef DS_USERNS_LIVE
	ret = hooks_prepared ? 0 : ds_hooks_prepare();
#else
	ret = ds_hooks_prepare();
#endif

	if (ret) {
		pr_err("activation: hook preflight failed: %d\n", ret);
		return ret;
	}
#ifdef DS_USERNS_LIVE
	ret = register_kprobe(&ds_userns_fini_seq_kprobe);
	if (ret) {
		pr_err("cannot register fini_seq_pidns kprobe: %d\n", ret);
		return ret;
	}
	ret = register_kprobe(&ds_userns_reboot_kprobe);
	if (ret) {
		pr_err("cannot register reboot kprobe: %d\n", ret);
		unregister_kprobe(&ds_userns_fini_seq_kprobe);
		return ret;
	}
#endif
	/* Objects in procfs can retain operation pointers after all tasks exit. */
	__module_get(THIS_MODULE);
	/*
	 * Trampolines are module text that no entry points at yet; write them
	 * before the transaction so stop_machine only has to carry the kernel
	 * text replacement and the namespace table updates.
	 */
	ret = prepare_trampolines();
	if (ret) {
		module_put(THIS_MODULE);
#ifdef DS_USERNS_LIVE
		unregister_kprobe(&ds_userns_reboot_kprobe);
		unregister_kprobe(&ds_userns_fini_seq_kprobe);
#endif
		return ret;
	}
	pr_info("activation: entering stop_machine transaction\n");
	ret = stop_machine(install_stopped, NULL, NULL);
	pr_info("activation: stop_machine transaction returned %d\n", ret);
	if (!ret) {
#ifdef DS_USERNS_LIVE
		WRITE_ONCE(ds_userns_reboot_kprobe_active, true);
#endif
		return 0;
	}
	if (ret) {
		pr_err("stop_machine hook transaction failed: %d\n", ret);
	#ifdef DS_USERNS_LIVE
		unregister_kprobe(&ds_userns_reboot_kprobe);
		unregister_kprobe(&ds_userns_fini_seq_kprobe);
	#endif
		module_put(THIS_MODULE);
	}
	return ret;
}
