# BFA CDN downloader

Standalone CDN asset downloader for Battle for Azeroth 8.3.7 build
35662 clients. Prepares integrity-verified asset directories for
future extractor tools.

This tool is fully independent of `../bfa_client_builder`: separate
target, separate sources, no shared library, no runtime dependency
in either direction. It contains no patch-application functionality.

## Quick start

Build the production tool through TrinityCore from the repository root:

    cmake -S . -B build -DTOOLS=1 -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel 4 --target bfa_cdn_downloader

Resolve and report the NGDP plan using only a supplied executable:

    ./build/src/tools/bfa_cdn_downloader/bfa_cdn_downloader \
      --exe /home/admiral/bfa35662-Wow.exe \
      --output ./cdn_assets --dry-run --verbose

Download a bounded, verified sample before attempting a full acquisition:

    ./build/src/tools/bfa_cdn_downloader/bfa_cdn_downloader \
      --exe /home/admiral/bfa35662-Wow.exe \
      --output ./cdn_assets --with-archives=1 --allow-missing

Dry-run mode still fetches the small versions/cdns/config files needed
to resolve the plan; it does not download metadata payloads or archives.
The supplied executable is inspected statically and is never executed.
An installed client directory is not required. Use the same command with
a P007/P008-patched executable when your self-hosted endpoints are live.

## Usage

    bfa_cdn_downloader --exe /path/to/Wow.exe [options]

    --exe <path>            Required. Executable to inspect.
    --output <directory>    Destination for downloaded assets
                            (default: bfa_cdn_output).
    --region <region>       Region row to select from the NGDP
                            tables (default: us; falls back to xx).
    --dry-run               Resolve and report without downloading
                            assets (small config files are still
                            fetched, since they define the plan).
    --with-archives[=N|all] Also download data archives and their
                            indices. Default: metadata only.
    --with-patch-archives[=N|all]
                            Also download patch archives and their
                            indices. Default: off.
    --allow-missing         Treat objects purged from the CDN (HTTP
                            404 on every candidate host) as warnings
                            instead of failures. Corruption-style
                            failures (fake empty 200, truncated
                            bodies, checksum mismatches) always fail
                            the session regardless of this flag.
    --timeout <seconds>     Network timeout (default: 30).
    --allow-insecure-tls    Accept unverifiable TLS certificates
                            (off by default; use is recorded).
    --verbose               Detailed diagnostics.
    --help                  Usage information.

Exit codes: 0 success, 1 runtime/download failure, 2 usage error.

## Discovery behavior (--exe)

The supplied executable is scanned statically (never executed) for
embedded NGDP endpoint URLs of the form `<root>/versions/<build>`
and `<root>/cdns/<build>`. For the prepared build-35662 executable
(SHA-256 8177403a8708fe643478cf16f5e053fe969363eadb68a7243f77751fe725bcf9)
discovery finds:

- `http://WOW-CDN.FSTORM.EU/versions/35662` (file offset 0x212c250)
- `http://WOW-CDN.FSTORM.EU/cdns/35662` (file offset 0x212c280)
- the stock Blizzard depot template
  `${region}.depot.battle.net:1119/${hash}.${usage}` is present but
  inactive; it is reported as a warning, never used.

The build id embedded in the URLs must match the `BuildId` column of
the versions table or the session fails.

## Metadata resolution chain (verified against the live CDN)

1. `GET <root>/versions/<build>` - NGDP TSV; yields BuildConfig,
   CDNConfig, BuildId, VersionsName, ProductConfig per region.
2. `GET <root>/cdns/<build>` - NGDP TSV; yields CDN hosts, path
   (`tpr/wow`), ConfigPath per region.
3. `GET http://<host>/<path>/config/<xx>/<yy>/<BuildConfig>` and
   `.../<CDNConfig>` - key=value configuration files. Verified
   invariant: MD5(file content) equals the file name (checked on
   every fetch; mismatches fail the download).
4. Build config yields root / encoding / install / download / size
   metadata hashes with authoritative sizes, plus build identity
   (`WOW-35662patch8.3.7_Retail`, uid `wow`).
