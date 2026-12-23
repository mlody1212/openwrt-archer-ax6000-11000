// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner: the CPU RX rings, the CPU reason -> queue map
 * and the Runner's crossbar UniMAC (EMAC 3). The crossbar of patch 704 has EMAC 3 on
 * the RGMII of the BCM53134 (sockets 5-8); the WAN stays on the SF2.
 *
 * The rings are set up as the stock's rdpa_cpu leaves them (RING_DESCRIPTORS_TABLE of
 * stage 0.3): 16-byte descriptors, ring N raising interrupt N. Every CPU RX queue (0-7)
 * gets a ring with valid buffers, so that whatever queue the microcode picks, it writes
 * into memory of ours, and every reason of both directions goes to queue 3, as most of
 * them do on the stock. The descriptor protocol is the one of rdp_cpu_ring_inline.h
 * for WL4908 (GPL): word 2 holds the buffer address (31 bits) and in bit 31 the owner,
 * set by the Runner when it hands a frame over, cleared by the host when it hands the
 * buffer back. The Runner is big-endian: with FIRMWARE_LITTLE_ENDIAN (as WL4908 is built)
 * swap4bytes() of access_macros.h is a byte swap (rev32), for the descriptors in DDR as
 * for the Runner's registers, the UniMAC's included.
 *
 * Stage 2a polls the rings from debugfs (bcm4908-rdp/rx) and requests no interrupt:
 * every frame found is printed and its buffer handed back at once.
 */
#include <linux/kernel.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/debugfs.h>
#include <linux/moduleparam.h>
#include <linux/spinlock.h>
#include <linux/seq_file.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include "rdd.h"
#include "rdd_cpu.h"
#include "rdp_cpu_ring_defs.h"
#include "rdp_drv_bbh.h"
#include "unimac_drv.h"
#include "rdp_drv.h"

#define RDP_RX_QUEUES	CPU_RX_NUMBER_OF_QUEUES
/*
 * Longer than any frame that should arrive: a command list gone wrong was seen to make the Runner
 * write 4092 bytes of a frame here, and nothing but this size stops that write.
 */
#define RDP_RX_BUF	4096
#define RDP_RX_FRAME_MAX	2048
#define RDP_RX_OWNER	0x80000000u	/* word 2: set = the host's */
#define RDP_RX_SHOW	16		/* frames printed per read of debugfs rx */
#define RDP_RX_DIAG_FRAMES	8
#define RDP_RX_POISON	0xa5

/* the stock's sizes where it has a ring (1: 128, 3 and 4: 512, 7: 128) */
static const u16 rdp_rx_entries[RDP_RX_QUEUES] = { 64, 128, 64, 512, 512, 64, 64, 128 };

struct rdp_rx_ring {
	CPU_RX_DESCRIPTOR *desc;	/* coherent, so uncached */
	dma_addr_t desc_dma;
	void **buf;
	dma_addr_t *buf_dma;
	u32 entries;
	u32 head;
	u64 frames;
};

static struct device *rdp_rx_dev;
u64 rdp_rx_overlong;
u32 rdp_rx_overlong_len, rdp_rx_overlong_port, rdp_rx_overlong_reason;
static int rdp_emac_rate = rdpa_emac_rate_1g;
static bool rdp_emac_full = true;
/* without a PHY both stay allowed; with one they are what the two ends agreed on (rdp_net_adjust_link()) */
static bool rdp_emac_rx_pause = true, rdp_emac_tx_pause = true;
static struct rdp_rx_ring rdp_rx[RDP_RX_QUEUES];
static DEFINE_MUTEX(rdp_rx_lock);
static bool rdp_rx_ready;
static bool rdp_rx_net;		/* ring 3 belongs to rnr0's NAPI, not to debugfs rx */
static struct {
	u64 c[4];
	u32 last[4];
	bool valid;
} rdp_emac_stats;
static void rdp_emac_stats_read(u32 *v);
static u64 rdp_rx_reasons[2][64];
#define RDP_RX_REASON_FLOW_MISS	41

/* rx_diag only: a poisoned area behind each buffer shows a write past its end */
#define RDP_RX_GUARD	12288
static u64 rdp_rx_guard_hits;
static u32 rdp_rx_guard_max, rdp_rx_len_max;

