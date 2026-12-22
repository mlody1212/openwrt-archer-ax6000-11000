// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
// SPDX-FileCopyrightText: 2015 Broadcom
/*
 * FPM (free packet manager) of the BCM4908 Runner: the pool set-up of Broadcom's
 * fpm driver (bcmdrivers/opensource/char/fpm/impl1/fpm_core.c, fpm_probe(), GPL),
 * without its token tracking, UBUS capture, statistics and interrupt handler.
 *
 * As on the stock firmware ("FPM will initialize 2 pool[s] with token size set to
 * 256B. This requires 32MB"): two pools of 256-byte tokens, one half each of the
 * 32 MB "buffer" reservation, allocation and free weights 1. The block must be
 * powered (power domain BCM_PMB_FPM) before any of this.
 */
#include <linux/kernel.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/seq_file.h>
#include "fpm.h"
#include "fpm_dev.h"
#include "fpm_priv.h"	/* in this order, as fpm_core.c */

struct fpmdev *fpm;
DEFINE_SPINLOCK(fpm_reg_lock);

static struct fpmdev rdp_fpmdev;

/* called by data_path_init(): the FPM holds the Broad Bus in reset until then */
void fpm_reset_bb(bool reset)
{
	FPM_SET_BB_RESET(reset ? 1 : 0);
}

/* called by data_path_init(): allocate from both pools */
void fpm_set_pool_sel_both(void)
{
	if (FPM_GET_POOL_INIT(1))
		FPM_SET_BB_POOL_SEL(FPM_BB_POOL_SEL_POOL_BOTH);
}

/* the DHD helper of the 2026-11 GPL fills the RX post ring from both pools in turn */
u32 fpm_alloc_token_pool(int pool, int size)
{
	return __fpm_alloc_token_pool(pool, size);
}

u32 rdp_fpm_free_tokens(void)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < FPM_POOL_NUM; i++)
		sum += FPM_GET_TOK_AVAIL(i);
	return sum;
}

void rdp_fpm_stats_show(struct seq_file *s)
{
	int i;

	for (i = 0; i < FPM_POOL_NUM; i++)
		seq_printf(s, "fpm pool %d: tokens free %u, lowest %u, underflow %u, overflow %u\n", i,
			   FPM_GET_TOK_AVAIL(i), FPM_GET_TOK_AVAIL_LOW_WTMK(i),
			   FPM_GET_UNDERFLOW(i), FPM_GET_OVERFLOW(i));
}

int rdp_fpm_init(struct device *dev, void __iomem *regs, phys_addr_t pbase,
		 void *vbase, u32 size)
{
	struct fpmdev *f = &rdp_fpmdev;
	int i;

	f->reg_vbase = (u32 __force *)regs;
	f->chunk_size = 256;
	for (i = 0; i < FPM_POOL_NUM; i++) {
		f->pool_size[i] = size / FPM_POOL_NUM;
		f->pool_pbase[i] = pbase + i * f->pool_size[i];
		f->pool_vbase[i] = vbase + i * f->pool_size[i];
		f->pool_alloc_weight[i] = 1;
		f->pool_free_weight[i] = 1;
	}
	fpm = f;

	if (FPM_GET_POOL_BASE_ADDR(0)) {
		dev_err(dev, "FPM pool 0 already set up (0x%08x)\n", FPM_GET_POOL_BASE_ADDR(0));
		return -EBUSY;
	}

	fpm_reset_bb(true);
	for (i = 0; i < FPM_POOL_NUM; i++)
		FPM_SET_POOL_INIT(i);
	for (i = 0; i < 1000; i++) {
		if (!FPM_GET_POOL_INIT(0) && (FPM_POOL_NUM < 2 || !FPM_GET_POOL_INIT(1)))
			break;
		udelay(10);
	}
	if (i == 1000) {
		dev_err(dev, "FPM pool init did not finish\n");
		return -ETIMEDOUT;
	}
	for (i = 0; i < FPM_POOL_NUM; i++)
		FPM_SET_POOL_ENABLE(i);

	FPM_SET_CHUNK_SIZE(FPM_CHUNK_SIZE_256);
	/* head and tail room of a network buffer, as fpm_core.c (the tail holds the sk_buff) */
	FPM_SET_CTL_SPARE((FPM_NET_BUF_HEAD_PAD << 16) | FPM_NET_BUF_TAIL_PAD);
	for (i = 0; i < FPM_POOL_NUM; i++) {
		FPM_SET_ALLOC_WEIGHT(i, f->pool_alloc_weight[i]);
		FPM_SET_FREE_WEIGHT(i, f->pool_free_weight[i]);
		FPM_SET_POOL_BASE_ADDR(i, (u32)f->pool_pbase[i]);
	}

	dev_info(dev, "FPM: %d pools of %u KB, 256-byte tokens, at %pa\n",
		 FPM_POOL_NUM, f->pool_size[0] >> 10, &pbase);
	return 0;
}
