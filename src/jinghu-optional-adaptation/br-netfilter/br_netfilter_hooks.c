// SPDX-License-Identifier: GPL-2.0-only
/*
 *	Handle firewalling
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
#include <linux/hash.h>
#include <linux/jiffies.h>
#include <linux/ip.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/if_arp.h>
#include <linux/if_ether.h>
#include <linux/if_vlan.h>
#include <linux/if_pppox.h>
#include <linux/ppp_defs.h>
#include <linux/netfilter_bridge.h>
#include <uapi/linux/netfilter_bridge.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/netfilter_arp.h>
#include <linux/in_route.h>
#include <linux/rculist.h>
#include <linux/inetdevice.h>

#include <net/ip.h>
#include <net/ipv6.h>
#include <net/addrconf.h>
#include <net/dst_metadata.h>
#include <net/route.h>
#include <net/netfilter/br_netfilter.h>
#include <net/netns/generic.h>
#include <net/inet_dscp.h>

#include <linux/uaccess.h>
#include "br_private.h"
#ifdef CONFIG_SYSCTL
#include <linux/sysctl.h>
#endif

#if IS_ENABLED(CONFIG_NF_CONNTRACK)
#include <net/netfilter/nf_conntrack_core.h>
#endif

#include "symbols.h"
#include "br_nf_ext.h"

/* ------------------------------------------------------------------------
 * Bounded per-skb side-table replacing SKB_EXT_BRIDGE_NF (absent in GKI).
 * ------------------------------------------------------------------------ */
#define DS_BRNF_BUCKETS		1024U
#define DS_BRNF_MAX_ENTRIES	4096

struct ds_brnf_ext_node {
	struct hlist_node		node;
	const struct sk_buff		*skb;
	unsigned long			stamp;
	struct ds_nf_bridge_info	info;
};

struct ds_brnf_bucket {
	spinlock_t		lock;
	struct hlist_head	head;
};

static struct ds_brnf_bucket ds_brnf_table[DS_BRNF_BUCKETS];
static atomic_t ds_brnf_entry_cnt = ATOMIC_INIT(0);

static void ds_nf_bridge_ext_init(void)
{
	unsigned int i;

	for (i = 0; i < DS_BRNF_BUCKETS; i++) {
		spin_lock_init(&ds_brnf_table[i].lock);
		INIT_HLIST_HEAD(&ds_brnf_table[i].head);
	}
}

void ds_nf_bridge_ext_exit(void)
{
	unsigned int i;

	for (i = 0; i < DS_BRNF_BUCKETS; i++) {
		struct ds_brnf_ext_node *pos;
		struct hlist_node *tmp;
		unsigned long flags;

		spin_lock_irqsave(&ds_brnf_table[i].lock, flags);
		hlist_for_each_entry_safe(pos, tmp, &ds_brnf_table[i].head, node) {
			hlist_del(&pos->node);
			kfree(pos);
			atomic_dec(&ds_brnf_entry_cnt);
		}
		spin_unlock_irqrestore(&ds_brnf_table[i].lock, flags);
	}
}

static inline struct ds_brnf_bucket *ds_brnf_bucket_for(const struct sk_buff *skb)
{
	return &ds_brnf_table[hash_ptr(skb, ilog2(DS_BRNF_BUCKETS))];
}

struct ds_nf_bridge_info *ds_nf_bridge_alloc(struct sk_buff *skb)
{
	struct ds_brnf_bucket *b = ds_brnf_bucket_for(skb);
	struct ds_brnf_ext_node *pos, *new_node = NULL;
	unsigned long flags;

	spin_lock_irqsave(&b->lock, flags);
	hlist_for_each_entry(pos, &b->head, node) {
		if (pos->skb == skb) {
			memset(&pos->info, 0, sizeof(pos->info));
			pos->stamp = jiffies;
			spin_unlock_irqrestore(&b->lock, flags);
			return &pos->info;
		}
	}
	spin_unlock_irqrestore(&b->lock, flags);

	if (atomic_read(&ds_brnf_entry_cnt) >= DS_BRNF_MAX_ENTRIES)
		return NULL;

	new_node = kzalloc(sizeof(*new_node), GFP_ATOMIC);
	if (!new_node)
		return NULL;
	new_node->skb = skb;
	new_node->stamp = jiffies;

	spin_lock_irqsave(&b->lock, flags);
	hlist_for_each_entry(pos, &b->head, node) {
		if (pos->skb == skb) {
			memset(&pos->info, 0, sizeof(pos->info));
			pos->stamp = jiffies;
			spin_unlock_irqrestore(&b->lock, flags);
			kfree(new_node);
			return &pos->info;
		}
	}
	hlist_add_head(&new_node->node, &b->head);
	atomic_inc(&ds_brnf_entry_cnt);
	spin_unlock_irqrestore(&b->lock, flags);
	return &new_node->info;
}

struct ds_nf_bridge_info *ds_nf_bridge_info_get(const struct sk_buff *skb)
{
	struct ds_brnf_bucket *b = ds_brnf_bucket_for(skb);
	struct ds_brnf_ext_node *pos;
	unsigned long flags;
	struct ds_nf_bridge_info *ret = NULL;

	spin_lock_irqsave(&b->lock, flags);
	hlist_for_each_entry(pos, &b->head, node) {
		if (pos->skb == skb) {
			ret = &pos->info;
			break;
		}
	}
	spin_unlock_irqrestore(&b->lock, flags);
	return ret;
}

struct ds_nf_bridge_info *ds_nf_bridge_unshare(struct sk_buff *skb)
{
	struct ds_nf_bridge_info *info = ds_nf_bridge_info_get(skb);

	if (info)
		return info;
	return ds_nf_bridge_alloc(skb);
}

