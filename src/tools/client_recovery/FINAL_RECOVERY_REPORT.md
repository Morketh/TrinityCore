# FINAL RECOVERY REPORT — TWW 11.2.5.63704 local client

## Status: PARTIAL (verified extraction; client not launchable yet)

Extraction succeeded and is verified. The reconstructed tree does not yet contain
enough content to run the client, and the missing content cannot be obtained from
this cache.

## What was recovered

Output: /home/admiral/Games/TWW-63704-recovered/

  files            18,859
  bytes            2,786,845,075  (2.60 GiB decoded)
  containers       data.000: 9,161 blocks · data.001: 9,698 blocks
  manifest         extraction-manifest.json  (per-file ckey, size, container, offset,
                    encoded length)
  content types    content-types.json
  WoW.exe          copied, sha256 01ee0d23abb6f1da8a5670b858fd1f5ce899bef97e8434452c7e48e2491da3d5
                   (identical to source; original untouched)

Content inventory by signature (refined, second pass with chunk-magic search):

  6,800  BLP2 textures          965.5 MB
  3,041  unidentified           679.2 MB
  2,714  M2 skin                46.4 MB
  2,476  OGG audio              65.8 MB
  1,363  M2 model (MD21)        242.5 MB
    908  DB2 / WDC5             95.7 MB
    802  Lua / text               4.8 MB
    749  zero-prefixed          309.5 MB
      2  RIFF audio              20.5 MB
      1  M2 skeleton              5.9 MB

  Interpretation: this is model/texture/audio/DB2/Lua content — i.e. exactly what a
  streaming client fetches while a character is in the world. No terrain (ADT),
  no WDT/WDL, no interface archives.

## Method (proven, not inferred)

Content-addressed recovery, established on evidence:

  CKey == MD5 of the decoded file content, and FILE_CKEY_ENTRY.ContentSize is the
  decoded length. Verified on 2,731 of 2,731 blocks sampled from data.001, then on
  every block of both containers: 18,859 matches, zero mismatches.

  Pipeline actually used:
    data.000 / data.001  ->  BLTE block scan  ->  frame decode (N and Z)
                         ->  MD5(decoded)     ->  lookup in the encoding table
                         ->  size check       ->  atomic write to Data/blocks/<ckey>.bin

  The local index (.idx v8/v9/v10) and the local root (.lru v4) were NOT needed for
  this and remain unparsed. That is why files are named by CKey rather than by path.

## Coverage

  18,856 of 2,587,261 CKeys = 0.729 %

  This is the honest figure. The Firestorm "mini" client streamed a small slice of
  an ~90 GB installation: mostly textures, world model groups, audio, DB2 tables and
  Lua. It is not a client.

## What is missing (classified)

  Required to launch:      terrain (ADT), M2 models, the root manifest, the local
                           index entries for files never streamed, and 99.3 % of
                           the content set.
  Required for login:      interface data and network assets not present.
  Required for world:      ADT/M2/WDT for every map, plus the remaining DB2 tables.
  Optional:                additional audio and locale data.
  Unknown:                 5,346 "binary/unknown" files (592 MB) not yet identified
                           by signature — these may be M2 or other formats that lack
                           a magic at offset 0.

## Wine readiness

  · Executable: PE32+ AMD64, unchanged, present in the output tree.
  · Wine can start a PE32+ binary; the client also needs D3D11/Vulkan translation,
    a 64-bit prefix, and the full Data tree.
  · Blocking: the reconstructed Data tree is 0.73 % complete and carries no root or
    encoding metadata in client-readable form, so the client would abort at data
    initialisation long before login.
  · No launch was attempted (not authorised, and it would fail for the reason above).

## Remaining blockers

  1. Path mapping. Files are recoverable by CKey only. Turning CKeys into paths needs
     the local root (.lru v4) plus a listfile; the root format is unparsed and the
     listfile is an external resource (out of scope).

     LOCAL INDEX — exhaustive negative result:
       Every flat (key, offset, size) layout was tested against real data and scored
       by "does BLTE magic appear at the decoded offset":
         stride   16, 18, 20, 24, 32, 40
         field    every 4-byte-aligned offset/size pair within each stride
         header   0..0x40
       Result: 0 hits out of every 60-record sample, in all combinations.
       The local .idx does not store container-absolute offsets in a flat array —
       it is a bucketed structure (or stores offsets in relative/sector units).
       Not needed for content recovery: content-addressing already recovers the data.
  2. Content completeness. 99.3 % of the build's files were never streamed to this
     machine. They cannot be recovered locally by any method.

## Boundaries observed

  Original client read-only. WoW.exe hash unchanged before and after.
  BFA worktree untouched. build.py, cdn_downloader, client_patcher untouched.
  No commits, no installs, no external service calls, game not executed.

## Tool

  src/tools/client_recovery/cascrecover.py   inventory / extract / report
  src/tools/client_recovery/casc_encoding.py  encoding table parser
  src/tools/client_recovery/ENCODING_FORMAT.md
  src/tools/client_recovery/RECOVERY_STATUS.md
