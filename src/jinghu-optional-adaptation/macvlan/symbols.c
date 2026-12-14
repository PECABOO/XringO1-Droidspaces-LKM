// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include "core.h"
#include "symbols.h"

#define DS_DEFINE(name) typeof(ds_##name) ds_##name;
DS_MACVLAN_FUNCTIONS(DS_DEFINE)
#undef DS_DEFINE

int __nocfi ds_resolve_macvlan_symbols(void)
{
    find_kallsyms_base();
    if (!kallrecon_klp)
        return -ENODATA;
#define DS_RESOLVE(name) \
    do { \
        ds_##name = (typeof(ds_##name))kallrecon_klp(#name); \
        if (!ds_##name) { \
            pr_err("ds_macvlan: missing native symbol %s\n", #name); \
            return -ENOENT; \
        } \
    } while (0);
    DS_MACVLAN_FUNCTIONS(DS_RESOLVE)
#undef DS_RESOLVE
    return 0;
}
