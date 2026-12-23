// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner (RDP): platform driver.
 *
 * Brings the Runner's datapath up the way the stock firmware does it: Broadcom's
 * GPL rdd/rdp_subsystem code (gpl/) with data_path_init() and the stock's
 * parameters (MTU 1536, headroom 40, FPM with two pools of 256-byte tokens). The
 * microcode and its prediction tables come from files that the user makes from
 * TP-Link's GPL code (ax6000/scripts/runner-microcode.py); they are never built in.
 *
 * start=0 (default) maps, powers and checks only, and the Runner is in no traffic path.
 * start=1 runs data_path_init(); with it rx=1 sets up the CPU rings, wan=1 takes the WAN
 * socket off the switch and lan=1 has the LAN go through the Runner. That is how the
 * package loads it. Once started the module cannot be unloaded: the Runner keeps working
 * on its memories. debugfs bcm4908-rdp/tables and /dump print the
 * Runner's tables like "bs /Driver/Rdd/ptl" and "pte" on the stock.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/firmware.h>
#include <linux/pm_runtime.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/rtnetlink.h>
#include <linux/workqueue.h>
#include <linux/mm.h>
#include <linux/vmstat.h>
#include <linux/proc_fs.h>
#include <linux/reboot.h>
#include <linux/sysinfo.h>
#include <linux/crc32.h>
#include "bdmf_system.h"
#include "bdmf_shell.h"
#include "data_path_init.h"
#include "rdp_runner.h"
#include "rdd_runner_reg_dump.h"
#include "rdd_runner_reg_dump_addrs.h"
#include "rdd.h"
#include "rdp_drv.h"

static int start;
module_param(start, int, 0444);
MODULE_PARM_DESC(start, "0 = map, power and check only (default); 1 = bring the datapath up");

static int runner_mhz;
module_param(runner_mhz, int, 0444);
MODULE_PARM_DESC(runner_mhz, "Runner clock in MHz; 0 = the device tree's, else the register's");

static int rx;
module_param(rx, int, 0444);
MODULE_PARM_DESC(rx, "with start=1: 1 = CPU RX rings and the crossbar UniMAC");

static int lan;
module_param(lan, int, 0444);
MODULE_PARM_DESC(lan, "with rx=1: 1 = the whole LAN through the Runner (EMAC 0), eth0 stays DSA's conduit");

static int wan;
module_param(wan, int, 0444);
MODULE_PARM_DESC(wan, "with rx=1: 1 = take the WAN socket over from port 7 of the switch once the microcode is up");

static bool fw_check = true;
module_param(fw_check, bool, 0444);
MODULE_PARM_DESC(fw_check, "refuse microcode the tables of this driver are not for (0: report it and go on)");

static unsigned int mem_warn_mb = 256;
module_param(mem_warn_mb, uint, 0644);
MODULE_PARM_DESC(mem_warn_mb, "memory the kernel and programs took since the start, in MB: report why");

static unsigned int mem_limit_mb = 512;
module_param(mem_limit_mb, uint, 0644);
MODULE_PARM_DESC(mem_limit_mb, "the same, in MB: reset the Runner if it holds the memory (mem_reset, mem_reboot)");

static unsigned int wd_retry_s = 3600;
module_param(wd_retry_s, uint, 0644);
MODULE_PARM_DESC(wd_retry_s, "After five resets in an hour, seconds on bcm4908_enet before the Runner gets another chance");

static int mem_reset = 1;
module_param(mem_reset, int, 0644);
MODULE_PARM_DESC(mem_reset, "1 = at mem_limit_mb reset the Runner if it holds the frames");

/* a router that stays up is worth more: only by choice, through the logger's settings */
static int mem_reboot;
module_param(mem_reboot, int, 0644);
MODULE_PARM_DESC(mem_reboot, "1 = at mem_limit_mb also reboot the router; 0 = only report");

static int watchdog;
module_param(watchdog, int, 0644);
MODULE_PARM_DESC(watchdog, "seconds between checks of the Runner's cores; 0 = off (default)");

unsigned int rdp_runner_mhz;

/* the microcode and the prediction tables (data_path_init.c), from request_firmware() */
uint32_t *firmware_binary_A, *firmware_binary_B, *firmware_binary_C, *firmware_binary_D;
uint16_t *firmware_predict_A, *firmware_predict_B, *firmware_predict_C, *firmware_predict_D;

struct rdp_mem rdp_buffer, rdp_flow;

extern bdmf_fastlock int_lock_irq;
extern uint32_t g_cpu_tx_pending_free_indexes_counter;

/* data_path_init.c */
extern struct device *rdp_dummy_dev;
extern uint8_t *soc_base_address;

/* rdd_shell.c (made non-static in our copy) and rdd_runner_reg_dump_addrs.c */
int p_lilac_rdd_print_tables_list(bdmf_session_handle session,
				  const bdmfmon_cmd_parm_t parm[], uint16_t n_parms);
int p_lilac_rdd_print_table_entries(bdmf_session_handle session,
				    const bdmfmon_cmd_parm_t parm[], uint16_t n_parms);
extern TABLE_STRUCT RUNNER_TABLES[];

#define RDP_FW_NUM	8
static const char * const rdp_fw_names[RDP_FW_NUM] = {
	"rdp/wl4908_runner_fw_a.bin", "rdp/wl4908_runner_fw_b.bin",
	"rdp/wl4908_runner_fw_c.bin", "rdp/wl4908_runner_fw_d.bin",
	"rdp/wl4908_runner_pred_a.bin", "rdp/wl4908_runner_pred_b.bin",
	"rdp/wl4908_runner_pred_c.bin", "rdp/wl4908_runner_pred_d.bin",
};
static const size_t rdp_fw_sizes[RDP_FW_NUM] = {
	32768, 32768, 32768, 32768, 1024, 1024, 1024, 1024,
};

/*
 * The microcode these tables are for (gpl/rdd_runner_*_labels.h, the structures of
 * gpl/rdd_data_structures_auto.h): the CRC-32 of each file, as zlib.crc32() gives it. With
 * other microcode the datapath does not come up ("DDR headroom ... failed") or does worse.
 */
static const u32 rdp_fw_crc[RDP_FW_NUM] = {
	/* 2.5.0.225304, from TP-Link's AX6000 V1 GPL code of 2026-11 (as in the stock firmware) */
	0x7c81a82c, 0x01ff2e08, 0x7a413182, 0x07543953,
	0xdc11364c, 0xc60eb7e9, 0xd3275005, 0xde8030d7,
};

/* as many entries per table as the stock dump (stage 0.3) */
#define RDP_DUMP_MAX	256

