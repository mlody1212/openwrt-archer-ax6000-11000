// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * Forwarding to Wi-Fi by the Runner, what the closed rdpa does for dhd_helper on the stock firmware. The Runner
 * posts frames to a flowring of its own, one per client, and reads the TX completions of the radio, of which it
 * passes on those of the host's frames. The host keeps its own flowrings as they are.
 */
#include <linux/brcmf_rnr.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/workqueue.h>
#include <linux/seq_file.h>

#include "rdp_drv.h"
#include "rdd.h"
#include "rdd_dhd_helper.h"
#include "rdp_mm.h"

#define RDP_DHD_RADIOS		2
#define RDP_DHD_COMPLETE_ITEMS	1024
#define RDP_DHD_RINGS		532	/* by the id of a flowring at the radio: two common ones, 530 others */
#define RDP_DHD_FORMAT_CWI32	1
#define RDP_DHD_TCP_PKTLEN	50	/* as the stock has it */
#define RDP_DHD_DOORBELL_POST	0x2160
#define RDP_DHD_DOORBELL_DONE	0x2164

/* the flags of a flowring: bits 1..0 are the Runner's, the rest ours, the SSID from bit 8 */
#define RDP_DHD_RING_DISABLED	BIT(1)
#define RDP_DHD_RING_RUNNER	BIT(2)
#define RDP_DHD_RING_AC_BE	(1 << 4)
#define RDP_DHD_RING_SSID_SHIFT	8

/* what the Runner reads of a flowring, in the layout of the stock firmware */
struct rdp_dhd_ring {
	__be32 base_low;
	__be32 base_high;
	__be16 items;
	__be16 flags;
	__be16 backup_first;
	__be16 backup_last;
	__be16 backup_items;
	__be16 phy_items;
};

/*
 * What the Runner has in place of the rings of a radio that is not there: every flowring disabled, and the indexes it
 * reads stay at zero, so there is nothing to post or to take.
 */
struct rdp_dhd_parked {
	struct rdp_dhd_ring table[RDP_DHD_RINGS];
	__le16 read[RDP_DHD_RINGS];
	__le16 written[RDP_DHD_RINGS];
	__le32 doorbells[2];
};

struct rdp_dhd_radio {
	unsigned int idx;
	bool on, wanted, ready;
	bool ring;			/* its completion ring is there */
	struct brcmf_rnr_info info;
	rdpa_dhd_wakeup_info_t wake;
	struct rdp_dhd_ring *table;
	dma_addr_t table_dma;
	struct rdp_dhd_parked *parked;
	dma_addr_t parked_dma;
	u64 completions;
	u16 wd_rd;
	unsigned int wd_stuck;
};

static struct rdp_dhd_radio rdp_dhd_radios[RDP_DHD_RADIOS];

static unsigned int rdp_dhd_trace;
module_param_named(wifi_trace, rdp_dhd_trace, uint, 0644);
MODULE_PARM_DESC(wifi_trace, "how many of the first TX completions from the Runner to log");

/* radios to forward to through the Runner, changed at any time: the work below takes them or gives them back */
static unsigned int rdp_dhd_wifi;
static bool rdp_dhd_live;
static int rdp_dhd_wifi_set(const char *val, const struct kernel_param *kp);
static const struct kernel_param_ops rdp_dhd_wifi_ops = {
	.set = rdp_dhd_wifi_set,
	.get = param_get_uint,
};
module_param_cb(wifi, &rdp_dhd_wifi_ops, &rdp_dhd_wifi, 0644);
MODULE_PARM_DESC(wifi, "radios to forward to through the Runner: bit 0 = PCIe domain 0 (5 GHz), bit 1 = domain 1 (2.4 GHz)");

static bool rdp_dhd_held;
static unsigned int rdp_dhd_tries;
#define RDP_DHD_TRIES	60
static void rdp_dhd_apply_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(rdp_dhd_apply_work, rdp_dhd_apply_fn);

/* the PCIe root ports of the radios */
static const phys_addr_t rdp_dhd_ports[RDP_DHD_RADIOS] = { 0x80040000, 0x80050000 };

#define RDP_DHD_PORT_RC_BAR3	0x403c
#define RDP_DHD_PORT_UBUS_BAR3	0x40bc
#define RDP_DHD_WINDOW		0x80000000u
#define RDP_DHD_WINDOW_64M	0x0bu

