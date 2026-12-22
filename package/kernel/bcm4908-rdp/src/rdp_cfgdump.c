// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include "rdd.h"
#include "rdp_drv.h"
#include "rdp_drv_bbh.h"
#include "rdp_drv_ih.h"
#include "rdp_drv_sbpm.h"
#include "rdp_drv_bpm.h"
#include "rdp_dma.h"
#include "rdd_cpu.h"

static void rdp_cfgdump_bbh(struct seq_file *s)
{
	DRV_BBH_PORT_INDEX port;

	for (port = DRV_BBH_EMAC_0; port < DRV_BBH_NUMBER_OF_PORTS; port++) {
		DRV_BBH_TX_CONFIGURATION tx = {};
		DRV_BBH_RX_CONFIGURATION rx = {};
		int err;

		err = fi_bl_drv_bbh_tx_get_configuration(port, &tx);
		if (err) {
			seq_printf(s, "bbh_tx_get_configuration[%d] = ERROR %d\n", port, err);
		} else {
			seq_printf(s, "bbh_tx[%d].dma_route_address = 0x%x\n", port, tx.dma_route_address);
			seq_printf(s, "bbh_tx[%d].bpm_route_address = 0x%x\n", port, tx.bpm_route_address);
			seq_printf(s, "bbh_tx[%d].sdma_route_address = 0x%x\n", port, tx.sdma_route_address);
			seq_printf(s, "bbh_tx[%d].sbpm_route_address = 0x%x\n", port, tx.sbpm_route_address);
			seq_printf(s, "bbh_tx[%d].multicast_header_size = 0x%x\n", port, tx.multicast_header_size);
			seq_printf(s, "bbh_tx[%d].pd_fifo_size_0 = 0x%x\n", port, tx.pd_fifo_size_0);
			seq_printf(s, "bbh_tx[%d].dma_read_requests_fifo_base_address = 0x%x\n",
				   port, tx.dma_read_requests_fifo_base_address);
			seq_printf(s, "bbh_tx[%d].sdma_read_requests_fifo_base_address = 0x%x\n",
				   port, tx.sdma_read_requests_fifo_base_address);
		}

		err = fi_bl_drv_bbh_rx_get_configuration(port, &rx);
		if (err) {
			seq_printf(s, "bbh_rx_get_configuration[%d] = ERROR %d\n", port, err);
			continue;
		}
		seq_printf(s, "bbh_rx[%d].runner_0_route_address = 0x%x\n", port,
			   rx.runner_0_route_address);
		seq_printf(s, "bbh_rx[%d].runner_1_route_address = 0x%x\n", port,
			   rx.runner_1_route_address);
		seq_printf(s, "bbh_rx[%d].ih_route_address = 0x%x\n", port, rx.ih_route_address);
		seq_printf(s, "bbh_rx[%d].dma_data_and_chunk_descriptor_fifos_size = 0x%x\n",
			   port, rx.dma_data_and_chunk_descriptor_fifos_size);
		seq_printf(s, "bbh_rx[%d].dma_exclusive_threshold = 0x%x\n", port,
			   rx.dma_exclusive_threshold);
		seq_printf(s, "bbh_rx[%d].sdma_data_and_chunk_descriptor_fifos_size = 0x%x\n",
			   port, rx.sdma_data_and_chunk_descriptor_fifos_size);
		seq_printf(s, "bbh_rx[%d].sdma_exclusive_threshold = 0x%x\n", port,
			   rx.sdma_exclusive_threshold);
		seq_printf(s, "bbh_rx[%d].minimum_packet_size_0 = 0x%x\n", port,
			   rx.minimum_packet_size_0);
	}
}

static void rdp_cfgdump_ih_queue(struct seq_file *s, uint8_t queue)
{
	DRV_IH_INGRESS_QUEUE_CONFIG config = {};
	int err;

	err = fi_bl_drv_ih_get_ingress_queue_configuration(queue, &config);
	if (err) {
		seq_printf(s, "ih_get_ingress_queue_configuration[%d] = ERROR %d\n", queue, err);
		return;
	}
	seq_printf(s, "ih_ingress_queue[%d].base_location = 0x%x\n", queue, config.base_location);
	seq_printf(s, "ih_ingress_queue[%d].size = 0x%x\n", queue, config.size);
	seq_printf(s, "ih_ingress_queue[%d].priority = 0x%x\n", queue, config.priority);
	seq_printf(s, "ih_ingress_queue[%d].weight = 0x%x\n", queue, config.weight);
	seq_printf(s, "ih_ingress_queue[%d].congestion_threshold = 0x%x\n", queue,
		   config.congestion_threshold);
}

