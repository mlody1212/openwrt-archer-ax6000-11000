/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/*
 * What gpl/data_path_init.c needs for the WL4908, written for this driver. "read back" = the
 * value read from the registers of a running Runner through the debugfs file "cfg"
 * (rdp_cfgdump.c). The names are those that data_path_init.c uses. The result was compared with a
 * build against Broadcom's own header, which has a proprietary notice and is not distributed.
 */
#ifndef _RDP_DATA_PATH_INIT_H_
#define _RDP_DATA_PATH_INIT_H_

#include "bdmf_system.h"
#include "rdp_drv_bbh.h"

#define BBH_ROUTE_ADDRESS_DMA_EMAC0		0x0c /* read back */
#define BBH_ROUTE_ADDRESS_DMA_EMAC1		0x0d /* read back */
#define BBH_ROUTE_ADDRESS_DMA_EMAC2		0x0e /* read back */
#define BBH_ROUTE_ADDRESS_DMA_WAN		0x0f /* read back */
#define BBH_ROUTE_ADDRESS_BPM_EMAC0		0x14 /* read back */
#define BBH_ROUTE_ADDRESS_BPM_EMAC1		0x15 /* read back */
#define BBH_ROUTE_ADDRESS_BPM_EMAC2		0x16 /* read back */
#define BBH_ROUTE_ADDRESS_BPM_WAN		0x17 /* read back */
#define BBH_ROUTE_ADDRESS_SDMA_EMAC0	0x1c /* read back */
#define BBH_ROUTE_ADDRESS_SDMA_EMAC1	0x1d /* read back */
#define BBH_ROUTE_ADDRESS_SDMA_EMAC2	0x1e /* read back */
#define BBH_ROUTE_ADDRESS_SDMA_WAN		0x1f /* read back */
#define BBH_ROUTE_ADDRESS_SBPM_EMAC0	0x34 /* read back */
#define BBH_ROUTE_ADDRESS_SBPM_EMAC1	0x35 /* read back */
#define BBH_ROUTE_ADDRESS_SBPM_EMAC2	0x36 /* read back */
#define BBH_ROUTE_ADDRESS_SBPM_WAN		0x37 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER0_EMAC0	0x00 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER0_EMAC1	0x01 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER0_EMAC2	0x02 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER0_WAN	0x03 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER1_EMAC0	0x08 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER1_EMAC1	0x09 /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER1_EMAC2	0x0a /* read back */
#define BBH_ROUTE_ADDRESS_RUNNER1_WAN	0x0b /* read back */
#define BBH_ROUTE_ADDRESS_IH_EMAC0		0x18 /* read back */
#define BBH_ROUTE_ADDRESS_IH_EMAC1		0x19 /* read back */
#define BBH_ROUTE_ADDRESS_IH_EMAC2		0x1a /* read back */
#define BBH_ROUTE_ADDRESS_IH_WAN		0x13 /* read back */

#define BBH_DMA_FIFO_ADDRESS_BASE_EMAC0	0x00 /* read back */
#define BBH_DMA_FIFO_ADDRESS_BASE_EMAC1	0x08 /* read back */
#define BBH_DMA_FIFO_ADDRESS_BASE_EMAC2	0x10 /* read back */
#define BBH_DMA_FIFO_ADDRESS_BASE_WAN	0x28 /* read back */

typedef enum
{
	BB_MODULE_DMA,
	BB_MODULE_SDMA,
} E_BB_MODULE;

typedef enum
{
	DMA_PERIPHERAL_EMAC_0,
	DMA_PERIPHERAL_EMAC_1,
	DMA_PERIPHERAL_EMAC_2,
	DMA_PERIPHERAL_EMAC_3,
	DMA_PERIPHERAL_EMAC_4,
	DMA_PERIPHERAL_WAN,
} E_DMA_PERIPHERAL;

#define IH_INGRESS_QUEUE_0_ETH0		0
#define IH_INGRESS_QUEUE_1_ETH1		1
#define IH_INGRESS_QUEUE_2_ETH2		2
#define IH_INGRESS_QUEUE_3_NOT_USED	3
#define IH_INGRESS_QUEUE_4_NOT_USED	4
#define IH_INGRESS_QUEUE_5_WAN		5
#define IH_INGRESS_QUEUE_6_RUNNER_A	6
#define IH_INGRESS_QUEUE_7_RUNNER_B	7

#define IH_INGRESS_QUEUE_SIZE_LAG_EMACS		0x02 /* read back */
#define IH_INGRESS_QUEUE_PRIORITY_LAG_EMACS		0x01 /* read back; the getter decodes the one-hot */
#define IH_INGRESS_QUEUE_WEIGHT_LAG_EMACS		0x01 /* read back */
#define IH_INGRESS_QUEUE_CONGESTION_THRESHOLD_LAG_EMACS	0x1f /* read back */
#define IH_INGRESS_QUEUE_SIZE_WAN			0x04 /* read back */
#define IH_INGRESS_QUEUE_PRIORITY_WAN			0x02 /* read back; the getter decodes the one-hot */
#define IH_INGRESS_QUEUE_WEIGHT_WAN			0x01 /* read back */
#define IH_INGRESS_QUEUE_CONGESTION_THRESHOLD_WAN		0x1f /* read back */
#define IH_INGRESS_QUEUE_SIZE_RUNNERS		0x01 /* read back */
#define IH_INGRESS_QUEUE_PRIORITY_RUNNERS		0x00 /* read back; the getter decodes the one-hot */
#define IH_INGRESS_QUEUE_WEIGHT_RUNNERS		0x01 /* read back */
#define IH_INGRESS_QUEUE_CONGESTION_THRESHOLD_RUNNERS	0x1f /* read back */

