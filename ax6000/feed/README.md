# The "ax6000" feed - own packages of the TP-Link Archer AX6000 v1 port

The port's LuCI pages (and tools) as **separate packages** - they change nothing in LuCI itself (the `feeds/luci`
checkout stays untouched). Hooked in like any external feed:

    src-link ax6000 /path/to/this/feed

in the OpenWrt tree's `feeds.conf` (this tree's `feeds.conf.default` already has `src-link ax6000 ../ax6000/feed`),
then
`./scripts/feeds update ax6000 && ./scripts/feeds install -p ax6000 -a`.

| package | LuCI page | what it does |
|---|---|---|
| `luci-app-ports` | Network → Ports | port panel, port settings as on a TL-SG108E, statistics; carries the backend `/usr/sbin/ax6000-ports` |
| `luci-app-bcm53134` | Network → Switch LAN5-8 (53134) | per-port VLANs on the second switch (LAN5–8) |
| `luci-app-ledcenter` | System → LEDs (AX6000) | LED colours/animations for the system states, current state |
| `luci-app-buttons` | System → Buttons | actions of the physical buttons |
| `luci-app-thermal` | System → Temperature | temperatures of the SoC, the WiFi radios and the WAN PHY |
| `luci-app-rejestrator` | Status → Long-run logger | the long-run logger's page: status with the load now, a live terminal-like view of its events and log, sharing the logs on the LAN for 5 minutes (a page with the files and `.tar.gz` archives packed while they download), the summary of the day, start/stop, safe removal of the stick, settings; helpers `/usr/libexec/luci-rejestrator` (read) and `luci-rejestrator-ctl` (actions) |
| `ax6000-rejestrator` | — (service) | the long-run logger itself (until 2026-10-03 in the bcm4908 base-files): per day on a USB stick the system log, events with the load of that moment, `load.csv` (load, traffic, WiFi, connections - numbers only), ping, WiFi clients by alias, a summary setting every problem against the load before it; MAC/IP addresses hidden by default. First install over a base-files copy: `apk add --force-overwrite` |
| `luci-app-guest` | Network → Guest network | the guest network on one page (WiFi 2.4/5 GHz, 192.168.3.0/24, DHCP, firewall to WAN only, isolation); BSSID from the main network's address block; state from `/usr/sbin/ax6000-guest` |
| `luci-app-wifiband` | Network → WiFi band pinning | per-device band pinning: keep chosen devices on 2.4 or 5 GHz under one network name - asked to move with 802.11v first, then refused on the other band; a form for `/etc/config/wifiband` (on/off, refresh interval, devices with MAC addresses picked from the known hosts); the work is done by `ax6000-bandpin` and the `wifiband` service of the board |
| `led-ax6000` | — (service) | driver of the RGB LED (i2c chip @0x10: state → byte), monitor of the system states; in the feed since 2026-09-29, before that `package/led-ax6000` |
| `kmod-bcm4908-pvtmon` | — (kernel module) | SoC temperature through the PMC mailbox (`bcm_pmb_get_pvt`, patch 746); in the feed since 2026-09-29, before that `package/kmod-bcm4908-pvtmon` |
| `brcm-iovar` | — (CLI tool) | any iovar of Broadcom FullMAC firmware through the brcmfmac nl80211 vendor command (no libnl); `ax6000-rrm` keeps the 802.11k neighbor lists with it; `getbuf` for iovars with parameters (1.1.0) |
| `ax6000-dfs-skaner` | — (service) | 5 GHz channel analysis around radar detections: scans the band every few minutes with the router's own access point and keeps two hours of results in RAM; after a radar detection it saves the half hour before, scans every minute for an hour and writes a report (which neighbouring networks shared the radar's channels, which left and when, which came back); `ax6000-dfs-skaner teraz` prints the channel occupancy now. A scan is refused while a background CAC runs (zero-wait DFS); 1.1.0 recognises that and retries (2026-10-17) |
| `ax6000-lan-cake` | — (`ax6000-lan-cake on`) | optional cake (SQM, towards the device) on every LAN port at 98.5 % of its link speed: the switch drops about 1 % of the frames the router sends to a LAN port at full speed; with cake the queue moves into Linux - no drops, about 2 % less speed, about 0.9 of a CPU core per port at 1 Gb/s. Off by default |
| `ax6000-ochrona` | — (service, `/etc/config/ax6000-ochrona`) | attack protection like the stock firmware's: the switch's DoS filter (kernel patch 778: IP LAND, TCP same-port, TCP NULL/XMAS/SYN+FIN scans, short TCP headers, TCP fragment errors dropped in hardware), ping from the WAN ignored, ping and new UDP flows limited per address (firewall4). Everything off by default |

`brcm-iovar` is a plain C package (`src/` + `Build/Compile` with the target compiler). The firmware packages
(`bcm43684-`, `bcm20704-`, `bcm5499x-firmware`) stay in the tree (`package/firmware/`) - they carry vendor blobs.

**Moving a package from the tree into this feed (2026-09-29):** first copy it into the feed and run
`./scripts/feeds install -f -p ax6000 <package>`, only then remove the old directory and run `make defconfig`. In the
other order `scripts/feeds` refreshes `.config` (oldconfig) before it knows the new place, and the package's symbol
drops out of `.config`.

The applications include `$(TOPDIR)/feeds/luci/luci.mk` (the usual way for LuCI applications outside the LuCI
repository), so the `luci` feed must be installed. Versions (`PKG_VERSION`) are explicit - raise them with every
change, or the package manager will not see the update.