void ds_nf_bridge_info_free(struct sk_buff *skb)
{
	struct ds_brnf_bucket *b = ds_brnf_bucket_for(skb);
	struct ds_brnf_ext_node *pos;
	struct hlist_node *tmp;
	unsigned long flags;

	spin_lock_irqsave(&b->lock, flags);
	hlist_for_each_entry_safe(pos, tmp, &b->head, node) {
		if (pos->skb == skb) {
			hlist_del(&pos->node);
			kfree(pos);
			atomic_dec(&ds_brnf_entry_cnt);
			break;
		}
	}
	spin_unlock_irqrestore(&b->lock, flags);
}

/* ------------------------------------------------------------------------
 * Core br_netfilter logic
 * ------------------------------------------------------------------------ */
static unsigned int brnf_net_id __read_mostly;

struct brnf_net {
	bool enabled;

#ifdef CONFIG_SYSCTL
	struct ctl_table_header *ctl_hdr;
#endif

	/* default value is 1 */
	int call_iptables;
	int call_ip6tables;
	int call_arptables;

	/* default value is 0 */
	int filter_vlan_tagged;
	int filter_pppoe_tagged;
	int pass_vlan_indev;
};

#define IS_IP(skb) \
	(!skb_vlan_tag_present(skb) && skb->protocol == htons(ETH_P_IP))

#define IS_IPV6(skb) \
	(!skb_vlan_tag_present(skb) && skb->protocol == htons(ETH_P_IPV6))

#define IS_ARP(skb) \
	(!skb_vlan_tag_present(skb) && skb->protocol == htons(ETH_P_ARP))

static inline __be16 vlan_proto(const struct sk_buff *skb)
{
	if (skb_vlan_tag_present(skb))
		return skb->protocol;
	else if (skb->protocol == htons(ETH_P_8021Q))
		return vlan_eth_hdr(skb)->h_vlan_encapsulated_proto;
	else
		return 0;
}

static inline bool is_vlan_ip(const struct sk_buff *skb, const struct net *net)
{
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	return vlan_proto(skb) == htons(ETH_P_IP) && brnet->filter_vlan_tagged;
}

static inline bool is_vlan_ipv6(const struct sk_buff *skb,
				const struct net *net)
{
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	return vlan_proto(skb) == htons(ETH_P_IPV6) &&
	       brnet->filter_vlan_tagged;
}

static inline bool is_vlan_arp(const struct sk_buff *skb, const struct net *net)
{
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	return vlan_proto(skb) == htons(ETH_P_ARP) && brnet->filter_vlan_tagged;
}

static inline __be16 pppoe_proto(const struct sk_buff *skb)
{
	return *((__be16 *)(skb_mac_header(skb) + ETH_HLEN +
			    sizeof(struct pppoe_hdr)));
}

static inline bool is_pppoe_ip(const struct sk_buff *skb, const struct net *net)
{
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	return skb->protocol == htons(ETH_P_PPP_SES) &&
	       pppoe_proto(skb) == htons(PPP_IP) && brnet->filter_pppoe_tagged;
}

static inline bool is_pppoe_ipv6(const struct sk_buff *skb,
				 const struct net *net)
{
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	return skb->protocol == htons(ETH_P_PPP_SES) &&
	       pppoe_proto(skb) == htons(PPP_IPV6) &&
	       brnet->filter_pppoe_tagged;
}

/* largest possible L2 header, see br_nf_dev_queue_xmit() */
#define NF_BRIDGE_MAX_MAC_HEADER_LENGTH (PPPOE_SES_HLEN + ETH_HLEN)

struct brnf_frag_data {
	local_lock_t bh_lock;
	char mac[NF_BRIDGE_MAX_MAC_HEADER_LENGTH];
	u8 encap_size;
	u8 size;
	u16 vlan_tci;
	__be16 vlan_proto;
};

static DEFINE_PER_CPU(struct brnf_frag_data, brnf_frag_data_storage) = {
	.bh_lock = INIT_LOCAL_LOCK(bh_lock),
};

static inline struct net_device *bridge_parent(const struct net_device *dev)
{
	struct net_bridge_port *port;

	port = br_port_get_rcu(dev);
	return port ? port->br->dev : NULL;
}

unsigned int ds_nf_bridge_encap_header_len(const struct sk_buff *skb)
{
	switch (skb->protocol) {
	case __cpu_to_be16(ETH_P_8021Q):
		return VLAN_HLEN;
	case __cpu_to_be16(ETH_P_PPP_SES):
		return PPPOE_SES_HLEN;
	default:
		return 0;
	}
}

static inline void nf_bridge_pull_encap_header(struct sk_buff *skb)
{
	unsigned int len = ds_nf_bridge_encap_header_len(skb);

	skb_pull(skb, len);
	skb->network_header += len;
}

static inline void nf_bridge_pull_encap_header_rcsum(struct sk_buff *skb)
{
	unsigned int len = ds_nf_bridge_encap_header_len(skb);

	skb_pull_rcsum(skb, len);
	skb->network_header += len;
}

