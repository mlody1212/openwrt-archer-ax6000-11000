// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner: the connections of the netfilter flow table in the Runner, so that established TCP and
 * UDP between the WAN socket and the sockets of the switch no longer reach the CPU.
 *
 * A rule of the flow table is one direction of a connection and becomes one flow: its key, and a command
 * list made from one fixed pattern, where only addresses, ports, the port mask and the checksum deltas
 * vary, because a list gone wrong stops the Runner. What is not for the Runner (Wi-Fi, IPv6 with NAT, VLAN,
 * PPPoE, another MTU) is refused and stays with the software flow table, as does a flow that does not fit.
 */
#ifdef RDP_WIFI
#include <linux/brcmf_rnr.h>
#endif
#include <linux/etherdevice.h>
#include <linux/hashtable.h>
#include <linux/if_ether.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/jhash.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <net/dsa.h>
#include <net/flow_offload.h>
#include <net/net_namespace.h>
#include <net/netfilter/nf_flow_table.h>
#include <net/pkt_cls.h>
#include <net/switchdev.h>
#include "rdd.h"
#include "rdp_drv.h"

#define RDP_FLOW_LIST	104
#define RDP_FLOW_LIST6	40
/* as the stock firmware has them: no service queue, no entry in the table of IP addresses */
#define RDP_FLOW_MTU			ETH_DATA_LEN
#define RDP_FLOW_NO_SERVICE_QUEUE	31
#define RDP_FLOW_NO_IP_ADDRESSES	4
#define RDP_FLOW_WIFI_TID		3	/* of the flowring of the Runner */

struct rdp_flow {
	struct hlist_node node;
	unsigned long cookie;
	rdpa_traffic_dir dir;
	rdpa_ip_flow_key_t key;
	rdd_ip_flow_t flow;
	bdmf_index handle;
	void *block;	/* the flow table it came from */
	int ifindex_out;
	int wifi_radio;		/* -1 when it does not go to Wi-Fi */
	u16 wifi_ring;
	bool live;
	u8 tos_changes;
	u32 hits, bytes, tos_hits, mix_hits;
	bool mixed;		/* to Wi-Fi with mixed TOS: with the software path for good */
	unsigned long last_used;
};

static DEFINE_HASHTABLE(rdp_flows, 12);
/* taken before the lock of the hardware; a reset of the block marks the flows dead first */
static DEFINE_MUTEX(rdp_flow_lock);
static bool rdp_flow_down;
static unsigned int rdp_flow_count;
static bool rdp_flow_wifi_log;
module_param_named(flow_log, rdp_flow_wifi_log, bool, 0644);
MODULE_PARM_DESC(flow_log, "show the flows in /proc/bcm4908-rdp");

static u64 rdp_flow_added, rdp_flow_refused, rdp_flow_failed, rdp_flow_tos_changed, rdp_flow_moved, rdp_flow_wifi_wait,
	   rdp_flow_wifi_mixed;

static LIST_HEAD(rdp_flow_block_list);

/* the addresses of the router: only frames to one of them are looked up in the flow tables */
static u8 rdp_flow_macs[RDD_DS_FW_MAC_ADDRS_SIZE][ETH_ALEN];
static unsigned int rdp_flow_mac_next;

static void rdp_flow_host_mac(const u8 *mac)
{
	unsigned int i;

	for (i = 0; i < RDD_DS_FW_MAC_ADDRS_SIZE; i++)
		if (ether_addr_equal(rdp_flow_macs[i], mac))
			return;
	i = rdp_flow_mac_next++ % RDD_DS_FW_MAC_ADDRS_SIZE;
	ether_addr_copy(rdp_flow_macs[i], mac);
	rdd_fw_mac_da_filter_table_set(i, rdp_flow_macs[i]);
}

static u16 rdp_flow_fold(u32 sum)
{
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return sum;
}

static u16 rdp_flow_delta(u16 old_value, u16 new_value)
{
	return rdp_flow_fold((u16)~old_value + new_value);
}

/*
 * The fixed pattern, downstream with the tag of the socket behind the source address (sf2port >= 0),
 * upstream without one. The deltas: the sum over the addresses and ports that change, and in the IP
 * header the TTL going down by one.
 */
static void rdp_flow_list(u8 *c, const u8 *dmac, const u8 *smac, int sf2port, u8 prot, u32 old_src, u32 old_dst,
			  u32 new_src, u32 new_dst, u16 sport, u16 dport, u16 new_sport, u16 new_dport)
{
	static const u8 ds_prefix[] = { 0x08, 0x45, 0x01, 0x00, 0xff, 0xff };
	static const u8 us_prefix[] = { 0x28, 0x44, 0x01, 0x00, 0xff, 0xff };
	static const u8 tag[] = { 0x24, 0x00, 0x00, 0x00 };
	static const u8 fixed[] = { 0x08, 0x00, 0xa8, 0x00, 0x00, 0x08, 0x68, 0xc3, 0x00, 0x00 };
	u16 addr, port;
	u8 *p = c;

	memset(c, 0, RDP_FLOW_LIST);
	memcpy(p, sf2port >= 0 ? ds_prefix : us_prefix, sizeof(ds_prefix));
	p += sizeof(ds_prefix);
	ether_addr_copy(p, dmac);
	p += ETH_ALEN;
	ether_addr_copy(p, smac);
	p += ETH_ALEN;
	if (sf2port >= 0) {
		memcpy(p, tag, sizeof(tag));
		p[3] = BIT(sf2port);
		p += sizeof(tag);
	}
	memcpy(p, fixed, sizeof(fixed));
	p += sizeof(fixed);
	put_unaligned_be32(new_src, p);
	put_unaligned_be32(new_dst, p + 4);
	put_unaligned_be16(new_sport, p + 8);
	put_unaligned_be16(new_dport, p + 10);
	p += 12;

	addr = rdp_flow_fold(rdp_flow_delta(old_src >> 16, new_src >> 16) + rdp_flow_delta(old_src, new_src) +
			     rdp_flow_delta(old_dst >> 16, new_dst >> 16) + rdp_flow_delta(old_dst, new_dst));
	port = rdp_flow_fold(rdp_flow_delta(sport, new_sport) + rdp_flow_delta(dport, new_dport));
	*p++ = 0xb0;
	*p++ = 0xa0;
	put_unaligned_be16(rdp_flow_fold((u16)~addr + 0x100), p);
	p += 2;
	/* 0xb, then the offset of the sum from the IP header; UDP with the top bit: a sum of 0 stays 0 */
	*p++ = prot == IPPROTO_UDP ? 0xb9 : 0xb2;
	*p++ = prot == IPPROTO_UDP ? 0xa0 : 0x40;
	put_unaligned_be16((u16)~rdp_flow_fold(addr + port), p);
}

