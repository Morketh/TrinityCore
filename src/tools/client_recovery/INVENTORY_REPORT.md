# RECOVERY INVENTORY AND VALIDATION — TWW 11.2.5.63704

Scope: work performed on the existing 18,859-block extraction. Nothing was
re-extracted or overwritten.

## 1. Manifest validation

`extraction-manifest.json` verified against the files on disk, per record
(existence, size, MD5 == CKey):

    manifest items      18,859
    verified            18,859
    missing             0
    size mismatch       0
    hash mismatch       0
    verified bytes      2,786,845,075
      data.000          9,161 files   1,466,538,152 B
      data.001          9,698 files   1,320,306,923 B

Report: `verification-report.json`.

## 2. BLTE payload classification

Every extracted block decoded through the frame walker: header size validated,
frame count reconciled against header size (12 + count*24 == headerSize), each
frame decoded by mode, and each frame's logical size checked.

    valid, fully decoded      18,859
    malformed / incomplete         0
    unsupported modes              0   (modes N and Z only)

Content is therefore internally consistent, not merely present.

## 3. CKey and EKey mapping

    CKey records in encoding table     2,587,261 (all distinct)
    EKey records in EKey pages         2,587,279 (all distinct)
    recovered files present in table      18,859 / 18,859   (100 %)
    recovered EKeys resolving to pages    18,859 / 18,859   (100 %)
    multi-EKey CKey entries                    0

Map: `ckey-ekey-map.json` (per recovered file: ckey, size, ekey, resolved flag).

## 4. EKey page record format — CORRECTED

The on-disk EKey page record is **25 bytes**, not the 18 implied by CascLib's
trimmed-key struct:

    EKey[16]  +  FileOffsetBE[5]  +  EncodedSize[4]

Evidence: stride 25 is the only stride for which sampled pages are sorted
ascending (5/5 pages); stride 18 fails sortedness on 5/5, and stride 18 also
yields garbage keys with embedded zero runs. With 25, records/page = 163 and the
total (2,587,279) matches the CKey population, which no wrong stride does.

Cross-check against local data, 500-file sample:

    EKey.EncodedSize == local block encoded length   500 / 500
    EKey.offset      == local container offset         0 / 500
    EKey.archive byte == 0                             500 / 500

So the EKey pages describe the **CDN** archive layout (archive 0 of the CDN set),
while our blocks sit at different offsets in the local containers. The encoded
sizes agreeing exactly is independent proof that the recovered blocks are the
same objects the encoding table describes.

## 5. Local root (.lru v4) — negative result, with evidence

Searched `0000000004.lru` (385,048 B) for the recovered keys:

    verbatim 16-byte CKeys found          0 of 400 sampled
    9-byte prefix matches                 0 of 200 sampled
    flat (id, ckey) layouts scored        0 hits, strides 16/20/24/28/32/40,
                                          headers 0/4/8/12/16/32, every alignment

Conclusion: this local root does not enumerate the streamed content. It cannot
supply CKey → path (or CKey → fileDataID) for the recovered set. Path assignment
therefore cannot come from the local root, and a listfile would not help either,
because there is no key to attach a name to.

## 6. Local index (.idx v8/v9/v10) — still unresolved

Exhaustive flat-layout search (strides 16/18/20/24/32/40, every 4-byte field pair,
headers 0…0x40), scored by "does BLTE magic appear at the decoded offset":
**0 hits in every combination**. It is bucketed or uses relative offsets. Not
required for content recovery; recorded as open.

## 7. Content inventory (verified files, by signature)

    6,800  BLP2 textures        965.5 MB
    3,041  unidentified          679.2 MB
    2,714  M2 skin                46.4 MB
    2,476  OGG audio              65.8 MB
    1,363  M2 model (MD21)       242.5 MB
      908  DB2 / WDC5             95.7 MB
      802  Lua / text              4.8 MB
      749  zero-prefixed         309.5 MB
        2  RIFF audio             20.5 MB
        1  M2 skeleton             5.9 MB

Confidence: all 18,859 are content-verified (MD5 == CKey). Type attribution is
signature-based and therefore high for BLP2/OGG/DB2/M2/SKIN/Lua, low for the
3,041 unidentified and the 749 zero-prefixed files.

## 8. What is usable without external data

Directly usable as-is (complete, verified files, no external data needed):

    textures (BLP2), audio (OGG/RIFF), models (MD21), skins, skeletons,
    DB2 tables, Lua source

Not obtainable without external data:

    human-readable names/paths for any of the above
    the 99.27 % of the build that was never streamed
    a launchable client (needs terrain, interface, root/encoding in client form)
