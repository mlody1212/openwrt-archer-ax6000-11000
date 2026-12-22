# Vendor firmware used by the port (not in this repository)

These files are proprietary and are not redistributed here. `ax6000/scripts/extract-firmware.py` makes them from the
vendors' own downloads ("Rebuilding the files from the vendors' downloads" below; the commands are in
`ax6000/README.md`). Three of them then differ from the tested files listed here, which came from one unit.
`ax6000/scripts/install-firmware.sh <dir>` copies them from a directory with the tree's layout, but only when every
file has the hash listed below, so it serves only for a copy of the tested files.

| Path in the tree | Size (B) | SHA-256 (start) | What and where it comes from |
|---|---|---|---|
| `package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.bin` | 2627588 | `b9caeefda409b7a4` | BCM43684 firmware 17.10.188.75 (r811021), release build of 2025-05-16, from the Netgear RAXE500 firmware V1.2.14.114: `/etc/wlan/dhd/43684b0/rtecdc.bin`. Default since 2026-09-27; needs patches 722, 725, 726, 728, 729 and 742 (country E0). |
| `package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.multidev.txt` | 13676 | `07295ba6d04e9409` | AX6000 v1 NVRAM for both radios in one file (section `1:` 5 GHz, `2:` 2.4 GHz), made from the TP-Link stock NVRAM. Holds the MAC addresses of the unit it came from; at every boot the image puts in each unit's own (from `tp_data`, `lib/ax6000/wifi-cal.sh`). |
| `package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.ax11000.multidev.txt` | 23001 | `a701728970150013` | AX11000 v1 NVRAM for three radios: the test unit's own calibration - the stock firmware's `/data/.kernel_nvram.setting` from the unit's NAND dump - in brcmfmac's multi-device form, built by `ax6000/scripts/ax11000-nvram.py --unit`. Carries that unit's MACs (rewritten from `tp_data` at every boot on another unit); another unit's radios are best served by its own `.kernel_nvram.setting`. From the vendor's download, `extract-firmware.py --ax11000-bootfs --ax11000-rootfs` makes it from TP-Link's board template instead (VARIANT, below). |
| `package/firmware/bcm5499x-firmware/files/bcm5499x-b0.bin` | 294708 | `026408a3ba8c290a` | BCM54991E ("Blackfin") B0 PHY firmware 2.3.3 from the Broadcom SDK 5.04L04 in the TP-Link Archer BE900 v2 GPL release (`blackfin_b0_firmware.bin`), converted to big-endian 32-bit words (the order the driver streams). |
| `package/firmware/bcm5499x-firmware/files/bcm5499x-a0.bin` | 294504 | `c2d79d350d417f9f` | Blackfin A0 firmware 0.2.4: array `bcm5499x_a0_firmware` of the AX6000 v1 GPL code (the same in its releases of 2019 and 2026-11). |
| `package/firmware/bcm20704-firmware/files/BCM.tplink,archer-ax6000-v1.hcd` | 15507 | `9445a56f64114dd3` | BCM20704 Bluetooth patch RAM: `/etc/bluetooth/firmware.hcd` of the TP-Link stock root filesystem. |
| `package/firmware/bcm4908-runner-firmware/files/wl4908_runner_fw_{a,b,c,d}.bin` | 4 x 32768 | see `firmware-runner.sha256` | not in this repository and never in an image: Runner (RDP WL4908) microcode 2.5.0.225304, the stock firmware's, for the two main and two pico cores, converted from the `firmware_bin/*.c` arrays of the AX6000 v1 GPL code of 2026-11. On a router: `runner-microcode.py` (below); into a tree: `extract-firmware.py --ax6000-gpl`. |
| `package/firmware/bcm4908-runner-firmware/files/wl4908_runner_pred_{a,b,c,d}.bin` | 4 x 1024 | see `firmware-runner.sha256` | Runner prediction tables, same source and same way. |
| `package/kernel/bcm63xx-cfe/files/tplink,archer-ax6000-v1/cferam.000` | 457124 | `944b7112c25b9cd4` | CFE RAM stage from the test unit's bootfs (`cferam.008`, CFE built 2025-04-24); the same as in the OEM firmware 1.4.3-P1 except the 13-byte build-date banner. |
| `package/kernel/bcm63xx-cfe/files/tplink,archer-ax11000-v1/cferam.000` | 458596 | `df14f03cebff130d` | CFE RAM stage from the bootfs of the AX11000 v1 OEM firmware 2.2.1 (2025-07-25). |

