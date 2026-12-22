#!/bin/sh
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# prepare-gpl.sh <RDP_GPL> <package directory> <build directory>
#
# Broadcom's files are not in this repository. This takes the ones the driver needs (gpl-files.txt) from the
# unpacked GPL code of TP-Link's Archer AX6000 v1 of November 2026 into <build directory>/gpl, checks each against
# its SHA-256 and applies the changes of this port: one macro renamed, then gpl-patches/*.patch.
set -e
src="$1"; pkg="$2"; out="$3/gpl"

[ -d "$src/rdp/projects/WL4908/target/bdmf" ] || {
	echo "bcm4908-rdp: no GPL code under $src: unpack TP-Link's AX6000 v1 GPL code of 2026-11 there (package/kernel/bcm4908-rdp/README.md)" >&2
	exit 1
}
rm -rf "$out"
mkdir -p "$out"
grep -v '^#' "$pkg/gpl-files.txt" | while read -r sum path; do
	[ -f "$src/$path" ] || { echo "bcm4908-rdp: $path is not in the GPL code: another release?" >&2; exit 1; }
	[ "$(sha256sum < "$src/$path" | cut -d' ' -f1)" = "$sum" ] ||
		{ echo "bcm4908-rdp: $path differs from the release of 2026-11" >&2; exit 1; }
	cp "$src/$path" "$out/"
done
chmod -R u+w "$out"
# FIELD_GET of three arguments would hide the kernel's one of linux/bitfield.h
for f in access_macros.h rdd_data_structures.h rdd_data_structures_auto.h; do
	sed 's/\([^A-Za-z0-9_]\)FIELD_GET\([^A-Za-z0-9_]\)/\1RDP_FIELD_GET\2/g' "$out/$f" > "$out/$f.new"
	mv "$out/$f.new" "$out/$f"
done
for p in "$pkg"/gpl-patches/*.patch; do
	patch -s -p1 -d "$out" < "$p"
done
