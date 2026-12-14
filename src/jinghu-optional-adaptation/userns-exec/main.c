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

static struct hk_redir clone_hook, unshare_hook, exec_hook, execat_hook;
static struct hk_redir lifecycle[40];
static struct hk_redir mm_init_hook, mmdrop_hook;
extern int ds_exec_cap_bprm_creds_from_file(struct linux_binprm *, const struct file *);

static struct mm_struct *__nocfi ds_exec_mm_init(struct mm_struct *mm,
        struct task_struct *task, struct user_namespace *unused)
{
    /* USER_NS=n optimized away the third argument; never inspect it. */
    struct user_namespace *owner = get_user_ns(mm->user_ns ? mm->user_ns : current_user_ns());
    struct mm_struct *ret = ((struct mm_struct *(*)(struct mm_struct *, struct task_struct *,
        struct user_namespace *))mm_init_hook.orig)(mm, task, NULL);
    if (ret) ret->user_ns = owner;
    else put_user_ns(owner);
    return ret;
}

static void __nocfi ds_exec_mmdrop(struct mm_struct *mm)
{
    struct user_namespace *owner = mm->user_ns;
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
    seq_printf(seq, "userns=%d ready=%d stage=ordinary-exec vm-only=1\n", ds_userns_core_live(), ready);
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
    int ret;
    unsigned i;
    if (!of_machine_is_compatible("linux,dummy-virt") || strcmp(utsname()->release,
        "6.18.21-android17-5-g284297031c53-abogki553682993-4k")) return -EOPNOTSUPP;
    find_kallsyms_base();
    if (!kallrecon_klp) return -ENODATA;
    for (i = 0; i < ARRAY_SIZE(hooks); ++i)
        if (!resolve(hooks[i].name)) return -ENOENT;
    if (!resolve("kernel_clone") || !resolve("__arm64_sys_unshare") ||
        !resolve("__arm64_sys_execve") || !resolve("__arm64_sys_execveat"))
        return -ENOENT;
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
    for (i = 0; i < ARRAY_SIZE(hooks); ++i) {
        ret = install(&lifecycle[i], hooks[i].name, hooks[i].replacement);
        if (ret) { pr_err("userns-task: %s failed %d\n", hooks[i].name, ret); return 0; }
    }
    ret = install(&mm_init_hook, "mm_init", (unsigned long)ds_exec_mm_init);
    if (!ret) ret = install(&mmdrop_hook, "__mmdrop", (unsigned long)ds_exec_mmdrop);
    if (!ret) ret = install(&clone_hook, "kernel_clone", (unsigned long)task_clone);
    if (!ret) ret = install(&exec_hook, "__arm64_sys_execve", (unsigned long)task_exec);
    if (!ret) ret = install(&execat_hook, "__arm64_sys_execveat", (unsigned long)task_execat);
    if (!ret) ret = install(&unshare_hook, "__arm64_sys_unshare", (unsigned long)task_unshare);
    if (ret) pr_err("userns-task: activation failed %d\n", ret);
    else {
        ready = true;
        pr_info("USERNS_EXEC_ACTIVE: VM-only ordinary exec; privileged files/other namespace integration pending\n");
    }
    return 0;
}
module_init(task_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("VM-only 6.18 user namespace ordinary exec/mm lifecycle experiment");
