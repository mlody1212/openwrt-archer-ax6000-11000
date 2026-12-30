# Optional patches (not applied by default)

Patches here are **not** part of the default series in `target/linux/bcm4908/patches-6.18/`. They are tools for
porting this code to other hardware or for debugging, kept out of the default build so the drivers stay clean. To use
one, copy it into `target/linux/bcm4908/patches-6.18/` of this tree and rebuild the kernel
(`make target/linux/clean && make`).

Here:

- `789`: test knob for broadcast flowrings (`bcmc_test_freeze`) and the current read pointer of each flowring in
  `msgbuf_stats`;
- `807`: test knob that holds back the read index of the TX completion ring (`txcpl_hold_test`), to reproduce the
  stall that 806 handles. It applies on top of 806;
- `822`: reads the channel state information (CSI) monitor of the 43684 firmware. Off by default, see below.
- `sta-release/`: not a patch but a small daemon, for two or more routers on one network. See below.

The older WAN bring-up diagnostics (799) were written for the old `bcm5499x` driver. Since 2026-11-09 the BCM54991E
is in the `bcm84881` driver (702), so 799 is not here.

## 822: channel state information

`bca_csimon` is read when a radio starts, so set it and restart that radio:

```
echo 1 > /sys/module/brcmfmac/parameters/bca_csimon
```

With patch 818 this restarts the radio, and its networks are back after about 15 seconds:

```
echo 1 > /sys/kernel/debug/ieee80211/phy0/reset
```

The log then says `CSI monitor on`. Add an associated client (the MAC as 12 hex digits, here every 100 ms), start the
monitor and read whole records:

```
brcm-iovar phy0-ap0 setbuf csimon 01000000<MAC>01001400000064000000
brcm-iovar phy0-ap0 setbuf csimon 0200000000000000000001001400000000000000
dd if=/sys/class/net/phy0-ap0/device/csimon of=/tmp/csi.bin bs=65536
```

The first word is the command: 0 removes a client, 1 adds one, 2 starts and 3 stops the monitor. The last word is the
interval in ms.

A record has 2048 bytes: the client's address at byte 4, the BSSID at byte 10, and from byte 96 I/Q pairs as
little-endian int16, one pair for each of the four antennas in turn (56 pairs on a 20 MHz channel). The rest is old
memory. The ring holds 32 records, so read it several times a second.

- The firmware takes at most ten clients per radio.
- Stopping and then starting the monitor with ten clients in the list took a radio down once. Remove the clients
  first, or leave it running.

## sta-release: clients that go from one router to another

With management frame protection (WPA3 or WPA2/WPA3 mixed), the firmware refuses a client that it still has as
associated, and first sends it up to four SA Query requests, 200 ms apart. A client that comes back to a router it has
just left waits for that.

`sta-release` watches the bridge. When such a client shows up on another port and stays there for a second, it asks
`hostapd` to remove the old association. All it needs is in the default image. Install it on each router:

```
scp -O sta-release root@<router>:/usr/sbin/sta-release
scp -O sta-release.init root@<router>:/etc/init.d/sta-release
ssh root@<router> 'chmod +x /usr/sbin/sta-release /etc/init.d/sta-release; /etc/init.d/sta-release enable; /etc/init.d/sta-release start'
```

`logread -e sta-release` shows what it has done, and `sta-release -n` only logs what it would do.

- It leaves a change of band on the same router to `hostapd`.
- It knows the Wi-Fi interfaces by their names, `phy0-ap0` and so on. Interfaces with other names are left alone.
- It stops for five minutes after 30 clients in one minute.