static int br_validate_ipv4(struct net *net, struct sk_buff *skb)
{
	const struct iphdr *iph;
	u32 len;

	if (!pskb_may_pull(skb, sizeof(struct iphdr)))
		goto inhdr_error;

	iph = ip_hdr(skb);

	if (iph->ihl < 5 || iph->version != 4)
		goto inhdr_error;

	if (!pskb_may_pull(skb, iph->ihl * 4))
		goto inhdr_error;

	iph = ip_hdr(skb);
	if (unlikely(ip_fast_csum((u8 *)iph, iph->ihl)))
		goto csum_error;

	len = skb_ip_totlen(skb);
	if (skb->len < len) {
		__IP_INC_STATS(net, IPSTATS_MIB_INTRUNCATEDPKTS);
		goto drop;
	} else if (len < (iph->ihl * 4))
		goto inhdr_error;

	if (ds_pskb_trim_rcsum(skb, len)) {
		__IP_INC_STATS(net, IPSTATS_MIB_INDISCARDS);
		goto drop;
	}

	memset(IPCB(skb), 0, sizeof(struct inet_skb_parm));
	return 0;

csum_error:
	__IP_INC_STATS(net, IPSTATS_MIB_CSUMERRORS);
inhdr_error:
	__IP_INC_STATS(net, IPSTATS_MIB_INHDRERRORS);
drop:
	return -1;
}

void ds_nf_bridge_update_protocol(struct sk_buff *skb)
{
	const struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	if (!nf_bridge)
		return;

	switch (nf_bridge->orig_proto) {
	case BRNF_PROTO_8021Q:
		skb->protocol = htons(ETH_P_8021Q);
		break;
	case BRNF_PROTO_PPPOE:
		skb->protocol = htons(ETH_P_PPP_SES);
		break;
	case BRNF_PROTO_UNCHANGED:
		break;
	}
}

int ds_br_nf_pre_routing_finish_bridge(struct net *net, struct sock *sk,
				       struct sk_buff *skb)
{
	struct neighbour *neigh;
	struct dst_entry *dst;

	skb->dev = bridge_parent(skb->dev);
	if (!skb->dev)
		goto free_skb;
	dst = skb_dst(skb);
	neigh = dst_neigh_lookup_skb(dst, skb);
	if (neigh) {
		struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
		int ret;

		if (!nf_bridge) {
			ds_neigh_release(neigh);
			goto free_skb;
		}

		if ((READ_ONCE(neigh->nud_state) & NUD_CONNECTED) &&
		    READ_ONCE(neigh->hh.hh_len)) {
			struct net_device *br_indev;

			br_indev = ds_nf_bridge_get_physindev(skb, net);
			if (!br_indev) {
				ds_neigh_release(neigh);
				goto free_skb;
			}

			ds_neigh_hh_bridge(&neigh->hh, skb);
			skb->dev = br_indev;

			ret = ds_br_handle_frame_finish(net, sk, skb);
		} else {
			skb_copy_from_linear_data_offset(skb,
							 -(ETH_HLEN - ETH_ALEN),
							 nf_bridge->neigh_header,
							 ETH_HLEN - ETH_ALEN);
			nf_bridge->bridged_dnat = 1;
			ret = READ_ONCE(neigh->output)(neigh, skb);
		}
		ds_neigh_release(neigh);
		return ret;
	}
free_skb:
	ds_nf_bridge_info_free(skb);
	kfree_skb(skb);
	return 0;
}

static inline bool
br_nf_ipv4_daddr_was_changed(const struct sk_buff *skb,
			     const struct ds_nf_bridge_info *nf_bridge)
{
	return ip_hdr(skb)->daddr != nf_bridge->ipv4_daddr;
}