struct rdp_rx_diag_frame {
	u64 seq;
	dma_addr_t buf_dma;
	u32 word0;
	u32 word1;
	u32 word2;
	u32 word3;
	u32 len;
	u32 queue;
	u32 slot;
	u8 data[RDP_RX_BUF];
};

static bool rx_diag;
module_param(rx_diag, bool, 0444);
MODULE_PARM_DESC(rx_diag, "Poison RX buffers and save the last frames in debugfs rx_last");

static struct rdp_rx_diag_frame rdp_rx_diag_frames[RDP_RX_DIAG_FRAMES];
static bool rx_diag_magic;
module_param(rx_diag_magic, bool, 0644);
MODULE_PARM_DESC(rx_diag_magic, "rx_diag: capture only frames with the test's mark");
static DEFINE_SPINLOCK(rdp_rx_diag_lock);
static u64 rdp_rx_diag_seq;
static u32 rdp_rx_diag_next;

static enum dma_data_direction rdp_rx_dma_direction(void)
{
	/* Poisoning is a host write and needs a bidirectional DMA mapping. */
	return rx_diag ? DMA_BIDIRECTIONAL : DMA_FROM_DEVICE;
}

static u32 rdp_rx_map_size(void)
{
	return rx_diag ? RDP_RX_BUF + RDP_RX_GUARD : RDP_RX_BUF;
}

static void rdp_rx_guard_check(u8 *buf, u32 len)
{
	u8 *g = buf + RDP_RX_BUF;
	u32 last;

	if (len > rdp_rx_len_max)
		rdp_rx_len_max = len;
	if (!memchr_inv(g, RDP_RX_POISON, RDP_RX_GUARD))
		return;
	rdp_rx_guard_hits++;
	for (last = RDP_RX_GUARD; last && g[last - 1] == RDP_RX_POISON; last--)
		;
	if (last > rdp_rx_guard_max)
		rdp_rx_guard_max = last;
	memset(g, RDP_RX_POISON, RDP_RX_GUARD);
}

static void rdp_rx_diag_capture(u32 q, u32 i, volatile CPU_RX_DESCRIPTOR *d, u32 len)
{
	struct rdp_rx_ring *r = &rdp_rx[q];
	struct rdp_rx_diag_frame *f;

	if (rx_diag_magic) {
		u32 at, end = min_t(u32, len, 128);

		for (at = 0; at + 4 <= end; at++)
			if (!memcmp((u8 *)r->buf[i] + at, "FC2C", 4))
				break;
		if (at + 4 > end)
			return;
	}
	spin_lock_bh(&rdp_rx_diag_lock);
	f = &rdp_rx_diag_frames[rdp_rx_diag_next];
	f->seq = ++rdp_rx_diag_seq;
	f->buf_dma = r->buf_dma[i];
	f->word0 = swap4bytes(d->word0);
	f->word1 = swap4bytes(d->word1);
	f->word2 = swap4bytes(d->word2);
	f->word3 = swap4bytes(d->word3);
	f->len = len;
	f->queue = q;
	f->slot = i;
	memcpy(f->data, r->buf[i], RDP_RX_BUF);
	rdp_rx_guard_check(r->buf[i], len);
	rdp_rx_diag_next = (rdp_rx_diag_next + 1) % RDP_RX_DIAG_FRAMES;
	spin_unlock_bh(&rdp_rx_diag_lock);
}

/* GPL rdd_cpu.c: the table index form (rdd_cpu_reason_to_cpu_rx_queue() is index 0 only) */
BL_LILAC_RDD_ERROR_DTE _rdd_cpu_reason_to_cpu_rx_queue(rdpa_cpu_reason xi_cpu_reason,
						       BL_LILAC_RDD_CPU_RX_QUEUE_DTE xi_queue_id,
						       rdpa_traffic_dir xi_direction,
						       uint32_t xi_table_index);

/* the same buffers, new ownership: from a reset of the Runner, and from the first start */
static int rdp_rx_ring_arm(u32 q)
{
	struct rdp_rx_ring *r = &rdp_rx[q];
	u32 i;

	for (i = 0; i < r->entries; i++) {
		memset(&r->desc[i], 0, sizeof(r->desc[i]));
		r->desc[i].word2 = swap4bytes((u32)r->buf_dma[i]);	/* owner: the Runner */
	}
	r->head = 0;
	wmb();

	return rdd_ring_init(q, 0, (u32)r->desc_dma, r->entries, sizeof(CPU_RX_DESCRIPTOR),
			     q, 0, 0, 0) ? -EIO : 0;
}

