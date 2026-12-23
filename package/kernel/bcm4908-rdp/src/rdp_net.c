// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * BCM4908 Runner: rnr0, a network interface on the Runner's crossbar UniMAC
 * (EMAC 3). With the crossbar of patch 704 that is the RGMII of the BCM53134, so rnr0
 * carries sockets 5-8 while the WAN stays on the SF2.
 *
 * Receive: every reason goes to CPU RX queue 3 (rdp_rx.c), whose ring raises sub-interrupt 3
 * of the Runner's interrupt 0 (INT_CTRL/INT_MASK: int0 = 8 sub-interrupts = CPU RX queues
 * 0-7, int1 = the WLAN rings 8-11), the first interrupt of the DT node. The handler masks
 * it and schedules NAPI; the poll copies the frames out and hands the buffers back.
 * Transmit: rdd_cpu_tx() through rdp_tx_skb(); the Runner hands the sk_buffs back through
 * the free index FIFO, taken in the poll and by rdp_tx.c's work item.
 *
 * The link is the BCM53134's IMP, forced to 1000/full: always up once open.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/ethtool.h>
#include <linux/interrupt.h>
#include <linux/of.h>
#include <linux/of_mdio.h>
#include <linux/phy.h>
#include <linux/rtnetlink.h>
#include "rdd.h"
#include "rdp_drv.h"

#define RDP_NET_INT	0		/* Runner interrupt 0 ... */
#define RDP_NET_SUB	RDP_RX_MAIN	/* ... sub-interrupt = CPU RX queue */

struct rdp_net {
	struct net_device *ndev;
	struct device *dev;
	struct napi_struct napi;
	int irq;
	int speed, duplex, link;
	bool rx_pause, tx_pause;	/* as the EMAC has them */
	struct ethtool_pauseparam pause;	/* as asked for with ethtool -A */
	bool napi_on, quiesced;
	u64 tx_frames;		/* handed to the Runner, for the watchdog */
};

static struct rdp_net *rdp_net_self;

u64 rdp_net_tx_frames(void)
{
	struct rdp_net *n = rdp_net_self;

	return n ? READ_ONCE(n->tx_frames) : 0;
}

static irqreturn_t rdp_net_irq(int irq, void *data)
{
	struct rdp_net *n = data;
	uint8_t vec = 0;

	rdd_interrupt_vector_get(RDP_NET_INT, &vec);
	if (!(vec & BIT(RDP_NET_SUB)))
		return IRQ_NONE;
	rdd_interrupt_mask(RDP_NET_INT, RDP_NET_SUB);
	napi_schedule(&n->napi);
	return IRQ_HANDLED;
}

static int rdp_net_poll(struct napi_struct *napi, int budget)
{
	struct rdp_net *n = container_of(napi, struct rdp_net, napi);
	int done;

	rdp_tx_reclaim_now();
	done = rdp_rx_poll(n->ndev, napi, budget);
	if (done < budget && napi_complete_done(napi, done)) {
		/* clear first, then look again: a frame landing in between raises it anew */
		rdd_interrupt_clear(RDP_NET_INT, RDP_NET_SUB);
		rdd_interrupt_unmask(RDP_NET_INT, RDP_NET_SUB);
		if (rdp_rx_pending() && napi_schedule_prep(napi)) {
			rdd_interrupt_mask(RDP_NET_INT, RDP_NET_SUB);
			__napi_schedule(napi);
		}
	}
	return done;
}

/* the ring is shared with the LAN: it runs while the WAN or the LAN needs it */
static void rdp_net_napi(struct rdp_net *n, bool on)
{
	/* during a reset of the block, or after one that failed, its registers are not there */
	if (on == n->napi_on || n->quiesced)
		return;
	n->napi_on = on;
	if (on) {
		rdp_rx_net_attach(true);
		napi_enable(&n->napi);
		rdd_interrupt_clear(RDP_NET_INT, RDP_NET_SUB);
		rdd_interrupt_unmask(RDP_NET_INT, RDP_NET_SUB);
		/* frames that came while it was down */
		napi_schedule(&n->napi);
	} else {
		rdd_interrupt_mask(RDP_NET_INT, RDP_NET_SUB);
		napi_disable(&n->napi);
		rdp_rx_net_attach(false);
	}
}

void rdp_net_lan_needs_ring(bool on)
{
	struct rdp_net *n = rdp_net_self;

	if (!n)
		return;
	rtnl_lock();
	rdp_net_napi(n, on || netif_running(n->ndev));
	rtnl_unlock();
}

static int rdp_net_open(struct net_device *ndev)
{
	struct rdp_net *n = netdev_priv(ndev);

	rdp_net_napi(n, true);
	if (ndev->phydev)
		phy_start(ndev->phydev);
	else if (!n->quiesced)
		netif_carrier_on(ndev);
	/* down after a restart that failed: refused now, nobody would open it again later. rdp_net_resume() does the rest */
	if (n->quiesced)
		netif_stop_queue(ndev);
	else
		netif_start_queue(ndev);
	return 0;
}

