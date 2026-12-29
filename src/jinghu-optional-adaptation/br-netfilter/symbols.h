/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_BR_NETFILTER_SYMBOLS_H
#define DS_BR_NETFILTER_SYMBOLS_H

#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/if_vlan.h>
#include <linux/netfilter.h>
#include <linux/netfilter_bridge.h>
#include <linux/netfilter_ipv6.h>
#include <linux/sysctl.h>
#include <net/ip.h>
#include <net/ipv6.h>
#include <net/route.h>
#include <net/netfilter/nf_conntrack_core.h>
#include "br_private.h"

/*
 * All unexported GKI 6.18.21 symbols required by ds_br_netfilter.ko.
 * Every function prototype matches g284-vmlinux.btf verbatim so Clang kCFI
 * typeids match the running kernel with zero __nocfi opt-outs.
 */
#define DS_BRNF_FUNCTIONS(X) \
	X(br_handle_frame_finish) \
	X(br_forward_finish) \
	X(br_dev_queue_push_xmit) \
	X(ip_do_fragment) \
	X(ip_route_input_noref) \
	X(nf_ip6_check_hbh_len) \
	X(nf_hook_slow) \
	X(register_net_sysctl_sz) \
	X(unregister_net_sysctl_table) \
	X(proc_dointvec) \
	X(__vlan_find_dev_deep_rcu) \
	X(pskb_trim_rcsum_slow) \
	X(dev_get_by_index_rcu) \
	X(nf_conntrack_destroy) \
	X(neigh_destroy) \
	X(dst_release)

#define DS_BRNF_DATA(X) \
	X(nf_br_ops) \
	X(nf_ct_hook) \
	X(nf_ipv6_ops)

#define DS_DECLARE_FN(name) extern typeof(&name) ds_##name;
DS_BRNF_FUNCTIONS(DS_DECLARE_FN)
#undef DS_DECLARE_FN

#define DS_DECLARE_DATA(name) extern typeof(&name) ds_##name;
DS_BRNF_DATA(DS_DECLARE_DATA)
#undef DS_DECLARE_DATA

int ds_resolve_brnf_symbols(void);

#endif /* DS_BR_NETFILTER_SYMBOLS_H */
