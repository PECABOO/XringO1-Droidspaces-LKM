/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_MACVLAN_SYMBOLS_H
#define DS_MACVLAN_SYMBOLS_H
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <net/ip.h>

#define DS_MACVLAN_FUNCTIONS(X) \
    X(__dev_forward_skb) \
    X(dev_forward_skb) \
    X(dev_mc_add_excl) \
    X(eth_header_cache) \
    X(eth_header_cache_update) \
    X(ip_check_defrag) \
    X(ndo_dflt_fdb_dump)

#define DS_DECLARE(name) extern typeof(&name) ds_##name;
DS_MACVLAN_FUNCTIONS(DS_DECLARE)
#undef DS_DECLARE
int ds_resolve_macvlan_symbols(void);

#define __dev_forward_skb ds___dev_forward_skb
#define dev_forward_skb ds_dev_forward_skb
#define dev_mc_add_excl ds_dev_mc_add_excl
#define ip_check_defrag ds_ip_check_defrag
#endif