/*
 * The way from a radio to the Runner's registers. The stock kernel has DRAM in BAR1 and this in BAR2, mainline DRAM in
 * BAR2. Closed while the Runner is not expecting it: the firmware of the radio takes a soft doorbell at the Runner's
 * register but refuses any other address after it (status 3), so it goes on ringing, and a thread of the Runner woken
 * before it is set up, or with its ring gone, never gets going again.
 */
static int rdp_dhd_window(unsigned int radio, bool open)
{
	void __iomem *base = ioremap(rdp_dhd_ports[radio], 0x10000);

	if (!base)
		return -ENOMEM;
	if (open) {
		writel(0, base + RDP_DHD_PORT_RC_BAR3 + 4);
		writel(RDP_DHD_WINDOW | 1, base + RDP_DHD_PORT_UBUS_BAR3);
		writel(0, base + RDP_DHD_PORT_UBUS_BAR3 + 4);
		writel(RDP_DHD_WINDOW | RDP_DHD_WINDOW_64M, base + RDP_DHD_PORT_RC_BAR3);
	} else {
		writel(0, base + RDP_DHD_PORT_RC_BAR3);
	}
	readl(base + RDP_DHD_PORT_RC_BAR3);
	iounmap(base);
	return 0;
}

static bool rdp_dhd_tx_complete(void *priv, u32 *request_id)
{
	struct rdp_dhd_radio *r = priv;
	rdpa_dhd_complete_data_t done = { .radio_idx = r->idx };

	/* the ring changes hands first, this end is set up right after */
	if (!READ_ONCE(r->ready) || rdd_dhd_helper_dhd_complete_message_get(&done))
		return false;
	r->completions++;
	if (r->completions <= rdp_dhd_trace)
		dev_info(r->info.dev, "completion %llu: id 0x%08x kind %u\n", r->completions, done.request_id, done.buf_type);
	/* the word as the firmware of the radio wrote it, read here the way the Runner's own are */
	*request_id = swab32(done.request_id);
	return true;
}

static void rdp_dhd_ring_state(void *priv, u16 ring_id, dma_addr_t base, u16 items, u8 ifidx, bool runner, bool open)
{
	struct rdp_dhd_radio *r = priv;
	struct rdp_dhd_ring *t;

	if (ring_id >= RDP_DHD_RINGS)
		return;
	t = &r->table[ring_id];
	if (!open) {
		t->flags |= cpu_to_be16(RDP_DHD_RING_DISABLED);
		wmb();
		if (runner) {
			rdp_flow_wifi_ring_closing(r->idx, ring_id);
			/* with the radio not set up, the message would go without its ring and be read from what was there */
			if (!rdp_hw_lock()) {
				if (r->ready)
					rdd_dhd_helper_flow_ring_disable(r->idx, ring_id);
				rdp_hw_unlock();
			}
		}
		return;
	}
	t->base_low = cpu_to_be32(lower_32_bits(base));
	t->base_high = cpu_to_be32(upper_32_bits(base));
	t->items = cpu_to_be16(items);
	t->backup_first = 0;
	t->backup_last = 0;
	t->backup_items = 0;
	t->phy_items = cpu_to_be16(items);
	wmb();
	t->flags = cpu_to_be16((runner ? RDP_DHD_RING_RUNNER : 0) | RDP_DHD_RING_AC_BE |
			       ifidx << RDP_DHD_RING_SSID_SHIFT);
	wmb();
}

static int rdp_dhd_setup_tc(void *priv, struct net_device *ndev, enum tc_setup_type type, void *data)
{
	return rdp_flow_setup_tc(ndev, type, data);
}

static void rdp_dhd_gone(void *priv);

static const struct brcmf_rnr_ops rdp_dhd_ops = {
	.gone = rdp_dhd_gone,
	.tx_complete = rdp_dhd_tx_complete,
	.ring_state = rdp_dhd_ring_state,
	.setup_tc = rdp_dhd_setup_tc,
};

extern int flow_ring_format[];

static void rdp_dhd_release_one(struct rdp_dhd_radio *r)
{
	if (r->ring)
		rdd_dhd_helper_dhd_complete_ring_destroy(r->idx, RDP_DHD_COMPLETE_ITEMS);
	r->ring = false;
}

