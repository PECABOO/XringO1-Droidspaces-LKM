// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include "core.h"
#include "symbols.h"

#define DS_DEFINE(name) typeof(ds_##name) ds_##name __ro_after_init;
DS_MACVLAN_FUNCTIONS(DS_DEFINE)
#undef DS_DEFINE

int __init ds_resolve_macvlan_symbols(void)
{
	find_kallsyms_base();
	if (!kallrecon_klp) {
		pr_err("ds_macvlan: kallrecon_klp unavailable\n");
		return -ENODATA;
	}

#define DS_RESOLVE(name) \
	do { \
		unsigned long addr = kallrecon_klp(#name); \
		if (!addr) { \
			pr_err("ds_macvlan: missing native symbol %s\n", #name); \
			return -ENOENT; \
		} \
		ds_##name = (typeof(ds_##name))addr; \
	} while (0);
	DS_MACVLAN_FUNCTIONS(DS_RESOLVE)
#undef DS_RESOLVE
	return 0;
}
