// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
#include <linux/moduleparam.h>
#include <linux/debugfs.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/stdarg.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <linux/crc32.h>
#include <linux/sizes.h>
#include <linux/bitmap.h>
#include <linux/delay.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/skbuff.h>
#include <net/net_namespace.h>
#include "rdd.h"
#include "rdd_runner_reg_dump.h"
#include "rdd_runner_reg_dump_addrs.h"
#include "rdp_drv_bbh.h"
#include "unimac_drv.h"
#include "rdp_drv.h"

#define FC_TEST_COMMAND_LIST_SIZE RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_COMMAND_LIST_NUMBER
#define FC_TEST_CLIENT_IP FC_TEST_IP(198, 51, 100, 10)
#define FC_TEST_SERVER_IP FC_TEST_IP(203, 0, 113, 20)
#define FC_TEST_NAT_IP FC_TEST_IP(203, 0, 113, 100)
#define FC_TEST_CLIENT_PORT 49152
#define FC_TEST_NAT_PORT 51000
#define FC_TEST_SERVER_PORT 65000
#define FC_TEST_MTU 1536
#define FC_TEST_HIT_TIMEOUT (120 * HZ)
#define FC_TEST_LOOP_TIMEOUT (300 * HZ)
#define FC_TEST_LOOP_DST_IP FC_TEST_IP(192, 0, 2, 222)
#define FC_TEST_LOOP_DST_PORT 45678
#define FC_TEST_LOOP_QUEUE_THRESHOLD 16
#define FC_TEST_LOOP_RL_RATE 125000000
#define FC_TEST_LOOP_RL_LIMIT 250000
#define FC_TEST_NATC_LOOKUP 1
#define FC_TEST_FILL_RESCHED 32
#define FC_TEST_IP(a, b, c, d) \
	(((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

struct fc_test_flow {
	const char *name;
	rdpa_traffic_dir direction;
	rdpa_ip_flow_key_t key;
	rdd_ip_flow_t flow;
	uint8_t commands[FC_TEST_COMMAND_LIST_SIZE];
	bdmf_index handle;
	uint32_t table_index;
	uint16_t ip_delta;
	uint16_t l4_delta;
	bool table_index_valid;
	bool added;
};

struct fc_test_fill_state {
	bdmf_index *handles;
	unsigned int count;
	unsigned int added;
	unsigned int failed;
	unsigned int live;
	int first_error;
	int first_failed;
	u64 add_ns;
	u64 del_ns;
	unsigned int del_failed;
	int del_first_error;
	int del_first_failed;
	bool active;
	bool valid;
	bool sum_valid;
	unsigned int sum_entries;
	unsigned int sum_failed;
	int sum_first_error;
	int sum_first_failed;
	u64 sum_hits;
	u64 sum_bytes;
	u64 sum_ns;
};

extern uint8_t *NatCacheTableBase;
extern uint8_t *ContextTableBase;
extern bdmf_fastlock int_lock_irq;
extern uint8_t *ContextContTableBase;
extern volatile uint32_t result_regs_addr[];

static DEFINE_MUTEX(fc_test_lock);
static char fc_test_report[4096];
static size_t fc_test_report_len;
static struct fc_test_flow fc_test_hit;
static struct fc_test_fill_state fc_test_fill;
static const char *fc_test_hit_option = "";
static bool fc_test_loop_rate_limited;
static bool fc_test_loop_tx_only;
static bool fc_test_loop_no_rx;
static bool fc_test_wire_on;
static bool fc_test_wire_2g5 = true;
static bool fc_test_lan_rx_on;
static uint8_t fc_test_wire_mac[ETH_ALEN];
static uint32_t fc_test_wire_src, fc_test_wire_dst;
static unsigned int fc_test_wire_dport, fc_test_wire_port;
static bool fc_test_bad_on;
static unsigned int fc_test_bad_mode, fc_test_bad_seed;
static unsigned int fc_test_loop_variant;
static int fc_test_loop_threshold = FC_TEST_LOOP_QUEUE_THRESHOLD;
module_param_named(loop_threshold, fc_test_loop_threshold, int, 0444);
static bool fc_test_queue_counters;
static uint8_t fc_test_ingress_saved_value;
static bool fc_test_ingress_saved;
static void fc_test_hit_expired(struct work_struct *work);
static DECLARE_DELAYED_WORK(fc_test_hit_work, fc_test_hit_expired);

static void fc_test_log(const char *fmt, ...) __printf(1, 2);

static void fc_test_log(const char *fmt, ...)
{
	va_list args;

	if (fc_test_report_len >= sizeof(fc_test_report))
		return;
	va_start(args, fmt);
	fc_test_report_len += vscnprintf(fc_test_report + fc_test_report_len,
					 sizeof(fc_test_report) - fc_test_report_len, fmt, args);
	va_end(args);
}

static void fc_test_put_be16(uint8_t *p, uint16_t value)
{
	p[0] = value >> 8;
	p[1] = value;
}

static void fc_test_put_be32(uint8_t *p, uint32_t value)
{
	p[0] = value >> 24;
	p[1] = value >> 16;
	p[2] = value >> 8;
	p[3] = value;
}

static uint16_t fc_test_fold(uint32_t sum)
{
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return sum;
}

static uint16_t fc_test_delta16(uint16_t old_value, uint16_t new_value)
{
	return fc_test_fold((uint16_t)~old_value + new_value);
}

static void fc_test_checksum_deltas(uint32_t old_ip, uint32_t new_ip,
				    uint16_t old_port, uint16_t new_port,
				    uint16_t *ip_delta, uint16_t *l4_delta)
{
	uint16_t address_delta;
	uint16_t port_delta;

	address_delta = fc_test_fold(fc_test_delta16(old_ip >> 16, new_ip >> 16) +
				     fc_test_delta16(old_ip, new_ip));
	port_delta = fc_test_delta16(old_port, new_port);
	*ip_delta = fc_test_fold((uint16_t)~address_delta + 0x100);
	*l4_delta = (uint16_t)~fc_test_fold(address_delta + port_delta);
}

static void fc_test_set_mac(uint8_t *commands, size_t offset, uint8_t last)
{
	commands[offset] = 0x02;
	commands[offset + 5] = last;
}

static void fc_test_build_us(struct fc_test_flow *test)
{
	static const uint8_t prefix[] = { 0x28, 0x44, 0x01, 0x00, 0xff, 0xff };
	static const uint8_t suffix[] = { 0x08, 0x00, 0xa8, 0x00, 0x00, 0x08,
					      0x68, 0xc3, 0x00, 0x00 };

	memcpy(test->commands, prefix, sizeof(prefix));
	fc_test_set_mac(test->commands, 6, 0x11);
	fc_test_set_mac(test->commands, 12, 0x12);
	memcpy(test->commands + 18, suffix, sizeof(suffix));
	fc_test_put_be32(test->commands + 28, FC_TEST_NAT_IP);
	fc_test_put_be32(test->commands + 32, FC_TEST_SERVER_IP);
	fc_test_put_be16(test->commands + 36, FC_TEST_NAT_PORT);
	fc_test_put_be16(test->commands + 38, FC_TEST_SERVER_PORT);
	fc_test_checksum_deltas(FC_TEST_CLIENT_IP, FC_TEST_NAT_IP,
				FC_TEST_CLIENT_PORT, FC_TEST_NAT_PORT,
				&test->ip_delta, &test->l4_delta);
}

static void fc_test_build_ds(struct fc_test_flow *test)
{
	static const uint8_t prefix[] = { 0x08, 0x45, 0x01, 0x00, 0xff, 0xff };
	static const uint8_t suffix[] = { 0x24, 0x00, 0x00, 0x00, 0x08, 0x00,
					      0xa8, 0x00, 0x00, 0x08, 0x69, 0x02,
					      0x00, 0x00 };

	memcpy(test->commands, prefix, sizeof(prefix));
	fc_test_set_mac(test->commands, 6, 0x21);
	fc_test_set_mac(test->commands, 12, 0x22);
	memcpy(test->commands + 18, suffix, sizeof(suffix));
	fc_test_put_be32(test->commands + 32, FC_TEST_CLIENT_IP);
	fc_test_put_be16(test->commands + 36, FC_TEST_SERVER_PORT);
	fc_test_put_be16(test->commands + 38, FC_TEST_CLIENT_PORT);
	fc_test_checksum_deltas(FC_TEST_NAT_IP, FC_TEST_CLIENT_IP,
				FC_TEST_NAT_PORT, FC_TEST_CLIENT_PORT,
				&test->ip_delta, &test->l4_delta);
}

static void fc_test_finish_commands(struct fc_test_flow *test)
{
	test->commands[40] = 0xb0;
	test->commands[41] = 0xa0;
	fc_test_put_be16(test->commands + 42, test->ip_delta);
	/*
	 * 0xb, then the offset of the sum from the IP header: 36 in TCP. In UDP 26 with the top bit
	 * set, as on the stock firmware: a sum of 0 means no sum and stays 0.
	 */
	test->commands[44] = test->key.prot == IPPROTO_UDP ? 0xb9 : 0xb2;
	test->commands[45] = test->key.prot == IPPROTO_UDP ? 0xa0 : 0x40;
	fc_test_put_be16(test->commands + 46, test->l4_delta);
}

static void fc_test_init_flow(struct fc_test_flow *test, rdpa_traffic_dir direction)
{
	RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_DTS *context;

	test->direction = direction;
	test->name = direction == rdpa_dir_ds ? "DS" : "US";
	test->flow.lookup_entry = &test->key;
	test->key.prot = IPPROTO_TCP;
	test->key.src_ip.family = bdmf_ip_family_ipv4;
	test->key.dst_ip.family = bdmf_ip_family_ipv4;

	context = &test->flow.context_entry.fc_ucast_flow_context_entry;
	context->is_routed = 1;
	context->drop = 1;
	context->mtu = FC_TEST_MTU;
	context->command_list_length_64 = FC_TEST_COMMAND_LIST_SIZE / 8;

	if (direction == rdpa_dir_us) {
		test->key.src_ip.addr.ipv4 = FC_TEST_CLIENT_IP;
		test->key.dst_ip.addr.ipv4 = FC_TEST_SERVER_IP;
		test->key.src_port = FC_TEST_CLIENT_PORT;
		test->key.dst_port = FC_TEST_SERVER_PORT;
		test->key.lookup_port = BL_LILAC_RDD_LAN0_BRIDGE_PORT;
		context->egress_phy = rdd_egress_phy_eth_wan;
		test->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port = RDD_EMAC_ID_3;
		fc_test_build_us(test);
	} else {
		test->key.src_ip.addr.ipv4 = FC_TEST_SERVER_IP;
		test->key.dst_ip.addr.ipv4 = FC_TEST_NAT_IP;
		test->key.src_port = FC_TEST_SERVER_PORT;
		test->key.dst_port = FC_TEST_NAT_PORT;
		test->key.lookup_port = BL_LILAC_RDD_WAN1_BRIDGE_PORT;
		context->egress_phy = rdd_egress_phy_eth_lan;
		test->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port = RDD_EMAC_ID_0;
		fc_test_build_ds(test);
	}
	fc_test_finish_commands(test);
	memcpy(context->command_list, test->commands, sizeof(test->commands));
}

static void fc_test_build_loop(struct fc_test_flow *test)
{
	static const uint8_t dst_mac[ETH_ALEN] = { 0x02, 0x00, 0x00, 0xfc, 0x22, 0x22 };
	static const uint8_t src_mac[ETH_ALEN] = { 0x02, 0x00, 0x00, 0xfc, 0x11, 0x11 };

	memcpy(test->commands + 6, dst_mac, sizeof(dst_mac));
	memcpy(test->commands + 12, src_mac, sizeof(src_mac));
	fc_test_put_be32(test->commands + 32, FC_TEST_LOOP_DST_IP);
	fc_test_put_be16(test->commands + 36, test->key.src_port);
	fc_test_put_be16(test->commands + 38, FC_TEST_LOOP_DST_PORT);
	fc_test_checksum_deltas(test->key.dst_ip.addr.ipv4, FC_TEST_LOOP_DST_IP,
				test->key.dst_port, FC_TEST_LOOP_DST_PORT,
				&test->ip_delta, &test->l4_delta);
	fc_test_finish_commands(test);
	memcpy(test->flow.context_entry.fc_ucast_flow_context_entry.command_list,
	       test->commands, sizeof(test->commands));
}

/*
 * A list that sends the frame to a socket of the switch: addresses and port rewritten, the Broadcom
 * tag with the port in its mask. Test only.
 */
static void fc_test_build_wire(struct fc_test_flow *test)
{
	static const uint8_t prefix[] = { 0x08, 0x45, 0x01, 0x00, 0xff, 0xff };
	static const uint8_t src_mac[ETH_ALEN] = { 0x02, 0x00, 0x00, 0xfc, 0x11, 0x11 };
	static const uint8_t suffix[] = { 0x08, 0x00, 0xa8, 0x00, 0x00, 0x08, 0x68, 0xc3, 0x00, 0x00 };
	uint8_t *c = test->commands;
	uint32_t old_src = test->key.src_ip.addr.ipv4, old_dst = test->key.dst_ip.addr.ipv4;
	uint16_t addr, port;

	memset(c, 0, FC_TEST_COMMAND_LIST_SIZE);
	memcpy(c, prefix, sizeof(prefix));
	memcpy(c + 6, fc_test_wire_mac, ETH_ALEN);
	memcpy(c + 12, src_mac, ETH_ALEN);
	c[18] = 0x24;
	c[21] = 1 << fc_test_wire_port;
	memcpy(c + 22, suffix, sizeof(suffix));
	fc_test_put_be32(c + 32, fc_test_wire_src);
	fc_test_put_be32(c + 36, fc_test_wire_dst);
	fc_test_put_be16(c + 40, test->key.src_port);
	fc_test_put_be16(c + 42, fc_test_wire_dport);
	addr = fc_test_fold(fc_test_delta16(old_src >> 16, fc_test_wire_src >> 16) +
			    fc_test_delta16(old_src, fc_test_wire_src) +
			    fc_test_delta16(old_dst >> 16, fc_test_wire_dst >> 16) +
			    fc_test_delta16(old_dst, fc_test_wire_dst));
	port = fc_test_delta16(test->key.dst_port, fc_test_wire_dport);
	c[44] = 0xb0;
	c[45] = 0xa0;
	fc_test_put_be16(c + 46, fc_test_fold((uint16_t)~addr + 0x100));
	c[48] = test->key.prot == IPPROTO_UDP ? 0xb9 : 0xb2;
	c[49] = test->key.prot == IPPROTO_UDP ? 0xa0 : 0x40;
	fc_test_put_be16(c + 50, (uint16_t)~fc_test_fold(addr + port));
	memcpy(test->flow.context_entry.fc_ucast_flow_context_entry.command_list, c,
	       FC_TEST_COMMAND_LIST_SIZE);
	test->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port =
		RDD_EMAC_ID_0 + fc_test_wire_port;
}

/* Lists meant to be wrong, to see what the Runner does with them. Test only. */
static void fc_test_bad_list(struct fc_test_flow *test)
{
	uint8_t *c = test->commands;
	unsigned int i, from = FC_TEST_COMMAND_LIST_SIZE;
	u32 x = fc_test_bad_seed * 2654435761U + 1;

	switch (fc_test_bad_mode) {
	case 0:		/* all random */
		from = 0;
		break;
	case 1:		/* the Ethernet part stays */
		from = 24;
		break;
	case 2:		/* only the continuation is random */
		from = 36;
		break;
	case 3:
		memset(c, 0xff, FC_TEST_COMMAND_LIST_SIZE);
		break;
	case 4:
		memset(c, 0, FC_TEST_COMMAND_LIST_SIZE);
		break;
	case 5:		/* the address write asks for 255 words */
		c[29] = 0xff;
		break;
	case 6:		/* the TTL command with wild arguments */
		c[25] = 0xff;
		c[26] = 0xff;
		c[27] = 0xff;
		break;
	case 7:		/* the header command with wild lengths */
		c[1] = 0xff;
		c[2] = 0xff;
		c[3] = 0xff;
		break;
	case 8:		/* the L4 sum 255 bytes past the IP header */
		c[44] = 0xbf;
		c[45] = 0xf0;
		break;
	case 9:		/* the IP sum 255 bytes past the IP header */
		c[40] = 0xbf;
		c[41] = 0xf0;
		break;
	}
	for (i = from; i < FC_TEST_COMMAND_LIST_SIZE; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		c[i] = x;
	}
	memcpy(test->flow.context_entry.fc_ucast_flow_context_entry.command_list, c,
	       FC_TEST_COMMAND_LIST_SIZE);
}

static bool fc_test_key_equal(const rdpa_ip_flow_key_t *a, const rdpa_ip_flow_key_t *b)
{
	return a->prot == b->prot && a->lookup_port == b->lookup_port &&
	       a->tcp_pure_ack == b->tcp_pure_ack && a->src_port == b->src_port &&
	       a->dst_port == b->dst_port && a->src_ip.family == b->src_ip.family &&
	       a->dst_ip.family == b->dst_ip.family &&
	       a->src_ip.addr.ipv4 == b->src_ip.addr.ipv4 &&
	       a->dst_ip.addr.ipv4 == b->dst_ip.addr.ipv4;
}

static void fc_test_step(struct fc_test_flow *test, const char *name, int rc, bool pass)
{
	fc_test_log("%s %-24s %s rc=%d\n", test->name, name, pass ? "PASS" : "FAIL", rc);
}

static int fc_test_run_one(struct fc_test_flow *test)
{
	rdd_ip_flow_t query = { .lookup_entry = &test->key };
	rdd_fc_context_t context = {};
	rdd_fc_context_t stats = {};
	rdpa_ip_flow_key_t key = {};
	bdmf_index found = -1;
	bdmf_index found_handle = -1;
	uint32_t connections = 0;
	bool pass = true;
	int rc;

	rc = rdd_connection_entry_search(&query, test->direction, &found);
	fc_test_step(test, "search_before_add", rc, rc == BDMF_ERR_NOENT);
	if (rc != BDMF_ERR_NOENT)
		return -EBUSY;

	rc = rdd_connection_entry_add(&test->flow, test->direction);
	test->added = rc == BDMF_ERR_OK;
	test->handle = test->flow.xo_entry_index;
	fc_test_step(test, "add", rc, test->added);
	fc_test_log("%s handle=%u\n", test->name, (unsigned int)test->handle);
	if (!test->added)
		return -EIO;

	rc = rdd_connections_number_get(&connections);
	fc_test_step(test, "count_after_add", rc, rc == BDMF_ERR_OK && connections == 1);
	pass &= rc == BDMF_ERR_OK && connections == 1;

	rc = rdd_connection_entry_search(&query, test->direction, &found);
	fc_test_step(test, "search", rc, rc == BDMF_ERR_OK && found == test->handle);
	if (rc != BDMF_ERR_OK || found != test->handle)
		pass = false;
	fc_test_log("%s search_handle=%d\n", test->name, (int)found);

	rc = rdd_context_entry_get(test->handle, &context);
	fc_test_step(test, "context_get", rc, rc == BDMF_ERR_OK);
	if (rc != BDMF_ERR_OK) {
		pass = false;
		goto delete;
	}
	test->table_index = context.fc_ucast_flow_context_entry.connection_table_index;
	test->table_index_valid = true;
	{
		bool fields_pass = context.fc_ucast_flow_context_entry.valid == 1 &&
			context.fc_ucast_flow_context_entry.connection_direction == test->direction &&
			context.fc_ucast_flow_context_entry.command_list_length_64 == FC_TEST_COMMAND_LIST_SIZE / 8 &&
			context.fc_ucast_flow_context_entry.drop == 1 &&
			context.fc_ucast_flow_context_entry.mtu == FC_TEST_MTU;

		fc_test_log("%s context_fields=%s table_index=%u\n", test->name,
			    fields_pass ? "PASS" : "FAIL", test->table_index);
		if (!fields_pass)
			pass = false;
	}

	rc = memcmp(context.fc_ucast_flow_context_entry.command_list, test->commands,
		    sizeof(test->commands));
	fc_test_step(test, "command_list_104B", rc, rc == 0);
	if (rc)
		pass = false;
	fc_test_log("%s delta_ip=0x%04x delta_l4=0x%04x\n", test->name,
		    test->ip_delta, test->l4_delta);

	rc = rdd_connection_entry_get(test->direction, test->table_index, &key, &found_handle);
	fc_test_step(test, "connection_get", rc,
		     rc == BDMF_ERR_OK && found_handle == test->handle &&
		     fc_test_key_equal(&key, &test->key));
	if (rc != BDMF_ERR_OK || found_handle != test->handle ||
	    !fc_test_key_equal(&key, &test->key))
		pass = false;

	rc = rdd_context_entry_flwstat_get(test->handle, &stats);
	fc_test_step(test, "stats_zero", rc,
		     rc == BDMF_ERR_OK && stats.fc_ucast_flow_context_entry.flow_hits == 0 &&
		     stats.fc_ucast_flow_context_entry.flow_bytes == 0);
	if (rc != BDMF_ERR_OK || stats.fc_ucast_flow_context_entry.flow_hits ||
	    stats.fc_ucast_flow_context_entry.flow_bytes)
		pass = false;
	fc_test_log("%s hits=%u bytes=%u\n", test->name,
		    stats.fc_ucast_flow_context_entry.flow_hits,
		    stats.fc_ucast_flow_context_entry.flow_bytes);

delete:
	pr_info("bcm4908-rdp: fc_test %s delete handle=%u; Runner wait has no timeout\n",
		test->name, (unsigned int)test->handle);
	rc = rdd_connection_entry_delete(test->handle);
	fc_test_step(test, "delete", rc, rc == BDMF_ERR_OK);
	if (rc != BDMF_ERR_OK)
		pass = false;
	else
		test->added = false;

	rc = rdd_connection_entry_search(&query, test->direction, &found);
	fc_test_step(test, "search_after_delete", rc, rc == BDMF_ERR_NOENT);
	if (rc != BDMF_ERR_NOENT)
		pass = false;

	memset(&context, 0, sizeof(context));
	rc = rdd_context_entry_get(test->handle, &context);
	fc_test_step(test, "context_after_delete", rc, rc != BDMF_ERR_OK);
	if (rc == BDMF_ERR_OK)
		pass = false;

	if (test->table_index_valid) {
		memset(&key, 0, sizeof(key));
		rc = rdd_connection_entry_get(test->direction, test->table_index, &key,
					      &found_handle);
		fc_test_step(test, "get_after_delete", rc, rc == BDMF_ERR_NOENT);
		if (rc != BDMF_ERR_NOENT)
			pass = false;
	}

	rc = rdd_connections_number_get(&connections);
	fc_test_step(test, "count_after_delete", rc, rc == BDMF_ERR_OK && connections == 0);
	if (rc != BDMF_ERR_OK || connections)
		pass = false;
	return pass ? 0 : -EIO;
}

static int fc_test_run_locked(void)
{
	struct fc_test_flow flows[2] = {};
	uint32_t connections = 0;
	int rc;
	int i;

	fc_test_report_len = 0;
	fc_test_log("RDD lifecycle without traffic; TCP, drop=1, command_list=104 bytes\n");
	fc_test_log("US 198.51.100.10:49152 -> 203.0.113.20:65000; NAT 203.0.113.100:51000\n");
	fc_test_log("DS 203.0.113.20:65000 -> 203.0.113.100:51000; DNAT to 198.51.100.10:49152\n");
	rc = rdd_connections_number_get(&connections);
	fc_test_log("initial_connections=%u rc=%d\n", connections, rc);
	if (rc != BDMF_ERR_OK || connections) {
		fc_test_log("result=FAIL (active entries must be zero before the test)\n");
		return -EBUSY;
	}

	pr_info("bcm4908-rdp: fc_test starting; no test traffic is generated\n");
	fc_test_init_flow(&flows[0], rdpa_dir_us);
	fc_test_init_flow(&flows[1], rdpa_dir_ds);
	for (i = 0; i < 2; i++) {
		rc = fc_test_run_one(&flows[i]);
		if (rc)
			break;
	}
	fc_test_log("result=%s\n", rc ? "FAIL" : "PASS");
	pr_info("bcm4908-rdp: fc_test result=%s\n", rc ? "FAIL" : "PASS");
	return rc;
}

static bool fc_test_port_forbidden(unsigned int port)
{
	switch (port) {
	case 22:
	case 53:
	case 67:
	case 68:
	case 80:
	case 443:
		return true;
	default:
		return false;
	}
}

static RDD_SYSTEM_CONFIGURATION_DTS *fc_test_ds_system_config(void)
{
	return (RDD_SYSTEM_CONFIGURATION_DTS *)(DEVICE_ADDRESS(RUNNER_PRIVATE_0_OFFSET) +
						DS_SYSTEM_CONFIGURATION_ADDRESS);
}

static void fc_test_ingress_restore(void)
{
	if (!fc_test_ingress_saved)
		return;
	RDD_SYSTEM_CONFIGURATION_GLOBAL_INGRESS_CONFIG_WRITE(fc_test_ingress_saved_value,
							     fc_test_ds_system_config());
	fc_test_ingress_saved = false;
}

static int fc_test_loop_start(void)
{
	RDD_RATE_LIMIT_PARAMS budget = {
		.rate = FC_TEST_LOOP_RL_RATE,
		.limit = FC_TEST_LOOP_RL_LIMIT,
	};
	rdpa_emac_cfg_t cfg = {};
	int rc;

	rc = rdd_eth_tx_queue_config(BL_LILAC_RDD_EMAC_ID_0 + (fc_test_wire_on ? fc_test_wire_port : 0),
				     BL_LILAC_RDD_QUEUE_0,
				     fc_test_loop_threshold,
				     rdd_queue_profile_disabled, 0);
	if (rc != BL_LILAC_RDD_OK)
		return -EIO;

	if (fc_test_loop_rate_limited) {
		rc = rdd_emac_rate_limiter_config(RDD_RATE_LIMITER_EMAC_0, &budget);
		if (rc != BL_LILAC_RDD_OK)
			return -EIO;
		rc = rdd_emac_config(BL_LILAC_RDD_EMAC_ID_0, RDD_RATE_LIMITER_EMAC_0, 0);
		if (rc != BL_LILAC_RDD_OK)
			return -EIO;
	}

	rdp_emac0_up = true;
	mac_hwapi_init_emac(0);
	mac_hwapi_set_external_conf(0, 0);
	mac_hwapi_set_unimac_cfg(0, 1);
	mac_hwapi_get_configuration(0, &cfg);
	/* towards the switch the stock runs 2.5G, with bit 5 of its control register (as we do) */
	cfg.rate = fc_test_wire_on && fc_test_wire_2g5 ? rdpa_emac_rate_2_5g : rdpa_emac_rate_1g;
	cfg.full_duplex = 1;
	mac_hwapi_set_configuration(0, &cfg);
	switch (fc_test_loop_variant) {
	case 1:		/* the reset of set_loopback() without its loopback bit */
		mac_hwapi_set_loopback(0, MAC_LPBK_NONE);
		mac_hwapi_set_rxtx_enable(0, 0, 1);
		break;
	case 2:		/* the loopback bit without the reset, receive off */
		UNIMAC_WRITE_FIELD(0, CMD, lcl_loop_ena, 1);
		mac_hwapi_set_rxtx_enable(0, 0, 1);
		break;
	case 3:		/* the loopback bit without the reset, receive on */
		UNIMAC_WRITE_FIELD(0, CMD, lcl_loop_ena, 1);
		mac_hwapi_set_rxtx_enable(0, 1, 1);
		break;
	default:
		if (!fc_test_loop_tx_only)
			mac_hwapi_set_loopback(0, MAC_LPBK_LOCAL);
		mac_hwapi_set_rxtx_enable(0, fc_test_lan_rx_on || (!fc_test_loop_tx_only && !fc_test_loop_no_rx), 1);
		break;
	}
	return 0;
}

static void fc_test_loop_stop(void)
{
	mac_hwapi_set_rxtx_enable(0, 0, 0);
	mac_hwapi_set_loopback(0, MAC_LPBK_NONE);
}

static int fc_test_fill_delete_locked(void)
{
	ktime_t start;
	unsigned int i, kept = 0;
	int rc;

	if (!fc_test_fill.active)
		return 0;
	fc_test_loop_stop();
	fc_test_fill.del_failed = 0;
	fc_test_fill.del_first_error = BDMF_ERR_OK;
	fc_test_fill.del_first_failed = -1;
	start = ktime_get();
	for (i = 0; i < fc_test_fill.live; i++) {
		rc = rdd_connection_entry_delete(fc_test_fill.handles[i]);
		if (rc != BDMF_ERR_OK) {
			if (!fc_test_fill.del_failed) {
				fc_test_fill.del_first_error = rc;
				fc_test_fill.del_first_failed = i;
			}
			fc_test_fill.del_failed++;
			fc_test_fill.handles[kept++] = fc_test_fill.handles[i];
		}
		if ((i & (FC_TEST_FILL_RESCHED - 1)) == FC_TEST_FILL_RESCHED - 1)
			cond_resched();
	}
	fc_test_fill.del_ns += ktime_to_ns(ktime_sub(ktime_get(), start));
	fc_test_fill.live = kept;
	if (!kept) {
		kvfree(fc_test_fill.handles);
		fc_test_fill.handles = NULL;
		fc_test_fill.active = false;
	}
	return kept ? fc_test_fill.del_first_error : 0;
}

static int fc_test_fill_add_locked(char *command)
{
	struct fc_test_flow flow;
	unsigned int a, b, c, d, e, f, g, h;
	unsigned int first_sport, dst_port, count;
	ktime_t start;
	uint8_t lookup_port;
	int consumed = 0;
	int rc;
	unsigned int i;

	if (fc_test_fill.active || fc_test_hit.added)
		return -EBUSY;
	if (sscanf(command, "hit fill %u.%u.%u.%u %u.%u.%u.%u %u %u udp %u %n",
		   &a, &b, &c, &d, &e, &f, &g, &h, &first_sport, &dst_port,
		   &count, &consumed) != 11 || !consumed || command[consumed])
		return -EINVAL;
	if (a > 255 || b > 255 || c > 255 || d > 255 ||
	    e > 255 || f > 255 || g > 255 || h > 255 ||
	    !count || count > RDD_FLOW_ENTRIES_SIZE || first_sport > 65535 ||
	    dst_port > 65535 || count - 1 > 65535 - first_sport ||
	    fc_test_port_forbidden(dst_port))
		return -EINVAL;
	for (i = 0; i < count; i++) {
		if (fc_test_port_forbidden(first_sport + i))
			return -EINVAL;
	}

	memset(&fc_test_fill, 0, sizeof(fc_test_fill));
	fc_test_fill.first_failed = -1;
	fc_test_fill.del_first_failed = -1;
	fc_test_fill.sum_first_failed = -1;
	fc_test_fill.handles = kvcalloc(count, sizeof(*fc_test_fill.handles), GFP_KERNEL);
	if (!fc_test_fill.handles)
		return -ENOMEM;
	rc = rdd_lookup_ports_mapping_table_get(BL_LILAC_RDD_WAN0_BRIDGE_PORT,
						&lookup_port);
	if (rc != BL_LILAC_RDD_OK) {
		rc = -EIO;
		goto free_handles;
	}
	if (lookup_port > TUPLE_PROTO_LOOKUP_PORT_F_MASK) {
		rc = -ERANGE;
		goto free_handles;
	}

	fc_test_loop_rate_limited = false;
	fc_test_loop_tx_only = true;
	fc_test_loop_no_rx = false;
	rc = fc_test_loop_start();
	if (rc)
		goto free_handles;
	fc_test_fill.active = true;
	fc_test_fill.valid = true;
	fc_test_fill.count = count;
	start = ktime_get();
	for (i = 0; i < count; i++) {
		memset(&flow, 0, sizeof(flow));
		fc_test_init_flow(&flow, rdpa_dir_ds);
		flow.key.prot = IPPROTO_UDP;
		flow.key.src_ip.addr.ipv4 = FC_TEST_IP(a, b, c, d);
		flow.key.dst_ip.addr.ipv4 = FC_TEST_IP(e, f, g, h);
		flow.key.src_port = first_sport + i;
		flow.key.dst_port = dst_port;
		flow.key.lookup_port = lookup_port;
		flow.flow.context_entry.fc_ucast_flow_context_entry.drop = 0;
		fc_test_build_loop(&flow);
		rc = rdd_connection_entry_add(&flow.flow, rdpa_dir_ds);
		if (rc == BDMF_ERR_OK) {
			fc_test_fill.handles[fc_test_fill.added++] = flow.flow.xo_entry_index;
		} else {
			if (!fc_test_fill.failed) {
				fc_test_fill.first_error = rc;
				fc_test_fill.first_failed = i;
			}
			fc_test_fill.failed++;
		}
		if ((i & (FC_TEST_FILL_RESCHED - 1)) == FC_TEST_FILL_RESCHED - 1)
			cond_resched();
	}
	fc_test_fill.add_ns = ktime_to_ns(ktime_sub(ktime_get(), start));
	fc_test_fill.live = fc_test_fill.added;
	schedule_delayed_work(&fc_test_hit_work, FC_TEST_LOOP_TIMEOUT);
	pr_info("bcm4908-rdp: fc_test fill added=%u failed=%u first_error=%d first_failed=%d add_ns=%llu\n",
		fc_test_fill.added, fc_test_fill.failed, fc_test_fill.first_error,
		fc_test_fill.first_failed, fc_test_fill.add_ns);
	return 0;

free_handles:
	kvfree(fc_test_fill.handles);
	fc_test_fill.handles = NULL;
	return rc;
}

static int fc_test_fill_sum_locked(void)
{
	ktime_t start;
	unsigned int i;
	int rc;

	if (!fc_test_fill.active)
		return -EBUSY;
	fc_test_fill.sum_valid = false;
	fc_test_fill.sum_entries = fc_test_fill.live;
	fc_test_fill.sum_failed = 0;
	fc_test_fill.sum_first_error = BDMF_ERR_OK;
	fc_test_fill.sum_first_failed = -1;
	fc_test_fill.sum_hits = 0;
	fc_test_fill.sum_bytes = 0;
	start = ktime_get();
	for (i = 0; i < fc_test_fill.live; i++) {
		rdd_fc_context_t stats = {};

		rc = rdd_context_entry_flwstat_get(fc_test_fill.handles[i], &stats);
		if (rc == BDMF_ERR_OK) {
			fc_test_fill.sum_hits += stats.fc_ucast_flow_context_entry.flow_hits;
			fc_test_fill.sum_bytes += stats.fc_ucast_flow_context_entry.flow_bytes;
		} else {
			if (!fc_test_fill.sum_failed) {
				fc_test_fill.sum_first_error = rc;
				fc_test_fill.sum_first_failed = i;
			}
			fc_test_fill.sum_failed++;
		}
		if ((i & (FC_TEST_FILL_RESCHED - 1)) == FC_TEST_FILL_RESCHED - 1)
			cond_resched();
	}
	fc_test_fill.sum_ns = ktime_to_ns(ktime_sub(ktime_get(), start));
	fc_test_fill.sum_valid = true;
	return 0;
}

static int fc_test_hit_delete_locked(void)
{
	int rc;

	if (!strcmp(fc_test_hit_option, "loop"))
		fc_test_loop_stop();
	if (!fc_test_hit.added) {
		fc_test_ingress_restore();
		return 0;
	}
	rc = rdd_connection_entry_delete(fc_test_hit.handle);
	fc_test_ingress_restore();
	if (rc == BDMF_ERR_OK) {
		fc_test_hit.added = false;
		fc_test_hit.table_index_valid = false;
	}
	return rc;
}

static void fc_test_hit_expired(struct work_struct *work)
{
	int rc;

	mutex_lock(&fc_test_lock);
	if (fc_test_fill.active) {
		rc = fc_test_fill_delete_locked();
		if (!rc)
			pr_info("bcm4908-rdp: fc_test fill entries expired\n");
	} else {
		rc = fc_test_hit_delete_locked();
		if (!rc)
			pr_info("bcm4908-rdp: fc_test hit entry expired\n");
	}
	if (rc)
		schedule_delayed_work(&fc_test_hit_work, HZ);
	mutex_unlock(&fc_test_lock);
}

static int fc_test_hit_add_locked(char *command)
{
	unsigned int a, b, c, d, e, f, g, h;
	unsigned int src_port, dst_port;
	char protocol[4];
	const char *option;
	uint8_t lookup_port;
	int consumed = 0;
	int rc;

	if (fc_test_hit.added || fc_test_fill.active)
		return -EBUSY;
	fc_test_loop_rate_limited = false;
	fc_test_loop_tx_only = false;
	fc_test_loop_no_rx = false;
	fc_test_bad_on = false;
	fc_test_loop_variant = 0;
	fc_test_wire_on = false;
	if (sscanf(command, "hit add %u.%u.%u.%u %u.%u.%u.%u %u %u %3s %n",
		   &a, &b, &c, &d, &e, &f, &g, &h, &src_port, &dst_port,
		   protocol, &consumed) != 11 || !consumed ||
	    (strcmp(protocol, "udp") && strcmp(protocol, "tcp")))
		return -EINVAL;
	option = command + consumed;
	if (!strcmp(option, ""))
		fc_test_hit_option = "";
	else if (!strcmp(option, "trap"))
		fc_test_hit_option = "trap";
	else if (!strcmp(option, "fullfc"))
		fc_test_hit_option = "fullfc";
	else if (!strcmp(option, "nodrop"))
		fc_test_hit_option = "nodrop";
	else if (!strcmp(option, "loop") || !strcmp(option, "looprl") || !strcmp(option, "looptx") ||
		 !strcmp(option, "loopnorx")) {
		fc_test_loop_no_rx = !strcmp(option, "loopnorx");
		fc_test_loop_rate_limited = !strcmp(option, "looprl");
		fc_test_loop_tx_only = !strcmp(option, "looptx");
		fc_test_hit_option = "loop";
	} else if (!strncmp(option, "wire:", 5)) {
		unsigned int s1, s2, s3, s4, d1, d2, d3, d4;

		if (sscanf(option, "wire:%2hhx%2hhx%2hhx%2hhx%2hhx%2hhx:%u.%u.%u.%u:%u.%u.%u.%u:%u:%u",
			   &fc_test_wire_mac[0], &fc_test_wire_mac[1], &fc_test_wire_mac[2],
			   &fc_test_wire_mac[3], &fc_test_wire_mac[4], &fc_test_wire_mac[5],
			   &s1, &s2, &s3, &s4, &d1, &d2, &d3, &d4, &fc_test_wire_dport,
			   &fc_test_wire_port) != 16 || fc_test_wire_port > 3)
			return -EINVAL;
		fc_test_wire_src = FC_TEST_IP(s1, s2, s3, s4);
		fc_test_wire_dst = FC_TEST_IP(d1, d2, d3, d4);
		fc_test_wire_on = true;
		fc_test_loop_tx_only = true;
		fc_test_hit_option = "loop";
	} else if (sscanf(option, "bad%u:%u", &fc_test_bad_mode, &fc_test_bad_seed) == 2) {
		fc_test_bad_on = true;
		fc_test_loop_tx_only = true;
		fc_test_hit_option = "loop";
	} else if (sscanf(option, "loopv%u", &fc_test_loop_variant) == 1) {
		fc_test_loop_tx_only = true;
		fc_test_hit_option = "loop";
	} else
		return -EINVAL;
	if (a > 255 || b > 255 || c > 255 || d > 255 ||
	    e > 255 || f > 255 || g > 255 || h > 255 ||
	    src_port > 65535 || dst_port > 65535 ||
	    fc_test_port_forbidden(src_port) || fc_test_port_forbidden(dst_port))
		return -EINVAL;
	if (!strcmp(fc_test_hit_option, "loop") && !fc_test_wire_on &&
	    (a != 10 || b != 60 || c != 0 || d != 2 ||
	     e != 10 || f != 60 || g != 0 || h != 1 ||
	     src_port != 40000 || dst_port != 40001))
		return -EINVAL;

	rc = rdd_lookup_ports_mapping_table_get(BL_LILAC_RDD_WAN0_BRIDGE_PORT,
						&lookup_port);
	if (rc != BL_LILAC_RDD_OK)
		return -EIO;
	if (lookup_port > TUPLE_PROTO_LOOKUP_PORT_F_MASK)
		return -ERANGE;

	memset(&fc_test_hit, 0, sizeof(fc_test_hit));
	fc_test_init_flow(&fc_test_hit, rdpa_dir_ds);
	fc_test_hit.key.prot = strcmp(protocol, "tcp") ? IPPROTO_UDP : IPPROTO_TCP;
	fc_test_hit.key.src_ip.addr.ipv4 = FC_TEST_IP(a, b, c, d);
	fc_test_hit.key.dst_ip.addr.ipv4 = FC_TEST_IP(e, f, g, h);
	fc_test_hit.key.src_port = src_port;
	fc_test_hit.key.dst_port = dst_port;
	fc_test_hit.key.lookup_port = lookup_port;
	if (!strcmp(fc_test_hit_option, "nodrop"))
		fc_test_hit.flow.context_entry.fc_ucast_flow_context_entry.drop = 0;
	if (!strcmp(fc_test_hit_option, "loop")) {
		fc_test_hit.flow.context_entry.fc_ucast_flow_context_entry.drop = 0;
		fc_test_build_loop(&fc_test_hit);
		if (fc_test_bad_on)
			fc_test_bad_list(&fc_test_hit);
		if (fc_test_wire_on)
			fc_test_build_wire(&fc_test_hit);
		rc = fc_test_loop_start();
		if (rc)
			return rc;
	}
	if (!strcmp(fc_test_hit_option, "fullfc")) {
		uint8_t value;

		RDD_SYSTEM_CONFIGURATION_GLOBAL_INGRESS_CONFIG_READ(value, fc_test_ds_system_config());
		fc_test_ingress_saved_value = value;
		fc_test_ingress_saved = true;
		value |= 1 << GLOBAL_INGRESS_CONFIG_FULL_FLOW_CACHE_MODE;
		RDD_SYSTEM_CONFIGURATION_GLOBAL_INGRESS_CONFIG_WRITE(value, fc_test_ds_system_config());
	}

	rc = rdd_connection_entry_add(&fc_test_hit.flow, rdpa_dir_ds);
	if (rc != BDMF_ERR_OK) {
		if (!strcmp(fc_test_hit_option, "loop"))
			fc_test_loop_stop();
		fc_test_ingress_restore();
		return rc;
	}
	fc_test_hit.handle = fc_test_hit.flow.xo_entry_index;
	fc_test_hit.table_index =
		fc_test_hit.flow.context_entry.fc_ucast_flow_context_entry.connection_table_index;
	fc_test_hit.table_index_valid = true;
	fc_test_hit.added = true;
	if (!strcmp(fc_test_hit_option, "trap")) {
		RDD_NATC_CONTEXT_ENTRY_UNION_DTS *entry;

		entry = &((RDD_NATC_CONTEXT_TABLE_DTS *)ContextTableBase)->entry[fc_test_hit.table_index];
		RDD_FC_NATC_UCAST_FLOW_CONTEXT_ENTRY_IS_HIT_TRAP_WRITE(1, entry);
	}
	schedule_delayed_work(&fc_test_hit_work,
			      !strcmp(fc_test_hit_option, "loop") ? FC_TEST_LOOP_TIMEOUT : FC_TEST_HIT_TIMEOUT);
	pr_info("bcm4908-rdp: fc_test hit add handle=%u table=%u lookup_port=%u\n",
		(unsigned int)fc_test_hit.handle, fc_test_hit.table_index, lookup_port);
	if (!strcmp(fc_test_hit_option, "loop"))
		pr_info("bcm4908-rdp: fc_test EMAC 0 loop; reboot is required to fully restore its queue and MAC\n");
	return 0;
}

static void fc_test_hit_dump(struct seq_file *s, const char *name, const void *ptr, size_t len)
{
	const uint8_t *p = ptr;
	uint8_t value;
	size_t i;

	seq_printf(s, "%s:", name);
	for (i = 0; i < len; i++) {
		MREAD_8(p + i, value);
		seq_printf(s, "%s%02x", i % 16 ? " " : "\n  ", value);
	}
	seq_putc(s, '\n');
}

static void fc_test_fill_show(struct seq_file *s)
{
	if (!fc_test_fill.valid)
		return;
	seq_printf(s, "fill: added %u failed %u first_error %d at %d add_ns %llu del_ns %llu\n",
		   fc_test_fill.added, fc_test_fill.failed, fc_test_fill.first_error,
		   fc_test_fill.first_failed, fc_test_fill.add_ns, fc_test_fill.del_ns);
	if (fc_test_fill.active)
		seq_printf(s, "fill_status: active live %u requested %u\n",
			   fc_test_fill.live, fc_test_fill.count);
	if (fc_test_fill.del_failed)
		seq_printf(s, "fill_delete: failed %u first_error %d at %d\n",
			   fc_test_fill.del_failed, fc_test_fill.del_first_error,
			   fc_test_fill.del_first_failed);
	if (fc_test_fill.sum_valid)
		seq_printf(s, "fillsum: entries %u hits %llu bytes %llu failed %u first_error %d at %d read_ns %llu ns_per_entry %llu\n",
			   fc_test_fill.sum_entries, fc_test_fill.sum_hits, fc_test_fill.sum_bytes,
			   fc_test_fill.sum_failed, fc_test_fill.sum_first_error,
			   fc_test_fill.sum_first_failed, fc_test_fill.sum_ns,
			   fc_test_fill.sum_entries ? fc_test_fill.sum_ns / fc_test_fill.sum_entries : 0);
}

static void fc_test_hit_show(struct seq_file *s)
{
	uint8_t *sram = (uint8_t *)DEVICE_ADDRESS(RUNNER_PRIVATE_0_OFFSET);
	RDD_FC_GLOBAL_CFG_ENTRY_DTS fc_cfg = {};
	uint32_t result[18] = {}, config = 0, global_register = 0;
	uint8_t ingress = 0;
	unsigned int i;
	RDD_NAT_CACHE_LKP_ENTRY_DTS key;
	RDD_NATC_CONTEXT_ENTRY_UNION_DTS *context;
	unsigned long flags;
	uint32_t hits = 0, bytes = 0;
	const char *source;
	int rc;

	if (!fc_test_hit.added) {
		seq_puts(s, "hit: inactive\n");
		return;
	}
	if (!fc_test_hit.table_index_valid) {
		seq_printf(s, "hit: active handle=%u, table index unavailable\n",
			   (unsigned int)fc_test_hit.handle);
		return;
	}

	memcpy(&key, &((RDD_NAT_CACHE_TABLE_DTS *)NatCacheTableBase)->entry[
	       fc_test_hit.table_index], sizeof(key));
	bdmf_fastlock_lock_irq(&int_lock_irq, flags);
	rc = rdd_nat_cache_submit_command(FC_TEST_NATC_LOOKUP, (uint32_t *)&key,
					  &hits, &bytes);
	if (rc == BDMF_ERR_OK) {
		for (i = 0; i < ARRAY_SIZE(result); i++)
			READ_32(result_regs_addr[FC_TEST_NATC_LOOKUP] + i * 4, result[i]);
	}
	bdmf_fastlock_unlock_irq(&int_lock_irq, flags);
	if (rc == BDMF_ERR_OK) {
		source = "NATC";
	} else {
		context = &((RDD_NATC_CONTEXT_TABLE_DTS *)ContextTableBase)->entry[
			fc_test_hit.table_index];
		RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_FLOW_HITS_READ(hits, context);
		RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_FLOW_BYTES_READ(bytes, context);
		source = "DDR";
	}
	seq_printf(s, "hit: active handle=%u table=%u lookup_port=%u flow_hits=%u flow_bytes=%u source=%s natc_lookup_rc=%d\n",
		   (unsigned int)fc_test_hit.handle, fc_test_hit.table_index,
		   fc_test_hit.key.lookup_port, hits, bytes, source, rc);
	seq_printf(s, "option=%s\n", fc_test_hit_option[0] ? fc_test_hit_option : "none");
	if (!strcmp(fc_test_hit_option, "loop")) {
		u32 cmd;

		UNIMAC_READ32_REG(0, CMD, cmd);
		seq_printf(s, "loop rate_limiter=%s rate=%u limit=%u\n",
			   fc_test_loop_rate_limited ? "enabled" : "disabled",
			   FC_TEST_LOOP_RL_RATE, FC_TEST_LOOP_RL_LIMIT);
		seq_puts(s, "loop expected: dst 02:00:00:fc:22:22, src 02:00:00:fc:11:11, UDP 10.60.0.2:40000 -> 192.0.2.222:45678, TTL 63\n");
		seq_printf(s, "loop expected: delta_ip=0x%04x delta_l4=0x%04x, EMAC 0 CMD=0x%08x\n",
			   fc_test_hit.ip_delta, fc_test_hit.l4_delta, cmd);
	}
	if (rc == BDMF_ERR_OK) {
		seq_puts(s, "natc result registers:");
		for (i = 0; i < ARRAY_SIZE(result); i++)
			seq_printf(s, "%s%08x", i % 6 ? " " : "\n  ", result[i]);
		seq_putc(s, '\n');
	}
	fc_test_hit_dump(s, "context ddr",
			 &((RDD_NATC_CONTEXT_TABLE_DTS *)ContextTableBase)->entry[fc_test_hit.table_index],
			 sizeof(RDD_NATC_CONTEXT_ENTRY_UNION_DTS));
	fc_test_hit_dump(s, "continuation ddr",
			 &((RDD_CONTEXT_CONTINUATION_TABLE_DTS *)ContextContTableBase)->entry[fc_test_hit.table_index],
			 sizeof(RDD_CONTEXT_CONTINUATION_ENTRY_DTS));
	rdd_fc_global_cfg_get(&fc_cfg);
	RDD_SYSTEM_CONFIGURATION_GLOBAL_INGRESS_CONFIG_READ(ingress, fc_test_ds_system_config());
	MREAD_32(sram + DS_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS, config);
	MREAD_32(sram + DS_FAST_RUNNER_GLOBAL_REGISTERS_INIT_ADDRESS + 2 * sizeof(uint32_t), global_register);
	seq_printf(s, "fc_accel_mode=%u global_ingress_config=0x%02x continuation_base=0x%08x ds_r2=0x%08x\n",
		   fc_cfg.fc_accel_mode, ingress, config, global_register);
}

/* Where frames that left the CPU path go: buffers, the LAN queues, EMAC 0. */
static void fc_test_stat_show(struct seq_file *s)
{
	RDD_ETH_TX_QUEUES_TABLE_DTS *table = RDD_ETH_TX_QUEUES_TABLE_PTR();
	BL_LILAC_RDD_VARIOUS_COUNTERS_DTE various = {};
	DRV_BBH_TX_COUNTERS txc = {};
	DRV_BBH_RX_COUNTERS rxc = {};
	unsigned int e, q;
	u32 tx_mib = 0, rx_mib = 0;
	int rc;

	rdp_fpm_stats_show(s);
	for (e = 0; e < 5; e++) {
		for (q = 0; q < RDD_EMAC_NUMBER_OF_QUEUES; q++) {
			RDD_ETH_TX_QUEUE_DESCRIPTOR_DTS *d = &table->entry[e * RDD_EMAC_NUMBER_OF_QUEUES + q];
			uint16_t head, tail, in, out, threshold;

			RDD_ETH_TX_QUEUE_DESCRIPTOR_HEAD_PTR_READ(head, d);
			RDD_ETH_TX_QUEUE_DESCRIPTOR_TAIL_PTR_READ(tail, d);
			RDD_ETH_TX_QUEUE_DESCRIPTOR_INGRESS_PACKET_COUNTER_READ(in, d);
			RDD_ETH_TX_QUEUE_DESCRIPTOR_EGRESS_PACKET_COUNTER_READ(out, d);
			RDD_ETH_TX_QUEUE_DESCRIPTOR_PACKET_THRESHOLD_READ(threshold, d);
			if (in || out || threshold)
				seq_printf(s, "lan queue emac %u q%u: head 0x%04x tail 0x%04x in %u out %u threshold %u\n",
					   e, q, head, tail, in, out, threshold);
		}
	}
	for (q = 0; fc_test_queue_counters && q < RDD_EMAC_NUMBER_OF_QUEUES; q++) {
		rdpa_stat_1way_t st = {};

#if defined(LEGACY_RDP)
		rc = rdd_eth_tx_queue_get_status(BL_LILAC_RDD_EMAC_ID_0, q, &st);
#else
		rc = rdd_lan_vport_tx_queue_status_get(BL_LILAC_RDD_EMAC_ID_0, q, &st);
#endif
		if (rc || st.passed.packets || st.discarded.packets)
			seq_printf(s, "lan queue emac 0 q%u counters: rc %d passed %u discarded %u\n",
				   q, rc, st.passed.packets, st.discarded.packets);
	}
	{
		RDD_ETH_TX_MAC_TABLE_DTS *macs = RDD_ETH_TX_MAC_TABLE_PTR();
		RDD_ETH_TX_MAC_DESCRIPTOR_DTS *mac = &macs->entry[BL_LILAC_RDD_EMAC_ID_0];
		uint8_t egress, ingress, status, limiter;

		RDD_ETH_TX_MAC_DESCRIPTOR_EGRESS_COUNTER_READ(egress, mac);
		RDD_ETH_TX_MAC_DESCRIPTOR_INGRESS_COUNTER_READ(ingress, mac);
		RDD_ETH_TX_MAC_DESCRIPTOR_TX_QUEUES_STATUS_READ(status, mac);
		RDD_ETH_TX_MAC_DESCRIPTOR_RATE_LIMITER_ID_READ(limiter, mac);
		seq_printf(s, "emac 0 mac: egress %u ingress %u queues 0x%02x limiter %u\n",
			   egress, ingress, status, limiter);
		{
			u32 cmd = 0, mode = 0;

			UNIMAC_READ32_REG(0, CMD, cmd);
			UNIMAC_READ32_REG(0, MODE, mode);
			seq_printf(s, "emac 0 regs: cmd 0x%08x mode 0x%08x\n", cmd, mode);
		}
	}
	fi_bl_drv_bbh_tx_get_counters(DRV_BBH_EMAC_0, &txc);
	fi_bl_drv_bbh_rx_get_counters(DRV_BBH_EMAC_0, &rxc);
	UNIMAC_READ32_MIB(0, GTPKT, tx_mib);
	UNIMAC_READ32_MIB(0, GRPKT, rx_mib);
	seq_printf(s, "emac 0: bbh tx sram %u ddr %u dropped %u, bbh rx incoming %u, mib tx %u rx %u\n",
		   txc.tx_packets_from_sram, txc.tx_packets_from_ddr, txc.dropped_pd,
		   rxc.incoming_packets, tx_mib, rx_mib);
	rc = rdd_various_counters_get(rdpa_dir_ds, CONNECTION_ACTION_DROP_COUNTER_MASK |
				      LOCAL_SWITCHING_CONGESTION_COUNTER_MASK |
				      INVALID_SUBNET_IP_DROP_COUNTER_MASK |
				      DST_MAC_NON_ROUTER_DROP_COUNTER_MASK |
				      IP_VALIDATION_FILTER_DROP_COUNTER_MASK |
				      EMAC_LOOPBACK_DROP_COUNTER_MASK, 0, &various);
	seq_printf(s, "various ds rc=%d: connection action %u, non-router mac %u, invalid subnet %u, ip validation %u, emac loopback %u\n",
		   rc, various.connection_action_drop, various.dst_mac_non_router_drop,
		   various.invalid_subnet_ip_drop, various.ip_validation_filter_drop[0],
		   various.emac_loopback_drop);
}

/* How often each Runner core reports no active task. Status reads only, nothing is configured. */
#define FC_TEST_LOAD_ROUNDS 200000
#define FC_TEST_LOAD_IDLE BIT(21)

static u32 fc_test_load_idle[4];
static u64 fc_test_load_ns;
static bool fc_test_load_valid;

static void fc_test_load_run(void)
{
	u32 idle[4] = {};
	ktime_t start;
	unsigned int i;

	start = ktime_get();
	for (i = 0; i < FC_TEST_LOAD_ROUNDS; i++) {
		RUNNER_REGS_CFG_MAIN_PROFILING_STS v;

		RUNNER_REGS_0_CFG_MAIN_PROFILING_STS_READ(v);
		idle[0] += !!(*(u32 *)&v & FC_TEST_LOAD_IDLE);
		RUNNER_REGS_0_CFG_PICO_PROFILING_STS_READ(v);
		idle[1] += !!(*(u32 *)&v & FC_TEST_LOAD_IDLE);
		RUNNER_REGS_1_CFG_MAIN_PROFILING_STS_READ(v);
		idle[2] += !!(*(u32 *)&v & FC_TEST_LOAD_IDLE);
		RUNNER_REGS_1_CFG_PICO_PROFILING_STS_READ(v);
		idle[3] += !!(*(u32 *)&v & FC_TEST_LOAD_IDLE);
		if (!(i & 1023))
			cond_resched();
	}
	fc_test_load_ns = ktime_to_ns(ktime_sub(ktime_get(), start));
	memcpy(fc_test_load_idle, idle, sizeof(idle));
	fc_test_load_valid = true;
}

static void fc_test_load_show(struct seq_file *s)
{
	if (!fc_test_load_valid)
		return;
	seq_printf(s, "load: rounds %u ns %llu idle A main %u A pico %u B main %u B pico %u\n",
		   FC_TEST_LOAD_ROUNDS, fc_test_load_ns, fc_test_load_idle[0], fc_test_load_idle[1],
		   fc_test_load_idle[2], fc_test_load_idle[3]);
}

/*
 * Would the Runner write where a bad table address points? A pattern in the free top of the
 * reserved flow memory and in ordinary pages, the table addresses of the SRAM moved onto the
 * first one. Test only.
 */
#define FC_TEST_CANARY_OFFSET (20U << 20)
#define FC_TEST_CANARY_SIZE (12U << 20)
#define FC_TEST_CANARY_SHOWN 16

struct fc_test_canary_ptr {
	const char *name;
	uint32_t runner;
	uint32_t sram;
	uint32_t canary;
	uint32_t saved;
	bool moved;
};

static struct fc_test_canary_ptr fc_test_canary_ptrs[] = {
	{ "ds_cont", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS, 0U << 20 },
	{ "us_cont", RUNNER_PRIVATE_1_OFFSET, US_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS, 1U << 20 },
	{ "ds_ctx", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_TABLE_CONFIG_ADDRESS, 6U << 20 },
	{ "ds_conn", RUNNER_PRIVATE_0_OFFSET, DS_CONNECTION_TABLE_CONFIG_ADDRESS, 10U << 20 },
	{ "us_conn", RUNNER_PRIVATE_1_OFFSET, US_CONNECTION_TABLE_CONFIG_ADDRESS, 11U << 20 },
};

static struct {
	bool valid;
	u64 flow_bad;
	u64 ram_bad;
	u32 flow_off[FC_TEST_CANARY_SHOWN];
	u32 flow_val[FC_TEST_CANARY_SHOWN];
	u32 ram_off[FC_TEST_CANARY_SHOWN];
	u32 ram_val[FC_TEST_CANARY_SHOWN];
} fc_test_canary;
static u32 *fc_test_ram_canary;
static size_t fc_test_ram_words;
static uint32_t fc_test_acb_regs[8];
static uint8_t fc_test_acb[7];
static bool fc_test_acb_valid;
static int fc_test_acb_rc;

extern BL_LILAC_RDD_ERROR_DTE f_rdd_cpu_tx_send_message(LILAC_RDD_CPU_TX_MESSAGE_TYPE type,
							LILAC_RDD_RUNNER_INDEX_DTS runner,
							uint32_t private_offset, uint32_t p0,
							uint32_t p1, uint32_t p2,
							BL_LILAC_RDD_CPU_WAIT_DTE wait);

static inline u32 fc_test_canary_word(u32 offset)
{
	return offset ^ 0xa5c35a3c;
}

static u32 *fc_test_canary_base(void)
{
	return (u32 *)((u8 *)rdp_flow.virt + FC_TEST_CANARY_OFFSET);
}

static int fc_test_canary_cmd_locked(const char *cmd)
{
	u32 *flow = fc_test_canary_base();
	size_t i, words = FC_TEST_CANARY_SIZE / 4;
	unsigned int mb, n;
	volatile u32 sink = 0;

	if (FC_TEST_CANARY_OFFSET + FC_TEST_CANARY_SIZE > rdp_flow.size)
		return -ENOSPC;
	if (!strcmp(cmd, "fill")) {
		for (i = 0; i < words; i++) {
			flow[i] = fc_test_canary_word(i * 4);
			if (!(i & 0xfffff))
				cond_resched();
		}
		wmb();
		return 0;
	}
	if (sscanf(cmd, "ram %u", &mb) == 1) {
		vfree(fc_test_ram_canary);
		fc_test_ram_canary = NULL;
		fc_test_ram_words = 0;
		if (!mb)
			return 0;
		fc_test_ram_canary = vmalloc((size_t)mb << 20);
		if (!fc_test_ram_canary)
			return -ENOMEM;
		fc_test_ram_words = ((size_t)mb << 20) / 4;
		for (i = 0; i < fc_test_ram_words; i++) {
			fc_test_ram_canary[i] = fc_test_canary_word(i * 4);
			if (!(i & 0xfffff))
				cond_resched();
		}
		/* out of the caches: a write of the Runner goes to the RAM and would not show */
		for (i = 0; i < fc_test_ram_words; i++) {
			sink += fc_test_ram_canary[i];
			if (!(i & 0xfffff))
				cond_resched();
		}
		return 0;
	}
	if (!strncmp(cmd, "ptr ", 4)) {
		const char *name = cmd + 4;
		bool all = !strcmp(name, "all"), hit = false;

		for (n = 0; n < ARRAY_SIZE(fc_test_canary_ptrs); n++) {
			struct fc_test_canary_ptr *c = &fc_test_canary_ptrs[n];
			uint8_t *sram = (uint8_t *)DEVICE_ADDRESS(c->runner) + c->sram;

			if (!all && strcmp(name, c->name))
				continue;
			hit = true;
			if (!c->moved) {
				MREAD_32(sram, c->saved);
				c->moved = true;
			}
			MWRITE_32(sram, rdp_flow.phys + FC_TEST_CANARY_OFFSET + c->canary);
		}
		return hit ? 0 : -EINVAL;
	}
	if (!strcmp(cmd, "restore")) {
		for (n = 0; n < ARRAY_SIZE(fc_test_canary_ptrs); n++) {
			struct fc_test_canary_ptr *c = &fc_test_canary_ptrs[n];
			uint8_t *sram = (uint8_t *)DEVICE_ADDRESS(c->runner) + c->sram;

			if (c->moved)
				MWRITE_32(sram, c->saved);
			c->moved = false;
		}
		return 0;
	}
	if (!strcmp(cmd, "check")) {
		memset(&fc_test_canary, 0, sizeof(fc_test_canary));
		for (i = 0; i < words; i++) {
			u32 v = READ_ONCE(flow[i]);

			if (v != fc_test_canary_word(i * 4)) {
				if (fc_test_canary.flow_bad < FC_TEST_CANARY_SHOWN) {
					fc_test_canary.flow_off[fc_test_canary.flow_bad] = i * 4;
					fc_test_canary.flow_val[fc_test_canary.flow_bad] = v;
				}
				fc_test_canary.flow_bad++;
			}
			if (!(i & 0xfffff))
				cond_resched();
		}
		for (i = 0; i < fc_test_ram_words; i++) {
			sink += fc_test_ram_canary[i];
			if (!(i & 0xfffff))
				cond_resched();
		}
		for (i = 0; i < fc_test_ram_words; i++) {
			u32 v = READ_ONCE(fc_test_ram_canary[i]);

			if (v != fc_test_canary_word(i * 4)) {
				if (fc_test_canary.ram_bad < FC_TEST_CANARY_SHOWN) {
					fc_test_canary.ram_off[fc_test_canary.ram_bad] = i * 4;
					fc_test_canary.ram_val[fc_test_canary.ram_bad] = v;
				}
				fc_test_canary.ram_bad++;
			}
			if (!(i & 0xfffff))
				cond_resched();
		}
		fc_test_canary.valid = true;
		return 0;
	}
	return -EINVAL;
}

static void fc_test_canary_show(struct seq_file *s)
{
	u64 i;

	if (!fc_test_canary.valid)
		return;
	seq_printf(s, "canary: flow bad %llu ram bad %llu (ram %zu MB)\n", fc_test_canary.flow_bad,
		   fc_test_canary.ram_bad, fc_test_ram_words * 4 >> 20);
	for (i = 0; i < min_t(u64, fc_test_canary.flow_bad, FC_TEST_CANARY_SHOWN); i++)
		seq_printf(s, "canary flow +0x%06x = %08x\n", fc_test_canary.flow_off[i], fc_test_canary.flow_val[i]);
	for (i = 0; i < min_t(u64, fc_test_canary.ram_bad, FC_TEST_CANARY_SHOWN); i++)
		seq_printf(s, "canary ram +0x%08x = %08x\n", fc_test_canary.ram_off[i], fc_test_canary.ram_val[i]);
}

/* memory taken and never given back, for the memory watch of rdp_main.c. Test only. */
static int fc_test_leak(const char *cmd)
{
	unsigned int mb, i;

	if (sscanf(cmd, "%u", &mb) != 1)
		return -EINVAL;
	for (i = 0; i < mb; i++) {
		void *p = kmalloc(SZ_1M, GFP_KERNEL);

		if (!p)
			return -ENOMEM;
		memset(p, 0x5a, SZ_1M);
		cond_resched();
	}
	return 0;
}

/*
 * Flows entering from a socket of the switch. To EMAC 3: addresses and ports rewritten, no tag on the
 * way out. To another socket of the switch (lsw): the same with the tag of that socket.
 */
#define FC_TEST_US_SLOTS 4
static struct fc_test_flow fc_test_us[FC_TEST_US_SLOTS];

static int fc_test_us_add(const char *command)
{
	static const uint8_t us_prefix[] = { 0x28, 0x44, 0x01, 0x00, 0xff, 0xff };
	static const uint8_t lan_prefix[] = { 0x08, 0x45, 0x01, 0x00, 0xff, 0xff };
	static const uint8_t suffix[] = { 0x08, 0x00, 0xa8, 0x00, 0x00, 0x08, 0x68, 0xc3, 0x00, 0x00 };
	unsigned int a, b, c1, d, e, f, g, h, i, j, k, l, m, n, o, q;
	unsigned int sport, dport, newsport, newdport, lookup, sf2port = 0, tos = 0;
	uint32_t old_src, old_dst, new_src, new_dst;
	uint8_t mac[ETH_ALEN], smac[ETH_ALEN];
	/* ds: from the WAN socket to a socket of the switch, with the tag of that socket as lsw has it */
	bool ds = !strncmp(command, "ds ", 3);
	bool lsw = ds || !strncmp(command, "lsw", 3);
	struct fc_test_flow *flow = NULL;
	char protocol[4];
	unsigned int at;
	uint8_t *c;
	uint16_t addr, port;
	int rc, got;

	for (at = 0; at < FC_TEST_US_SLOTS && !flow; at++)
		if (!fc_test_us[at].added)
			flow = &fc_test_us[at];
	if (!flow)
		return -EBUSY;
	got = sscanf(command + 7, "%u.%u.%u.%u %u.%u.%u.%u %u %u %3s %2hhx%2hhx%2hhx%2hhx%2hhx%2hhx %2hhx%2hhx%2hhx%2hhx%2hhx%2hhx %u.%u.%u.%u %u.%u.%u.%u %u %u %u %u %x",
		     &a, &b, &c1, &d, &e, &f, &g, &h, &sport, &dport, protocol,
		     &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5],
		     &smac[0], &smac[1], &smac[2], &smac[3], &smac[4], &smac[5],
		     &i, &j, &k, &l, &m, &n, &o, &q, &newsport, &newdport, &lookup, &sf2port, &tos);
	if (got < 35 || lookup > TUPLE_PROTO_LOOKUP_PORT_F_MASK || sf2port > 7 || tos > 0x1ff)
		return -EINVAL;
	if (ds) {
		uint8_t wan_lookup = 0;

		if (rdd_lookup_ports_mapping_table_get(BL_LILAC_RDD_WAN0_BRIDGE_PORT, &wan_lookup) != BL_LILAC_RDD_OK)
			return -EIO;
		lookup = wan_lookup;
	}
	old_src = FC_TEST_IP(a, b, c1, d);
	old_dst = FC_TEST_IP(e, f, g, h);
	new_src = FC_TEST_IP(i, j, k, l);
	new_dst = FC_TEST_IP(m, n, o, q);

	memset(flow, 0, sizeof(*flow));
	fc_test_init_flow(flow, ds ? rdpa_dir_ds : rdpa_dir_us);
	flow->key.prot = strcmp(protocol, "tcp") ? IPPROTO_UDP : IPPROTO_TCP;
	flow->key.src_ip.addr.ipv4 = old_src;
	flow->key.dst_ip.addr.ipv4 = old_dst;
	flow->key.src_port = sport;
	flow->key.dst_port = dport;
	flow->key.lookup_port = lookup;
	flow->flow.context_entry.fc_ucast_flow_context_entry.drop = 0;
	flow->flow.context_entry.fc_ucast_flow_context_entry.tos = tos & 0xff;

	c = flow->commands;
	memset(c, 0, FC_TEST_COMMAND_LIST_SIZE);
	addr = fc_test_fold(fc_test_delta16(old_src >> 16, new_src >> 16) +
			    fc_test_delta16(old_src, new_src) +
			    fc_test_delta16(old_dst >> 16, new_dst >> 16) +
			    fc_test_delta16(old_dst, new_dst));
	port = fc_test_fold(fc_test_delta16(sport, newsport) + fc_test_delta16(dport, newdport));
	flow->ip_delta = fc_test_fold((uint16_t)~addr + 0x100);
	flow->l4_delta = (uint16_t)~fc_test_fold(addr + port);
	if (lsw) {
		memcpy(c, lan_prefix, sizeof(lan_prefix));
		memcpy(c + 6, mac, ETH_ALEN);
		memcpy(c + 12, smac, ETH_ALEN);
		c[18] = 0x24;
		c[21] = 1 << sf2port;
		memcpy(c + 22, suffix, sizeof(suffix));
		fc_test_put_be32(c + 32, new_src);
		fc_test_put_be32(c + 36, new_dst);
		fc_test_put_be16(c + 40, newsport);
		fc_test_put_be16(c + 42, newdport);
		c[44] = 0xb0;
		c[45] = 0xa0;
		fc_test_put_be16(c + 46, flow->ip_delta);
		c[48] = flow->key.prot == IPPROTO_UDP ? 0xb9 : 0xb2;
		c[49] = flow->key.prot == IPPROTO_UDP ? 0xa0 : 0x40;
		fc_test_put_be16(c + 50, flow->l4_delta);
		flow->flow.context_entry.fc_ucast_flow_context_entry.egress_phy = rdd_egress_phy_eth_lan;
		/* the tag decides the socket: the logical EMACs above 3 do not send */
		flow->flow.context_entry.fc_ucast_flow_context_eth_xtm_entry.egress_port =
			RDD_EMAC_ID_0 + min(sf2port, 3U);
		if (!READ_ONCE(rdp_lan_conduit)) {
			rc = rdd_eth_tx_queue_config(BL_LILAC_RDD_EMAC_ID_0 + min(sf2port, 3U), BL_LILAC_RDD_QUEUE_0,
						     fc_test_loop_threshold, rdd_queue_profile_disabled, 0);
			if (rc != BL_LILAC_RDD_OK)
				return -EIO;
		}
	} else {
		memcpy(c, us_prefix, sizeof(us_prefix));
		memcpy(c + 6, mac, ETH_ALEN);
		memcpy(c + 12, smac, ETH_ALEN);
		memcpy(c + 18, suffix, sizeof(suffix));
		fc_test_put_be32(c + 28, new_src);
		fc_test_put_be32(c + 32, new_dst);
		fc_test_put_be16(c + 36, newsport);
		fc_test_put_be16(c + 38, newdport);
		fc_test_finish_commands(flow);
	}
	memcpy(flow->flow.context_entry.fc_ucast_flow_context_entry.command_list, c, FC_TEST_COMMAND_LIST_SIZE);

	rc = rdd_connection_entry_add(&flow->flow, ds ? rdpa_dir_ds : rdpa_dir_us);
	if (rc != BDMF_ERR_OK)
		return rc;
	flow->handle = flow->flow.xo_entry_index;
	flow->added = true;
	if (tos >> 8) {
		RDD_NATC_CONTEXT_ENTRY_UNION_DTS *entry;

		entry = &((RDD_NATC_CONTEXT_TABLE_DTS *)ContextTableBase)->entry[flow->flow.context_entry.fc_ucast_flow_context_entry.connection_table_index];
		RDD_FC_NATC_UCAST_FLOW_CONTEXT_ENTRY_IS_TOS_MANGLE_WRITE(1, entry);
	}
	pr_info("bcm4908-rdp: fc_test %.3s add handle=%u lookup_port=%u\n", command, (unsigned int)flow->handle, lookup);
	return 0;
}

static int fc_test_us_del(void)
{
	unsigned int at;
	int rc, err = 0;

	for (at = 0; at < FC_TEST_US_SLOTS; at++) {
		if (!fc_test_us[at].added)
			continue;
		rc = rdd_connection_entry_delete(fc_test_us[at].handle);
		if (rc != BDMF_ERR_OK)
			err = rc;
		else
			fc_test_us[at].added = false;
	}
	return err;
}

static void fc_test_us_show(struct seq_file *s)
{
	unsigned int at;

	for (at = 0; at < FC_TEST_US_SLOTS; at++) {
		rdd_fc_context_t stats = {};
		int rc;

		if (!fc_test_us[at].added)
			continue;
		rc = rdd_context_entry_flwstat_get(fc_test_us[at].handle, &stats);
		seq_printf(s, "us%u: handle=%u rc %d flow_hits=%u flow_bytes=%u\n", at, (unsigned int)fc_test_us[at].handle, rc,
			   stats.fc_ucast_flow_context_entry.flow_hits, stats.fc_ucast_flow_context_entry.flow_bytes);
	}
}

/* What a list gone wrong touched in the memories of the Runner itself. Test only. */
#define FC_TEST_SRAM_SIZE 0x10000
#define FC_TEST_SRAM_TEXT 32768

extern TABLE_STRUCT RUNNER_TABLES[];

static struct {
	const char *name;
	u32 off;
	int segment;
	u32 *snap, *now;
} fc_test_sram[] = {
	{ "A common", RUNNER_COMMON_0_OFFSET, COMMON_A_INDEX },
	{ "A private", RUNNER_PRIVATE_0_OFFSET, PRIVATE_A_INDEX },
	{ "B common", RUNNER_COMMON_1_OFFSET, COMMON_B_INDEX },
	{ "B private", RUNNER_PRIVATE_1_OFFSET, PRIVATE_B_INDEX },
};
static char *fc_test_sram_text;
static size_t fc_test_sram_len;

#define FC_SRAM_PRINT(...)							\
	(fc_test_sram_len += scnprintf(fc_test_sram_text + fc_test_sram_len,	\
				       FC_TEST_SRAM_TEXT - fc_test_sram_len, __VA_ARGS__))

static void fc_test_sram_read(u32 *dst, u32 off)
{
	u8 __iomem *src = (u8 __iomem *)DEVICE_ADDRESS(off);
	u32 i;

	for (i = 0; i < FC_TEST_SRAM_SIZE / 4; i++)
		dst[i] = __raw_readl(src + i * 4);
}

static int fc_test_sram_cmd(const char *cmd)
{
	unsigned int r, t;

	if (!fc_test_sram_text) {
		fc_test_sram_text = vmalloc(FC_TEST_SRAM_TEXT);
		if (!fc_test_sram_text)
			return -ENOMEM;
		for (r = 0; r < ARRAY_SIZE(fc_test_sram); r++) {
			fc_test_sram[r].snap = vmalloc(FC_TEST_SRAM_SIZE);
			fc_test_sram[r].now = vmalloc(FC_TEST_SRAM_SIZE);
			if (!fc_test_sram[r].snap || !fc_test_sram[r].now)
				return -ENOMEM;
		}
	}
	fc_test_sram_len = 0;
	if (!strcmp(cmd, "snap")) {
		for (r = 0; r < ARRAY_SIZE(fc_test_sram); r++)
			fc_test_sram_read(fc_test_sram[r].snap, fc_test_sram[r].off);
		return 0;
	}
	if (strcmp(cmd, "diff"))
		return -EINVAL;
	for (r = 0; r < ARRAY_SIZE(fc_test_sram); r++) {
		u32 *snap = fc_test_sram[r].snap, *now = fc_test_sram[r].now;
		unsigned long *covered;
		u32 w, changed = 0, shown = 0, outside = 0;

		fc_test_sram_read(now, fc_test_sram[r].off);
		for (w = 0; w < FC_TEST_SRAM_SIZE / 4; w++)
			changed += now[w] != snap[w];
		FC_SRAM_PRINT("sram %s: %u words changed\n", fc_test_sram[r].name, changed);
		if (!changed)
			continue;
		covered = bitmap_zalloc(FC_TEST_SRAM_SIZE / 4, GFP_KERNEL);
		if (!covered)
			return -ENOMEM;
		for (t = 0; t < NUMBER_OF_TABLES; t++) {
			TABLE_STRUCT *tb = &RUNNER_TABLES[t];
			u32 start, bytes, n = 0;

			if (tb->segment != fc_test_sram[r].segment || !tb->entries)
				continue;
			start = tb->entries->entries[0].starts;
			bytes = tb->entries->length * tb->size_rows * max(tb->size_rows_d2, 1) *
				max(tb->size_rows_d3, 1);
			if (start >= FC_TEST_SRAM_SIZE)
				continue;
			bytes = min(bytes, FC_TEST_SRAM_SIZE - start);
			for (w = start / 4; w < (start + bytes + 3) / 4 && w < FC_TEST_SRAM_SIZE / 4; w++) {
				__set_bit(w, covered);
				n += now[w] != snap[w];
			}
			if (n)
				FC_SRAM_PRINT("sram %s table %s +0x%x: %u\n", fc_test_sram[r].name,
					      tb->table_name, start, n);
		}
		for (w = 0; w < FC_TEST_SRAM_SIZE / 4; w++) {
			if (now[w] == snap[w] || test_bit(w, covered))
				continue;
			outside++;
			if (shown++ < 16)
				FC_SRAM_PRINT("sram %s outside +0x%x: %08x -> %08x\n", fc_test_sram[r].name,
					      w * 4, snap[w], now[w]);
		}
		FC_SRAM_PRINT("sram %s outside tables: %u\n", fc_test_sram[r].name, outside);
		bitmap_free(covered);
	}
	return 0;
}

/* The frame buffers. A token a frame was written to differs from the pattern afterwards. */
#define FC_TEST_FPM_SHOWN 12
static struct {
	bool valid;
	u32 tokens, runs, longest, longest_off;
	u32 off[FC_TEST_FPM_SHOWN], len[FC_TEST_FPM_SHOWN];
} fc_test_fpm;

static inline u32 fc_test_fpm_word(u32 offset)
{
	return offset ^ 0x3c5ac3a5;
}

static int fc_test_fpm_cmd(const char *cmd)
{
	u32 *b = rdp_buffer.virt;
	u32 t, tokens = rdp_buffer.size / 256, run = 0;

	if (!strcmp(cmd, "fill")) {
		u32 i;

		for (i = 0; i < rdp_buffer.size / 4; i++) {
			b[i] = fc_test_fpm_word(i * 4);
			if (!(i & 0xffff))
				cond_resched();
		}
		wmb();
		return 0;
	}
	if (strcmp(cmd, "check"))
		return -EINVAL;
	memset(&fc_test_fpm, 0, sizeof(fc_test_fpm));
	for (t = 0; t <= tokens; t++) {
		bool changed = false;
		u32 i;

		for (i = 0; t < tokens && i < 64; i++)
			if (READ_ONCE(b[t * 64 + i]) != fc_test_fpm_word((t * 64 + i) * 4)) {
				changed = true;
				break;
			}
		if (changed) {
			fc_test_fpm.tokens++;
			run++;
		} else if (run) {
			if (fc_test_fpm.runs < FC_TEST_FPM_SHOWN) {
				fc_test_fpm.off[fc_test_fpm.runs] = (t - run) * 256;
				fc_test_fpm.len[fc_test_fpm.runs] = run;
			}
			fc_test_fpm.runs++;
			if (run > fc_test_fpm.longest) {
				fc_test_fpm.longest = run;
				fc_test_fpm.longest_off = (t - run) * 256;
			}
			run = 0;
		}
		if (!(t & 0xfff))
			cond_resched();
	}
	fc_test_fpm.valid = true;
	return 0;
}

static u32 fc_test_text_crc;
static bool fc_test_text_valid;

/* the kernel's code and read-only data, the addresses from /proc/kallsyms */
static int fc_test_text_cmd(const char *cmd)
{
	unsigned long s, e, off;
	u32 crc = ~0U;

	if (sscanf(cmd, "%lx %lx", &s, &e) != 2 || e <= s)
		return -EINVAL;
	for (off = s; off < e; off += SZ_1M) {
		crc = crc32_le(crc, (void *)off, min_t(unsigned long, SZ_1M, e - off));
		cond_resched();
	}
	fc_test_text_crc = crc;
	fc_test_text_valid = true;
	return 0;
}

static int fc_test_health_rc[3];
static u32 fc_test_health_us[3];
static bool fc_test_health_valid;

static void fc_test_health_run(void)
{
	unsigned int n;

	for (n = 0; n < 3; n++)
		fc_test_health_rc[n] = rdp_core_ping(n, &fc_test_health_us[n]);
	fc_test_health_valid = true;
}

/* Bit 16 of the switch's control register: its CPU port goes to the Runner. Restored by itself. */
#define FC_TEST_SF2_CTRL 0x800c0000
#define FC_TEST_P8_RDP_SEL BIT(16)

static u32 fc_test_sf2_saved;
static bool fc_test_sf2_moved;
static DEFINE_MUTEX(fc_test_sf2_lock);

static void fc_test_sf2sel_set(bool on)
{
	void __iomem *r = ioremap(FC_TEST_SF2_CTRL, 4);

	if (!r)
		return;
	if (on && !fc_test_sf2_moved) {
		fc_test_sf2_saved = readl(r);
		fc_test_sf2_moved = true;
		writel(fc_test_sf2_saved | FC_TEST_P8_RDP_SEL, r);
	} else if (!on && fc_test_sf2_moved) {
		writel(fc_test_sf2_saved, r);
		fc_test_sf2_moved = false;
	}
	pr_info("bcm4908-rdp: switch control 0x%08x, %s\n", readl(r), on ? "CPU port to the Runner" : "as before");
	iounmap(r);
}

static void fc_test_sf2sel_restore(struct work_struct *w)
{
	mutex_lock(&fc_test_sf2_lock);
	fc_test_sf2sel_set(false);
	mutex_unlock(&fc_test_sf2_lock);
}
static DECLARE_DELAYED_WORK(fc_test_sf2sel_work, fc_test_sf2sel_restore);

static void fc_test_lan_back(struct work_struct *w)
{
	rdp_lan_back();
}
static DECLARE_DELAYED_WORK(fc_test_lan_back_work, fc_test_lan_back);

static int fc_test_sf2sel_cmd(const char *cmd)
{
	unsigned int sec;

	if (sscanf(cmd, "on %u", &sec) == 1 && sec) {
		mutex_lock(&fc_test_sf2_lock);
		fc_test_sf2sel_set(true);
		mutex_unlock(&fc_test_sf2_lock);
		mod_delayed_work(system_wq, &fc_test_sf2sel_work, sec * HZ);
		return 0;
	}
	if (!strcmp(cmd, "off")) {
		mod_delayed_work(system_wq, &fc_test_sf2sel_work, 0);
		return 0;
	}
	if (sscanf(cmd, "conduit %u", &sec) == 1 && sec) {
		int rc = rdp_lan_cutover();

		if (!rc)
			schedule_delayed_work(&fc_test_lan_back_work, sec * HZ);
		return rc;
	}
	if (!strcmp(cmd, "show")) {
		void __iomem *r = ioremap(FC_TEST_SF2_CTRL, 4);

		if (!r)
			return -ENOMEM;
		pr_info("bcm4908-rdp: switch control 0x%08x\n", readl(r));
		iounmap(r);
		return 0;
	}
	return -EINVAL;
}

static void fc_test_mem_show(struct seq_file *s)
{
	unsigned int i;

	if (fc_test_sram_text && fc_test_sram_len)
		seq_write(s, fc_test_sram_text, fc_test_sram_len);
	if (fc_test_fpm.valid) {
		seq_printf(s, "fpm: tokens changed %u in %u runs, longest %u tokens at +0x%x\n", fc_test_fpm.tokens,
			   fc_test_fpm.runs, fc_test_fpm.longest, fc_test_fpm.longest_off);
		for (i = 0; i < min_t(u32, fc_test_fpm.runs, FC_TEST_FPM_SHOWN); i++)
			seq_printf(s, "fpm run +0x%x: %u tokens\n", fc_test_fpm.off[i], fc_test_fpm.len[i]);
	}
	if (fc_test_text_valid)
		seq_printf(s, "text crc %08x\n", fc_test_text_crc);
	if (fc_test_health_valid)
		seq_printf(s, "health: A main rc %d %u us, A pico rc %d %u us, B main rc %d %u us\n",
			   fc_test_health_rc[0], fc_test_health_us[0], fc_test_health_rc[1], fc_test_health_us[1],
			   fc_test_health_rc[2], fc_test_health_us[2]);
}

/* The ACB block of the SF2, whose XOFF threshold bcm_sf2_port_setup() sets to 24. Test only. */
#define FC_TEST_SF2_ACB 0x800c0800
#define FC_TEST_SF2_ACB_SIZE 0x208

static u32 fc_test_sf2_acb_ctrl, fc_test_sf2_acb_cfg[8];
static bool fc_test_sf2_acb_valid;

static int fc_test_sf2_acb_cmd(const char *cmd)
{
	void __iomem *acb = ioremap(FC_TEST_SF2_ACB, FC_TEST_SF2_ACB_SIZE);
	unsigned int n, i;
	u32 reg;

	if (!acb)
		return -ENOMEM;
	if (sscanf(cmd, "thr %u", &n) == 1) {
		for (i = 0; i < 64; i++) {
			reg = readl(acb + 8 + i * 4);
			writel((reg & ~0x7ffU) | (n & 0x7ff), acb + 8 + i * 4);
		}
	} else if (!strcmp(cmd, "off")) {
		writel(readl(acb) & ~1U, acb);
	} else if (!strcmp(cmd, "flush")) {
		reg = readl(acb);
		writel(reg | (3U << 2), acb);
		writel(reg & ~(3U << 2), acb);
	}
	fc_test_sf2_acb_ctrl = readl(acb);
	for (i = 0; i < ARRAY_SIZE(fc_test_sf2_acb_cfg); i++)
		fc_test_sf2_acb_cfg[i] = readl(acb + 8 + i * 4);
	fc_test_sf2_acb_valid = true;
	iounmap(acb);
	return 0;
}

static void fc_test_sf2_acb_show(struct seq_file *s)
{
	if (!fc_test_sf2_acb_valid)
		return;
	seq_printf(s, "sf2 acb: control 0x%08x port 0 q0 0x%08x q1 0x%08x q7 0x%08x\n", fc_test_sf2_acb_ctrl,
		   fc_test_sf2_acb_cfg[0], fc_test_sf2_acb_cfg[1], fc_test_sf2_acb_cfg[7]);
}

/* The flow control status of the Ethernet ports, as the Pico core of Runner A sees it. */
static void fc_test_acb_read(void)
{
	uint8_t *p = (uint8_t *)DEVICE_ADDRESS(RUNNER_PRIVATE_0_OFFSET) + DS_CPU_TX_MESSAGE_DATA_BUFFER_ADDRESS;
	unsigned long flags;
	unsigned int i;

	bdmf_fastlock_lock_irq(&int_lock_irq, flags);
	fc_test_acb_rc = f_rdd_cpu_tx_send_message(LILAC_RDD_CPU_TX_MESSAGE_GLOBAL_REGISTERS_GET, PICO_RUNNER_A,
						   RUNNER_PRIVATE_0_OFFSET, 0, 0, 0, BL_LILAC_RDD_WAIT);
	bdmf_fastlock_unlock_irq(&int_lock_irq, flags);
	for (i = 0; i < ARRAY_SIZE(fc_test_acb_regs); i++)
		MREAD_32(p + 4 * i, fc_test_acb_regs[i]);
	for (i = 0; i < ARRAY_SIZE(fc_test_acb); i++)
		MREAD_8(p + 32 + i, fc_test_acb[i]);
	fc_test_acb_valid = true;
}

static void fc_test_acb_show(struct seq_file *s)
{
	if (!fc_test_acb_valid)
		return;
	seq_printf(s, "acb: rc %d vector %02x %02x %02x %02x %02x %02x %02x regs %08x %08x %08x %08x\n",
		   fc_test_acb_rc, fc_test_acb[0], fc_test_acb[1], fc_test_acb[2], fc_test_acb[3],
		   fc_test_acb[4], fc_test_acb[5], fc_test_acb[6], fc_test_acb_regs[0],
		   fc_test_acb_regs[1], fc_test_acb_regs[2], fc_test_acb_regs[3]);
}

static int fc_test_show(struct seq_file *s, void *unused)
{
	int rc;

	rc = rdp_hw_lock();
	if (rc)
		return rc;
	rc = mutex_lock_interruptible(&fc_test_lock);
	if (rc) {
		rdp_hw_unlock();
		return rc;
	}
	if (fc_test_report_len)
		seq_write(s, fc_test_report, fc_test_report_len);
	else
		seq_puts(s, "lifecycle: not run\n");
	fc_test_fill_show(s);
	fc_test_hit_show(s);
	fc_test_stat_show(s);
	fc_test_load_show(s);
	fc_test_canary_show(s);
	fc_test_acb_show(s);
	fc_test_sf2_acb_show(s);
	fc_test_mem_show(s);
	fc_test_us_show(s);
	mutex_unlock(&fc_test_lock);
	rdp_hw_unlock();
	/* Only now: rdp_lan_show() takes rdp_flow_lock and then rdp_hw_lock for
	 * each flow, the order of the offload callback. Called with rdp_hw_lock
	 * held, as it was, it deadlocked with a flow being added (17 Dec 2026).
	 */
	rdp_lan_show(s);
	return 0;
}

static int fc_test_open(struct inode *inode, struct file *file)
{
	return single_open(file, fc_test_show, inode->i_private);
}

/* after a reset of the Runner nothing it was told is true any more */
void rdp_fc_test_forget(void)
{
	cancel_delayed_work_sync(&fc_test_hit_work);
	mutex_lock(&fc_test_lock);
	memset(&fc_test_hit, 0, sizeof(fc_test_hit));
	memset(&fc_test_fill, 0, sizeof(fc_test_fill));
	fc_test_ingress_saved = false;
	fc_test_wire_on = false;
	fc_test_bad_on = false;
	rdp_emac0_up = false;
	fc_test_lan_rx_on = false;
	memset(fc_test_us, 0, sizeof(fc_test_us));
	mutex_unlock(&fc_test_lock);
}

/*
 * The way from the radios to the Runner's registers: a PCIe inbound window on the root ports. The stock kernel has
 * DRAM in BAR1 and this window in BAR2, mainline has DRAM in BAR2, so here it is BAR3. Offsets as in pcie-brcmstb.c.
 */
#define FC_TEST_PCIE_RC_BAR(n)		(0x402c + 8 * ((n) - 1))
#define FC_TEST_PCIE_UBUS_BAR(n)	(0x40ac + 8 * ((n) - 1))
#define FC_TEST_PCIE_WIN		0x80000000u
#define FC_TEST_PCIE_WIN_64M		0x0bu

static int fc_test_pcie_window(const char *cmd)
{
	static const phys_addr_t ports[] = { 0x80040000, 0x80050000 };
	bool on = !strcmp(cmd, "on"), off = !strcmp(cmd, "off");
	unsigned int i, bar;

	if (!on && !off && strcmp(cmd, "show"))
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(ports); i++) {
		void __iomem *base = ioremap(ports[i], 0x10000);

		if (!base)
			return -ENOMEM;
		if (on || off) {
			writel(on ? FC_TEST_PCIE_WIN | FC_TEST_PCIE_WIN_64M : 0, base + FC_TEST_PCIE_RC_BAR(3));
			writel(0, base + FC_TEST_PCIE_RC_BAR(3) + 4);
			writel(on ? FC_TEST_PCIE_WIN | 1 : 0, base + FC_TEST_PCIE_UBUS_BAR(3));
			writel(0, base + FC_TEST_PCIE_UBUS_BAR(3) + 4);
		}
		for (bar = 1; bar <= 3; bar++)
			pr_info("bcm4908-rdp: pcie %u bar%u rc %08x %08x ubus %08x %08x\n", i, bar,
				readl(base + FC_TEST_PCIE_RC_BAR(bar)), readl(base + FC_TEST_PCIE_RC_BAR(bar) + 4),
				readl(base + FC_TEST_PCIE_UBUS_BAR(bar)), readl(base + FC_TEST_PCIE_UBUS_BAR(bar) + 4));
		iounmap(base);
	}
	return 0;
}

/* A word of the Runner's memory by its offset in the block, for what the radios write there */
static int fc_test_peek(const char *cmd)
{
	unsigned int off, n = 1, i;

	if (sscanf(cmd, "%x %u", &off, &n) < 1 || off >= 0x100000 || (off & 3) || n > 16)
		return -EINVAL;
	for (i = 0; i < n; i++)
		pr_info("bcm4908-rdp: peek %05x: %08x\n", off + 4 * i, readl(soc_base_address + off + 4 * i));
	return 0;
}

/* in gpl/rdd_bridge.c, declared in rdd_bridge.h only under LEGACY_RDP */
BL_LILAC_RDD_ERROR_DTE rdd_broadcast_filter_config(BL_LILAC_RDD_BRIDGE_PORT_DTE, BL_LILAC_RDD_SUBNET_ID_DTE,
						   BL_LILAC_RDD_FILTER_MODE_DTE, BL_LILAC_RDD_FILTER_ACTION_DTE);
BL_LILAC_RDD_ERROR_DTE rdd_multicast_filter_config(BL_LILAC_RDD_BRIDGE_PORT_DTE, BL_LILAC_RDD_SUBNET_ID_DTE,
						   BL_LILAC_RDD_FILTER_MODE_DTE, BL_LILAC_RDD_FILTER_ACTION_DTE);
BL_LILAC_RDD_ERROR_DTE rdd_ether_type_filter_config(BL_LILAC_RDD_BRIDGE_PORT_DTE, BL_LILAC_RDD_SUBNET_ID_DTE,
						    BL_LILAC_RDD_FILTER_MODE_DTE, BL_LILAC_RDD_ETHER_TYPE_FILTER_NUMBER_DTE,
						    BL_LILAC_RDD_FILTER_ACTION_DTE);

/* the ingress filters of the WAN: broadcast, multicast and ARP to the CPU, on one bridge port or both, one subnet */
static int fc_test_wanfilter(const char *arg)
{
	BL_LILAC_RDD_FILTER_MODE_DTE mode = strncmp(arg, "on", 2) ? BL_LILAC_RDD_FILTER_DISABLE : BL_LILAC_RDD_FILTER_ENABLE;
	unsigned int port = 2, subnet = 0, p;
	int rc = 0;

	sscanf(arg + (mode == BL_LILAC_RDD_FILTER_ENABLE ? 2 : 3), "%u %u", &port, &subnet);
	for (p = BL_LILAC_RDD_WAN0_BRIDGE_PORT; p <= BL_LILAC_RDD_WAN1_BRIDGE_PORT; p++) {
		if (port != 2 && p != port)
			continue;
		rc |= rdd_broadcast_filter_config(p, subnet, mode, BL_LILAC_RDD_FILTER_ACTION_CPU_TRAP) << 0;
		rc |= rdd_multicast_filter_config(p, subnet, mode, BL_LILAC_RDD_FILTER_ACTION_CPU_TRAP) << 8;
		rc |= rdd_ether_type_filter_config(p, subnet, mode, BL_LILAC_RDD_ETHER_TYPE_FILTER_ARP,
						   BL_LILAC_RDD_FILTER_ACTION_CPU_TRAP) << 16;
		pr_info("bcm4908-rdp: WAN filters %s on bridge port %u subnet %u: rc 0x%x\n",
			mode == BL_LILAC_RDD_FILTER_ENABLE ? "on" : "off", p, subnet, rc);
	}
	return rc ? -EIO : 0;
}

/* the same for DRAM, by physical address */
static int fc_test_peekp(const char *cmd)
{
	unsigned int n = 4, i;
	unsigned long phys;
	void *v;

	if (sscanf(cmd, "%lx %u", &phys, &n) < 1 || n > 32)
		return -EINVAL;
	v = memremap(phys, 4 * n, MEMREMAP_WB);
	if (!v)
		return -ENOMEM;
	for (i = 0; i < n; i += 4)
		pr_info("bcm4908-rdp: peekp %lx: %*ph\n", phys + 4 * i, 16, (u8 *)v + 4 * i);
	memunmap(v);
	return 0;
}

static int fc_test_poke(const char *cmd)
{
	unsigned int off, value;

	if (sscanf(cmd, "%x %x", &off, &value) != 2 || off >= 0x100000 || (off & 3))
		return -EINVAL;
	writel(value, soc_base_address + off);
	pr_info("bcm4908-rdp: poke %05x: %08x\n", off, readl(soc_base_address + off));
	return 0;
}

static ssize_t fc_test_do_write(struct file *file, char *command, size_t len);

static ssize_t fc_test_write(struct file *file, const char __user *ubuf, size_t len,
			     loff_t *off)
{
	char command[128];
	int rc;

	if (!len || len >= sizeof(command))
		return -EINVAL;
	if (copy_from_user(command, ubuf, len))
		return -EFAULT;
	command[len] = 0;
	strim(command);

	if (!strcmp(command, "restart")) {
		rc = rdp_restart();
		return rc ? rc : len;
	}
	if (!strcmp(command, "lanback")) {
		rdp_lan_back();
		return len;
	}
	if (!strcmp(command, "lancut")) {
		rc = rdp_lan_cutover();
		return rc ? rc : len;
	}
	if (!strcmp(command, "giveup")) {
		rdp_wd_test_give_up();
		return len;
	}
	if (!strcmp(command, "wifi stop")) {
		rc = rdp_hw_lock();
		if (!rc) {
			rdp_dhd_quiesce();
			rdp_hw_unlock();
		}
		return rc ? rc : len;
	}
	if (!strcmp(command, "wifi resume")) {
		rdp_dhd_resume();
		return len;
	}
	if (!strncmp(command, "wifi start ", 11)) {
		unsigned int radio;

		rc = sscanf(command + 11, "%u", &radio) == 1 ? rdp_dhd_start(radio) : -EINVAL;
		return rc ? rc : len;
	}
	rc = rdp_hw_lock();
	if (rc)
		return rc;
	rc = fc_test_do_write(file, command, len);
	rdp_hw_unlock();
	return rc;
}

static ssize_t fc_test_do_write(struct file *file, char *command, size_t len)
{
	int rc;

	if (!strcmp(command, "stat on") || !strcmp(command, "stat off")) {
		fc_test_queue_counters = !strcmp(command, "stat on");
		return len;
	}

	if (!strcmp(command, "load")) {
		fc_test_load_run();
		return len;
	}

	if (!strcmp(command, "health")) {
		fc_test_health_run();
		return len;
	}

	if (!strcmp(command, "hit del") || !strcmp(command, "hit unfill")) {
		cancel_delayed_work_sync(&fc_test_hit_work);
		rc = mutex_lock_interruptible(&fc_test_lock);
		if (rc)
			return rc;
		if (fc_test_fill.active)
			rc = fc_test_fill_delete_locked();
		else
			rc = fc_test_hit_delete_locked();
		if (rc)
			schedule_delayed_work(&fc_test_hit_work, HZ);
		mutex_unlock(&fc_test_lock);
		return rc ? rc : len;
	}

	rc = mutex_lock_interruptible(&fc_test_lock);
	if (rc)
		return rc;
	if (!strncmp(command, "canary ", 7)) {
		rc = fc_test_canary_cmd_locked(command + 7);
	} else if (!strncmp(command, "sram ", 5)) {
		rc = fc_test_sram_cmd(command + 5);
	} else if (!strncmp(command, "fpm ", 4)) {
		rc = fc_test_fpm_cmd(command + 4);
	} else if (!strncmp(command, "text ", 5)) {
		rc = fc_test_text_cmd(command + 5);
	} else if (!strncmp(command, "lan mode ", 9)) {
		RDD_FC_GLOBAL_CFG_ENTRY_DTS global = {};

		rdd_fc_global_cfg_get(&global);
		global.fc_accel_mode = command[9] == '1';
		rc = rdd_fc_global_cfg_set(&global) ? -EIO : 0;
	} else if (!strncmp(command, "lan hostmac ", 12)) {
		uint8_t mac[ETH_ALEN];
		unsigned int idx;

		rc = sscanf(command + 12, "%u %2hhx%2hhx%2hhx%2hhx%2hhx%2hhx", &idx, &mac[0], &mac[1], &mac[2], &mac[3],
			    &mac[4], &mac[5]) == 7 ? 0 : -EINVAL;
		if (!rc)
			rc = rdd_fw_mac_da_filter_table_set(idx, mac) ? -EIO : 0;
	} else if (!strncmp(command, "pciewin ", 8)) {
		rc = fc_test_pcie_window(command + 8);
	} else if (!strncmp(command, "wanfilter ", 10)) {
		rc = fc_test_wanfilter(command + 10);
	} else if (!strncmp(command, "peekp ", 6)) {
		rc = fc_test_peekp(command + 6);
	} else if (!strncmp(command, "peek ", 5)) {
		rc = fc_test_peek(command + 5);
	} else if (!strncmp(command, "poke ", 5)) {
		rc = fc_test_poke(command + 5);
	} else if (!strcmp(command, "coalesce")) {
		rdp_rx_coalesce();
		rc = 0;
	} else if (!strcmp(command, "lan init")) {
		rc = rdp_lan_tables();
	} else if (!strcmp(command, "lan rx on")) {
		fc_test_lan_rx_on = true;
		rdp_lan_emac(true);
		rc = 0;
	} else if (!strcmp(command, "lan rx off")) {
		fc_test_lan_rx_on = false;
		rdp_lan_emac(false);
		rc = 0;
	} else if (!strncmp(command, "leak ", 5)) {
		rc = fc_test_leak(command + 5);
	} else if (!strncmp(command, "us add ", 7) || !strncmp(command, "lsw add", 7) ||
		   !strncmp(command, "ds add ", 7)) {
		rc = fc_test_us_add(command);
	} else if (!strcmp(command, "us del")) {
		rc = fc_test_us_del();
	} else if (!strncmp(command, "wirespeed ", 10)) {
		fc_test_wire_2g5 = command[10] == '2';
		rc = 0;
	} else if (!strncmp(command, "sf2sel ", 7)) {
		rc = fc_test_sf2sel_cmd(command + 7);
	} else if (!strncmp(command, "sf2acb ", 7)) {
		rc = fc_test_sf2_acb_cmd(command + 7);
	} else if (!strcmp(command, "acb")) {
		fc_test_acb_read();
		rc = 0;
	} else if (!strcmp(command, "run"))
		rc = fc_test_run_locked();
	else if (!strcmp(command, "hit fillsum"))
		rc = fc_test_fill_sum_locked();
	else if (!strncmp(command, "hit fill ", 9))
		rc = fc_test_fill_add_locked(command);
	else
		rc = fc_test_hit_add_locked(command);
	mutex_unlock(&fc_test_lock);
	return rc ? rc : len;
}

static const struct file_operations fc_test_fops = {
	.owner = THIS_MODULE,
	.open = fc_test_open,
	.read = seq_read,
	.write = fc_test_write,
	.llseek = seq_lseek,
	.release = single_release,
};

void rdp_fc_test_debugfs_init(struct dentry *dir)
{
	debugfs_create_file("fc_test", 0600, dir, NULL, &fc_test_fops);
}
