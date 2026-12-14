// SPDX-License-Identifier: GPL-2.0-only
/* VM-only ordinary exec stage; new namespaces and privileged files remain blocked. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/utsname.h>
#include <linux/cred.h>
#include <linux/user_namespace.h>
#include <linux/sched/task.h>
#include <linux/fs_struct.h>
#include <linux/mm_types.h>
#include <linux/binfmts.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <asm/ptrace.h>
#include "core.h"
#include "hk.h"
#include "hk_patch.h"
#include "hk_redir.h"
#include "test.h"
#include "task.h"
#include "fscontext.h"
#include "nsfs.h"
#include "mntlife.h"
#include "mnttree.h"
#include "fs/mount.h"
#include "superowner.h"

static struct hk_redir clone_hook, unshare_hook, exec_hook, execat_hook;
static struct hk_redir lifecycle[48];
static struct hk_redir mm_init_hook, mmdrop_hook;
static struct hk_redir ns_ioctl_hook, fs_open_tree_attr_hook, setns_hook;
static unsigned int initial_userns_refs;
static struct hk_redir statmount_hook, listmount_hook, dissolve_hook;
static struct hk_redir alloc_super_hook, destroy_super_work_hook;
extern void __nocfi ds_mtt_dissolve_dispatch(struct vfsmount *);
extern long __arm64_sys_ds_mtt_statmount(const struct pt_regs *);
extern long __arm64_sys_ds_mtt_listmount(const struct pt_regs *);

void __nocfi ds_mtt_dissolve_dispatch(struct vfsmount *mnt)
{
    struct mnt_namespace *ns = real_mount(mnt)->mnt_ns;
    if (ns && !IS_ERR(ns) && READ_ONCE(ns->ns.ops) == &ds_mtt_operations)
        ds_mtt_dissolve_on_fput(mnt);
    else
        ((void (*)(struct vfsmount *))dissolve_hook.orig)(mnt);
}

static struct super_block *__nocfi ds_sbo_alloc_super_dispatch(
        struct file_system_type *type, int flags, struct user_namespace *user_ns)
{
    /* With CONFIG_USER_NS=n, native alloc_super's owner argument is not a
     * reliable namespace pointer. Select the bounded child tmpfs case from
     * the caller's credential and retain the original allocator otherwise. */
    if (current_user_ns() != &init_user_ns && type &&
        !strcmp(type->name, "tmpfs"))
        return ds_sbo_alloc_super(type, flags, current_user_ns());
    return ((struct super_block *(*)(struct file_system_type *, int, struct user_namespace *))
            alloc_super_hook.orig)(type, flags, user_ns);
}

static void __nocfi ds_sbo_destroy_super_work_dispatch(struct work_struct *work)
{
    struct super_block *sb = container_of(work, struct super_block, destroy_work);
    if (sb->s_user_ns && sb->s_user_ns->parent)
        ds_sbo_destroy_super_work(work);
    else
        ((void (*)(struct work_struct *))destroy_super_work_hook.orig)(work);
}

long __nocfi ds_nsf_ioctl_original(struct file *file, unsigned int cmd, unsigned long arg)
{
    return ((long (*)(struct file *, unsigned int, unsigned long))ns_ioctl_hook.orig)(file, cmd, arg);
}

static long __nocfi ds_nsf_sys_open_tree_attr(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_open_tree_attr_hook.orig)(regs);
}

static long __nocfi ds_nsf_sys_setns(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))setns_hook.orig)(regs);
}


/* Staged boundary: inherited real fs_context FDs must not reach native
 * USER_NS=n parameter parsing, superblock creation, or mount mutation. */
