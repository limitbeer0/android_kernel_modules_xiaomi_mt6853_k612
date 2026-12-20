#!/usr/bin/env python3
"""Split a Cannon test250 file into unsigned v3 images. Never writes a device.

Run from an empty output directory with python3 .../split_boot_v3.py test250.img.
Requires an existing vendor_boot partition. Verified with 64 MiB boot and
32 MiB vendor_boot. A 128 MiB vendor_boot exhausted LK's AVB heap.
"""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct

from inspect_stock import boot_parts
from pack_boot import entry, read_cpio, write_cpio


def pack(files):
    blob = gzip.compress(write_cpio({**files, 'TRAILER!!!': entry(0)}), mtime=0)
    decoded = read_cpio(gzip.decompress(blob))
    for name, (meta, data) in files.items():
        if decoded[name][1] != data or decoded[name][0][1:4] != meta[1:4]:
            raise ValueError(name)
    return blob


def pad(data):
    return data + bytes(-len(data) % 4096)


def split(source):
    info, parts = boot_parts(source)
    if info['sha256'] != 'b2e791b23419ae78191962667384ca00daa584b525cd666a6f1ce958d444cff9':
        raise ValueError('Expected Cannon test250, with the original Android init in init.real')
    files = read_cpio(gzip.decompress(parts['ramdisk']))
    generic = pack({'init': files.pop('init.real')})
    for name in ('init', 'sbin/ksud-v2-bridge', 'init.ksu-v2-bridge.rc', 'TRAILER!!!'):
        files.pop(name, None)
    load = files['lib/modules/modules.load'][1].decode().splitlines()
    if len(load) != 137 or not all(files['lib/modules/' + m][1] for m in load):
        raise ValueError('Incomplete vendor module list')
    vendor = pack(files)
    kernel, dtb = parts['kernel'], parts['dtb']
    boot_hdr = struct.pack('<8s4I16sI1536s', b'ANDROID!', len(kernel), len(generic),
                           int(info['os_version'], 16), 1580, bytes(16), 3, b'')
    vendor_hdr = struct.pack(
        '<8s5I2048sI16sIIQ', b'VNDRBOOT', 3, 4096, 0x40080000, 0x47c80000,
        len(vendor), info['cmdline'].encode(), 0x4bc80000, bytes(16),
        2112, len(dtb), 0x4bc80000)
    boot = pad(boot_hdr) + pad(kernel) + pad(generic)
    vb = pad(vendor_hdr) + pad(vendor) + pad(dtb)
    if len(boot) > 64 << 20 or len(vb) > 32 << 20:
        raise ValueError('Image exceeds partition capacity')
    return {'boot-v3.img': boot, 'vendor_boot-v3.img': vb}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    for name, image in split(parser.parse_args().source.read_bytes()).items():
        with open(name, 'xb') as output:
            output.write(image)
        print(name, len(image), hashlib.sha256(image).hexdigest())
