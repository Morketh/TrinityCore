"""Map recovered CKeys to EKeys through the encoding table.

For each recovered file: does the encoding table know it, and does its EKey resolve
against the EKey pages? Writes ckey-ekey-map.json (recovered set only) and prints
counts. Read-only with respect to the client.
"""

import hashlib
import json
import os

EN = "/tmp/en_table.bin"
CK_HDR, CK_PAGES = 10804477, 11578269
EK_HDR, EK_PAGES = 110623645, 111131581
CK_COUNT, EK_COUNT, PAGE = 24181, 15873, 4096
ROOT = "/home/admiral/Games/TWW-63704-recovered"
OUT = os.path.join(ROOT, "ckey-ekey-map.json")


def load_ckey_entries(blob):
    mapping = {}
    total = 0
    for i in range(CK_COUNT):
        page = blob[CK_PAGES + i * PAGE:CK_PAGES + i * PAGE + PAGE]
        pos = 0
        while pos + 22 <= PAGE:
            count = int.from_bytes(page[pos:pos + 2], "little")
            if count == 0 or count > 1024:
                count = int.from_bytes(page[pos:pos + 2], "big")
            if count == 0 or count > 1024:
                break
            if pos + 22 + count * 16 > PAGE:
                break
            ckey = bytes(page[pos + 6:pos + 22])
            size = int.from_bytes(page[pos + 2:pos + 6], "big")
            ekeys = [bytes(page[pos + 22 + k * 16:pos + 22 + (k + 1) * 16]) for k in range(count)]
            if ckey not in mapping:
                mapping[ckey] = {"size": size, "ekeys": ekeys}
            total += 1
            pos = pos + 22 + count * 16
    return mapping, total


def load_ekey_pages(blob):
    """EKey page record is 25 bytes: EKey[16] + FileOffsetBE[5] + EncodedSize[4].

    Established empirically: stride 25 is the only stride for which sampled pages
    are sorted ascending (5/5 pages), which the format requires. Stride 18 (the
    CascLib struct's trimmed 9-byte key) does not align with the on-disk page.
    """
    keys = set()
    records = 0
    STRIDE = 25
    for i in range(EK_COUNT):
        page = blob[EK_PAGES + i * PAGE:EK_PAGES + i * PAGE + PAGE]
        pos = 0
        while pos + STRIDE <= PAGE:
            ekey = bytes(page[pos:pos + 16])
            if ekey == b"\x00" * 16:
                break
            archive = page[pos + 16]
            offset = int.from_bytes(page[pos + 17:pos + 21], "big")
            encoded = int.from_bytes(page[pos + 21:pos + 25], "big")
            keys.add((ekey, archive, offset, encoded))
            records += 1
            pos += STRIDE
    return keys, records


def main():
    blob = open(EN, "rb").read()
    print("encoding sha256:", hashlib.sha256(blob).hexdigest()[:16])
    mapping, total = load_ckey_entries(blob)
    print("ckey records:", total, "distinct:", len(mapping))
    ekey_rows, ekey_records = load_ekey_pages(blob)
    print("ekey records:", ekey_records, "distinct (key,archive,offset,size):", len(ekey_rows))
    ekey_prefixes = {row[0] for row in ekey_rows}
    print("distinct ekeys:", len(ekey_prefixes))

    with open(os.path.join(ROOT, "extraction-manifest.json"), encoding="utf-8") as handle:
        recovered = [bytes.fromhex(item["ckey"]) for item in json.load(handle)["items"]]

    result = []
    known = 0
    resolved = 0
    multi = 0
    for ckey in recovered:
        entry = mapping.get(ckey)
        if entry is None:
            result.append({"ckey": ckey.hex(), "known": False})
            continue
        known += 1
        ekeys = entry["ekeys"]
        if len(ekeys) > 1:
            multi += 1
        hit = False
        for ekey in ekeys:
            if ekey in ekey_prefixes:
                hit = True
                break
        if hit:
            resolved += 1
        result.append({
            "ckey": ckey.hex(),
            "known": True,
            "size": entry["size"],
            "ekeys": [e.hex() for e in ekeys],
            "ekey_resolved": hit,
        })

    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump({"recovered": len(recovered), "known": known,
                   "ekey_resolved": resolved, "multi_ekey": multi,
                   "items": result}, handle, indent=1)

    print("\nrecovered files:        %d" % len(recovered))
    print("present in encoding:    %d" % known)
    print("EKey resolves to pages: %d" % resolved)
    print("multi-EKey entries:     %d" % multi)
    print("map: %s" % OUT)


if __name__ == "__main__":
    main()
