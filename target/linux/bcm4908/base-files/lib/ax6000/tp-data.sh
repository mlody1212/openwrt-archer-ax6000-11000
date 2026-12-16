# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# Read-only access to TP-Link's tp_data partition (sourced, not run).
#
# tp_data is a UBI volume holding the unit's factory data - default-mac (6 raw
# bytes) and product-info (text: special_id, country, ...) - next to the stock
# firmware's saved settings. It is the only place that still has them once the
# raw wlan_nvram partition comes back erased (found all 0xff on 2026-09-26,
# after several CFE recoveries), and the only one on the Archer AX11000 v1,
# which has no raw WLAN NVRAM partition. The partition is marked read-only in
# the DTS, so UBI attaches it in read-only mode and cannot write to it; verified
# on the unit: "MTD device 5 is write-protected, attach in read-only mode" and
# the same md5 of the whole partition before and after.
#
# The values are cached in /etc/ax6000-unit, so the partition is attached once.
# The first board_detect runs in preinit, while / is still read-only: the values
# are then kept in /tmp/ax6000-unit and copied to /etc by the first caller that
# can write there. (Without this the AX11000 v1 got no MAC into board.json on
# 2026-10-01, and LAN and WAN came up with a random one.)

AX6000_UNIT=${AX6000_UNIT:-/etc/ax6000-unit}
AX6000_UNIT_TMP=${AX6000_UNIT_TMP:-/tmp/ax6000-unit}
# A copy of this unit's tp_data files (default-mac, product-info, radio_bk) from
# a backup or a NAND dump,
# for a unit whose tp_data lost them: used only for what tp_data itself does not
# give, so a copy brought along by settings from another unit never wins over a
# unit's own data. Kept through sysupgrade (lib/upgrade/keep.d/ax6000-kalibracja).
AX6000_UNIT_BACKUP=${AX6000_UNIT_BACKUP:-/etc/ax6000-kalibracja}
TP_DATA_UBI=7

tp_data_log() {
	# preinit has no syslog yet; the kernel log reaches logread later
	echo "<5>ax6000: $*" 2>/dev/null > /dev/kmsg || logger -t ax6000 "$*"
}

# tp_data_files <dir>: the MAC and product-info of a directory with tp_data's
# files, as name=value lines
tp_data_files() {
	local mac

	mac="$(hexdump -v -n 6 -e '5/1 "%02x:" 1/1 "%02x"' "$1/default-mac" 2>/dev/null)"
	[ -n "$mac" ] && echo "mac=$mac"
	sed -n -e 's/\r$//' -e 's/^country:/country=/p' \
		-e 's/^special_id:/special_id=/p' \
		-e 's/^product_name:/product_name=/p' "$1/product-info" 2>/dev/null
}

tp_data_read() {
	local idx dir

	type find_mtd_index >/dev/null 2>&1 || . /lib/functions.sh
	idx="$(find_mtd_index tp_data)"
	if [ -n "$idx" ] && ubiattach -m "$idx" -d "$TP_DATA_UBI" >/dev/null 2>&1; then
		dir="/tmp/tp_data.$$"
		mkdir -p "$dir"
		if mount -t ubifs -o ro "ubi$TP_DATA_UBI:tp_data" "$dir" 2>/dev/null; then
			tp_data_files "$dir" > "$AX6000_UNIT_TMP.$$"
			# the factory WiFi calibration, for lib/ax6000/wifi-cal.sh
			cp "$dir/radio_bk" "$AX6000_UNIT_TMP.radio_bk.$$" 2>/dev/null &&
				mv "$AX6000_UNIT_TMP.radio_bk.$$" "$AX6000_UNIT_TMP.radio_bk"
			umount "$dir"
			if [ -s "$AX6000_UNIT_TMP.$$" ]; then
				mv "$AX6000_UNIT_TMP.$$" "$AX6000_UNIT_TMP"
			else
				rm -f "$AX6000_UNIT_TMP.$$"
			fi
		fi
		rmdir "$dir"
		ubidetach -d "$TP_DATA_UBI" >/dev/null 2>&1
	fi
	# no MAC from tp_data: the backup copy's, if there is one
	if ! grep -q '^mac=' "$AX6000_UNIT_TMP" 2>/dev/null &&
	   [ -s "$AX6000_UNIT_BACKUP/default-mac" ]; then
		tp_data_files "$AX6000_UNIT_BACKUP" > "$AX6000_UNIT_TMP.$$" &&
			mv "$AX6000_UNIT_TMP.$$" "$AX6000_UNIT_TMP" &&
			tp_data_log "the unit's MAC and product data from the backup copy $AX6000_UNIT_BACKUP (none in tp_data)"
	fi
	[ -s "$AX6000_UNIT_TMP" ]
}

tp_data_collect() {
	[ -s "$AX6000_UNIT" ] && return 0
	[ -s "$AX6000_UNIT_TMP" ] || tp_data_read || return 1
	# / still read-only (preinit): answer from /tmp this time
	{ cp "$AX6000_UNIT_TMP" "$AX6000_UNIT.tmp" && mv "$AX6000_UNIT.tmp" "$AX6000_UNIT"; } 2>/dev/null ||
		AX6000_UNIT=$AX6000_UNIT_TMP
	return 0
}

# tp_data_get <mac|country|special_id|product_name>
tp_data_get() {
	tp_data_collect || return 1
	sed -n "s/^$1=//p" "$AX6000_UNIT" | head -n 1
}

# tp_data_radio_bk: the path of a copy of this unit's radio_bk (its factory
# WiFi calibration, see lib/ax6000/wifi-cal.sh). Read from tp_data on every
# boot and kept in /tmp only, so that settings restored from another unit never
# bring that unit's calibration along.
tp_data_radio_bk() {
	[ -s "$AX6000_UNIT_TMP.radio_bk" ] || tp_data_read > /dev/null 2>&1
	[ -s "$AX6000_UNIT_TMP.radio_bk" ] && echo "$AX6000_UNIT_TMP.radio_bk"
}

# tp_data_backup_radio_bk: the radio_bk of the backup copy, if there is one
tp_data_backup_radio_bk() {
	[ -s "$AX6000_UNIT_BACKUP/radio_bk" ] && echo "$AX6000_UNIT_BACKUP/radio_bk"
}
