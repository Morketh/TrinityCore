#!/usr/bin/env python3

import hashlib
import struct
import sys
from pathlib import Path


def read_u16(data: bytes, offset: int) -> int:
    return struct.unpack_from("<H", data, offset)[0]


def read_u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def read_u64(data: bytes, offset: int) -> int:
    return struct.unpack_from("<Q", data, offset)[0]


def inspect(path: Path) -> None:
    data = path.read_bytes()

    print("========== PE REFERENCE IDENTITY ==========")
    print(f"File: {path}")
    print(f"Size: {len(data)} bytes")
    print(f"SHA256: {hashlib.sha256(data).hexdigest()}")

    if len(data) < 0x40:
        raise ValueError("Truncated DOS header")

    if data[0:2] != b"MZ":
        raise ValueError("Invalid DOS signature")

    pe_offset = read_u32(data, 0x3C)

    if pe_offset + 24 > len(data):
        raise ValueError("Truncated PE/COFF headers")

    if data[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise ValueError("Invalid PE signature")

    coff_offset = pe_offset + 4
    machine = read_u16(data, coff_offset)
    section_count = read_u16(data, coff_offset + 2)
    timestamp = read_u32(data, coff_offset + 4)
    optional_size = read_u16(data, coff_offset + 16)

    optional_offset = coff_offset + 20

    if optional_offset + optional_size > len(data):
        raise ValueError("Truncated optional header")

    magic = read_u16(data, optional_offset)

    if magic != 0x20B:
        raise ValueError(f"Expected PE32+, found optional magic 0x{magic:04X}")

    image_base = read_u64(data, optional_offset + 24)
    section_alignment = read_u32(data, optional_offset + 32)
    file_alignment = read_u32(data, optional_offset + 36)
    image_size = read_u32(data, optional_offset + 56)
    headers_size = read_u32(data, optional_offset + 60)

    section_table = optional_offset + optional_size
    section_table_end = section_table + section_count * 40

    if section_table_end > len(data):
        raise ValueError("Truncated section table")

    print()
    print("========== PE HEADER ==========")
    print(f"PE offset:           0x{pe_offset:X}")
    print(f"Machine:             0x{machine:04X}")
    print(f"Section count:       {section_count}")
    print(f"Timestamp:           {timestamp}")
    print(f"Optional header:     0x{optional_size:X}")
    print(f"Optional magic:      0x{magic:04X}")
    print(f"Image base:          0x{image_base:X}")
    print(f"Section alignment:   0x{section_alignment:X}")
    print(f"File alignment:      0x{file_alignment:X}")
    print(f"Image size:          0x{image_size:X}")
    print(f"Headers size:        0x{headers_size:X}")
    print(f"Section table:       0x{section_table:X}")

    print()
    print("========== SECTION TABLE ==========")

    for index in range(section_count):
        offset = section_table + index * 40
        raw_name = data[offset:offset + 8]
        name = raw_name.split(b"\0", 1)[0].decode("ascii", errors="replace")

        virtual_size = read_u32(data, offset + 8)
        virtual_address = read_u32(data, offset + 12)
        raw_size = read_u32(data, offset + 16)
        raw_offset = read_u32(data, offset + 20)
        characteristics = read_u32(data, offset + 36)

        print(
            f"{index}: {name!r} "
            f"VA=0x{virtual_address:X} "
            f"VS=0x{virtual_size:X} "
            f"RAW=0x{raw_offset:X}+0x{raw_size:X} "
            f"FLAGS=0x{characteristics:08X}"
        )


def main() -> int:
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <bfa_wow.exe>", file=sys.stderr)
        return 2

    path = Path(sys.argv[1])

    if not path.is_file():
        print(f"File not found: {path}", file=sys.stderr)
        return 2

    try:
        inspect(path)
    except (OSError, ValueError, struct.error) as error:
        print(f"Inspection failed: {error}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
