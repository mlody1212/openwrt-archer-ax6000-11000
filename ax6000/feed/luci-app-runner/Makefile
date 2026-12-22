# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI app: the Runner of the BCM4908 (hardware forwarding)
LUCI_DEPENDS:=+luci-base +kmod-bcm4908-rdp
LUCI_PKGARCH:=all

# Explicit version for the package manager, as in luci-app-rejestrator: bump it with every change that goes out.
PKG_VERSION:=1.3.0
PKG_RELEASE:=1

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
