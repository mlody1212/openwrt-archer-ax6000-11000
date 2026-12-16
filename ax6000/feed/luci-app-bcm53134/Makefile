# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
#
# LuCI app for the cascaded BCM53134 switch (LAN5-8) on the TP-Link Archer AX6000 v1.
# Thin GUI over /etc/config/bcm53134 (per-port 802.1Q) + reload of /etc/init.d/bcm53134.

include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI support for the BCM53134 LAN5-8 switch (per-port VLAN)
LUCI_DEPENDS:=+luci-base
LUCI_PKGARCH:=all

PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

# Explicit version for the package manager: this app is not in the LuCI git
# history, so luci.mk would call every build "0" and apk could never tell a
# newer one from an older one. Bump it with every change that goes out.
PKG_VERSION:=1.0.0
PKG_RELEASE:=5

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
