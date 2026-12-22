// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner: transmitting from the CPU through the Runner to the crossbar UniMAC
 * (EMAC 3).
 *
 * The egress TM of the WAN is what the stock's closed rdpa egress_tm sets up through the
 * GPL rdd_tm.c; here the least of it: WAN channel 0 scheduled by rate controllers (as on
 * the stock, whose channel 0 has schedule 1 and BBH destination 0x20, the WAN BBH),
 * rate controller 0 with a budget of 2.5 Gb/s, its queue 0, and WAN flow 0 on channel 0
 * with the CRC added on transmit (crc_calc 1, as the stock's flow 0).
 *
 * A frame goes as the stock's rdpa_cpu_send_sysb() sends one: rdd_cpu_tx() of rdd_cpu.h
 * (GPL), upstream, "egress enqueue" straight into that queue, from the sk_buff's own
 * memory (absolute address). The Runner hands the buffer back through the free index
 * FIFO (its timer task, set up by rdd_cpu_tx_initialize()); rdd_cpu_tx() frees what came
 * back only past 64 pending buffers, so a work item here frees the rest every 100 ms.
 *
 * The UniMAC's local loopback sends what EMAC 3 transmits back into its receiver, so
 * a frame can go CPU -> Runner -> EMAC 3 -> Runner -> CPU RX ring with no cable.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/etherdevice.h>
#include <linux/skbuff.h>
#include <linux/workqueue.h>
#include <linux/seq_file.h>
#include "rdd.h"
#include "rdd_cpu.h"
#include "rdd_tm.h"
#include "unimac_drv.h"
#include "rdp_drv.h"

#define RDP_TX_ETHERTYPE	0x88b5		/* IEEE local experimental */
#define RDP_TX_LEN		128
#define RDP_TX_BUDGET		312500000	/* bytes per second (2.5 Gb/s), the unit of rdd_rate_controller_config():
						 * no limit, as on the stock */
#define RDP_TX_QUEUE		128		/* frames */

static bool rdp_tm_ready;
static bool rdp_tm_was_up;	/* rdp_tm_init() has run before: the next one follows a restart */
static u32 rdp_tx_seq;

/*
 * The upload limit (experimental, 2026-11-09): the Runner's overall upstream rate limiter, with WAN
 * channel 0 attached to it. Everything to the WAN goes through that channel, the flows of the Runner
 * and the frames of the CPU alike. The limiter hands out its budget every 4 ms from a timer task of its
 * own (UPSTREAM_RATE_LIMITER_TIMER_PERIOD) and keeps at most RDP_TX_BURST_MS of it for a burst.
 *
 * Not rate controller 0, as on 2026-11-08: a sustain budget below what the queue needed stopped a core
 * of the Runner (watchdog reason 0x2). In case this does too, a restart of the Runner with a limit set
 * leaves the limit off instead of setting it again into the next stop: it takes a new write of
 * upload_kbps (UCI reload) to try once more.
 *
 * The queue in front of it shrinks with the rate, to about RDP_TX_QUEUE_MS of full frames: the Runner
 * drops at its tail, and a deeper one would only add its delay to every connection.
 */
#define RDP_TX_QUEUE_MIN	16
#define RDP_TX_QUEUE_MS		20
#define RDP_TX_BURST_MS		20
#define RDP_TX_BURST_MIN	(3 * 1536)
#define RDP_TX_BURST_MAX	(0x7fffu << 5)	/* 15-bit mantissa, exponent 0 or 5 */
/* the largest budget per 4 ms the 15-bit mantissa with exponent 5 takes, in kbit/s */
#define RDP_TX_MAX_KBPS		(RDP_TX_BURST_MAX / 4 * 8)

static unsigned int rdp_tx_up_kbps, rdp_tx_up_frames = RDP_TX_QUEUE;
static int rdp_tx_up_set(const char *val, const struct kernel_param *kp);
static const struct kernel_param_ops rdp_tx_up_ops = {
	.set = rdp_tx_up_set,
	.get = param_get_uint,
};
module_param_cb(upload_kbps, &rdp_tx_up_ops, &rdp_tx_up_kbps, 0644);
MODULE_PARM_DESC(upload_kbps,
		 "experimental: the limit of everything to the WAN in kbit/s, kept by the Runner; 0 = none");

/* with the hardware lock held and WAN channel 0 with its queue set up */
static int rdp_tx_up_apply(unsigned int kbps)
{
	RDD_RATE_LIMIT_PARAMS rl = {
		.rate = kbps * 125,
		.limit = clamp_t(u32, kbps * 125 / 1000 * RDP_TX_BURST_MS, RDP_TX_BURST_MIN,
				 RDP_TX_BURST_MAX),
	};
	u32 frames = RDP_TX_QUEUE;
	int err;

	if (kbps) {
		frames = clamp_t(u32, kbps / 8 * RDP_TX_QUEUE_MS / ETH_FRAME_LEN, RDP_TX_QUEUE_MIN,
				 RDP_TX_QUEUE);
		err = rdd_us_overall_rate_limiter_config(&rl) ||
		      rdd_wan_channel_rate_limiter_config(RDD_WAN_CHANNEL_0,
							  BL_LILAC_RDD_RATE_LIMITER_ENABLE,
							  BL_LILAC_RDD_RATE_LIMITER_LOW);
	} else {
		/* rate 0 makes the limiter stop limiting at once */
		err = rdd_wan_channel_rate_limiter_config(RDD_WAN_CHANNEL_0,
							  BL_LILAC_RDD_RATE_LIMITER_DISABLE,
							  BL_LILAC_RDD_RATE_LIMITER_LOW) ||
		      rdd_us_overall_rate_limiter_config(&rl);
	}
	if (!err)
		err = rdd_wan_tx_queue_modify(RDD_WAN_CHANNEL_0, BL_LILAC_RDD_RATE_CONTROLLER_0,
					      BL_LILAC_RDD_QUEUE_0, frames, rdd_queue_profile_disabled, 0);
	if (err)
		return -EIO;
	rdp_tx_up_frames = frames;
	return 0;
}

static int rdp_tx_up_set(const char *val, const struct kernel_param *kp)
{
	unsigned int kbps;
	int err = kstrtouint(val, 10, &kbps);

	if (err)
		return err;
	/* over the top is no limit, not an error: a refused value at loading keeps the module out, and the WAN */
	if (kbps > RDP_TX_MAX_KBPS)
		kbps = 0;
	/* the Runner down (a reset that did not come back): rdp_tm_init() takes the value when it is up */
	if (rdp_hw_lock()) {
		rdp_tx_up_kbps = kbps;
		return 0;
	}
	err = rdp_tm_ready ? rdp_tx_up_apply(kbps) : 0;
	if (!err)
		rdp_tx_up_kbps = kbps;
	rdp_hw_unlock();
	return err;
}

void rdp_tx_qos_show(struct seq_file *s)
{
	seq_printf(s, "upload_kbps=%u\nupload_queue=%u\n", rdp_tx_up_kbps, rdp_tx_up_frames);
}

/* rdd_common.c / rdd_cpu.c (GPL) */
extern bdmf_fastlock int_lock_irq;
extern uint32_t g_cpu_tx_pending_free_indexes_counter;
extern uint32_t g_cpu_tx_sent_abs_packets_counter;
extern uint32_t g_cpu_tx_no_free_skb_counter;
extern uint32_t g_cpu_tx_queue_full_counter;
uint32_t g_cpu_tx_free_list_errors;	/* gpl/rdd_cpu.h */

/* every buffer the Runner has handed back, not only past 64 pending as rdd_cpu_tx() does */
static void rdp_tx_reclaim(struct work_struct *w);
static DECLARE_DELAYED_WORK(rdp_tx_reclaim_work, rdp_tx_reclaim);

void rdp_tx_reclaim_now(void)
{
	unsigned long flags;

	bdmf_fastlock_lock_irq(&int_lock_irq, flags);
	f_rdd_release_free_skb(0);
	bdmf_fastlock_unlock_irq(&int_lock_irq, flags);
}

static void rdp_tx_reclaim(struct work_struct *w)
{
	/* nobody there to restart the Runner: go on through a damaged list, a few entries at a time */
	if (!rdp_wd_active())
		WRITE_ONCE(g_cpu_tx_free_list_errors, 0);
	rdp_tx_reclaim_now();
	schedule_delayed_work(&rdp_tx_reclaim_work, HZ / 10);
}

/* the Runner is about to be reset: no more frames for it, none taken back */
void rdp_tx_quiesce(void)
{
	rdp_tm_ready = false;
	cancel_delayed_work_sync(&rdp_tx_reclaim_work);
}

/*
 * With the block off, not before: the frames it held, which do not come back by themselves, and the tables of
 * rdd_init(). The Runner writes one of them until it stands still. In place of rdd_exit(), which cannot be called
 * twice and does not take a table that is not there; a start that failed may leave either.
 */
void rdp_tx_release(void)
{
	u32 i;

	if (g_cpu_tx_skb_pointers_reference_array) {
		for (i = 0; i < g_cpu_tx_abs_packet_limit; i++)
			if (g_cpu_tx_skb_pointers_reference_array[i])
				bdmf_sysb_free((bdmf_sysb)g_cpu_tx_skb_pointers_reference_array[i]);
		bdmf_free(g_cpu_tx_skb_pointers_reference_array);
		g_cpu_tx_skb_pointers_reference_array = NULL;
	}
	if (g_dhd_tx_cpu_usage_reference_array) {
		bdmf_free(g_dhd_tx_cpu_usage_reference_array);
		g_dhd_tx_cpu_usage_reference_array = NULL;
	}
	if (g_cpu_tx_data_pointers_reference_array) {
		rdp_mm_aligned_free((void *)g_cpu_tx_data_pointers_reference_array,
				    sizeof(rdd_phys_addr_t) * g_cpu_tx_abs_packet_limit);
		g_cpu_tx_data_pointers_reference_array = NULL;
	}
	if (g_free_skb_indexes_fifo_table) {
		rdp_mm_aligned_free((void *)g_free_skb_indexes_fifo_table, sizeof(uint16_t) * g_cpu_tx_abs_packet_limit);
		g_free_skb_indexes_fifo_table = NULL;
	}
	g_cpu_tx_free_list_errors = 0;
}

/*
 * The list of the frames the Runner is done with. It writes it itself, at a pointer in its SRAM: one outside of the
 * list goes into other memory, and wrong entries never came up in normal use. Then it hands no frame back any more.
 */
bool rdp_tx_free_list_ok(void)
{
	u32 tail;

	if (READ_ONCE(g_cpu_tx_free_list_errors) >= RDD_CPU_TX_FREE_LIST_ERRORS_MAX)
		return false;
	MREAD_32((u8 *)DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) + FREE_SKB_INDEXES_DDR_FIFO_TAIL_ADDRESS, tail);
	return tail - (u32)g_free_skb_indexes_fifo_table_physical_address < g_cpu_tx_abs_packet_limit * sizeof(uint16_t);
}