/* A radio goes through the Runner: the Runner set up for it, from slot rd of the completions, with the lock held */
static int rdp_dhd_configure(struct rdp_dhd_radio *r, u16 rd)
{
	RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *common_a;
	rdpa_dhd_init_cfg_t cfg = {};
	int err;

	/* still there after a try that failed */
	rdp_dhd_release_one(r);
	/* addresses as the Runner sees them: DHD_VTOP() of rdd_dhd_helper.c leaves these as they are */
	cfg.tx_complete_flow_ring_base_addr = (void *)(uintptr_t)r->info.tx_complete;
	cfg.r2d_wr_arr_base_phys_addr = r->info.h2d_w_idx;
	cfg.r2d_rd_arr_base_phys_addr = r->info.h2d_r_idx;
	/* its slot 0 is the completions of TX: the first array entry is the control ring */
	cfg.d2r_wr_arr_base_phys_addr = r->info.d2h_w_idx + sizeof(u16);
	cfg.d2r_rd_arr_base_phys_addr = r->info.d2h_r_idx + sizeof(u16);
	cfg.tx_post_mgmt_arr_base_addr = r->table;
	cfg.tx_post_mgmt_arr_base_phys_addr = r->table_dma;
	cfg.dongle_wakeup_register = r->info.regs + RDP_DHD_DOORBELL_POST;
	cfg.dongle_wakeup_register_2 = r->info.regs + RDP_DHD_DOORBELL_DONE;
	cfg.dongle_wakeup_hwa = 1;
	cfg.add_llcsnap_header = 1;
	cfg.flow_ring_format = RDP_DHD_FORMAT_CWI32;

	flow_ring_format[r->idx] = RDP_DHD_FORMAT_CWI32;
	err = rdd_dhd_hlp_cfg(r->idx, &cfg, 1) ? -EIO : 0;
	if (err)
		return err;
	rdd_dhd_helper_aggregation_bypass_tcp_pktlen_set(r->idx, RDP_DHD_TCP_PKTLEN);
	err = rdd_dhd_helper_dhd_complete_ring_create(r->idx, RDP_DHD_COMPLETE_ITEMS) ? -ENOMEM : 0;
	r->ring = !err;
	if (err)
		return err;
	/* it keeps these as they come from the radio, in little endian; these macros swap */
	common_a = (RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *)(DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) +
								DHD_RADIO_INSTANCE_COMMON_A_DATA_ADDRESS);
	RDD_DHD_RADIO_INSTANCE_COMMON_A_ENTRY_TX_RD_FR_D2R_INDEXES_WRITE(swab16(rd), &common_a->entry[r->idx]);
	RDD_DHD_RADIO_INSTANCE_COMMON_A_ENTRY_TX_WR_FR_D2R_INDEXES_WRITE(swab16(rd), &common_a->entry[r->idx]);
	r->wake.radio_idx = r->idx;
	rdd_dhd_helper_wakeup_information_get(&r->wake);
	WRITE_ONCE(r->ready, true);
	return 0;
}

/*
 * The Runner keeps the addresses it was given: those of a radio that goes become those of memory that stays, so that
 * nothing it might still do ends up in memory that is somebody else's by then. With the lock held.
 */
static void rdp_dhd_park(struct rdp_dhd_radio *r)
{
	dma_addr_t read = r->parked_dma + offsetof(struct rdp_dhd_parked, read);
	dma_addr_t written = r->parked_dma + offsetof(struct rdp_dhd_parked, written);
	dma_addr_t doorbells = r->parked_dma + offsetof(struct rdp_dhd_parked, doorbells);
	rdpa_dhd_init_cfg_t cfg = {};

	/* this sets the Runner's own indexes of the completions to zero as well, so there are none to read */
	cfg.tx_complete_flow_ring_base_addr = (void *)(uintptr_t)r->parked_dma;
	cfg.r2d_wr_arr_base_phys_addr = written;
	cfg.r2d_rd_arr_base_phys_addr = read;
	cfg.d2r_wr_arr_base_phys_addr = read;
	cfg.d2r_rd_arr_base_phys_addr = written;
	cfg.tx_post_mgmt_arr_base_addr = r->parked->table;
	cfg.tx_post_mgmt_arr_base_phys_addr = r->parked_dma + offsetof(struct rdp_dhd_parked, table);
	cfg.dongle_wakeup_register = doorbells;
	cfg.dongle_wakeup_register_2 = doorbells + sizeof(r->parked->doorbells[0]);
	cfg.flow_ring_format = RDP_DHD_FORMAT_CWI32;
	rdd_dhd_hlp_cfg(r->idx, &cfg, 0);
}