static void rdp_cfgdump_ih(struct seq_file *s)
{
	static const uint8_t queues[] = { 0, 1, 2, 5, 6, 7 };
	DRV_IH_GENERAL_CONFIG general = {};
	DRV_IH_RUNNERS_LOAD_THRESHOLDS thresholds = {};
	DRV_IH_ROUTE_ADDRESSES routes = {};
	DRV_IH_PARSER_CONFIG parser = {};
	uint16_t ppp_code;
	int err;
	int i;

	err = fi_bl_drv_ih_get_general_configuration(&general);
	if (err)
		seq_printf(s, "ih_get_general_configuration = ERROR %d\n", err);
	else
		seq_printf(s, "ih_general.header_length_minimum = 0x%x\n",
			   general.header_length_minimum);

	err = fi_bl_drv_ih_get_runners_load_thresholds(&thresholds);
	if (err) {
		seq_printf(s, "ih_get_runners_load_thresholds = ERROR %d\n", err);
	} else {
		seq_printf(s, "ih_thresholds.runner_a_high_congestion_threshold = 0x%x\n",
			   thresholds.runner_a_high_congestion_threshold);
		seq_printf(s, "ih_thresholds.runner_a_exclusive_congestion_threshold = 0x%x\n",
			   thresholds.runner_a_exclusive_congestion_threshold);
	}

	err = fi_bl_drv_ih_get_route_addresses(&routes);
	if (err) {
		seq_printf(s, "ih_get_route_addresses = ERROR %d\n", err);
	} else {
		seq_printf(s, "ih_routes.eth0_route_address = 0x%x\n", routes.eth0_route_address);
		seq_printf(s, "ih_routes.eth1_route_address = 0x%x\n", routes.eth1_route_address);
		seq_printf(s, "ih_routes.eth2_route_address = 0x%x\n", routes.eth2_route_address);
		seq_printf(s, "ih_routes.gpon_route_address = 0x%x\n", routes.gpon_route_address);
		seq_printf(s, "ih_routes.runner_a_route_address = 0x%x\n", routes.runner_a_route_address);
		seq_printf(s, "ih_routes.runner_b_route_address = 0x%x\n", routes.runner_b_route_address);
	}

	err = fi_bl_drv_ih_get_parser_configuration(&parser);
	if (err) {
		seq_printf(s, "ih_get_parser_configuration = ERROR %d\n", err);
	} else {
		seq_printf(s, "ih_parser.tcp_flags = 0x%x\n", parser.tcp_flags);
		seq_printf(s, "ih_parser.exception_status_bits = 0x%x\n", parser.exception_status_bits);
		seq_printf(s, "ih_parser.eng_cfg = 0x%x\n", parser.eng_cfg);
	}

	for (i = 0; i < 2; i++) {
		ppp_code = 0;
		err = fi_bl_drv_ih_get_ppp_code(i, &ppp_code);
		if (err)
			seq_printf(s, "ih_get_ppp_code[%d] = ERROR %d\n", i, err);
		else
			seq_printf(s, "ih_ppp_code[%d] = 0x%x\n", i, ppp_code);
	}

	for (i = 0; i < (int)ARRAY_SIZE(queues); i++)
		rdp_cfgdump_ih_queue(s, queues[i]);
}

static void rdp_cfgdump_dma(struct seq_file *s)
{
	unsigned int module;
	unsigned int peripheral;

	for (module = 0; module < 2; module++) {
		for (peripheral = 0; peripheral < DMA_REGS_CONFIG_MALLOC_NUMBER; peripheral++) {
			DMA_REGS_CONFIG_MALLOC config;

			DMA_REGS_CONFIG_MALLOC_READ(module, peripheral, config);
			seq_printf(s, "dma_config_malloc[%u][%u].datatoffset = 0x%x\n",
				   module, peripheral, config.datatoffset);
			seq_printf(s, "dma_config_malloc[%u][%u].cdoffset = 0x%x\n",
				   module, peripheral, config.cdoffset);
			seq_printf(s, "dma_config_malloc[%u][%u].numofbuff = 0x%x\n",
				   module, peripheral, config.numofbuff);
		}
		for (peripheral = 0; peripheral < DMA_REGS_CONFIG_U_THRESH_NUMBER; peripheral++) {
			DMA_REGS_CONFIG_U_THRESH config;

			DMA_REGS_CONFIG_U_THRESH_READ(module, peripheral, config);
			seq_printf(s, "dma_u_thresh[%u][%u].out_of_u = 0x%x\n",
				   module, peripheral, config.out_of_u);
			seq_printf(s, "dma_u_thresh[%u][%u].into_u = 0x%x\n",
				   module, peripheral, config.into_u);
		}
	}
}