static int br_nf_pre_routing_finish(struct net *net, struct sock *sk,
				    struct sk_buff *skb)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	struct net_device *dev = skb->dev, *br_indev;
	const struct iphdr *iph = ip_hdr(skb);
	enum skb_drop_reason reason;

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

	nf_bridge->frag_max_size = IPCB(skb)->frag_max_size;

	if (nf_bridge->pkt_otherhost) {
		skb->pkt_type = PACKET_OTHERHOST;
		nf_bridge->pkt_otherhost = false;
	}
	nf_bridge->in_prerouting = 0;
	if (br_nf_ipv4_daddr_was_changed(skb, nf_bridge)) {
		reason = ds_ip_route_input(skb, iph->daddr, iph->saddr,
					   ip4h_dscp(iph), dev);
		if (reason) {
			ds_nf_bridge_info_free(skb);
			kfree_skb_reason(skb, reason);
			return 0;
		}
		if (skb_dst(skb)->dev == dev) {
			skb->dev = br_indev;
			ds_nf_bridge_update_protocol(skb);
			ds_nf_bridge_push_encap_header(skb);
			ds_br_nf_hook_thresh(NF_BR_PRE_ROUTING,
					     net, sk, skb, skb->dev,
					     NULL,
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
	ds_br_nf_hook_thresh(NF_BR_PRE_ROUTING, net, sk, skb, skb->dev, NULL,
			     ds_br_handle_frame_finish);
	return 0;
}

static struct net_device *brnf_get_logical_dev(struct sk_buff *skb,
					       const struct net_device *dev,
					       const struct net *net)
{
	struct net_device *vlan, *br;
	struct brnf_net *brnet = net_generic(net, brnf_net_id);

	br = bridge_parent(dev);

	if (brnet->pass_vlan_indev == 0 || !skb_vlan_tag_present(skb))
		return br;

	vlan = ds___vlan_find_dev_deep_rcu(br, skb->vlan_proto,
					   skb_vlan_tag_get(skb) & VLAN_VID_MASK);

	return vlan ? vlan : br;
}

struct net_device *ds_setup_pre_routing(struct sk_buff *skb,
					const struct net *net)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	if (!nf_bridge)
		return NULL;

	if (skb->pkt_type == PACKET_OTHERHOST) {
		skb->pkt_type = PACKET_HOST;
		nf_bridge->pkt_otherhost = true;
	}

	nf_bridge->in_prerouting = 1;
	nf_bridge->physinif = skb->dev->ifindex;
	skb->dev = brnf_get_logical_dev(skb, skb->dev, net);

	if (skb->protocol == htons(ETH_P_8021Q))
		nf_bridge->orig_proto = BRNF_PROTO_8021Q;
	else if (skb->protocol == htons(ETH_P_PPP_SES))
		nf_bridge->orig_proto = BRNF_PROTO_PPPOE;

	skb_orphan(skb);
	return skb->dev;
}

static unsigned int br_nf_pre_routing(void *priv,
				      struct sk_buff *skb,
				      const struct nf_hook_state *state)
{
	struct ds_nf_bridge_info *nf_bridge;
	struct net_bridge_port *p;
	struct net_bridge *br;
	__u32 len = ds_nf_bridge_encap_header_len(skb);
	struct brnf_net *brnet;

	if (unlikely(!pskb_may_pull(skb, len)))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_PKT_TOO_SMALL, 0);

	p = br_port_get_rcu(state->in);
	if (p == NULL)
		return NF_DROP_REASON(skb, SKB_DROP_REASON_DEV_READY, 0);
	br = p->br;

	brnet = net_generic(state->net, brnf_net_id);
	if (IS_IPV6(skb) || is_vlan_ipv6(skb, state->net) ||
	    is_pppoe_ipv6(skb, state->net)) {
		if (!brnet->call_ip6tables &&
		    !br_opt_get(br, BROPT_NF_CALL_IP6TABLES))
			return NF_ACCEPT;
		if (!ipv6_mod_enabled()) {
			pr_warn_once("Module ipv6 is disabled, so call_ip6tables is not supported.");
			return NF_DROP_REASON(skb, SKB_DROP_REASON_IPV6DISABLED, 0);
		}

		nf_bridge_pull_encap_header_rcsum(skb);
		return ds_br_nf_pre_routing_ipv6(priv, skb, state);
	}

	if (!brnet->call_iptables && !br_opt_get(br, BROPT_NF_CALL_IPTABLES))
		return NF_ACCEPT;

	if (!IS_IP(skb) && !is_vlan_ip(skb, state->net) &&
	    !is_pppoe_ip(skb, state->net))
		return NF_ACCEPT;

	nf_bridge_pull_encap_header_rcsum(skb);

	if (br_validate_ipv4(state->net, skb))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_IP_INHDR, 0);

	if (!ds_nf_bridge_alloc(skb))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_NOMEM, 0);
	if (!ds_setup_pre_routing(skb, state->net)) {
		ds_nf_bridge_info_free(skb);
		return NF_DROP_REASON(skb, SKB_DROP_REASON_DEV_READY, 0);
	}

	nf_bridge = ds_nf_bridge_info_get(skb);
	nf_bridge->ipv4_daddr = ip_hdr(skb)->daddr;

	skb->protocol = htons(ETH_P_IP);
	skb->transport_header = skb->network_header + ip_hdr(skb)->ihl * 4;

	ds_nf_hook_run(NFPROTO_IPV4, NF_INET_PRE_ROUTING, state->net, state->sk,
		       skb, skb->dev, NULL, br_nf_pre_routing_finish);

	return NF_STOLEN;
}

#if IS_ENABLED(CONFIG_NF_CONNTRACK)
static unsigned int br_nf_local_in(void *priv,
				   struct sk_buff *skb,
				   const struct nf_hook_state *state)
{
	bool promisc = BR_INPUT_SKB_CB(skb)->promisc;
	struct nf_conntrack *nfct = skb_nfct(skb);
	const struct nf_ct_hook *ct_hook;
	struct nf_conn *ct;
	int ret;

	if (promisc) {
		ds_nf_reset_ct(skb);
		return NF_ACCEPT;
	}

	if (!nfct || skb->pkt_type == PACKET_HOST)
		return NF_ACCEPT;

	ct = container_of(nfct, struct nf_conn, ct_general);
	if (likely(nf_ct_is_confirmed(ct)))
		return NF_ACCEPT;

	if (WARN_ON_ONCE(refcount_read(&nfct->use) != 1)) {
		ds_nf_reset_ct(skb);
		return NF_ACCEPT;
	}

	WARN_ON_ONCE(skb_shared(skb));

	ct_hook = rcu_dereference(*ds_nf_ct_hook);
	if (!ct_hook) {
		skb->_nfct = 0ul;
		ds_nf_conntrack_put(nfct);
		return NF_ACCEPT;
	}

	nf_bridge_pull_encap_header(skb);
	ret = ct_hook->confirm(skb);
	switch (ret & NF_VERDICT_MASK) {
	case NF_STOLEN:
		return NF_STOLEN;
	default:
		ds_nf_bridge_push_encap_header(skb);
		break;
	}

	return ret;
}
#endif

static int br_nf_forward_finish(struct net *net, struct sock *sk,
				struct sk_buff *skb)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	struct net_device *in;

	if (!IS_ARP(skb) && !is_vlan_arp(skb, net)) {
		if (!nf_bridge) {
			kfree_skb(skb);
			return 0;
		}
		if (skb->protocol == htons(ETH_P_IP))
			nf_bridge->frag_max_size = IPCB(skb)->frag_max_size;

		if (skb->protocol == htons(ETH_P_IPV6))
			nf_bridge->frag_max_size = IP6CB(skb)->frag_max_size;

		in = ds_nf_bridge_get_physindev(skb, net);
		if (!in) {
			ds_nf_bridge_info_free(skb);
			kfree_skb(skb);
			return 0;
		}
		if (nf_bridge->pkt_otherhost) {
			skb->pkt_type = PACKET_OTHERHOST;
			nf_bridge->pkt_otherhost = false;
		}
		ds_nf_bridge_update_protocol(skb);
	} else {
		in = *((struct net_device **)(skb->cb));
	}
	ds_nf_bridge_push_encap_header(skb);

	ds_br_nf_hook_thresh(NF_BR_FORWARD, net, sk, skb, in, skb->dev,
			     ds_br_forward_finish);
	return 0;
}