struct rdp_priv {
	struct device *dev;
	void __iomem *rdp;
	void __iomem *fpm;
	const struct firmware *fw[RDP_FW_NUM];
	u32 *code[4];		/* microcode in native words, as data_path_init() wants it */
	u16 *pred[4];		/* prediction tables, likewise */
	struct dentry *dbg;
	bool started;
	bool powered;		/* holds the FPM's power domain */
	bool failed;		/* the last restart did not come to its end */
	bool rx_up;
	unsigned int mhz;
	struct delayed_work wd;
	unsigned long wd_next;		/* the next full check */
	u32 wd_tx_frames[2];
	u64 wd_tx_sent[2];
	u32 wd_tx_paused[2];
	unsigned int wd_tx_stuck[2];
	bool wd_tx_new[2];		/* count anew: the first check, or one after a restart */
	unsigned int wd_message, wd_stall, wd_busy, wd_fpm, wd_recent, wd_last_reason;
	unsigned long wd_gave_up, mem_next;
	u64 wd_overlong;
	unsigned long mem_base, mem_base_kernel, mem_base_anon, mem_base_until, mem_growth, mem_over_at;
	bool mem_warned, mem_reset_done;
	unsigned long wd_last;
	u32 wd_in;
	u64 wd_out;
};

static struct rdp_priv *rdp_self;
bool rdp_block_down;
static DEFINE_MUTEX(rdp_hw_mutex);
static unsigned int rdp_wd_resets;
module_param_named(resets, rdp_wd_resets, uint, 0444);
MODULE_PARM_DESC(resets, "resets of the Runner by the watchdog");

/* the block can be off during a restart, and any access to it then ends in a bus error */
int rdp_hw_lock(void)
{
	mutex_lock(&rdp_hw_mutex);
	if (rdp_block_down) {
		mutex_unlock(&rdp_hw_mutex);
		return -EIO;
	}
	return 0;
}

void rdp_hw_unlock(void)
{
	mutex_unlock(&rdp_hw_mutex);
}

uint32_t rdp_tables_virt_to_phys(const void *addr)
{
	const u8 *p = addr, *base = rdp_flow.virt;

	if (p >= base && p < base + rdp_flow.size)
		return rdp_flow.phys + (p - base);
	return VIRT_TO_PHYS(addr);
}

static int rdp_get_mem(struct device *dev, const char *name, struct rdp_mem *m)
{
	struct reserved_mem *rmem;
	struct device_node *np;
	void *virt;
	int i;

	i = of_property_match_string(dev->of_node, "memory-region-names", name);
	if (i < 0)
		return i;
	np = of_parse_phandle(dev->of_node, "memory-region", i);
	if (!np)
		return -ENODEV;
	rmem = of_reserved_mem_lookup(np);
	of_node_put(np);
	if (!rmem)
		return -ENODEV;
	/* the Runner reaches these over its own bus master, not coherent with the CPU caches */
	virt = devm_memremap(dev, rmem->base, rmem->size, MEMREMAP_WC);
	if (IS_ERR(virt))
		return PTR_ERR(virt);
	m->phys = rmem->base;
	m->size = rmem->size;
	m->virt = virt;
	return 0;
}

static int rdp_tables_show(struct seq_file *s, void *unused)
{
	p_lilac_rdd_print_tables_list((bdmf_session_handle)s, NULL, 0);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rdp_tables);

static int rdp_dump_show(struct seq_file *s, void *unused)
{
	struct rdp_priv *p = s->private;
	bdmfmon_cmd_parm_t parm[5] = {};
	TABLE_STRUCT *t;
	int i, n;

	if (rdp_hw_lock())
		return -EIO;
	for (i = 0; i < NUMBER_OF_TABLES; i++) {
		t = &RUNNER_TABLES[i];
		/* DDR tables live in the flow memory, known only once rdd_init() ran */
		if (t->segment == DDR_INDEX && !p->started)
			continue;
		n = t->size_rows * max(t->size_rows_d2, 1) * max(t->size_rows_d3, 1);
		n = min(n, RDP_DUMP_MAX);
		seq_printf(s, "######## %s\n", t->table_name);
		parm[0].value.string = t->table_name;
		parm[1].value.number = 0;	/* by entry index */
		parm[2].value.number = 0;	/* from entry 0 */
		parm[3].value.number = 0;
		parm[4].value.number = n;
		p_lilac_rdd_print_table_entries((bdmf_session_handle)s, parm, 5);
	}
	rdp_hw_unlock();
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rdp_dump);

static int rdp_rx_dbg_show(struct seq_file *s, void *unused)
{
	int err = rdp_hw_lock();

	if (err)
		return err;
	err = rdp_rx_show(s);
	rdp_hw_unlock();
	return err;
}
DEFINE_SHOW_ATTRIBUTE(rdp_rx_dbg);

static int rdp_emac_dbg_show(struct seq_file *s, void *unused)
{
	int err = rdp_hw_lock();

	if (err)
		return err;
	err = rdp_emac_show(s);
	rdp_hw_unlock();
	return err;
}
DEFINE_SHOW_ATTRIBUTE(rdp_emac_dbg);

/* debugfs regs: whether the cores of Runner A (0, downstream) and B (1, upstream) run */
#define RDP_REG(_n, _reg) do {						\
		RUNNER_REGS_CFG_##_reg _v;					\
		RUNNER_REGS_##_n##_CFG_##_reg##_READ(_v);			\
		seq_printf(s, "  %-20s 0x%08x\n", #_reg, *(u32 *)&_v);	\
	} while (0)
static int rdp_regs_show(struct seq_file *s, void *unused)
{
	if (rdp_hw_lock())
		return -EIO;
	seq_puts(s, "Runner 0 (A):\n");
	RDP_REG(0, GLOBAL_CTRL);
	RDP_REG(0, CPU_WAKEUP);
	RDP_REG(0, INT_CTRL);
	RDP_REG(0, MAIN_PROFILING_STS);
	RDP_REG(0, PICO_PROFILING_STS);
	RDP_REG(0, MAIN_IDLE_CNT1);
	RDP_REG(0, PICO_IDLE_CNT1);
	RDP_REG(0, MAIN_JMP_CNT);
	RDP_REG(0, PICO_JMP_CNT);
	seq_puts(s, "Runner 1 (B):\n");
	RDP_REG(1, GLOBAL_CTRL);
	RDP_REG(1, CPU_WAKEUP);
	RDP_REG(1, INT_CTRL);
	RDP_REG(1, MAIN_PROFILING_STS);
	RDP_REG(1, PICO_PROFILING_STS);
	RDP_REG(1, MAIN_IDLE_CNT1);
	RDP_REG(1, PICO_IDLE_CNT1);
	RDP_REG(1, MAIN_JMP_CNT);
	RDP_REG(1, PICO_JMP_CNT);
	rdp_hw_unlock();
	return 0;
}
#undef RDP_REG
DEFINE_SHOW_ATTRIBUTE(rdp_regs);

/* debugfs ctl: "tx N" sends N test frames out of EMAC 3, "loop on|off" its local loopback */
static ssize_t rdp_ctl_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	struct rdp_priv *p = f->private_data;
	unsigned int n;
	char buf[32];
	int err;

	if (!p->started)
		return -ENODEV;
	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (!strncmp(buf, "restart", 7))
		return rdp_restart() ?: len;
	err = rdp_hw_lock();
	if (err)
		return err;
	if (sscanf(buf, "tx %u", &n) == 1)
		err = rdp_tx_test(p->dev, min(n, 1000u));
	else if (!strncmp(buf, "loop on", 7))
		rdp_emac_loopback(p->dev, true);
	else if (!strncmp(buf, "loop off", 8))
		rdp_emac_loopback(p->dev, false);
	else
		err = -EINVAL;
	rdp_hw_unlock();
	return err ? err : len;
}

