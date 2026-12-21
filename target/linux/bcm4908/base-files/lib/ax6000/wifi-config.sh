#!/bin/sh
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# One-time wireless defaults for the Archer AX6000 (both BCM43684 radios).
#
# The auto-detect leaves the 5 GHz radio on an invalid auto channel (ch34), which
# makes hostapd refuse to start and the radio ends up disabled. So pin a known-good
# channel and width per band, enable each radio and give it an AP iface.
#
# WHY THIS IS NOT IN uci-defaults ANY MORE (2026-08-23, task #67):
# brcmfmac registers the phys about 65 s into boot - long after uci-defaults runs.
# The old script returned 1 to "retry on next boot", which meant that after a clean
# flash (sysupgrade -n) the radios stayed unconfigured until somebody rebooted by
# hand. That was invisible for a long time because every earlier flash kept the
# config. Now the same logic is called from two places: once from uci-defaults (for
# the case where a config already exists) and again from a hotplug rule the moment a
# phy actually registers - see /etc/hotplug.d/ieee80211/20-ax6000-wifi.
#
# Runs at most once: the marker below keeps a later phy event (or a driver reload)
# from stomping on channels or SSIDs the user has since changed by hand. The
# marker is listed in /lib/upgrade/keep.d/ax6000-wifi, so a sysupgrade that keeps
# the settings keeps it as well; until 2026-09-27 it was not, and every such
# upgrade put channel, width and disabled=0 back to the defaults below.
#
# It also pins the AP interface MAC (2026-08-08). The firmware runs the AP on
# bsscfg 1 (wl0.1) and derives that bsscfg's MAC from the primary as
# "locally-administered bit set, last octet +1". On one of the two chips the AP
# netdev instead inherited the primary's MAC, so the beacon carried BSSID
# 00:90:4c:1b:00:01 while Auth-Responses went out from 02:90:4c:1b:00:02 -> every
# client rejected the Auth-Response and never sent an Association Request.
# Setting macaddr pushes cur_etheraddr down, which realigns the firmware
# (verified on air: the beacon follows the MAC). See
# docs/WIFI-BCA-IPC-KONKLUZJE.md, section 2026-08-08.
# TODO: proper fix belongs in the driver - the AP vif should take its MAC from
# the firmware on creation instead of inheriting the primary's (task #57).

MARKER=/etc/ax6000-wifi-configured

[ -e "$MARKER" ] && exit 0

[ -e /etc/config/wireless ] || /sbin/wifi config 2>/dev/null

radios="$(uci -q show wireless | sed -n 's/^wireless\.\([^.=]*\)=wifi-device$/\1/p')"
# No phys yet: not an error, the hotplug rule will call us again when they appear.
[ -n "$radios" ] || exit 0

# primary MAC of the phy backing this radio, matched through the PCI address
phy_mac() {
	local want="${1##*/}" phy pci
	for phy in /sys/class/ieee80211/*; do
		[ -e "$phy/macaddress" ] || continue
		pci="$(readlink -f "$phy/device" 2>/dev/null)"
		[ "${pci##*/}" = "$want" ] && { cat "$phy/macaddress"; return 0; }
	done
	return 1
}

# Primary MAC of a radio derived from this unit's own base MAC (task #119). The
# calibration file in the firmware package was taken from one router and carries
# its MACs (1:macaddr / 2:macaddr), so phy_mac() alone would give every unit the
# same BSSIDs. TP-Link numbers the radios below the LAN MAC: radio of PCI domain
# N gets base - 2 + N (on the unit the file came from: 5 GHz ...ae, 2.4 GHz ...af,
# LAN ...b0, WAN ...b1 - the same values the file holds, so nothing changes there). The AX11000 has a
# third radio on domain 2, which the stock firmware numbers base - 3 (base + 0 would
# be the LAN MAC): 0 -> -2, 1 -> -1, 2 -> -3, the same as before for the AX6000.
unit_phy_mac() {
	local dom="${1##*/}" base
	dom="${dom%%:*}"
	case "$dom" in [0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;; *) return 1 ;; esac
	[ -r /lib/ax6000/tp-data.sh ] || return 1
	. /lib/ax6000/tp-data.sh
	base="$(tp_data_get mac)"
	[ -n "$base" ] || return 1
	. /lib/functions/system.sh
	case "$(printf '%d' "0x$dom")" in
		0) dom=-2 ;;
		1) dom=-1 ;;
		2) dom=-3 ;;
		*) return 1 ;;
	esac
	macaddr_add "$(macaddr_canonicalize "$base")" "$dom"
}