static unsigned int br_nf_forward_ip(struct sk_buff *skb,
				     const struct nf_hook_state *state,
				     u8 pf)
{
	struct ds_nf_bridge_info *nf_bridge;
	struct net_device *parent;

	nf_bridge = ds_nf_bridge_info_get(skb);
	if (!nf_bridge)
		return NF_ACCEPT;

	if (!ds_nf_bridge_unshare(skb))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_NOMEM, 0);

	nf_bridge = ds_nf_bridge_info_get(skb);
	if (!nf_bridge)
		return NF_DROP_REASON(skb, SKB_DROP_REASON_NOMEM, 0);

	parent = bridge_parent(state->out);
	if (!parent)
		return NF_DROP_REASON(skb, SKB_DROP_REASON_DEV_READY, 0);

	nf_bridge_pull_encap_header(skb);

	if (skb->pkt_type == PACKET_OTHERHOST) {
		skb->pkt_type = PACKET_HOST;
		nf_bridge->pkt_otherhost = true;
	}

	if (pf == NFPROTO_IPV4) {
		if (br_validate_ipv4(state->net, skb))
			return NF_DROP_REASON(skb, SKB_DROP_REASON_IP_INHDR, 0);
		IPCB(skb)->frag_max_size = nf_bridge->frag_max_size;
		skb->protocol = htons(ETH_P_IP);
	} else if (pf == NFPROTO_IPV6) {
		if (ds_br_validate_ipv6(state->net, skb))
			return NF_DROP_REASON(skb, SKB_DROP_REASON_IP_INHDR, 0);
		IP6CB(skb)->frag_max_size = nf_bridge->frag_max_size;
		skb->protocol = htons(ETH_P_IPV6);
	} else {
		WARN_ON_ONCE(1);
		return NF_DROP;
	}

	nf_bridge->physoutdev = skb->dev;

	ds_nf_hook_run(pf, NF_INET_FORWARD, state->net, NULL, skb,
		       brnf_get_logical_dev(skb, state->in, state->net),
		       parent, br_nf_forward_finish);

	return NF_STOLEN;
}

static unsigned int br_nf_forward_arp(struct sk_buff *skb,
				      const struct nf_hook_state *state)
{
	struct net_bridge_port *p;
	struct net_bridge *br;
	struct net_device **d = (struct net_device **)(skb->cb);
	struct brnf_net *brnet;

	p = br_port_get_rcu(state->out);
	if (p == NULL)
		return NF_ACCEPT;
	br = p->br;

	brnet = net_generic(state->net, brnf_net_id);
	if (!brnet->call_arptables && !br_opt_get(br, BROPT_NF_CALL_ARPTABLES))
		return NF_ACCEPT;

	if (is_vlan_arp(skb, state->net))
		nf_bridge_pull_encap_header(skb);

	if (unlikely(!pskb_may_pull(skb, sizeof(struct arphdr))))
		return NF_DROP_REASON(skb, SKB_DROP_REASON_PKT_TOO_SMALL, 0);

	if (arp_hdr(skb)->ar_pln != 4) {
		if (is_vlan_arp(skb, state->net))
			ds_nf_bridge_push_encap_header(skb);
		return NF_ACCEPT;
	}
	*d = state->in;
	ds_nf_hook_run(NFPROTO_ARP, NF_ARP_FORWARD, state->net, state->sk, skb,
		       state->in, state->out, br_nf_forward_finish);

	return NF_STOLEN;
}

static unsigned int br_nf_forward(void *priv,
				  struct sk_buff *skb,
				  const struct nf_hook_state *state)
{
	if (IS_IP(skb) || is_vlan_ip(skb, state->net) ||
	    is_pppoe_ip(skb, state->net))
		return br_nf_forward_ip(skb, state, NFPROTO_IPV4);
	if (IS_IPV6(skb) || is_vlan_ipv6(skb, state->net) ||
	    is_pppoe_ipv6(skb, state->net))
		return br_nf_forward_ip(skb, state, NFPROTO_IPV6);
	if (IS_ARP(skb) || is_vlan_arp(skb, state->net))
		return br_nf_forward_arp(skb, state);

	return NF_ACCEPT;
}

static int br_nf_push_frag_xmit(struct net *net, struct sock *sk,
				struct sk_buff *skb)
{
	struct brnf_frag_data *data;
	int err;

	data = this_cpu_ptr(&brnf_frag_data_storage);
	err = skb_cow_head(skb, data->size);

	if (err) {
		ds_nf_bridge_info_free(skb);
		kfree_skb(skb);
		return 0;
	}

	if (data->vlan_proto)
		__vlan_hwaccel_put_tag(skb, data->vlan_proto, data->vlan_tci);

	skb_copy_to_linear_data_offset(skb, -data->size, data->mac, data->size);
	__skb_push(skb, data->encap_size);

	ds_nf_bridge_info_free(skb);
	return ds_br_dev_queue_push_xmit(net, sk, skb);
}

static int
br_nf_ip_fragment(struct net *net, struct sock *sk, struct sk_buff *skb,
		  int (*output)(struct net *, struct sock *, struct sk_buff *))
{
	unsigned int mtu = ip_skb_dst_mtu(sk, skb);
	struct iphdr *iph = ip_hdr(skb);

	if (unlikely(((iph->frag_off & htons(IP_DF)) && !skb->ignore_df) ||
		     (IPCB(skb)->frag_max_size &&
		      IPCB(skb)->frag_max_size > mtu))) {
		IP_INC_STATS(net, IPSTATS_MIB_FRAGFAILS);
		ds_nf_bridge_info_free(skb);
		kfree_skb(skb);
		return -EMSGSIZE;
	}

	return ds_ip_do_fragment(net, sk, skb, output);
}

