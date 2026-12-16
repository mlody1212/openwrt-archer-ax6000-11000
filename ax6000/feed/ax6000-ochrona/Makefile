# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# Attack protection like the stock firmware's: the switch's DoS filter and
# per-address limits on the WAN side, off by default.

include $(TOPDIR)/rules.mk

PKG_NAME:=ax6000-ochrona
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/ax6000-ochrona
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Attack protection like the stock firmware's
  DEPENDS:=+firewall4
  PKGARCH:=all
endef

define Package/ax6000-ochrona/description
  The switch of the BCM4908 drops malformed and scanning frames in hardware
  (IP LAND, TCP same-port, TCP NULL/XMAS/SYN+FIN scans, short TCP headers,
  TCP fragment errors) before they reach the CPU, given kernel patch 778;
  ping from the WAN side can be ignored and ping and new UDP flows limited
  per address. Everything off by default; /etc/config/ax6000-ochrona.
endef

define Package/ax6000-ochrona/conffiles
/etc/config/ax6000-ochrona
endef

define Build/Compile
endef

define Package/ax6000-ochrona/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/ax6000-ochrona $(1)/usr/sbin/ax6000-ochrona
	$(INSTALL_BIN) ./files/ax6000-ochrona.init $(1)/etc/init.d/ax6000-ochrona
	$(INSTALL_CONF) ./files/ax6000-ochrona.config $(1)/etc/config/ax6000-ochrona
	$(INSTALL_DATA) ./files/83_ax6000_ochrona $(1)/etc/uci-defaults/83_ax6000_ochrona
endef

define Package/ax6000-ochrona/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/ax6000-ochrona restart
exit 0
endef

$(eval $(call BuildPackage,ax6000-ochrona))
