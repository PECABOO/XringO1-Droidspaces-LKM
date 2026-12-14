/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_XT_ADDRTYPE_KALLRECON_H
#define DS_XT_ADDRTYPE_KALLRECON_H

#include <linux/netdevice.h>
#include <linux/netfilter/x_tables.h>
#include <linux/netfilter_ipv6.h>
#include <net/addrconf.h>
#include <net/route.h>

int ds_xt_addrtype_resolve_symbols(void);
int ds_xt_addrtype_register(void);
void ds_xt_addrtype_unregister(void);

int ds_xt_register_matches(struct xt_match *match, unsigned int n);
void ds_xt_unregister_matches(struct xt_match *match, unsigned int n);
unsigned int ds_xt_inet_dev_addr_type(struct net *net,
				      const struct net_device *dev,
				      __be32 addr);
int ds_xt_ipv6_chk_addr(struct net *net, const struct in6_addr *addr,
			const struct net_device *dev, int strict);
int ds_xt_nf_ip6_route(struct net *net, struct dst_entry **dst,
		       struct flowi *fl, bool strict);

#endif
