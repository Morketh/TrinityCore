# BFA 8.3.7 / build 35662 client patch builder

Evidence-driven, transactional patcher for the prepared BFA 8.3.7
build 35662 client executable. C++11, OpenSSL libcrypto.
Runs on Linux and Windows from one shared implementation with
platform-specific filesystem backends.

## Architecture

    Shared C++ core (platform-independent)
      PE parsing, identity + SHA-256 validation, evidence gate,
      patch catalog, target/overlap validation, staged application,
      output digest, on-disk verification, JSON manifest
                    |
      platform/filesystem.hpp  (one interface)
        |                          |
    filesystem_posix.cpp    filesystem_windows.cpp
    (mkstemp + write +      (GetTempFileNameW + WriteFile +
     fsync + link(),         FlushFileBuffers + MoveFileExW
     EEXIST = no-replace)    without REPLACE_EXISTING)

Atomic no-replace guarantees:

- POSIX: `link(temp, dest)` fails with `EEXIST` — a single atomic
  VFS operation; an existing destination is never replaced.
- Windows: `MoveFileExW(temp, dest, MOVEFILE_WRITE_THROUGH)` with no
  `MOVEFILE_REPLACE_EXISTING` flag. This maps to
  `NtSetInformationFile(FileRenameInformation)` with
  `ReplaceIfExists = FALSE`: the existence check and rename happen as
  one atomic kernel/NTFS operation, so there is no check-then-rename
  race. `MOVEFILE_COPY_ALLOWED` is deliberately not used (a
  cross-volume copy would be non-atomic; same-directory temp files
  make publication same-volume). `ERROR_ALREADY_EXISTS` /
  `ERROR_FILE_EXISTS` map to `DestinationExists`.

The Windows backend uses only the native Win32 API — no WSL, Cygwin,
MSYS, or POSIX emulation. POSIX permission bits are applied on Linux
and ignored on Windows (destination inherits the directory ACL);
permissions are excluded from cross-platform determinism comparisons.

## Usage

    bfa_client_patcher --in <input-BFA-8.3.7-build-35662.exe> \
      --out <output.exe> --server <ip[:port]>
    bfa_client_inspector <input-BFA-8.3.7-build-35662.exe>

The patcher validates the exact prepared input before publishing anything;
the output path must not already exist. The CDN address is runtime input:
it is never stored in the builder source, catalog, tests, or documentation.

    ./build/src/tools/bfa_client_builder/bfa_client_inspector \
      /home/admiral/bfa35662-Wow.exe
    ./build/src/tools/bfa_client_builder/bfa_client_patcher \
      --in /home/admiral/bfa35662-Wow.exe \
      --out ./bfa35662-Wow-patched-cdn.exe \
      --server cdn.example.test

`--server` accepts an IPv4 address or hostname with an optional `:port`.
An omitted port means HTTP port 80. The complete authority may be at most
17 characters (derived from `http://<server>/versions/35662` fitting its
fixed 39-byte footprint). The build manifest records the effective
`cdn_server` as `host:port`, making port 80 explicit when omitted.

### Production build (TrinityCore CMake)

The builder is integrated into TrinityCore's normal CMake hierarchy
(TOOLS=ON, the default). Build the patcher, inspector, and independent
CDN downloader from the repository root with:

    cmake -S . -B build -DTOOLS=1 -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel 4 \
      --target bfa_client_patcher bfa_client_inspector bfa_cdn_downloader

The downloader operates on the executable alone; it never requires an
installed client directory and never executes the supplied PE:

    ./build/src/tools/bfa_cdn_downloader/bfa_cdn_downloader \
      --exe /home/admiral/bfa35662-Wow.exe \
      --output ./cdn_assets --dry-run --verbose
    ./build/src/tools/bfa_cdn_downloader/bfa_cdn_downloader \
      --exe /home/admiral/bfa35662-Wow.exe \
      --output ./cdn_assets --with-archives=1 --allow-missing

Dry-run mode still fetches the small versions/cdns/config documents that
define the asset plan. Start with a bounded archive count; `--with-archives=all`
can require substantial disk space and time. See
`../bfa_cdn_downloader/README.md` for patch-archive options, integrity
checks, output layout, exit codes, and CDN availability caveats.

The patcher and inspector also install with the standard tools install rules.
The builder keeps its stricter warning policy (-Wall -Wextra
-Wpedantic -Werror, /W4 /WX on MSVC) independently of TrinityCore's
WITH_WARNINGS default.

### Linux (standalone / development)

Requirements: g++ (C++11), OpenSSL libcrypto development headers,
bash, python3 (test scripts only).

    ./build_builder.sh [output-dir]        # optional dev helper, defaults to ./out
    ./tests/run_all_tests.sh               # 9 suites, optional test launcher
    # or via CMake:
    cmake -S . -B build -DBFA_BUILD_TESTS=ON && cmake --build build -j
    ctest --test-dir build --output-on-failure

The *.sh scripts are development/test conveniences, not the
production build path.

### Windows (native)