static struct hk_redir fs_mount_hook;
static long __nocfi ds_fsc_sys_mount(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_mount_hook.orig)(regs);
}
static struct hk_redir fs_umount2_hook;
static long __nocfi ds_fsc_sys_umount2(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_umount2_hook.orig)(regs);
}
static struct hk_redir fs_fsopen_hook;
static long __nocfi ds_fsc_sys_fsopen(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return ds_sbo_fsopen(regs);
    return ((long (*)(const struct pt_regs *))fs_fsopen_hook.orig)(regs);
}
static struct hk_redir fs_fsconfig_hook;
static long __nocfi ds_fsc_sys_fsconfig(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns && !ds_sbo_fsconfig_allowed(regs)) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_fsconfig_hook.orig)(regs);
}
static struct hk_redir fs_fsmount_hook;
static long __nocfi ds_fsc_sys_fsmount(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return ds_sbo_fsmount(regs);
    return ((long (*)(const struct pt_regs *))fs_fsmount_hook.orig)(regs);
}
static struct hk_redir fs_fspick_hook;
static long __nocfi ds_fsc_sys_fspick(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_fspick_hook.orig)(regs);
}
static struct hk_redir fs_open_tree_hook;
static long __nocfi ds_fsc_sys_open_tree(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_open_tree_hook.orig)(regs);
}
static struct hk_redir fs_move_mount_hook;
static long __nocfi ds_fsc_sys_move_mount(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_move_mount_hook.orig)(regs);
}
static struct hk_redir fs_mount_setattr_hook;
static long __nocfi ds_fsc_sys_mount_setattr(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_mount_setattr_hook.orig)(regs);
}
static struct hk_redir fs_pivot_root_hook;
static long __nocfi ds_fsc_sys_pivot_root(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_pivot_root_hook.orig)(regs);
}
static struct hk_redir fs_chroot_hook;
static long __nocfi ds_fsc_sys_chroot(const struct pt_regs *regs)
{
    if (current_user_ns() != &init_user_ns) return -EOPNOTSUPP;
    return ((long (*)(const struct pt_regs *))fs_chroot_hook.orig)(regs);
}

extern int ds_exec_cap_bprm_creds_from_file(struct linux_binprm *, const struct file *);

static struct mm_struct *__nocfi ds_exec_mm_init(struct mm_struct *mm,
        struct task_struct *task, struct user_namespace *unused)
{
    /* USER_NS=n optimized away the third argument; never inspect it. */
    struct user_namespace *owner = get_user_ns(mm->user_ns ? mm->user_ns : current_user_ns());
    struct mm_struct *ret = ((struct mm_struct *(*)(struct mm_struct *, struct task_struct *,
        struct user_namespace *))mm_init_hook.orig)(mm, task, NULL);
    if (ret) { ret->user_ns = owner; ds_mnl_track_mm(ret, true); }
    else put_user_ns(owner);
    return ret;
}

static void __nocfi ds_exec_mmdrop(struct mm_struct *mm)
{
    struct user_namespace *owner = mm->user_ns;
    ds_mnl_track_mm(mm, false);
    ((void (*)(struct mm_struct *))mmdrop_hook.orig)(mm);
    put_user_ns(owner);
}

static struct proc_dir_entry *status_entry;
static bool ready;
extern long __arm64_sys_ds_getuid(const struct pt_regs *);
extern long __arm64_sys_ds_geteuid(const struct pt_regs *);
extern long __arm64_sys_ds_getgid(const struct pt_regs *);
extern long __arm64_sys_ds_getegid(const struct pt_regs *);
#define DECLARE_ID(name) extern long __arm64_sys_ds_##name(const struct pt_regs *)
DECLARE_ID(setuid); DECLARE_ID(setgid); DECLARE_ID(setreuid); DECLARE_ID(setregid);
DECLARE_ID(setresuid); DECLARE_ID(setresgid); DECLARE_ID(getresuid); DECLARE_ID(getresgid);
DECLARE_ID(setfsuid); DECLARE_ID(setfsgid); DECLARE_ID(getgroups); DECLARE_ID(setgroups);
extern int ds_task_cap_fix_setuid(struct cred *, const struct cred *, int);
extern void native_put_ucounts(struct ucounts *) __asm__("put_ucounts");

int ds_task_set_ucounts(struct cred *new)
{
    struct ucounts *old = new->ucounts, *next;
    if (old->ns == new->user_ns && uid_eq(old->uid, new->uid)) return 0;
    next = alloc_ucounts(new->user_ns, new->uid);
    if (!next) return -EAGAIN;
    new->ucounts = next;
    put_ucounts(old);
    return 0;
}

