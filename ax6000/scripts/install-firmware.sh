#!/bin/sh
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# Put the vendor firmware files into this tree - they are not part of the repository (ax6000/FIRMWARE.md) - and
# check each one against ax6000/firmware.sha256. The source is a checkout of the private firmware repository or
# any directory with the tree's layout: <dir>/package/... or <dir>/tree/package/...
# A file that is missing or has another hash is not copied, and the script ends with an error.
# usage: ax6000/scripts/install-firmware.sh <directory>
TOP=$(cd "$(dirname "$0")/../.." && pwd)
SRC=${1:?"usage: $0 <firmware directory, e.g. a checkout of the firmware repository>"}
[ -d "$SRC/tree/package" ] && SRC=$SRC/tree
[ -d "$SRC/package" ] || { echo "no package/ directory in $SRC"; exit 1; }

bad=0
while read -r sum path; do
	case "$sum" in ''|\#*) continue ;; esac
	if [ ! -f "$SRC/$path" ]; then
		echo "MISSING   $path"; bad=1; continue
	fi
	if [ "$(sha256sum "$SRC/$path" | cut -d' ' -f1)" != "$sum" ]; then
		echo "DIFFERENT $path (SHA-256 does not match)"; bad=1; continue
	fi
	mkdir -p "$TOP/$(dirname "$path")" && cp "$SRC/$path" "$TOP/$path" || { bad=1; continue; }
	echo "ok        $path"
done < "$TOP/ax6000/firmware.sha256"

if [ "$bad" != 0 ]; then
	echo "some firmware files are missing or differ (above) - the packages that need them will not build as tested"
	exit 1
fi
echo "all firmware files in place"
