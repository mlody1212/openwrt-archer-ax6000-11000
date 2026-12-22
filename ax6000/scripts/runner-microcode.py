#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
# SPDX-License-Identifier: GPL-2.0-only
"""Turn on the Runner of an Archer AX6000 v1 (or AX11000 v1) running this OpenWrt: the microcode, from the vendor.

The images do not carry the Runner's microcode: it is Broadcom's, and it comes only as C arrays in the GPL code
that TP-Link publishes for the router. Without it the router works as one without the Runner (the WAN on the
switch, everything forwarded by the CPU). This script makes the eight files of the microcode out of that archive,
on your PC, checks them against the hashes the port was tested with, and puts them on the router:

  1. Download TP-Link's GPL code of the Archer AX6000 v1 of November 2026, GPL_AX6000v1.tar.gz (about 740 MB),
     from the GPL Code tab of https://www.tp-link.com/us/support/download/archer-ax6000/v1/
     (the European pages do not list it), and unpack it, or only what is read:
     tar xzf GPL_AX6000v1.tar.gz --wildcards '*/rdp/projects/WL4908/firmware_bin/*'
     The GPL code of 2019 (Archer_AX6000v1_GPL_code.tar.gz) has older microcode, which this port does not take.
  2. ./runner-microcode.py --gpl <the unpacked directory> --router 192.168.1.1
     copies the files over SSH (root, one connection) to /lib/firmware/rdp/ and adds that directory to
     /etc/sysupgrade.conf, so the files stay through upgrades that keep the settings.
  3. Restart the router. The Runner comes up about 20 s into the boot and takes the WAN socket over; LuCI shows it
     under Network -> Runner.

Without --router the files are written to --out (default ./rdp) for copying by hand. --remove takes them off the
router again (the Runner stays off after the next restart). Nothing is downloaded; the router is only written to
in /lib/firmware/rdp/ and /etc/sysupgrade.conf.
"""
import argparse
import hashlib
import io
import os
import re
import struct
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
FWDIR = '/lib/firmware/rdp'

# the microcode 2.5.0.225304 of the Archer AX6000 v1 GPL code of 2026-11 (SDK 5.02L.05HNDrc35, the stock firmware's),
# as the port was tested with it:
# file name -> (source file, array, struct format of one element, SHA-256)
FILES = {}
_SHA = {
    'wl4908_runner_fw_a.bin': 'a9fce105c1c3b9e4296aa74af34b34009a96a3523cd2f2cb1d9f90758a38c00a',
    'wl4908_runner_fw_b.bin': 'a307f93e4dc60ddbfc2ed1010f94c93b8876d7c6d4751703f9436c208b99d273',
    'wl4908_runner_fw_c.bin': 'cb352bf3aa98eae6414d7ea80c77897b63bde132a28cec7c0c3c691824602b10',
    'wl4908_runner_fw_d.bin': 'e968275c1516411680c6dbbf1cbdffe8087a8670a0aa10822c4f1548ef91f773',
    'wl4908_runner_pred_a.bin': '8b7fd6c65474a0d4fea61efa148c311a6c0c30c9d6c03258055e6d53e04f8982',
    'wl4908_runner_pred_b.bin': '661658de214c2afa446aa14a8024cd5d014b62827c409218085514e7c0a49f86',
    'wl4908_runner_pred_c.bin': 'ac9e136b38c6e29d2a104f1d6bf0ad8215101e99f6e06200522d7882e2b53208',
    'wl4908_runner_pred_d.bin': 'f022ac8f531ee312787ce2fc5a92981ad394a7fee77e03b7f2ba6434f2f311b9',
}
for _c in 'abcd':
    FILES['wl4908_runner_fw_%s.bin' % _c] = ('rdp/projects/WL4908/firmware_bin/runner_fw_%s.c' % _c,
                                            'firmware_binary_' + _c.upper(), '>I')
    FILES['wl4908_runner_pred_%s.bin' % _c] = ('rdp/projects/WL4908/firmware_bin/predict_runner_fw_%s.c' % _c,
                                              'firmware_predict_' + _c.upper(), '<H')


def find(root, tail):
    """the one file under root whose path ends with tail"""
    hits = [os.path.join(dp, fn) for dp, _, fns in os.walk(root) for fn in fns
            if os.path.join(dp, fn).replace(os.sep, '/').endswith('/' + tail)]
    if not hits:
        raise LookupError('no %s under %s: is it the unpacked GPL code of the Archer AX6000 v1?' % (tail, root))
    if len({open(h, 'rb').read() for h in hits}) > 1:
        raise LookupError('different copies of %s under %s' % (tail, root))
    return hits[0]


def c_array(path, name, fmt):
    """the named C array of hex numbers as binary, each element packed with the struct format fmt"""
    text = open(path, errors='replace').read()
    m = re.search(r'\b%s\s*\[[^\]]*\]\s*=\s*\{(.*?)\};' % re.escape(name), text, re.S)
    if not m:
        raise LookupError('no array %s in %s' % (name, path))
    return b''.join(struct.pack(fmt, int(v, 16)) for v in re.findall(r'0x[0-9a-fA-F]+', m.group(1)))