static const struct file_operations rdp_ctl_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.write = rdp_ctl_write,
	.llseek = noop_llseek,
};

static int rdp_load_firmware(struct rdp_priv *p)
{
	int i, err;
	u32 crc;

	for (i = 0; i < RDP_FW_NUM; i++) {
		err = request_firmware_direct(&p->fw[i], rdp_fw_names[i], p->dev);
		if (err) {
			dev_err(p->dev, "%s: %d (ax6000/scripts/runner-microcode.py makes it)\n",
				rdp_fw_names[i], err);
			return err;
		}
		if (p->fw[i]->size != rdp_fw_sizes[i]) {
			dev_err(p->dev, "%s: %zu bytes, expected %zu\n", rdp_fw_names[i],
				p->fw[i]->size, rdp_fw_sizes[i]);
			return -EINVAL;
		}
		crc = ~crc32_le(~0, p->fw[i]->data, p->fw[i]->size);
		if (crc != rdp_fw_crc[i]) {
			dev_err(p->dev, "%s: CRC-32 %08x, the tables of this driver are for %08x: other microcode%s\n",
				rdp_fw_names[i] + 4, crc, rdp_fw_crc[i], fw_check ? "" : ", going on (fw_check=0)");
			if (fw_check)
				return -EINVAL;
		}
	}
	/*
	 * data_path_init() wants the arrays of the GPL drop: native words, which it swaps
	 * into the (big-endian) Runner itself. The microcode files hold the words big-endian,
	 * as the Runner reads them (extract-firmware.py), the prediction files little-endian:
	 * both are turned into native words here. Fed the microcode files as they are, the
	 * Runner ran byte-swapped instructions (17.10: CPU TX descriptors never taken).
	 */
	for (i = 0; i < 4; i++) {
		const __be32 *src = (const __be32 *)p->fw[i]->data;
		u32 *dst = devm_kmalloc(p->dev, rdp_fw_sizes[i], GFP_KERNEL);
		int w;

		if (!dst)
			return -ENOMEM;
		for (w = 0; w < rdp_fw_sizes[i] / 4; w++)
			dst[w] = be32_to_cpu(src[w]);
		p->code[i] = dst;
	}
	for (i = 0; i < 4; i++) {
		const __le16 *src = (const __le16 *)p->fw[4 + i]->data;
		u16 *dst = devm_kmalloc(p->dev, rdp_fw_sizes[4 + i], GFP_KERNEL);
		int w;

		if (!dst)
			return -ENOMEM;
		for (w = 0; w < rdp_fw_sizes[4 + i] / 2; w++)
			dst[w] = le16_to_cpu(src[w]);
		p->pred[i] = dst;
	}
	firmware_binary_A = p->code[0];
	firmware_binary_B = p->code[1];
	firmware_binary_C = p->code[2];
	firmware_binary_D = p->code[3];
	firmware_predict_A = p->pred[0];
	firmware_predict_B = p->pred[1];
	firmware_predict_C = p->pred[2];
	firmware_predict_D = p->pred[3];
	return 0;
}

static void rdp_release_firmware(struct rdp_priv *p)
{
	int i;

	for (i = 0; i < RDP_FW_NUM; i++) {
		release_firmware(p->fw[i]);
		p->fw[i] = NULL;
	}
}

/*
 * The firmware takes these addresses from its SRAM and reads the tables with its own bus master,
 * so a wrong one sends it into the memory of the kernel. They must match the reserved memory.
 */
static int rdp_check_table_addresses(struct device *dev)
{
	static const struct {
		const char *name;
		u32 runner, sram, table;
	} t[] = {
		{ "DS keys", RUNNER_PRIVATE_0_OFFSET, DS_CONNECTION_TABLE_CONFIG_ADDRESS, RDP_NATC_KEY_TABLE_ADDR },
		{ "US keys", RUNNER_PRIVATE_1_OFFSET, US_CONNECTION_TABLE_CONFIG_ADDRESS, RDP_NATC_KEY_TABLE_ADDR },
		{ "DS contexts", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_TABLE_CONFIG_ADDRESS, RDP_NATC_CONTEXT_TABLE_ADDR },
		{ "DS list continuation", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS,
		  RDP_CONTEXT_CONTINUATION_TABLE_ADDR },
		{ "US list continuation", RUNNER_PRIVATE_1_OFFSET, US_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS,
		  RDP_CONTEXT_CONTINUATION_TABLE_ADDR },
	};
	unsigned int i;
	int err = 0;

	for (i = 0; i < ARRAY_SIZE(t); i++) {
		u32 want = rdp_flow.phys + t[i].table, have;

		MREAD_32((u8 *)DEVICE_ADDRESS(t[i].runner) + t[i].sram, have);
		if (have != want) {
			dev_err(dev, "%s table at 0x%08x instead of 0x%08x\n", t[i].name, have, want);
			err = -EIO;
		}
	}
	return err;
}

static void rdp_fixed_read(u32 *v);
static u32 rdp_fixed_value[13];

static int rdp_start(struct rdp_priv *p, unsigned int mhz)
{
	data_path_init_params dpi = {
		.mtu_size = 1536,
		.headroom_size = 40,
		.rdp_ddr_bm_base = rdp_buffer.virt,
		.rdp_ddr_bm_phys = (uint8_t *)(uintptr_t)rdp_buffer.phys,
		.runner_ddr_bm_size = rdp_buffer.size >> 20,
		.rdp_ddr_fm_base = rdp_flow.virt,
		.rdp_ddr_fm_phys = (uint8_t *)(uintptr_t)rdp_flow.phys,
		.runner_ddr_fm_size = rdp_flow.size >> 20,
		.fpm_buff_size_set = DRV_BBH_FPM_BUFF_SIZE_256_512_1024_2048,
		.runner_freq = mhz,
	};
	int err;

	p->mhz = mhz;
	/* data_path_init() allocates its rings for this device instead of a fake one */
	rdp_dummy_dev = p->dev;

	err = rdp_fpm_init(p->dev, p->fpm, rdp_buffer.phys, rdp_buffer.virt, rdp_buffer.size);
	if (err)
		return err;

	err = data_path_init(&dpi);
	if (err) {
		dev_err(p->dev, "data_path_init: %d\n", err);
		return -EIO;
	}
	/* the Runner now works on our memories and microcode: no unloading */
	if (!p->started)
		__module_get(THIS_MODULE);
	p->started = true;

	err = rdp_check_table_addresses(p->dev);
	if (err)
		return err;

	/* data_path_init() enabled the cores; this API waits for CPU-TX messages */
	dev_info(p->dev, "configuring DDR headroom %u\n", dpi.headroom_size);
	err = rdd_ddr_headroom_size_config(dpi.headroom_size);
	if (err) {
		dev_err(p->dev, "DDR headroom %u configuration failed: %d\n",
			dpi.headroom_size, err);
		return -EIO;
	}
	rdp_fixed_read(rdp_fixed_value);
	dev_info(p->dev, "datapath up\n");
	return 0;
}

