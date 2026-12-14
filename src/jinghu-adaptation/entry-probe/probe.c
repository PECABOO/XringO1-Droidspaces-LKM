// SPDX-License-Identifier: GPL-2.0-only
/* Temporary, manually loaded syscall entry route test. */
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <asm/ptrace.h>
#include "core.h"
#include "hk.h"
#include "hk_patch.h"
#include "hk_redir.h"

typedef long (*syscall_fn)(const struct pt_regs *);
static struct hk_redir unshare_hook, ipc_hook;
static atomic_t unshare_hits = ATOMIC_INIT(0), ipc_hits = ATOMIC_INIT(0);

static unsigned long __nocfi resolve(const char *name)
{
	return kallrecon_klp ? kallrecon_klp(name) : 0;
}

#define ENTRY __attribute__((target("branch-protection=bti"))) __nocfi noinline
static ENTRY long probe_unshare(const struct pt_regs *regs)
{
	long ret;
	if (!strcmp(current->comm, "ds-entry-test") && regs->regs[0] == 0x44535052) {
		atomic_inc(&unshare_hits);
		ret = -EUCLEAN;
	} else {
		ret = ((syscall_fn)unshare_hook.orig)(regs);
	}
	hk_redir_leave(&unshare_hook);
	return ret;
}

static ENTRY long probe_ipc(const struct pt_regs *regs)
{
	long ret;
	if (!strcmp(current->comm, "ds-entry-test") && regs->regs[0] == 0x44535052) {
		atomic_inc(&ipc_hits);
		ret = -EUCLEAN;
	} else {
		ret = ((syscall_fn)ipc_hook.orig)(regs);
	}
	hk_redir_leave(&ipc_hook);
	return ret;
}

static int __init probe_init(void)
{
	struct hk_cfg cfg = { .resolve = resolve, .write = hk_write_kernel };
	unsigned long addr;
	int ret;
	find_kallsyms_base();
	if (!kallrecon_klp)
		return -ENODATA;
	ret = hk_init(&cfg);
	if (ret)
		return ret;
	unshare_hook.adjust = hk_kprobe_adjust_pad;
	unshare_hook.pin = true;
	addr = resolve("__arm64_sys_unshare");
	ret = hk_redir_install_at(&unshare_hook, addr,
		(unsigned long)probe_unshare, HK_REDIR_KPROBE);
	if (ret)
		goto out;
	ipc_hook.adjust = hk_kprobe_adjust_pad;
	ipc_hook.pin = true;
	addr = resolve("__arm64_sys_msgget");
	ret = hk_redir_install_at(&ipc_hook, addr,
		(unsigned long)probe_ipc, HK_REDIR_KPROBE);
	if (ret) {
		hk_redir_remove(&unshare_hook);
		goto out;
	}
	pr_info("ds_entry_probe: ready, unshare=%lx ipc=%lx\n",
		unshare_hook.orig, ipc_hook.orig);
	return 0;
out:
	hk_exit();
	return ret;
}

static void __exit probe_exit(void)
{
	hk_redir_remove(&ipc_hook);
	hk_redir_remove(&unshare_hook);
	pr_info("ds_entry_probe: unshare_hits=%d ipc_hits=%d inflight=%u\n",
		atomic_read(&unshare_hits), atomic_read(&ipc_hits), hk_redir_inflight());
	hk_exit();
}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Manual jinghu syscall entry route experiment");