# same derivation the firmware uses for the AP bsscfg
ap_mac() {
	local m="$1" o1 o6
	o1=$(printf '%d' "0x${m%%:*}")
	o6=$(printf '%d' "0x${m##*:}")
	printf '%02x:%s:%02x\n' "$((o1 | 0x02))" \
		"$(echo "$m" | cut -d: -f2-5)" "$(((o6 + 1) & 0xff))"
}

# Regulatory country (task #105). Without one cfg80211 stays on the world
# domain and the firmware on the ccode=ALL from its nvram file, i.e. no
# regulatory limits at all. The unit's own country comes from the stock
# firmware's data: the raw wlan_nvram partition (wl0_country_code) while it is
# intact, else product-info in tp_data ("country:DE" and "special_id:45550000"
# = EU on this unit), read through the read-only helper. Setting a country was
# verified on hardware: the firmware accepts it and the AP comes up on 36/160.
#
# COUNTRY_OVERRIDE wins over the unit's own country. The port was made and
# tested in Denmark, hence DK; set your own country here, or leave it empty to
# follow the unit's factory data (not tested on this version).
COUNTRY_OVERRIDE=DK

unit_country() {
	local part cc

	. /lib/functions.sh
	part="$(find_mtd_part wlan_nvram)"
	[ -n "$part" ] && \
		cc="$(strings "$part" | tr -d ' \t' | sed -n 's/^wl[01]_country_code=//p' | head -n 1)"
	if [ -z "$cc" ]; then
		. /lib/ax6000/tp-data.sh
		cc="$(tp_data_get country)"
	fi
	echo "$cc"
}

# prints the code only if it is a real ISO 3166 one, not a Broadcom pseudo-code
valid_country() {
	case "$1" in
		EU|X?|00) ;;
		[A-Z][A-Z]) echo "$1" ;;
	esac
}
country="$(valid_country "${COUNTRY_OVERRIDE:-$(unit_country)}")"

