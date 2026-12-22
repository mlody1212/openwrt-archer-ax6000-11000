/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/*
 * Not in any GPL drop at hand; rdd_cpu.c, rdd_init.c and rdd_dhd_helper.c include it.
 *   DHD_LLCSNAP_END_OFFSET  Ethernet header (14) + LLC/SNAP (8) of the frames the
 *                           Runner hands to the dongle (rdd_cpu.c checks it is 22)
 * The others as read from the stock firmware at work, 2026-11-06:
 *   free entries of the completion ring read 0x02000000, bits 25:24 are its owner;
 *   a client leaving puts type 1 with the ring of the client in the CPU TX queue.
 */
#ifndef _DHD_DEFS_H_
#define _DHD_DEFS_H_

#define DHD_LLCSNAP_END_OFFSET	22

#define DHD_COMPLETE_OWNERSHIP_RUNNER		2
#define DHD_TX_POST_HOST_BUFFER_VALUE		1
#define DHD_MSG_TYPE_FLOW_RING_SET_DISABLED	1
/* never seen on the stock firmware, and DHD sends it only on a failed create or with fast delete: not to be used */
#define DHD_MSG_TYPE_FLOW_RING_FLUSH		0
#define DHD_MSG_TYPE_TX_POST			0x0f	/* of the legacy work items, which this driver does not use */
/* an IP and a TCP header: below that there is no TCP frame to tell apart */
#define DHD_TX_POST_PKT_AGGR_TCP_LEN_MIN	40

#endif /* _DHD_DEFS_H_ */
