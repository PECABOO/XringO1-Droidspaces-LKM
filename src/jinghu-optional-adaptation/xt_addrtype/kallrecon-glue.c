// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>
#include <linux/module.h>

#include "core.h"
#include "ds-xt-addrtype-kallrecon.h"

static int (*real_xt_register_matches)(struct xt_match *match,
					       unsigned int n);
static void (*real_xt_unregister_matches)(struct xt_match *match,
						  unsigned int n);
static unsigned int (*real_inet_dev_addr_type)(struct net *net,
						       const struct net_device *dev,
						       __be32 addr);
static int (*real_ipv6_chk_addr)(struct net *net,
					const struct in6_addr *addr,
					const struct net_device *dev,
					int strict);
static int (*real_nf_ip6_route)(struct net *net, struct dst_entry **dst,
				struct flowi *fl, bool strict);

int ds_xt_addrtype_resolve_symbols(void)
{
	find_kallsyms_base();
	if (!klnum_val || !kallrecon_klp)
		return -ENOENT;

	real_xt_register_matches = (void *)kallsyms_name_to_addr("xt_register_matches");
	real_xt_unregister_matches = (void *)kallsyms_name_to_addr("xt_unregister_matches");
	real_inet_dev_addr_type = (void *)kallsyms_name_to_addr("inet_dev_addr_type");
	real_ipv6_chk_addr = (void *)kallsyms_name_to_addr("ipv6_chk_addr");
	real_nf_ip6_route = (void *)kallsyms_name_to_addr("__nf_ip6_route");

	if (!real_xt_register_matches || !real_xt_unregister_matches ||
	    !real_inet_dev_addr_type || !real_ipv6_chk_addr ||
	    !real_nf_ip6_route)
		return -ENOENT;

	return 0;
}

int ds_xt_register_matches(struct xt_match *match, unsigned int n)
{
	return real_xt_register_matches(match, n);
}

void ds_xt_unregister_matches(struct xt_match *match, unsigned int n)
{
	real_xt_unregister_matches(match, n);
}

unsigned int ds_xt_inet_dev_addr_type(struct net *net,
				      const struct net_device *dev,
				      __be32 addr)
{
	return real_inet_dev_addr_type(net, dev, addr);
}

int ds_xt_ipv6_chk_addr(struct net *net, const struct in6_addr *addr,
			const struct net_device *dev, int strict)
{
	return real_ipv6_chk_addr(net, addr, dev, strict);
}

int ds_xt_nf_ip6_route(struct net *net, struct dst_entry **dst,
		       struct flowi *fl, bool strict)
{
	return real_nf_ip6_route(net, dst, fl, strict);
}

static int __init ds_xt_addrtype_init(void)
{
	int ret = ds_xt_addrtype_resolve_symbols();

	if (ret)
		return ret;

	return ds_xt_addrtype_register();
}

static void __exit ds_xt_addrtype_exit(void)
{
	ds_xt_addrtype_unregister();
}

module_init(ds_xt_addrtype_init);
module_exit(ds_xt_addrtype_exit);