static int rdp_dhd_take(struct rdp_dhd_radio *r)
{
	u16 rd;
	int err;

	err = brcmf_rnr_start(r->idx, &rdp_dhd_ops, r, &rd);
	/* the work and the end of a reset may both get here: the first one has it */
	if (err == -EBUSY && READ_ONCE(r->on))
		return 0;
	if (err)
		return err;
	err = rdp_hw_lock();
	if (err) {
		brcmf_rnr_stop(r->idx, rd);
		return err;
	}
	/* from the start on rdp_dhd_gone() is called when it goes, and that waits for the lock: these are its rings of now */
	err = brcmf_rnr_get_info(r->idx, &r->info);
	if (!err)
		err = rdp_dhd_configure(r, rd);
	if (!err)
		err = rdp_dhd_window(r->idx, true);
	if (!err)
		err = brcmf_rnr_wake(r->idx, r->wake.tx_complete_wakeup_register, r->wake.tx_complete_wakeup_value);
	if (err) {
		rdp_dhd_window(r->idx, false);
		WRITE_ONCE(r->ready, false);
		rdp_dhd_park(r);
		rdp_hw_unlock();
		brcmf_rnr_stop(r->idx, rd);
		return err;
	}
	r->on = true;
	r->wd_stuck = 0;
	/* for what the radio finished with the window closed: it will not ring for those */
	rdd_dhd_helper_wakeup(r->idx, 1);
	rdp_hw_unlock();
	dev_info(r->info.dev, "the Runner takes the TX completions from slot %u (ring %pad, table %pad, indexes %pad)\n", rd,
		 &r->info.tx_complete, &r->table_dma, &r->info.h2d_w_idx);
	return 0;
}

/* what the radio has for the Runner, before it can take the radio: also while the watchdog holds the Runner back */
static int rdp_dhd_prepare(struct rdp_dhd_radio *r, unsigned int radio)
{
	int err = brcmf_rnr_get_info(radio, &r->info);
	unsigned int i;

	if (err)
		return err;
	if (!r->table) {
		r->table = dma_alloc_coherent(r->info.dev, RDP_DHD_RINGS * sizeof(*r->table), &r->table_dma, GFP_KERNEL);
		if (!r->table)
			return -ENOMEM;
	}
	if (!r->parked) {
		r->parked = dma_alloc_coherent(r->info.dev, sizeof(*r->parked), &r->parked_dma, GFP_KERNEL);
		if (!r->parked)
			return -ENOMEM;
		for (i = 0; i < RDP_DHD_RINGS; i++)
			r->parked->table[i].flags = cpu_to_be16(RDP_DHD_RING_DISABLED);
	}
	r->idx = radio;
	r->wanted = true;
	return 0;
}

int rdp_dhd_start(unsigned int radio)
{
	struct rdp_dhd_radio *r;
	int err;

	if (radio >= RDP_DHD_RADIOS)
		return -EINVAL;
	r = &rdp_dhd_radios[radio];
	if (r->on)
		return -EBUSY;
	err = rdp_dhd_prepare(r, radio);
	return err ? err : rdp_dhd_take(r);
}

/* a radio forwarded to now, for the flows: not while it is being given back */
bool rdp_dhd_ready(unsigned int radio)
{
	const struct rdp_dhd_radio *r = &rdp_dhd_radios[radio];

	return radio < RDP_DHD_RADIOS && READ_ONCE(r->wanted) && READ_ONCE(r->on) && READ_ONCE(r->ready);
}

/*
 * Before a reset of the block, with the lock held: the radio goes on without the Runner. Its frames in flight complete
 * for the host, which leaves them be, and the buffers they were in are gone with the reset.
 */