static void rdp_cfgdump_sbpm_bpm(struct seq_file *s)
{
	DRV_SBPM_USER_GROUP_CONFIGURATION sbpm_ug = {};
	SBPM_BLOCK_REGS_INIT_FREE_LIST init_free_list;
	DRV_BPM_GLOBAL_THRESHOLD bpm_global_threshold;
	uint32_t bpm_global_hysteresis;
	uint16_t sbpm_threshold;
	uint16_t sbpm_hysteresis;
	int err;
	int i;

	err = fi_bl_drv_sbpm_get_global_threshold(&sbpm_threshold, &sbpm_hysteresis);
	if (err) {
		seq_printf(s, "sbpm_get_global_threshold = ERROR %d\n", err);
	} else {
		seq_printf(s, "sbpm_global.threshold = 0x%x\n", sbpm_threshold);
		seq_printf(s, "sbpm_global.hysteresis = 0x%x\n", sbpm_hysteresis);
	}

	err = fi_bl_drv_sbpm_get_user_group_thresholds(DRV_SBPM_USER_GROUP_0, &sbpm_ug);
	if (err) {
		seq_printf(s, "sbpm_get_user_group_thresholds = ERROR %d\n", err);
	} else {
		seq_printf(s, "sbpm_ug0.threshold = 0x%x\n", sbpm_ug.threshold);
		seq_printf(s, "sbpm_ug0.hysteresis = 0x%x\n", sbpm_ug.hysteresis);
		seq_printf(s, "sbpm_ug0.exclusive_threshold = 0x%x\n", sbpm_ug.exclusive_threshold);
		seq_printf(s, "sbpm_ug0.exclusive_hysteresis = 0x%x\n", sbpm_ug.exclusive_hysteresis);
	}

	SBPM_BLOCK_REGS_INIT_FREE_LIST_READ(init_free_list);
	seq_printf(s, "sbpm_init_free_list.init_head_bn_addr = 0x%x\n", init_free_list.init_head_bn_addr);
	seq_printf(s, "sbpm_init_free_list.init_num_bn = 0x%x\n", init_free_list.init_num_bn);

	err = fi_bl_drv_bpm_get_global_threshold(&bpm_global_threshold, &bpm_global_hysteresis);
	if (err) {
		seq_printf(s, "bpm_get_global_threshold = ERROR %d\n", err);
	} else {
		seq_printf(s, "bpm_global.threshold = 0x%x\n", bpm_global_threshold);
		seq_printf(s, "bpm_global.hysteresis = 0x%x\n", bpm_global_hysteresis);
	}

	for (i = 0; i < DRV_BPM_NUMBER_OF_USER_GROUPS; i++) {
		DRV_BPM_USER_GROUP_CONFIGURATION bpm_ug = {};

		err = fi_bl_drv_bpm_get_user_group_thresholds((DRV_BPM_USER_GROUP)i, &bpm_ug);
		if (err) {
			seq_printf(s, "bpm_get_user_group_thresholds[%d] = ERROR %d\n", i, err);
			continue;
		}
		seq_printf(s, "bpm_ug%d.threshold = 0x%x\n", i, bpm_ug.threshold);
		seq_printf(s, "bpm_ug%d.hysteresis = 0x%x\n", i, bpm_ug.hysteresis);
		seq_printf(s, "bpm_ug%d.exclusive_threshold = 0x%x\n", i, bpm_ug.exclusive_threshold);
		seq_printf(s, "bpm_ug%d.exclusive_hysteresis = 0x%x\n", i, bpm_ug.exclusive_hysteresis);
	}

	seq_printf(s, "cpu_tx_abs_packet_limit = 0x%x\n", g_cpu_tx_abs_packet_limit);
}

static int rdp_cfgdump_show(struct seq_file *s, void *unused)
{
	rdp_cfgdump_bbh(s);
	rdp_cfgdump_ih(s);
	rdp_cfgdump_dma(s);
	rdp_cfgdump_sbpm_bpm(s);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rdp_cfgdump);

void rdp_cfgdump_init(struct dentry *dir)
{
	debugfs_create_file("cfg", 0400, dir, NULL, &rdp_cfgdump_fops);
}
