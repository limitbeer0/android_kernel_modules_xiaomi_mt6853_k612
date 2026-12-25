#!/usr/bin/env python3
"""Update only the vendor gzip member in Cannon test256-style v4 images."""
import argparse
import hashlib
from pathlib import Path
import struct
import zlib

from split_boot_v3 import pad
from update_vendor_v3 import unpack, update


def convert(data, modules):
    if struct.unpack_from('<8sII', data) != (b'VNDRBOOT', 4, 4096):
        raise ValueError('Expected Cannon v4 vendor_boot')
    size, = struct.unpack_from('<I', data, 24)
    if (struct.unpack_from('<I', data, 2096)[0] != 2128
            or struct.unpack_from('<4I', data, 2112) != (108, 1, 108, 0)
            or struct.unpack_from('<3I', data, len(data) - 4096) != (size, 0, 1)
            or any(data[-4096+108:])):
        raise ValueError('Expected one PLATFORM fragment without bootconfig')
    ram = data[4096:4096+size]
    first = zlib.decompressobj(31)
    first.decompress(ram)
    generic = first.unused_data
    second = zlib.decompressobj(31)
    second.decompress(generic)
    if not first.eof or not second.eof or second.unused_data:
        raise ValueError('Expected exactly two complete gzip members')
    vendor = ram[:-len(generic)]
    start = 4096 + len(pad(ram))
    if any(data[4096+size:start]):
        raise ValueError('Nonzero ramdisk padding')

    # Reuse all module, load-order and DT checks of the v3 packer.
    header = bytearray(data[:4096])
    struct.pack_into('<I', header, 8, 3)
    struct.pack_into('<I', header, 24, len(vendor))
    struct.pack_into('<I', header, 2096, 2112)
    header[2112:2128] = bytes(16)
    updated = update(bytes(header) + pad(vendor) + data[start:-4096], modules)
    _, _, dt = unpack(updated)
    length, = struct.unpack_from('<I', updated, 24)
    ram = updated[4096:4096+length] + generic
    header = bytearray(data[:4096])
    table = bytearray(data[-4096:])
    struct.pack_into('<I', header, 24, len(ram))
    struct.pack_into('<I', table, 0, len(ram))
    out = bytes(header) + pad(ram) + pad(dt) + bytes(table)
    if len(out) > 32 << 20:
        raise ValueError('vendor_boot exceeds 32 MiB')
    return out


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('modules', type=Path, nargs='+')
    args = parser.parse_args()
    image = convert(args.input.read_bytes(), args.modules)
    with args.output.open('xb') as f:
        f.write(image)
    print(args.output, len(image), hashlib.sha256(image).hexdigest())
