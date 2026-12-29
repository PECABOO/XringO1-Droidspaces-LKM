/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_BR_NF_EXT_H
#define DS_BR_NF_EXT_H

#include <linux/skbuff.h>
#include <linux/netdevice.h>
#include <linux/netfilter.h>
#include <linux/netfilter_bridge.h>
#include <linux/ipv6.h>
#include "symbols.h"

/*
 * GKI 6.18.21 runs with CONFIG_BRIDGE_NETFILTER disabled, so:
 *   1. enum skb_ext_id only contains SKB_EXT_SEC_PATH (SKB_EXT_NUM == 1).
 *      We MUST NOT call skb_ext_add(skb, SKB_EXT_BRIDGE_NF).
 *   2. struct net_bridge omits fake_rtable / metrics.
 *      We MUST NOT access br->fake_rtable.
 *
 * We maintain a bounded, bucket-locked per-skb side-table inside this module.
 */

enum {
	BRNF_PROTO_UNCHANGED = 0,
	BRNF_PROTO_8021Q = 1,
	BRNF_PROTO_PPPOE = 2,
};

struct ds_nf_bridge_info {
	struct net_device	*physoutdev;
	char			neigh_header[8];
	__be32			ipv4_daddr;
	struct in6_addr		ipv6_daddr;
	int			physinif;
	u16			frag_max_size;
	u8			orig_proto:2;
	u8			pkt_otherhost:1;
	u8			in_prerouting:1;
	u8			bridged_dnat:1;
	u8			sabotage_in_done:1;
};

struct ds_nf_bridge_info *ds_nf_bridge_alloc(struct sk_buff *skb);
struct ds_nf_bridge_info *ds_nf_bridge_info_get(const struct sk_buff *skb);
struct ds_nf_bridge_info *ds_nf_bridge_unshare(struct sk_buff *skb);
void ds_nf_bridge_info_free(struct sk_buff *skb);
void ds_nf_bridge_ext_exit(void);

static inline struct net_device *
ds_nf_bridge_get_physindev(const struct sk_buff *skb, struct net *net)
{
	const struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	return nf_bridge ? ds_dev_get_by_index_rcu(net, nf_bridge->physinif) : NULL;
}

unsigned int ds_nf_bridge_encap_header_len(const struct sk_buff *skb);
void ds_nf_bridge_update_protocol(struct sk_buff *skb);
struct net_device *ds_setup_pre_routing(struct sk_buff *skb, const struct net *net);
int ds_br_nf_pre_routing_finish_bridge(struct net *net, struct sock *sk,
				       struct sk_buff *skb);
int ds_br_nf_hook_thresh(unsigned int hook, struct net *net,
			 struct sock *sk, struct sk_buff *skb,
			 struct net_device *indev,
			 struct net_device *outdev,
			 int (*okfn)(struct net *, struct sock *,
				     struct sk_buff *));
int ds_br_validate_ipv6(struct net *net, struct sk_buff *skb);
unsigned int ds_br_nf_pre_routing_ipv6(void *priv,
				       struct sk_buff *skb,
				       const struct nf_hook_state *state);

static inline void ds_nf_bridge_push_encap_header(struct sk_buff *skb)
{
	unsigned int len = ds_nf_bridge_encap_header_len(skb);

	skb_push(skb, len);
	skb->network_header -= len;
}

/*
 * Safe wrapper for inline helpers that internally call unexported symbols:
 *   - ds_nf_hook: invokes ds_nf_hook_slow directly without touching unexported
 *     nf_hook_slow.
 *   - ds_pskb_trim_rcsum: calls ds_pskb_trim_rcsum_slow.
 *   - ds_nf_conntrack_put: calls ds_nf_conntrack_destroy when refcount hits 0.
 *   - ds_nf_get_ipv6_ops: reads RCU-protected pointer via *ds_nf_ipv6_ops.
 */
static inline int ds_nf_hook_run(u_int8_t pf, unsigned int hook,
				 struct net *net, struct sock *sk,
				 struct sk_buff *skb,
				 struct net_device *indev,
				 struct net_device *outdev,
				 int (*okfn)(struct net *, struct sock *,
					     struct sk_buff *))
{
	const struct nf_hook_entries *hook_head = NULL;
	struct nf_hook_state state;
	int ret = 1;

	rcu_read_lock();
	switch (pf) {
	case NFPROTO_IPV4:
		hook_head = rcu_dereference(net->nf.hooks_ipv4[hook]);
		break;
	case NFPROTO_IPV6:
		hook_head = rcu_dereference(net->nf.hooks_ipv6[hook]);
		break;
	case NFPROTO_ARP:
		hook_head = rcu_dereference(net->nf.hooks_arp[hook]);
		break;
#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE
	case NFPROTO_BRIDGE:
		hook_head = rcu_dereference(net->nf.hooks_bridge[hook]);
		break;
#endif
	default:
		break;
	}
	if (hook_head) {
		nf_hook_state_init(&state, hook, pf, indev, outdev,
				   sk, net, okfn);
		ret = ds_nf_hook_slow(skb, &state, hook_head, 0);
	}
	rcu_read_unlock();

	if (ret == 1)
		ret = okfn(net, sk, skb);
	return ret;
}

static inline int ds_pskb_trim_rcsum(struct sk_buff *skb, unsigned int len)
{
	if (likely(len >= skb->len))
		return 0;
	return ds_pskb_trim_rcsum_slow(skb, len);
}

static inline void ds_nf_conntrack_put(struct nf_conntrack *nfct)
{
	if (nfct && refcount_dec_and_test(&nfct->use))
		ds_nf_conntrack_destroy(nfct);
}

static inline void ds_nf_reset_ct(struct sk_buff *skb)
{
#if IS_ENABLED(CONFIG_NF_CONNTRACK)
	ds_nf_conntrack_put(skb_nfct(skb));
	skb->_nfct = 0;
#endif
}

static inline const struct nf_ipv6_ops *ds_nf_get_ipv6_ops(void)
{
	return rcu_dereference(*ds_nf_ipv6_ops);
}

static inline void ds_neigh_release(struct neighbour *neigh)
{
	if (refcount_dec_and_test(&neigh->refcnt))
		ds_neigh_destroy(neigh);
}

static inline void ds_skb_dst_drop(struct sk_buff *skb)
{
	unsigned long refdst = skb->_skb_refdst;

	if (refdst) {
		skb->_skb_refdst = 0UL;
		if (!(refdst & SKB_DST_NOREF))
			ds_dst_release((struct dst_entry *)(refdst & SKB_DST_PTRMASK));
	}
}

static inline int ds_neigh_hh_bridge(struct hh_cache *hh, struct sk_buff *skb)
{
	unsigned int seq, hh_alen;

	do {
		seq = read_seqbegin(&hh->hh_lock);
		hh_alen = HH_DATA_ALIGN(ETH_HLEN);
		memcpy(skb->data - hh_alen, hh->hh_data,
		       ETH_ALEN + hh_alen - ETH_HLEN);
	} while (read_seqretry(&hh->hh_lock, seq));
	return 0;
}

static inline enum skb_drop_reason
ds_ip_route_input(struct sk_buff *skb, __be32 daddr, __be32 saddr,
		  dscp_t dscp, struct net_device *dev)
{
	return ds_ip_route_input_noref(skb, daddr, saddr, dscp, dev);
}

#endif /* DS_BR_NF_EXT_H */
