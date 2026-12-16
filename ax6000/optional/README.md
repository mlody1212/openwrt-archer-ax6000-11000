# Optional patches (not applied by default)

Patches here are **not** part of the default series in `target/linux/bcm4908/patches-6.18/`. They are tools for
porting this code to other hardware or for debugging, kept out of the default build so the drivers stay clean. To use
one, copy it into `target/linux/bcm4908/patches-6.18/` of this tree and rebuild the kernel
(`make target/linux/clean && make`).

Here:

- `789`: test knob for broadcast flowrings (`bcmc_test_freeze`) and the current read pointer of each flowring in
  `msgbuf_stats`;
- `807`: test knob that holds back the read index of the TX completion ring (`txcpl_hold_test`), to reproduce the
  stall that 806 handles. It applies on top of 806.

The older WAN bring-up diagnostics (799) were written for the old `bcm5499x` driver. Since 2026-11-09 the BCM54991E
is in the `bcm84881` driver (702), so 799 is not here.