5. CDN config yields the archive list with per-archive index sizes.
6. Metadata files are fetched from the config path (with a data-path
   fallback across all CDN hosts) and verified against their
   authoritative sizes and BLTE frame checksums. Loose metadata
   objects (root/encoding/install/download/size) are commonly
   purged from private CDNs - the real client never fetches them
   loose because they live inside the archives. A purge (404 on
   every candidate host/path) is recorded as a prominent warning
   and a `purged_from_cdn` manifest entry, not a session failure.
7. Loose file indices (`file-index`, `patch-file-index`) are fetched
   from the data path and structurally verified like archive
   indices; purges are handled as above.
8. Per archive (data and, when requested, patch): the `.index` file
   is fetched and structurally verified - per-block MD5s from the
   TOC, the footer checksum, and the naming chain
   MD5(index footer) == archive name (format verified against all
   719 index files of a real build-35662 installation). The
   config-listed index size is ADVISORY: live CDNs serve index
   revisions whose byte size differs from `archives-index-size`
   (observed: config lists 135988, the CDN serves 131868, and the
   real client fetched exactly those 131868 bytes in a first-startup
   packet capture). Structural verification is authoritative; a
   size divergence is recorded as a warning. The verified index
   then yields the exact archive size (max fragment end) and every
   fragment offset; the archive is downloaded and each indexed
   fragment is spot-checked for the BLTE magic.

Live-CDN state (Firestorm, verified by first-startup packet capture
and live probing): the deployment splits content classes across
hosts - `51.210.255.148:83` serves the config plane
(`/tpr/wow/config/...`) and `51.210.255.146:80` serves the data
plane (`/tpr/wow/data/...`: archive indices, archives, loose file
indices). The real client discovers this split itself (its HEAD
probe for config on the data host returns 404); this downloader
simply tries every TSV host for every URL class. Loose metadata
objects (encoding, root, ...) and some archive indices have been
purged from the CDN (HTTP 404); archives, indices, and config files
download and verify normally. The hostname root
(`http://WOW-CDN.FSTORM.EU/` without host/port/path from the TSV) is
a PHP front end answering every request with an empty HTTP 200; it
is deliberately NOT used as a fallback host, and empty bodies are
rejected at the attempt level regardless - HTTP success is never
accepted as proof of valid content.

## Integrity guarantees

- Every file is downloaded to a temporary name (`.part-<pid>`) and
  renamed into place only after verification passes; partial content
  is never published and temporaries are cleaned up on failure.
- Config/index files: MD5 verification against the authoritative
  name (whole-content MD5 for configs, footer MD5 for indices).
- Metadata files: exact size from the build config plus per-frame
  BLTE MD5 verification.
- Archives: exact size derived from the verified index, plus BLTE
  magic checks at every indexed fragment offset.
- Existing files are revalidated with the same rules before being
  skipped; invalid files are re-downloaded. Checksum mismatches are
  never silently accepted.

## Output layout (deterministic)

    <output>/
      cdn/versions.tsv                  evidence copy
      cdn/cdns.tsv                      evidence copy
      cdn/config/<xx>/<yy>/<hash>       build config, CDN config,
                                        root, encoding, install,
                                        download, size
      cdn/data/<xx>/<yy>/<name>         archives (when requested)
      cdn/data/<xx>/<yy>/<name>.index   archive indices
      manifest.json                     machine-readable manifest

The layout mirrors the CDN's own content-addressed paths, so every
stored file name remains its authoritative identifier.

## Manifest

`manifest.json` records: manifest version, UTC timestamp, dry-run
flag, session exit code, source executable SHA-256 and size,
discovery evidence (endpoint URLs with file offsets, build id,
legacy-template flag), build identity (region, build id, versions
name, build name/uid/product, product config, config hashes), CDN
hosts/path, an asset summary (planned/completed counts including
patch archives, and byte estimates), per-file entries (logical
name, CDN URL, relative output path, expected and actual sizes,
expected and actual checksums, verification level, status,
`purged_from_cdn` flag, detail), warnings, and unresolved items. No
secrets and no machine-specific paths beyond the recorded
executable identity.

## Building