static void rdp_dhd_quiesce_one(struct rdp_dhd_radio *r)
{
	RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *common_a;
	u16 rd;

	common_a = (RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *)(DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) +
								DHD_RADIO_INSTANCE_COMMON_A_DATA_ADDRESS);
	rdp_dhd_window(r->idx, false);
	/* what got through before that is done in a moment, unless the Runner is what has failed */
	usleep_range(1000, 2000);
	RDD_DHD_RADIO_INSTANCE_COMMON_A_ENTRY_TX_RD_FR_D2R_INDEXES_READ(rd, &common_a->entry[r->idx]);
	r->on = false;
	if (brcmf_rnr_stop(r->idx, swab16(rd)))
		dev_err(r->info.dev, "the TX completions did not get back to the host\n");
	WRITE_ONCE(r->ready, false);
	rdd_dhd_mode_enable(r->idx, 0);
}

void rdp_dhd_quiesce(void)
{
	unsigned int i;

	for (i = 0; i < RDP_DHD_RADIOS; i++)
		if (rdp_dhd_radios[i].on)
			rdp_dhd_quiesce_one(&rdp_dhd_radios[i]);
}

/* the Runner writes the completion rings: around a restart they go when the block has been off */
void rdp_dhd_release(void)
{
	unsigned int i;

	for (i = 0; i < RDP_DHD_RADIOS; i++)
		rdp_dhd_release_one(&rdp_dhd_radios[i]);
}

/*
 * Wi-Fi turned off for a radio: its flows leave the Runner first, what the Runner has posted completes through it,
 * then the radio goes back to the host. A reset in between leaves it alone, as it is no longer wanted.
 */
static void rdp_dhd_stop(struct rdp_dhd_radio *r)
{
	WRITE_ONCE(r->wanted, false);
	rdp_flow_wifi_radio_off(r->idx);
	msleep(100);
	if (rdp_hw_lock())
		return;
	if (r->on) {
		rdp_dhd_quiesce_one(r);
		rdp_dhd_release_one(r);
		dev_info(r->info.dev, "Wi-Fi through the Runner off\n");
	}
	rdp_hw_unlock();
}

/*
 * The radio is reset, after a crash of its firmware for example, or goes away: its rings are freed when this returns, and
 * the Runner reads and writes them by itself. It is taken again when it is back.
 */
static void rdp_dhd_gone(void *priv)
{
	struct rdp_dhd_radio *r = priv;

	/* no new flows, then none of the old ones, then what is on its way; it will not finish anything now */
	WRITE_ONCE(r->ready, false);
	rdp_flow_wifi_radio_off(r->idx);
	/* with the block off there is nothing to stop, and it forgets what it was given */
	if (!rdp_hw_lock()) {
		rdp_dhd_window(r->idx, false);
		usleep_range(1000, 2000);
		rdp_dhd_park(r);
		rdp_dhd_release_one(r);
		WRITE_ONCE(r->on, false);
		rdp_hw_unlock();
	}
	/* the flowrings it had */
	memset(r->table, 0, RDP_DHD_RINGS * sizeof(*r->table));
	dev_info(r->info.dev, "the radio leaves the Runner\n");
	if (READ_ONCE(rdp_dhd_live)) {
		rdp_dhd_tries = 0;
		mod_delayed_work(system_wq, &rdp_dhd_apply_work, 2 * HZ);
	}
}

/* After it. Not when the watchdog gave up on the Runner: the radio is fine without it. */
void rdp_dhd_resume(void)
{
	unsigned int i;

	if (rdp_dhd_held)
		return;
	for (i = 0; i < RDP_DHD_RADIOS; i++) {
		struct rdp_dhd_radio *r = &rdp_dhd_radios[i];

		if (r->wanted && !r->on && rdp_dhd_take(r))
			dev_err(r->info.dev, "the Runner did not take the TX completions again\n");
	}
}

/*
 * With the lock held, for the watchdog: the radio has written completions and the Runner reads none. With the thread
 * stopped so the radio is short of everything soon, the frames of the CPU too, as no completion gets to the host.
 */
bool rdp_dhd_stalled(unsigned int ticks)
{
	RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *common_a;
	bool stalled = false;
	unsigned int i;
	u16 rd, wr;

	common_a = (RDD_DHD_RADIO_INSTANCE_COMMON_A_DATA_DTS *)(DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) +
								DHD_RADIO_INSTANCE_COMMON_A_DATA_ADDRESS);
	for (i = 0; i < RDP_DHD_RADIOS; i++) {
		struct rdp_dhd_radio *r = &rdp_dhd_radios[i];

		if (!r->on || brcmf_rnr_tx_written(i, &wr))
			continue;
		RDD_DHD_RADIO_INSTANCE_COMMON_A_ENTRY_TX_RD_FR_D2R_INDEXES_READ(rd, &common_a->entry[i]);
		rd = swab16(rd);
		if (rd == wr || rd != r->wd_rd)
			r->wd_stuck = 0;
		else if (++r->wd_stuck >= ticks)
			stalled = true;
		r->wd_rd = rd;
	}
	return stalled;
}

