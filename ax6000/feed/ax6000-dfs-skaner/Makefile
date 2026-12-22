# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# 5 GHz channel analysis around radar detections: what the neighbouring networks
# did in the 100 minutes before and the hour after our router left a DFS channel.

include $(TOPDIR)/rules.mk

PKG_NAME:=ax6000-dfs-skaner
PKG_VERSION:=1.3.1
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/ax6000-dfs-skaner
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=5 GHz channel analysis around radar detections
  DEPENDS:=+iw
  PKGARCH:=all
endef

define Package/ax6000-dfs-skaner/description
  Scans the 5 GHz band every half hour with the router's own access point (each
  scan takes it off its channel for about 2 s) and keeps two hours of results in
  RAM. When the router detects a radar it saves the 100 minutes before, scans every
  five minutes for an hour and writes a report:
  which neighbouring networks shared the radar's channels, which of them left
  and when, which came back. `ax6000-dfs-skaner teraz` prints the channel
  occupancy now.
endef

define Package/ax6000-dfs-skaner/conffiles
/etc/config/ax6000-dfs-skaner
endef

define Build/Compile
endef

define Package/ax6000-dfs-skaner/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/ax6000-dfs-skaner $(1)/usr/sbin/ax6000-dfs-skaner
	$(INSTALL_BIN) ./files/ax6000-dfs-skaner.init $(1)/etc/init.d/ax6000-dfs-skaner
	$(INSTALL_CONF) ./files/ax6000-dfs-skaner.config $(1)/etc/config/ax6000-dfs-skaner
	$(INSTALL_BIN) ./files/ax6000-dfs-skaner.defaults $(1)/etc/uci-defaults/90-ax6000-dfs-skaner
endef

define Package/ax6000-dfs-skaner/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/ax6000-dfs-skaner restart
exit 0
endef

$(eval $(call BuildPackage,ax6000-dfs-skaner))
