# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# This unit's MACs and factory WiFi calibration in the radio NVRAM (sourced, not run).
#
# The NVRAM of the firmware package comes from one development unit. Most of it
# belongs to the model and equals TP-Link's template in the stock image
# (antennas, front-end switching, power limits), but some keys are measured on
# every unit at the factory: the PA curves (pa2g*, pa5g* for 20/40/80/160 MHz),
# rpcal* and rxgainerr* - 46 on the Archer AX6000 v1, 70 on the AX11000 v1.
# TP-Link keeps them in the WLAN NVRAM and a copy in tp_data/radio_bk, which is
# still there when the WLAN NVRAM partition comes back erased, and which OpenWrt
# never writes (read-only in the DTS). radio_bk: a 20-byte header - "rado", the
# length of the data (u32 LE), the model (u32 LE: 0x60000001 on the AX6000 v1,
# 0x11000001 on the AX11000 v1), 1, ~crc32 of the data (u32 LE) - then
# N:key=value entries, each ending in NUL, with the sections numbered like ours.
#
# wifi_cal_apply builds the NVRAM from the image's copy under /rom plus this
# unit's values and replaces the one in /lib/firmware when the two differ. It
# runs in preinit after mount_root (lib/preinit/81_ax6000_wifi_cal); brcmfmac
# reads the NVRAM later, right after fwload-pending has served its firmware
# (init, START=05), so the first boot after a flash already uses the unit's own
# calibration. Only keys from the list below are taken, only for sections the
# NVRAM has, and never a MAC or the country. A unit whose tp_data has no valid
# radio_bk takes the one of a backup copy in /etc/ax6000-kalibracja (from a
# backup or a NAND dump, see lib/ax6000/tp-data.sh), checked the same way;
# without either the image's calibration stays. The kernel log says which one
# is in use.

WIFI_CAL_KEYS='pa2ga[0-3]|pa2g40a[0-3]|pa2g20ccka[0-3]|pa5ga[0-3]|pa5g40a[0-3]|pa5g80a[0-3]|pa5g160a[0-3]|rpcal2g|rpcal2gcore3|rpcal5gb[0-4]|rpcal5gb[0-4]core3|rxgainerr2ga[0-3]|rxgainerr5ga[0-3]'
# WIFI_CAL_ROOT: a prefix for every path, for tests on a PC (empty on the router)
WIFI_CAL_DONE="$WIFI_CAL_ROOT/tmp/ax6000-wifi-cal.done"

wifi_cal_log() {
	# preinit has no syslog yet; the kernel log reaches logread later
	echo "<5>ax6000-wifi-cal: $*" > /dev/kmsg 2>/dev/null || logger -t ax6000-wifi-cal "$*"
}

# wifi_cal_nvram <board>: the NVRAM file brcmfmac reads on this board. The
# AX11000 v1 ships its own file under the board-specific name; the AX6000 v1
# one is a symlink to the generic file, which is the one replaced.
wifi_cal_nvram() {
	local f="$WIFI_CAL_ROOT/lib/firmware/brcm/brcmfmac43684-pcie.$1.txt"

	if [ -f "$f" ] && [ ! -L "$f" ]; then
		echo "$f"
	else
		echo "$WIFI_CAL_ROOT/lib/firmware/brcm/brcmfmac43684-pcie.txt"
	fi
}