## The Runner's microcode on a running router

An image built with `ax6000/profiles/runner.seed` carries the driver of the Runner (`kmod-bcm4908-rdp`) but not its
microcode. Without it the router works
as one without the Runner: the WAN socket on the switch, everything forwarded by the CPU, sockets 5-8 off. To turn
the Runner on, make the microcode from TP-Link's own GPL code and put it on the router:

```sh
# TP-Link's GPL code of the Archer AX6000 v1 of 2026-11 (GPL_AX6000v1.tar.gz), from the GPL Code tab of
# https://www.tp-link.com/us/support/download/archer-ax6000/v1/ (not on the European pages), unpacked
ax6000/scripts/runner-microcode.py --gpl <unpacked GPL code> --router 192.168.1.1
# then restart the router
```

Only the GPL code of 2026-11 fits this driver: the one of 2019 (`Archer_AX6000v1_GPL_code.tar.gz`) has other
microcode (2.5.0.199368), and the script refuses it. The script needs only Python 3 and `ssh`. It converts the eight arrays, checks each file against the hashes the
port was tested with, copies them to `/lib/firmware/rdp/` and adds that directory to `/etc/sysupgrade.conf`, so the
files stay through upgrades that keep the settings. `--out <dir>` instead of `--router` writes the files for
copying by hand; `--remove` takes them off the router again. At the next start the driver loads them, the Runner
takes the WAN socket over and LuCI shows it under Network -> Runner.

## Licensing, in short

- TP-Link's answer of November 2026 (AX6000 v1): the NVRAM template (`nvram.nvm`), the cferam, the Bluetooth patch
  file, the Runner microcode and the BCM54991E firmware are, in its words, "provided by Broadcom as separate
  proprietary software". They are not under the GPL and not part of the Corresponding Source of TP-Link's GPL code;
  their use and distribution are subject to Broadcom's licence agreements. A binary inside a vendor's GPL tarball is
  not by itself a licence to redistribute it. The device tree sources of TP-Link's GPL code are under GPL v2.
- BCM43684 firmware: a Broadcom binary from Netgear's firmware; no redistribution licence is known. Not in
  linux-firmware.
- NVRAM files: board data from the vendor firmware; the AX6000 file also carries one unit's MAC addresses.
- cferam: not in this repository; an image built from the port carries it in its boot file system, as OpenWrt's
  images carry the vendor files of its `bcm63xx-cfe` repository for other boards.
- In an image: an image built from the port carries every file of the table above except the eight Runner files, and
  of the two cferam files only its own board's. The cferam goes into the boot file system, the rest into
  `/lib/firmware`, the AX11000 NVRAM only when it is in the tree (the BCM20704 file with the `bt` or `full` profile). No
  licence from Broadcom is known for them.
- Runner microcode: the port's build never puts it into an image; `runner-microcode.py` makes it from TP-Link's GPL
  code on the user's PC.

## Rebuilding the files from the vendors' downloads

`ax6000/scripts/extract-firmware.py` takes the vendors' downloads, already unpacked, finds each file, applies the
conversion and writes it to its path in the tree, then compares it with `ax6000/firmware.sha256` and
`ax6000/firmware-runner.sha256`. Checked on 2026-12-16 with every download fetched again from the vendors' servers
and unpacked as `ax6000/README.md` says: **13 of the 16 files come out byte for byte (EXACT)**. The AX6000 cferam
comes out as the OEM file (VARIANT: same code, another 13-byte build date; this OEM cferam is the one that starts the
kernels on a unit, from its stock bank), and both Wi-Fi NVRAM files come from TP-Link's board templates (VARIANT, see
below). The script knows the hashes of these three VARIANTs as TP-Link's downloads give them, and writes no file that
matches neither list.