#define IH_IP_L4_FILTER_USER_DEFINED_0	0
#define IH_IP_L4_FILTER_USER_DEFINED_3	3
#define IH_L4_FILTER_DEF		255
#define IH_PARSER_AH_DETECTION		((1 << 15) | (1 << 16))

#define TCP_CTRL_FLAG_FIN		0x01 /* RFC 793; FIN|RST|SYN=0x7 */
#define TCP_CTRL_FLAG_RST		0x04 /* RFC 793; FIN|RST|SYN=0x7 */
#define TCP_CTRL_FLAG_SYN		0x02 /* RFC 793; FIN|RST|SYN=0x7 */
#define IH_PARSER_EXCEPTION_STATUS_BITS	0x47 /* read back */
#define IH_PARSER_PPP_PROTOCOL_CODE_0_IPV4	0x21 /* read back */
#define IH_PARSER_PPP_PROTOCOL_CODE_1_IPV6	0x57 /* read back */
#define IH_HEADER_LENGTH_MIN		0x20 /* read back */
#define IH_DS_RUNNER_A_HIGH_CONGESTION_THRESHOLD	0x20 /* read back */
#define IH_DS_RUNNER_A_EXCLUSIVE_CONGESTION_THRESHOLD	0x20 /* read back */

#define IH_ETH0_ROUTE_ADDRESS		0x1c /* read back */
#define IH_ETH1_ROUTE_ADDRESS		0x0c /* read back */
#define IH_ETH2_ROUTE_ADDRESS		0x14 /* read back */
#define IH_WAN_ROUTE_ADDRESS		0x00 /* read back */
#define IH_RUNNER_A_ROUTE_ADDRESS	0x03 /* read back */
#define IH_RUNNER_B_ROUTE_ADDRESS	0x02 /* read back */

#define SBPM_DEFAULT_HYSTERESIS		0x00 /* read back, SBPM global group */
#define SBPM_DEFAULT_THRESHOLD		0x320 /* read back, SBPM global group */
#define SBPM_BASE_ADDRESS		0x00 /* read back */
#define SBPM_LIST_SIZE			0x3ff /* read back */
#define BPM_DEFAULT_HYSTERESIS		0x00 /* cannot be read back: every BPM threshold reads 0 after data_path_init() */

#define BBH_RX_DMA_FIFOS_SIZE_LAG		0x12 /* read back */
#define BBH_RX_DMA_EXCLUSIVE_THRESHOLD_LAG	0x12 /* read back */
#define BBH_RX_SDMA_FIFOS_SIZE_LAG		0x06 /* read back */
#define BBH_RX_SDMA_EXCLUSIVE_THRESHOLD_LAG	0x05 /* read back */
#define BBH_RX_DMA_FIFOS_SIZE_WAN		0x0a /* read back */
#define BBH_RX_DMA_EXCLUSIVE_THRESHOLD_WAN	0x0a /* read back */
#define BBH_RX_SDMA_FIFOS_SIZE_WAN		0x05 /* read back */
#define BBH_RX_SDMA_EXCLUSIVE_THRESHOLD_WAN	0x04 /* read back */

#define BBH_MULTICAST_HEADER_SIZE_FOR_LAN_PORT	0x20 /* read back */
#define BBH_TX_EMAC_PD_FIFO_SIZE_MDU_MODE_DISABLED	0x08 /* read back; the getter decodes it */
#define BBH_TX_EMAC_PD_FIFO_SIZE_MDU_MODE_ENABLED	0x04 /* read back; the getter decodes it */
#define MIN_ETH_PKT_SIZE_WAN		0x40 /* read back */
#define MIN_ETH_PKT_SIZE_LAN		0x40 /* read back */
#define RDD_CPU_TX_ABS_FIFO_SIZE	0x4000 /* read back */

#define _BBh_	""
#define _BBnl_	"\n"

typedef struct
{
	uint32_t mtu_size;
	uint32_t headroom_size;
	uint8_t *rdp_ddr_bm_base;
	uint8_t *rdp_ddr_bm_phys;
	uint32_t runner_ddr_bm_size;
	uint8_t *rdp_ddr_fm_base;
	uint8_t *rdp_ddr_fm_phys;
	uint32_t runner_ddr_fm_size;
	DRV_BBH_FPM_BUFF_SIZE fpm_buff_size_set;
	uint16_t runner_freq;
} data_path_init_params;

int data_path_init(data_path_init_params *dpi_params);

#endif /* _RDP_DATA_PATH_INIT_H_ */
