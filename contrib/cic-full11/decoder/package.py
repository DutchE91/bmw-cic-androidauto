#!/usr/bin/env python3
"""h264blob.bin (AAPB) from a build dir, same checks as cpl/tools/build.py h264_blob(). Usage: package.py <dsp-c64avc dir> <out>"""
import re, struct, sys, hashlib
from pathlib import Path

d, out = Path(sys.argv[1]), Path(sys.argv[2])
data = (d / 'blob.bin').read_bytes()
bmap = (d / 'blob.map').read_text()
w = lambda off: struct.unpack_from('<I', data, off)[0]
assert len(data) >= 0x24 and len(data) % 4 == 0 and w(0) == 0x42435641, 'no AVCB header'
assert w(4) in (1, 2), f'header version {w(4)}'
addr = w(0x1c) - len(data)
m = re.search(r'ENTRY POINT SYMBOL: "_blob_header"\s+address: ([0-9a-fA-F]+)', bmap)
assert m and int(m[1], 16) == addr, 'blob_header address mismatch'
for off in (0x0c, 0x10, 0x14, 0x18):
    assert addr <= w(off) < addr + len(data), f'+0x{off:x} outside'
h = 2166136261
for c in data:
    h = ((h ^ c) * 16777619) & 0xffffffff
out.write_bytes(struct.pack('<5I', 0x42504141, 1, addr, len(data), h) + data)
print(f'{out}: 0x{addr:08x}..0x{addr + len(data):08x}, {len(data)} bytes, v{w(4)}, fnv 0x{h:08x}, '
      f'sha256 {hashlib.sha256(out.read_bytes()).hexdigest()}')
