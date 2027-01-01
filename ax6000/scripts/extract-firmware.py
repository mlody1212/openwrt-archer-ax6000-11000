#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
"""Rebuild the vendor firmware files of ax6000/FIRMWARE.md from the vendors' own downloads.

Each option names the directory of one vendor download, already unpacked (zip/tarball extracted; a firmware image's
file systems unpacked, e.g. with binwalk -eM or unsquashfs - see ax6000/README.md); it may hold other files too.
The script finds the file inside, applies the conversion the port needs (word byte order, C arrays to binary) and
writes the result to its path in the OpenWrt tree. Every result is compared with ax6000/firmware.sha256 and reported as
EXACT (the same file the tested images carry) or, for the three files that cannot be byte-identical (see below), as
VARIANT when it is the file that TP-Link's downloads give (VARIANT_SHA256). Anything else is DIFFERENT, is not
written, and makes the exit code 1. Options that are left out are skipped. Nothing is downloaded and nothing outside
--out is written.

  --raxe500-rootfs DIR   Netgear RAXE500 V1.2.14.114 root file system -> BCM43684 firmware 17.10.188.75
  --ax6000-rootfs DIR    TP-Link Archer AX6000 v1 1.4.3-P1 root file system -> BCM20704 patch RAM (.hcd)
  --ax6000-gpl DIR       TP-Link Archer AX6000 v1 GPL code of 2026-11 (GPL_AX6000v1.tar.gz) -> BCM54991E A0
                         firmware, Runner microcode 2.5.0.225304 and prediction tables
  --ax11000-gpl DIR      or TP-Link Archer AX11000 v1 GPL code of 2026-11 (GPL_AX11000v1.tar.gz): the same files
  --be900v2-gpl DIR      TP-Link Archer BE900 v2 GPL code (GPL_Archer_BE900v2) -> BCM54991E B0 firmware 2.3.3
  --ax11000-bootfs DIR   TP-Link Archer AX11000 v1 2.2.1 bootfs (JFFS2) -> its cferam.000
  --ax11000-rootfs DIR   TP-Link Archer AX11000 v1 2.2.1 root file system; with --ax11000-bootfs -> its WiFi NVRAM
                         (VARIANT, see below; needs the AX6000 WiFi NVRAM in the tree or from this run)
  --ax6000-bootfs DIR    TP-Link Archer AX6000 v1 1.4.3-P1 bootfs (JFFS2) -> cferam.000 (VARIANT: the tested one comes
                         from a unit's flash and differs only in the 13-byte CFE build date); with --ax6000-rootfs also
                         the WiFi NVRAM (VARIANT, see below)
  --out DIR              the OpenWrt tree (default: two levels above this script)

The AX6000 WiFi NVRAM (brcmfmac43684-pcie.multidev.txt) is made from TP-Link's board template in the bootfs
(nvram.nvm: both radios, sections 1: and 2:) with the overrides of the stock's init_nvram_phy_ed_thresh() in
/lib/wifi/tplink_brcm.sh, in brcmfmac's multi-device form (devpath moved up one PCI domain). It is a VARIANT of the
tested file, which came from one unit's WLAN NVRAM: they differ only in that unit's MACs and factory calibration (PA
curves, rpcal*), and the image puts in every unit's own at each boot from its tp_data/radio_bk
(lib/ax6000/wifi-cal.sh) and its MACs from tp_data. The AX11000 WiFi NVRAM (three radios) is made the same way
from its own template and init_nvram_ax11000_only(), by ax6000/scripts/ax11000-nvram.py, which also takes a few keys
from the AX6000 file. It is a VARIANT of the tested file, which ax11000-nvram.py --unit built from one unit's
/data/.kernel_nvram.setting (its NAND dump). Unlike the AX6000 pair, the two differ not only in that unit's MACs and
calibration: also in power offsets (pdoffset*, mcsbw*po), which the image does not replace at boot, and the template
has no dis_ch_grp, which the stock firmware sets at run time.
"""
import argparse
import hashlib
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PKG = {
    'fw43684': 'package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.bin',
    'hcd': 'package/firmware/bcm20704-firmware/files/BCM.tplink,archer-ax6000-v1.hcd',
    'a0': 'package/firmware/bcm5499x-firmware/files/bcm5499x-a0.bin',
    'b0': 'package/firmware/bcm5499x-firmware/files/bcm5499x-b0.bin',
    'cfe6000': 'package/kernel/bcm63xx-cfe/files/tplink,archer-ax6000-v1/cferam.000',
    'cfe11000': 'package/kernel/bcm63xx-cfe/files/tplink,archer-ax11000-v1/cferam.000',
    'nvram6000': 'package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.multidev.txt',
    'nvram11000': 'package/firmware/bcm43684-firmware/files/brcmfmac43684-pcie.ax11000.multidev.txt',
}
for _c in 'abcd':
    PKG['fw_' + _c] = 'package/firmware/bcm4908-runner-firmware/files/wl4908_runner_fw_%s.bin' % _c
    PKG['pred_' + _c] = 'package/firmware/bcm4908-runner-firmware/files/wl4908_runner_pred_%s.bin' % _c