/*
 * To Wi-Fi, as the stock firmware has it: first what makes the frame for the flowring, then the list of a frame going
 * upstream with another second byte, there being no tag to strip. Same deltas.
 */
static void rdp_flow_list_wifi(u8 *c, const u8 *dmac, const u8 *smac, u8 prot, u32 old_src, u32 old_dst,
			       u32 new_src, u32 new_dst, u16 sport, u16 dport, u16 new_sport, u16 new_dport)
{
	static const u8 head[] = { 0x19, 0x02, 0x00, 0x04, 0xff, 0xff, 0xff, 0xff };
	static const u8 head_end[] = { 0x08, 0x00, 0x00, 0x00, 0x29, 0x00, 0x00, 0x00 };
	u8 list[RDP_FLOW_LIST];
	u8 *p = c;

	rdp_flow_list(list, dmac, smac, -1, prot, old_src, old_dst, new_src, new_dst, sport, dport, new_sport, new_dport);
	list[1] = 0x04;
	memset(c, 0, RDP_FLOW_LIST);
	memcpy(p, head, sizeof(head));
	p += sizeof(head);
	ether_addr_copy(p, dmac);
	p += ETH_ALEN;
	ether_addr_copy(p, smac);
	p += ETH_ALEN;
	memcpy(p, head_end, sizeof(head_end));
	p += sizeof(head_end);
	memcpy(p, list, RDP_FLOW_LIST - (p - c));
}

/*
 * Routed IPv6 to Wi-Fi, as the stock firmware has it: the head of the list for IPv4 with the type of IPv6, then the list of
 * a frame going upstream without a tag, and nothing after the hop limit.
 */
static void rdp_flow_list6_wifi(u8 *c, const u8 *dmac, const u8 *smac)
{
	static const u8 head[] = { 0x19, 0x02, 0x00, 0x04, 0xff, 0xff, 0xff, 0xff };
	static const u8 head_end[] = { 0x86, 0xdd, 0x00, 0x00, 0x29, 0x00, 0x00, 0x00 };
	static const u8 prefix[] = { 0x28, 0x04, 0x01, 0x00, 0xff, 0xff };
	static const u8 fixed[] = { 0x86, 0xdd, 0xa8, 0x00, 0x00, 0x07 };
	u8 *p = c;

	memset(c, 0, RDP_FLOW_LIST);
	memcpy(p, head, sizeof(head));
	p += sizeof(head);
	ether_addr_copy(p, dmac);
	p += ETH_ALEN;
	ether_addr_copy(p, smac);
	p += ETH_ALEN;
	memcpy(p, head_end, sizeof(head_end));
	p += sizeof(head_end);
	memcpy(p, prefix, sizeof(prefix));
	p += sizeof(prefix);
	ether_addr_copy(p, dmac);
	p += ETH_ALEN;
	ether_addr_copy(p, smac);
	p += ETH_ALEN;
	memcpy(p, fixed, sizeof(fixed));
}

/* routed IPv6, as the stock firmware has it: new addresses at both ends, the hop limit, nothing to add up */
static void rdp_flow_list6(u8 *c, const u8 *dmac, const u8 *smac, int sf2port)
{
	static const u8 ds_prefix[] = { 0x08, 0x45, 0x01, 0x00, 0xff, 0xff };
	static const u8 us_prefix[] = { 0x28, 0x44, 0x01, 0x00, 0xff, 0xff };
	static const u8 tag[] = { 0x24, 0x00, 0x00, 0x00 };
	static const u8 fixed[] = { 0x86, 0xdd, 0xa8, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00 };
	u8 *p = c;

	memset(c, 0, RDP_FLOW_LIST);
	memset(c, 0xff, RDP_FLOW_LIST6);
	memcpy(p, sf2port >= 0 ? ds_prefix : us_prefix, sizeof(ds_prefix));
	p += sizeof(ds_prefix);
	ether_addr_copy(p, dmac);
	p += ETH_ALEN;
	ether_addr_copy(p, smac);
	p += ETH_ALEN;
	if (sf2port >= 0) {
		memcpy(p, tag, sizeof(tag));
		p[3] = BIT(sf2port);
		p += sizeof(tag);
	}
	memcpy(p, fixed, sizeof(fixed));
}

static struct rdp_flow *rdp_flow_find(unsigned long cookie)
{
	struct rdp_flow *fl;