Production builds use the TrinityCore CMake hierarchy (TOOLS=ON):

    cmake -S . -B build -DTOOLS=1
    cmake --build build --parallel 4 --target bfa_cdn_downloader

The in-tree executable is
`build/src/tools/bfa_cdn_downloader/bfa_cdn_downloader`.

Standalone from this directory (tests enabled):

    cmake -S . -B build -DBFA_DOWNLOADER_TESTS=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel 4
    ctest --test-dir build --output-on-failure   # unit suite
    bash tests/run_downloader_tests.sh           # unit + integration

The standalone executable is `build/bfa_cdn_downloader`.

Requirements: C++11 compiler; OpenSSL (libssl + libcrypto) - on
Windows static libcrypto/libssl plus ws2_32, crypt32, bcrypt,
advapi32, user32; no other dependencies. The HTTP/HTTPS client is a
self-contained HTTP/1.1 implementation over OpenSSL TLS and native
sockets (POSIX sockets / Winsock2), with timeouts, redirects,
chunked decoding, and range support; no POSIX emulation layer is
used on Windows.

For a mingw-w64 cross-build from Linux, the sibling builder's toolchain
file can be reused (run from this directory):

    cmake -S . -B build-windows \
      -DCMAKE_TOOLCHAIN_FILE=../bfa_client_builder/cmake/mingw-w64-x86_64.cmake \
      -DBFA_DOWNLOADER_TESTS=ON \
      -DOPENSSL_ROOT_DIR=$HOME/.local/opt/mingw-openssl \
      -DOPENSSL_USE_STATIC_LIBS=ON \
      -DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/wine
    cmake --build build-windows --parallel 4

The integration suite needs the local Python fixture server; use
`tests/run_downloader_tests.sh` on Linux for the complete orchestrated
run. Wine/Windows integration runs must point the suite at that running
fixture and Windows-style `Z:\\...` work paths.

## Tests

- `tests/unit_tests.cpp` (35 tests): discovery (planted, missing,
  malformed, mismatched build ids, legacy template), URL parsing and
  rejection, versions/cdns TSV parsing with live captured data,
  key=value config parsing and relationship validation, BLTE
  verification (valid, corrupted frame, size mismatch), archive
  index parsing and naming verification (synthetic, real-format),
  MD5/SHA-256 test vectors, manifest rendering and escaping, CLI
  argument validation (including `--allow-missing` and
  `--with-patch-archives`), file backend primitives.
- `tests/integration_tests.cpp` (9 tests) driven by
  `tests/fixture_server.py`: a controlled local HTTP CDN with a
  generated NGDP tree (real MD5 naming, BLTE metadata, structurally
  valid archive/patch-archive indices with the MD5(footer)==name
  chain, a loose file-index using the production offsetBytes=0
  layout), plus failure endpoints - fake empty HTTP 200, mid-body
  connection drops, and purged (404) objects. Covers dry-run
  behavior, verified downloads, purge-is-soft semantics,
  `--allow-missing` hard/soft discrimination, skip/revalidate,
  corrupted-file re-download, archive and patch-archive
  verification, no partial publication, and temp-file cleanup. No
  live CDN and no game process involved.
- `tests/run_downloader_tests.sh`: optional Linux launcher that
  builds both suites and orchestrates the fixture server.
  Development convenience - not part of production operation.

Verified: Linux native (g++, ctest and script runner) and Windows
(mingw-w64 cross-compiled binaries executed under wine: 35/35 unit
and 9/9 integration).

## Known limitations

- Archive sizes are derived from their verified index (maximum
  fragment end); a whole-archive checksum does not exist in NGDP
  metadata, so archives are verified structurally (exact size +
  fragment BLTE magics) rather than by a single content hash.
- Only the first variant of the install/download/size manifests is
  downloaded; additional variants are recorded as unresolved.
- The Ribbit protocol is not implemented; discovery relies on the
  HTTP endpoints embedded in the executable (correct for this
  prepared build).
- Root file size is not published in the build config; root is
  verified by BLTE frames only.
- Loose metadata objects purged from a CDN (the normal state on
  Firestorm) cannot be downloaded by any tool; extractors must
  recover encoding/root from the archives themselves. The
  downloader records every purge in the manifest.