/* bcm-pmb.c */
int bcm_pmb_rdp_reset(void);

/*
 * The Runner block off and on. With it stops every bus master of the block, so whatever a stopped
 * core was about to do. The FPM is a block of its own: its power domain follows. Nothing may touch
 * the block in between: an access to it ends in a bus error.
 */
static int rdp_block_reset(struct rdp_priv *p)
{
	int err, ret;

	if (p->powered)
		pm_runtime_put_sync(p->dev);
	err = bcm_pmb_rdp_reset();
	usleep_range(1000, 2000);
	/* also after an error: the next try, or the removal of the driver, puts it again */
	ret = pm_runtime_resume_and_get(p->dev);
	p->powered = !ret;
	/* runtime PM keeps an error and refuses every later try */
	if (ret)
		pm_runtime_set_suspended(p->dev);
	return err ?: ret;
}

extern void rdd_cpu_tx_stuck_clear(void);
extern void rdd_restart_clear(void);
extern void rdd_tm_restart_clear(void);

#ifdef RDP_TEST
/* for the lab: how many of the next restarts fail, with the block off and with the datapath up; the interface at the start */
int rdp_test_fail[3];
module_param_array_named(test_fail, rdp_test_fail, int, NULL, 0644);

/* and an end of the list of sent frames that is not in the list, still in the page the list has for itself */
static int test_tail_set(const char *val, const struct kernel_param *kp)
{
	int err = rdp_hw_lock();

	if (err)
		return err;
	MWRITE_32((u8 *)DEVICE_ADDRESS(RUNNER_COMMON_0_OFFSET) + FREE_SKB_INDEXES_DDR_FIFO_TAIL_ADDRESS,
		  g_free_skb_indexes_fifo_table_physical_address + g_cpu_tx_abs_packet_limit * 2 + 8);
	rdp_hw_unlock();
	return 0;
}
static const struct kernel_param_ops test_tail_ops = { .set = test_tail_set };
module_param_cb(test_tail, &test_tail_ops, NULL, 0200);
#endif

static int rdp_restart_locked(struct rdp_priv *p)
{
	ktime_t t0 = ktime_get();
	int err;

	dev_warn(p->dev, "restarting the Runner\n");
	rdp_dhd_quiesce();
	rdp_lan_quiesce();
	rdp_net_quiesce();
	rdp_rx_quiesce();
	rdp_tx_quiesce();

	rdp_block_down = true;
	err = rdp_block_reset(p);
#ifdef RDP_TEST
	if (!err && rdp_test_fail[0] > 0) {
		rdp_test_fail[0]--;
		err = -EIO;
	}
#endif
	if (err) {
		dev_err(p->dev, "reset of the Runner block: %d\n", err);
		return err;
	}
	rdp_block_down = false;
	/* nothing of the Runner reads or writes them any more */
	rdp_dhd_release();
	rdp_tx_release();
	rdd_cpu_tx_stuck_clear();
	rdd_restart_clear();
	rdd_tm_restart_clear();
	err = rdp_start(p, p->mhz);
#ifdef RDP_TEST
	if (!err && rdp_test_fail[1] > 0) {
		rdp_test_fail[1]--;
		err = -EIO;
	}
#endif
	if (err) {
		dev_err(p->dev, "datapath not back up: %d\n", err);
		return err;
	}
	if (p->rx_up) {
		err = rdp_rx_restart(p->dev);
		if (!err)
			err = rdp_tm_init(p->dev);
		if (!err)
			err = rdp_lan_restart();
		if (err) {
			dev_err(p->dev, "rings not back up: %d\n", err);
			return err;
		}
		rdp_net_resume();
	}
	/* what went with the restart is not waiting any more */
	p->wd_tx_new[0] = true;
	p->wd_tx_new[1] = true;
	dev_warn(p->dev, "Runner back up after %lld ms\n", ktime_ms_delta(ktime_get(), t0));
	return 0;
}

/*
 * One restart at a time, with all that comes before and after it: the watchdog and the debugfs file both start one, and
 * a failed one moves the LAN. Before every other lock.
 */
static DEFINE_MUTEX(rdp_restart_mutex);

static int rdp_restart_all(struct rdp_priv *p, bool lan_too)
{
	int err;

	rdp_fc_test_forget();
	rdp_flow_quiesce();
	rtnl_lock();
	mutex_lock(&rdp_hw_mutex);
	err = rdp_restart_locked(p);
	WRITE_ONCE(p->failed, !!err);
	mutex_unlock(&rdp_hw_mutex);
	rtnl_unlock();
	/* it did not come back: bcm4908_enet carries the LAN */
	if (err) {
		rdp_lan_back();
		return err;
	}
	rdp_dhd_resume();
	rdp_flow_restart();
	/* a failed one before this has moved the LAN away; without the rings (rx_up) it would be dead on the Runner */
	if (lan_too && lan && p->rx_up && !READ_ONCE(rdp_lan_conduit)) {
		err = rdp_lan_cutover();
		if (err)
			dev_err(p->dev, "the LAN stays on bcm4908_enet: %d\n", err);
	}
	return 0;
}

int rdp_restart(void)
{
	struct rdp_priv *p = rdp_self;
	int err;

	if (!p || !p->started)
		return -ENODEV;
	mutex_lock(&rdp_restart_mutex);
	err = rdp_restart_all(p, !p->wd_gave_up);
	mutex_unlock(&rdp_restart_mutex);
	return err;
}

/* does this core answer? 0 = core A main, 1 = A pico, 2 = B main (B pico takes no messages) */
int rdp_core_ping(unsigned int core, u32 *us)
{
	static const struct {
		LILAC_RDD_RUNNER_INDEX_DTS runner;
		u32 offset;
	} c[3] = {
		{ FAST_RUNNER_A, RUNNER_PRIVATE_0_OFFSET },
		{ PICO_RUNNER_A, RUNNER_PRIVATE_0_OFFSET },
		{ FAST_RUNNER_B, RUNNER_PRIVATE_1_OFFSET },
	};
	extern BL_LILAC_RDD_ERROR_DTE f_rdd_cpu_tx_send_message(LILAC_RDD_CPU_TX_MESSAGE_TYPE type,
								LILAC_RDD_RUNNER_INDEX_DTS runner,
								uint32_t private_offset, uint32_t p0,
								uint32_t p1, uint32_t p2,
								BL_LILAC_RDD_CPU_WAIT_DTE wait);
	unsigned long flags;
	ktime_t t0 = ktime_get();
	int rc;

	bdmf_fastlock_lock_irq(&int_lock_irq, flags);
	rc = f_rdd_cpu_tx_send_message(LILAC_RDD_CPU_TX_MESSAGE_GLOBAL_REGISTERS_GET, c[core].runner,
				       c[core].offset, 0, 0, 0, BL_LILAC_RDD_WAIT);
	bdmf_fastlock_unlock_irq(&int_lock_irq, flags);
	if (us)
		*us = ktime_us_delta(ktime_get(), t0);
	return rc;
}

