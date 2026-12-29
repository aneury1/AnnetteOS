#!/usr/bin/env python3
"""Build an AnnetteOS initrd image.

Format (little endian):
    magic[4] = "ANNI"
    count    : u32
    entries  : count * { name[32], size u32, offset u32 }
    data     : file bytes at their offsets

Usage:
    mkinitrd.py output.img [name=path | path ...]
"""
import os
import struct
import sys

MAGIC = b"ANNI"
NAME_LEN = 32
MAX_FILES = 64


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    out_path = sys.argv[1]
    items = []
    for arg in sys.argv[2:]:
        if "=" in arg:
            name, path = arg.split("=", 1)
        else:
            path = arg
            name = os.path.basename(path)
        with open(path, "rb") as f:
            data = f.read()
        raw = name.encode("utf-8")
        if len(raw) >= NAME_LEN:
            print(f"mkinitrd: name too long (max {NAME_LEN - 1}): {name}", file=sys.stderr)
            return 1
        items.append((name, data))
    if len(items) > MAX_FILES:
        print(f"mkinitrd: too many files (max {MAX_FILES})", file=sys.stderr)
        return 1
    items.sort(key=lambda it: it[0])
    header_len = 8 + len(items) * (NAME_LEN + 8)
    body = bytearray()
    entries = bytearray()
    for name, data in items:
        off = header_len + len(body)
        raw = name.encode("utf-8")
        entries += raw + b"\0" * (NAME_LEN - len(raw))
        entries += struct.pack("<II", len(data), off)
        body += data
    image = MAGIC + struct.pack("<I", len(items)) + bytes(entries) + bytes(body)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    # Keep the old file (and its mtime) when nothing changed so that the
    # kernel is only relinked when the initrd contents actually differ.
    try:
        with open(out_path, "rb") as f:
            if f.read() == image:
                print(f"mkinitrd: {out_path}: {len(items)} files, {len(image)} bytes (unchanged)")
                return 0
    except FileNotFoundError:
        pass
    with open(out_path, "wb") as f:
        f.write(image)
    print(f"mkinitrd: {out_path}: {len(items)} files, {len(image)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
