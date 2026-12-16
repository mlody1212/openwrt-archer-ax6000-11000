# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI app: router temperature (CPU, WiFi, WAN PHY)
LUCI_DEPENDS:=+luci-base +kmod-bcm4908-pvtmon +brcm-iovar
LUCI_PKGARCH:=all

# Explicit version for the package manager: this app is not in the LuCI git
# history, so luci.mk would call every build "0" and apk could never tell a
# newer one from an older one. Bump it with every change that goes out.
PKG_VERSION:=1.1.0
PKG_RELEASE:=1

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
