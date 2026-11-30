# Test fixtures

## 0200000009.idx — captured, not synthetic

Provenance: copied byte-for-byte from the local CASC storage of a real World of
Warcraft 11.2.5.63704 client install, written by the client itself:

    <client>/Data/data/0200000009.idx

Properties: 65,536 bytes, single page, bucket 2, sub-index version 9,
1,234 entries, FILE_INDEX_HEADER_V2 with IndexVersion 7.

SHA-256: 4db2c65d16f6423d8360aa73862f11835335690e212645e03f2e7c5adbeddfc1

Do not modify this file. `tests/test_main.cpp` (T4) parses it and then rebuilds
it from the parsed entries; the rebuilt bytes must equal the captured bytes
exactly, so any format assumption that drifts from the client's own output shows
up as a diff rather than as a silent regression.

## Synthetic fixtures

Every other fixture is constructed in-process by the test binary:

- BLTE streams (T1) are built by `buildBlte()`, which emits the header and frame
  table exactly as the client does (36-byte header for one frame, 60 for two).
- Archive indexes (T2, T3, T9, T10) are built by `buildArchiveIndex()`. The
  footer checksum and per-block MD5 TOC entries are real; the `tocHash` field is
  written with a fixed placeholder because the reader does not verify it, and no
  captured index is available that would establish what the client puts there.
  These fixtures are therefore explicitly synthetic.
- Endpoint templates (T6) are plain byte buffers, not real executables. The
  scanner reads bytes only and never parses, executes or modifies an
  executable.

## Large artifacts deliberately not committed

The merged group index (119 MB) and the patch group index (31 MB) from the same
client are too large for the repository. T12 reads them from a live client tree
via the `CLIENT_DIR` environment variable and skips cleanly when it is
unset.
