# cdn_downloader

Inspection and verification tooling for the NGDP/CDN side of a World of Warcraft
11.2.5.63704 client, plus the pieces a modern downloader needs that the 8.x tooling did not
have:

- an endpoint-profile scanner that understands 11.x URL templates as well as
  8.x discovery URLs;
- a route model that carries the content path from the cdns table instead of a
  hardcoded vendor prefix;
- a merged archive-group index parser and resolver;
- a writer for the local CASC storage index format the 11.x client actually
  uses (`FILE_INDEX_HEADER_V2`);
- a three-state source completeness model so a partial CDN is never reported as
  a complete installation.

It is deliberately independent of `bfa_cdn_downloader`: separate target, no
shared library, no behaviour change on the BFA side. The BLTE decoder, archive
index reader, Jenkins hashing and HTTP client were ported from the BFA tool and
kept behaviourally identical, because those formats did not change between 8.3.7
and 11.2.5.

## Build

Standalone:

    cmake -S . -B build -DDOWNLOADER_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j
    ctest --test-dir build --output-on-failure
    tests/run_tests.sh build/cdn_downloader_tests build/cdn_downloader

In the TrinityCore tree with `TOOLS=1` it registers `cdn_downloader` only.

Requirements: C++11 compiler, OpenSSL, zlib, pthreads. No other dependency.

## Use

Scan an executable and inspect a source end to end:

    cdn_downloader --exe "<client>/WoW.exe" \
                  --client-dir "<client>" \
                  --cdn-base http://<cdn-host> \
                  --probe

Verify a local storage index against its own guards:

    cdn_downloader --verify-index <client>/Data/data/0200000009.idx

Exit codes: 0 COMPLETE, 2 PARTIAL, 3 INVALID, 4 usage error. The probe never
treats a missing manifest as success: a mirror that serves archive payloads but
not root/encoding/install/download/size reports PARTIAL with the missing object
named and its URL.

## What is verified, and against what

- BLTE framing and modes: N and Z only, matching what 11.2.5 content uses in
  every sample taken. Unsupported modes fail with an explicit error; no
  speculative E/F support exists.
- Archive index dialect: unchanged from 8.x (revision 1, 8-byte footer hash),
  with 4-byte and 6-byte storage offsets both supported and tested.
- Merged group index: 16-byte key, 4-byte size, then a 16-bit archive index and
  a 32-bit offset. Verified against a captured 119 MB index and three
  cross-checked payload locations.
- Local storage index: `FILE_INDEX_HEADER_V2`, index version 7, guarded blocks,
  18-byte entries (9-byte key, 5-byte big-endian storage position, 4-byte
  little-endian size), 64 KiB pages. The writer reproduces a captured client
  file byte for byte.

## Known limitations

- Multi-page local indexes are not implemented. The writer refuses an entry set
  that does not fit one 64 KiB page rather than emitting a guessed layout; no
  captured multi-page file exists to validate against.
- `vfs-*` manifests (847 groups in the captured build) are parsed as counts only
  and never followed. They belong to full client installation, not to the
  archive-based server data path.
- The product config referenced by the versions table is encrypted and is not
  decoded.
- Root, encoding and install/download/size manifests are probed for presence
  only. Their internal formats were not verified, so the tool never claims to
  have validated them.
- Windows builds are expected to work (the ported HTTP client has a Winsock
  path) but were not exercised here.