	hash_for_each_possible(rdp_flows, fl, node, cookie)
		if (fl->cookie == cookie)
			return fl;
	return NULL;
}

/* the socket of the switch behind a netdev, -1 for anything else */
static int rdp_flow_sf2_port(struct net_device *dev)
{
	struct dsa_port *dp = dsa_port_from_netdev(dev);

	if (IS_ERR(dp) || dsa_port_to_conduit(dp) != READ_ONCE(rdp_lan_conduit))
		return -1;
	return dp->index;
}

static void rdp_flow_mangle(u8 *hdr, size_t len, const struct flow_action_entry *act)
{
	const u8 *val = (const u8 *)&act->mangle.val, *mask = (const u8 *)&act->mangle.mask;
	unsigned int i;

	/* what the mask leaves set stays, the way pedit has it */
	for (i = 0; i < sizeof(u32) && act->mangle.offset + i < len; i++)
		hdr[act->mangle.offset + i] = (hdr[act->mangle.offset + i] & mask[i]) | (val[i] & ~mask[i]);
}

/* the addresses in the command list of a flow, the destination first: one for a radio has two bytes more before them */
static const u8 *rdp_flow_addresses(const struct rdp_flow *fl)
{
	return fl->flow.context_entry.fc_ucast_flow_context_entry.command_list + (fl->wifi_radio >= 0 ? 8 : 6);
}

/* where its frames come in: those of the other direction to the address this one goes out with */
static void rdp_flow_host_macs(const struct rdp_flow *fl)
{
	struct net_device *wan = rdp_net_wan();

	rdp_flow_host_mac(rdp_flow_addresses(fl) + ETH_ALEN);
	/* to a radio there is no other direction here: frames from the WAN come in to its address */
	if (fl->wifi_radio >= 0 && wan)
		rdp_flow_host_mac(wan->dev_addr);
}

static int rdp_flow_add_hw(struct rdp_flow *fl)
{
	int rc = rdd_connection_entry_add(&fl->flow, fl->dir);

	if (rc != BDMF_ERR_OK)
		return -ENOSPC;
	fl->handle = fl->flow.xo_entry_index;
	fl->live = true;
	fl->hits = 0;
	fl->bytes = 0;
	fl->tos_hits = 0;
	fl->mix_hits = 0;
	return 0;
}

/*
 * A frame whose TOS is not the one in its flow goes to the CPU as a miss, and servers set the TOS, even
 * mixed within one connection (a download: 0x28 for 9 frames of 10, 0 for the first of each burst). The
 * flow table knows nothing of it. What reaches the CPU votes here, by a hash of its tuple: the TOS of most
 * of the frames, with what it is ahead by. When the software path asks for the flow again, at most once a
 * second, a TOS that most frames of the flow have goes into it; the others stay with the software path.
 */
#define RDP_FLOW_TOS_NOTES	256
#define RDP_FLOW_TOS_CHANGES	8
#define RDP_FLOW_NOTE(hash, tos, count)	(((u64)(hash) << 32) | ((u32)(tos) << 24) | (count))
static u64 rdp_flow_tos_notes[RDP_FLOW_TOS_NOTES];
static u32 rdp_flow_tos_misses[RDP_FLOW_TOS_NOTES];
static u32 rdp_flow_tos_seen[256];

/*
 * To Wi-Fi a flow with mixed TOS is worse in the Runner than without it: its misses go through the CPU to the host's
 * flowring, the rest to the Runner's, the radio serves the two apart and the client gets the frames out of order
 * (2.4 GHz, 2026-11-07: 150 instead of 200 Mbit/s, a tenth of the frames out of order, ping p99 300 instead of 120 ms).
 * Such a flow leaves the Runner and stays with the software path as a whole. The stock firmware has the same trouble.
 */
#ifndef RDP_WIFI
/* the same settings load in every kernel: here the radios stay with the CPU */
static unsigned int rdp_flow_no_wifi;
module_param_named(wifi, rdp_flow_no_wifi, uint, 0444);
MODULE_PARM_DESC(wifi, "not in this kernel: Wi-Fi through the Runner needs the interface of brcmfmac to it");
#endif

static unsigned int rdp_flow_wifi_mixed_pct = 5;
module_param_named(wifi_mixed_tos_pct, rdp_flow_wifi_mixed_pct, uint, 0644);
MODULE_PARM_DESC(wifi_mixed_tos_pct, "a flow to Wi-Fi with more of its frames than this (%) of another TOS leaves the Runner; 0 = never");

static u32 rdp_flow_tuple_hash(u32 saddr, u32 daddr, u16 sport, u16 dport, u8 prot)
{
	return jhash_3words(saddr, daddr, ((u32)sport << 16) | dport, prot);
}

static u32 rdp_flow_tuple_hash6(const u8 *saddr, const u8 *daddr, u16 sport, u16 dport, u8 prot)
{
	return jhash_3words(jhash(saddr, 16, 0), jhash(daddr, 16, 0), ((u32)sport << 16) | dport, prot);
}

static u32 rdp_flow_key_hash(const struct rdp_flow *fl)
{
	if (fl->key.src_ip.family == bdmf_ip_family_ipv6)
		return rdp_flow_tuple_hash6(fl->key.src_ip.addr.ipv6.data, fl->key.dst_ip.addr.ipv6.data, fl->key.src_port,
					    fl->key.dst_port, fl->key.prot);
	return rdp_flow_tuple_hash(fl->key.src_ip.addr.ipv4, fl->key.dst_ip.addr.ipv4, fl->key.src_port,
				   fl->key.dst_port, fl->key.prot);
}

