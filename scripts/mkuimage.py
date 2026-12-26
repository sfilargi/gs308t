#!/usr/bin/env python3
"""Wrap an LZMA kernel in a U-Boot legacy header with Netgear's GS308T magic (NGC5)."""
import struct, sys, time, zlib
src, dst, name = sys.argv[1], sys.argv[2], sys.argv[3].encode()[:32]
LOAD = ENTRY = 0x80100000
data = open(src, "rb").read()
def header(hcrc):
    # os 5 = Linux, arch 5 = MIPS, type 2 = kernel, compression 3 = LZMA
    return struct.pack(">7I4B32s", 0x4E474335, hcrc, int(time.time()), len(data), LOAD, ENTRY,
                       zlib.crc32(data), 5, 5, 2, 3, name)
open(dst, "wb").write(header(zlib.crc32(header(0))) + data)
print(f"{dst}: {len(data) + 64} bytes")
