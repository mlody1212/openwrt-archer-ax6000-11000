# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
#
# LuCI page for per-device WiFi band pinning (task #75): a form for
# /etc/config/wifiband, which /usr/sbin/ax6000-bandpin and the wifiband service
# of the board (base-files) apply.

include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI page for per-device WiFi band pinning
LUCI_DEPENDS:=+luci-base
LUCI_PKGARCH:=all

PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

# Explicit version for the package manager (see luci-app-buttons).
PKG_VERSION:=1.0.0
PKG_RELEASE:=1

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