/*
 * The watchdog. A list gone wrong has shown three ways for the Runner to stop, none of them seen by
 * the kernel: a core running in circles still answers the CPU's messages but takes no more frames, or
 * a leak of SRAM buffers leaves the cores idle and every frame dropped, or the list wrote over the
 * words that say where the Runner's tables are. So: the words, the messages, frames dropped with
 * nothing coming out, a core busy with no frames going in or out.
 */
#define RDP_WD_MEMORY	BIT(0)
#define RDP_WD_MESSAGE	BIT(1)
#define RDP_WD_STALL	BIT(2)
#define RDP_WD_BUSY	BIT(3)
#define RDP_WD_FPM	BIT(4)
#define RDP_WD_CPU_TX	BIT(5)
#define RDP_WD_WIFI_TX	BIT(6)
#define RDP_WD_DOWN	BIT(7)	/* the last restart failed */
#define RDP_WD_TX_SENT	16	/* frames from the CPU with none on the wire */
#define RDP_WD_TICKS	3	/* checks with this evidence before a reset; RDP_WD_MEMORY does not wait */
#define RDP_WD_RESETS	5	/* something a reset does not cure: no reset loop */
#define RDP_WD_DOWN_RETRY_S	60U	/* after giving up, if the Runner did not even come back */
#define RDP_WD_ROUNDS	10000
#define RDP_WD_FPM_LOW	16384	/* free tokens of 131072 */
#define RDP_WD_IDLE_BIT	BIT(21)

static const struct {
	const char *name;
	u32 runner, sram;
} rdp_fixed[] = {
	{ "DS keys", RUNNER_PRIVATE_0_OFFSET, DS_CONNECTION_TABLE_CONFIG_ADDRESS },
	{ "US keys", RUNNER_PRIVATE_1_OFFSET, US_CONNECTION_TABLE_CONFIG_ADDRESS },
	{ "DS contexts", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_TABLE_CONFIG_ADDRESS },
	{ "DS list continuation", RUNNER_PRIVATE_0_OFFSET, DS_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS },
	{ "US list continuation", RUNNER_PRIVATE_1_OFFSET, US_CONTEXT_CONTINUATION_TABLE_CONFIG_ADDRESS },
	{ "DS buffers", RUNNER_PRIVATE_0_OFFSET, DS_BPM_DDR_BUFFERS_BASE_ADDRESS },
	{ "DS buffers 1", RUNNER_PRIVATE_0_OFFSET, DS_BPM_DDR_1_BUFFERS_BASE_ADDRESS },
	{ "DS buffers, optimized", RUNNER_PRIVATE_0_OFFSET, DS_BPM_DDR_OPTIMIZED_BUFFERS_BASE_ADDRESS },
	{ "DS buffers 1, optimized", RUNNER_PRIVATE_0_OFFSET, DS_BPM_DDR_1_OPTIMIZED_BUFFERS_BASE_ADDRESS },
	{ "US buffers", RUNNER_PRIVATE_1_OFFSET, US_BPM_DDR_BUFFERS_BASE_ADDRESS },
	{ "US buffers 1", RUNNER_PRIVATE_1_OFFSET, US_BPM_DDR_1_BUFFERS_BASE_ADDRESS },
	{ "US buffers, optimized", RUNNER_PRIVATE_1_OFFSET, US_BPM_DDR_OPTIMIZED_BUFFERS_BASE_ADDRESS },
	{ "US buffers 1, optimized", RUNNER_PRIVATE_1_OFFSET, US_BPM_DDR_1_OPTIMIZED_BUFFERS_BASE_ADDRESS },
};
static_assert(ARRAY_SIZE(rdp_fixed) == ARRAY_SIZE(rdp_fixed_value));

/* what the watchdog saw when it called the Runner stopped, printed when it is back: the console is slow */
static struct {
	u32 want[ARRAY_SIZE(rdp_fixed)], have[ARRAY_SIZE(rdp_fixed)];
	bool free_list;
	u64 waiting[2];
	u32 paused[2];
} rdp_wd_seen;

static void rdp_fixed_read(u32 *v)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rdp_fixed); i++)
		MREAD_32((u8 *)DEVICE_ADDRESS(rdp_fixed[i].runner) + rdp_fixed[i].sram, v[i]);
}

/* read again before it counts: a restart for one bad read would be a stop of our own making */
static bool rdp_fixed_changed(void)
{
	u32 first[ARRAY_SIZE(rdp_fixed)], v[ARRAY_SIZE(rdp_fixed)];
	unsigned int i;

	rdp_fixed_read(first);
	if (!memcmp(first, rdp_fixed_value, sizeof(first)) && rdp_tx_free_list_ok())
		return false;
	udelay(10);
	rdp_fixed_read(v);
	rdp_wd_seen.free_list = !rdp_tx_free_list_ok();
	if (!memcmp(v, rdp_fixed_value, sizeof(v)) && !rdp_wd_seen.free_list) {
		for (i = 0; i < ARRAY_SIZE(first); i++)
			if (first[i] != v[i])
				pr_warn_ratelimited("bcm4908-rdp: %s read 0x%08x once, then 0x%08x again\n", rdp_fixed[i].name,
						    first[i], v[i]);
		return false;
	}
	memcpy(rdp_wd_seen.want, rdp_fixed_value, sizeof(v));
	memcpy(rdp_wd_seen.have, v, sizeof(v));
	return true;
}

static void rdp_wd_report(struct rdp_priv *p, unsigned int reason)
{
	unsigned int i;

	if (reason & RDP_WD_MEMORY) {
		for (i = 0; i < ARRAY_SIZE(rdp_fixed); i++)
			if (rdp_wd_seen.have[i] != rdp_wd_seen.want[i])
				dev_err(p->dev, "it had changed: %s 0x%08x, was 0x%08x\n", rdp_fixed[i].name,
					rdp_wd_seen.have[i], rdp_wd_seen.want[i]);
		if (rdp_wd_seen.free_list)
			dev_err(p->dev, "the list of sent frames was wrong\n");
	}
	for (i = 0; reason & RDP_WD_CPU_TX && i < 2; i++)
		if (rdp_wd_seen.waiting[i])
			dev_err(p->dev, "%s: %llu frames waiting, %u pause frames from the other end meanwhile\n",
				i ? "WAN" : "LAN", rdp_wd_seen.waiting[i], rdp_wd_seen.paused[i]);
}

/* a core that is not idle a good half of the time */
static bool rdp_wd_core_busy(void)
{
	u32 idle[4] = {};
	unsigned int i;

	for (i = 0; i < RDP_WD_ROUNDS; i++) {
		RUNNER_REGS_CFG_MAIN_PROFILING_STS v;

		RUNNER_REGS_0_CFG_MAIN_PROFILING_STS_READ(v);
		idle[0] += !!(*(u32 *)&v & RDP_WD_IDLE_BIT);
		RUNNER_REGS_0_CFG_PICO_PROFILING_STS_READ(v);
		idle[1] += !!(*(u32 *)&v & RDP_WD_IDLE_BIT);
		RUNNER_REGS_1_CFG_MAIN_PROFILING_STS_READ(v);
		idle[2] += !!(*(u32 *)&v & RDP_WD_IDLE_BIT);
		RUNNER_REGS_1_CFG_PICO_PROFILING_STS_READ(v);
		idle[3] += !!(*(u32 *)&v & RDP_WD_IDLE_BIT);
		if (!(i & 1023))
			cond_resched();
	}
	for (i = 0; i < 4; i++)
		if (idle[i] < RDP_WD_ROUNDS / 2)
			return true;
	return false;
}