| Download (unpack it first) | Option | Gives |
|---|---|---|
| Netgear RAXE500 firmware V1.2.14.114 (`RAXE500-V1.2.14.114_2.0.67.zip`): unzip; the root file system is a squashfs at byte 5525014 of the `.chk` (`unsquashfs -o 5525014`; binwalk 3 needs sasquatch for it) | `--raxe500-rootfs <root fs>` | `brcmfmac43684-pcie.bin` = `/etc/wlan/dhd/43684b0/rtecdc.bin` |
| TP-Link Archer AX6000 v1 firmware 1.4.3-P1 (`ax6000v2-ax6000v1-up-ver1-4-3-P1[20250725-rel18118].zip`): the root file system (UBI -> UBIFS) and the bootfs (JFFS2); unzip, then `binwalk -eM` unpacks both | `--ax6000-rootfs <root fs>`, `--ax6000-bootfs <bootfs>` | the `.hcd` (`/etc/bluetooth/firmware.hcd`); cferam (VARIANT); with both options the Wi-Fi NVRAM (VARIANT): the bootfs `nvram.nvm` plus `init_nvram_phy_ed_thresh()` of `/lib/wifi/tplink_brcm.sh` |
| TP-Link Archer AX6000 v1 GPL code of 2026-11 (`GPL_AX6000v1.tar.gz`, SDK 5.02L.05HNDrc35; GPL Code tab of the US download page) | `--ax6000-gpl <dir>` | `bcm5499x-a0.bin` (array `bcm5499x_a0_firmware`, 32-bit words big-endian); the 8 Runner files (`rdp/projects/WL4908/firmware_bin`: `firmware_binary_X` 32-bit big-endian, `firmware_predict_X` 16-bit little-endian) |
| TP-Link Archer AX11000 v1 GPL code of 2026-11 (`GPL_AX11000v1.tar.gz`) | `--ax11000-gpl <dir>`, instead of `--ax6000-gpl` | the same files: its `bcm5499x_a0_firmware.h` and `rdp/projects/WL4908/firmware_bin` are byte for byte those of the AX6000 v1 GPL code of 2026-11 |
| TP-Link Archer BE900 v2 GPL code (`GPL_Archer_BE900v2.tar.gz`, SDK 5.04L04) | `--be900v2-gpl <dir>` | `bcm5499x-b0.bin` = `bcmdrivers/opensource/phy/firmware/blackfin_b0_firmware.bin` with the byte order of every 32-bit word reversed |
| TP-Link Archer AX11000 v1 firmware 2.2.1 (`ax11000v2-ax11000v1-up-ver2-2-1-P1[20250725-rel9119].zip`): its bootfs (JFFS2) and root file system (UBI -> UBIFS), unpacked like the AX6000's | `--ax11000-bootfs <bootfs>`, `--ax11000-rootfs <root fs>` | the AX11000 cferam; with both options the AX11000 Wi-Fi NVRAM (VARIANT): the bootfs `nvram.nvm` plus `init_nvram_ax11000_only()` of `/lib/wifi/tplink_brcm.sh`, by `ax11000-nvram.py` |

```sh
ax6000/scripts/extract-firmware.py --raxe500-rootfs ... --ax6000-rootfs ... --ax6000-bootfs ... \
    --ax6000-gpl ... --be900v2-gpl ... --ax11000-bootfs ... --ax11000-rootfs ...    # writes into this tree
```

NVRAM: the AX6000 file is the stock NVRAM (`nvram.nvm` of the stock bootfs and the unit's own calibration) in
brcmfmac's multi-device form (`devpathN=pcie/N/1/`, keys prefixed `N:`), with one unit's MACs. `extract-firmware.py`
makes it from the template and the ED thresholds of the stock: the same 309 + 126 keys, differing only in the MACs
and the unit's factory calibration (PA curves, `rpcal*`), which the image replaces at every boot with each unit's
own from `tp_data/radio_bk` (`lib/ax6000/wifi-cal.sh`) and its MACs from `tp_data`. The AX11000 file is
made by `ax6000/scripts/ax11000-nvram.py` from a unit's `/data/.kernel_nvram.setting` (the Broadcom
DATA partition at 0x1fb00000 of its NAND) with `--unit`, or from the stock 2.2.1 board template without it;
`extract-firmware.py --ax11000-bootfs --ax11000-rootfs` runs it on the template, after the AX6000 file, from which it
takes a few keys. Unlike the AX6000 pair, this template file and the tested AX11000 file (one unit's own) differ not
only in that unit's MACs and calibration but also in 93 power offsets (`pdoffset*`, `mcsbw*po`), which the image does
not replace at boot, and the template has no `dis_ch_grp` (the channel groups a 5 GHz radio leaves out, which the
stock firmware sets at run time in `wifi_basic_config()`). No AX11000 image with the template file has been flashed
yet.
