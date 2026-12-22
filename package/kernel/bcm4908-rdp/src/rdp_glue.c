// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * What the GPL Runner core (gpl/) takes from BDMF, Broadcom's kernel and the closed
 * rdpa layer of the stock firmware, on a mainline kernel.
 *
 * The BDMF debug shell is not built; its printing goes to the seq_file of the debugfs
 * file being read (rdp_main.c), so the stock's table dumps (rdd_shell.c "ptl"/"pte")
 * come out in the stock's format and can be compared with a dump of the stock.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/seq_file.h>
#include "bdmf_system.h"
#include "bdmf_shell.h"
#include "rdpa_types.h"
#include "rdpa_cpu_basic.h"
#include "rdpa_cpu.h"
#include "rdpa_dhd_helper_basic.h"
#include "linux/nbuff.h"
#include "rdp_drv.h"

/* ---- BDMF system layer ---- */

void *bdmf_alloc(size_t size)
{
	return kmalloc(size, GFP_ATOMIC);
}

void bdmf_free(void *p)
{
	kfree(p);
}

int bdmf_global_trace_level;

void bdmf_trace(const char *format, ...)
{
	va_list args;

	va_start(args, format);
	vprintk(format, args);
	va_end(args);
}

/* the session of the debugfs shell is its seq_file; without one, the kernel log */
void bdmf_session_print(bdmf_session_handle session, const char *format, ...)
{
	va_list args;

	va_start(args, format);
	if (session)
		seq_vprintf((struct seq_file *)session, format, args);
	else
		vprintk(format, args);
	va_end(args);
}

/* hex dump in the stock shell's word format (bdmf_session.c): "0000: 00000000 ... ascii" */
void bdmf_session_hexdump(bdmf_session_handle session, void *buffer, uint32_t offset,
			  uint32_t count)
{
	uint8_t *d = buffer;
	uint32_t i, n;

	while (count) {
		n = min_t(uint32_t, count, 16);
		bdmf_session_print(session, "%04x: ", offset & 0xffff);
		for (i = 0; i < n; i++) {
			bdmf_session_print(session, "%02x", d[i]);
			if (!((i + 1) % 4))
				bdmf_session_print(session, " ");
		}
		for (; i < 16; i++)
			bdmf_session_print(session, (i + 1) % 4 ? "  " : "   ");
		for (i = 0; i < n; i++)
			bdmf_session_print(session, "%c", d[i] >= 0x20 && d[i] < 0x7f ? d[i] : '.');
		bdmf_session_print(session, "\n");
		count -= n;
		d += n;
		offset += n;
	}
}

/* ---- Broadcom's PMC (clk_rst.h): the Runner clock, for the UniMAC's EEE reference ---- */

unsigned long get_rdp_freq(unsigned int *rdp_freq)
{
	*rdp_freq = rdp_runner_mhz;
	return rdp_runner_mhz;
}

/* ---- BDMF debug shell: commands are not registered ---- */

bdmfmon_handle_t bdmfmon_dir_find(bdmfmon_handle_t parent, const char *name)
{
	return NULL;
}

bdmfmon_handle_t bdmfmon_dir_add(bdmfmon_handle_t parent, const char *name, const char *help,
				 bdmf_access_right_t access_right,
				 const bdmfmon_dir_extra_parm_t *extras)
{
	return NULL;
}

int bdmfmon_cmd_add(bdmfmon_handle_t dir, const char *name, bdmfmon_cmd_cb_t cmd_cb,
		    const char *help, bdmf_access_right_t access_right,
		    const bdmfmon_cmd_extra_parm_t *extras, bdmfmon_cmd_parm_t parms[])
{
	return 0;
}

/* ---- Broadcom's kernel: reserved memory by name (rdp_drv_bpm.c asks for "buffer") ---- */

int BcmMemReserveGetByName(char *name, void **addr, uint32_t *size)
{
	const struct rdp_mem *m;

	if (!strcmp(name, "buffer"))
		m = &rdp_buffer;
	else if (!strcmp(name, "flow"))
		m = &rdp_flow;
	else
		return -ENOENT;
	if (!m->virt)
		return -ENOENT;
	*addr = m->virt;
	*size = m->size;
	return 0;
}

/*
 * ---- CPU rings ----
 * Stage 1 creates no CPU ring, so none of these may be reached yet: complain once.
 */
uint32_t bdmf_sysb_databuf_alloc(void **bufp, uint32_t num_buffs, uint32_t prio,
				 unsigned long context)
{
	WARN_ONCE(1, "bcm4908-rdp: CPU ring buffers are not there yet\n");
	return 0;
}

void bdmf_sysb_databuf_free(void *datap, unsigned long context)
{
	WARN_ONCE(1, "bcm4908-rdp: CPU ring buffers are not there yet\n");
}

/* the buffer and flow memories are mapped write-combining (rdp_main.c): nothing to do */
void rdp_shim_cache_inv(void *addr, unsigned long len)
{
}

FkBuff_t *fkb_init(uint8_t *pbuf, uint32_t headroom, uint8_t *pdata, uint32_t len)
{
	WARN_ONCE(1, "bcm4908-rdp: no FKB on a mainline kernel\n");
	return NULL;
}

/* only for the buffers of RX, which the Runner does not get from this driver: the configuration of a radio passes here once */
u32 fpm_convert_rdp_token_to_fpm_token(u32 token)
{
	return 0;
}

u32 fpm_convert_fpm_token_to_rdp_token(u32 token)
{
	return 0;
}

u32 fpm_alloc_max_size_token_pool(int pool)
{
	return 0;
}

void fpm_free_token(u32 token)
{
}

u8 *fpm_token_to_buffer(u32 token)
{
	return NULL;
}

bdmf_boolean tx_complete_host_send2dhd_flag = 1;

int bdmf_print(const char *format, ...)
{
	va_list args;
	int n;

	va_start(args, format);
	n = vprintk(format, args);
	va_end(args);
	return n;
}

/* rdd_shell.c registers the DHD shell commands of rdd_dhd_helper_shell.c (not built) */
void rdd_dhd_helper_shell_cmds_init(bdmfmon_handle_t rdd_dir)
{
}

/* ---- closed rdpa ---- */

/* rdd port -> rdpa interface (the table of rdpa_gpl_handwritten.c in the GPL code), with the CPU rings */
rdpa_if map_rdd_to_rdpa_if[64];

void rdpa_cpu_rx_dump_packet(char *name, rdpa_cpu_port port, bdmf_index queue,
			     rdpa_cpu_rx_info_t *info, uint32_t dst_ssid)
{
}
