# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
#
# hci_uart with the Broadcom protocol over serdev, for the BCM20704 on the
# BCM4908's high speed UART (TP-Link Archer AX6000 v1, patches 303 and 751).
# OpenWrt's kmod-hci-uart builds hci_uart without the Broadcom protocol,
# which needs serdev; this target builds serdev in (config-6.12). The two
# packages ship the same hci_uart.ko, so only one of them can be selected.

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=hci-uart-bcm
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define KernelPackage/hci-uart-bcm
  SUBMENU:=Bluetooth Support
  TITLE:=Bluetooth HCI UART with the Broadcom protocol (serdev)
  DEPENDS:=@TARGET_bcm4908 +kmod-bluetooth @!PACKAGE_kmod-hci-uart
  KCONFIG:= \
	CONFIG_BT_HCIUART \
	CONFIG_BT_HCIUART_SERDEV=y \
	CONFIG_BT_HCIUART_H4=y \
	CONFIG_BT_HCIUART_BCM=y \
	CONFIG_BT_HCIUART_INTEL=n \
	CONFIG_BT_HCIUART_NOKIA=n \
	CONFIG_BT_BCM
  FILES:= \
	$(LINUX_DIR)/drivers/bluetooth/btbcm.ko \
	$(LINUX_DIR)/drivers/bluetooth/hci_uart.ko
  AUTOLOAD:=$(call AutoProbe,btbcm hci_uart)
endef

define KernelPackage/hci-uart-bcm/description
 Bluetooth HCI over the high speed UART with the Broadcom protocol (hci_bcm):
 patch RAM download through btbcm, serdev binding from the device tree.
endef

# the modules come from the kernel build, nothing to compile here
define Build/Compile
endef

$(eval $(call KernelPackage,hci-uart-bcm))
