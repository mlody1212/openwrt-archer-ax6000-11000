/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* SPDX-FileCopyrightText: 2013 Broadcom */
/*
 * Broadcom's nbuff (FKB) is not in mainline. Of it the Runner CPU ring code needs
 * only the cache invalidation of a buffer the Runner wrote; the driver provides it
 * through the DMA API.
 */
#ifndef _SHIM_LINUX_NBUFF_H_
#define _SHIM_LINUX_NBUFF_H_

/*
 * The stock kernel places an FKB header (struct fkbuff) at the start of every
 * receive buffer (BCM_FKB_INPLACE in bcm_pkt_lengths.h). Here it only decides where
 * the data starts in our own receive buffers, whose address the host writes into the
 * descriptor. PLACEHOLDER size until the stock layout is read (stage 0.3).
 */
struct fkbuff { unsigned long w[16]; };
typedef struct fkbuff FkBuff_t;

#define PFKBUFF_PHEAD_OFFSET	sizeof(FkBuff_t)
#define PDATA_TO_PFKBUFF(pdata, headroom) \
	((FkBuff_t *)((uint8_t *)(pdata) - (headroom) - PFKBUFF_PHEAD_OFFSET))
#define PFKBUFF_TO_PDATA(pfkb, headroom) \
	((uint8_t *)(pfkb) + PFKBUFF_PHEAD_OFFSET + (headroom))
/* FKB RX path of the stock enet driver; our driver builds sk_buffs instead */
FkBuff_t *fkb_init(uint8_t *pbuf, uint32_t headroom, uint8_t *pdata, uint32_t len);

void rdp_shim_cache_inv(void *addr, unsigned long len);
#define cache_invalidate_len_outer_first(addr, len) \
	rdp_shim_cache_inv((void *)(addr), (unsigned long)(len))
#define cache_invalidate_len(addr, len) \
	rdp_shim_cache_inv((void *)(addr), (unsigned long)(len))

#endif /* _SHIM_LINUX_NBUFF_H_ */