# the three files that cannot be byte-identical to the tested ones: what TP-Link's downloads give for them (checked
# 2026-12-16); a change to nvram_ax6000() or to the output of ax11000-nvram.py changes these
VARIANT_SHA256 = {
    'cfe6000': '0d48f790fbedae3b238e37166e37483e50718f1bf105d3e13db1ec426d5c1579',
    'nvram6000': '58e1f3d3e0d6a715bf2610a220f93f9b0b6553dac05632d56cbba152f0ffb9b9',
    'nvram11000': '14f59967691831d354d1e8154457d75f30968d7963e23c3d0589fde42c9a2eb3',
}


def find(root, *tails):
    """the one file under root whose path ends with one of the tails"""
    hits = []
    for dp, _, fns in os.walk(root):
        for fn in fns:
            p = os.path.join(dp, fn)
            if any(p.replace(os.sep, '/').endswith('/' + t) for t in tails):
                hits.append(p)
    if not hits:
        raise LookupError('no %s under %s' % (' or '.join(tails), root))
    blobs = {open(h, 'rb').read() for h in hits}
    if len(blobs) > 1:
        raise LookupError('%d different files match %s under %s: %s' % (len(blobs), tails[0], root, hits))
    return hits[0]


def c_array(path, name, fmt):
    """the named C array of hex numbers as binary, each element packed with struct format fmt"""
    text = open(path, errors='replace').read()
    m = re.search(r'\b%s\s*\[[^\]]*\]\s*=\s*\{(.*?)\};' % re.escape(name), text, re.S)
    if not m:
        raise LookupError('array %s not found in %s' % (name, path))
    return b''.join(struct.pack(fmt, int(v, 16)) for v in re.findall(r'0x[0-9a-fA-F]+', m.group(1)))


def swap32(data):
    return b''.join(data[i:i + 4][::-1] for i in range(0, len(data), 4))


def nvram_ax6000(template, script):
    """brcmfmac's multi-device NVRAM of the AX6000 v1 from TP-Link's template and its ED threshold overrides"""
    kv = {}
    for item in open(template, 'rb').read().replace(b'\0', b'\n').decode('ascii', 'replace').splitlines():
        if '=' in item and not item.startswith('#'):
            k, v = item.split('=', 1)
            kv[k.strip()] = v.strip()
    body = open(script, errors='replace').read()
    m = re.search(r'^init_nvram_phy_ed_thresh\(\)\s*\{(.*?)^\}', body, re.S | re.M)
    if not m:
        raise LookupError('no init_nvram_phy_ed_thresh() in %s' % script)
    for k, v in re.findall(r'nvram set ([12]:[A-Za-z0-9_]+)="?([^"\s]*)"?', m.group(1)):
        kv[k] = v
    out = []
    for n in (1, 2):
        sec = {k.split(':', 1)[1]: v for k, v in kv.items() if k.startswith('%d:' % n)}
        sec.pop('devpath%d' % n, None)          # the template's "sb/1/" of the stock driver
        if not sec:
            raise LookupError('no section %d: in %s' % (n, template))
        # brcmfmac numbers the PCI domains from 1 (fwreq->domain_nr = pci_domain_nr + 1)
        out.append('devpath%d=pcie/%d/1/' % (n, n))
        out += ['%d:%s=%s' % (n, k, sec[k]) for k in sorted(sec)]
    return ('\n'.join(out) + '\n').encode()