# 5GHz is pinned to 36 at 160 MHz (HE160 since 2026-09-27, VHT160 before - see the
# HE block below), measured end to end 2026-08-23: the AP comes up
# as "channel 36 (5180 MHz), width: 160 MHz, center1: 5250 MHz" and iperf3 from the
# router to a Galaxy S24 sustains 903 Mbit/s. (Traffic bridged in from the wired
# side tops out around 320 Mbit/s, but that is a USB 2.0 Ethernet adapter on the
# measuring PC - not the radio and not the router, which sat 90% idle throughout.)
#
# Why 160 MHz is allowed here even on the world domain (country 00):
# `iw reg get` lists (5490 - 5730 @ 160) plus the driver's own per-phy rules
# (5140 - 5360 @ 160) and (5460 - 5860 @ 160). The 160 MHz block centred on 50
# spans 5170-5330 and falls inside the last of those, and it came up without any
# CAC wait. Do NOT assume country 00 caps bandwidth at 80 MHz - only its first
# rule (5170 - 5250 @ 80) does, and that is not the rule that applies here.
# With a country set (DE tested, see unit_country) 36/160 comes up as well
# (2026-09-26): 52-64 are then radar channels, and brcmfmac leaves DFS to the
# firmware (NL80211_EXT_FEATURE_DFS_OFFLOAD).
#
# ch149 (the previous setting) cannot do 160 MHz at all: a 160 MHz block in UNII-3
# needs channels up to 177 and this board's list stops at 165. 80 MHz is its
# ceiling, which is why the channel moved down rather than the width coming up.
#
# 2.4GHz: HE40 with 20/40 coexistence since 2026-10-03 (task #98) - 40 MHz only on a
# quiet band, 20 MHz next to neighbours; see BAND24_WIDTH below.
#
# ####################################################################
# HE (WiFi 6) widths: default since 2026-09-27 (task #69).
# ####################################################################
#
# From 2026-08-24 this block said "DO NOT SET AN HE* WIDTH HERE", because
# htmode=HE* took the AP down on both bands:
#
#   hostapd: Failed to set beacon parameters
#   hostapd: phy0-ap0: Could not connect to kernel driver
#   hostapd: phy0-ap0: interface state HT_SCAN->DISABLED  ->  AP-DISABLED
#
# and that was put down to the FullMAC firmware refusing a beacon with HE
# elements. It was not the firmware. A debug patch numbering the error exits of
# nl80211_start_ap() showed cfg80211 itself returning -EINVAL from
# nl80211_crypto_settings(), before brcmfmac is called at all: for HE*/EHT* the
# wifi-scripts default the pairwise cipher to "GCMP-256 CCMP", and brcmfmac has
# no GCMP-256 (its cipher suites are WEP40/WEP104/TKIP/CCMP/AES-CMAC, and the
# 43684 firmware lists no "gcmp" in its cap string). The wifi-scripts now add
# GCMP-256 only when the phy lists it (phy_features.gcmp_256 in hostapd.uc), so
# HE160 and HE20 come up with CCMP. The "netifd: command failed: Not supported
# (-95)" lines seen next to it are unrelated - they show up with VHT/HT too.
#
# If an HE width ever fails to come up again, look at the cipher first:
#   grep wpa_pairwise /var/run/hostapd-phy*.conf    (must not list GCMP-256)
#
# What HE changes is hostapd's side: ieee80211ax=1, stations tracked as HE,
# LuCI showing 802.11ax, and 6 GHz (task #93) cannot work without it. The air
# interface does not change: the firmware builds its own beacon, which already
# carries HE Capabilities incl. 160 MHz (sniffed 2026-08-23), and clients were
# associating as HE under VHT160/HT20 too. A/B on 2026-09-27, AX200 client,
# 30 s runs, Mbit/s:
#
#   HE160   UL 1354 / 1427 (1x/4x), DL 1140 / 1184
#   VHT160  UL 1326 / 1405,         DL 1127 / 1123
#   HE20    UL  167 /  170,         DL  153 /  145
#   HT20    UL  169 /  158,         DL  146 /  152
#
# Same within noise. DFS with HE160 (DK): 60 s CAC, and a simulated radar moved
# the AP to 36/80 in about 1 s with the client still connected.
#
# Needed for this and staying:
#   - Patch 716, which makes brcmfmac export HE capabilities to nl80211. That is
#     what makes `iw phy phy0 info` report "HE Iftypes: managed, AP" with PHY
#     caps 0x0c20 and 4 streams MCS 0-11, and what fixed the bogus "20 MHz" in
#     the LuCI rate column.
#   - +@DRIVER_11AX_SUPPORT in the bcm43684-firmware package, which builds
#     hostapd with 802.11ax.
#
# 2.4 GHz channel width. Both radios are 4x4, so at MCS 11:
#
#   HE20  ->  573 Mbit/s PHY
#   HE40  -> 1148 Mbit/s PHY   <- default (with 20/40 coexistence, see below)
#
# 40 MHz in 2.4 GHz is a poor trade on a busy band: it takes 40 of the ~72 usable
# MHz, and with neighbours around the retries usually eat more than the extra
# width gives back.
#
# Since 2026-10-03 (task #98) the default is HE40 WITH 20/40 coexistence, which
# is exactly that trade-off made automatically and within the rules: hostapd
# scans before it starts (noscan stays off) and the firmware keeps watching
# (obss_coex AUTO), so the AP uses 40 MHz only on a quiet band and stays at
# 20 MHz next to other networks (2026-09-29 with 11 networks around: 20 MHz).
# Forcing 40 MHz regardless of the neighbours (noscan=1, obss_coex 0) stays a
# deliberate choice and is not done here - obss_coex 0 also stalled RX in that
# test (3 Mbit/s for 10 min). Stock measured 140/190 Mbit/s at 20 MHz and
# 240/300 at 40 MHz (UL/DL).
#
# The driver does advertise "40 MHz in 2.4 GHz" in its HE capabilities - patch
# 716 sets that bit, and only after the firmware's own bw40 probe has confirmed
# 40 MHz works. Verified on hardware 2026-08-24: phy1 HE PHY caps went from
# 0x0020 to 0x0220, and `iw` decodes the new bit as "HE40/2.4GHz".
BAND24_WIDTH=HE40

