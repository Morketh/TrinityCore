"""Encoding table (EN) reader for local CASC recovery.

Format established from CascLib (dep/CascLib/src/CascOpenStorage.cpp:383-500 and
CascCommon.h:161-170):

  offset  field              width
  0       magic 'EN'         2
  2       version            1   (must be 1)
  3       ckey size          1   (16)
  4       ekey size          1   (16)
  5       ckey page size     2   big endian, multiplied by 1024
  7       ekey page size     2   big endian, multiplied by 1024
  9       ckey page count    4   big endian
  13      ekey page count    4   big endian
  17      (reserved)         4

  then ckey page hashes  (ckey page count * 16 bytes, md5 of each page)
  then ekey page hashes  (ekey page count * 16 bytes, md5 of each page)
  then ckey pages, then ekey pages, each page page_size bytes.
"""

import hashlib
import struct


class EncodingError(Exception):
    pass


def read_header(blob):
    if len(blob) < 21:
        raise EncodingError("truncated encoding header")
    if blob[0:2] != b"EN":
        raise EncodingError("bad magic %r" % blob[0:2])
    version = blob[2]
    if version != 1:
        raise EncodingError("unsupported version %d" % version)
    ckey_size = blob[3]
    ekey_size = blob[4]
    ckey_page_size = int.from_bytes(blob[5:7], "big") * 1024
    ekey_page_size = int.from_bytes(blob[7:9], "big") * 1024
    ckey_pages = int.from_bytes(blob[9:13], "big")
    ekey_pages = int.from_bytes(blob[13:17], "big")
    reserved = int.from_bytes(blob[17:21], "big")
    if ckey_size == 0 or ekey_size == 0:
        raise EncodingError("zero key size")
    if ckey_page_size == 0 or ekey_page_size == 0:
        raise EncodingError("zero page size")
    return {
        "version": version,
        "ckey_size": ckey_size,
        "ekey_size": ekey_size,
        "ckey_page_size": ckey_page_size,
        "ekey_page_size": ekey_page_size,
        "ckey_pages": ckey_pages,
        "ekey_pages": ekey_pages,
        "reserved": reserved,
    }


def layout_candidates(header, total):
    """Candidate offsets for the two hash tables. Deterministic, evidence driven."""
    hashes = (header["ckey_pages"] + header["ekey_pages"]) * 16
    pages = header["ckey_pages"] * header["ckey_page_size"] + \
        header["ekey_pages"] * header["ekey_page_size"]
    out = []
    start = 21
    out.append(("hashes_after_header", start, start + hashes))
    trailing = total - pages - hashes
    if trailing > 21:
        out.append(("hashes_after_trailer", trailing, trailing + hashes))
    return out


def validate_layout(blob, header, hash_start, hash_end, sample=8):
    """Check md5 of the first N ckey pages against the hash table."""
    pages_start = hash_end
    ok = 0
    checked = 0
    for i in range(min(sample, header["ckey_pages"])):
        page_off = pages_start + i * header["ckey_page_size"]
        page = blob[page_off:page_off + header["ckey_page_size"]]
        if len(page) != header["ckey_page_size"]:
            break
        stored = blob[hash_start + i * 16:hash_start + i * 16 + 16]
        checked += 1
        if hashlib.md5(page).digest() == stored:
            ok += 1
    return ok, checked


def _file_size_length(page, pos):
    """CASC encodes the file size in 1..5 bytes, 7 bits each, high bit = continue."""
    length = 0
    while pos + length < len(page) and length < 5:
        byte = page[pos + length]
        length += 1
        if not byte & 0x80:
            return length
    return 0


def parse_ckey_page(page, ckey_size, ekey_size):
    """Record layout (CascLib DE_CKeyEntry):
         ckey[ckey_size], keyCount[1], ekey[keyCount][ekey_size], fileSize[1..5]
    A record whose ckey is all zeroes terminates the page."""
    entries = []
    pos = 0
    end = len(page)
    while pos + ckey_size + 1 <= end:
        ckey = page[pos:pos + ckey_size]
        if ckey == b"\x00" * ckey_size:
            break
        pos += ckey_size
        count = page[pos]
        pos += 1
        if count == 0:
            entries.append((ckey, []))
            continue
        if pos + count * ekey_size > end:
            break
        ekeys = []
        for _ in range(count):
            ekeys.append(page[pos:pos + ekey_size])
            pos += ekey_size
        size_len = _file_size_length(page, pos)
        if size_len == 0:
            entries.append((ckey, ekeys))
            break
        pos += size_len
        entries.append((ckey, ekeys))
    return entries


def parse(blob, hash_start, hash_end):
    header = read_header(blob)
    pages_start = hash_end
    ck_pages = header["ckey_pages"]
    ck_size = header["ckey_page_size"]
    ek_pages = header["ekey_pages"]
    ek_size = header["ekey_page_size"]

    ckey_entries = 0
    ekey_refs = 0
    empty = 0
    ckey_map = {}
    for i in range(ck_pages):
        off = pages_start + i * ck_size
        page = blob[off:off + ck_size]
        if len(page) != ck_size:
            raise EncodingError("truncated ckey page %d" % i)
        for ckey, ekeys in parse_ckey_page(page, header["ckey_size"], header["ekey_size"]):
            ckey_entries += 1
            if not ekeys:
                empty += 1
            ekey_refs += len(ekeys)
            if len(ekeys) == 1:
                ckey_map[ckey] = ekeys[0]
    return {
        "header": header,
        "ckey_entries": ckey_entries,
        "ekey_refs": ekey_refs,
        "empty_ckey_entries": empty,
        "ckey_map": ckey_map,
        "ekey_pages_offset": pages_start + ck_pages * ck_size,
        "ekey_pages_bytes": ek_pages * ek_size,
    }
