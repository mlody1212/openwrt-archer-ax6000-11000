# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# brcm-iovar: read and set Broadcom FullMAC firmware iovars through brcmfmac
# (task #123, tool; since task #131 also used by ax6000-rrm for 802.11k).

include $(TOPDIR)/rules.mk

PKG_NAME:=brcm-iovar
PKG_VERSION:=1.1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/brcm-iovar
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Get and set Broadcom FullMAC firmware iovars through brcmfmac
endef

define Package/brcm-iovar/description
  Talks to a Broadcom FullMAC WiFi firmware through the nl80211 vendor
  command of brcmfmac (OUI 00:10:18, "dcmd"): any iovar or ioctl, read or
  set, without rebuilding the driver and without libnl. On the Archer AX6000
  ax6000-rrm keeps the firmware's 802.11k neighbor lists with it.
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-Wall -o $(PKG_BUILD_DIR)/brcm-iovar $(PKG_BUILD_DIR)/brcm-iovar.c
endef

define Package/brcm-iovar/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/brcm-iovar $(1)/usr/sbin/
endef

$(eval $(call BuildPackage,brcm-iovar))
