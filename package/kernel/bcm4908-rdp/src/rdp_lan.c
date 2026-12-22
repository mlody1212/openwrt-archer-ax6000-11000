// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner: the LAN side, the CPU port of the SF2 on EMAC 0 with the Broadcom tag, as on the
 * stock firmware.
 *
 * Bit 16 of the switch's control register (P8_RDP_SEL) decides who sends to the switch; frames for the
 * CPU reach EMAC 0 and bcm4908_enet alike. DSA keeps eth0 of bcm4908_enet as its conduit: its transmit
 * is replaced, its receive channel stops, and the frames of EMAC 0 enter the stack on eth0. Going back
 * takes the same steps in reverse, so a Runner that cannot recover leaves the LAN on bcm4908_enet.
 */
#include <linux/delay.h>
#include <linux/etherdevice.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/rtnetlink.h>
#include <linux/skbuff.h>
#include <net/net_namespace.h>
#include <net/pkt_sched.h>
#include "rdd.h"
#include "rdd_tm.h"
#include "rdp_drv_bbh.h"
#include "unimac_drv.h"
#include "rdp_drv.h"

#define RDP_SF2_CTRL		0x800c0000
#define RDP_SF2_P8_RDP_SEL	BIT(16)
#define RDP_ENET_RX_CFG		0x80002a00	/* ENET_DMA_CH0_CFG: enable, int stat, int mask */
#define RDP_ENET_RX_INTS	0x7		/* ENET_DMA_INT_DEFAULTS of bcm4908_enet.c */
#define RDP_LAN_QUEUE		256		/* frames per logical EMAC, the Runner's own limit is its FIFO */

struct net_device *rdp_lan_conduit;

static struct net_device *rdp_lan_dev;
static const struct net_device_ops *rdp_lan_saved_ops;
static struct net_device_ops rdp_lan_ops;
static u64 rdp_lan_tx, rdp_lan_tx_err, rdp_lan_tx_bad;

u64 rdp_lan_tx_frames(void)
{
	return READ_ONCE(rdp_lan_tx);
}

/*
 * As the tables of the stock firmware have it: per port of the switch the bridge port of the Runner (7
 * is the cascade to the BCM53134, 0x0a nothing), the lookup ports the same numbers, the MTU, layer 2+3
 * flows. Without its address in the table of rdd_fw_mac_da_filter_table_set() no frame finds its flow.
 */
static const u8 rdp_lan_bridge_port[] = { 2, 3, 4, 5, 0x0a, 0x0a, 0, 6, 0x0a };

u8 rdp_lan_lookup(unsigned int sf2_port)
{
	return sf2_port < ARRAY_SIZE(rdp_lan_bridge_port) ? rdp_lan_bridge_port[sf2_port] : 0x0a;
}

int rdp_lan_tables(void)
{
	static const u8 lookup[] = { 1, 2, 3, 4, 5, 6, 0x0a, 0x0b, 0x0d };
	RDD_FC_GLOBAL_CFG_ENTRY_DTS global = {};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rdp_lan_bridge_port); i++)
		if (rdp_lan_bridge_port[i] && rdd_broadcom_switch_ports_mapping_table_config(rdp_lan_bridge_port[i], i))
			return -EIO;
	for (i = 0; i < ARRAY_SIZE(lookup); i++)
		if (rdd_lookup_ports_mapping_table_init(lookup[i], lookup[i]))
			return -EIO;
	if (rdd_mtu_config(1536))
		return -EIO;
	rdd_fc_global_cfg_get(&global);
	global.fc_accel_mode = 1;
	return rdd_fc_global_cfg_set(&global) ? -EIO : 0;
}

/* towards the switch the stock runs 2.5G, with bit 5 of its control register (as we do) */
void rdp_lan_emac(bool rx)
{
	rdpa_emac_cfg_t cfg = {};

	rdp_emac0_up = true;
	mac_hwapi_init_emac(0);
	mac_hwapi_set_external_conf(0, 0);
	mac_hwapi_set_unimac_cfg(0, 1);
	mac_hwapi_get_configuration(0, &cfg);
	cfg.rate = rdpa_emac_rate_2_5g;
	cfg.full_duplex = 1;
	mac_hwapi_set_configuration(0, &cfg);
	mac_hwapi_set_rxtx_enable(0, rx, 1);
}

/* the tag decides the socket: the logical EMACs above 3 take frames from the CPU and never send them */
static int rdp_lan_queues(void)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		if (rdd_eth_tx_queue_config(BL_LILAC_RDD_EMAC_ID_0 + i, BL_LILAC_RDD_QUEUE_0, RDP_LAN_QUEUE,
					    rdd_queue_profile_disabled, 0) != BL_LILAC_RDD_OK)
			return -EIO;
	return 0;
}

static netdev_tx_t rdp_lan_xmit(struct sk_buff *skb, struct net_device *dev)
{
	unsigned int port, len;
	u8 *d;

	/* the tag of tag_brcm.c behind the source address: opcode 1, the port as a mask in its last byte */
	if (skb_linearize(skb) || skb->len < ETH_ALEN * 2 + 4 + 2)
		goto bad;
	d = skb->data;
	if (!d[12 + 3] || (d[12] >> 5) != 1)
		goto bad;
	port = __ffs(d[12 + 3]);
	/* from the CPU the Runner sends the frame as it is: the tag stays */
	if (skb_put_padto(skb, ETH_ZLEN + 4)) {
		dev->stats.tx_dropped++;
		return NETDEV_TX_OK;
	}
	len = skb->len;
	skb_orphan(skb);
	if (rdp_tx_skb_lan(rdp_rx_dev_get(), skb, port > 3 ? 3 : port)) {
		rdp_lan_tx_err++;
		dev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}
	WRITE_ONCE(rdp_lan_tx, rdp_lan_tx + 1);
	dev->stats.tx_packets++;
	dev->stats.tx_bytes += len;
	return NETDEV_TX_OK;
bad:
	rdp_lan_tx_bad++;
	dev->stats.tx_dropped++;
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
}