void rdp_tx_stats_show(struct seq_file *s)
{
	seq_printf(s, "CPU TX: sent %u, pending free %u, no free index %u, queue full %u\n",
		   g_cpu_tx_sent_abs_packets_counter, g_cpu_tx_pending_free_indexes_counter,
		   g_cpu_tx_no_free_skb_counter, g_cpu_tx_queue_full_counter);
}

/* rdd_interworking.c (GPL) */
BL_LILAC_RDD_ERROR_DTE rdd_us_wan_flow_config(uint32_t xi_wan_flow,
					      RDD_WAN_CHANNEL_ID xi_wan_channel,
					      uint32_t xi_wan_port_or_fstat,
					      BL_LILAC_RDD_TX_CRC_CALC_DTE xi_crc_calc,
					      int xi_ptm_bonding,
					      uint8_t xi_pbits_to_queue_table_index,
					      uint8_t xi_traffic_class_to_queue_table_index);

int rdp_tm_init(struct device *dev)
{
	RDD_RATE_CONTROLLER_PARAMS rc = {
		.sustain_budget = RDP_TX_BUDGET,
	};
	int err;

	err = rdd_wan_channel_set(RDD_WAN_CHANNEL_0, RDD_WAN_CHANNEL_SCHEDULE_RATE_CONTROL,
				  RDD_US_PEAK_SCHEDULING_MODE_ROUND_ROBIN);
	if (!err)
		err = rdd_rate_controller_config(RDD_WAN_CHANNEL_0, BL_LILAC_RDD_RATE_CONTROLLER_0,
						 &rc);
	if (!err)
		err = rdd_wan_tx_queue_config(RDD_WAN_CHANNEL_0, BL_LILAC_RDD_RATE_CONTROLLER_0,
					      BL_LILAC_RDD_QUEUE_0, RDP_TX_QUEUE,
					      rdd_queue_profile_disabled, 0);
	if (!err)
		err = rdd_us_wan_flow_config(0, RDD_WAN_CHANNEL_0, 0, BL_LILAC_RDD_CRC_CALC_ENABLE,
					     0, 0, 0);
	rdp_tx_up_frames = RDP_TX_QUEUE;
	/* after a restart the limit stays off: it may be what stopped the Runner */
	if (rdp_tm_was_up && rdp_tx_up_kbps) {
		dev_warn(dev, "WAN TM: upload limit of %u kbit/s off after the restart; write upload_kbps again to retry\n",
			 rdp_tx_up_kbps);
		rdp_tx_up_kbps = 0;
	}
	if (!err && rdp_tx_up_kbps)
		err = rdp_tx_up_apply(rdp_tx_up_kbps);
	if (err) {
		dev_err(dev, "WAN TM: rdd error %d\n", err);
		return -EIO;
	}
	rdp_tm_ready = true;
	rdp_tm_was_up = true;
	schedule_delayed_work(&rdp_tx_reclaim_work, HZ / 10);
	if (rdp_tx_up_kbps)
		dev_info(dev, "WAN TM: channel 0, rate controller 0, queue 0 of %u frames, flow 0, upload limit %u kbit/s\n",
			 rdp_tx_up_frames, rdp_tx_up_kbps);
	else
		dev_info(dev, "WAN TM: channel 0, rate controller 0, queue 0, flow 0\n");
	return 0;
}

