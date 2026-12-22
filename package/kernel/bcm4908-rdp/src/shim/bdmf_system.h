/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* SPDX-FileCopyrightText: 2013-2015 Broadcom */
/*
 * Replacement of BDMF's Linux "ce" system layer (bdmf/system/linux/ce/bdmf_system.h)
 * for the BCM4908 Runner (RDP) code on a mainline kernel: a system buffer is a plain
 * sk_buff, without Broadcom's FKB/nbuff and gbpm. The kernel-generic part of BDMF's
 * system layer (bdmf_system_common.h, GPL) is used as it is.
 */
#ifndef _BDMF_SYSTEM_H_
#define _BDMF_SYSTEM_H_

#include <linux/io.h>
#include <linux/skbuff.h>
#include "bdmf_system_common.h"

#define BDMF_RX_CSUM_VERIFIED_MASK	0x01
#define BDMF_RX_CSUM_VERIFIED_SHIFT	0

/* The Runner tables and rings live in coherent DMA memory (rdp_mm.h). */
static inline void bdmf_dcache_inv(unsigned long addr, unsigned long size) { }
static inline void bdmf_dcache_flush(unsigned long addr, unsigned long size) { }
static inline void bdmf_fpm_dcache_flush(unsigned long addr, unsigned long size) { }

static inline void bdmf_sysb_free(bdmf_sysb sysb)
{
	dev_kfree_skb_any((struct sk_buff *)sysb);
}

static inline void *bdmf_sysb_data(const bdmf_sysb sysb)
{
	return ((struct sk_buff *)sysb)->data;
}

static inline uint32_t bdmf_sysb_length(const bdmf_sysb sysb)
{
	return ((struct sk_buff *)sysb)->len;
}

static inline void bdmf_sysb_length_set(const bdmf_sysb sysb, uint32_t len)
{
	((struct sk_buff *)sysb)->len = len;
}

static inline uint32_t bdmf_sysb_data_length(const bdmf_sysb sysb)
{
	return skb_headlen((struct sk_buff *)sysb);
}

/* Data buffers of the CPU RX rings; provided by the driver. */
uint32_t bdmf_sysb_databuf_alloc(void **bufp, uint32_t num_buffs, uint32_t prio,
				 unsigned long context);
void bdmf_sysb_databuf_free(void *datap, unsigned long context);

static inline void *bdmf_ioremap(bdmf_phys_addr_t phys_addr, size_t size)
{
	return ioremap(phys_addr, size);
}

/* No GSO offload through the Runner. */
static inline void *bdmf_sysb_gso_data(const bdmf_sysb sysb, uint32_t *is_gso_pkt_p)
{
	*is_gso_pkt_p = 0;
	return bdmf_sysb_data(sysb);
}

#endif /* _BDMF_SYSTEM_H_ */