static unsigned int nf_bridge_mtu_reduction(const struct sk_buff *skb)
{
	const struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	if (nf_bridge && nf_bridge->orig_proto == BRNF_PROTO_PPPOE)
		return PPPOE_SES_HLEN;
	return 0;
}

static int br_nf_dev_queue_xmit(struct net *net, struct sock *sk,
				struct sk_buff *skb)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	unsigned int mtu, mtu_reserved;
	int ret;

	if (!nf_bridge)
		return ds_br_dev_queue_push_xmit(net, sk, skb);

	mtu_reserved = nf_bridge_mtu_reduction(skb);
	mtu = skb->dev->mtu;

	if (nf_bridge->pkt_otherhost) {
		skb->pkt_type = PACKET_OTHERHOST;
		nf_bridge->pkt_otherhost = false;
	}

	if (nf_bridge->frag_max_size && nf_bridge->frag_max_size < mtu)
		mtu = nf_bridge->frag_max_size;

	ds_nf_bridge_update_protocol(skb);
	ds_nf_bridge_push_encap_header(skb);

	if (skb_is_gso(skb) || skb->len + mtu_reserved <= mtu) {
		ds_nf_bridge_info_free(skb);
		return ds_br_dev_queue_push_xmit(net, sk, skb);
	}

	if (unlikely(!skb_valid_dst(skb)))
		goto drop;

	if (IS_ENABLED(CONFIG_NF_DEFRAG_IPV4) &&
	    skb->protocol == htons(ETH_P_IP)) {
		struct brnf_frag_data *data;

		if (br_validate_ipv4(net, skb))
			goto drop;

		IPCB(skb)->frag_max_size = nf_bridge->frag_max_size;

		local_lock_nested_bh(&brnf_frag_data_storage.bh_lock);
		data = this_cpu_ptr(&brnf_frag_data_storage);

		if (skb_vlan_tag_present(skb)) {
			data->vlan_tci = skb->vlan_tci;
			data->vlan_proto = skb->vlan_proto;
		} else {
			data->vlan_proto = 0;
		}

		data->encap_size = ds_nf_bridge_encap_header_len(skb);
		data->size = ETH_HLEN + data->encap_size;

		skb_copy_from_linear_data_offset(skb, -data->size, data->mac,
						 data->size);

		ret = br_nf_ip_fragment(net, sk, skb, br_nf_push_frag_xmit);
		local_unlock_nested_bh(&brnf_frag_data_storage.bh_lock);
		return ret;
	}
	if (IS_ENABLED(CONFIG_NF_DEFRAG_IPV6) &&
	    skb->protocol == htons(ETH_P_IPV6)) {
		const struct nf_ipv6_ops *v6ops = ds_nf_get_ipv6_ops();
		struct brnf_frag_data *data;

		if (ds_br_validate_ipv6(net, skb))
			goto drop;

		IP6CB(skb)->frag_max_size = nf_bridge->frag_max_size;

		local_lock_nested_bh(&brnf_frag_data_storage.bh_lock);
		data = this_cpu_ptr(&brnf_frag_data_storage);
		data->encap_size = ds_nf_bridge_encap_header_len(skb);
		data->size = ETH_HLEN + data->encap_size;

		skb_copy_from_linear_data_offset(skb, -data->size, data->mac,
						 data->size);

		if (v6ops) {
			ret = v6ops->fragment(net, sk, skb, br_nf_push_frag_xmit);
			local_unlock_nested_bh(&brnf_frag_data_storage.bh_lock);
			return ret;
		}
		local_unlock_nested_bh(&brnf_frag_data_storage.bh_lock);

		ds_nf_bridge_info_free(skb);
		kfree_skb(skb);
		return -EMSGSIZE;
	}
	ds_nf_bridge_info_free(skb);
	return ds_br_dev_queue_push_xmit(net, sk, skb);
drop:
	ds_nf_bridge_info_free(skb);
	kfree_skb(skb);
	return 0;
}

static unsigned int br_nf_post_routing(void *priv,
				       struct sk_buff *skb,
				       const struct nf_hook_state *state)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	struct net_device *realoutdev = bridge_parent(skb->dev);
	u_int8_t pf;

	if (!nf_bridge || !nf_bridge->physoutdev)
		return NF_ACCEPT;

	if (!realoutdev)
		return NF_DROP_REASON(skb, SKB_DROP_REASON_DEV_READY, 0);

	if (IS_IP(skb) || is_vlan_ip(skb, state->net) ||
	    is_pppoe_ip(skb, state->net))
		pf = NFPROTO_IPV4;
	else if (IS_IPV6(skb) || is_vlan_ipv6(skb, state->net) ||
		 is_pppoe_ipv6(skb, state->net))
		pf = NFPROTO_IPV6;
	else
		return NF_ACCEPT;

	if (skb->pkt_type == PACKET_OTHERHOST) {
		skb->pkt_type = PACKET_HOST;
		nf_bridge->pkt_otherhost = true;
	}

	nf_bridge_pull_encap_header(skb);
	if (pf == NFPROTO_IPV4)
		skb->protocol = htons(ETH_P_IP);
	else
		skb->protocol = htons(ETH_P_IPV6);

	ds_nf_hook_run(pf, NF_INET_POST_ROUTING, state->net, state->sk, skb,
		       NULL, realoutdev, br_nf_dev_queue_xmit);

	return NF_STOLEN;
}