static int rdp_net_stop(struct net_device *ndev)
{
	struct rdp_net *n = netdev_priv(ndev);

	netif_stop_queue(ndev);
	if (ndev->phydev)
		phy_stop(ndev->phydev);
	else
		netif_carrier_off(ndev);
	if (!READ_ONCE(rdp_lan_conduit))
		rdp_net_napi(n, false);
	return 0;
}

static netdev_tx_t rdp_net_xmit(struct sk_buff *skb, struct net_device *ndev)
{
	struct rdp_net *n = netdev_priv(ndev);
	unsigned int len;
	int err;

	/* the UniMAC does not pad (pad_en 0) and the Runner reads one linear buffer */
	if (skb_put_padto(skb, ETH_ZLEN)) {
		ndev->stats.tx_dropped++;
		return NETDEV_TX_OK;
	}
	if (skb_linearize(skb)) {
		ndev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}
	len = skb->len;
	/* completions come late: do not let the socket's send buffer wait for them */
	skb_orphan(skb);
	err = rdp_tx_skb(n->dev, skb);
	if (err) {
		/* a full CPU TX queue or no free index: dropped, as a full ring would */
		ndev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}
	WRITE_ONCE(n->tx_frames, n->tx_frames + 1);
	ndev->stats.tx_packets++;
	ndev->stats.tx_bytes += len;
	return NETDEV_TX_OK;
}

static void rdp_net_get_stats64(struct net_device *ndev, struct rtnl_link_stats64 *s)
{
	netdev_stats_to_stats64(s, &ndev->stats);
	rdp_emac_stats_get(s);
}

static const struct net_device_ops rdp_net_ops = {
	.ndo_open = rdp_net_open,
	.ndo_stop = rdp_net_stop,
	.ndo_start_xmit = rdp_net_xmit,
	.ndo_set_mac_address = eth_mac_addr,
	.ndo_setup_tc = rdp_flow_setup_tc,
	.ndo_eth_ioctl = phy_do_ioctl_running,
	.ndo_get_stats64 = rdp_net_get_stats64,
	.ndo_validate_addr = eth_validate_addr,
};

/* under RTNL, around a reset of the Runner: rnr0 keeps its name, addresses and bridge */
void rdp_net_quiesce(void)
{
	struct rdp_net *n = rdp_net_self;

	/* a restart that failed leaves it like this: a second napi_disable() would wait for good, with the RTNL held */
	if (!n || n->quiesced)
		return;
	/* also when it is closed: opened with the block off it must wait */
	n->quiesced = true;
	if (!n->napi_on)
		return;
	netif_tx_disable(n->ndev);
	if (!n->ndev->phydev)
		netif_carrier_off(n->ndev);
	rdd_interrupt_mask(RDP_NET_INT, RDP_NET_SUB);
	napi_disable(&n->napi);
}

void rdp_net_resume(void)
{
	struct rdp_net *n = rdp_net_self;

	if (!n || !n->quiesced)
		return;
	n->quiesced = false;
	if (n->napi_on) {
		napi_enable(&n->napi);
		rdd_interrupt_clear(RDP_NET_INT, RDP_NET_SUB);
		rdd_interrupt_unmask(RDP_NET_INT, RDP_NET_SUB);
		napi_schedule(&n->napi);
	} else if (netif_running(n->ndev)) {
		/* opened after a restart that failed */
		rdp_net_napi(n, true);
	}
	if (netif_running(n->ndev)) {
		if (!n->ndev->phydev)
			netif_carrier_on(n->ndev);
		netif_wake_queue(n->ndev);
	} else if (!READ_ONCE(rdp_lan_conduit)) {
		/* closed after a restart that failed */
		rdp_net_napi(n, false);
	}
}

/* the PHY of the WAN socket behind the SerDes, when the device tree names one */
static void rdp_net_adjust_link(struct net_device *ndev)
{
	struct rdp_net *n = netdev_priv(ndev);
	struct phy_device *phy = ndev->phydev;
	bool full = phy->duplex == DUPLEX_FULL;
	bool rx = full && n->pause.rx_pause, tx = full && n->pause.tx_pause;

	/* what the two ends agreed on; with that off, what was asked for */
	if (n->pause.autoneg)
		phy_get_pause(phy, &tx, &rx);
	if (phy->link == n->link && phy->speed == n->speed && phy->duplex == n->duplex && rx == n->rx_pause &&
	    tx == n->tx_pause)
		return;
	n->link = phy->link;
	n->speed = phy->speed;
	n->duplex = phy->duplex;
	n->rx_pause = rx;
	n->tx_pause = tx;
	if (phy->link)
		rdp_emac_link(phy->speed, full, rx, tx);
	phy_print_status(phy);
}

