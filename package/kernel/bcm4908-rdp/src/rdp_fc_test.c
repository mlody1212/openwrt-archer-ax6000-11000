// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
#include <linux/debugfs.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/seq_file.h>
#include <linux/stdarg.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include "rdd.h"
#include "rdp_drv.h"

#define FC_TEST_COMMAND_LIST_SIZE RDD_FC_UCAST_FLOW_CONTEXT_ENTRY_COMMAND_LIST_NUMBER
#define FC_TEST_CLIENT_IP FC_TEST_IP(198, 51, 100, 10)
#define FC_TEST_SERVER_IP FC_TEST_IP(203, 0, 113, 20)
#define FC_TEST_NAT_IP FC_TEST_IP(203, 0, 113, 100)
#define FC_TEST_CLIENT_PORT 49152
#define FC_TEST_NAT_PORT 51000
#define FC_TEST_SERVER_PORT 65000
#define FC_TEST_MTU 1536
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

static DEFINE_MUTEX(fc_test_lock);
static char fc_test_report[4096];
static size_t fc_test_report_len;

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
	test->commands[44] = 0xb2;
	test->commands[45] = 0x40;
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

static int fc_test_show(struct seq_file *s, void *unused)
{
	int rc;

	rc = mutex_lock_interruptible(&fc_test_lock);
	if (rc)
		return rc;
	if (fc_test_report_len)
		seq_write(s, fc_test_report, fc_test_report_len);
	else
		seq_puts(s, "not run; write 'run' to execute both directions\n");
	mutex_unlock(&fc_test_lock);
	return 0;
}

static int fc_test_open(struct inode *inode, struct file *file)
{
	return single_open(file, fc_test_show, inode->i_private);
}

static ssize_t fc_test_write(struct file *file, const char __user *ubuf, size_t len,
			     loff_t *off)
{
	char command[16];
	int rc;

	if (!len || len >= sizeof(command))
		return -EINVAL;
	if (copy_from_user(command, ubuf, len))
		return -EFAULT;
	command[len] = 0;
	if (strcmp(strim(command), "run"))
		return -EINVAL;

	rc = mutex_lock_interruptible(&fc_test_lock);
	if (rc)
		return rc;
	rc = fc_test_run_locked();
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

/* this lifecycle test leaves nothing behind in the Runner */
void rdp_fc_test_forget(void)
{
}

void rdp_fc_test_debugfs_init(struct dentry *dir)
{
	debugfs_create_file("fc_test", 0600, dir, NULL, &fc_test_fops);
}