/* for a frame the Runner called a miss, from the ring: the Ethernet header at frame, the tag if from the LAN */
void rdp_flow_tos_note(const u8 *frame, u32 len, bool tagged)
{
	u32 off = 2 * ETH_ALEN + (tagged ? 4 : 0), h;
	const __be16 *ports;
	u16 proto;
	u64 note;
	u8 tos;

	if (len < off + 2)
		return;
	proto = get_unaligned_be16(frame + off);
	off += 2;
	if (proto == ETH_P_IP) {
		const struct iphdr *ip = (const struct iphdr *)(frame + off);

		if (len < off + sizeof(*ip) + 4 || ip->version != 4 || ip->ihl != 5 ||
		    (ip->protocol != IPPROTO_TCP && ip->protocol != IPPROTO_UDP))
			return;
		ports = (const __be16 *)(ip + 1);
		tos = ip->tos;
		rdp_flow_tos_seen[tos]++;
		h = rdp_flow_tuple_hash(get_unaligned_be32(&ip->saddr), get_unaligned_be32(&ip->daddr),
					get_unaligned_be16(&ports[0]), get_unaligned_be16(&ports[1]), ip->protocol);
	} else if (proto == ETH_P_IPV6) {
		const struct ipv6hdr *ip6 = (const struct ipv6hdr *)(frame + off);

		if (len < off + sizeof(*ip6) + 4 || ip6->version != 6 ||
		    (ip6->nexthdr != IPPROTO_TCP && ip6->nexthdr != IPPROTO_UDP))
			return;
		ports = (const __be16 *)(ip6 + 1);
		tos = ip6_tclass(ip6_flowinfo(ip6));
		h = rdp_flow_tuple_hash6(ip6->saddr.s6_addr, ip6->daddr.s6_addr, get_unaligned_be16(&ports[0]),
					 get_unaligned_be16(&ports[1]), ip6->nexthdr);
	} else {
		return;
	}
	note = READ_ONCE(rdp_flow_tos_notes[h % RDP_FLOW_TOS_NOTES]);
	if ((u32)(note >> 32) == h)
		rdp_flow_tos_misses[h % RDP_FLOW_TOS_NOTES]++;
	else
		rdp_flow_tos_misses[h % RDP_FLOW_TOS_NOTES] = 1;
	if ((u32)(note >> 32) == h && (u8)(note >> 24) == tos)
		note += (note & 0xffffff) < 0xffffff;
	else if ((u32)(note >> 32) == h && (note & 0xffffff))
		note--;
	else
		note = RDP_FLOW_NOTE(h, tos, 1);
	WRITE_ONCE(rdp_flow_tos_notes[h % RDP_FLOW_TOS_NOTES], note);
}

static void rdp_flow_tos_check(struct rdp_flow *fl)
{
	RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_DTS *context = &fl->flow.context_entry.fc_ucast_flow_context_entry;
	u32 h = rdp_flow_key_hash(fl);
	u64 *n = &rdp_flow_tos_notes[h % RDP_FLOW_TOS_NOTES], note = READ_ONCE(*n);
	rdd_fc_context_t stats = {};
	u32 hits, count = note & 0xffffff;
	u8 tos = note >> 24;

	if (!fl->live || (u32)(note >> 32) != h)
		return;
	if (fl->wifi_radio >= 0 && rdp_flow_wifi_mixed_pct && !rdp_hw_lock()) {
		u32 misses = xchg(&rdp_flow_tos_misses[h % RDP_FLOW_TOS_NOTES], 0), delta;

		hits = rdd_context_entry_flwstat_get(fl->handle, &stats) == BDMF_ERR_OK ?
		       stats.fc_ucast_flow_context_entry.flow_hits : fl->mix_hits;
		delta = hits - fl->mix_hits;
		fl->mix_hits = hits;
		/* most of the frames of another TOS: the vote below takes that one, while it still may */
		if (misses * 100 > delta * rdp_flow_wifi_mixed_pct &&
		    (misses * 2 < delta || fl->tos_changes >= RDP_FLOW_TOS_CHANGES)) {
			rdd_connection_entry_delete(fl->handle);
			fl->live = false;
			fl->mixed = true;
			rdp_flow_wifi_mixed++;
		}
		rdp_hw_unlock();
		if (!fl->live)
			return;
	}
	WRITE_ONCE(*n, RDP_FLOW_NOTE(h, tos, 0));
	if (tos == context->tos || fl->tos_changes >= RDP_FLOW_TOS_CHANGES || rdp_hw_lock())
		return;
	/* the counter of the flow counts the frames it sent to the CPU as well */
	hits = rdd_context_entry_flwstat_get(fl->handle, &stats) == BDMF_ERR_OK ? stats.fc_ucast_flow_context_entry.flow_hits :
	       fl->tos_hits;
	if (count && count * 2 >= hits - fl->tos_hits) {
		/* out of the cache of the NAT block and in again: writing the context alone did not reach the frames */
		rdd_connection_entry_delete(fl->handle);
		fl->live = false;
		context->tos = tos;
		rdp_flow_add_hw(fl);
		fl->tos_changes++;
		rdp_flow_tos_changed++;
		hits = 0;
	}
	rdp_hw_unlock();
	fl->tos_hits = hits;
}