def nvram_ax11000(template, script, ax6000_nvram):
    """brcmfmac's multi-device NVRAM of the AX11000 v1 from TP-Link's template, by ax11000-nvram.py"""
    import importlib.util
    if not os.path.exists(ax6000_nvram):
        raise LookupError('%s is needed first (--ax6000-bootfs with --ax6000-rootfs)' % ax6000_nvram)
    spec = importlib.util.spec_from_file_location('ax11000_nvram', os.path.join(HERE, 'ax11000-nvram.py'))
    mod = importlib.util.module_from_spec(spec)
    sys.dont_write_bytecode = True      # no __pycache__ in the tree
    spec.loader.exec_module(mod)
    text, _ = mod.build(open(template, errors='replace').read(), open(script, errors='replace').read(),
                        open(ax6000_nvram).read())
    return text.encode()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    for o in ('raxe500-rootfs', 'ax6000-rootfs', 'ax6000-gpl', 'ax11000-gpl', 'be900v2-gpl', 'ax11000-bootfs',
              'ax11000-rootfs', 'ax6000-bootfs'):
        ap.add_argument('--' + o)
    ap.add_argument('--out', default=os.path.normpath(os.path.join(HERE, '..', '..')))
    a = ap.parse_args()

    want = {}
    for name in ('firmware.sha256', 'firmware-runner.sha256'):
        shafile = os.path.join(a.out, 'ax6000', name)
        if os.path.exists(shafile):
            for line in open(shafile):
                if line.strip() and not line.startswith('#'):
                    s, p = line.split(None, 1)
                    want[p.strip()] = s

    jobs = []   # (key, source description, function returning the bytes)
    if a.raxe500_rootfs:
        jobs.append(('fw43684', 'RAXE500 etc/wlan/dhd/43684b0/rtecdc.bin',
                     lambda: open(find(a.raxe500_rootfs, 'wlan/dhd/43684b0/rtecdc.bin'), 'rb').read()))
    if a.ax6000_rootfs:
        jobs.append(('hcd', 'AX6000 stock etc/bluetooth/firmware.hcd',
                     lambda: open(find(a.ax6000_rootfs, 'etc/bluetooth/firmware.hcd'), 'rb').read()))
    # the GPL code of 2026-11 of both routers carries the same files (compared on 15 Dec 2026)
    gpl = 'AX6000 GPL' if a.ax6000_gpl else 'AX11000 GPL'
    a.ax6000_gpl = a.ax6000_gpl or a.ax11000_gpl
    if a.ax6000_gpl:
        jobs.append(('a0', gpl + ' bcm5499x_a0_firmware.h, 32-bit words big-endian',
                     lambda: c_array(find(a.ax6000_gpl, 'shared/opensource/drv/phys/bcm5499x_a0_firmware.h'),
                                     'bcm5499x_a0_firmware', '>I')))
        for c in 'abcd':
            C = c.upper()
            jobs.append(('fw_' + c, gpl + ' WL4908 runner_fw_%s.c firmware_binary_%s, 32-bit big-endian' % (c, C),
                         lambda c=c, C=C: c_array(find(a.ax6000_gpl, 'rdp/projects/WL4908/firmware_bin/runner_fw_%s.c' % c),
                                                  'firmware_binary_' + C, '>I')))
            jobs.append(('pred_' + c, gpl + ' WL4908 predict_runner_fw_%s.c firmware_predict_%s, 16-bit little-endian' % (c, C),
                         lambda c=c, C=C: c_array(find(a.ax6000_gpl, 'rdp/projects/WL4908/firmware_bin/predict_runner_fw_%s.c' % c),
                                                  'firmware_predict_' + C, '<H')))
    if a.be900v2_gpl:
        jobs.append(('b0', 'BE900 v2 GPL blackfin_b0_firmware.bin, byte order of each 32-bit word reversed',
                     lambda: swap32(open(find(a.be900v2_gpl, 'phy/firmware/blackfin_b0_firmware.bin'), 'rb').read())))
    if a.ax11000_bootfs:
        jobs.append(('cfe11000', 'AX11000 2.2.1 bootfs cferam.000',
                     lambda: open(find(a.ax11000_bootfs, 'cferam.000'), 'rb').read()))
    if a.ax6000_bootfs:
        jobs.append(('cfe6000', 'AX6000 1.4.3-P1 bootfs cferam.000',
                     lambda: open(find(a.ax6000_bootfs, 'cferam.000'), 'rb').read()))
        if a.ax6000_rootfs:
            jobs.append(('nvram6000', 'AX6000 1.4.3-P1 bootfs nvram.nvm + init_nvram_phy_ed_thresh() of the rootfs',
                         lambda: nvram_ax6000(find(a.ax6000_bootfs, 'nvram.nvm'),
                                              find(a.ax6000_rootfs, 'lib/wifi/tplink_brcm.sh'))))
    if a.ax11000_rootfs:
        # after the AX6000 NVRAM: a few keys come from it
        if not a.ax11000_bootfs:
            ap.error('--ax11000-rootfs needs --ax11000-bootfs (the template nvram.nvm is in the bootfs)')
        jobs.append(('nvram11000', 'AX11000 2.2.1 bootfs nvram.nvm + init_nvram_ax11000_only() of the rootfs',
                     lambda: nvram_ax11000(find(a.ax11000_bootfs, 'nvram.nvm'),
                                           find(a.ax11000_rootfs, 'lib/wifi/tplink_brcm.sh'),
                                           os.path.join(a.out, PKG['nvram6000']))))
    if not jobs:
        ap.error('name at least one vendor source (see --help)')

    bad = 0
    for key, what, get in jobs:
        rel = PKG[key]
        try:
            data = get()
        except (LookupError, OSError) as e:
            print('FAILED    %s: %s' % (rel, e))
            bad = 1
            continue
        got = hashlib.sha256(data).hexdigest()
        if rel not in want:
            state = 'WRITTEN  '
        elif want[rel] == got:
            state = 'EXACT    '
        elif VARIANT_SHA256.get(key) == got:
            state = 'VARIANT  '
        else:
            state = 'DIFFERENT'
            bad = 1
        if state != 'DIFFERENT':
            dst = os.path.join(a.out, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, 'wb') as f:
                f.write(data)
        print('%s %s  (%s, %d B%s)' % (state, rel, what, len(data), ', not written' if state == 'DIFFERENT' else ''))
    sys.exit(bad)


if __name__ == '__main__':
    main()
