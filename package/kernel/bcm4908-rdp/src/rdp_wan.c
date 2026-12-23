// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * The WAN socket to the Runner at run time (2026-11-08).
 *
 * The Runner's microcode cannot ship with the image, so the device tree has the WAN socket
 * where it works without it: on port 7 of the switch, through the SerDes, as on an image
 * without the Runner. Once the microcode is up, rdp_wan_takeover() moves it over:
 *
 *  - the switch is unbound (all its ports go away for a few seconds);
 *  - port 7 becomes the RGMII of the BCM53134 (sockets 5-8): phy-mode "rgmii-txid", a
 *    fixed 1000/full link, no PHY, label "sw";
 *  - the PHY of the WAN socket goes to the Runner's node (phy-handle, phy-mode "sgmii");
 *  - the switch is bound again. bcm_sf2 then puts port 7 on the RGMII and the Runner on the
 *    SerDes (patch 795), and rdp_net_init() finds the PHY and names its interface "wan".
 *
 * The interface is "wan" before and after, so the network configuration does not change;
 * "sw" appears in the bridge. Nothing is done when the device tree has the WAN on the
 * Runner already (an image with patch 792). The change is undone when the driver goes away,
 * after its interface: the action is registered before rdp_net_init() allocates it.
 */
#include <linux/device.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>

#include "rdp_drv.h"

static struct of_changeset rdp_wan_ocs;
static struct platform_device *rdp_wan_sw;	/* the switch, while the change is applied */

static struct device_node *rdp_wan_port7(struct device_node *sw)
{
	struct device_node *ports, *port;
	u32 reg;

	ports = of_get_child_by_name(sw, "ports");
	if (!ports)
		return NULL;
	for_each_available_child_of_node(ports, port)
		if (!of_property_read_u32(port, "reg", &reg) && reg == 7)
			break;
	of_node_put(ports);
	return port;
}

static int rdp_wan_build(struct device_node *rnr, struct device_node *port, struct device_node *phy)
{
	struct of_changeset *ocs = &rdp_wan_ocs;
	struct device_node *fl;
	int err;

	err = of_changeset_update_prop_string(ocs, port, "phy-mode", "rgmii-txid");
	if (!err)
		err = of_changeset_update_prop_string(ocs, port, "label", "sw");
	if (!err)
		err = of_changeset_remove_property(ocs, port, of_find_property(port, "phy-handle", NULL));
	if (!err) {
		fl = of_changeset_create_node(ocs, port, "fixed-link");
		err = fl ? of_changeset_add_prop_u32(ocs, fl, "speed", 1000) : -ENOMEM;
		if (!err)
			err = of_changeset_add_prop_bool(ocs, fl, "full-duplex");
		of_node_put(fl);
	}
	if (!err)
		err = of_changeset_add_prop_u32(ocs, rnr, "phy-handle", phy->phandle);
	if (!err)
		err = of_property_present(rnr, "phy-mode") ?
		      of_changeset_update_prop_string(ocs, rnr, "phy-mode", "sgmii") :
		      of_changeset_add_prop_string(ocs, rnr, "phy-mode", "sgmii");
	return err;
}

/* the switch back to the device tree it was probed with */
static void rdp_wan_back(void *unused)
{
	struct platform_device *sw = rdp_wan_sw;

	if (!sw)
		return;
	device_release_driver(&sw->dev);
	if (of_changeset_revert(&rdp_wan_ocs))
		dev_err(&sw->dev, "the WAN socket's device tree could not be put back\n");
	else
		of_changeset_destroy(&rdp_wan_ocs);
	if (device_attach(&sw->dev) <= 0)
		dev_err(&sw->dev, "the switch did not come back\n");
	put_device(&sw->dev);
	rdp_wan_sw = NULL;
}

/* the CPU rings or the interface did not come up: the WAN works on the switch as it does without the Runner */
void rdp_wan_return(struct device *dev)
{
	if (!rdp_wan_sw)
		return;
	devm_release_action(dev, rdp_wan_back, NULL);
	dev_info(dev, "the WAN socket is back on the switch\n");
}

int rdp_wan_takeover(struct device *dev)
{
	struct device_node *rnr = dev->of_node, *sw_np, *port = NULL, *phy = NULL;
	struct platform_device *sw = NULL;
	int err, ret;

	if (of_property_present(rnr, "phy-handle"))
		return 0;

	sw_np = of_find_compatible_node(NULL, NULL, "brcm,bcm4908-switch");
	if (sw_np) {
		port = rdp_wan_port7(sw_np);
		sw = of_find_device_by_node(sw_np);
		of_node_put(sw_np);
	}
	if (port)
		phy = of_parse_phandle(port, "phy-handle", 0);
	if (!sw || !port || !phy) {
		dev_err(dev, "no WAN socket on port 7 of the switch to take over\n");
		err = -ENODEV;
		goto out;
	}

	of_changeset_init(&rdp_wan_ocs);
	err = rdp_wan_build(rnr, port, phy);
	if (err) {
		of_changeset_destroy(&rdp_wan_ocs);
		goto out;
	}

	device_release_driver(&sw->dev);
	err = of_changeset_apply(&rdp_wan_ocs);
	if (err)
		of_changeset_destroy(&rdp_wan_ocs);
	ret = device_attach(&sw->dev);
	if (err) {
		dev_err(dev, "the WAN socket's device tree could not be changed: %d\n", err);
		goto out;
	}
	if (ret <= 0) {
		/* the switch as it was rather than no switch at all */
		dev_err(dev, "the switch did not come back after the change (%d): back to the WAN on it\n", ret);
		device_release_driver(&sw->dev);
		if (!of_changeset_revert(&rdp_wan_ocs))
			of_changeset_destroy(&rdp_wan_ocs);
		if (device_attach(&sw->dev) <= 0)
			dev_err(dev, "the switch did not come back on the old device tree either\n");
		err = -EIO;
		goto out;
	}

	rdp_wan_sw = sw;
	sw = NULL;
	dev_info(dev, "the WAN socket goes to the Runner, port 7 of the switch to sockets 5-8\n");
	err = devm_add_action_or_reset(dev, rdp_wan_back, NULL);
out:
	of_node_put(phy);
	of_node_put(port);
	if (sw)
		put_device(&sw->dev);
	return err;
}