static int rdp_rx_ring_init(struct device *dev, u32 q)
{
	struct rdp_rx_ring *r = &rdp_rx[q];
	u32 i;
	int err;

	r->entries = rdp_rx_entries[q];
	r->desc = dmam_alloc_coherent(dev, r->entries * sizeof(*r->desc), &r->desc_dma,
				      GFP_KERNEL);
	r->buf = devm_kcalloc(dev, r->entries, sizeof(*r->buf), GFP_KERNEL);
	r->buf_dma = devm_kcalloc(dev, r->entries, sizeof(*r->buf_dma), GFP_KERNEL);
	if (!r->desc || !r->buf || !r->buf_dma)
		return -ENOMEM;
	/* the Runner takes 32-bit ring and 31-bit buffer addresses */
	if (upper_32_bits(r->desc_dma))
		return -ERANGE;

	for (i = 0; i < r->entries; i++) {
		/* a power of two: kmalloc() aligns it to its size, so to whole cache lines */
		r->buf[i] = devm_kmalloc(dev, rdp_rx_map_size(), GFP_KERNEL);
		if (!r->buf[i])
			return -ENOMEM;
		if (rx_diag)
			memset(r->buf[i], RDP_RX_POISON, rdp_rx_map_size());
		r->buf_dma[i] = dma_map_single(dev, r->buf[i], rdp_rx_map_size(),
					       rdp_rx_dma_direction());
		err = dma_mapping_error(dev, r->buf_dma[i]);
		if (err)
			return err;
		if (r->buf_dma[i] & ~(dma_addr_t)0x7fffffff)
			return -ERANGE;
	}
	return rdp_rx_ring_arm(q);
}

static int rdp_rx_reasons_init(void)
{
	u32 t, reason;

	for (reason = 0; reason < RDD_CPU_REASON_TO_CPU_RX_QUEUE_TABLE_SIZE2; reason++) {
		for (t = 0; t <= CPU_REASON_WAN1_TABLE_INDEX; t++)
			if (_rdd_cpu_reason_to_cpu_rx_queue(reason, RDP_RX_MAIN, rdpa_dir_ds, t))
				return -EIO;
		for (t = 0; t <= CPU_REASON_LAN_TABLE_INDEX; t++)
			if (_rdd_cpu_reason_to_cpu_rx_queue(reason, RDP_RX_MAIN, rdpa_dir_us, t))
				return -EIO;
	}
	return 0;
}

/* the crossbar UniMAC as the stock's mac_drv_unimac.c brings up its port 3 (GMII direct) */
static void rdp_emac_init(struct device *dev)
{
	rdpa_emac_cfg_t cfg = {};
	S_UNIMAC_CMD_REG cmd;
	u32 before;

	UNIMAC_READ32_REG(RDP_EMAC, CMD, cmd);
	before = *(u32 *)&cmd;

	mac_hwapi_init_emac(RDP_EMAC);
	mac_hwapi_set_external_conf(RDP_EMAC, 0);
	mac_hwapi_set_unimac_cfg(RDP_EMAC, 1);
	mac_hwapi_get_configuration(RDP_EMAC, &cfg);
	/* the BCM53134's IMP is forced to 1000/full; a PHY tells otherwise through rdp_emac_link() */
	cfg.rate = rdp_emac_rate;
	cfg.full_duplex = rdp_emac_full;
	cfg.rx_flow_control = rdp_emac_rx_pause;
	cfg.tx_flow_control = rdp_emac_tx_pause;
	mac_hwapi_set_configuration(RDP_EMAC, &cfg);
	mac_hwapi_set_rxtx_enable(RDP_EMAC, 1, 1);

	UNIMAC_READ32_REG(RDP_EMAC, CMD, cmd);
	dev_info(dev, "EMAC %d: CMD 0x%08x -> 0x%08x\n", RDP_EMAC, before, *(u32 *)&cmd);
}

