#!/usr/bin/env python3
"""Rebuild a UEFI boot image (uefi/mkuefi-v4.py output) around another kernel, keeping the rest.

  sapphire-repack.py OLD.img KERNEL OUT.img [--set ARG=VALUE ...] [--drop ARG ...] [--adt NAME=U32 ...] [--shim IMAGE] [--print]

(iOS drawing at 2x, xnu 0239: --set sweetfb_scale=2 --adt display-scale=2 --adt canvas-width=750
--adt canvas-height=1624.)

OLD.img's BootShim + FD, shim, device tree and ADT (with the GPU/IPA firmware mkadt.py put in it)
are reused; only the kernel is replaced (tools/mkpayload.py) and the boot-args edited. --shim puts a
newly built shim in (shim/build.sh's out/Image, without a payload: the code up to _end). For working
without the machine that has the UEFI tree and research/ipsw-x. --print shows OLD.img's boot-args.
Needs MKBOOTIMG (AOSP mkbootimg.py, header v4).
"""
import argparse, os, struct, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument('old')
ap.add_argument('kernel', nargs='?')
ap.add_argument('out', nargs='?')
ap.add_argument('--set', action='append', default=[])
ap.add_argument('--drop', action='append', default=[])
ap.add_argument('--adt', action='append', default=[], help='NAME=U32: every 4-byte ADT property NAME set to U32')
ap.add_argument('--shim', help="shim/out/Image to use instead of OLD.img's shim")
ap.add_argument('--print', action='store_true')
a = ap.parse_args()

d = open(a.old, 'rb').read()
assert d[:8] == b'ANDROID!', 'not a boot image'
ks, = struct.unpack_from('<I', d, 8)
raw = d[4096:4096 + ks]
i = -1
while True:
    i = raw.find(b'XNUP', i + 1)
    assert i >= 0, 'no XNUP container'
    total, so, ss, do, ds = struct.unpack_from('<5I', raw, i + 4)
    if so == 0x1000 and total + 8 == do + ds:
        break
fd, c = raw[:i], raw[i:]
shim, dtb = c[so:so + ss], c[do:do + ds]
po = shim.find(b'SWEETXNU')
while po >= 0 and po % 0x1000 != 0:     # (the shim's own code has the magic as a constant)
    po = shim.find(b'SWEETXNU', po + 1)
assert po > 0, 'no payload in the shim'
pl = shim[po:]
adt_off, adt_size = struct.unpack_from('<QQ', pl, 0x20)
cmd = pl[0x48:0x48 + 608].split(b'\0')[0].decode()
if a.print:
    print(cmd)
    sys.exit()

args = cmd.split()
for k in a.drop:
    args = [x for x in args if x.split('=')[0] != k]
for kv in a.set:
    k = kv.split('=')[0]
    args = [x for x in args if x.split('=')[0] != k] + [kv]
cmd = ' '.join(args)

adt = bytearray(pl[adt_off:adt_off + adt_size])
for kv in a.adt:
    # an ADT property: name in 32 bytes (NUL-padded), u32 length (top bit: placeholder), value
    k, v = kv.split('=')
    name = k.encode().ljust(32, b'\0')
    n, at = 0, adt.find(name)
    while at >= 0:
        ln = struct.unpack_from('<I', adt, at + 32)[0] & 0x7fffffff
        if ln == 4:
            struct.pack_into('<I', adt, at + 36, int(v, 0))
            n += 1
        elif ln == 8:       # u64 properties: /chosen dram-base, dram-size
            struct.pack_into('<Q', adt, at + 36, int(v, 0))
            n += 1
        at = adt.find(name, at + 1)
    assert n > 0, 'no 4- or 8-byte ADT property ' + k
    print('ADT: %s = %s (%d)' % (k, v, n))

t = tempfile.mkdtemp()
open(os.path.join(t, 'adt'), 'wb').write(adt)
subprocess.check_call([sys.executable, os.path.join(here, 'mkpayload.py'), a.kernel, os.path.join(t, 'adt'),
                       os.path.join(t, 'payload'), '--cmdline', cmd])
code = shim[:po]
if a.shim:
    code = open(a.shim, 'rb').read()
    assert code[56:60] == b'ARM\x64' and code.find(b'SWEETXNU', 0x1000) % 0x1000 != 0, 'not a bare shim Image'
    code = code + bytes(-len(code) % 0x1000)     # the payload starts at the first 4K boundary after _end
shim = bytearray(code + open(os.path.join(t, 'payload'), 'rb').read())
struct.pack_into('<Q', shim, 16, len(shim))
dto = (0x1000 + len(shim) + 0xfff) & ~0xfff
total = dto + len(dtb)
assert total <= 0x04000000, 'container larger than the reserved 64 MB'
c = bytearray(total)
struct.pack_into('<6I', c, 0, 0x50554E58, total - 8, 0x1000, len(shim), dto, len(dtb))
c[0x1000:0x1000 + len(shim)] = shim
c[dto:dto + len(dtb)] = dtb
raw = bytearray(fd) + c
struct.pack_into('<QQQ', raw, 8, 0, (len(raw) + 0xfff) & ~0xfff, 0xa)
open(os.path.join(t, 'Image'), 'wb').write(raw)
subprocess.check_call('cd %s && mkdir r && cd r && find . | cpio -o -H newc --quiet | gzip -9 > ../ramdisk.bin' % t, shell=True)
subprocess.check_call([sys.executable, os.environ['MKBOOTIMG'], '--header_version', '4', '--kernel', os.path.join(t, 'Image'),
                       '--ramdisk', os.path.join(t, 'ramdisk.bin'), '--os_version', '13.0.0', '--os_patch_level', '2025-01',
                       '--cmdline', 'console=null', '-o', a.out])
print('%s: kernel %#x bytes; boot-args: %s' % (a.out, len(raw), cmd))
