# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=led-ax6000
PKG_VERSION:=1
PKG_RELEASE:=4
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/led-ax6000
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=TP-Link Archer AX6000 RGB status LED (i2c chip @0x10)
  DEPENDS:=+i2c-tools +kmod-i2c-core
endef

define Package/led-ax6000/description
  Status-LED control for the Archer AX6000 RGB LED controller (i2c 0x10 on the
  SoC BSC bus). One status byte selects a colour/animation. led-monitor ties the
  LED to system state (boot / checking / online / no-internet / error).
  Configurable via /etc/config/ledcenter (per-state byte, enable, night-off).
endef

define Build/Compile
endef

define Package/led-ax6000/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) ./files/led-ax6000 $(1)/usr/bin/led-ax6000
	$(INSTALL_BIN) ./files/led-monitor $(1)/usr/bin/led-monitor
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/ledcenter.config $(1)/etc/config/ledcenter
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/led-ax6000.init $(1)/etc/init.d/led-ax6000
	$(INSTALL_DIR) $(1)/etc/hotplug.d/iface
	$(INSTALL_DATA) ./files/led.iface.hotplug $(1)/etc/hotplug.d/iface/99-led-ax6000
	$(INSTALL_DIR) $(1)/etc/hotplug.d/button
	$(INSTALL_DATA) ./files/led.button.hotplug $(1)/etc/hotplug.d/button/30-led-nightmode
endef

# led-monitor is a long-running shell script: an update reaches it only by a restart
# (procd keeps an instance whose command line did not change)
define Package/led-ax6000/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || /etc/init.d/led-ax6000 restart
exit 0
endef

$(eval $(call BuildPackage,led-ax6000))
