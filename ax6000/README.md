# TP-Link Archer AX6000 v1 and Archer AX11000 v1 (Broadcom BCM4908) - OpenWrt port

This repository is upstream OpenWrt (main of 15 December 2026, Linux 6.18.67) with a port to the TP-Link Archer
AX6000 v1 and Archer AX11000 v1 on top. It is the latest reasonably stable state of the port. It holds
source code only: no images, and no vendor firmware, which is proprietary (Broadcom, TP-Link, Netgear) and comes from
the vendors' own downloads (`ax6000/FIRMWARE.md`).

This file says how to build and flash an image. The documentation will follow later; it will be based on the drivers
as they are merged into mainline Linux.

The driver for the Runner (the BCM4908's packet accelerator, RDP) is not in this version, so routing, NAT and Wi-Fi
traffic go through the CPU. It is on a branch of its own, `runner-experimental`: on a router in daily use the Runner
still stops now and then and has to be restarted by the driver, and the cause is not known.

The port was made for use in Denmark and tested there, so the Wi-Fi country is DK unless you change it ("Wi-Fi
country" below).

Tested on 22 December 2026 on one Archer AX6000 v1, with one Wi-Fi client (an Intel AX200) and a PC on LAN socket 1:
WPA2 on 2.4 and 5 GHz, up to 1.28 Gb/s at 160 MHz; WPA3 and WPA2/WPA3 mixed on 2.4 GHz; two networks on one radio; a
simulated radar; a client that moves from a LAN socket to Wi-Fi; LAN at 941 Mb/s. On 15 December the WAN linked at
2.5 Gb/s. Not tested on this version: the throughput of the 2.5G WAN and many clients at once.

The Archer AX11000 v1 was tried by a user on the version of 24 December 2026 (issue #4): installed with the TFTP
recovery and used as an access point with all three radios on. A night of torrents from one PC on channel 36 at 160
MHz went without a problem. The version of 30 December, which has the change to the PCIe windows, runs well there too,
with 160 MHz on channel 36 and NAT (issue #5).

Report problems with this port here, not to OpenWrt: OpenWrt does not support these routers.

## Firmware and rights

I have asked TP-Link and people at Broadcom about the firmware files. TP-Link says that they are Broadcom's proprietary
software (`ax6000/FIRMWARE.md`). I have no permission to pass them on, so they are not in this repository, and I do not
share images that contain them. A script takes the files from the vendors' own downloads instead.

I have also written to the Free Software Foundation (FSF), the Free Software Foundation Europe (FSFE) and the Software
Freedom Conservancy. The FSF and the FSFE answered. They did not give legal advice, but the FSF recommended asking the
copyright holders, and the FSFE recommended REUSE (https://reuse.software), a licence note for every file. I do both:
the port's own files in `ax6000/` follow REUSE.

The changes to the Linux kernel go to the public kernel mailing lists, where its maintainers review them. Some of them
are already in Linux.

If you hold the rights to something here and see a problem, please open an issue. I will fix it right away.

---

## Building

You need what OpenWrt's build system needs on a Linux host, about 45 GB of free disk space, and for the vendor
firmware `curl`, `unzip`, `tar`, `unsquashfs` (squashfs-tools) and binwalk 3 with ubi_reader and jefferson (binwalk
uses them for the UBI and JFFS2 file systems of TP-Link's images; checked with binwalk 3.1).

```sh
git clone <this repository> openwrt

# 1. vendor firmware: download it from the vendors into a directory of its own (about 3.1 GB; 46 MB more for the
#    Archer AX11000 v1) and unpack what the port needs
mkdir vendor && cd vendor
curl -f -g -L -O 'https://www.downloads.netgear.com/files/GDC/RAXE500/RAXE500-V1.2.14.114_2.0.67.zip'
curl -f -g -L -O 'https://static.tp-link.com/upload/firmware/2025/202508/20250827/ax6000v2-ax6000v1-up-ver1-4-3-P1[20250725-rel18118].zip'
curl -f -g -L -O 'https://static.tp-link.com/upload/gpl-code/2026/202611/20261109/GPL_AX6000v1.tar.gz'
curl -f -g -L -O 'https://static.tp-link.com/upload/gpl-code/2024/202405/20240517/GPL_Archer_BE900v2.tar.gz'
unzip -q RAXE500-V1.2.14.114_2.0.67.zip -d raxe500
# the RAXE500's root file system is a squashfs at byte 5525014 of its image
unsquashfs -q -o 5525014 -d raxe500/root raxe500/RAXE500-V1.2.14.114_2.0.67.chk etc/wlan/dhd/43684b0/rtecdc.bin
unzip -q 'ax6000v2-ax6000v1-up-ver1-4-3-P1[20250725-rel18118].zip' -d ax6000
binwalk -q -eM -C ax6000/unpacked ax6000/*.bin
mkdir gpl
tar xzf GPL_AX6000v1.tar.gz -C gpl --wildcards '*/rdp/projects/WL4908/firmware_bin/*' '*/bcm5499x_a0_firmware.h'
tar xzf GPL_Archer_BE900v2.tar.gz -C gpl --wildcards '*/blackfin_b0_firmware.bin'
#    Archer AX11000 v1 only:
curl -f -g -L -O 'https://static.tp-link.com/upload/firmware/2025/202509/20250905/ax11000v2-ax11000v1-up-ver2-2-1-P1[20250725-rel9119].zip'
unzip -q 'ax11000v2-ax11000v1-up-ver2-2-1-P1[20250725-rel9119].zip' -d ax11000
binwalk -q -eM -C ax11000/unpacked ax11000/*.bin
cd ../openwrt

# 2. put the vendor files into the tree. Each one is checked: EXACT is the tested file, VARIANT what TP-Link's
#    downloads give for the AX6000 cferam and the Wi-Fi NVRAM files (ax6000/FIRMWARE.md). Any other file is not
#    written, and the script ends with an error.
ax6000/scripts/extract-firmware.py --raxe500-rootfs ../vendor/raxe500 --ax6000-rootfs ../vendor/ax6000 \
	--ax6000-bootfs ../vendor/ax6000 --ax6000-gpl ../vendor/gpl --be900v2-gpl ../vendor/gpl
#    Archer AX11000 v1: add --ax11000-bootfs ../vendor/ax11000 --ax11000-rootfs ../vendor/ax11000 (its cferam and
#    Wi-Fi NVRAM; without the NVRAM its radios would start with the AX6000's settings)

# 3. feeds - feeds.conf.default carries "src-link ax6000 ../ax6000/feed"
./scripts/feeds update -a && ./scripts/feeds install -a
ax6000/scripts/apply-feed-patches.sh     # our patches to the feeds (ax6000/feed-patches/<feed>/), e.g. LuCI

# 4. configuration - base + dev + full + bt (Archer AX11000 v1: ax6000/profiles/ax11000.seed last)
cat ax6000/profiles/base.seed ax6000/profiles/dev.seed ax6000/profiles/full.seed ax6000/profiles/bt.seed > .config
make defconfig

# 5. build
make -j"$(nproc)"
```

Profiles (the headers of the files say more): `base` - device, firmware, LuCI with the board pages, Wi-Fi, USB;
`dev` - development and test tools (/dev/mem, iperf3, tcpdump...; meant to be left out for production, but an image
without it has not been tested); `full` - what the stock firmware offers on top (UPnP, NAT helpers, SQM, DDNS,
WireGuard, IGMP proxy); `bt` - Bluetooth; `ax11000` - last, switches the device to the AX11000 v1 (LAN 192.168.2.1).
In a tree that built the AX6000 before, run `make package/base-files/clean` first: `base-files` does not rebuild when
only the preinit address changes, and the image would keep the old one.

Image: `bin/targets/bcm4908/generic/openwrt-bcm4908-generic-tplink_archer-ax6000-v1-squashfs.bin`. The build also
makes images for the other boards of the target (other vendors' boards and the LAN 5-8 variants, see "2.5G WAN or
LAN 5-8" below); use the one for your board (Archer AX11000 v1: `...-tplink_archer-ax11000-v1-squashfs.bin`, made
only when its cferam is in the tree).

**Kernel size:** the CFE loads the kernel at 0x80000 and the device tree at 0xf00000, so the kernel in memory
(`_end` - `_text` of `vmlinux`, BSS included) must stay below 0xe80000; on 6.18 `CONFIG_LOG_BUF_SHIFT=18` keeps it at
0xda0000. A bigger kernel overwrites the device tree and the router stops right after the CFE, without a message.
Check it after adding kernel options:
`readelf -sW build_dir/target-*/linux-bcm4908_generic/linux-6.18.*/vmlinux | grep -E ' (_text|_end)$'`.

## 2.5G WAN or LAN 5-8

Port 7 of the switch in the BCM4908 leads either to the 2.5G WAN PHY or to a second switch, the BCM53134 behind
sockets 5-8. Without the Runner only one of them can carry traffic, and the device tree decides which at boot, so
every build makes three images for each board:

- `...-tplink_archer-ax6000-v1-squashfs.bin`: the 2.5G WAN and LAN sockets 1-4; sockets 5-8 carry no traffic.
- `...-tplink_archer-ax6000-v1-lan58-squashfs.bin`: LAN sockets 1-8, with 5-8 as one switched group (per-port VLANs
  in LuCI under Network, "Switch LAN5-8 (53134)"); the WAN moves to socket 1, at 1 Gb/s. Not tested on hardware yet.
- `...-tplink_archer-ax6000-v1-lan58dsa-squashfs.bin`: the same, with sockets 5-8 as separate ports `lan5`-`lan8`.
  Tested briefly on an earlier version.

The Archer AX11000 v1 has the same three (`...-tplink_archer-ax11000-v1...`). To change, flash the other image without
keeping the settings (`sysupgrade -n`): each variant's network setup is made at the first boot with a fresh
configuration.

There is no switch between them in software: with the driver of the Runner (branch `runner-experimental`) the 2.5G WAN
and LAN 5-8 work at the same time, so there is nothing to choose.

## Flashing

The first time, and to recover a router, flash it from the bootloader (CFE) over TFTP. Give the PC the address
192.168.0.66 (netmask 255.255.255.0) and serve the image from a TFTP server under the name `AX6000v1_tp_recovery.bin`
(Archer AX11000 v1: `AX11000v1_tp_recovery.bin`). Connect the PC to one of the LAN sockets 1-4, unplug the router's
power, hold Reset, plug the power back in and let Reset go after 5-10 seconds: the CFE fetches the file and writes it.
Later images can go in with `sysupgrade` from OpenWrt.

Do not run `apk upgrade` on the router. It takes the packages from OpenWrt's daily snapshots, and they do not fit an
image that was built earlier. To update, build a new image and flash it with `sysupgrade`.

From Windows, with Tftpd64, this has always worked for me. On Linux, three things can get in the way:

- The CFE repeats its request while the link comes back, so the TFTP server can get it twice. If the server answers both
  with a block size negotiation, the CFE gives up (`FW Recovery Fail.Err -22` on the serial console). dnsmasq needs
  `--tftp-no-blocksize`, `in.tftpd` from tftp-hpa needs `--refuse blksize`. Do not use atftpd (0.8.2): it still sends
  such an answer with `--no-blksize`.
- The CFE restarts the switch, and NetworkManager takes the address off the card when the link goes down, even one set by
  hand.
- A firewall has to let TFTP in, with ufw for example `ufw allow 69/udp`.

These commands, run as root, take care of the first two. CARD is the network card and FOLDER holds the image, readable
for all:

    nmcli device set CARD managed no
    ip addr flush dev CARD
    ip addr add 192.168.0.66/24 dev CARD
    ip link set CARD up
    dnsmasq --no-daemon --conf-file=/dev/null --port=0 --user=root --interface=CARD --bind-dynamic \
        --enable-tftp --tftp-no-blocksize --tftp-root=FOLDER

Afterwards `nmcli device set CARD managed yes` gives the card back.

First boot: 192.168.1.1 (Archer AX11000 v1: 192.168.2.1), root without a password, Wi-Fi off. To turn it on, set a key first (Network > Wireless > Edit), then press Enable.

## Bluetooth

At boot `/etc/init.d/ax6000-bt` gives the controller the LAN MAC as its address. Until it has done that, the controller
has the address from its firmware file, the same one on every unit. With `bluetoothd` there is nothing to do. A program
that opens `hci0` itself, such as a Bluetooth proxy, has to start after `ax6000-bt addr` has finished: while the
controller is in use, its address cannot be changed.

## Wi-Fi country

A fresh configuration gets the country DK, because the port was made and tested in Denmark. Anywhere else set your
own: after the first boot in LuCI or as `option country` in `/etc/config/wireless` (a country set by hand is kept),
or before building in `COUNTRY_OVERRIDE` in `target/linux/bcm4908/base-files/lib/ax6000/wifi-config.sh`. With
`COUNTRY_OVERRIDE` empty, the country comes from the router's factory data (`wlan_nvram`, else `tp_data`; not tested
on this version). If that holds no usable code (for example `EU`), no country is set: the kernel stays on the world
regulatory domain, and the Wi-Fi firmware keeps the country code `ALL` from its NVRAM file instead of a real country.
Set a country then.
