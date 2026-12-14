// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include "core.h"
#include "symbols.h"

#define DS_DEFINE(name) typeof(ds_##name) ds_##name;
DS_DEVTMPFS_FUNCTIONS(DS_DEFINE)
DS_DEFINE(block_class)
#undef DS_DEFINE

int __nocfi ds_resolve_vfs_symbols(void)
{
#define DS_RESOLVE(name) \
	do { \
		ds_##name = (typeof(ds_##name))kallrecon_klp(#name); \
		if (!ds_##name) { \
			pr_err("ds_devtmpfs: missing %s\n", #name); \
			return -ENOENT; \
		} \
	} while (0);
	DS_DEVTMPFS_FUNCTIONS(DS_RESOLVE)
	DS_RESOLVE(block_class)
#undef DS_RESOLVE
	return 0;
}
