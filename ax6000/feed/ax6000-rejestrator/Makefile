# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# Long-run logger for soak tests (task #107). Until 2026-10-03 it was part of the
# bcm4908 base-files; as a package it can be updated with the package manager.

include $(TOPDIR)/rules.mk

PKG_NAME:=ax6000-rejestrator
PKG_VERSION:=2.0.7
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/ax6000-rejestrator
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Long-run logger on a USB stick (soak tests)
  DEPENDS:=+block-mount +dosfstools
  PKGARCH:=all
endef

define Package/ax6000-rejestrator/description
  Writes everything that happens on the router to a USB stick (or to RAM without
  one), one directory per day: the system log, the events that should not happen
  together with the load at that moment, CPU, memory, temperatures, traffic per
  interface, WiFi and connection counts (MAC and IP addresses hidden by default),
  ping, and a daily summary that sets every problem against the load before it.
  Uses iw and ethtool when they are installed.
endef

define Package/ax6000-rejestrator/conffiles
/etc/config/ax6000-rejestrator
endef

define Build/Compile
endef

define Package/ax6000-rejestrator/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/hotplug.d/ntp $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/ax6000-rejestrator $(1)/usr/sbin/ax6000-rejestrator
	$(INSTALL_BIN) ./files/ax6000-rejestrator.init $(1)/etc/init.d/ax6000-rejestrator
	$(INSTALL_CONF) ./files/ax6000-rejestrator.config $(1)/etc/config/ax6000-rejestrator
	$(INSTALL_DATA) ./files/90-ax6000-rejestrator.ntp $(1)/etc/hotplug.d/ntp/90-ax6000-rejestrator
	$(INSTALL_DATA) ./files/82_rejestrator_usb $(1)/etc/uci-defaults/82_rejestrator_usb
	$(INSTALL_DATA) ./files/83_rejestrator_runner $(1)/etc/uci-defaults/83_rejestrator_runner
endef

# the running logger is replaced only by a restart (procd keeps an instance whose command line did not change)
define Package/ax6000-rejestrator/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/ax6000-rejestrator restart
exit 0
endef

$(eval $(call BuildPackage,ax6000-rejestrator))
