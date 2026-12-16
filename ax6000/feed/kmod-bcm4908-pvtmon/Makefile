# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=kmod-bcm4908-pvtmon
PKG_RELEASE:=2

include $(INCLUDE_DIR)/package.mk

define KernelPackage/bcm4908-pvtmon
  SUBMENU:=Hardware Monitoring Support
  TITLE:=BCM4908 PVTMON SoC temperature (hwmon)
  DEPENDS:=@TARGET_bcm4908 +kmod-hwmon-core
  FILES:=$(PKG_BUILD_DIR)/bcm4908-pvtmon.ko
  AUTOLOAD:=$(call AutoLoad,60,bcm4908-pvtmon)
endef

define KernelPackage/bcm4908-pvtmon/description
  Reads the BCM4908 SoC die temperature. The PMC takes the reading through
  its mailbox (GetPVT, command 21, kernel patch 746), because its AVS loop
  drives the PVT monitor all the time; switching the monitor from the host
  (PROC_MON 0x80280100) is only the fallback for a PMC that does not answer.
  hwmon only, no thermal-zone / trip.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	+$(MAKE) $(PKG_JOBS) -C "$(LINUX_DIR)" \
		$(KERNEL_MAKE_FLAGS) \
		M="$(PKG_BUILD_DIR)" \
		modules
endef

$(eval $(call KernelPackage,bcm4908-pvtmon))