/*
 * Hand one linear sk_buff to the Runner for EMAC 3. On success the Runner owns it until
 * it comes back through the free index FIFO (bdmf_sysb_free()); on an error the caller
 * still owns it.
 */
static int rdp_tx_args(struct device *dev, struct sk_buff *skb, rdd_cpu_tx_args_t *args);

int rdp_tx_skb(struct device *dev, struct sk_buff *skb)
{
	rdd_cpu_tx_args_t args = {
		.traffic_dir = rdpa_dir_us,
		.mode = rdd_cpu_tx_mode_egress_enq,
		.buffer_type = rdd_host_buffer,
		.wan_flow = 0,
		.direction.us = {
			.wan_channel = RDD_WAN_CHANNEL_0,
			.rate_controller = BL_LILAC_RDD_RATE_CONTROLLER_0,
			.queue = BL_LILAC_RDD_QUEUE_0,
		},
	};

	return rdp_tx_args(dev, skb, &args);
}

/* to a socket of the switch: the Runner writes the Broadcom tag itself for this logical EMAC */
int rdp_tx_skb_lan(struct device *dev, struct sk_buff *skb, unsigned int port)
{
	rdd_cpu_tx_args_t args = {
		.traffic_dir = rdpa_dir_ds,
		.mode = rdd_cpu_tx_mode_egress_enq,
		.buffer_type = rdd_host_buffer,
		.direction.ds = {
			.emac_id = BL_LILAC_RDD_EMAC_ID_0 + port,
			.queue_id = BL_LILAC_RDD_QUEUE_0,
		},
	};

	return rdp_tx_args(dev, skb, &args);
}