static long __nocfi task_unshare(const struct pt_regs *regs)
{
    unsigned long flags = regs->regs[0];
    struct cred *cred;
    int ret;
    if (flags != CLONE_NEWUSER) {
        if (current_user_ns() != &init_user_ns || flags & CLONE_NEWUSER)
            return -EOPNOTSUPP;
        return ((long (*)(const struct pt_regs *))unshare_hook.orig)(regs);
    }
    if (!thread_group_empty(current) || current->fs->users != 1)
        return -EINVAL;
    cred = prepare_creds();
    if (!cred) return -ENOMEM;
    ret = create_user_ns(cred);
    if (!ret) ret = ds_task_set_ucounts(cred);
    if (ret) { abort_creds(cred); return ret; }
    return commit_creds(cred);
}

static pid_t __nocfi task_clone(struct kernel_clone_args *args)
{
    /* VM-only: ordinary fork/threads share existing namespaces. New
     * namespace owners and exec-created mm objects are a later stage. */
    unsigned long namespace_flags = CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID |
        CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWNET | CLONE_NEWCGROUP | CLONE_NEWTIME;
    if ((args->flags & CLONE_NEWUSER) ||
        (current_user_ns() != &init_user_ns && args->flags & namespace_flags))
        return -EOPNOTSUPP;
    return ((pid_t (*)(struct kernel_clone_args *))clone_hook.orig)(args);
}

static long __nocfi task_exec(const struct pt_regs *regs)
{
    return ((long (*)(const struct pt_regs *))exec_hook.orig)(regs);
}

static long __nocfi task_execat(const struct pt_regs *regs)
{
    return ((long (*)(const struct pt_regs *))execat_hook.orig)(regs);
}

static unsigned long __nocfi resolve(const char *name)
{
    return kallrecon_klp ? kallrecon_klp(name) : 0;
}

static int install(struct hk_redir *hook, const char *name, unsigned long target)
{
    hook->adjust = hk_kprobe_adjust_pad;
    hook->guard = HK_REDIR_GUARD_CALLER;
    hook->pin = false;
    return hk_redir_install_at(hook, resolve(name), target, HK_REDIR_KPROBE);
}

static int status_show(struct seq_file *seq, void *unused)
{
    ds_userns_core_drain();
    seq_printf(seq, "userns=%d ready=%d stage=child-tmpfs-superblock-owner initial-ref=%u initial-ref-baseline=%u vm-only=1\n", ds_userns_core_live(), ready, ns_ref_read(&init_user_ns), initial_userns_refs);
    ds_mnl_dump_refs(seq);
    return 0;
}
DEFINE_SHOW_ATTRIBUTE(status);
static const struct proc_ops status_ops = {
    .proc_open = status_open,
    .proc_read = seq_read,
    .proc_lseek = seq_lseek,
    .proc_release = single_release,
};