/* from the link state of the PHY behind EMAC 3 */
void rdp_emac_link(int speed, bool full, bool rx_pause, bool tx_pause)
{
	rdpa_emac_cfg_t cfg = {};

	/* kept, also with the block off: rdp_emac_init() sets it after a restart */
	rdp_emac_rate = speed == 2500 ? rdpa_emac_rate_2_5g : speed == 100 ? rdpa_emac_rate_100m :
			speed == 10 ? rdpa_emac_rate_10m : rdpa_emac_rate_1g;
	rdp_emac_full = full;
	rdp_emac_rx_pause = rx_pause;
	rdp_emac_tx_pause = tx_pause;
	if (rdp_hw_lock())
		return;
	/* a restart that failed half way: without the CPU rings its receiver stays off */
	if (rdp_rx_ready) {
		mac_hwapi_get_configuration(RDP_EMAC, &cfg);
		cfg.rate = rdp_emac_rate;
		cfg.full_duplex = full;
		cfg.rx_flow_control = rx_pause;
		cfg.tx_flow_control = tx_pause;
		mac_hwapi_set_configuration(RDP_EMAC, &cfg);
		mac_hwapi_set_rxtx_enable(RDP_EMAC, 1, 1);
	}
	rdp_hw_unlock();
}

/*
 * An interrupt per so many frames, or this long after the first. The stock firmware has 500 us, 32; with
 * 100 us TCP to the router takes 27 % of the CPU instead of 38 %, for 0.02 ms more on a ping.
 */
static unsigned int rx_usecs = 100;
module_param(rx_usecs, uint, 0644);
MODULE_PARM_DESC(rx_usecs, "Interrupt of the CPU ring at the latest after so many microseconds (0: for every frame)");
static unsigned int rx_frames = 32;
module_param(rx_frames, uint, 0644);
MODULE_PARM_DESC(rx_frames, "Interrupt of the CPU ring after so many frames");

void rdp_rx_coalesce(void)
{
	static bool on;

	if (READ_ONCE(rx_usecs)) {
		on = true;
		rdd_cpu_rx_interrupt_coalescing_config(RDP_RX_MAIN, READ_ONCE(rx_usecs), READ_ONCE(rx_frames));
	} else if (on) {
		rdd_cpu_rx_interrupt_coalescing_config(RDP_RX_MAIN, 0, 0);
	}
}

int rdp_rx_init(struct device *dev)
{
	u32 q;
	int err;

	BUILD_BUG_ON(sizeof(CPU_RX_DESCRIPTOR) != 16);
	rdp_rx_dev = dev;
	for (q = 0; q < RDP_RX_QUEUES; q++) {
		err = rdp_rx_ring_init(dev, q);
		if (err) {
			dev_err(dev, "CPU RX ring %u: %d\n", q, err);
			return err;
		}
	}
	err = rdp_rx_reasons_init();
	if (err) {
		dev_err(dev, "CPU reason map: %d\n", err);
		return err;
	}
	rdp_rx_ready = true;
	rdp_rx_coalesce();
	dev_info(dev, "CPU RX: %d rings, every reason to queue %d\n", RDP_RX_QUEUES, RDP_RX_MAIN);

	/* only now: until here a frame trapped to the CPU had no ring to go to */
	rdp_emac_init(dev);
	return 0;
}

void rdp_rx_quiesce(void)
{
	rdp_rx_ready = false;
}

int rdp_rx_restart(struct device *dev)
{
	u32 q;
	int err;

	for (q = 0; q < RDP_RX_QUEUES; q++) {
		err = rdp_rx_ring_arm(q);
		if (err)
			return err;
	}
	err = rdp_rx_reasons_init();
	if (err)
		return err;
	rdp_rx_ready = true;
	rdp_rx_coalesce();
	rdp_emac_init(dev);
	/* the block went off and took the counters along */
	rdp_emac_stats_read(rdp_emac_stats.last);
	return 0;
}

static u32 rdp_rx_drop_counter(u32 q)
{
	RDD_RING_DESCRIPTORS_TABLE_DTS *t = (RDD_RING_DESCRIPTORS_TABLE_DTS *)
		(DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) + RING_DESCRIPTORS_TABLE_ADDRESS);
	u32 v;

	RDD_RING_DESCRIPTOR_DROP_COUNTER_READ(v, &t->entry[q]);
	return v;
}

