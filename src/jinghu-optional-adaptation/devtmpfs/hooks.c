// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/kobject.h>
#include "core.h"
#include "hk.h"
#include "hk_patch.h"
#include "hk_redir.h"
#include "port.h"

extern struct kset *devices_kset;
static struct hk_redir add_hook, del_hook;

static unsigned long __nocfi resolve(const char *name)
{
	return kallrecon_klp ? kallrecon_klp(name) : 0;
}

int __nocfi ds_device_add_original(struct device *dev)
{
	return ((int (*)(struct device *))add_hook.orig)(dev);
}

void __nocfi ds_device_del_original(struct device *dev)
{
	((void (*)(struct device *))del_hook.orig)(dev);
}

int ds_hooks_prepare(void)
{
	struct hk_cfg cfg = { .resolve = resolve, .write = hk_write_kernel };
	unsigned long address;

	find_kallsyms_base();
	if (!kallrecon_klp)
		return -ENODATA;
	address = resolve("devices_kset");
	if (!address || safe_read(&devices_kset, (void *)address, sizeof(devices_kset)) ||
	    !devices_kset || !resolve("device_add") || !resolve("device_del"))
		return -ENOENT;
	return hk_init(&cfg);
}

int ds_hooks_install(void)
{
	int ret;

	add_hook.adjust = hk_kprobe_adjust_pad;
	add_hook.guard = HK_REDIR_GUARD_CALLER;
	add_hook.pin = true;
	ret = hk_redir_install_at(&add_hook, resolve("device_add"),
				 (unsigned long)ds_device_add, HK_REDIR_KPROBE);
	if (ret)
		return ret;
	del_hook.adjust = hk_kprobe_adjust_pad;
	del_hook.guard = HK_REDIR_GUARD_CALLER;
	del_hook.pin = true;
	ret = hk_redir_install_at(&del_hook, resolve("device_del"),
				 (unsigned long)ds_device_del, HK_REDIR_KPROBE);
	if (ret) {
		int rollback = hk_redir_remove(&add_hook);
		if (rollback)
			pr_err("ds_devtmpfs: add-hook rollback failed: %d\n", rollback);
	}
	return ret;
}

void ds_hooks_exit(void)
{
	hk_exit();
}