static void rdp_lan_enet_rx(bool on)
{
	void __iomem *r = ioremap(RDP_ENET_RX_CFG, 0x10);
	unsigned int i;

	if (!r)
		return;
	if (on) {
		writel(RDP_ENET_RX_INTS, r + 8);
		writel(readl(r) | 1, r);
	}
	/* a poll of its NAPI that is under way turns both on again at its end; no interrupt, no other poll */
	for (i = 0; !on && i < 10; i++) {
		writel(0, r + 8);
		writel(readl(r) & ~1U, r);
		msleep(20);
		if (!readl(r + 8) && !(readl(r) & 1))
			break;
	}
	iounmap(r);
}

/* opening eth0 starts its receive channel again */
static int rdp_lan_netdev_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct net_device *dev = netdev_notifier_info_to_dev(ptr);

	if (event == NETDEV_UP && dev == rdp_lan_dev)
		rdp_lan_enet_rx(false);
	return NOTIFY_DONE;
}

static struct notifier_block rdp_lan_nb = {
	.notifier_call = rdp_lan_netdev_event,
};

static void rdp_lan_sf2_sel(bool on)
{
	void __iomem *r = ioremap(RDP_SF2_CTRL, 4);
	u32 v;

	if (!r)
		return;
	v = readl(r);
	v = on ? v | RDP_SF2_P8_RDP_SEL : v & ~RDP_SF2_P8_RDP_SEL;
	writel(v, r);
	pr_info("bcm4908-rdp: the switch's CPU port on %s (0x%08x)\n", on ? "the Runner" : "bcm4908_enet", readl(r));
	iounmap(r);
}

int rdp_lan_cutover(void)
{
	struct net_device *dev;
	int err;

	if (rdp_lan_dev)
		return -EBUSY;
	err = rdp_lan_tables();
	if (!err)
		err = rdp_lan_queues();
	if (!err)
		err = rdp_flow_init();
	if (err)
		return err;
	dev = dev_get_by_name(&init_net, "eth0");
	if (!dev) {
		rdp_flow_exit();
		return -ENODEV;
	}
	rdp_lan_emac(true);
	rdp_lan_ops = *dev->netdev_ops;
	rdp_lan_ops.ndo_start_xmit = rdp_lan_xmit;
	rdp_lan_ops.ndo_setup_tc = rdp_flow_setup_tc;
	rdp_lan_saved_ops = dev->netdev_ops;
	rdp_lan_dev = dev;
	register_netdevice_notifier(&rdp_lan_nb);
	if (netif_running(dev))
		rdp_lan_enet_rx(false);
	WRITE_ONCE(rdp_lan_conduit, dev);
	rdp_net_lan_needs_ring(true);
	WRITE_ONCE(dev->netdev_ops, &rdp_lan_ops);
	rdp_lan_sf2_sel(true);
	rdp_flow_restart();
	return 0;
}

/* the block goes off: nothing may reach it, and bit 16 without a Runner wrecks the CPU port */
void rdp_lan_quiesce(void)
{
	if (!rdp_lan_dev)
		return;
	netif_tx_disable(rdp_lan_dev);
	rdp_lan_sf2_sel(false);
}

/* it is back: the tables, the queues and the MAC again, the rest stayed */
int rdp_lan_restart(void)
{
	int err;

	if (!rdp_lan_dev)
		return 0;
	err = rdp_lan_tables();
	if (!err)
		err = rdp_lan_queues();
	if (err)
		return err;
	rdp_lan_emac(true);
	rdp_lan_sf2_sel(true);
	netif_wake_queue(rdp_lan_dev);
	return 0;
}

void rdp_lan_back(void)
{
	struct net_device *dev = rdp_lan_dev;

	if (!dev)
		return;
	rdp_flow_exit();
	rdp_flow_quiesce();
	rdp_lan_sf2_sel(false);
	/* EMAC 0 sees what the switch sends to the CPU's port anyway: no flows from there */
	if (!rdp_hw_lock()) {
		rdp_lan_emac(false);
		rdp_hw_unlock();
	}
	WRITE_ONCE(rdp_lan_conduit, NULL);
	WRITE_ONCE(dev->netdev_ops, rdp_lan_saved_ops);
	unregister_netdevice_notifier(&rdp_lan_nb);
	/* closed it has no buffers to receive into, and opening it turns the channel on */
	rtnl_lock();
	if (netif_running(dev))
		rdp_lan_enet_rx(true);
	rtnl_unlock();
	rdp_net_lan_needs_ring(false);
	synchronize_net();
	netif_wake_queue(dev);
	rdp_lan_dev = NULL;
	dev_put(dev);
}

void rdp_lan_show(struct seq_file *s)
{
	seq_printf(s, "lan_conduit=%d\nlan_tx=%llu\nlan_tx_err=%llu\nlan_tx_bad=%llu\n", rdp_lan_dev != NULL, rdp_lan_tx,
		   rdp_lan_tx_err, rdp_lan_tx_bad);
	rdp_flow_show(s);
}