/*
 * The evidence adds up over the checks, and only what shows the Runner alive takes it back: frames
 * are not there every second, and a sample of a core running in circles can look idle.
 */
static unsigned int rdp_wd_check(struct rdp_priv *p)
{
	u32 in, dropped, tx;
	unsigned int core, way, reason = 0;
	u64 out, frames;

	if (rdp_fixed_changed())
		reason |= RDP_WD_MEMORY;

	/*
	 * Worth a report, not a reset: the BBH drops what is longer than the 1536 bytes data_path_init() gives it, far
	 * below the 4096 of a buffer, and a host sending jumbo frames at the WAN socket must not be able to reset the
	 * Runner.
	 */
	if (READ_ONCE(rdp_rx_overlong) != p->wd_overlong) {
		p->wd_overlong = READ_ONCE(rdp_rx_overlong);
		dev_err(p->dev, "overflow: a frame of %u bytes from Runner port %u, reason %u, %llu so far\n",
			rdp_rx_overlong_len, rdp_rx_overlong_port, rdp_rx_overlong_reason, p->wd_overlong);
	}

	/* a leak of the frame buffers: normally nearly all of them are free */
	if (rdp_fpm_free_tokens() < RDP_WD_FPM_LOW) {
		if (++p->wd_fpm >= RDP_WD_TICKS)
			reason |= RDP_WD_FPM;
	} else {
		p->wd_fpm = 0;
	}

	dropped = 0;
	for (core = 0; core < 3; core++)
		if (rdp_core_ping(core, NULL))
			dropped = 1;
	if (dropped)
		p->wd_message++;
	else
		p->wd_message = 0;
	if (p->wd_message >= RDP_WD_TICKS)
		reason |= RDP_WD_MESSAGE;

	rdp_traffic_read(&in, &dropped, &out);
	if (out != p->wd_out)
		p->wd_stall = 0;
	else if (dropped)
		p->wd_stall++;
	if (p->wd_stall >= RDP_WD_TICKS)
		reason |= RDP_WD_STALL;

	if (in == p->wd_in && out == p->wd_out && rdp_wd_core_busy())
		p->wd_busy++;
	else if (p->wd_busy)
		p->wd_busy--;
	if (p->wd_busy >= RDP_WD_TICKS)
		reason |= RDP_WD_BUSY;

	p->wd_in = in;
	p->wd_out = out;

	/*
	 * The cores can all answer while the frames of the CPU go nowhere: the Runner takes them and the EMAC
	 * sends nothing. Each way apart, one can stand with the other working. Each has a counter of its own that only
	 * grows: the difference of two counters read one after the other can go below zero.
	 */
	for (way = 0; way < 2; way++) {
		/* the EMAC first: a frame given to the Runner after that moves its counter later on */
		tx = rdp_emac_tx_frames(way);
		frames = way ? rdp_net_tx_frames() : rdp_lan_tx_frames();
		rdp_wd_seen.waiting[way] = 0;
		if (tx != p->wd_tx_frames[way] || p->wd_tx_new[way]) {
			p->wd_tx_new[way] = false;
			p->wd_tx_frames[way] = tx;
			p->wd_tx_sent[way] = frames;
			p->wd_tx_paused[way] = rdp_emac_pause_frames(way);
			p->wd_tx_stuck[way] = 0;
		} else if (frames - p->wd_tx_sent[way] > RDP_WD_TX_SENT) {
			if (++p->wd_tx_stuck[way] >= RDP_WD_TICKS) {
				rdp_wd_seen.waiting[way] = frames - p->wd_tx_sent[way];
				rdp_wd_seen.paused[way] = rdp_emac_pause_frames(way) - p->wd_tx_paused[way];
				reason |= RDP_WD_CPU_TX;
			}
		}
	}
	if (rdp_dhd_stalled(RDP_WD_TICKS))
		reason |= RDP_WD_WIFI_TX;
	return reason;
}

/*
 * Memory the kernel and the programs took since the start, what tmpfs holds apart: its logs are not a
 * leak. The report says who has it: sk_buffs the Runner holds, the kernel, programs, frame buffers.
 */
static unsigned long rdp_mem_used_mb(void)
{
	struct sysinfo si;

	si_meminfo(&si);
	return ((si.totalram - si_mem_available() - global_node_page_state(NR_SHMEM)) << PAGE_SHIFT) >> 20;
}

static unsigned long rdp_mem_kernel(void)
{
	return global_node_page_state_pages(NR_SLAB_UNRECLAIMABLE_B);
}

static void rdp_mem_report(struct rdp_priv *p, unsigned long growth, const char *what)
{
	long slab = (long)rdp_mem_kernel() - p->mem_base_kernel;
	long anon = (long)global_node_page_state(NR_ANON_MAPPED) - p->mem_base_anon;
	unsigned long shmem = global_node_page_state(NR_SHMEM);
	u32 pending = READ_ONCE(g_cpu_tx_pending_free_indexes_counter), tokens = 0;

	if (!rdp_hw_lock()) {
		tokens = rdp_fpm_free_tokens();
		rdp_hw_unlock();
	}
	/* a leak in the kernel or a driver shows in the first number, one in a program in the second */
	dev_warn(p->dev, "memory: %s, %lu MB more than at the start: kernel objects %+ld MB, programs %+ld MB, tmpfs %lu MB, available %lu MB\n",
		 what, growth, (slab << PAGE_SHIFT) >> 20, (anon << PAGE_SHIFT) >> 20, (shmem << PAGE_SHIFT) >> 20,
		 (si_mem_available() << PAGE_SHIFT) >> 20);
	dev_warn(p->dev, "memory: frames held by the Runner %u, free frame tokens %u, too long frames %llu, Runner resets %u\n",
		 pending, tokens, READ_ONCE(rdp_rx_overlong), rdp_wd_resets);
}