static int rdp_flow_replace(struct flow_cls_offload *f, void *block)
{
	struct flow_rule *rule = flow_cls_offload_flow_rule(f);
	struct net_device *wan = rdp_net_wan(), *idev, *odev = NULL;
	struct flow_match_ipv4_addrs addrs = {};
	struct flow_match_ipv6_addrs addrs6 = {};
	struct flow_match_control control;
	struct flow_match_basic basic;
	struct flow_match_ports ports;
	struct flow_match_meta meta;
	const struct flow_action_entry *act;
	RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_DTS *context;
	int port_in = -1, port_out = -1, i, err;
	struct iphdr ip = {};
	__be16 l4[2];
	u8 eth[ETH_HLEN] = {};
	struct rdp_flow *fl;
	u8 lookup = 0, prot, wifi_ssid = 0;
	unsigned int wifi_radio = 0;
	u16 wifi_ring = 0;
	bool v6, wifi = false;

	/* a frame through the software path asks again: nothing to do, or another TOS */
	fl = rdp_flow_find(f->cookie);
	if (fl) {
		rdp_flow_tos_check(fl);
		return 0;
	}
	if (!wan || READ_ONCE(rdp_flow_down) || !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_CONTROL) || !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS))
		return -EOPNOTSUPP;
	flow_rule_match_control(rule, &control);
	v6 = control.key->addr_type == FLOW_DISSECTOR_KEY_IPV6_ADDRS;
	if (!v6 && control.key->addr_type != FLOW_DISSECTOR_KEY_IPV4_ADDRS)
		return -EOPNOTSUPP;
	flow_rule_match_basic(rule, &basic);
	prot = basic.key->ip_proto;
	if (prot != IPPROTO_TCP && prot != IPPROTO_UDP)
		return -EOPNOTSUPP;
	if (v6) {
		flow_rule_match_ipv6_addrs(rule, &addrs6);
	} else {
		flow_rule_match_ipv4_addrs(rule, &addrs);
		ip.saddr = addrs.key->src;
		ip.daddr = addrs.key->dst;
	}
	flow_rule_match_ports(rule, &ports);
	l4[0] = ports.key->src;
	l4[1] = ports.key->dst;

	flow_action_for_each(i, act, &rule->action) {
		switch (act->id) {
		case FLOW_ACTION_MANGLE:
			switch (act->mangle.htype) {
			case FLOW_ACT_MANGLE_HDR_TYPE_ETH:
				rdp_flow_mangle(eth, sizeof(eth), act);
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_IP4:
				rdp_flow_mangle((u8 *)&ip, sizeof(ip), act);
				break;
			/* an address changing in IPv6 ends up below, as anything else not for the Runner */
			case FLOW_ACT_MANGLE_HDR_TYPE_TCP:
			case FLOW_ACT_MANGLE_HDR_TYPE_UDP:
				/* the list for IPv6 changes no address and no port */
				if (v6)
					return -EOPNOTSUPP;
				rdp_flow_mangle((u8 *)l4, sizeof(l4), act);
				break;
			default:
				return -EOPNOTSUPP;
			}
			break;
		case FLOW_ACTION_REDIRECT:
			odev = act->dev;
			break;
		case FLOW_ACTION_CSUM:
			break;
		default:
			return -EOPNOTSUPP;
		}
	}
	if (!odev || odev->mtu != ETH_DATA_LEN || !is_valid_ether_addr(eth) || !is_valid_ether_addr(eth + ETH_ALEN))
		return -EOPNOTSUPP;

	flow_rule_match_meta(rule, &meta);
	rcu_read_lock();
	idev = dev_get_by_index_rcu(&init_net, meta.key->ingress_ifindex);
	if (idev && idev != wan)
		port_in = rdp_flow_sf2_port(idev);
	if (odev != wan)
		port_out = rdp_flow_sf2_port(odev);
	err = idev && ((idev == wan && port_out >= 0) || (odev == wan && port_in >= 0)) ? 0 : -EOPNOTSUPP;
#ifdef RDP_WIFI
	/* a radio only as the way out: what comes from it stays with the CPU */
	if (err && idev == wan) {
		wifi = true;
		err = 0;
	}
#endif
	rcu_read_unlock();
	if (err)
		return err;
#ifdef RDP_WIFI
	if (wifi) {
		err = brcmf_rnr_flow_ring(odev, eth, &wifi_radio, &wifi_ring, &wifi_ssid);
		/* the ring is on its way: the flow table asks again with a next frame through the CPU */
		if (err == -EAGAIN)
			rdp_flow_wifi_wait++;
		if (err)
			return err == -EAGAIN ? err : -EOPNOTSUPP;
		/* the Runner posts there only while it reads the completions of the radio */
		if (!rdp_dhd_ready(wifi_radio))
			return -EOPNOTSUPP;
	}