static int rdp_tx_args(struct device *dev, struct sk_buff *skb, rdd_cpu_tx_args_t *args)
{
	dma_addr_t dma;
	int err;

	if (!rdp_tm_ready)
		return -ENODEV;
	/* rdd_cpu_tx() takes the buffer by VIRT_TO_PHYS() of bcm_mm.h: it must be the real one */
	if (VIRT_TO_PHYS(skb->data) != virt_to_phys(skb->data))
		return -EFAULT;
	/*
	 * The Runner is not coherent: write the frame out of the CPU caches. With
	 * dma-direct and no bounce buffer (32-bit mask, all RAM below 4 GB) the DMA address
	 * is the physical one and unmapping a DMA_TO_DEVICE mapping does nothing, so the
	 * mapping is dropped at once; the sk_buff itself stays until the Runner hands it back.
	 */
	dma = dma_map_single(dev, skb->data, skb->len, DMA_TO_DEVICE);
	if (dma_mapping_error(dev, dma))
		return -ENOMEM;
	dma_unmap_single(dev, dma, skb->len, DMA_TO_DEVICE);
	if (dma != virt_to_phys(skb->data))
		return -EFAULT;

	err = rdd_cpu_tx(args, skb, skb->len);
	if (err == BL_LILAC_RDD_ERROR_CPU_TX_QUEUE_FULL || err == BL_LILAC_RDD_ERROR_NO_FREE_SKB)
		return -EBUSY;
	return err ? -EIO : 0;
}

static int rdp_tx_one(struct device *dev)
{
	struct sk_buff *skb;
	struct ethhdr *eth;
	u8 *p;
	int err;

	skb = alloc_skb(RDP_TX_LEN, GFP_KERNEL);
	if (!skb)
		return -ENOMEM;
	p = skb_put_zero(skb, RDP_TX_LEN);
	eth = (struct ethhdr *)p;
	eth_broadcast_addr(eth->h_dest);
	eth->h_source[0] = 0x02;	/* locally administered */
	eth->h_source[4] = 0x49;
	eth->h_source[5] = 0x08;
	eth->h_proto = htons(RDP_TX_ETHERTYPE);
	snprintf(p + ETH_HLEN, RDP_TX_LEN - ETH_HLEN, "BCM4908-RDP %08x", rdp_tx_seq++);

	err = rdp_tx_skb(dev, skb);
	if (err)
		kfree_skb(skb);
	return err;
}

int rdp_tx_test(struct device *dev, unsigned int n)
{
	unsigned int i;
	int err = 0;

	for (i = 0; i < n; i++) {
		err = rdp_tx_one(dev);
		if (err)
			break;
	}
	dev_info(dev, "TX: %u of %u test frames handed to the Runner%s\n", i, n,
		 err ? " (stopped on an error)" : "");
	return err;
}

void rdp_emac_loopback(struct device *dev, bool on)
{
	mac_hwapi_set_loopback(RDP_EMAC, on ? MAC_LPBK_LOCAL : MAC_LPBK_NONE);
	dev_info(dev, "EMAC %d: local loopback %s\n", RDP_EMAC, on ? "on" : "off");
}