static int __init task_init(void)
{
    struct hk_cfg cfg = {.resolve = resolve, .write = hk_write_kernel};
    struct { const char *name; unsigned long replacement; } hooks[] = {
        {"prepare_creds", (unsigned long)prepare_creds},
        {"copy_creds", (unsigned long)copy_creds},
        {"proc_ns_dir_lookup", (unsigned long)ds_nsf_proc_ns_dir_lookup},
        {"proc_ns_dir_readdir", (unsigned long)ds_nsf_proc_ns_dir_readdir},
        {"alloc_fs_context", (unsigned long)ds_fsc_alloc_fs_context},
        {"fs_context_for_mount", (unsigned long)ds_fsc_fs_context_for_mount},
        {"fs_context_for_submount", (unsigned long)ds_fsc_fs_context_for_submount},
        {"fs_context_for_reconfigure", (unsigned long)ds_fsc_fs_context_for_reconfigure},
        {"vfs_dup_fs_context", (unsigned long)ds_fsc_vfs_dup_fs_context},
        {"put_fs_context", (unsigned long)ds_fsc_put_fs_context},
        {"cap_bprm_creds_from_file", (unsigned long)ds_exec_cap_bprm_creds_from_file},
        {"__put_cred", (unsigned long)__put_cred},
        {"put_cred_rcu", (unsigned long)ds_userns_put_cred_rcu},
        {"alloc_ucounts", (unsigned long)alloc_ucounts},
        {"put_ucounts", (unsigned long)put_ucounts},
        {"inc_ucount", (unsigned long)inc_ucount},
        {"dec_ucount", (unsigned long)dec_ucount},
        {"inc_rlimit_ucounts", (unsigned long)inc_rlimit_ucounts},
        {"dec_rlimit_ucounts", (unsigned long)dec_rlimit_ucounts},
        {"inc_rlimit_get_ucounts", (unsigned long)inc_rlimit_get_ucounts},
        {"dec_rlimit_put_ucounts", (unsigned long)dec_rlimit_put_ucounts},
        {"proc_tgid_base_lookup", (unsigned long)ds_userns_tgid_lookup},
        {"proc_tid_base_lookup", (unsigned long)ds_userns_tid_lookup},
        {"proc_tgid_base_readdir", (unsigned long)ds_userns_tgid_readdir},
        {"proc_tid_base_readdir", (unsigned long)ds_userns_tid_readdir},
        {"__arm64_sys_getuid", (unsigned long)__arm64_sys_ds_getuid},
        {"__arm64_sys_geteuid", (unsigned long)__arm64_sys_ds_geteuid},
        {"__arm64_sys_getgid", (unsigned long)__arm64_sys_ds_getgid},
        {"__arm64_sys_getegid", (unsigned long)__arm64_sys_ds_getegid},
#define ID_HOOK(name) {"__arm64_sys_" #name, (unsigned long)__arm64_sys_ds_##name}
        ID_HOOK(setuid), ID_HOOK(setgid), ID_HOOK(setreuid), ID_HOOK(setregid),
        ID_HOOK(setresuid), ID_HOOK(setresgid), ID_HOOK(getresuid), ID_HOOK(getresgid),
        ID_HOOK(setfsuid), ID_HOOK(setfsgid), ID_HOOK(getgroups), ID_HOOK(setgroups),
        {"cap_task_fix_setuid", (unsigned long)ds_task_cap_fix_setuid},
    };
    struct { const char *name; struct hk_redir *hook; unsigned long replacement; } fs_hooks[] = {
        {"__arm64_sys_mount", &fs_mount_hook, (unsigned long)ds_fsc_sys_mount},
        {"__arm64_sys_umount", &fs_umount2_hook, (unsigned long)ds_fsc_sys_umount2},
        {"__arm64_sys_fsopen", &fs_fsopen_hook, (unsigned long)ds_fsc_sys_fsopen},
        {"__arm64_sys_fsconfig", &fs_fsconfig_hook, (unsigned long)ds_fsc_sys_fsconfig},
        {"__arm64_sys_fsmount", &fs_fsmount_hook, (unsigned long)ds_fsc_sys_fsmount},
        {"__arm64_sys_fspick", &fs_fspick_hook, (unsigned long)ds_fsc_sys_fspick},
        {"__arm64_sys_open_tree", &fs_open_tree_hook, (unsigned long)ds_fsc_sys_open_tree},
        {"__arm64_sys_move_mount", &fs_move_mount_hook, (unsigned long)ds_fsc_sys_move_mount},
        {"__arm64_sys_mount_setattr", &fs_mount_setattr_hook, (unsigned long)ds_fsc_sys_mount_setattr},
        {"__arm64_sys_pivot_root", &fs_pivot_root_hook, (unsigned long)ds_fsc_sys_pivot_root},
        {"__arm64_sys_chroot", &fs_chroot_hook, (unsigned long)ds_fsc_sys_chroot},
        {"__arm64_sys_open_tree_attr", &fs_open_tree_attr_hook, (unsigned long)ds_nsf_sys_open_tree_attr},
        {"__arm64_sys_setns", &setns_hook, (unsigned long)ds_nsf_sys_setns},
    };
    int ret;
    unsigned i;
    if (!of_machine_is_compatible("linux,dummy-virt") || strcmp(utsname()->release,
        "6.18.21-android17-5-g284297031c53-abogki553682993-4k")) return -EOPNOTSUPP;
    find_kallsyms_base();
    if (!kallrecon_klp) return -ENODATA;
    for (i = 0; i < ARRAY_SIZE(hooks); ++i)
        if (!resolve(hooks[i].name)) return -ENOENT;
    if (!resolve("alloc_super") || !resolve("destroy_super_work") ||
        !resolve("super_cache_scan") || !resolve("super_cache_count") ||
        !resolve("kernel_clone") || !resolve("__arm64_sys_unshare") ||
        !resolve("__arm64_sys_execve") || !resolve("__arm64_sys_execveat"))
        return -ENOENT;
    if (!ds_mtt_symbols_ready()) return -ENOENT;
    if (!resolve("legacy_init_fs_context") || !resolve("ns_ioctl")) return -ENOENT;
    if (READ_ONCE(init_user_ns.ns.ops) || init_user_ns.ns.ns_type != CLONE_NEWUSER)
        return -EOPNOTSUPP;
    for (i = 0; i < ARRAY_SIZE(fs_hooks); ++i)
        if (!resolve(fs_hooks[i].name)) return -ENOENT;
    ret = hk_init(&cfg);
    if (ret) return ret;
    ret = ds_userns_core_init();
    if (ret) return ret;
    ret = ds_userns_proc_prepare();
    if (ret) return ret;
    status_entry = proc_create("ds_userns_task", 0400, NULL, &status_ops);
    if (!status_entry) return -ENOMEM;
    /* VM-only activation remains pinned even if a later entry is unavailable. */
    __module_get(THIS_MODULE);
    /* Pin before publishing module-owned operations. USER_NS=n left ops NULL.
     * Keep the initial namespace permanent; never rewrite its reference count. */
    initial_userns_refs = ns_ref_read(&init_user_ns);
    WRITE_ONCE(init_user_ns.ns.ops, &userns_operations);
    smp_wmb();
    for (i = 0; i < ARRAY_SIZE(hooks); ++i) {
        ret = install(&lifecycle[i], hooks[i].name, hooks[i].replacement);
        if (ret) { pr_err("userns-task: %s failed %d\n", hooks[i].name, ret); return 0; }
    }
    for (i = 0; i < ARRAY_SIZE(fs_hooks); ++i) {
        ret = install(fs_hooks[i].hook, fs_hooks[i].name, fs_hooks[i].replacement);
        if (ret) { pr_err("userns-fscontext: gate %s failed %d\n", fs_hooks[i].name, ret); return 0; }
    }
    ret = install(&alloc_super_hook, "alloc_super", (unsigned long)ds_sbo_alloc_super_dispatch);
    if (!ret) ret = install(&destroy_super_work_hook, "destroy_super_work", (unsigned long)ds_sbo_destroy_super_work_dispatch);
    if (ret) { pr_err("userns-sbowner: superblock activation failed %d\n", ret); return 0; }
    ret = install(&dissolve_hook, "dissolve_on_fput", (unsigned long)ds_mtt_dissolve_dispatch);
    if (ret) { pr_err("userns-mntanon: dissolve hook activation failed %d\n", ret); return 0; }
    ret = install(&statmount_hook, "__arm64_sys_statmount", (unsigned long)__arm64_sys_ds_mtt_statmount);
    if (!ret) ret = install(&listmount_hook, "__arm64_sys_listmount", (unsigned long)__arm64_sys_ds_mtt_listmount);
    if (ret) { pr_err("userns-mnttree: query activation failed %d\n", ret); return 0; }
    ret = install(&ns_ioctl_hook, "ns_ioctl", (unsigned long)ds_nsf_ioctl);
    if (ret) { pr_err("userns-nsfs: ioctl activation failed %d\n", ret); return 0; }
    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);
    if (!ret) ret = install(&mmdrop_hook, "__mmdrop", (unsigned long)ds_exec_mmdrop);
    if (!ret) ret = install(&clone_hook, "kernel_clone", (unsigned long)task_clone);
    if (!ret) ret = install(&exec_hook, "__arm64_sys_execve", (unsigned long)task_exec);
    if (!ret) ret = install(&execat_hook, "__arm64_sys_execveat", (unsigned long)task_execat);
    if (!ret) ret = install(&unshare_hook, "__arm64_sys_unshare", (unsigned long)task_unshare);
    if (ret) pr_err("userns-task: activation failed %d\n", ret);
    else {
        ret = ds_fsc_fixture_init();
        if (ret) return 0;
        ret = ds_mnl_fixture_init();
        if (ret) return 0;
        ret = ds_mtt_fixture_init();
        if (ret) return 0;
        ready = true;
        pr_info("USERNS_SBOWNER_ACTIVE: VM-only child-owned tmpfs superblock and fsmount fixture; attachment blocked\n");
    }
    return 0;
}
module_init(task_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("VM-only 6.18 tmpfs superblock owner/fsmount lifecycle; no task installation");
