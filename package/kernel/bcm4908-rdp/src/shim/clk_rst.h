/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/*
 * The one function of Broadcom's clk_rst.h (PMC) that unimac_drv_impl1.c uses: the Runner
 * clock in MHz, for the EEE reference count. It is the clock the driver read from CFE's set-up
 * (rdp_main.c).
 */
#ifndef _RDP_SHIM_CLK_RST_H_
#define _RDP_SHIM_CLK_RST_H_

unsigned long get_rdp_freq(unsigned int *rdp_freq);

#endif