#endif

	fl = kzalloc(sizeof(*fl), GFP_KERNEL);
	if (!fl)
		return -ENOMEM;
	fl->cookie = f->cookie;
	fl->block = block;
	fl->ifindex_out = odev->ifindex;
	fl->wifi_radio = wifi ? wifi_radio : -1;
	fl->wifi_ring = wifi_ring;
	fl->dir = port_in >= 0 ? rdpa_dir_us : rdpa_dir_ds;
	fl->flow.lookup_entry = &fl->key;
	if (v6) {
		fl->key.src_ip.family = bdmf_ip_family_ipv6;
		fl->key.dst_ip.family = bdmf_ip_family_ipv6;
		memcpy(fl->key.src_ip.addr.ipv6.data, &addrs6.key->src, sizeof(addrs6.key->src));
		memcpy(fl->key.dst_ip.addr.ipv6.data, &addrs6.key->dst, sizeof(addrs6.key->dst));
	} else {
		fl->key.src_ip.family = bdmf_ip_family_ipv4;
		fl->key.dst_ip.family = bdmf_ip_family_ipv4;
		fl->key.src_ip.addr.ipv4 = be32_to_cpu(addrs.key->src);
		fl->key.dst_ip.addr.ipv4 = be32_to_cpu(addrs.key->dst);
	}
	fl->key.src_port = be16_to_cpu(ports.key->src);
	fl->key.dst_port = be16_to_cpu(ports.key->dst);
	fl->key.prot = prot;
	fl->last_used = jiffies;

	context = &fl->flow.context_entry.fc_ucast_flow_context_entry;
	context->is_routed = 1;
	context->mtu = RDP_FLOW_MTU;
	context->service_queue_id = RDP_FLOW_NO_SERVICE_QUEUE;
	context->ip_addresses_table_index = RDP_FLOW_NO_IP_ADDRESSES;
	context->command_list_length_64 = (v6 && !wifi ? RDP_FLOW_LIST6 : RDP_FLOW_LIST) / 8;
	if (wifi) {
		context->egress_phy = rdd_egress_phy_wlan;
		context->priority = RDP_FLOW_WIFI_TID;
		fl->flow.context_entry.fc_ucast_flow_context_rnr_dhd_entry.radio_idx = wifi_radio;
		fl->flow.context_entry.fc_ucast_flow_context_rnr_dhd_entry.wifi_ssid = wifi_ssid;
		fl->flow.context_entry.fc_ucast_flow_context_rnr_dhd_entry.flow_ring_id = wifi_ring;
	} else if (fl->dir == rdpa_dir_us) {
		context->egress_phy = rdd_egress_phy_eth_wan;
		fl->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port = RDD_EMAC_ID_3;
		fl->key.lookup_port = rdp_lan_lookup(port_in);
	} else {
		/* the tag decides the socket: the logical EMACs above 3 do not send */
		context->egress_phy = rdd_egress_phy_eth_lan;
		fl->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port =
			RDD_EMAC_ID_0 + min(port_out, 3);
	}
	if (wifi && v6)
		rdp_flow_list6_wifi(context->command_list, eth, eth + ETH_ALEN);
	else if (wifi)
		rdp_flow_list_wifi(context->command_list, eth, eth + ETH_ALEN, prot, be32_to_cpu(addrs.key->src),
				   be32_to_cpu(addrs.key->dst), be32_to_cpu(ip.saddr), be32_to_cpu(ip.daddr),
				   be16_to_cpu(ports.key->src), be16_to_cpu(ports.key->dst), be16_to_cpu(l4[0]),
				   be16_to_cpu(l4[1]));
	else if (v6)
		rdp_flow_list6(context->command_list, eth, eth + ETH_ALEN, fl->dir == rdpa_dir_us ? -1 : port_out);
	else
		rdp_flow_list(context->command_list, eth, eth + ETH_ALEN, fl->dir == rdpa_dir_us ? -1 : port_out, prot,
			      be32_to_cpu(addrs.key->src), be32_to_cpu(addrs.key->dst), be32_to_cpu(ip.saddr),
			      be32_to_cpu(ip.daddr), be16_to_cpu(ports.key->src), be16_to_cpu(ports.key->dst),
			      be16_to_cpu(l4[0]), be16_to_cpu(l4[1]));

	err = rdp_hw_lock();
	if (err)
		goto free;
	if (fl->dir == rdpa_dir_ds) {
		err = rdd_lookup_ports_mapping_table_get(BL_LILAC_RDD_WAN0_BRIDGE_PORT, &lookup) ? -EIO : 0;
		fl->key.lookup_port = lookup;
	}
	if (!err) {
		rdp_flow_host_macs(fl);
		err = rdp_flow_add_hw(fl);
	}
	rdp_hw_unlock();
	if (err)
		goto free;
	hash_add(rdp_flows, &fl->node, fl->cookie);
	rdp_flow_count++;
	rdp_flow_added++;
	return 0;
free:
	kfree(fl);
	rdp_flow_failed++;
	return err;
}

static int rdp_flow_destroy(struct flow_cls_offload *f)
{
	struct rdp_flow *fl = rdp_flow_find(f->cookie);

	if (!fl)
		return -ENOENT;
	if (fl->live && !rdp_hw_lock()) {
		rdd_connection_entry_delete(fl->handle);
		rdp_hw_unlock();
	}
	hash_del(&fl->node);
	rdp_flow_count--;
	kfree(fl);
	return 0;
}

static int rdp_flow_stats(struct flow_cls_offload *f)
{
	struct rdp_flow *fl = rdp_flow_find(f->cookie);
	rdd_fc_context_t context = {};

	if (!fl)
		return -ENOENT;
	if (fl->live && !rdp_hw_lock()) {
		int rc = rdd_context_entry_flwstat_get(fl->handle, &context);

		rdp_hw_unlock();
		if (rc == BDMF_ERR_OK) {
			u32 hits = context.fc_ucast_flow_context_entry.flow_hits;
			u32 bytes = context.fc_ucast_flow_context_entry.flow_bytes;

			if (hits != fl->hits)
				fl->last_used = jiffies;
			f->stats.pkts += hits - fl->hits;
			f->stats.bytes += bytes - fl->bytes;
			fl->hits = hits;
			fl->bytes = bytes;
		}
	}
	f->stats.lastused = fl->last_used;
	return 0;
}

