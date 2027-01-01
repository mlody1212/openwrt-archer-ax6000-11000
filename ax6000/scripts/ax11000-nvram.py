#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
"""Build the brcmfmac multi-device NVRAM for the TP-Link Archer AX11000 v1 (three BCM43684) from what the stock
firmware 2.2.1 carries. extract-firmware.py --ax11000-bootfs --ax11000-rootfs calls it for the template form.

  1. stock bootfs nvram.nvm (board template) or, with --unit, a unit's /data/.kernel_nvram.setting (its calibration,
     from a NAND dump): sections 1:/2:/3:, devpath moved up one PCI domain (brcmfmac: fwreq->domain_nr =
     pci_domain_nr + 1),
  2. the stock init_nvram_ax11000_only() overrides of /lib/wifi/tplink_brcm.sh (power offsets; the pdoffset*in160m*
     ones only for PRODUCT_ID 11000001 = v1, which is this port),
  3. keys the template lacks but the firmware needs per radio (brcmf_fw_strip_multi_v1 passes only prefixed lines,
     so the template's global boardtype does not reach the radios): taken from the matching section of our AX6000
     v1 file - 5 GHz sections from its 1:, the 2.4 GHz section from its 2:. Marked in the output.

The NVRAM files may be NUL- or newline-separated. The script file is the whole tplink_brcm.sh or the function cut out
of it, first line included. A file without that function, or an NVRAM without the sections 1:, 2: and 3:, is refused.
usage: ax11000-nvram.py <nvram.nvm> <tplink_brcm.sh> <AX6000 multidev.txt> <out> [--unit]
"""
import re
import sys

KEYS_FROM_AX6000 = ["boardtype", "boardrev", "boardnum", "femctrl", "hw_rxchain", "vendid"]
ED_5G = ["ed_thresh5g", "eu_edthresh5g"]
ED_2G = ["ed_thresh2g", "eu_edthresh2g"]
BAND = {1: "5g", 2: "2g", 3: "5g"}       # stock: pcie0 5 GHz upper, pcie1 2.4 GHz, pcie2 5 GHz lower


def read_kv(text):
    kv = {}
    for line in text.replace("\0", "\n").split("\n"):
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        kv[k] = v
    return kv


def build(tmpl_text, init_text, ax6_text, unit=False):
    """(the NVRAM file as text, one report line per section)"""
    m = re.search(r"^init_nvram_ax11000_only\(\)\s*\{(.*?)^\}", init_text, re.S | re.M)
    if not m:
        raise LookupError("no init_nvram_ax11000_only() in the script given (not the AX11000 v1 firmware's?)")
    init_text = m.group(1)
    tmpl = read_kv(tmpl_text)
    ax6 = read_kv(ax6_text)
    sections = {n: {} for n in (1, 2, 3)}
    for k, v in tmpl.items():
        m = re.match(r"^([123]):(.+)$", k)
        if m:
            sections[int(m.group(1))][m.group(2)] = v
    if not all(sections.values()):
        raise LookupError("the NVRAM given lacks one of the sections 1:, 2: and 3: (not the AX11000 v1's?)")
    over = {n: {} for n in (1, 2, 3)}
    for line in init_text.split("\n"):
        m = re.match(r"^\s*nvram set ([123]):([A-Za-z0-9_]+)=(\S+)", line)
        if m:
            over[int(m.group(1))][m.group(2)] = m.group(3)
    added = {n: [] for n in (1, 2, 3)}
    for n in (1, 2, 3):
        src = 1 if BAND[n] == "5g" else 2
        want = KEYS_FROM_AX6000 + (ED_5G if BAND[n] == "5g" else ED_2G)
        for k in want:
            if k not in sections[n] and "%d:%s" % (src, k) in ax6:
                sections[n][k] = ax6["%d:%s" % (src, k)]
                added[n].append(k)
        for k, v in over[n].items():
            sections[n][k] = v

    keys = ", ".join(sorted(set(sum(added.values(), []))))
    if unit:
        out = ["# TP-Link Archer AX11000 v1 - brcmfmac multi-device NVRAM for three BCM43684 (2026-09-30).",
               "# THIS UNIT'S CALIBRATION: the stock firmware's /data/.kernel_nvram.setting from the unit's NAND dump",
               "# (Broadcom DATA partition), sections 1:/2:/3: with the unit's MACs, built by",
               "# ax6000/scripts/ax11000-nvram.py; the stock init_nvram_ax11000_only() overrides applied again and,",
               "# where the unit's NVRAM has nothing, the matching section of the AX6000 v1 file (keys: %s)." % keys,
               "# pcie0 (section 1) = 5 GHz upper band, pcie1 (2) = 2.4 GHz, pcie2 (3) = 5 GHz lower band.",
               "# Another unit: its MACs are rewritten from tp_data at first boot (79_wifi_calibration_mac_ax6000).",
               ]
    else:
        out = ["# TP-Link Archer AX11000 v1 - brcmfmac multi-device NVRAM for three BCM43684, from TP-Link's board template.",
               "# Built by ax6000/scripts/ax11000-nvram.py from the stock 2.2.1 bootfs nvram.nvm, the stock",
               "# init_nvram_ax11000_only() overrides and, where the template has nothing, the matching section of the",
               "# AX6000 v1 file (keys: %s)." % keys,
               "# Not a unit's own NVRAM: at every boot lib/ax6000/wifi-cal.sh puts in the unit's MACs, PA curves, rpcal* and",
               "# rxgainerr* from its tp_data; the other values, power offsets (pdoffset*, mcsbw*po) included, stay the template's.",
               "# pcie0 (section 1) = 5 GHz upper band, pcie1 (2) = 2.4 GHz, pcie2 (3) = 5 GHz lower band.",
               ]
    out += ["devpath1=pcie/1/1/", "devpath2=pcie/2/1/", "devpath3=pcie/3/1/"]
    for n in (1, 2, 3):
        for k in sorted(sections[n]):
            out.append("%d:%s=%s" % (n, k, sections[n][k]))
    report = ["section %d (%s): %d keys, stock overrides %d, from the AX6000 file: %s" % (
        n, BAND[n], len(sections[n]), len(over[n]), " ".join(added[n])) for n in (1, 2, 3)]
    return "\n".join(out) + "\n", report


def main():
    if len(sys.argv) < 5 or sys.argv[5:] not in ([], ["--unit"]):
        sys.exit("usage: " + __doc__.split("usage: ")[1].strip())
    tmpl_p, init_p, ax6_p, out_p = sys.argv[1:5]
    try:
        text, report = build(open(tmpl_p).read(), open(init_p).read(), open(ax6_p).read(), sys.argv[5:] == ["--unit"])
    except LookupError as e:
        sys.exit("ax11000-nvram.py: %s" % e)
    open(out_p, "w").write(text)
    print("\n".join(report))


if __name__ == "__main__":
    main()