void rdp_dhd_hold(bool hold)
{
	rdp_dhd_held = hold;
}

/* the module goes */
void rdp_dhd_exit(void)
{
	unsigned int i;

	WRITE_ONCE(rdp_dhd_live, false);
	cancel_delayed_work_sync(&rdp_dhd_apply_work);
	if (!rdp_hw_lock()) {
		rdp_dhd_quiesce();
		rdp_hw_unlock();
	}
	for (i = 0; i < RDP_DHD_RADIOS; i++) {
		struct rdp_dhd_radio *r = &rdp_dhd_radios[i];

		if (r->table) {
			brcmf_rnr_detach(i);
			dma_free_coherent(r->info.dev, RDP_DHD_RINGS * sizeof(*r->table), r->table, r->table_dma);
			r->table = NULL;
		}
		if (r->parked)
			dma_free_coherent(r->info.dev, sizeof(*r->parked), r->parked, r->parked_dma);
		r->parked = NULL;
	}
}

/*
 * What "wifi" asks for: radios taken or given back. The radios start on their own time, their firmware may not be up
 * yet when this module is. While the watchdog holds the Runner back a radio is only marked, its resume takes it.
 */
static void rdp_dhd_apply_fn(struct work_struct *w)
{
	unsigned int i, left = 0, mask = READ_ONCE(rdp_dhd_wifi);

	for (i = 0; i < RDP_DHD_RADIOS; i++) {
		struct rdp_dhd_radio *r = &rdp_dhd_radios[i];

		if (!(mask & BIT(i))) {
			if (r->on || r->wanted)
				rdp_dhd_stop(r);
			continue;
		}
		if (r->on)
			continue;
		if (READ_ONCE(rdp_dhd_held) ? rdp_dhd_prepare(r, i) : rdp_dhd_start(i))
			left++;
	}
	/* it may be a long time before a radio comes back, or never: then once in a while */
	if (left)
		schedule_delayed_work(&rdp_dhd_apply_work, (++rdp_dhd_tries < RDP_DHD_TRIES ? 2 : 30) * HZ);
}

static int rdp_dhd_wifi_set(const char *val, const struct kernel_param *kp)
{
	unsigned int v;
	int err = kstrtouint(val, 0, &v);

	if (err)
		return err;
	if (v & ~(BIT(RDP_DHD_RADIOS) - 1))
		return -EINVAL;
	WRITE_ONCE(rdp_dhd_wifi, v);
	/* not waiting for the radios here: the proc file tells how they are */
	if (READ_ONCE(rdp_dhd_live)) {
		rdp_dhd_tries = 0;
		mod_delayed_work(system_wq, &rdp_dhd_apply_work, 0);
	}
	return 0;
}

void rdp_dhd_auto(void)
{
	WRITE_ONCE(rdp_dhd_live, true);
	rdp_dhd_tries = 0;
	schedule_delayed_work(&rdp_dhd_apply_work, 0);
}

void rdp_dhd_show(struct seq_file *s)
{
	unsigned int i;

	seq_printf(s, "wifi_supported=1\nwifi=%u\n", READ_ONCE(rdp_dhd_wifi));
	for (i = 0; i < RDP_DHD_RADIOS; i++) {
		const struct rdp_dhd_radio *r = &rdp_dhd_radios[i];
		unsigned int n, runner = 0, host = 0;

		for (n = 0; r->table && n < RDP_DHD_RINGS; n++) {
			u16 flags = be16_to_cpu(r->table[n].flags);

			if (!flags || (flags & RDP_DHD_RING_DISABLED))
				continue;
			if (flags & RDP_DHD_RING_RUNNER)
				runner++;
			else
				host++;
		}
		seq_printf(s, "wifi%u_on=%d\nwifi%u_completions=%llu\nwifi%u_rings_runner=%u\nwifi%u_rings_host=%u\n", i,
			   r->on, i, r->completions, i, runner, i, host);
	}
}
