# bcm4908-rdp: the Runner of the BCM4908 (experimental)

The Runner is the packet accelerator of the BCM4908. With this driver it forwards routed TCP and UDP between the WAN
and the LAN sockets, NAT included, without the CPU: about 940 Mb/s with the CPU nearly idle on an Archer AX6000 v1.
It also takes the 2.5G WAN socket over from the switch, so the WAN and LAN 5-8 work at the same time.

**This is a test version.** Use it only if a router that restarts its accelerator, or itself, is not a problem.

## What does not work, or not well

- **The Runner stops now and then.** In 41 days on a router in daily use it stopped five times, and the driver's
  watchdog restarted it in about a second each time. Three times words in the Runner's own memory had changed
  (`Runner stopped (0x1)`), and why is not known. The log names the word now. The other two (`0x20`) were probably
  false alarms: with next to no traffic on the WAN, the watchdog could miscount and restart a Runner that was fine.
  That is fixed.
- **That router restarted by itself once with this driver**, on 2 December 2026, and nothing in the logs says why.
  It had done so once before, on an image without the driver.
- **Only routed traffic is accelerated.** Bridged traffic, for example on a router used as an access point, goes
  through the CPU or the switch as before.
- **Wi-Fi goes through the CPU.** Forwarding to Wi-Fi by the Runner is there, but off by default: it is slower
  (648 against 910 Mb/s on 5 GHz at 80 MHz), and frames arrive out of order when a provider mixes DSCP values within
  one connection.
- **SQM turns the acceleration off**, as the Runner would go around it.
- On the Archer AX11000 v1 it was tested only briefly, not in daily use.
- **It takes 76 MB of the RAM**, on an image of this branch also without the microcode.

## Vendor code and microcode

This directory has only the code written for this port and small changes to Broadcom's files. The build takes
Broadcom's files from the GPL code that TP-Link publishes for the Archer AX6000 v1 (release of November 2026):

- `gpl-files.txt` lists them with their SHA-256;
- `prepare-gpl.sh` copies and checks them, and applies `gpl-patches/`.

The Runner's microcode is not GPL code and is neither here nor in an image. Everybody makes it from the same download
and puts it on their own router with `ax6000/scripts/runner-microcode.py`. Without it the driver leaves the Runner
off, and the router works as one without this driver.

## Building

Do what `ax6000/README.md` says, with these additions:

```sh
# in the vendor directory: more of the same GPL archive (118 MB)
tar xzf GPL_AX6000v1.tar.gz -C gpl --wildcards '*/bcm963xx_router/rdp/*' \
	'*/bcm963xx_router/shared/opensource/*' '*/bcm963xx_router/bcmdrivers/opensource/*'
# in the OpenWrt tree: where the driver looks for it
mkdir -p ax6000/gpl
ln -s "$PWD/../vendor/gpl/bcm490x" ax6000/gpl/bcm490x
cat ax6000/profiles/runner.seed >> .config   # before "make defconfig"
```

If the build stops at this package, `make package/kernel/bcm4908-rdp/compile V=s` says why.

After flashing, from the PC, then restart the router:

```sh
ax6000/scripts/runner-microcode.py --gpl ../vendor/gpl --router 192.168.1.1
```

`dmesg` then says `datapath up`, and LuCI has a page under Network -> Runner. `--remove` takes the microcode off again;
the software flow offloading that the driver turned on stays on (LuCI: Network -> Firewall).

With settings kept from an image without the Runner, LAN sockets 5-8 are added to the LAN bridge at the first start,
once: take their port, `sw`, out of the bridge and it stays out. With VLANs on the bridge nothing is added, as only you
know which one they belong to; the log says so.

## Reporting problems

Please send what `dmesg` says around `Runner stopped`, the output of `cat /proc/bcm4908-rdp`, and what the router was
doing. A problem that happened only once is worth reporting too.