static int rdp_flow_block_cb(enum tc_setup_type type, void *type_data, void *cb_priv)
{
	struct flow_cls_offload *f = type_data;
	int err;

	if (type != TC_SETUP_CLSFLOWER)
		return -EOPNOTSUPP;
	mutex_lock(&rdp_flow_lock);
	switch (f->command) {
	case FLOW_CLS_REPLACE:
		err = rdp_flow_replace(f, cb_priv);
		if (err == -EOPNOTSUPP)
			rdp_flow_refused++;
		break;
	case FLOW_CLS_DESTROY:
		err = rdp_flow_destroy(f);
		break;
	case FLOW_CLS_STATS:
		err = rdp_flow_stats(f);
		break;
	default:
		err = -EOPNOTSUPP;
		break;
	}
	mutex_unlock(&rdp_flow_lock);
	return err;
}

static void rdp_flow_block_release(void *cb_priv)
{
	kfree(cb_priv);
	module_put(THIS_MODULE);
}

/*
 * A flow table that goes away (every reload of the firewall) unbinds first and tears down its flows after
 * that: those no longer reach us, and would stay in the Runner for good, in the way of their successors.
 */
static void rdp_flow_flush(void *block)
{
	struct hlist_node *tmp;
	struct rdp_flow *fl;
	bool hw;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	hw = !rdp_hw_lock();
	hash_for_each_safe(rdp_flows, bkt, tmp, fl, node) {
		if (fl->block != block)
			continue;
		if (fl->live && hw)
			rdd_connection_entry_delete(fl->handle);
		hash_del(&fl->node);
		rdp_flow_count--;
		kfree(fl);
		cond_resched();
	}
	if (hw)
		rdp_hw_unlock();
	mutex_unlock(&rdp_flow_lock);
}

