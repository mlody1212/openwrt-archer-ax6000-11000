# Optional patches (not applied by default)

Patches here are **not** part of the default series in `target/linux/bcm4908/patches-6.18/`. They are tools for
porting this code to other hardware or for debugging, kept out of the default build so the drivers stay clean. To use
one, copy it into `target/linux/bcm4908/patches-6.18/` of this tree and rebuild the kernel
(`make target/linux/clean && make`).

| patch | for | what it adds |
|---|---|---|
| `792-arm64-dts-bcm4908-tplink-archer-ax6000-v1-wan-on-the-runner.patch` | tests of the Runner with a fixed layout | the WAN socket on the Runner and port 7 on the RGMII of the BCM53134 in the device tree itself, as on the stock firmware. Without it the WAN stays on the switch until the Runner's microcode is up, and the driver of the Runner then moves it over at run time (`wan=1`); with it the WAN works only with the microcode |

The test knob 789 is part of the series on this branch.
