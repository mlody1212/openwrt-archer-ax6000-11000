# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# The driver of the BCM4908's Runner (RDP): this port's code (src/rdp_*.c,
# src/shim/) and Broadcom's GPL rdd/rdp_subsystem code. None of
# Broadcom's files is in this repository: prepare-gpl.sh takes them (gpl-files.txt)
# and the headers from TP-Link's GPL code of the Archer AX6000 v1 of 2026-11
# (GPL_AX6000v1.tar.gz) and applies gpl-patches/. RDP_GPL names its
# bcm490x/bcm963xx_router directory, by default under ax6000/gpl/ of this tree
# (README.md of this directory says what to unpack there).
#
# This is free software, licensed under the GNU General Public License v2.
#

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=bcm4908-rdp
PKG_RELEASE:=7
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

RDP_GPL ?= $(TOPDIR)/ax6000/gpl/bcm490x/bcm963xx_router

include $(INCLUDE_DIR)/package.mk

define KernelPackage/bcm4908-rdp
  SUBMENU:=Network Devices
  TITLE:=BCM4908 Runner (RDP) datapath
  DEPENDS:=@TARGET_bcm4908 +kmod-nf-flow
  FILES:=$(PKG_BUILD_DIR)/bcm4908-rdp.ko
endef

# Loaded at boot with the datapath on. AutoLoad has no module arguments, kmodloader's
# file format does. Without the microcode the module loads and leaves the Runner off.
# /etc/init.d/bcm4908-rdp rewrites the line from /etc/config/bcm4908-rdp.
define KernelPackage/bcm4908-rdp/install
	$(INSTALL_DIR) $(1)/etc/modules.d $(1)/etc/hotplug.d/net
	echo "bcm4908-rdp start=1 rx=1 watchdog=1 lan=1 wan=1" > $(1)/etc/modules.d/50-bcm4908-rdp
	$(INSTALL_DATA) ./files/99-rnr0 $(1)/etc/hotplug.d/net/99-rnr0
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/99-bcm4908-rdp-offload $(1)/etc/uci-defaults/99-bcm4908-rdp-offload
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d
	$(INSTALL_CONF) ./files/bcm4908-rdp.config $(1)/etc/config/bcm4908-rdp
	$(INSTALL_BIN) ./files/bcm4908-rdp.init $(1)/etc/init.d/bcm4908-rdp
endef

define KernelPackage/bcm4908-rdp/conffiles
/etc/config/bcm4908-rdp
endef

define KernelPackage/bcm4908-rdp/description
  Brings the Runner (RDP) of the BCM4908 up as the stock firmware does, with
  Broadcom's GPL rdd/rdp_subsystem code: FPM pools, data_path_init(), the
  microcode and prediction tables from /lib/firmware/rdp/, made from TP-Link's
  GPL code by ax6000/scripts/runner-microcode.py (they are never in an image).
  start=1 brings the datapath up; with rx=1 also the CPU
  RX rings, the crossbar UniMAC (EMAC 3), the WAN TM and the interface rnr0
  (sockets 5-8 through the BCM53134 with the crossbar of patch 704). Needs the
  device tree node (patches 790 and 796) and the FPM power domain (patch 779).
endef

include $(INCLUDE_DIR)/kernel-defaults.mk

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
	./prepare-gpl.sh "$(RDP_GPL)" "$(CURDIR)" "$(PKG_BUILD_DIR)"
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" RDP_GPL="$(RDP_GPL)" modules
endef

$(eval $(call KernelPackage,bcm4908-rdp))
