/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* Kernel API that changed since 4.1, for the GPL RDP code as it is (included first). */
#ifndef _RDP_SHIM_KOMPAT_H_
#define _RDP_SHIM_KOMPAT_H_

#include <linux/types.h>
#include <linux/module.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/random.h>

/* prandom_u32() and prandom_seed() are gone (bdmf_rand16() in bdmf_system_common.h) */
#define prandom_u32()		get_random_u32()
#define prandom_seed(seed)	do { (void)(seed); } while (0)

/* Linux 6.15 renamed the timer calls the Broadcom headers use */
#include <linux/version.h>

/*
 * bdmf_system_common.h of TP-Link's 2026-11 GPL wraps do_gettimeofday(), gone
 * from Linux since 5.0, in bdmf_gettimeofday(). Nothing here calls it; should
 * anything start to, the build stops here instead of doing nothing.
 */
struct timeval;
extern void do_gettimeofday(struct timeval *tv)
	__attribute__((__error__("do_gettimeofday() is gone: use ktime_get_real_ts64()")));
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
#define del_timer(t)		timer_delete(t)
#define del_timer_sync(t)	timer_delete_sync(t)
#endif

#endif /* _RDP_SHIM_KOMPAT_H_ */