/* one host-owned descriptor: print it (the first frames), hand the buffer back */
static void rdp_rx_take(struct seq_file *s, u32 q, u32 i, int *shown)
{
	struct rdp_rx_ring *r = &rdp_rx[q];
	volatile CPU_RX_DESCRIPTOR *d = &r->desc[i];
	CPU_RX_DESCRIPTOR rx;
	u32 len;

	rx.word0 = swap4bytes(d->word0);
	rx.word1 = swap4bytes(d->word1);
	rx.word3 = swap4bytes(d->word3);
	len = rx.packet_length;
	r->frames++;
	rdp_rx_reasons[rx.src_port == 0 ? 0 : 1][rx.reason & 63]++;

	if (rx_diag || *shown < RDP_RX_SHOW)
		dma_sync_single_for_cpu(rdp_rx_dev, r->buf_dma[i], rdp_rx_map_size(),
					rdp_rx_dma_direction());
	if (rx_diag)
		rdp_rx_diag_capture(q, i, d, len);
	if (*shown < RDP_RX_SHOW) {
		seq_printf(s, "q%u[%u] len %u src_port %u reason %u flow %u type %u ssid %u w0 %08x w1 %08x w3 %08x\n",
			   q, i, len, rx.source_port, rx.reason, rx.flow_id, rx.descriptor_type,
			   rx.dst_ssid, rx.word0, rx.word1, rx.word3);
		seq_hex_dump(s, "  ", DUMP_PREFIX_OFFSET, 16, 1, r->buf[i],
			     min_t(u32, len, 64), false);
		(*shown)++;
	}
	if (rx_diag)
		memset(r->buf[i], RDP_RX_POISON, RDP_RX_BUF);
	dma_sync_single_for_device(rdp_rx_dev, r->buf_dma[i], rdp_rx_map_size(),
				   rdp_rx_dma_direction());
	d->word0 = 0;
	d->word1 = 0;
	d->word3 = 0;
	wmb();
	d->word2 = swap4bytes((u32)r->buf_dma[i]);	/* back to the Runner */
}

struct device *rdp_rx_dev_get(void)
{
	return rdp_rx_dev;
}

void rdp_rx_net_attach(bool on)
{
	mutex_lock(&rdp_rx_lock);
	rdp_rx_net = on;
	mutex_unlock(&rdp_rx_lock);
}

static inline bool rdp_rx_host_owned(struct rdp_rx_ring *r)
{
	return swap4bytes(r->desc[r->head].word2) & RDP_RX_OWNER;
}

bool rdp_rx_pending(void)
{
	return rdp_rx_host_owned(&rdp_rx[RDP_RX_MAIN]);
}