static void rdp_net_get_pauseparam(struct net_device *ndev, struct ethtool_pauseparam *pause)
{
	struct rdp_net *n = netdev_priv(ndev);

	pause->autoneg = n->pause.autoneg;
	pause->rx_pause = n->pause.rx_pause;
	pause->tx_pause = n->pause.tx_pause;
}

static int rdp_net_set_pauseparam(struct net_device *ndev, struct ethtool_pauseparam *pause)
{
	struct rdp_net *n = netdev_priv(ndev);
	struct phy_device *phy = ndev->phydev;

	if (!phy_validate_pause(phy, pause))
		return -EINVAL;
	/* the PHY's state machine reads them */
	mutex_lock(&phy->lock);
	n->pause = *pause;
	mutex_unlock(&phy->lock);
	/* negotiates again if that changes what is offered to the other end */
	phy_set_asym_pause(phy, pause->rx_pause, pause->tx_pause);
	mutex_lock(&phy->lock);
	if (phy->link)
		rdp_net_adjust_link(ndev);
	mutex_unlock(&phy->lock);
	return 0;
}

static const struct ethtool_ops rdp_net_ethtool_ops = {
	.get_link		= ethtool_op_get_link,
	.get_link_ksettings	= phy_ethtool_get_link_ksettings,
	.set_link_ksettings	= phy_ethtool_set_link_ksettings,
	.nway_reset		= phy_ethtool_nway_reset,
	.get_pauseparam		= rdp_net_get_pauseparam,
	.set_pauseparam		= rdp_net_set_pauseparam,
};

struct net_device *rdp_net_wan(void)
{
	struct rdp_net *n = rdp_net_self;

	return n && n->ndev->phydev ? n->ndev : NULL;
}

static void rdp_net_phy_off(void *data)
{
	phy_disconnect(data);
}

int rdp_net_init(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *phy_np;
	struct net_device *ndev;
	struct rdp_net *n;
	int err;

	ndev = devm_alloc_etherdev(dev, sizeof(*n));
	if (!ndev)
		return -ENOMEM;
	SET_NETDEV_DEV(ndev, dev);
	phy_np = of_parse_phandle(dev->of_node, "phy-handle", 0);
	strscpy(ndev->name, phy_np ? "wan" : "rnr%d", sizeof(ndev->name));
	ndev->netdev_ops = &rdp_net_ops;
	if (phy_np)
		ndev->ethtool_ops = &rdp_net_ethtool_ops;
	ndev->max_mtu = ETH_DATA_LEN;
	eth_hw_addr_random(ndev);
	/* nothing in the hardware filters on it: /etc/hotplug.d/net sets the board's address */
	ndev->priv_flags |= IFF_LIVE_ADDR_CHANGE;
	if (phy_np) {
		ndev->hw_features |= NETIF_F_HW_TC;
		ndev->features |= NETIF_F_HW_TC;
	}

	n = netdev_priv(ndev);
	n->ndev = ndev;
	n->dev = dev;
	n->irq = platform_get_irq(pdev, RDP_NET_INT);
	if (n->irq < 0)
		return n->irq;
	netif_napi_add(ndev, &n->napi, rdp_net_poll);

	/* masked until open */
	rdd_interrupt_mask(RDP_NET_INT, RDP_NET_SUB);
	err = devm_request_irq(dev, n->irq, rdp_net_irq, 0, "bcm4908-rdp rx", n);
	if (err)
		return err;

	if (phy_np) {
		/* the SerDes and the firmware of the PHY come up in its config_init */
		struct phy_device *phy = of_phy_connect(ndev, phy_np, rdp_net_adjust_link, 0,
							PHY_INTERFACE_MODE_SGMII);

		of_node_put(phy_np);
		if (!phy) {
			dev_err(dev, "no PHY for the WAN socket\n");
			return -EPROBE_DEFER;
		}
		err = devm_add_action_or_reset(dev, rdp_net_phy_off, phy);
		if (err)
			return err;
		/* the EMAC and the SerDes end here, the PHY itself could go on */
		phy_set_max_speed(phy, SPEED_2500);
		/* no pause until ethtool -A asks for it: nothing of it is offered to the other end */
		n->pause.autoneg = AUTONEG_ENABLE;
	}

#ifdef RDP_TEST
	if (rdp_test_fail[2] > 0)
		return -EIO;
#endif
	err = devm_register_netdev(dev, ndev);
	if (err)
		return err;
	rdp_net_self = n;
	netdev_info(ndev, "Runner EMAC %d, CPU RX queue %d on IRQ %d\n", RDP_EMAC, RDP_NET_SUB,
		    n->irq);
	return 0;
}
