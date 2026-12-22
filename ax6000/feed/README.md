# The "ax6000" feed - own packages of the TP-Link Archer AX6000 v1 and Archer AX11000 v1 port

The port's LuCI pages and tools as separate packages: they change nothing in LuCI itself (the `feeds/luci` checkout
stays untouched). This tree's `feeds.conf.default` already has `src-link ax6000 ../ax6000/feed`. In another OpenWrt
tree, add

    src-link ax6000 /path/to/this/feed

to `feeds.conf`, then run `./scripts/feeds update ax6000 && ./scripts/feeds install -p ax6000 -a`.

| package | LuCI page | what it does |
|---|---|---|
| `luci-app-ports` | Network → Ports | port panel, port settings as on a TL-SG108E, statistics; carries the backend `/usr/sbin/ax6000-ports` |
| `luci-app-runner` | Network → Runner | the Runner (hardware NAT): its state, the restarts by its watchdog and why, its settings; needs `kmod-bcm4908-rdp` |
| `luci-app-bcm53134` | Network → Switch LAN5-8 (53134) | per-port VLANs on the second switch (LAN5–8) |
| `luci-app-ledcenter` | System → LEDs (AX6000) | LED colours/animations for the system states, current state |
| `luci-app-buttons` | System → Buttons | actions of the physical buttons |
| `luci-app-thermal` | System → Temperature | temperatures of the SoC, the Wi-Fi radios and the WAN PHY |
| `luci-app-rejestrator` | Status → Long-run logger | the long-run logger's page: status with the load now, a live terminal-like view of its events and log, sharing the logs on the LAN for 5 minutes (a page with the files and `.tar.gz` archives packed while they download), the summary of the day, start/stop, safe removal of the stick, settings; helpers `/usr/libexec/luci-rejestrator` (read) and `luci-rejestrator-ctl` (actions) |
| `ax6000-rejestrator` | — (service) | the long-run logger itself: per day on a USB stick the system log, events with the load of that moment, `load.csv` (load, traffic, Wi-Fi, connections - numbers only), ping, Wi-Fi clients by alias, a summary setting every problem against the load before it; MAC/IP addresses hidden by default |
| `luci-app-guest` | Network → Guest network | the guest network on one page (Wi-Fi 2.4/5 GHz, 192.168.3.0/24, DHCP, firewall to WAN only, isolation); BSSID from the main network's address block; state from `/usr/sbin/ax6000-guest` |
| `luci-app-wifiband` | Network → WiFi band pinning | per-device band pinning: keep chosen devices on 2.4 or 5 GHz under one network name - asked to move with 802.11v first, then refused on the other band; a form for `/etc/config/wifiband` (on/off, refresh interval, devices with MAC addresses picked from the known hosts); the work is done by `ax6000-bandpin` and the `wifiband` service of the board |
| `led-ax6000` | — (service) | driver of the RGB LED (i2c chip @0x10: state → byte), monitor of the system states |
| `kmod-bcm4908-pvtmon` | — (kernel module) | SoC temperature through the PMC mailbox (`bcm_pmb_get_pvt`, patch 746) |
| `brcm-iovar` | — (CLI tool) | any iovar of Broadcom FullMAC firmware through the brcmfmac nl80211 vendor command (no libnl); `ax6000-rrm` keeps the 802.11k neighbor lists with it; `getbuf` for iovars with parameters |
| `ax6000-dfs-skaner` | — (service) | 5 GHz channel analysis around radar detections: scans the band every half hour with the router's own access point and keeps two hours of results in RAM; after a radar detection it saves the last scans before it, scans every 5 minutes for an hour and writes a report (which neighbouring networks shared the radar's channels, which left and when, which came back). The verdict - did the neighbours leave too, or only we - also goes to the system log without their names, so the long-run logger keeps it; `ax6000-dfs-skaner teraz` prints the channel occupancy now. No scan is asked for while a CAC runs, the background one of zero-wait DFS included, and a scan the firmware refuses is tried again later |
| `ax6000-lan-cake` | — (`ax6000-lan-cake on`) | optional cake (SQM, towards the device) on every LAN port at 98.5 % of its link speed: the switch drops about 1 % of the frames the router sends to a LAN port at full speed; with cake the queue moves into Linux - no drops, about 2 % less speed, about 0.9 of a CPU core per port at 1 Gb/s. Off by default |
| `ax6000-ochrona` | — (service, `/etc/config/ax6000-ochrona`) | attack protection like the stock firmware's: the switch's DoS filter (kernel patch 778: IP LAND, TCP same-port, TCP NULL/XMAS/SYN+FIN scans, short TCP headers, TCP fragment errors dropped in hardware), ping from the WAN ignored, ping and new UDP flows limited per address (firewall4). Everything off by default |

`brcm-iovar` is a plain C package (`src/` + `Build/Compile` with the target compiler). The firmware packages
(`bcm43684-`, `bcm20704-`, `bcm5499x-firmware`) stay in the tree (`package/firmware/`): they install the vendor
files, which are not in this repository (`ax6000/FIRMWARE.md`).

The applications include `$(TOPDIR)/feeds/luci/luci.mk` (the usual way for LuCI applications outside the LuCI
repository), so the `luci` feed must be installed. Versions (`PKG_VERSION`) are explicit - raise them with every
change, or the package manager will not see the update.
