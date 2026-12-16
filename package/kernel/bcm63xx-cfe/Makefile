include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=bcm63xx-cfe
PKG_RELEASE:=1

PKG_SOURCE_URL:=https://github.com/openwrt/bcm63xx-cfe.git
PKG_SOURCE_PROTO:=git
PKG_SOURCE_DATE:=2025-04-02
PKG_SOURCE_VERSION:=b8128fa4bdcdaf97549138965b00d5d7ceb7bb0f
PKG_MIRROR_HASH:=d33fad4fb5f4419bb287f3c3df6cceabab01fc7852c24cf29a15befa38cc0d45

PKG_FLAGS:=nonshared

include $(INCLUDE_DIR)/package.mk

define Package/bcm63xx-cfe
  SECTION:=boot
  CATEGORY:=Boot Loaders
  DEPENDS:=@(TARGET_bcm4908||TARGET_bmips)
  TITLE:=bcm63xx-cfe
  DEFAULT:=y
endef

define Package/bcm63xx-cfe/description
  CFE RAM binaries for bcm63xx.
endef

define Build/Compile
	true
endef

define Package/bcm63xx-cfe/install
	true
endef

define Build/InstallDev
	rm -rf $(STAGING_DIR_IMAGE)/$(PKG_NAME)
	mkdir -p $(STAGING_DIR_IMAGE)/$(PKG_NAME)
	$(CP) -r $(PKG_BUILD_DIR)/* $(STAGING_DIR_IMAGE)/$(PKG_NAME)
	# AX6000v1 (BCM4908): genuine cferam extracted from THIS unit's NAND dump
	# (bootfs cferam.008, CFE "Thu Apr 24 2025", jefferson;
	#  sha256 944b7112c25b9cd4c75ad4f6138ed6a40baa07cc98f5cfac38c35e44dcaa07a3).
	# Identical to OEM fw 1.4.3-P1 cferam except the 13-byte CFE build-date banner.
	# NOT shipped by upstream bcm63xx-cfe.git -> install from package files.
	mkdir -p $(STAGING_DIR_IMAGE)/$(PKG_NAME)/tplink,archer-ax6000-v1
	$(CP) ./files/tplink,archer-ax6000-v1/cferam.000 \
		$(STAGING_DIR_IMAGE)/$(PKG_NAME)/tplink,archer-ax6000-v1/cferam.000
	# AX11000v1 (BCM4908, 2026-09-30): cferam.000 from the bootfs of the OEM
	# firmware 2.2.1 (20250725), CFE 5.02L.05HNDrc35 like the AX6000 one but not
	# the same file (md5 a78d4ba9... vs 4f8d476e...).
	# Only when it is there: an AX6000 build does not need it, and the AX11000
	# image does not build without it (Build/bcm4908img copies it).
	if [ -f ./files/tplink,archer-ax11000-v1/cferam.000 ]; then \
		mkdir -p $(STAGING_DIR_IMAGE)/$(PKG_NAME)/tplink,archer-ax11000-v1 && \
		$(CP) ./files/tplink,archer-ax11000-v1/cferam.000 \
			$(STAGING_DIR_IMAGE)/$(PKG_NAME)/tplink,archer-ax11000-v1/cferam.000; \
	fi
endef

$(eval $(call BuildPackage,bcm63xx-cfe))
