# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Broadcom BCM20704 Bluetooth patch RAM for the TP-Link Archer AX6000 v1 and AX11000 v1
#
# The .hcd is TP-Link's /etc/bluetooth/firmware.hcd from the stock rootfs
# (15507 bytes, md5 4a8334c8...), which stock loads through bsa_server. The
# chip reports LMP subversion 0x220b, which btbcm's table does not know, so
# btbcm asks for brcm/BCM.<board>.hcd: the file is installed under that name.
# Vendor blob: keep it local, do not redistribute.

include $(TOPDIR)/rules.mk

PKG_NAME:=bcm20704-firmware
PKG_VERSION:=1.0
PKG_RELEASE:=2
PKG_FLAGS:=nonshared

PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

HCD_NAME:=BCM.tplink$(comma)archer-ax6000-v1.hcd

include $(INCLUDE_DIR)/package.mk

define Package/bcm20704-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=Broadcom BCM20704 Bluetooth patch RAM for AX6000v1 and AX11000v1
  DEPENDS:=@TARGET_bcm4908
endef

define Package/bcm20704-firmware/description
  Patch RAM (.hcd) for the Broadcom BCM20704 Bluetooth controller of the
  TP-Link Archer AX6000 v1, taken from the stock firmware. hci_bcm (btbcm)
  downloads it when the controller comes up.
endef

define Build/Compile
	true
endef

define Package/bcm20704-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/brcm
	$(INSTALL_DATA) ./files/$(HCD_NAME) $(1)/lib/firmware/brcm/$(HCD_NAME)
	# the Archer AX11000 v1 stock firmware ships the same file (same md5)
	$(LN) $(HCD_NAME) $(1)/lib/firmware/brcm/BCM.tplink$(comma)archer-ax11000-v1.hcd
endef

$(eval $(call BuildPackage,bcm20704-firmware))
