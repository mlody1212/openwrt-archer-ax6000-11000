# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# Optional cake on the LAN ports: no drops in the switch for the price of CPU time.

include $(TOPDIR)/rules.mk

PKG_NAME:=ax6000-lan-cake
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/ax6000-lan-cake
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Optional cake on the LAN ports
  DEPENDS:=+sqm-scripts +kmod-sched-cake
  PKGARCH:=all
endef

define Package/ax6000-lan-cake/description
  The switch drops about 1 % of the frames the router sends to a LAN port at
  full speed (its CPU port is faster than the LAN ports and has no flow
  control); TCP resends them and the speed does not suffer. `ax6000-lan-cake on`
  shapes every LAN port with cake (an SQM queue, towards the device only) at
  98.5 % of its link speed, which moves the queue into Linux: no drops, about
  2 % less speed and about 0.9 of a CPU core per port at 1 Gb/s. Off by default.
endef

define Build/Compile
endef

define Package/ax6000-lan-cake/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) ./files/ax6000-lan-cake $(1)/usr/sbin/ax6000-lan-cake
endef

$(eval $(call BuildPackage,ax6000-lan-cake))
