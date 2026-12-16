# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
#
# LuCI app for the Ethernet port panel on the TP-Link Archer AX6000 v1.
# Shows negotiated speed/duplex for every port and allows forcing them, across
# both switches (internal SF2 and the cascaded BCM53134). Thin GUI over
# /usr/sbin/ax6000-ports.

include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI support for the AX6000 Ethernet port panel (speed + forcing)
LUCI_DEPENDS:=+luci-base +ethtool +mdio-tools
LUCI_PKGARCH:=all

PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

# Explicit version for the package manager: this app is not in the LuCI git
# history, so luci.mk would call every build "0" and apk could never tell a
# newer one from an older one. Bump it with every change that goes out.
PKG_VERSION:=1.2.0
PKG_RELEASE:=2

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