/* NAPI of rnr0: up to budget frames of ring 3, copied into new sk_buffs */
int rdp_rx_poll(struct net_device *ndev, struct napi_struct *napi, int budget)
{
	struct rdp_rx_ring *r = &rdp_rx[RDP_RX_MAIN];
	int done = 0;

	while (done < budget && rdp_rx_host_owned(r)) {
		volatile CPU_RX_DESCRIPTOR *d = &r->desc[r->head];
		CPU_RX_DESCRIPTOR rx;
		struct sk_buff *skb;
		u32 i = r->head, len;

		dma_rmb();
		rx.word0 = swap4bytes(d->word0);
		rx.word1 = swap4bytes(d->word1);
		len = rx.packet_length;
		r->frames++;
		rdp_rx_reasons[rx.src_port == 0 ? 0 : 1][rx.reason & 63]++;

		if (len < ETH_HLEN || len > RDP_RX_FRAME_MAX) {
			ndev->stats.rx_length_errors++;
			if (len > RDP_RX_FRAME_MAX) {
				/* the watchdog's business: no such frame comes from a healthy Runner */
				rdp_rx_overlong_len = len;
				rdp_rx_overlong_port = (rx.word0 >> 14) & 0x1f;
				rdp_rx_overlong_reason = rx.reason;
				WRITE_ONCE(rdp_rx_overlong, rdp_rx_overlong + 1);
			}
			if (rx_diag) {
				dma_sync_single_for_cpu(rdp_rx_dev, r->buf_dma[i], rdp_rx_map_size(),
							rdp_rx_dma_direction());
				rdp_rx_diag_capture(RDP_RX_MAIN, i, d, len);
			}
		} else {
			dma_sync_single_for_cpu(rdp_rx_dev, r->buf_dma[i],
						rx_diag ? rdp_rx_map_size() : len,
						rdp_rx_dma_direction());
			if (rx_diag)
				rdp_rx_diag_capture(RDP_RX_MAIN, i, d, len);
			skb = napi_alloc_skb(napi, len);
			if (skb) {
				struct net_device *lan = READ_ONCE(rdp_lan_conduit);
				/* the Runner's source port: 0 is EMAC 3, the sockets of the switch are above */
				bool from_lan = (rx.word0 >> 14) & 0x1f;

				skb_put_data(skb, r->buf[i], len);
				if (rx.reason == RDP_RX_REASON_FLOW_MISS)
					rdp_flow_tos_note(skb->data, len, from_lan);
				if ((from_lan && !lan) || (!from_lan && !netif_running(ndev))) {
					/* the switch shows EMAC 0 what it sends to the CPU's port anyway */
					dev_kfree_skb_any(skb);
				} else if (from_lan) {
					skb->protocol = eth_type_trans(skb, lan);
					lan->stats.rx_packets++;
					lan->stats.rx_bytes += len;
					napi_gro_receive(napi, skb);
				} else {
					skb->protocol = eth_type_trans(skb, ndev);
					ndev->stats.rx_packets++;
					ndev->stats.rx_bytes += len;
					napi_gro_receive(napi, skb);
				}
			} else {
				ndev->stats.rx_dropped++;
			}
		}
		if (rx_diag)
			memset(r->buf[i], RDP_RX_POISON, RDP_RX_BUF);
		/* the CPU wrote nothing there: cleaning the frame's own lines is all there is to do */
		dma_sync_single_for_device(rdp_rx_dev, r->buf_dma[i],
					   rx_diag ? rdp_rx_map_size() : min(len, rdp_rx_map_size()),
					   rdp_rx_dma_direction());
		d->word0 = 0;
		d->word1 = 0;
		d->word3 = 0;
		wmb();
		d->word2 = swap4bytes((u32)r->buf_dma[i]);	/* back to the Runner */
		r->head = (r->head + 1) % r->entries;
		done++;
	}
	return done;
}

int rdp_rx_show(struct seq_file *s)
{
	int shown = 0;
	u32 q, n;

	if (!rdp_rx_ready) {
		seq_puts(s, "CPU RX not set up (load with start=1 rx=1)\n");
		return 0;
	}
	mutex_lock(&rdp_rx_lock);
	for (q = 0; q < RDP_RX_QUEUES; q++) {
		struct rdp_rx_ring *r = &rdp_rx[q];

		if (q == RDP_RX_MAIN && rdp_rx_net)
			continue;	/* rnr0 takes these */
		/* in ring order, as the Runner fills it */
		for (n = 0; n < r->entries; n++) {
			if (!(swap4bytes(r->desc[r->head].word2) & RDP_RX_OWNER))
				break;
			dma_rmb();
			rdp_rx_take(s, q, r->head, &shown);
			r->head = (r->head + 1) % r->entries;
		}
	}
	for (q = 0; q < RDP_RX_QUEUES; q++)
		seq_printf(s, "ring %u: %u entries, head %u, frames %llu, Runner drops %u\n", q,
			   rdp_rx[q].entries, rdp_rx[q].head, rdp_rx[q].frames,
			   rdp_rx_drop_counter(q));
	for (q = 0; q < 2; q++)
		for (n = 0; n < 64; n++)
			if (rdp_rx_reasons[q][n])
				seq_printf(s, "%s reason %u: %llu\n", q ? "src!=0" : "src 0", n,
					   rdp_rx_reasons[q][n]);
	mutex_unlock(&rdp_rx_lock);
	if (rx_diag)
		seq_printf(s, "rx guard: hits %llu furthest %u longest frame %u\n", rdp_rx_guard_hits,
			   rdp_rx_guard_max, rdp_rx_len_max);
	return 0;
}

