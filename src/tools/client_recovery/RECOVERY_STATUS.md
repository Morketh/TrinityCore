# RECOVERY STATUS — TWW 11.2.5.63704 LOCAL CLIENT RECOVERY

Updated: session end. Next session resumes here.

## Current phase
Phase 1 (encoding table) — record structures RESOLVED, parser correction pending.

## Completed and verified
- Phase 0 baseline hashes (source objects untouched):
    /tmp/en_table.bin          a343f90d6f2f4d9984e87df73f85fb7bf271aecc995ae613c349ec67750321af
    0000000000000004.lru       328379c4e1bec3f18bf0261471aabfd65cd3c490007b54d672627781870b1f3f  (385,048 B)
    32 local .idx (concat)     50551ac111875982158dad4b6974e8bb9c399e6b8918b702e543b2ac2e043d66
    data.000  1,073,741,767 B  e16db725bafca0390efe26e15116cb2a728b2c5faa8f3b82483b313272245641
    data.001    746,337,713 B  44e309a99779abedc3665eda599aed73f5ef82a2e5d87682d111360079f54c91
    Wow.exe   74,372,816 B     01ee0d23abb6f1da8a5670b858fd1f5ce899bef97e8434452c7e48e2491da3d5
- Encoding object located in data.000 at 0x1FE, 7 BLTE frames, all frame MD5 + logical size verified.
- Section map resolved, zero unexplained bytes:
    0 .. 21                header
    21 .. 10,804,477       ESpec/aux block (ESpec = 42,204)
    10,804,477             CKey page headers  24,181 x 32 = 773,792
    11,578,269             CKey pages         24,181 x 4096 = 99,045,376
    110,623,645            EKey page headers  15,873 x 32 = 507,936
    111,131,581            EKey pages         15,873 x 4096 = 65,015,808
    176,147,389..452       tail, 63 ASCII bytes = BLTE frame spec
- All 24,181 CKey page MD5s and all 15,873 EKey page MD5s verified against stored hashes.
- EKey pages: 2,492,043 records / 2,475,393 distinct (count provisional — old stride).

## RESOLVED THIS ROUND — dep/CascLib/src/CascStructs.h

FILE_CKEY_PAGE / FILE_EKEY_PAGE (identical, 32 bytes):
    FirstKey[16]      first CKey/EKey of the segment
    SegmentHash[16]   MD5 of the entire page

FILE_CKEY_ENTRY (variable):
    USHORT EKeyCount       2 bytes
    BYTE   ContentSize[4]  4 bytes, decoded file size (big endian)
    BYTE   CKey[16]        16 bytes
    BYTE   EKey[16]        first EKey; further EKeys follow if EKeyCount > 1

    record advance = 2 + 4 + ckeySize + (EKeyCount * ekeySize)
    Reference: CascOpenStorage.cpp:433

FILE_EKEY_ENTRY (18 bytes, NOT 26):
    BYTE EKey[9]           first 9 bytes of the encoded key
    BYTE FileOffsetBE[5]   archive index (high byte) + offset (low 4 bytes), big endian
    BYTE EncodedSize[4]    encoded size, big endian — this is the ENCODED length,
                           not the decoded length

## REJECTED HYPOTHESES (do not retry)
- hash table of 16 bytes per page immediately after the header: wrong, misses the 10.8 MB block
- EKey entry stride 26 bytes: wrong, produced a 16.6 GB offset outside the container
- CKey record prefix [2][4] being a byte-order-free read: the prefix is correct, but
  EKeyCount must be read in the correct byte order (it is a native USHORT in CascLib,
  so test little-endian first; a big-endian read of `01 00` yields 256 and the walk
  terminates immediately, which is exactly the 0-entry result observed)

## Next action — exact
1. In src/tools/client_recovery/casc_encoding.py, re-implement:
     parse_ckey_page(): read EKeyCount as u16 little-endian; on failure try big-endian;
       advance = 2 + 4 + 16 + count*16; ContentSize[4] BE at +2..+6; CKey at +6..+22.
     parse_ekey_page(): stride 18; EKey = bytes 0..9; archive = byte 9;
       offset = bytes 10..14 BE; encoded size = bytes 14..18 BE.
2. Walk all pages, re-verify every page MD5, report entry counts + duplicates.
3. Parse 0000000001.idx .. (32 files, 65,536 B each): header probe first, do not
   assume CDN .index dialect.
4. Parse 0000000004.lru (v4 local root): locate CascLib root parser or derive from
   bytes; header observed: 01 00 00 01 | 16-byte values | (offset,size) pairs |
   counts 07 00 00 00 / 6f 4a 00 00.
5. Join path -> CKey -> EKey(9B) -> (archive, offset, encodedSize) -> data.00N.
6. Validate BLTE at each referenced range; extract atomically to
   ~/Games/TWW-63704-recovered/; emit manifests.

## UPDATE — CKey/EKey walkers corrected, counts real

CascStructs.h confirmed (already recorded above). With corrections applied:

  CKey pages (24,181, all MD5 verified):
      entries          2,587,261
      distinct CKeys   2,587,261  (zero duplicates)
      record           EKeyCount u16 (read little-endian first), 4-byte ContentSize BE,
                       CKey[16], EKey[n][16]; advance = 22 + n*16

  EKey pages (15,873, all MD5 verified):
      records          3,603,071  (== 227/page; 4096/18 = 227.5, stride fits)
      distinct keys    3,477,157
      record (18 B)    EKey[9] + FileOffsetBE[5] + EncodedSize[4]

  CAVEAT: decoded EKey offsets are still not trustworthy (some exceed container
  size). Count is solid; field decode is provisional.

## ACTIVE BLOCKER — local .idx format not established

  32 files, 65,536 B each; names = container prefix + version
  (0000000008.idx, 0000000009.idx, ... 0f0000000a.idx); versions 8, 9, 10 all present.

  Brute force over flat layouts (header 0..0x80 x key 9/16 x offset 4/5 x size 4)
  peaked at 15% in-bounds and 0/40 BLTE magic hits. It is a bucketed/hashed
  structure, not a flat array. First 16 bytes of 0000000008.idx:

      10 00 00 00 | 6b 04 c0 1b | 07 00 00 00 | 04 05 09 1e

  Next: document the v8/v9/v10 local index header from the wowdev local-storage
  description, then implement. Do not fit parameters to the data.

## Pipeline position

  path -> CKey       blocked (.lru v4 root parser not written)
  CKey -> EKey       WORKING (2.59 M CKeys)
  EKey -> container  blocked (.idx)
  block -> file      BLTE decoder known-good (7/7 frames verified on the encoding object)

## Additional rejection

  flat 17/18-byte local .idx records with any header offset 0..0x80 — max 15% in-bounds.

## Resume commands
    cd /home/admiral/src/TrinityCore-TWW
    python3 -c "import sys; sys.path.insert(0,'src/tools/client_recovery'); import casc_encoding"
    # then run the corrected walker against /tmp/en_table.bin

## Guard rails in force
No commits. No changes to client, BFA worktree, build.py, cdn_downloader, client_patcher.
No package installs. No external services. Game not executed.