# wifi_cal_radio_bk <radio_bk> <model> <out>: the listed N:key=value entries of
# a radio_bk whose header, model (upper 16 bits, e.g. 6000) and checksum check
# out, into <out>; otherwise prints why it is not used and fails
wifi_cal_radio_bk() {
	local f="$1" model="$2" out="$3" size len sum crc

	[ "$(head -c 4 "$f" 2>/dev/null)" = rado ] || { echo "no radio_bk header"; return 1; }
	size=$(wc -c < "$f")
	len=$(hexdump -v -s 4 -n 4 -e '1/4 "%u"' "$f")
	[ -n "$len" ] && [ "$len" -gt 0 ] && [ $((len + 20)) -le "$size" ] ||
		{ echo "radio_bk data length $len does not fit"; return 1; }
	[ "$(hexdump -v -s 10 -n 2 -e '1/2 "%04x"' "$f")" = "$model" ] ||
		{ echo "radio_bk of another model"; return 1; }
	sum=$(hexdump -v -s 16 -n 4 -e '1/4 "%08x"' "$f")
	# gzip ends its output with the CRC-32 of the input (u32 LE)
	crc=$(tail -c +21 "$f" | head -c "$len" | gzip -c | tail -c 8 | hexdump -v -n 4 -e '1/4 "%08x"')
	[ -n "$crc" ] && [ "$(printf '%08x' $((0x$crc ^ 0xffffffff)))" = "$sum" ] ||
		{ echo "radio_bk checksum mismatch"; return 1; }
	tail -c +21 "$f" | head -c "$len" | tr '\0' '\n' |
		grep -E "^[1-3]:($WIFI_CAL_KEYS)=[-0-9A-Fa-fx,]{1,200}\$" > "$out"
	[ -s "$out" ] || { echo "no calibration in radio_bk"; return 1; }
}

# wifi_cal_macs <nvram> <base MAC>: this unit's N:macaddr lines for the
# sections the NVRAM has - 5 GHz base - 2, 2.4 GHz base - 1, the AX11000's third
# radio base - 3, as the stock firmware numbers them
wifi_cal_macs() {
	local nvram="$1" base n off

	base="$(macaddr_canonicalize "$2")"
	[ -n "$base" ] || return 0
	for n in 1 2 3; do
		grep -q "^$n:macaddr=" "$nvram" || continue
		case "$n" in
		1) off=-2 ;;
		2) off=-1 ;;
		3) off=-3 ;;
		esac
		echo "$n:macaddr=$(macaddr_add "$base" "$off" | tr 'a-f' 'A-F')"
	done
}

# wifi_cal_merge <nvram> <values> <out>: <nvram> with the value of every key
# listed in <values> (keys the NVRAM lacks are not added); prints how many
# calibration values changed
wifi_cal_merge() {
	awk -v vals="$2" -v out="$3" '
		BEGIN {
			while ((getline l < vals) > 0) {
				i = index(l, "=")
				if (i > 1)
					v[substr(l, 1, i - 1)] = substr(l, i + 1)
			}
		}
		{
			i = index($0, "=")
			k = i > 1 ? substr($0, 1, i - 1) : ""
			if (k != "" && (k in v)) {
				if (substr($0, i + 1) != v[k] && k !~ /:macaddr$/)
					n++
				print k "=" v[k] > out
			} else
				print > out
		}
		END { print n + 0 }' "$1"
}