Requirements: MSVC 2015+ or mingw-w64 g++ (C++11), OpenSSL
(static libcrypto recommended), CMake >= 3.10. No WSL/Cygwin/MSYS.

    cmake -S . -B build -DBFA_BUILD_TESTS=ON -DOPENSSL_ROOT_DIR=<openssl-prefix>
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure   # 7 suites

### Windows (cross-compiled from Linux, tested under wine)

Requirements: mingw-w64 g++, wine, a mingw OpenSSL prefix (e.g.
extracted from the msys2 `mingw-w64-x86_64-openssl` package into
`~/.local/opt/mingw-openssl`).

    ./build_windows.sh          # cmake + mingw toolchain -> build-windows/
    ./run_windows_tests.sh      # ctest with wine as the emulator

### Proton/Wine client runtime check

The Windows client runtime is validated with Proton on the Linux
host (no Windows VM). Isolated prefix and invocation:

    export STEAM_COMPAT_DATA_PATH=$HOME/.bfa-proton-test
    export STEAM_COMPAT_CLIENT_INSTALL_PATH=$HOME/.steam/debian-installation
    # console tools (output visible via Proton's own wine binary):
    WINEPREFIX=$HOME/.bfa-proton-test/pfx \
      "$HOME/.steam/debian-installation/steamapps/common/Proton - Experimental/files/bin/wine" \
      <tool>.exe
    # game client (GUI): run from the client directory:
    cd <client-dir> && WINEPREFIX=$HOME/.bfa-proton-test/pfx \
      "$HOME/.steam/debian-installation/steamapps/common/Proton - Experimental/files/bin/wine" \
      ./bfa35662-Wow-patched.exe

Observed: the patched client initializes (vkd3d D3D12->Vulkan,
sound SI3/SE3, M2 models, hotfix system), writes
`HKCU\Software\Blizzard Entertainment\World of Warcraft\Client`
hardware info into the isolated prefix, and shuts down cleanly.
The P006 `Launch Options` registry path is only exercised when the
client is started through the Battle.net launcher flow, so a direct
exe launch leaves that key untouched — launcher-mediated registry
behavior remains to be instrumented. No account authentication was
attempted, and the portal hostname still points at Blizzard
(P001/P003 disabled), so no private-server login flow was tested.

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

Expected output for the current catalog (P004 + P006 + P007 + P008):

- Size: 45,646,824 bytes
- SHA-256: printed by the patcher and recorded in the build manifest;
  it varies with the operator-supplied `--server` value and therefore
  is intentionally not stored in this repository.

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
| P007 | Redirect NGDP versions discovery (`http://WOW-CDN.FSTORM.EU/versions/35662`) to the runtime `--server` authority; URL is NUL-padded within the original 39-byte footprint, terminator and following residue untouched | `0x212D450` | `0x212C250` | 39 bytes |
| P008 | Redirect NGDP CDN discovery (`http://WOW-CDN.FSTORM.EU/cdns/35662`) to the runtime `--server` authority; URL is NUL-padded within the original 35-byte footprint, terminator and following residue untouched | `0x212D480` | `0x212C280` | 35 bytes |

P007/P008 are statically verified against the prepared input and
first-startup packet capture; the replacement authority is supplied by
the operator at runtime and is never committed. Redirected runtime traffic
is not claimed until a controlled run. A working self-host also needs
`/versions/35662` and `/cdns/35662` responses whose CDN hosts point back
to our infrastructure, plus matching `config/` and `data/` trees; the
executable patch alone cannot move those content requests off Firestorm.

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

## Build

The patcher has no TrinityCore server dependencies and builds standalone:

    cd src/tools/bfa_client_builder
    g++ -std=c++11 -O2 -Wall -Wextra -Wpedantic -Werror -I . \
        patch_main.cpp pe_image.cpp platform/filesystem_posix.cpp \
        -lssl -lcrypto -o bfa_client_patcher

    install -Dm755 bfa_client_patcher ~/.local/bin/bfa_client_patcher

Inside the tree it is the `bfa_client_patcher` CMake target
(`python3 build.py bfa-client-builder`), which also builds the inspector.

## Usage

    bfa_client_patcher --in <Wow.exe> --out <patched.exe> --server <addr>

- `--in` is a prepared BFA 8.3.7 build 35662 executable. The patcher
  validates the PE image and build identity before touching anything and
  never modifies the input.
- `--out` is the new file; it must not exist. Writes are atomic and
  no-replace, so an existing file is refused, never overwritten.
- `--server` is the CDN endpoint written into NGDP discovery (IPv4 or
  hostname, optional `:port`, at most 17 characters, default port 80).
  It lets the client resolve versions/cdns from a CDN you control.
- `-h, --help` prints the banner and this option reference.

Exit codes: `0` patched, `1` runtime failure, `2` usage error. A JSON
manifest recording every applied operation and its evidence is written
next to the output.

Example:

    bfa_client_patcher --in Wow.exe --out Wow-local.exe \
        --server 127.0.0.1:8080