def build(gpl):
    """the eight files from the GPL code, each checked against the tested hash"""
    out = {}
    for name, (src, array, fmt) in FILES.items():
        data = c_array(find(gpl, src), array, fmt)
        got = hashlib.sha256(data).hexdigest()
        if got != _SHA[name]:
            raise ValueError('%s from %s is not the tested one (SHA-256 %s): the GPL code of 2019 or another release? This port takes the one of 2026-11 (GPL_AX6000v1.tar.gz)' % (name, src, got))
        out[name] = data
    return out


# on the router, with a tar of the files on its standard input; the last line it prints is the directory that the
# driver reads
INSTALL = """
board=$(cat /tmp/sysinfo/board_name 2>/dev/null)
case "$board" in
tplink,archer-ax6000-v1*|tplink,archer-ax11000-v1*) ;;
*) echo "this is a ${board:-?}, not an Archer AX6000 v1 or AX11000 v1" >&2; exit 3 ;;
esac
[ -e /etc/init.d/bcm4908-rdp ] || { echo "this image has no Runner driver (kmod-bcm4908-rdp)" >&2; exit 3; }
d=%s
rm -rf "$d.new" && mkdir -p "$d.new" "$d" && tar -x -C "$d.new" || exit 3
(cd "$d.new" && sha256sum -c SHA256SUMS >/dev/null 2>&1) ||
	{ rm -rf "$d.new"; echo "the files came damaged, nothing changed" >&2; exit 3; }
rm "$d.new/SHA256SUMS" && mv "$d.new"/*.bin "$d/" && rmdir "$d.new" || exit 3
grep -qx "$d/" /etc/sysupgrade.conf 2>/dev/null || echo "$d/" >> /etc/sysupgrade.conf
sync
cat /sys/module/bcm4908_rdp/parameters/fwdir 2>/dev/null || echo rdp
""" % FWDIR


def archive(files):
    """a tar of the files and of their hashes, for the check on the router"""
    buf = io.BytesIO()
    sums = ''.join('%s  %s\n' % (hashlib.sha256(d).hexdigest(), n) for n, d in sorted(files.items())).encode()
    with tarfile.open(fileobj=buf, mode='w', format=tarfile.USTAR_FORMAT) as tar:
        for name, data in sorted(files.items()) + [('SHA256SUMS', sums)]:
            info = tarfile.TarInfo(name)
            info.size, info.mode = len(data), 0o644
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def ssh(args, cmd, data=None):
    r = subprocess.run(['ssh'] + args.ssh_option + ['root@' + args.router, cmd], input=data,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode:
        raise RuntimeError(r.stderr.decode(errors='replace').strip() or 'ssh ended with %d' % r.returncode)
    return r.stdout.decode(errors='replace')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument('--gpl', help='the unpacked GPL code of the Archer AX6000 v1')
    ap.add_argument('--router', help='the router to put the files on, over SSH as root (e.g. 192.168.1.1)')
    ap.add_argument('--ssh-option', action='append', default=[], metavar='OPT',
                    help='an option for ssh, e.g. --ssh-option=-oUserKnownHostsFile=./known_hosts (repeatable)')
    ap.add_argument('--out', default='rdp', help='without --router: the directory for the files (default ./rdp)')
    ap.add_argument('--remove', action='store_true', help='take the files off the router (needs --router)')
    a = ap.parse_args()

    if a.remove:
        if not a.router:
            ap.error('--remove needs --router')
        try:
            ssh(a, "rm -f %s/wl4908_runner_*.bin; sed -i '\\#^%s/\\?$#d' /etc/sysupgrade.conf" % (FWDIR, FWDIR))
        except RuntimeError as e:
            sys.exit('error: %s: %s' % (a.router, e))
        print('removed from %s; the Runner stays off after the next restart' % a.router)
        return 0
    if not a.gpl:
        ap.error('--gpl is needed')
    try:
        files = build(a.gpl)
    except (LookupError, ValueError, OSError) as e:
        sys.exit('error: %s' % e)
    print('the 8 files of the microcode made and checked (%d bytes)' % sum(map(len, files.values())))

    if not a.router:
        os.makedirs(a.out, exist_ok=True)
        for name, data in files.items():
            with open(os.path.join(a.out, name), 'wb') as f:
                f.write(data)
        print('written to %s/: copy them to %s/ on the router, add that directory to /etc/sysupgrade.conf '
              'and restart the router' % (a.out, FWDIR))
        return 0

    try:
        fwdir = (ssh(a, INSTALL, archive(files)).split() or ['rdp'])[-1]
    except RuntimeError as e:
        sys.exit('error: %s: %s' % (a.router, e))
    if fwdir != 'rdp':
        print('note: the driver reads /lib/firmware/%s, not %s: this image has its own microcode' % (fwdir, FWDIR))
    print('done: the microcode is in %s on %s and kept through upgrades. Restart the router: the Runner comes up '
          'about 20 s into the boot (LuCI: Network -> Runner).' % (FWDIR, a.router))
    return 0


if __name__ == '__main__':
    sys.exit(main())
