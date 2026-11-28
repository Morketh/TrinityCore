# BFA 8.3.7 / build 35662 client patch builder

Evidence-driven, transactional patcher for the prepared BFA 8.3.7
build 35662 client executable. C++11, OpenSSL libcrypto.

## Usage

    bfa_client_patcher <input-BFA-8.3.7-build-35662.exe> <output.exe>

Build both CLIs reproducibly:

    ./build_builder.sh [output-dir]     # defaults to ./out

Run every test suite:

    ./tests/run_all_tests.sh

## Input requirements

The input must match the recorded prepared executable identity
exactly, or it is rejected before any patch work begins:

- Size: 45,646,824 bytes
- SHA-256: `8177403a8708fe643478cf16f5e053fe969363eadb68a7243f77751fe725bcf9`
- PE identity: x64 (`0x8664`), 8 sections, timestamp `1598309257`,
  optional magic `0x020B`, image base `0x140000000`, section
  alignment `0x1000`, file alignment `0x200`, image size
  `0x2EFE000`, headers size `0x400`, PE offset `0x168`.

This is the known prepared executable. It has NOT been established
as a pristine Blizzard client, and its identity is not proof of an
unmodified original.

## Output semantics

- The output file must not already exist. An existing output is
  never overwritten or replaced; the run fails with EEXIST.
- Publication is atomic (temporary file + non-replacing publish).
- After publication the output is re-read from disk and its SHA-256
  is recomputed and compared against the staged digest before the
  run is reported as successful.
- An empty catalog or any failed validation stage aborts the run
  with no output published and the input untouched.
- On success the tool prints a machine-readable JSON build manifest
  between `MANIFEST-BEGIN` and `MANIFEST-END` markers, recording
  input/output paths, sizes, SHA-256 digests, on-disk verification,
  and every applied patch with RVA, file offset, and evidence.

Expected output for the current catalog (P004 + P006):

- Size: 45,646,824 bytes
- SHA-256: `7edb461b54a9e225735f7d5271f1aafce4977ca23074f28c801436777dbaa7ba`

## Safety model

Pipeline order (failure at any stage leaves the input untouched and
publishes nothing):

1. Load input; validate size, SHA-256, PE structure, PE identity.
2. Reject an empty patch catalog.
3. Validate the evidence catalog: every operation must have a
   matching, complete evidence record (patch ID, RVA, original
   bytes, replacement bytes, source, observation). Missing or
   mismatched evidence blocks publication.
4. Copy input into a staging buffer.
5. Validate every patch target against exact original bytes in the
   staged data; reject overlapping targets.
6. Apply all patches to the staging buffer.
7. Compute the output SHA-256.
8. Write a temporary file; publish atomically without replacement.
9. Re-read the published file; verify digest against the staged
   digest; commit and report.

## Patch catalog policy

`patch_catalog.hpp` stores operations and evidence records together
as paired `CatalogEntry` values so the two lists cannot drift.

Rules:

- A patch is enabled only after its exact original bytes were
  extracted from the actual input executable and verified unique,
  with field boundaries and padding confirmed.
- Replacement footprints never exceed the original footprint;
  shorter replacements are NUL-padded in place.
- No placeholder original bytes. Unverified candidates stay
  disabled and documented in the catalog header.

### Enabled patches

| ID   | Description | RVA | File offset | Footprint |
| ---- | ----------- | --- | ----------- | --------- |
| P004 | Redirect certificate fingerprint URL (`http://nydus.battle.net/Bnet/zxx/client/bgs-key-fingerprint`) to `http://127.0.0.1:1/Bnet/client/bgs-key-fingerprint`, NUL-padded to the identical 59-byte field | `0x2373608` | `0x2372408` | 59 bytes |
| P006 | Move launcher registry key namespace (`Software\Blizzard Entertainment\Battle.net\Launch Options\`) to `Software\AscEmu Server Emulator\Battle.net\Launch Options\` — exactly 58 bytes, single trailing backslash, no padding, terminator untouched | `0x22DE208` | `0x22DD008` | 58 bytes |

### Disabled candidates (not verified — do not enable blindly)

| ID   | Reason |
| ---- | ------ |
| P001 | `.actual.battle.net\0` signature absent from the prepared input |
| P002 | Original world RSA modulus bytes unknown (candidate sites `0x223C5F0`, `0x22F0E60`) |
| P003 | Legacy versions endpoint absent; Firestorm candidates unverified |
| P005 | Original certificate signing modulus bytes unknown |

## Constraints

- C++11; compiled with `-Wall -Wextra -Wpedantic -Werror`.
- No ternary operators.
- Exact original-byte matching is mandatory.
- Overlapping patch targets are rejected.
- An existing output file is never overwritten.
- `src/tools/connection_patcher/` is legacy and must not be touched.
