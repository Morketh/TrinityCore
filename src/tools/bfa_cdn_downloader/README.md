# BFA CDN downloader

Standalone CDN asset downloader for Battle for Azeroth 8.3.7 build
35662 clients. Prepares integrity-verified asset directories for
future extractor tools.

This tool is fully independent of `../bfa_client_builder`: separate
target, separate sources, no shared library, no runtime dependency
in either direction. It contains no patch-application functionality.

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
   fallback) and verified against their authoritative sizes and
   BLTE frame checksums.
7. Per archive: the `.index` file is fetched (exact size from the
   CDN config) and structurally verified - per-block MD5s from the
   TOC, the footer checksum, and the naming chain
   MD5(index footer) == archive name (format verified against all
   719 index files of a real build-35662 installation). The index
   then yields the exact archive size (max fragment end) and every
   fragment offset; the archive is downloaded and each indexed
   fragment is spot-checked for the BLTE magic.

Known live-CDN state (checked at implementation time): the
Firestorm metadata plane (versions, cdns, config files) is alive;
its data plane (encoding/root/archives/indices) returns 404 on the
content host and fake empty HTTP-200 responses on the front-end
host. The downloader treats an empty or short body with a 200
status as a failure - HTTP success is never accepted as proof of
valid content.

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
flag, source executable SHA-256 and size, discovery evidence
(endpoint URLs with file offsets, build id, legacy-template flag),
build identity (region, build id, versions name, build name/uid/
product, product config, config hashes), CDN hosts/path, an asset
summary (planned/completed counts and byte estimates), per-file
entries (logical name, CDN URL, relative output path, expected and
actual sizes, expected and actual checksums, verification level,
status, detail), warnings, and unresolved items. No secrets and no
machine-specific paths beyond the recorded executable identity.

## Building

Production builds use the TrinityCore CMake hierarchy (TOOLS=ON):

    cmake -S . -B build -DTOOLS=1
    cmake --build build --target bfa_cdn_downloader

Standalone (this directory):

    cmake -S . -B build -DBFA_DOWNLOADER_TESTS=ON
    cmake --build build -j
    ctest --test-dir build --output-on-failure   # unit suite

Requirements: C++11 compiler; OpenSSL (libssl + libcrypto) - on
Windows static libcrypto/libssl plus ws2_32, crypt32, bcrypt,
advapi32, user32; no other dependencies. The HTTP/HTTPS client is a
self-contained HTTP/1.1 implementation over OpenSSL TLS and native
sockets (POSIX sockets / Winsock2), with timeouts, redirects,
chunked decoding, and range support; no POSIX emulation layer is
used on Windows.

## Tests

- `tests/unit_tests.cpp` (34 tests): discovery (planted, missing,
  malformed, mismatched build ids, legacy template), URL parsing and
  rejection, versions/cdns TSV parsing with live captured data,
  key=value config parsing and relationship validation, BLTE
  verification (valid, corrupted frame, size mismatch), archive
  index parsing and naming verification (synthetic, real-format),
  MD5/SHA-256 test vectors, manifest rendering and escaping, CLI
  argument validation, file backend primitives.
- `tests/integration_tests.cpp` (7 tests) driven by
  `tests/fixture_server.py`: a controlled local HTTP CDN with a
  generated NGDP tree (real MD5 naming, BLTE metadata, a
  structurally valid archive index and archive), plus failure
  endpoints - fake empty HTTP 200 and mid-body connection drops.
  Covers dry-run behavior, verified downloads, skip/revalidate,
  corrupted-file re-download, archive verification, no partial
  publication, and temp-file cleanup. No live CDN and no game
  process involved.
- `tests/run_downloader_tests.sh`: optional Linux launcher that
  builds both suites and orchestrates the fixture server.
  Development convenience - not part of production operation.

Verified: Linux native (g++, ctest and script runner) and Windows
(mingw-w64 cross-compiled binaries executed under wine: 34/34 unit
and 7/7 integration).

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
- Patch archives and the file index are resolved but not yet
  downloaded (data-plane availability pending); the archive policy
  covers the primary data archives.
