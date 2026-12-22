/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* Broadcom kernel skb extensions (mark/priority helpers); not in mainline.
 * rdp_cpu_ring_inline.h includes it for the WLAN forwarding path, not built. */
/* the Broadcom kernel's skbuff.h brings nbuff.h along; rdp_cpu_ring_inline.h relies on it */
#include <linux/nbuff.h>