# The AX11000 has two 5 GHz radios behind band filters (FMD5250CDA / FMD5662CDA
# in front of the FEMs): the one on pcie0 only covers the upper band (100-165,
# stock wl0 "5G-2"), the one on pcie2 only the lower (36-64, stock wl2 "5G-1").
# Lower: 36/160 as on the AX6000 (zero-wait DFS, patch 749). Upper: 100 at 80 MHz
# - 100/160 would take in 120-128, where ETSI wants a 10-minute CAC (weather
# radar), and 149+ is SRD in the EU (about 13 dBm).
board="$(cat /tmp/sysinfo/board_name 2>/dev/null)"
n5=0
for r in $radios; do
	band="$(uci -q get "wireless.$r.band")"
	path="$(uci -q get "wireless.$r.path")"
	case "$band" in
		5g)  case "$board:$path" in
			tplink,archer-ax11000-v1:*80040000.pcie*)
				ch=100; mode=HE80;	name="5G-2" ;;
			tplink,archer-ax11000-v1:*80060000.pcie*)
				ch=36; mode=HE160;	name="5G-1" ;;
			*)	[ "$n5" = 0 ] && ch=36 || ch=149
				mode=HE160;		name="5G" ;;
		     esac
		     n5=$((n5 + 1)) ;;
		2g)  ch=1; mode="$BAND24_WIDTH";			name="2G" ;;
		*)   continue ;;   # unknown band -> leave the detect's default
	esac

	uci -q set "wireless.$r.channel=$ch"
	uci -q set "wireless.$r.htmode=$mode"
	uci -q set "wireless.$r.disabled=0"
	# a country already in the config (set by hand) is left alone
	[ -n "$country" ] && [ -z "$(uci -q get "wireless.$r.country")" ] && \
		uci -q set "wireless.$r.country=$country"

	ap="default_$r"
	if [ "$(uci -q get "wireless.$ap")" != "wifi-iface" ]; then
		uci -q set "wireless.$ap=wifi-iface"
		uci -q set "wireless.$ap.device=$r"
		uci -q set "wireless.$ap.network=lan"
		uci -q set "wireless.$ap.mode=ap"
	fi
	# A clean install has no WiFi key and no root password: an enabled AP would be
	# an open network straight into the LAN, LuCI and SSH until somebody sets them
	# (2026-09-29). So, as in OpenWrt itself, the AP stays off until it has a key -
	# LuCI: Network > Wireless > Edit (key), then Enable. Channels, widths and the
	# country above are ready either way; an AP that already has a key (set by hand,
	# or kept by a sysupgrade) comes up as before.
	if [ -n "$(uci -q get "wireless.$ap.key")" ] && \
	   [ "$(uci -q get "wireless.$ap.encryption")" != none ]; then
		uci -q set "wireless.$ap.disabled=0"
	else
		uci -q set "wireless.$ap.disabled=1"
		# The Enable button of LuCI only removes "disabled", and with encryption
		# "none" that starts an open network. With WPA2 and no key it comes up, but
		# nobody can join; an open network takes choosing "none" on purpose.
		uci -q set "wireless.$ap.encryption=psk2"
	fi
	# Smart Connect (task #66): both radios get the SAME SSID, so a client sees one
	# network and picks the band itself - this is what the stock firmware does and
	# what makes roaming between 2.4 and 5 GHz seamless. Set SMART_CONNECT=0 below
	# for separate AX6000-5G / AX6000-2G names instead.
	#
	# This is the honest half of the feature. Stock also STEERS clients, and we do
	# not - so a device that latches onto 2.4 GHz stays there. Measured 2026-08-24:
	# a phone at -23 dBm sat on 2.4 GHz at 286 Mbit/s while 5 GHz was idle and good
	# for three times that.
	#
	# Do NOT reach for macfilter/maclist to fix it. That was tried: the firmware
	# accepts WLC_SET_MACLIST, disconnects the station once, and then lets it back
	# in about half a minute later - it does not enforce the list across
	# association. Two days went into that.
	# hostapd's own ubus ban list IS enforced (checked in hostapd_notif_assoc(),
	# which is the FullMAC path this driver drives - verified on hardware), but
	# refusing a client only pushes it off the network: rejected with status 17 it
	# retries the same band and, after a few failures, Android drops the SSID
	# entirely until WiFi is toggled by hand.
	# The missing piece was 802.11v BSS transition management - offer the client
	# the other BSS instead of just saying no. Patch 745 makes it work (task #66):
	# hostapd's bss_transition_request now goes out on air and the client's answer
	# comes back as BSS-TM-RESP; `ax6000-btm steer <mac> <2g|5g>` uses it. When to
	# steer is task #75.
	SMART_CONNECT=1
	if [ "$SMART_CONNECT" = 1 ]; then
		case "$board" in
			tplink,archer-ax11000-v1) ssid="AX11000" ;;
			*) ssid="AX6000" ;;
		esac
	else
		case "$board" in
			tplink,archer-ax11000-v1) ssid="AX11000-$name" ;;
			*) ssid="AX6000-$name" ;;
		esac
	fi
	[ -n "$(uci -q get "wireless.$ap.ssid")" ] || \
		uci -q set "wireless.$ap.ssid=$ssid"
	# 802.11v (task #66): hostapd handles BSS transition queries and responses
	# only with this on. What clients see in the beacon is the firmware's call
	# (iovar wnm, 1 by default on both radios, checked 2026-09-27).
	[ -n "$(uci -q get "wireless.$ap.bss_transition")" ] || \
		uci -q set "wireless.$ap.bss_transition=1"
	# WPS by push button only (task #102), like the stock firmware: the WPS button
	# (/etc/rc.wps/40-wps_ap) opens a two-minute pairing window. No PIN method -
	# ap_pin stays unset - so the brute-forceable part of WPS is not there.
	[ -n "$(uci -q get "wireless.$ap.wps_pushbutton")" ] || \
		uci -q set "wireless.$ap.wps_pushbutton=1"
	# Both bands carry the same network, so they are one WPS device (2026-09-30):
	# with OpenWrt's default wps_independent=1 each band has its own UUID - a
	# client seeing two registrars in push-button mode with different UUIDs may
	# call it a PBC session overlap and give up - and a device paired on one band
	# left the other band's pairing window open (hostapd_wps_reg_success_cb()
	# stops the other registrars only for interfaces that are not independent).
	[ -n "$(uci -q get "wireless.$ap.wps_independent")" ] || \
		uci -q set "wireless.$ap.wps_independent=0"
	# 802.11k (task #131): hostapd offers neighbor reports, patch 753 passes that
	# on to the firmware, which answers the clients itself - from the list that
	# ax6000-rrm keeps (our BSS with the same SSID on the other band).
	[ -n "$(uci -q get "wireless.$ap.ieee80211k")" ] || \
		uci -q set "wireless.$ap.ieee80211k=1"

	if [ -z "$(uci -q get "wireless.$ap.macaddr")" ]; then
		path="$(uci -q get "wireless.$r.path")"
		pmac="$(unit_phy_mac "$path")" || pmac="$(phy_mac "$path")"
		[ -n "$pmac" ] && uci -q set "wireless.$ap.macaddr=$(ap_mac "$pmac")"
	fi
done

uci -q commit wireless
touch "$MARKER"
exit 0
