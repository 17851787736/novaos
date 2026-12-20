"""Write STORE-only ZIP archives for NovaOS 1.0 packages.

The kernel's apj reads zip central directories and copies entries out
uncompressed, so packages are built with method 0 only - no deflate in the
kernel, no decompressor to get wrong.  Everything else (CRC-32, local headers,
central directory, EOCD) is the real format, so a package can be opened by any
zip tool on a desktop machine.
"""

import struct
import zlib

DOS_DATE_1980 = (0 << 9) | (1 << 5) | 1
DOS_TIME_0 = 0


def store_zip(entries):
    """entries: list of (name, bytes).  Returns the archive bytes."""
    out = bytearray()
    central = bytearray()
    for name, data in entries:
        name_b = name.encode("utf-8")
        crc = zlib.crc32(data) & 0xFFFFFFFF
        offset = len(out)
        out += b"PK\x03\x04"
        out += struct.pack("<HHHHH", 20, 0, 0, DOS_TIME_0, DOS_DATE_1980)
        out += struct.pack("<III", crc, len(data), len(data))
        out += struct.pack("<HH", len(name_b), 0)
        out += name_b
        out += data

        central += b"PK\x01\x02"
        central += struct.pack("<HHHHHH", 20, 20, 0, 0, DOS_TIME_0, DOS_DATE_1980)
        central += struct.pack("<III", crc, len(data), len(data))
        central += struct.pack("<HHHHH", len(name_b), 0, 0, 0, 0)   # name/extra/comment/disk/internal
        central += struct.pack("<II", 0, offset)                     # external attrs, local header offset
        central += name_b

    cd_offset = len(out)
    out += central
    out += b"PK\x05\x06"
    out += struct.pack("<HHHHIIH", 0, 0, len(entries), len(entries),
                       len(central), cd_offset, 0)
    return bytes(out)


def manifest(name, version, kind, entry, desc="", minver=""):
    text = "name=%s\nversion=%s\nkind=%s\nentry=%s\n" % (name, version, kind, entry)
    if desc:
        text += "desc=%s\n" % desc
    if minver:
        text += "minver=%s\n" % minver
    text += "built=2026-12-20\n"
    return text.encode("utf-8")
