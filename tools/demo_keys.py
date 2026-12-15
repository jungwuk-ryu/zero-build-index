#!/usr/bin/env python3
"""Print four demo keys of a SOSD uint32 file: the first key, the first key + 1,
the last key and 2^32 - 1 (used by scripts/quickstart.*)."""
import struct, sys
with open(sys.argv[1], "rb") as f:
    n = struct.unpack("<Q", f.read(8))[0]
    first = struct.unpack("<I", f.read(4))[0]
    f.seek(8 + 4 * (n - 1))
    last = struct.unpack("<I", f.read(4))[0]
print(first, first + 1, last, 4294967295)
