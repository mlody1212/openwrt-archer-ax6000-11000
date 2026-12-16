# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-or-later
#
# BCM43684 WiFi 6 firmware + NVRAM for TP-Link Archer AX6000 v1
#
# Firmware binary (since 2026-09-27): Netgear RAXE500 V1.2.14.114 release build
#   17.10.188.75 (r811021), built 2025-05-16, the newest BCM43684 firmware we
#   found (see docs/ASUS-GT-AXE11000-FIRMWARE-6E-2026-09-27.md), taken from the
#   RAXE500 image (/etc/wlan/dhd/43684b0/rtecdc.bin, md5 b9cb869b...). IPC rev
#   0x85, dcap1 0x2f8f0000: HME (patch 722) + HWA data path (725, 726, 728, 729),
#   BCA v2 scan (723/724), TID 0/2 remap off (730). Its CLM has no entry for DK:
#   patch 742 sets the European aggregate E0 (-> E0/713), without which the
#   firmware runs the unrestricted "#a" country and never does a CAC.
#   Measured 2026-09-27 (AX200 client, 5 GHz/160 MHz, EU limits, 10 min mixed
#   load): WAN->WiFi 946, WiFi->WAN 1398 Mbit/s, 0 failures; CAC 60 s, a
#   simulated radar moves the AP to 44/80 in ~1.1 s without dropping the client.
#   Previous default (2026-09-26/27), kept as files/*.RELEASE-AIRIQ.bak: TP-Link's
#   release_airiq 17.10.77.12 (r774095), IPC rev 0x81, HWA, no HME, same
#   throughput under EU limits (country DK/0 with patch 742). Older: impl87
#   WLTEST (*.IMPL87-188.6401.bak), the 2020 mfgtest (*.MFGTEST-77.12.bak,
#   hangs under sustained load).
#
# NVRAM made from TP-Link's board template in the OEM firmware (nvram.nvm). No
# redistribution licence is known, so it is not in the repository (ax6000/FIRMWARE.md).
# PCIe device IDs: 0x442b (5GHz, PCIe0), 0x442a (2.4GHz, PCIe1)

include $(TOPDIR)/rules.mk

PKG_NAME:=bcm43684-firmware
PKG_VERSION:=1.0
PKG_RELEASE:=5
PKG_FLAGS:=nonshared

PKG_MAINTAINER:=mlody1212 <kudzo51@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/bcm43684-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=Broadcom BCM43684 WiFi 6 firmware for AX6000v1
  # +@DRIVER_11AC_SUPPORT builds hostapd with VHT. Without it hostapd rejects
  # vht_oper_chwidth as an "unknown configuration item" and the AP silently
  # falls back to a 20 MHz channel - which caps a 2-stream client at ~144 Mbit/s
  # PHY no matter what else is fixed. DRIVER_11AC_SUPPORT has no menuconfig
  # prompt; it only ever gets set by "select", and the mac80211 packages that
  # normally do that are not installed here because brcmfmac is built into the
  # kernel. So this package, which is the reason there is a 5 GHz radio at all,
  # is the right place to pull it in.
  #
  # +@DRIVER_11AX_SUPPORT does the same for HE, and became useful on 2026-08-24
  # when patch 716 made brcmfmac export HE capabilities (before that the driver
  # reported HE Iftype = 0 and hostapd would have had nothing to work with).
  # Verified on hardware after the change: `iw phy phy0 info` reports
  # "HE Iftypes: managed, AP" with PHY caps 0x0c20 - HE40/HE80/HE160 in 5 GHz
  # plus LDPC - which is bit for bit what the firmware's own beacon carries.
  # Without this symbol hostapd is built with no "ieee80211ax" keyword at all,
  # so an HE20/HE80/HE160 htmode would be rejected and the AP would drop back to
  # VHT, wasting the capabilities the driver now advertises.
  DEPENDS:=@TARGET_bcm4908 +@DRIVER_11AC_SUPPORT +@DRIVER_11AX_SUPPORT
endef