/* for wan and, through DSA, for every socket of the switch: one flow table, one callback */
int rdp_flow_setup_tc(struct net_device *dev, enum tc_setup_type type, void *type_data)
{
	struct flow_block_offload *f = type_data;
	struct flow_block_cb *block_cb;
	void *block;

	if (type != TC_SETUP_FT || f->binder_type != FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		return -EOPNOTSUPP;
	f->driver_block_list = &rdp_flow_block_list;
	switch (f->command) {
	case FLOW_BLOCK_BIND:
		block_cb = flow_block_cb_lookup(f->block, rdp_flow_block_cb, &rdp_flow_block_list);
		if (block_cb) {
			flow_block_cb_incref(block_cb);
			return 0;
		}
		block = kzalloc(1, GFP_KERNEL);
		if (!block || !try_module_get(THIS_MODULE)) {
			kfree(block);
			return -ENOMEM;
		}
		block_cb = flow_block_cb_alloc(rdp_flow_block_cb, &rdp_flow_block_list, block, rdp_flow_block_release);
		if (IS_ERR(block_cb)) {
			rdp_flow_block_release(block);
			return PTR_ERR(block_cb);
		}
		flow_block_cb_incref(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &rdp_flow_block_list);
		return 0;
	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, rdp_flow_block_cb, &rdp_flow_block_list);
		if (!block_cb)
			return -ENOENT;
		if (!flow_block_cb_decref(block_cb)) {
			flow_block_cb_remove(block_cb, f);
			list_del(&block_cb->driver_list);
			rdp_flow_flush(flow_block_cb_priv(block_cb));
		}
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

/*
 * A client that moved to another socket or to Wi-Fi: the tag of its flow keeps sending to the old socket, and
 * so would the software path of the flow table, which goes by a stored device as well. The bridge tells when
 * it sees the client elsewhere. Then the kernel's flow goes down, and the next frame makes a new one the right way.
 */
struct rdp_flow_move {
	struct work_struct work;
	u8 mac[ETH_ALEN];
	int ifindex;
};

static struct workqueue_struct *rdp_flow_wq;

static void rdp_flow_move_work(struct work_struct *w)
{
	struct rdp_flow_move *m = container_of(w, struct rdp_flow_move, work);
	struct rdp_flow *fl;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	hash_for_each(rdp_flows, bkt, fl, node) {
		struct flow_offload_tuple *tuple = (struct flow_offload_tuple *)fl->cookie;
		struct flow_offload_tuple_rhash *thash;

		if (fl->dir != rdpa_dir_ds || fl->ifindex_out == m->ifindex ||
		    !ether_addr_equal(rdp_flow_addresses(fl), m->mac))
			continue;
		/* it lives as long as its rule is here: the rule goes first, under this lock */
		thash = container_of(tuple, struct flow_offload_tuple_rhash, tuple);
		flow_offload_teardown(container_of(thash, struct flow_offload, tuplehash[tuple->dir]));
		rdp_flow_moved++;
	}
	mutex_unlock(&rdp_flow_lock);
	kfree(m);
}

/* The client of this flowring is leaving: its flows go, and frames for it reach the CPU until the flow table lets go */
void rdp_flow_wifi_ring_closing(unsigned int radio, u16 ring_id)
{
	struct hlist_node *tmp;
	struct rdp_flow *fl;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	if (rdp_hw_lock())
		goto out;
	hash_for_each_safe(rdp_flows, bkt, tmp, fl, node) {
		if (fl->wifi_radio != radio || fl->wifi_ring != ring_id)
			continue;
		if (fl->live)
			rdd_connection_entry_delete(fl->handle);
		hash_del(&fl->node);
		kfree(fl);
		rdp_flow_count--;
	}
	rdp_hw_unlock();
out:
	mutex_unlock(&rdp_flow_lock);
}

/* Wi-Fi through the Runner turned off for a radio: its flows stay with the software path, as with mixed TOS */
void rdp_flow_wifi_radio_off(unsigned int radio)
{
	struct rdp_flow *fl;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	if (!rdp_hw_lock()) {
		hash_for_each(rdp_flows, bkt, fl, node) {
			if (fl->wifi_radio != radio || !fl->live)
				continue;
			rdd_connection_entry_delete(fl->handle);
			fl->live = false;
		}
		rdp_hw_unlock();
	}
	mutex_unlock(&rdp_flow_lock);
}

static int rdp_flow_fdb_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct switchdev_notifier_fdb_info *info = ptr;
	struct rdp_flow_move *m;

	if (event != SWITCHDEV_FDB_ADD_TO_DEVICE || info->is_local || !READ_ONCE(rdp_flow_count))
		return NOTIFY_DONE;
	m = kmalloc(sizeof(*m), GFP_ATOMIC);
	if (!m)
		return NOTIFY_DONE;
	INIT_WORK(&m->work, rdp_flow_move_work);
	ether_addr_copy(m->mac, info->addr);
	m->ifindex = switchdev_notifier_info_to_dev(&info->info)->ifindex;
	queue_work(rdp_flow_wq, &m->work);
	return NOTIFY_DONE;
}

static struct notifier_block rdp_flow_fdb_nb = {
	.notifier_call = rdp_flow_fdb_event,
};

int rdp_flow_init(void)
{
	rdp_flow_wq = alloc_ordered_workqueue("bcm4908-rdp-flow", 0);
	if (!rdp_flow_wq)
		return -ENOMEM;
	register_switchdev_notifier(&rdp_flow_fdb_nb);
	return 0;
}

void rdp_flow_exit(void)
{
	if (!rdp_flow_wq)
		return;
	unregister_switchdev_notifier(&rdp_flow_fdb_nb);
	destroy_workqueue(rdp_flow_wq);
	rdp_flow_wq = NULL;
}

/* the block is about to go off: its tables go with it */
void rdp_flow_quiesce(void)
{
	struct rdp_flow *fl;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	WRITE_ONCE(rdp_flow_down, true);
	hash_for_each(rdp_flows, bkt, fl, node)
		fl->live = false;
	memset(rdp_flow_macs, 0, sizeof(rdp_flow_macs));
	rdp_flow_mac_next = 0;
	mutex_unlock(&rdp_flow_lock);
}

/* it is back: what the kernel still believes to be in hardware goes in again, or stays in software */
void rdp_flow_restart(void)
{
	struct rdp_flow *fl;
	unsigned int back = 0;
	int bkt;

	mutex_lock(&rdp_flow_lock);
	/* with the LAN on bcm4908_enet there is nothing for the Runner to forward */
	if (READ_ONCE(rdp_lan_conduit) && !rdp_hw_lock()) {
		hash_for_each(rdp_flows, bkt, fl, node) {
			/* a flow to a radio not forwarded to any more, or one with mixed TOS, stays with the CPU */
			if (fl->mixed || (fl->wifi_radio >= 0 && !rdp_dhd_ready(fl->wifi_radio)))
				continue;
			rdp_flow_host_macs(fl);
			if (!rdp_flow_add_hw(fl))
				back++;
			cond_resched();
		}
		rdp_hw_unlock();
		WRITE_ONCE(rdp_flow_down, false);
	}
	if (rdp_flow_count)
		pr_info("bcm4908-rdp: %u of %u flows back in the Runner\n", back, rdp_flow_count);
	mutex_unlock(&rdp_flow_lock);
}

void rdp_flow_show(struct seq_file *s)
{
	mutex_lock(&rdp_flow_lock);
	seq_printf(s, "flows=%u\nflows_added=%llu\nflows_refused=%llu\nflows_failed=%llu\nflows_tos=%llu\nflows_moved=%llu\n",
		   rdp_flow_count, rdp_flow_added, rdp_flow_refused, rdp_flow_failed, rdp_flow_tos_changed, rdp_flow_moved);
	seq_printf(s, "flows_wifi_wait=%llu\nflows_wifi_mixed=%llu\n", rdp_flow_wifi_wait, rdp_flow_wifi_mixed);
	rdp_dhd_show(s);
	if (READ_ONCE(rdp_flow_wifi_log)) {
		struct rdp_flow *fl;
		int bkt, n = 0;

		for (n = 0; n < 256; n++)
			if (rdp_flow_tos_seen[n])
				seq_printf(s, "tos_miss 0x%02x %u\n", n, rdp_flow_tos_seen[n]);
		n = 0;
		hash_for_each(rdp_flows, bkt, fl, node) {
			RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_DTS *c = &fl->flow.context_entry.fc_ucast_flow_context_entry;
			rdd_fc_context_t st = {};
			u32 hits = 0, bytes = 0;

			if (fl->live && !rdp_hw_lock()) {
				if (rdd_context_entry_flwstat_get(fl->handle, &st) == BDMF_ERR_OK) {
					hits = st.fc_ucast_flow_context_entry.flow_hits;
					bytes = st.fc_ucast_flow_context_entry.flow_bytes;
				}
				rdp_hw_unlock();
			}
			seq_printf(s, "flow %u %pI4h:%u > %pI4h:%u prot %u dir %u lookup %u phy %u tos 0x%x radio %d ring %u live %d hits %u bytes %u list %*ph\n",
				   (u32)fl->handle, &fl->key.src_ip.addr.ipv4, fl->key.src_port, &fl->key.dst_ip.addr.ipv4,
				   fl->key.dst_port, fl->key.prot, fl->dir, fl->key.lookup_port, c->egress_phy, c->tos,
				   fl->wifi_radio, fl->wifi_ring, fl->live, hits, bytes, 28, c->command_list + 28);
			if (++n >= 8)
				break;
		}
	}
	mutex_unlock(&rdp_flow_lock);
}