/* once in 10 seconds; false: the check is over, this router is going down */
static bool rdp_mem_check(struct rdp_priv *p)
{
	unsigned long used = rdp_mem_used_mb(), growth;

	if (!p->mem_base || time_before(jiffies, p->mem_base_until)) {
		/* the system settles first: daemons, conntrack, the radios */
		p->mem_base = used;
		p->mem_base_kernel = rdp_mem_kernel();
		p->mem_base_anon = global_node_page_state(NR_ANON_MAPPED);
		if (!p->mem_base_until)
			p->mem_base_until = jiffies + 120 * HZ;
		return true;
	}
	growth = used > p->mem_base ? used - p->mem_base : 0;
	p->mem_growth = growth;
	if (growth < READ_ONCE(mem_warn_mb)) {
		p->mem_warned = false;
		p->mem_reset_done = false;
		p->mem_over_at = 0;
		return true;
	}
	if (!p->mem_warned) {
		p->mem_warned = true;
		rdp_mem_report(p, growth, "growing");
	}
	if (growth < READ_ONCE(mem_limit_mb))
		return true;
	/* once when it gets there, then every 10 minutes for as long as it stays */
	if (!p->mem_over_at || time_after(jiffies, p->mem_over_at + 600 * HZ)) {
		p->mem_over_at = jiffies;
		rdp_mem_report(p, growth, "over the limit");
	}
	if (READ_ONCE(mem_reset) && !p->mem_reset_done && READ_ONCE(g_cpu_tx_pending_free_indexes_counter) > 1024) {
		/* the sk_buffs in the Runner's hands go back with a reset */
		p->mem_reset_done = true;
		dev_err(p->dev, "memory: resetting the Runner, it holds the frames\n");
		rdp_wd_resets++;
		rdp_restart();
		return true;
	}
	if (READ_ONCE(mem_reboot)) {
		dev_emerg(p->dev, "memory: rebooting\n");
		orderly_reboot();
		return false;
	}
	return true;
}

/*
 * Five resets in an hour are something a reset does not cure: the LAN goes back to bcm4908_enet, so the router
 * stays reachable, and the Runner gets another chance later. The router itself is not restarted.
 */
static void rdp_wd_give_up(struct rdp_priv *p, unsigned int reason)
{
	dev_err(p->dev, "Runner stopped again (0x%x), no more resets for %u s, the LAN on bcm4908_enet\n", reason,
		READ_ONCE(wd_retry_s));
	mutex_lock(&rdp_restart_mutex);
	p->wd_gave_up = jiffies | 1;
	rdp_lan_back();
	rdp_dhd_hold(true);
	/* the flows go with its tables, and the WAN socket may yet work */
	if (rdp_restart_all(p, false))
		dev_err(p->dev, "it did not come back, the WAN is down, next try in %u s\n",
			min(READ_ONCE(wd_retry_s), RDP_WD_DOWN_RETRY_S));
	mutex_unlock(&rdp_restart_mutex);
}

static void rdp_wd_try_again(struct rdp_priv *p)
{
	int err;

	dev_warn(p->dev, "trying the Runner again\n");
	mutex_lock(&rdp_restart_mutex);
	p->wd_gave_up = 0;
	p->wd_recent = 0;
	rdp_wd_resets++;
	rdp_dhd_hold(false);
	err = rdp_restart_all(p, true);
	if (err || (lan && p->rx_up && !READ_ONCE(rdp_lan_conduit))) {
		if (err)
			dev_err(p->dev, "the Runner did not come back: %d\n", err);
		p->wd_gave_up = jiffies | 1;
		rdp_dhd_hold(true);
	}
	mutex_unlock(&rdp_restart_mutex);
}

/* is somebody there to restart it? */
bool rdp_wd_active(void)
{
	return READ_ONCE(watchdog) > 0 && !READ_ONCE(rdp_self->wd_gave_up);
}

static void rdp_wd_fn(struct work_struct *w)
{
	struct rdp_priv *p = container_of(to_delayed_work(w), struct rdp_priv, wd);
	int period = READ_ONCE(watchdog);
	unsigned long retry;
	unsigned int reason = 0;

	/*
	 * Until the next full check only the words that say where the tables are, ten times a second: with one of
	 * them wrong the Runner may write anywhere, also into the memory of the kernel.
	 */
	if (period > 0 && !p->wd_gave_up && time_before(jiffies, p->wd_next)) {
		bool changed = false;

		if (!rdp_hw_lock()) {
			changed = !p->failed && rdp_fixed_changed();
			rdp_hw_unlock();
		}
		if (!changed) {
			schedule_delayed_work(&p->wd, HZ / 10);
			return;
		}
	}
	p->wd_next = jiffies + max(period, 1) * HZ;

	/* with the Runner down the WAN is dead: then every minute */
	retry = READ_ONCE(p->failed) ? min(READ_ONCE(wd_retry_s), RDP_WD_DOWN_RETRY_S) : READ_ONCE(wd_retry_s);
	if (p->wd_gave_up && time_after(jiffies, p->wd_gave_up + retry * HZ))
		rdp_wd_try_again(p);
	if (!rdp_hw_lock()) {
		if (!p->failed) {
			rdp_emac_stats_update();
			if (period > 0 && !p->wd_gave_up)
				reason = rdp_wd_check(p);
		}
		rdp_hw_unlock();
	}
	/*
	 * Nothing to look at after a failed restart: the block may be off, and its rings are not up. Only another try
	 * helps, and with the watchdog off nobody else makes one.
	 */
	if (READ_ONCE(p->failed) && !p->wd_gave_up)
		reason = RDP_WD_DOWN;

	if (time_after_eq(jiffies, p->mem_next)) {
		p->mem_next = jiffies + 10 * HZ;
		if (!rdp_mem_check(p))
			return;
	}

	if (reason) {
		p->wd_message = 0;
		p->wd_stall = 0;
		p->wd_busy = 0;
		memset(p->wd_tx_stuck, 0, sizeof(p->wd_tx_stuck));
		/* one reset a day is bad luck, five in an hour something a reset does not cure */
		if (time_after(jiffies, p->wd_last + 3600 * HZ))
			p->wd_recent = 0;
		p->wd_last = jiffies;
		p->wd_last_reason = reason;
		if (++p->wd_recent > RDP_WD_RESETS) {
			rdp_wd_give_up(p, reason);
		} else {
			rdp_wd_resets++;
			dev_err(p->dev, "Runner stopped (0x%x), reset %u\n", reason, rdp_wd_resets);
			rdp_restart();
		}
		rdp_wd_report(p, reason);
	}
	if (period > 0 && !p->wd_gave_up)
		schedule_delayed_work(&p->wd, HZ / 10);
	else
		schedule_delayed_work(&p->wd, (period > 0 ? period : 5) * HZ);
}

#ifdef RDP_TEST
/* for the lab: the LAN to the Runner or to bcm4908_enet, not in the middle of a restart */
int rdp_test_lan(bool runner)
{
	int err = 0;

	mutex_lock(&rdp_restart_mutex);
	if (runner)
		err = rdp_lan_cutover();
	else
		rdp_lan_back();
	mutex_unlock(&rdp_restart_mutex);
	return err;
}

void rdp_wd_test_give_up(void)
{
	rdp_wd_give_up(rdp_self, 0);
}
#endif

/* for the logger: one name=value a line */
static int rdp_proc_show(struct seq_file *s, void *unused)
{
	struct rdp_priv *p = s->private;

	seq_printf(s, "resets=%u\nlast_reason=0x%x\noverlong=%llu\noverlong_len=%u\nmem_growth_mb=%lu\n", rdp_wd_resets,
		   p->wd_last_reason, READ_ONCE(rdp_rx_overlong), rdp_rx_overlong_len, p->mem_growth);
	seq_printf(s, "gave_up=%d\n", !!p->wd_gave_up);
	rdp_tx_qos_show(s);
	if (rdp_hw_lock())
		return 0;
	seq_printf(s, "fpm_free=%u\ntx_pending=%u\n", rdp_fpm_free_tokens(),
		   READ_ONCE(g_cpu_tx_pending_free_indexes_counter));
	rdp_rx_counters_show(s);
	rdp_hw_unlock();
	rdp_lan_show(s);
	return 0;
}

