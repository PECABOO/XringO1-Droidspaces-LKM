// SPDX-License-Identifier: GPL-2.0-only
/*
 * IPv6 legacy NAT table, adapted from Linux net/ipv6/netfilter/ip6table_nat.c.
 * Copyright (c) 2011 Patrick McHardy <kaber@trash.net>
 * The target keeps the NAT core but trims the module exports used by this table.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv6.h>
#include <linux/netfilter_ipv6/ip6_tables.h>
#include <linux/ipv6.h>
#include <net/ipv6.h>
#include <net/netfilter/nf_nat.h>
#include "core.h"

#define NAT_SYMBOLS(X) \
	X(ip6t_do_table) \
	X(ip6t_alloc_initial_table) \
	X(ip6t_register_table) \
	X(ip6t_unregister_table_exit) \
	X(xt_find_table) \
	X(xt_register_template) \
	X(xt_unregister_template) \
	X(nf_nat_ipv6_register_fn) \
	X(nf_nat_ipv6_unregister_fn)

#define DECLARE_SYMBOL(name) static typeof(&name) ds_##name __ro_after_init;
NAT_SYMBOLS(DECLARE_SYMBOL)
#undef DECLARE_SYMBOL

static unsigned long __init resolve(const char *name)
{
	return kallrecon_klp ? kallrecon_klp(name) : 0;
}

static int __init resolve_nat_symbols(void)
{
	find_kallsyms_base();
	if (!kallrecon_klp) {
		pr_err("ds_ip6table_nat: kallrecon_klp unavailable\n");
		return -ENODATA;
	}

#define RESOLVE_SYMBOL(name) \
	do { \
		unsigned long addr = resolve(#name); \
		if (!addr) { \
			pr_err("ds_ip6table_nat: missing %s\n", #name); \
			return -ENOENT; \
		} \
		ds_##name = (typeof(ds_##name))addr; \
	} while (0);
	NAT_SYMBOLS(RESOLVE_SYMBOL)
#undef RESOLVE_SYMBOL
	return 0;
}

struct ip6table_nat_pernet {
	struct nf_hook_ops *nf_nat_ops;
};

static unsigned int ip6table_nat_net_id __read_mostly;

static const struct xt_table nf_nat_ipv6_table = {
	.name = "nat",
	.valid_hooks = (1 << NF_INET_PRE_ROUTING) |
		       (1 << NF_INET_POST_ROUTING) |
		       (1 << NF_INET_LOCAL_OUT) |
		       (1 << NF_INET_LOCAL_IN),
	.me = THIS_MODULE,
	.af = NFPROTO_IPV6,
};

static unsigned int nat_do_table(void *priv, struct sk_buff *skb,
				 const struct nf_hook_state *state)
{
	return ds_ip6t_do_table(priv, skb, state);
}

static const struct nf_hook_ops nf_nat_ipv6_ops[] = {
	{ .hook = nat_do_table, .pf = NFPROTO_IPV6,
	  .hooknum = NF_INET_PRE_ROUTING, .priority = NF_IP6_PRI_NAT_DST },
	{ .hook = nat_do_table, .pf = NFPROTO_IPV6,
	  .hooknum = NF_INET_POST_ROUTING, .priority = NF_IP6_PRI_NAT_SRC },
	{ .hook = nat_do_table, .pf = NFPROTO_IPV6,
	  .hooknum = NF_INET_LOCAL_OUT, .priority = NF_IP6_PRI_NAT_DST },
	{ .hook = nat_do_table, .pf = NFPROTO_IPV6,
	  .hooknum = NF_INET_LOCAL_IN, .priority = NF_IP6_PRI_NAT_SRC },
};

static int ip6t_nat_register_lookups(struct net *net)
{
	struct ip6table_nat_pernet *xt_nat_net;
	struct nf_hook_ops *ops;
	struct xt_table *table;
	int i, ret;

	table = ds_xt_find_table(net, NFPROTO_IPV6, "nat");
	if (!table)
		return -ENOENT;

	xt_nat_net = net_generic(net, ip6table_nat_net_id);
	ops = kmemdup(nf_nat_ipv6_ops, sizeof(nf_nat_ipv6_ops), GFP_KERNEL);
	if (!ops)
		return -ENOMEM;

	for (i = 0; i < ARRAY_SIZE(nf_nat_ipv6_ops); i++) {
		ops[i].priv = table;
		ret = ds_nf_nat_ipv6_register_fn(net, &ops[i]);
		if (ret) {
			while (i)
				ds_nf_nat_ipv6_unregister_fn(net, &ops[--i]);
			kfree(ops);
			return ret;
		}
	}
	xt_nat_net->nf_nat_ops = ops;
	return 0;
}

static void ip6t_nat_unregister_lookups(struct net *net)
{
	struct ip6table_nat_pernet *xt_nat_net;
	struct nf_hook_ops *ops;
	int i;

	xt_nat_net = net_generic(net, ip6table_nat_net_id);
	ops = xt_nat_net->nf_nat_ops;
	if (!ops)
		return;
	xt_nat_net->nf_nat_ops = NULL;
	for (i = 0; i < ARRAY_SIZE(nf_nat_ipv6_ops); i++)
		ds_nf_nat_ipv6_unregister_fn(net, &ops[i]);
	kfree(ops);
}

static int ip6table_nat_table_init(struct net *net)
{
	struct ip6t_replace *repl;
	int ret;

	repl = ds_ip6t_alloc_initial_table(&nf_nat_ipv6_table);
	if (!repl)
		return -ENOMEM;
	ret = ds_ip6t_register_table(net, &nf_nat_ipv6_table, repl, NULL);
	if (ret < 0)
		goto out;
	ret = ip6t_nat_register_lookups(net);
	if (ret < 0)
		ds_ip6t_unregister_table_exit(net, "nat");
out:
	kfree(repl);
	return ret;
}

static void __net_exit ip6table_nat_net_pre_exit(struct net *net)
{
	ip6t_nat_unregister_lookups(net);
}

static void __net_exit ip6table_nat_net_exit(struct net *net)
{
	ds_ip6t_unregister_table_exit(net, "nat");
}

static struct pernet_operations ip6table_nat_net_ops = {
	.pre_exit = ip6table_nat_net_pre_exit,
	.exit = ip6table_nat_net_exit,
	.id = &ip6table_nat_net_id,
	.size = sizeof(struct ip6table_nat_pernet),
};

static int __init ip6table_nat_init(void)
{
	int ret = resolve_nat_symbols();

	if (ret)
		return ret;
	ret = register_pernet_subsys(&ip6table_nat_net_ops);
	if (ret)
		return ret;
	ret = ds_xt_register_template(&nf_nat_ipv6_table,
				      ip6table_nat_table_init);
	if (ret) {
		unregister_pernet_subsys(&ip6table_nat_net_ops);
		return ret;
	}
	pr_info("ds_ip6table_nat: IPv6 legacy NAT table available\n");
	return 0;
}

static void __exit ip6table_nat_exit(void)
{
	ds_xt_unregister_template(&nf_nat_ipv6_table);
	unregister_pernet_subsys(&ip6table_nat_net_ops);
	pr_info("ds_ip6table_nat: unloaded\n");
}

module_init(ip6table_nat_init);
module_exit(ip6table_nat_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Manual IPv6 legacy NAT table for jinghu 6.18.21");
