# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-or-later
#
# BCM54991E "Blackfin" 2.5G PHY firmware package
# B0: Blackfin 2.3.3 (Broadcom SDK 5.04L04, TP-Link Archer BE900 v2 GPL); A0: 0.2.4 (GPL SDK 5.02L.05)
# Used by the bcm5499x phylib driver on TP-Link Archer AX6000 v1

include $(TOPDIR)/rules.mk

PKG_NAME:=bcm5499x-firmware
PKG_VERSION:=2.3.3
PKG_RELEASE:=1
PKG_FLAGS:=nonshared

PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/bcm5499x-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=Broadcom BCM54991E (BCM5499x) 2.5G PHY firmware
  DEPENDS:=@TARGET_bcm4908
endef

define Package/bcm5499x-firmware/description
  Firmware blobs for the Broadcom BCM54991E (codename "Blackfin")
  2.5G-BaseT Clause-45 WAN PHY.

  Used on TP-Link Archer AX6000 v1 (BCM4908 platform).
  Loaded by the bcm5499x kernel driver via request_firmware().

  bcm5499x-b0.bin: Blackfin B0 firmware 2.3.3 from the Broadcom SDK 5.04L04
  in the TP-Link Archer BE900 v2 GPL release (blackfin_b0_firmware.bin),
  converted to big-endian 32-bit words, the order the driver streams.
  bcm5499x-a0.bin: Blackfin A0 firmware 0.2.4 from the GPL SDK
  (bcm963xx_5.02L.05HNDrc12_consumer_release).
  The PHY reports the running version in MMD 0x1E register 0x400F.
endef

define Build/Compile
	true
endef

define Package/bcm5499x-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware
	$(INSTALL_DATA) $(CURDIR)/files/bcm5499x-b0.bin $(1)/lib/firmware/
	$(INSTALL_DATA) $(CURDIR)/files/bcm5499x-a0.bin $(1)/lib/firmware/
endef

$(eval $(call BuildPackage,bcm5499x-firmware))