# wifi_cal_build <dir>: <dir>/nvram = the image's NVRAM with this unit's MACs
# and calibration; sets WIFI_CAL_NVRAM (the file brcmfmac reads),
# WIFI_CAL_CHANGED (how many calibration values differ from the image's),
# WIFI_CAL_SRC (where this unit's calibration came from, with WIFI_CAL_NOTE
# about tp_data when that is the backup copy) and WIFI_CAL_WHY (why the image's
# calibration stays, empty if it does not). Fails on boards without this NVRAM.
wifi_cal_build() {
	local tmp="$1" board model src radio_bk backup why bwhy

	board="$(cat "$WIFI_CAL_ROOT/tmp/sysinfo/board_name" 2>/dev/null)"
	case "$board" in
	tplink,archer-ax6000-v1) model=6000 ;;
	tplink,archer-ax11000-v1) model=1100 ;;
	*) return 1 ;;
	esac
	WIFI_CAL_NVRAM="$(wifi_cal_nvram "$board")"
	src="$WIFI_CAL_ROOT/rom${WIFI_CAL_NVRAM#$WIFI_CAL_ROOT}"
	[ -f "$src" ] || src="$WIFI_CAL_NVRAM"
	[ -f "$src" ] || return 1

	. "$WIFI_CAL_ROOT/lib/functions/system.sh"
	. "$WIFI_CAL_ROOT/lib/ax6000/tp-data.sh"
	wifi_cal_macs "$src" "$(tp_data_get mac)" > "$tmp/values"
	WIFI_CAL_SRC= WIFI_CAL_NOTE= WIFI_CAL_WHY=
	radio_bk="$(tp_data_radio_bk)"
	if [ -n "$radio_bk" ] && why="$(wifi_cal_radio_bk "$radio_bk" "$model" "$tmp/cal")"; then
		WIFI_CAL_SRC="tp_data/radio_bk"
	else
		[ -n "$radio_bk" ] || why="no radio_bk in tp_data"
		backup="$(tp_data_backup_radio_bk)"
		if [ -n "$backup" ] && bwhy="$(wifi_cal_radio_bk "$backup" "$model" "$tmp/cal")"; then
			WIFI_CAL_SRC="the backup copy $backup"
			WIFI_CAL_NOTE="tp_data: $why"
		else
			WIFI_CAL_WHY="$why${backup:+; backup copy $backup: $bwhy}"
		fi
	fi
	[ -n "$WIFI_CAL_SRC" ] && cat "$tmp/cal" >> "$tmp/values"
	WIFI_CAL_CHANGED="$(wifi_cal_merge "$src" "$tmp/values" "$tmp/nvram")"
	[ -s "$tmp/nvram" ]
}

wifi_cal_apply() {
	local tmp

	tmp="$(mktemp -d "$WIFI_CAL_ROOT/tmp/wifi-cal.XXXXXX")" || return 0
	if wifi_cal_build "$tmp"; then
		if ! cmp -s "$tmp/nvram" "$WIFI_CAL_NVRAM"; then
			{ cp "$tmp/nvram" "$WIFI_CAL_NVRAM.new" && mv "$WIFI_CAL_NVRAM.new" "$WIFI_CAL_NVRAM"; } 2>/dev/null ||
				WIFI_CAL_WHY="${WIFI_CAL_WHY:+$WIFI_CAL_WHY, }$WIFI_CAL_NVRAM is not writable"
		fi
		if [ -z "$WIFI_CAL_WHY" ]; then
			wifi_cal_log "this unit's calibration from $WIFI_CAL_SRC ($(wc -l < "$tmp/cal") values, $WIFI_CAL_CHANGED differ from the image's)${WIFI_CAL_NOTE:+; $WIFI_CAL_NOTE}"
		else
			wifi_cal_log "the image's calibration: $WIFI_CAL_WHY"
		fi
		: > "$WIFI_CAL_DONE"
	fi
	rm -rf "$tmp"
}

# wifi_cal_status: says which calibration the radios got at this boot, read-only
wifi_cal_status() {
	local tmp ret=0

	tmp="$(mktemp -d "$WIFI_CAL_ROOT/tmp/wifi-cal.XXXXXX")" || return 1
	if ! wifi_cal_build "$tmp"; then
		echo "no BCM43684 NVRAM of this board"
		ret=1
	elif [ -n "$WIFI_CAL_WHY" ]; then
		echo "the image's calibration: $WIFI_CAL_WHY"
		ret=1
	elif cmp -s "$tmp/nvram" "$WIFI_CAL_NVRAM"; then
		echo "this unit's calibration from $WIFI_CAL_SRC: $(wc -l < "$tmp/cal") values, $WIFI_CAL_CHANGED of them differ from the image's${WIFI_CAL_NOTE:+ ($WIFI_CAL_NOTE)}"
	else
		echo "$WIFI_CAL_NVRAM does not carry this unit's calibration yet; it is rebuilt at the next boot"
		ret=1
	fi
	rm -rf "$tmp"
	return $ret
}