static int rdp_rx_diag_show(struct seq_file *s, void *unused)
{
	struct rdp_rx_diag_frame *frames;
	u32 count, next, n;

	if (!rx_diag) {
		seq_puts(s, "rx_diag=0: load the module with rx_diag=1 to capture frames\n");
		return 0;
	}
	frames = kcalloc(RDP_RX_DIAG_FRAMES, sizeof(*frames), GFP_KERNEL);
	if (!frames)
		return -ENOMEM;

	spin_lock_bh(&rdp_rx_diag_lock);
	count = min_t(u64, rdp_rx_diag_seq, RDP_RX_DIAG_FRAMES);
	next = rdp_rx_diag_next;
	memcpy(frames, rdp_rx_diag_frames, sizeof(rdp_rx_diag_frames));
	spin_unlock_bh(&rdp_rx_diag_lock);

	for (n = 0; n < count; n++) {
		struct rdp_rx_diag_frame *f = &frames[(next + RDP_RX_DIAG_FRAMES - 1 - n) %
							 RDP_RX_DIAG_FRAMES];

		seq_printf(s, "seq %llu q%u[%u] len %u word0 %08x word1 %08x word2 %08x word3 %08x\n",
			   f->seq, f->queue, f->slot, f->len, f->word0, f->word1, f->word2, f->word3);
		seq_printf(s, "  word2_addr %08x buf_dma %08x\n",
			   f->word2 & ~RDP_RX_OWNER, (u32)f->buf_dma);
		seq_hex_dump(s, "  ", DUMP_PREFIX_OFFSET, 16, 1, f->data, RDP_RX_BUF, false);
	}
	kfree(frames);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rdp_rx_diag);

void rdp_rx_diag_debugfs_init(struct dentry *dir)
{
	debugfs_create_file("rx_last", 0400, dir, NULL, &rdp_rx_diag_fops);
}

/* the crossbar UniMAC and its BBH (the WAN BBH of the Runner) */
bool rdp_emac0_up;

/* for the watchdog: frames in, frames dropped since the last call, frames out by any way */
/*
 * What EMAC 3 counted, the frames the Runner forwarded by itself included: the kernel sees those nowhere.
 * Once a tick of the watchdog, under the lock of the hardware, from 32 bits that wrap.
 */
static void rdp_emac_stats_read(u32 *v)
{
	UNIMAC_READ32_MIB(RDP_EMAC, GRPKT, v[0]);
	UNIMAC_READ32_MIB(RDP_EMAC, GRBYT, v[1]);
	UNIMAC_READ32_MIB(RDP_EMAC, GTPKT, v[2]);
	UNIMAC_READ32_MIB(RDP_EMAC, GTBYT, v[3]);
}

void rdp_emac_stats_update(void)
{
	u32 v[4];
	unsigned int i;

	rdp_emac_stats_read(v);
	for (i = 0; i < 4; i++) {
		WRITE_ONCE(rdp_emac_stats.c[i], rdp_emac_stats.c[i] + (u32)(v[i] - rdp_emac_stats.last[i]));
		rdp_emac_stats.last[i] = v[i];
	}
	WRITE_ONCE(rdp_emac_stats.valid, true);
}

void rdp_emac_stats_get(struct rtnl_link_stats64 *s)
{
	if (!READ_ONCE(rdp_emac_stats.valid))
		return;
	s->rx_packets = READ_ONCE(rdp_emac_stats.c[0]);
	s->rx_bytes = READ_ONCE(rdp_emac_stats.c[1]);
	s->tx_packets = READ_ONCE(rdp_emac_stats.c[2]);
	s->tx_bytes = READ_ONCE(rdp_emac_stats.c[3]);
}

/* what an EMAC really sent, for the watchdog: 0 towards the switch, 1 the WAN */
u32 rdp_emac_tx_frames(unsigned int way)
{
	u32 v = 0;

	if (way)
		UNIMAC_READ32_MIB(RDP_EMAC, GTPKT, v);
	else if (rdp_emac0_up)
		UNIMAC_READ32_MIB(0, GTPKT, v);
	return v;
}

/* pause frames from the other end: the EMAC keeps still for as long as they ask */
u32 rdp_emac_pause_frames(unsigned int way)
{
	u32 v = 0;

	if (way)
		UNIMAC_READ32_MIB(RDP_EMAC, GRXPF, v);
	else if (rdp_emac0_up)
		UNIMAC_READ32_MIB(0, GRXPF, v);
	return v;
}

