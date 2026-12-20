#!/usr/bin/env python3
"""Update modules in a Cannon split v3 vendor ramdisk. Never writes a device.

Use the unpadded vendor_boot-v3.img from split_boot_v3.py or a previous
output from this script. Keep the original module filenames. New modules
must be supplied after their dependencies.
"""
import argparse
import gzip
import hashlib
from pathlib import Path
import re
import struct

from pack_boot import entry, read_cpio
from split_boot_v3 import pack, pad

LOAD = 'lib/modules/modules.load'
RELEASE = b'6.18.39-android17-6-g17b650a4e41b-ab17093686-4k'


def unpack(data):
    if struct.unpack_from('<8sII', data) != (b'VNDRBOOT', 3, 4096):
        raise ValueError('Expected Cannon v3 vendor_boot')
    header, dtb_size = struct.unpack_from('<II', data, 2096)
    size, = struct.unpack_from('<I', data, 24)
    end = 4096 + size
    offset = (end + 4095) & ~4095
    dtb = data[offset:offset + dtb_size]
    # Cannon carries one FDT in an Android DT table, not a bare FDT.
    if (header != 2112 or struct.unpack_from('>6I', dtb) !=
            (0xd7b7ab1e, dtb_size, 32, 32, 1, 32)
            or struct.unpack_from('>II', dtb, 32) != (dtb_size - 64, 64)
            or struct.unpack_from('>I', dtb, 64)[0] != 0xd00dfeed
            or len(dtb) != dtb_size or any(data[end:offset])
            or data[offset:] != pad(dtb)):
        raise ValueError('Unexpected layout, DTB, padding or trailing payload')
    files = read_cpio(gzip.decompress(data[4096:end]))
    order = files[LOAD][1].decode('ascii').split()
    if (len(order) != len(set(order)) or 'wmt_drv.ko' not in order
            or not all(files['lib/modules/' + name][1] for name in order)):
        raise ValueError('Incomplete or duplicate modules.load')
    return files, order, dtb


def update(data, modules):
    files, order, dtb = unpack(data)
    seen = set()
    for path in modules:
        name = path.name
        blob = path.read_bytes()
        if (not re.fullmatch(r'[A-Za-z0-9_.-]+\.ko', name) or name in seen
                or not blob.startswith(b'\x7fELF\x02\x01')
                or struct.unpack_from('<HH', blob, 16) != (1, 183)
                or b'vermagic=' + RELEASE + b' ' not in blob):
            raise ValueError(f'Invalid, duplicate or incompatible module: {name}')
        seen.add(name)
        key = 'lib/modules/' + name
        if name not in order:
            order.append(name)
            files[key] = entry(0o100644, blob)
        else:
            files[key] = (files[key][0], blob)
    files[LOAD] = (files[LOAD][0], ('\n'.join(order) + '\n').encode('ascii'))
    ramdisk = pack(files)
    hdr = bytearray(data[:4096])
    struct.pack_into('<I', hdr, 24, len(ramdisk))
    image = bytes(hdr) + pad(ramdisk) + pad(dtb)
    if len(image) > 32 << 20:
        raise ValueError('vendor_boot exceeds 32 MiB')
    checked, new_order, new_dtb = unpack(image)
    if (new_order != order or new_dtb != dtb or checked.keys() != files.keys()
            or any(checked[k][1] != files[k][1] for k in files)):
        raise ValueError('vendor_boot round trip failed')
    return image


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('modules', type=Path, nargs='+')
    args = parser.parse_args()
    out = update(args.input.read_bytes(), args.modules)
    with args.output.open('xb') as f:
        f.write(out)
    print(args.output, len(out), hashlib.sha256(out).hexdigest())
    _, order, dtb = unpack(out)
    print(len(order), 'modules, dtb sha256', hashlib.sha256(dtb).hexdigest())
