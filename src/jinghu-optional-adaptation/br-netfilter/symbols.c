// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include "core.h"
#include "symbols.h"

#define DS_DEFINE(name) typeof(ds_##name) ds_##name __ro_after_init;
DS_BRNF_FUNCTIONS(DS_DEFINE)
DS_BRNF_DATA(DS_DEFINE)
#undef DS_DEFINE

int __init ds_resolve_brnf_symbols(void)
{
	find_kallsyms_base();
	if (!kallrecon_klp) {
		pr_err("ds_br_netfilter: kallrecon_klp unavailable\n");
		return -ENODATA;
	}

#define DS_RESOLVE(name) \
	do { \
		unsigned long addr = kallrecon_klp(#name); \
		if (!addr) { \
			pr_err("ds_br_netfilter: missing native symbol %s\n", #name); \
			return -ENOENT; \
		} \
		ds_##name = (typeof(ds_##name))addr; \
	} while (0);
	DS_BRNF_FUNCTIONS(DS_RESOLVE)
	DS_BRNF_DATA(DS_RESOLVE)
#undef DS_RESOLVE
	return 0;
}