static unsigned int ip_sabotage_in(void *priv,
				   struct sk_buff *skb,
				   const struct nf_hook_state *state)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	if (nf_bridge) {
		if (nf_bridge->sabotage_in_done)
			return NF_ACCEPT;

		if (!nf_bridge->in_prerouting &&
		    !netif_is_l3_master(skb->dev) &&
		    !netif_is_l3_slave(skb->dev)) {
			nf_bridge->sabotage_in_done = 1;
			state->okfn(state->net, state->sk, skb);
			return NF_STOLEN;
		}
	}

	return NF_ACCEPT;
}

static void br_nf_pre_routing_finish_bridge_slow(struct sk_buff *skb)
{
	struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);
	struct net_device *br_indev;

	if (!nf_bridge) {
		kfree_skb(skb);
		return;
	}

	br_indev = ds_nf_bridge_get_physindev(skb, dev_net(skb->dev));
	if (!br_indev) {
		ds_nf_bridge_info_free(skb);
		kfree_skb(skb);
		return;
	}

	skb_pull(skb, ETH_HLEN);
	nf_bridge->bridged_dnat = 0;

	BUILD_BUG_ON(sizeof(nf_bridge->neigh_header) != (ETH_HLEN - ETH_ALEN));

	skb_copy_to_linear_data_offset(skb, -(ETH_HLEN - ETH_ALEN),
				       nf_bridge->neigh_header,
				       ETH_HLEN - ETH_ALEN);
	skb->dev = br_indev;

	nf_bridge->physoutdev = NULL;
	ds_br_handle_frame_finish(dev_net(skb->dev), NULL, skb);
}

static int br_nf_dev_xmit(struct sk_buff *skb)
{
	const struct ds_nf_bridge_info *nf_bridge = ds_nf_bridge_info_get(skb);

	if (nf_bridge && nf_bridge->bridged_dnat) {
		br_nf_pre_routing_finish_bridge_slow(skb);
		return 1;
	}
	return 0;
}

static const struct nf_br_ops br_ops = {
	.br_dev_xmit_hook = br_nf_dev_xmit,
};

static const struct nf_hook_ops br_nf_inet_ops[] = {
	{
		.hook = ip_sabotage_in,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_PRE_ROUTING,
		.priority = NF_IP_PRI_FIRST,
	},
	{
		.hook = ip_sabotage_in,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_PRE_ROUTING,
		.priority = NF_IP6_PRI_FIRST,
	},
};

#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE
static const struct nf_hook_ops br_nf_bridge_ops[] = {
	{
		.hook = br_nf_pre_routing,
		.pf = NFPROTO_BRIDGE,
		.hooknum = NF_BR_PRE_ROUTING,
		.priority = NF_BR_PRI_BRNF,
	},
#if IS_ENABLED(CONFIG_NF_CONNTRACK)
	{
		.hook = br_nf_local_in,
		.pf = NFPROTO_BRIDGE,
		.hooknum = NF_BR_LOCAL_IN,
		.priority = NF_BR_PRI_LAST,
	},
#endif
	{
		.hook = br_nf_forward,
		.pf = NFPROTO_BRIDGE,
		.hooknum = NF_BR_FORWARD,
		.priority = NF_BR_PRI_BRNF,
	},
	{
		.hook = br_nf_post_routing,
		.pf = NFPROTO_BRIDGE,
		.hooknum = NF_BR_POST_ROUTING,
		.priority = NF_BR_PRI_LAST,
	},
};
#endif

static int brnf_register_net_hooks(struct net *net)
{
	int ret;

	ret = nf_register_net_hooks(net, br_nf_inet_ops,
				    ARRAY_SIZE(br_nf_inet_ops));
	if (ret)
		return ret;
#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE
	ret = nf_register_net_hooks(net, br_nf_bridge_ops,
				    ARRAY_SIZE(br_nf_bridge_ops));
	if (ret) {
		nf_unregister_net_hooks(net, br_nf_inet_ops,
					ARRAY_SIZE(br_nf_inet_ops));
		return ret;
	}
#endif
	return 0;
}

static void brnf_unregister_net_hooks(struct net *net)
{
#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE
	nf_unregister_net_hooks(net, br_nf_bridge_ops,
				ARRAY_SIZE(br_nf_bridge_ops));
#endif
	nf_unregister_net_hooks(net, br_nf_inet_ops,
				ARRAY_SIZE(br_nf_inet_ops));
}

static int brnf_device_event(struct notifier_block *unused, unsigned long event,
			     void *ptr)
{
	struct net_device *dev = netdev_notifier_info_to_dev(ptr);
	struct brnf_net *brnet;
	struct net *net;
	int ret;

	if (event != NETDEV_REGISTER || !netif_is_bridge_master(dev))
		return NOTIFY_DONE;

	ASSERT_RTNL();

	net = dev_net(dev);
	brnet = net_generic(net, brnf_net_id);
	if (brnet->enabled)
		return NOTIFY_OK;

	ret = brnf_register_net_hooks(net);
	if (ret)
		return NOTIFY_BAD;

	brnet->enabled = true;
	return NOTIFY_OK;
}

static struct notifier_block brnf_notifier __read_mostly = {
	.notifier_call = brnf_device_event,
};

int ds_br_nf_hook_thresh(unsigned int hook, struct net *net,
			 struct sock *sk, struct sk_buff *skb,
			 struct net_device *indev,
			 struct net_device *outdev,
			 int (*okfn)(struct net *, struct sock *,
				     struct sk_buff *))
{
#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE
	const struct nf_hook_entries *e;
	struct nf_hook_state state;
	struct nf_hook_ops **ops;
	unsigned int i;
	int ret;

	e = rcu_dereference(net->nf.hooks_bridge[hook]);
	if (!e)
		return okfn(net, sk, skb);