void rdp_traffic_read(u32 *in, u32 *dropped, u64 *out)
{
	DRV_BBH_RX_COUNTERS rxc = {};
	u64 o = 0;
	u32 v, q;

	fi_bl_drv_bbh_rx_get_counters(DRV_BBH_WAN, &rxc);
	*dropped = rxc.runner_congestion + rxc.no_bpm_bn_error + rxc.no_sbpm_sbn_error;
	UNIMAC_READ32_MIB(RDP_EMAC, GRPKT, v);
	*in = v;
	UNIMAC_READ32_MIB(RDP_EMAC, GTPKT, v);
	o += v;
	if (rdp_emac0_up) {
		UNIMAC_READ32_MIB(0, GTPKT, v);
		o += v;
		UNIMAC_READ32_MIB(0, GRPKT, v);
		*in += v;
		memset(&rxc, 0, sizeof(rxc));
		fi_bl_drv_bbh_rx_get_counters(DRV_BBH_EMAC_0, &rxc);
		*dropped += rxc.runner_congestion + rxc.no_bpm_bn_error + rxc.no_sbpm_sbn_error;
	}
	for (q = 0; q < RDP_RX_QUEUES; q++)
		o += rdp_rx[q].frames;
	*out = o;
}

/* BBH counters read here are gone for the watchdog: only the ones that clear nothing */
void rdp_rx_counters_show(struct seq_file *s)
{
	u64 frames = 0;
	u32 q, drops = 0;

	for (q = 0; q < RDP_RX_QUEUES; q++) {
		frames += rdp_rx[q].frames;
		drops += rdp_rx_drop_counter(q);
	}
	seq_printf(s, "cpu_frames=%llu\ncpu_drops=%u\n", frames, drops);
}

int rdp_emac_show(struct seq_file *s)
{
	DRV_BBH_RX_COUNTERS rxc = {};
	DRV_BBH_TX_COUNTERS txc = {};
	u32 cmd, frm, mode;

	/* through the GPL access macros: the registers are big-endian */
	UNIMAC_READ32_REG(RDP_EMAC, CMD, cmd);
	UNIMAC_READ32_REG(RDP_EMAC, FRM_LEN, frm);
	UNIMAC_READ32_REG(RDP_EMAC, MODE, mode);
	seq_printf(s, "EMAC %d: CMD 0x%08x FRM_LEN 0x%08x MODE 0x%08x\n", RDP_EMAC, cmd, frm, mode);
#define RDP_MIB(_r, _name) do {					\
		u32 _v;							\
		UNIMAC_READ32_MIB(RDP_EMAC, _r, _v);			\
		seq_printf(s, "  %-14s %u\n", _name, _v);		\
	} while (0)
	RDP_MIB(GRPKT, "rx packets");
	RDP_MIB(GRBYT, "rx bytes");
	RDP_MIB(GRMCA, "rx multicast");
	RDP_MIB(GRBCA, "rx broadcast");
	RDP_MIB(GRFCS, "rx FCS errors");
	RDP_MIB(GRPOK, "rx good");
	RDP_MIB(GRUC, "rx unicast");
	RDP_MIB(GTPKT, "tx packets");
	RDP_MIB(GTMCA, "tx multicast");
	RDP_MIB(GTBCA, "tx broadcast");
	RDP_MIB(GTBYT, "tx bytes");
#undef RDP_MIB

	if (!rdp_rx_ready)
		return 0;
	fi_bl_drv_bbh_rx_get_counters(DRV_BBH_WAN, &rxc);
	fi_bl_drv_bbh_tx_get_counters(DRV_BBH_WAN, &txc);
	seq_printf(s, "BBH WAN rx: incoming %u, too short %u, too long %u, CRC %u, Runner congestion %u, no BPM %u, no SBPM %u\n",
		   rxc.incoming_packets, rxc.too_short_error, rxc.too_long_error, rxc.crc_error,
		   rxc.runner_congestion, rxc.no_bpm_bn_error, rxc.no_sbpm_sbn_error);
	seq_printf(s, "BBH WAN tx: from SRAM %u, from DDR %u, dropped PD %u\n",
		   txc.tx_packets_from_sram, txc.tx_packets_from_ddr, txc.dropped_pd);
	rdp_tx_stats_show(s);
	return 0;
}
