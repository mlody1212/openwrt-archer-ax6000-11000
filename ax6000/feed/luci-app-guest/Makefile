# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
#
# LuCI page for the guest WiFi network of the TP-Link Archer AX6000 v1: one
# form for what otherwise takes three pages (wireless, interfaces, firewall).
# Status and the LAN leak check come from /usr/sbin/ax6000-guest when present.

include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI page for a guest WiFi network
LUCI_DEPENDS:=+luci-base
LUCI_PKGARCH:=all

PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

# Explicit version for the package manager (see luci-app-buttons).
PKG_VERSION:=1.0.1
PKG_RELEASE:=1

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