	ops = nf_hook_entries_get_hook_ops(e);
	for (i = 0; i < e->num_hook_entries; i++) {
		if (ops[i]->priority < NF_BR_PRI_BRNF)
			continue;
		if (ops[i]->priority > NF_BR_PRI_BRNF)
			break;
		if (ops[i]->hook == br_nf_pre_routing) {
			i++;
			break;
		}
	}

	nf_hook_state_init(&state, hook, NFPROTO_BRIDGE, indev, outdev,
			   sk, net, okfn);

	ret = ds_nf_hook_slow(skb, &state, e, i);
	if (ret == 1)
		ret = okfn(net, sk, skb);

	return ret;
#else
	return okfn(net, sk, skb);
#endif
}

#ifdef CONFIG_SYSCTL
static int brnf_sysctl_call_tables(const struct ctl_table *ctl, int write,
				   void *buffer, size_t *lenp, loff_t *ppos)
{
	int ret;

	ret = ds_proc_dointvec(ctl, write, buffer, lenp, ppos);

	if (write && *(int *)(ctl->data))
		*(int *)(ctl->data) = 1;
	return ret;
}

static struct ctl_table brnf_table[] = {
	{
		.procname	= "bridge-nf-call-arptables",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
	{
		.procname	= "bridge-nf-call-iptables",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
	{
		.procname	= "bridge-nf-call-ip6tables",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
	{
		.procname	= "bridge-nf-filter-vlan-tagged",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
	{
		.procname	= "bridge-nf-filter-pppoe-tagged",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
	{
		.procname	= "bridge-nf-pass-vlan-input-dev",
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= brnf_sysctl_call_tables,
	},
};

static inline void br_netfilter_sysctl_default(struct brnf_net *brnf)
{
	brnf->call_iptables = 1;
	brnf->call_ip6tables = 1;
	brnf->call_arptables = 1;
	brnf->filter_vlan_tagged = 0;
	brnf->filter_pppoe_tagged = 0;
	brnf->pass_vlan_indev = 0;
}

static int br_netfilter_sysctl_init_net(struct net *net)
{
	struct ctl_table *table = brnf_table;
	struct brnf_net *brnet;

	if (!net_eq(net, &init_net)) {
		table = kmemdup(table, sizeof(brnf_table), GFP_KERNEL);
		if (!table)
			return -ENOMEM;
	}

	brnet = net_generic(net, brnf_net_id);
	table[0].data = &brnet->call_arptables;
	table[1].data = &brnet->call_iptables;
	table[2].data = &brnet->call_ip6tables;
	table[3].data = &brnet->filter_vlan_tagged;
	table[4].data = &brnet->filter_pppoe_tagged;
	table[5].data = &brnet->pass_vlan_indev;

	br_netfilter_sysctl_default(brnet);

	brnet->ctl_hdr = ds_register_net_sysctl_sz(net, "net/bridge", table,
						   ARRAY_SIZE(brnf_table));
	if (!brnet->ctl_hdr) {
		if (!net_eq(net, &init_net))
			kfree(table);
		return -ENOMEM;
	}

	return 0;
}

static void br_netfilter_sysctl_exit_net(struct net *net,
					 struct brnf_net *brnet)
{
	const struct ctl_table *table;

	if (!brnet->ctl_hdr)
		return;
	table = brnet->ctl_hdr->ctl_table_arg;
	ds_unregister_net_sysctl_table(brnet->ctl_hdr);
	brnet->ctl_hdr = NULL;
	if (!net_eq(net, &init_net))
		kfree(table);
}

static int __net_init brnf_init_net(struct net *net)
{
	return br_netfilter_sysctl_init_net(net);
}
#endif

static void __net_exit brnf_exit_net(struct net *net)
{
	struct brnf_net *brnet;

	brnet = net_generic(net, brnf_net_id);
	if (brnet->enabled) {
		brnf_unregister_net_hooks(net);
		brnet->enabled = false;
	}

#ifdef CONFIG_SYSCTL
	br_netfilter_sysctl_exit_net(net, brnet);
#endif
}

static struct pernet_operations brnf_net_ops __read_mostly = {
#ifdef CONFIG_SYSCTL
	.init = brnf_init_net,
#endif
	.exit = brnf_exit_net,
	.id   = &brnf_net_id,
	.size = sizeof(struct brnf_net),
};

static int __init br_netfilter_init(void)
{
	int ret;

	ret = ds_resolve_brnf_symbols();
	if (ret < 0)
		return ret;

	ds_nf_bridge_ext_init();

	ret = register_pernet_subsys(&brnf_net_ops);
	if (ret < 0)
		return ret;

	ret = register_netdevice_notifier(&brnf_notifier);
	if (ret < 0) {
		unregister_pernet_subsys(&brnf_net_ops);
		return ret;
	}

	RCU_INIT_POINTER(*ds_nf_br_ops, &br_ops);
	pr_notice("ds_br_netfilter: Bridge firewalling registered (strict kCFI)\n");
	return 0;
}

static void __exit br_netfilter_fini(void)
{
	RCU_INIT_POINTER(*ds_nf_br_ops, NULL);
	synchronize_rcu();
	unregister_netdevice_notifier(&brnf_notifier);
	unregister_pernet_subsys(&brnf_net_ops);
	ds_nf_bridge_ext_exit();
	pr_info("ds_br_netfilter: unloaded\n");
}

module_init(br_netfilter_init);
module_exit(br_netfilter_fini);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Lennert Buytenhek <buytenh@gnu.org>");
MODULE_AUTHOR("Bart De Schuymer <bdschuym@pandora.be>");
MODULE_DESCRIPTION("Standalone strict-kCFI Linux ethernet netfilter firewall bridge for GKI 6.18.21");