define Package/bcm43684-firmware/description
  Firmware and NVRAM configuration for the Broadcom BCM43684 WiFi 6 (802.11ax)
  chips used in the TP-Link Archer AX6000 v1 router.

  Two chips via PCIe:
    PCIe0 (devid=0x442b): 5GHz 4T4R
    PCIe1 (devid=0x442a): 2.4GHz 4T4R

  Firmware: 17.10.188.75 (r811021) release build from the Netgear RAXE500,
  BCM43684 B0/B1 silicon. Runs the HME + HWA data path; requires the AX6000
  brcmfmac patches for HME, runtime HWA, the HWA RxPost protocol, the DHDHDR
  subframe header and the firmware country (742).

  NVRAM made from TP-Link's board template in the OEM firmware; no
  redistribution licence is known (ax6000/FIRMWARE.md).
endef

define Build/Compile
	true
endef

define Package/bcm43684-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/brcm
	# RAXE500 17.10.188.75 since 2026-09-27 (see top of file). About the
	# previous default, release_airiq: the 2026-08-09 note that this build
	# "inserts LLC/SNAP itself, so our injection corrupts it" was wrong: that
	# test ran it in the classic mode, where no received frame reaches the
	# host, so the 4-way handshake could not finish. In HWA mode, with the
	# RxPost protocol and the full DHDHDR header, it completes WPA2 and runs
	# at line rate (2026-09-25).
	$(INSTALL_DATA) $(CURDIR)/files/brcmfmac43684-pcie.bin \
		$(1)/lib/firmware/brcm/brcmfmac43684-pcie.bin
	# ONE multi-device NVRAM for BOTH chips: devpath1=pcie/1/1/ selects section
	# "1:" (5GHz, devid 0x442b), devpath2=pcie/2/1/ selects "2:" (2.4GHz, 0x442a).
	#
	# Both PCI devices request the SAME filename - pcie.c builds it from chip-id
	# alone - so the old single-device file left the second chip with an empty
	# NVRAM ("DIAG-NVRAM: NULL ... fw on DEFAULT cal!"), randomly one or the
	# other across boots. That chip then ran with no FEM switch control and no
	# eLNA gains. HW-verified 2026-08-09: with this file BOTH report LOADED
	# (8336 B and 4448 B), each gets its own MAC and advertises exactly one band
	# - the equivalent of stock's "nbands 1". The 2.4GHz chip went from 2 visible
	# networks at -99 dBm to 15 networks at -38 dBm.
	$(INSTALL_DATA) $(CURDIR)/files/brcmfmac43684-pcie.multidev.txt \
		$(1)/lib/firmware/brcm/brcmfmac43684-pcie.txt
	# Board-specific names the driver probes FIRST (boot log shows "Direct
	# firmware load for brcm/brcmfmac43684-pcie.tplink,archer-ax6000-v1.bin
	# failed with error -2" before it falls back).
	ln -sf brcmfmac43684-pcie.bin \
		$(1)/lib/firmware/brcm/brcmfmac43684-pcie.tplink,archer-ax6000-v1.bin
	ln -sf brcmfmac43684-pcie.txt \
		$(1)/lib/firmware/brcm/brcmfmac43684-pcie.tplink,archer-ax6000-v1.txt
	# TP-Link Archer AX11000 v1 (2026-09-30): three radios, its own multi-device
	# NVRAM under the board-specific name the driver asks for first (sections
	# 1: pcie0 5 GHz upper, 2: pcie1 2.4 GHz, 3: pcie2 5 GHz lower): the test
	# unit's own calibration from its NAND dump, see the file header.
	# Only when it is there: an AX6000 build does not need it.
	if [ -f $(CURDIR)/files/brcmfmac43684-pcie.ax11000.multidev.txt ]; then \
		$(INSTALL_DATA) $(CURDIR)/files/brcmfmac43684-pcie.ax11000.multidev.txt \
			$(1)/lib/firmware/brcm/brcmfmac43684-pcie.tplink,archer-ax11000-v1.txt; \
	fi
	ln -sf brcmfmac43684-pcie.bin \
		$(1)/lib/firmware/brcm/brcmfmac43684-pcie.tplink,archer-ax11000-v1.bin
endef

$(eval $(call BuildPackage,bcm43684-firmware))
