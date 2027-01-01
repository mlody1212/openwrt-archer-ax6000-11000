#!/bin/sh
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
# Apply the port's patches to the OpenWrt feeds, after ./scripts/feeds update: every ax6000/feed-patches/<feed>/*.patch
# goes into feeds/<feed>. A patch that is already in stays as it is, so the script can run again.
# usage: ax6000/scripts/apply-feed-patches.sh
TOP=$(cd "$(dirname "$0")/../.." && pwd)
bad=0
for d in "$TOP"/ax6000/feed-patches/*/; do
	[ -d "$d" ] || continue
	feed=$(basename "$d")
	if [ ! -d "$TOP/feeds/$feed" ]; then
		echo "no feeds/$feed - run ./scripts/feeds update first"; bad=1; continue
	fi
	for p in "$d"*.patch; do
		[ -f "$p" ] || continue
		if git -C "$TOP/feeds/$feed" apply --check -R "$p" 2>/dev/null; then
			echo "already in  $feed/$(basename "$p")"
		elif git -C "$TOP/feeds/$feed" apply "$p"; then
			echo "applied     $feed/$(basename "$p")"
		else
			echo "FAILED      $feed/$(basename "$p")"; bad=1
		fi
	done
done
exit $bad