/* the CPU rings, the WAN's queue and its interface */
static int rdp_rings_init(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	int err;

	err = rdp_rx_init(dev);
	if (!err)
		err = rdp_tm_init(dev);
	if (err)
		return err;
	/* what is left of an interface that failed goes now, the PHY above all: the switch needs it (rdp_wan_return()) */
	if (!devres_open_group(dev, rdp_rings_init, GFP_KERNEL))
		return -ENOMEM;
	err = rdp_net_init(pdev);
	if (err)
		devres_release_group(dev, rdp_rings_init);
	else
		devres_close_group(dev, rdp_rings_init);
	return err;
}

static int rdp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	RUNNER_REGS_CFG_GLOBAL_CTRL ctrl;
	struct rdp_priv *p;
	u32 mhz;
	int err;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;
	rdp_self = p;
	INIT_DELAYED_WORK(&p->wd, rdp_wd_fn);
	p->wd_next = jiffies;	/* they start below zero: 0 would be five minutes away */
	platform_set_drvdata(pdev, p);

	p->rdp = devm_platform_ioremap_resource_byname(pdev, "rdp");
	if (IS_ERR(p->rdp))
		return PTR_ERR(p->rdp);
	p->fpm = devm_platform_ioremap_resource_byname(pdev, "fpm");
	if (IS_ERR(p->fpm))
		return PTR_ERR(p->fpm);

	err = rdp_get_mem(dev, "buffer", &rdp_buffer);
	if (err)
		return dev_err_probe(dev, err, "buffer memory\n");
	err = rdp_get_mem(dev, "flow", &rdp_flow);
	if (err)
		return dev_err_probe(dev, err, "flow memory\n");

	err = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (err)
		return err;

	/* the FPM's power domain (BCM_PMB_FPM), through the PMC's mailbox */
	err = devm_pm_runtime_enable(dev);
	if (err)
		return err;
	err = pm_runtime_resume_and_get(dev);
	if (err)
		return dev_err_probe(dev, err, "FPM power\n");
	p->powered = true;

	/*
	 * The Runner clock: the parameter, else the SoC's from the device tree, else what
	 * CFG_GLOBAL_CTRL.micro_sec_val holds. On the BCM4908 that is the register's reset value
	 * 0x15e, 351 MHz, while the Runner runs at 800: taken as the clock, it made every timer of
	 * the microcode run 2.28 times too fast (2026-11-09, found with the upload limiter).
	 */
	soc_base_address = (uint8_t __force *)p->rdp;
	RUNNER_REGS_0_CFG_GLOBAL_CTRL_READ(ctrl);
	if (runner_mhz)
		mhz = runner_mhz;
	else if (of_property_read_u32(dev->of_node, "brcm,runner-clock-mhz", &mhz))
		mhz = ctrl.micro_sec_val + 1;
	rdp_runner_mhz = mhz;

	dev_info(dev, "buffer %u MB at %pa, flow %u MB at %pa, Runner clock %u MHz (register: %u)\n",
		 rdp_buffer.size >> 20, &rdp_buffer.phys, rdp_flow.size >> 20, &rdp_flow.phys,
		 mhz, ctrl.micro_sec_val + 1);

	p->dbg = debugfs_create_dir("bcm4908-rdp", NULL);
	debugfs_create_file("tables", 0400, p->dbg, p, &rdp_tables_fops);
	debugfs_create_file("dump", 0400, p->dbg, p, &rdp_dump_fops);
	debugfs_create_file("rx", 0400, p->dbg, p, &rdp_rx_dbg_fops);
	rdp_rx_diag_debugfs_init(p->dbg);
	debugfs_create_file("emac", 0400, p->dbg, p, &rdp_emac_dbg_fops);
	debugfs_create_file("ctl", 0200, p->dbg, p, &rdp_ctl_fops);
	debugfs_create_file("regs", 0400, p->dbg, p, &rdp_regs_fops);

	if (!start)
		return 0;
	if (mhz < 2) {
		dev_err(dev, "no Runner clock from CFE, give runner_mhz\n");
		return 0;
	}
	/*
	 * The microcode cannot ship with the image, so its absence is a normal state: the
	 * module stays loaded, the Runner stays off, and the rest of the router is untouched.
	 */
	err = rdp_load_firmware(p);
	if (err) {
		dev_err(dev, "no Runner microcode (%d): datapath stays off\n", err);
		rdp_release_firmware(p);
		return 0;
	}
	err = rdp_start(p, mhz);
	if (err) {
		dev_err(dev, "datapath not up: %d\n", err);
		return 0;
	}
	rdp_cfgdump_init(p->dbg);
	rdp_fc_test_debugfs_init(p->dbg);
	/*
	 * Until here the WAN socket is on the switch, where it works without the Runner;
	 * the Runner takes it now, before its interfaces exist. If that fails the WAN
	 * stays on the switch and the Runner forwards nothing.
	 */
	if (rx && wan && rdp_wan_takeover(dev)) {
		dev_err(dev, "the WAN socket stays on the switch: the Runner stays idle\n");
	} else if (rx && (err = rdp_rings_init(pdev))) {
		dev_err(dev, "CPU rings not set up: %d\n", err);
		rdp_wan_return(dev);
	} else {
		p->rx_up = rx;
	}
	p->wd_tx_new[0] = true;
	p->wd_tx_new[1] = true;
	if (p->rx_up && lan) {
		mutex_lock(&rdp_restart_mutex);
		err = rdp_lan_cutover();
		mutex_unlock(&rdp_restart_mutex);
		if (err)
			dev_err(dev, "LAN stays on bcm4908_enet: %d\n", err);
	}
	proc_create_single_data("bcm4908-rdp", 0444, NULL, rdp_proc_show, p);
	if (p->rx_up)
		rdp_dhd_auto();
	schedule_delayed_work(&p->wd, 5 * HZ);
	return 0;
}

static void rdp_remove(struct platform_device *pdev)
{
	struct rdp_priv *p = platform_get_drvdata(pdev);

	cancel_delayed_work_sync(&p->wd);
	rdp_dhd_exit();
	rdp_lan_back();
	remove_proc_entry("bcm4908-rdp", NULL);
	debugfs_remove_recursive(p->dbg);
	rdp_release_firmware(p);
	if (p->powered)
		pm_runtime_put(&pdev->dev);
}

static const struct of_device_id rdp_of_match[] = {
	{ .compatible = "brcm,bcm4908-runner" },
	{ }
};
MODULE_DEVICE_TABLE(of, rdp_of_match);

static struct platform_driver rdp_driver = {
	.probe = rdp_probe,
	.remove = rdp_remove,
	.driver = {
		.name = "bcm4908-rdp",
		.of_match_table = rdp_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(rdp_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("BCM4908 Runner (RDP) datapath");
