/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* Not in the AX6000 GPL code (neither the 2019 nor the 2026-11 release). rdd_dhd_helper.h includes it. */
/* its DHD types (rdpa_dhd_init_cfg_t, rdpa_dhd_wakeup_info_t) are rdpa_gpl's */
#include "rdpa_dhd_helper_basic.h"
/* the DHD constants of its inline helpers (dhd_defs.h) and the shell hook rdd_shell.c calls */
#include "dhd_defs.h"
#include "bdmf_shell.h"
void rdd_dhd_helper_shell_cmds_init(bdmfmon_handle_t rdd_dir);

/* the ring of buffers for RX, which only rdd_dhd_helper.c itself uses */
typedef struct {
	uint16_t *wr_idx_addr;
	uint16_t *rd_idx_addr;
	void *ring_base;
	uint32_t wr_idx;
} rdd_dhd_rx_post_ring_t;

int rdd_dhd_helper_aggregation_timeout_set(uint32_t radio_idx, int ac, uint8_t timeout);
int rdd_dhd_helper_aggregation_bypass_cpu_tx_set(uint32_t radio_idx, bdmf_boolean enable);
int rdd_dhd_helper_aggregation_bypass_non_udp_tcp_set(uint32_t radio_idx, bdmf_boolean enable);
int rdd_dhd_helper_aggregation_bypass_tcp_pktlen_set(uint32_t radio_idx, uint8_t pkt_len);

int rdd_dhd_hlp_cfg(uint32_t radio_idx, rdpa_dhd_init_cfg_t *init_cfg, int enable);

/* only for the buffers of RX, which the Runner does not get from this driver */
#define cache_flush_len(addr, len) do { } while (0)
void rdd_dhd_mode_enable(uint32_t radio_idx, bdmf_boolean enable);
