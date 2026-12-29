// SPDX-License-Identifier: GPL-2.0-only
/*
 *	Handle firewalling (IPv6)
 *	Linux ethernet bridge
 *
 *	Authors:
 *	Lennert Buytenhek		<buytenh@gnu.org>
 *	Bart De Schuymer		<bdschuym@pandora.be>
 *
 *	Adapted as standalone strict-kCFI companion LKM ds_br_netfilter.ko
 *	for GKI 6.18.21 (CONFIG_BRIDGE_NETFILTER=n).
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/ip.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/if_vlan.h>
#include <linux/if_pppox.h>
#include <linux/ppp_defs.h>
#include <linux/netfilter_bridge.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/netfilter_arp.h>
#include <linux/in_route.h>
#include <linux/inetdevice.h>

#include <net/ip.h>
#include <net/ipv6.h>
#include <net/addrconf.h>
#include <net/route.h>
#include <net/netfilter/br_netfilter.h>

#include <linux/uaccess.h>
#include "br_private.h"
#ifdef CONFIG_SYSCTL
#include <linux/sysctl.h>
#endif

#include "symbols.h"
#include "br_nf_ext.h"

int ds_br_validate_ipv6(struct net *net, struct sk_buff *skb)
{
	const struct ipv6hdr *hdr;
	struct inet6_dev *idev = __in6_dev_get(skb->dev);
	u32 pkt_len;
	u8 ip6h_len = sizeof(struct ipv6hdr);

	if (!pskb_may_pull(skb, ip6h_len))
		goto inhdr_error;

	if (skb->len < ip6h_len)
		goto drop;

	hdr = ipv6_hdr(skb);

	if (hdr->version != 6)
		goto inhdr_error;

	pkt_len = ntohs(hdr->payload_len);
	if (hdr->nexthdr == NEXTHDR_HOP && ds_nf_ip6_check_hbh_len(skb, &pkt_len))
		goto drop;

	if (pkt_len + ip6h_len > skb->len) {
		__IP6_INC_STATS(net, idev, IPSTATS_MIB_INTRUNCATEDPKTS);
		goto drop;
	}
	if (ds_pskb_trim_rcsum(skb, pkt_len + ip6h_len)) {
		__IP6_INC_STATS(net, idev, IPSTATS_MIB_INDISCARDS);
		goto drop;
	}

	memset(IP6CB(skb), 0, sizeof(struct inet6_skb_parm));
	return 0;

inhdr_error:
	__IP6_INC_STATS(net, idev, IPSTATS_MIB_INHDRERRORS);
drop:
	return -1;
}

static inline bool
br_nf_ipv6_daddr_was_changed(const struct sk_buff *skb,
			     const struct ds_nf_bridge_info *nf_bridge)
{
	return memcmp(&nf_bridge->ipv6_daddr, &ipv6_hdr(skb)->daddr,
		      sizeof(ipv6_hdr(skb)->daddr)) != 0;
}

static int br_nf_pre_routing_finish_ipv6(struct net *net, struct sock *sk,
					 struct sk_buff *skb)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	struct net_device *dev = skb->dev, *br_indev;
	const struct nf_ipv6_ops *v6ops = ds_nf_get_ipv6_ops();

	if (!nf_bridge) {
		kfree_skb(skb);
		return 0;
	}

	br_indev = ds_nf_bridge_get_physindev(skb, net);
	if (!br_indev) {
		ds_nf_bridge_info_free(skb);
		kfree_skb(skb);
		return 0;
	}

	nf_bridge->frag_max_size = IP6CB(skb)->frag_max_size;

	if (nf_bridge->pkt_otherhost) {
		skb->pkt_type = PACKET_OTHERHOST;
		nf_bridge->pkt_otherhost = false;
	}
	nf_bridge->in_prerouting = 0;
	if (br_nf_ipv6_daddr_was_changed(skb, nf_bridge) && v6ops) {
		ds_skb_dst_drop(skb);
		v6ops->route_input(skb);

		if (skb_dst(skb)->error) {
			ds_nf_bridge_info_free(skb);
			kfree_skb(skb);
			return 0;
		}

		if (skb_dst(skb)->dev == dev) {
			skb->dev = br_indev;
			ds_nf_bridge_update_protocol(skb);
			ds_nf_bridge_push_encap_header(skb);
			ds_br_nf_hook_thresh(NF_BR_PRE_ROUTING,
					     net, sk, skb, skb->dev, NULL,
					     ds_br_nf_pre_routing_finish_bridge);
			return 0;
		}
		ether_addr_copy(eth_hdr(skb)->h_dest, dev->dev_addr);
		skb->pkt_type = PACKET_HOST;
	} else {
		/*
		 * GKI 6.18.21 omits br->fake_rtable because
		 * CONFIG_BRIDGE_NETFILTER is disabled; drop dst safely.
		 */
		ds_skb_dst_drop(skb);
	}

	skb->dev = br_indev;
	ds_nf_bridge_update_protocol(skb);
	ds_nf_bridge_push_encap_header(skb);
	ds_br_nf_hook_thresh(NF_BR_PRE_ROUTING, net, sk, skb,
			     skb->dev, NULL, ds_br_handle_frame_finish);

	return 0;
}

unsigned int ds_br_nf_pre_routing_ipv6(void *priv,
				       struct sk_buff *skb,
				       const struct nf_hook_state *state)
{
	struct ds_nf_bridge_info *nf_bridge;

	if (ds_br_validate_ipv6(state->net, skb))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_IP_INHDR, 0);

	nf_bridge = ds_nf_bridge_alloc(skb);
	if (!nf_bridge)
		return NF_DROP_REASON(skb, SKB_DROP_REASON_NOMEM, 0);
	if (!ds_setup_pre_routing(skb, state->net)) {
		ds_nf_bridge_info_free(skb);
		return NF_DROP_REASON(skb, SKB_DROP_REASON_DEV_READY, 0);
	}

	nf_bridge = ds_nf_bridge_info_get(skb);
	nf_bridge->ipv6_daddr = ipv6_hdr(skb)->daddr;

	skb->protocol = htons(ETH_P_IPV6);
	skb->transport_header = skb->network_header + sizeof(struct ipv6hdr);

	ds_nf_hook_run(NFPROTO_IPV6, NF_INET_PRE_ROUTING, state->net, state->sk,
		       skb, skb->dev, NULL, br_nf_pre_routing_finish_ipv6);

	return NF_STOLEN;
}
