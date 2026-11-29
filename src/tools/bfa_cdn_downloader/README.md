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

### Standalone build (no TrinityCore CMake)

The tool has no server dependencies, so it also builds directly. This is
the build that does not require MySQL/Boost development packages:

    cd src/tools/bfa_cdn_downloader
    g++ -std=c++11 -O2 -Wall -Wextra -Wpedantic -Werror \
        cdn_types.cpp archive_acquisition.cpp casc_storage.cpp cli.cpp \
        encoding_table.cpp blte.cpp casc_index.cpp download_session.cpp \
        exe_discovery.cpp file_backend.cpp http_client.cpp \
        install_layout.cpp ngdp_parse.cpp ngdp_routes.cpp progress.cpp \
        main.cpp -lssl -lcrypto -lz -lpthread -o bfa_cdn_downloader

    install -Dm755 bfa_cdn_downloader ~/.local/bin/bfa_cdn_downloader

### Output contract

`--output` is the game client root, not a scratch directory:

    <root>/Wow.exe               copied from --exe (reused if identical)
    <root>/.build.info           build identity
    <root>/Data/config/...       decoded metadata (build/cdn config,
                                 encoding, root, install, download, size)
    <root>/Data/indices/...      CDN index mirrors
    <root>/Data/data/data.NNN    local CASC archives (--casc-storage)
    <root>/Data/data/*.idx       local V2 indexes
    <root>/.acquisition/...      everything acquisition-only

`--work-dir` relocates the acquisition workspace; `--install-dir` and
`--casc-storage` default to the game root and exist for explicit
alternatives. Acquisition state (CDN metadata, fragments, retry state,
manifests) never mixes into the client layout.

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
    --with-patch-indexes    Acquire and structurally validate all
                            patch archive indexes (the 91-of-106
                            recovered set on the live Firestorm CDN)
                            without downloading patch payloads.
    --casc-storage <dir>    Build a CascLib-readable local CASC
                            storage from the acquired data archive
                            payloads (see below).
    --casc-synthetic-metadata
                            Opt in: record the five loose metadata
                            objects with synthetic local headers;
                            requires --casc-storage.
    --max-archive-fragments=N
                            Bound each requested archive to the first
                            N indexed fragments. The archive remains
                            partial and is not published as complete.
    --allow-missing         Treat objects purged from the CDN (HTTP
                            404 on every candidate host) as warnings
                            instead of failures. Corruption-style
                            failures (fake empty 200, truncated
                            bodies, checksum mismatches) always fail
                            the session regardless of this flag.
    --timeout <seconds>     Network timeout (default: 30).
    --allow-insecure-tls    Accept unverifiable TLS certificates
                            (off by default; use is recorded).
    --jobs <n>              Parallel fragment transfers (1-64),
                            default 1. Also accepts --jobs=n.
    --tui                   Live progress screen: speed, totals and
                            ETA. Falls back to one line every 10 s when
                            stdout is not a terminal.
    --headless              No console output at all; use the exit code
                            and manifest.json.
    --verbose               Detailed diagnostics.
    --help                  Usage information.

Exit codes: 0 all required requested objects verified (or only
explicitly optional omissions), 1 one or more required objects
missing/malformed/incomplete, 2 usage error. `--with-patch-indexes`
treats the 15 unavailable patch indexes as optional observations, so
a metadata-complete run returns 0 with `completion: "partial"`;
missing root/encoding/install/download/size or a required loose index
returns 1.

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
   metadata hashes with authoritative decoded sizes, plus build
   identity (`WOW-35662patch8.3.7_Retail`, uid `wow`).
5. CDN config yields the archive list with per-archive index sizes.
6. **Encoding table first.** The encoding object is acquired by its
   EKey (the second `encoding` value in the build config), decoded as
   BLTE, verified by decoded MD5 against the build-config CKey, and
   parsed into a CKey -> EKey + decoded-size table. The parser checks
   the header/version, both page-index tables, every CKey/EKey page
   MD5, entry boundaries, duplicate CKeys (same decoded size is a
   legitimate encoded variant; a different decoded size is
   malformed), and complete layout consumption. The encoding object
   is special: it does not contain its own CKey, so its decoded MD5
   is compared directly with the build-config encoding CKey.
7. **Metadata objects by EKey.** For root / install / download /
   size, the CKey from the build config is resolved through the
   verified encoding table. Candidate EKeys are tried in order: the
   BuildConfig-declared EKey, then every alternate EKey retained by the
   table for that CKey. The first fully decoded/CKey-verified object
   wins. The encoded object is fetched from
   `/data/<xx>/<yy>/<full-EKey>`, BLTE-decoded, and accepted only
   when decoded MD5 == CKey and decoded size == the table size.
   Root and size have no published encoded size; the transfer cap is
   therefore not inferred from `download-size`/`size-size`. The live
   size object is a valid 547-byte encoded BLTE decoding to 556
   bytes.
8. **Loose indexes.** `file-index` is fetched from
   `/data/<CKey>.index`; `patch-file-index` from
   `/patch/<CKey>.index`. Both are verified by the CASC footer
   checksum, `MD5(footer) == index name`, per-block TOC MD5s, and
   complete structural consumption. Config-listed sizes are
   advisory.
9. **Patch archive indexes** (independent of patch payloads) are
   fetched from `/patch/<xx>/<yy>/<full-EKey>.index` (or
   `/patch/<full-EKey>.index` for the loose patch-file index) and
   structurally validated. On the live Firestorm CDN 91 of 106 are
   available; the remaining 15 return HTTP 404 on every configured
   host and are recorded individually as unavailable.
10. **Data archive indexes and payloads** are fetched from
    `/data/...`; **patch archive indexes and payloads** use
    `/patch/...`. The patch payload route was verified by a bounded
    range request: `/patch/03/b6/<hash>` returned 206 while the
    corresponding `/data/03/b6/<hash>` returned 404. Index size fields
    in the CDN config are advisory; structural verification is
    authoritative. Each verified index yields the exact archive size
    and fragment offsets; payloads are downloaded with range support
    and spot-checked for BLTE magic at every indexed fragment.

Live-CDN state (Firestorm, verified by first-startup packet capture
and live probing): the deployment splits content classes across
hosts - `51.210.255.148:83` serves the config plane
(`/tpr/wow/config/...`) and common encoded metadata; `51.210.255.146:80`
serves the data/patch plane (archive indices, archives, loose
indices). CKey URLs return 404, but the CDN still serves the same
objects by EKey: root, encoding, install, download, and size were
all acquired and verified through `/data/<xx>/<yy>/<EKey>`.
The hostname root (`http://WOW-CDN.FSTORM.EU/` without
host/port/path from the TSV) is a PHP front end answering every
request with an empty HTTP 200; it is deliberately NOT used as a
fallback host, and empty bodies are rejected at the attempt level
regardless - HTTP success is never accepted as proof of valid
content.

## Integrity guarantees

- Every file is downloaded to a temporary name (`.part-<pid>`) and
  renamed into place only after verification passes; partial content
  is never published and temporaries are cleaned up on failure.
- Config/index files: MD5 verification against the authoritative
  name (whole-content MD5 for configs, footer MD5 for indices).
- Metadata files: exact size from the build config plus per-frame
  BLTE MD5 verification.
- Archives: each indexed fragment is fetched with an HTTP Range
  request, validated as HTTP 206 with exact Content-Range and byte
  count, and checked against its index key (data fragments that do
  not use the key as encoded MD5 must decode as valid BLTE).
  Fragments are written into a sparse .part archive; the final file
  is published only after every planned fragment is present. A
  bounded fragment run remains partial and publishes no complete
  archive.
- Existing files are revalidated with the same rules before being
  skipped; invalid files are re-downloaded. Checksum mismatches are
  never silently accepted.

## Output layout (deterministic)

    <output>/
      cdn/versions.tsv                  evidence copy
      cdn/cdns.tsv                      evidence copy
      cdn/config/<xx>/<yy>/<hash>       build config, CDN config,
                                        and decoded metadata
                                        (root, encoding, install,
                                        download, size)
      cdn/data/<xx>/<yy>/<name>         encoded EKey objects,
                                        archives, data indices
      cdn/patch/<xx>/<yy>/<name>        patch indices/archives
      cdn/patch/<hash>.index            loose patch-file-index
      manifest.json                     machine-readable manifest

The layout mirrors the CDN's own content-addressed paths, so every
stored file name remains its authoritative identifier.

## Client Data installation

Pass `--install-dir <directory>` to materialize a separate client Data
tree without modifying the acquisition staging tree:

    <install>/
      .build.info                       generated local CASC descriptor
      Data/config/<xx>/<yy>/<hash>     build config, CDN config, and
                                        decoded metadata
      Data/config/encoded/<xx>/<yy>/<EKey>
                                        encoded metadata evidence
      Data/indices/<key>.index          loose and archive indexes
      Data/data/<EKey>                  data archive payloads
      Data/patch/<EKey>                 patch archive payloads
      Data/data/data.NNN and *.idx      optional local CASC seed
      install-manifest.json            installation manifest

Data and patch archives never share a directory or name. A partial
archive is never copied into `Data/data` or `Data/patch`; it is
recorded as `skipped-partial`. Completeness is tracked independently
for metadata, loose indexes, archive indexes, data payloads, and patch
payloads. A bounded run therefore remains `partial`.

`--casc-seed-data <root>` optionally hard-links or copies an existing
local CASC `Data/data` directory into the installation for reader
validation. Seeded files are recorded as `imported-seed` and prevent a
`complete` installation claim; they are not a substitute for acquiring
and assembling local CASC data archives.

## Local CASC storage writer (`--casc-storage`)

`--casc-storage <dir>` converts acquired data archives into a local CASC
storage that the tested CascLib release opens directly:

    <dir>/.build.info
    <dir>/Data/config/<xx>/<yy>/<ckey>   decoded metadata (root, encoding, ...)
    <dir>/Data/data/data.%03u            sparse archive payloads
    <dir>/Data/data/%02x%08x.idx         all 16 V2 bucket files

Records are copied verbatim and are never synthesized unless
`--casc-synthetic-metadata` is given (see below). For every entry of
every acquired,
structurally verified data archive index, the exact byte range
(`offset`, `encoded size`) is copied verbatim from the acquired CDN
archive payload to the same offset in `data.%03u`, and one V2 index
entry is emitted with `StorageOffset = (archiveIndex << 30) | offset`.
Records whose range was not acquired, or whose header span does not
carry a `BLTE` payload at `offset + 0x1E`, are refused and reported; a
range that is merely absent is not replaced by placeholder bytes.

Preflight runs over the complete candidate set before anything is
written:

- exact duplicates (same nine-byte prefix, archive, offset and encoded
  size) collapse to one entry;
- two distinct records sharing a nine-byte EKey prefix abort the whole
  build, because the tested reader keeps only the first one and can
  then return content that does not match the requested CKey;
- the plan is sorted by (archive, offset, key), so two runs over the
  same staging tree produce byte-identical storage trees.

Bucket layout follows the verified format: a 16-byte header guarded by
`hashlittle(header, 16, 0)`, eight zero bytes, then exactly one guarded
entry block (`count * 18` bytes, iterative `hashlittle2` high value).
Empty buckets use the 0x7820 paged-zero form, so all 16 files always
exist and the loader never has to tolerate a missing bucket.

The writer's own post-write check re-parses every bucket it wrote and
compares the entry count. The storage manifest (`storage-manifest.json`)
records the plan, the written counts, `metadata_complete` (whether the
build config's encoding and root records are present in the index), and
every warning.

State is `complete` only when every acquired indexed record was written
and the well-known metadata records are indexed; otherwise it is
`partial`. Partial storage is still readable for the records it
contains.

Re-running into an existing storage rewrites the archives and indexes it
plans, but does not delete stale `data.%03u` files left by an earlier,
larger run; use a fresh directory when comparing two builds.

### Synthetic loose-object records (`--casc-synthetic-metadata`)

The ENCODING, ROOT, DOWNLOAD, INSTALL and SIZE objects exist on this CDN
only as loose objects; they appear in no data or patch archive index, so
the verified-record path cannot carry them and the storage is never
`complete`. The opt-in flag records them as local records at
deterministic offsets appended to `data.000`:

    [0..15]   EKey, byte-reversed
    [16..19]  local record size (30 + encoded size), little-endian
    [20]      field_14 = 0        (the meaning of 1 is unresolved)
    [21]      field_15 = 0
    [22..25]  hashlittle(bytes 0..21, initval 0x3D6BE971), LE
    [26..29]  offset-bound checksum = 0 (original CDN offset unknown)

The encoded bytes come from the acquisition staging tree and are
verified before anything is written: the decoded MD5 must equal the
CKey and the decoded size must match the encoding table (the build
config's `*-size` lines are decoded/encoded pairs). A record whose EKey
prefix is already owned by a verified archive record is never replaced;
that case is reported as a warning and counted in
`synthetic.skipped_existing`. Any failure aborts before the output tree
is created.

The manifest labels the result
`"storage_kind": "CascLib-compatible synthetic-header storage"` and
lists every synthetic record with its CKey, EKey, decoded size, CDN
encoded size, local record size, archive, offset, `header_type`,
`field_14`, `field_15`, Jenkins result, checksum, checksum status,
content verification and reason. The manifest also states
`"native_compatibility": "not claimed (CascLib readback only)"`.

The checksum is zero because it is derived from the original CDN
archive offset, which a loose object does not have; the tested CascLib
release does not enforce it on the release read path. This is
CascLib compatibility only: native-client acceptance is untested and is
not claimed.

## Parallel transfers and output modes

Archive fragments are fetched as individual HTTP range requests.
`--jobs N` runs up to N of them concurrently (default 1). Workers keep
per-fragment attempt lists and the payload file is extended under a
single writer lock, so the manifest stays deterministic: attempts are
appended in plan order, and the first failing fragment (lowest plan
index) is reported. A parallel run produces byte-identical archive
payloads to a serial run.

`--tui` replaces the scrolling log with a live screen showing the
phase, archive position, fragments done/planned, bytes downloaded
against the planned total, current rate (smoothed), elapsed time, ETA
and failure count. The renderer redraws four times per second and is
skipped entirely when stdout is not a terminal, where it prints one
line every ten seconds instead.

`--headless` suppresses all console output (progress, warnings,
summary, manifest paths). Success and failure are reported only through
the process exit code and the manifests written to disk. This is the
mode to use from cron, CI or another program.

The three modes are independent of the harvesting rules: `--tui` and
`--headless` are mutually exclusive, and neither changes what is
downloaded or verified.

## Manifest

`manifest.json` records: manifest version, UTC timestamp, dry-run
flag, session exit code, completion (`complete`, `partial`, or
`failed`), source executable SHA-256 and size, discovery evidence
(endpoint URLs with file offsets, build id, legacy-template flag),
build identity (region, build id, versions name, build name/uid/
product, product config, config hashes), CDN hosts/path, an asset
summary (planned/completed counts including patch archives and byte
estimates), per-file entries (logical name, CKey, EKey, CDN URL,
relative output path, expected encoded/decoded and actual sizes,
expected and actual checksums, verification level, status,
`required`, `attempts` with URL/http_status/content_range/error/
bytes_received/bytes_requested/fragment_key/archive_offset/
fragment_size/source_index/verification_result, `purged_from_cdn`
flag, detail),
warnings, and unresolved items. A required-object failure forces
`exit_code: 1`; optional patch-index omissions produce
`completion: "partial"` with `exit_code: 0`. No secrets and no
machine-specific paths beyond the recorded executable identity.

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

Requirements: C++11 compiler; OpenSSL (libssl + libcrypto) and zlib -
on Windows static libcrypto/libssl plus zlib and ws2_32, crypt32,
bcrypt, advapi32, user32; no other dependencies. The HTTP/HTTPS client
is a self-contained HTTP/1.1 implementation over OpenSSL TLS and native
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

- `tests/unit_tests.cpp` (68 tests; 69 with the optional golden
  check): discovery (planted, missing,
  malformed, mismatched build ids, legacy template), URL parsing and
  rejection, versions/cdns TSV parsing with live captured data,
  key=value config parsing and relationship validation, BLTE
  verification (valid, corrupted frame, size mismatch), archive
  index parsing and naming verification (synthetic, real-format),
  encoding-table parsing and CKey->EKey resolution (valid, corrupt
  page hash, conflicting size, alternate EKeys, truncated), MD5/SHA-256 test vectors,
  manifest rendering and escaping, CLI argument validation
  (including `--allow-missing`, `--with-patch-archives`, and
  `--with-patch-indexes`), file backend primitives, and local CASC
  storage encoding: empty-bucket 0x7820 form, header/entry guards,
  five-byte big-endian storage offsets, little-endian encoded sizes,
  duplicate collapsing, EKey-prefix collision rejection, conflicting
  duplicates, deterministic ordering, and a golden check that rebuilds
  the real fixture's 16 bucket files byte-for-byte (enabled by setting
  `BFA_CASC_FIXTURE_BASELINE`); `--jobs`/`--tui`/`--headless` parsing
  and rejection; byte/duration formatting, progress summary counters and
  headless silence.
- `tests/integration_tests.cpp` (14 tests) driven by
  `tests/fixture_server.py`: a controlled local HTTP CDN with a
  generated NGDP tree (real MD5 naming, BLTE metadata, structurally
  valid archive/patch-archive indices with the MD5(footer)==name
  chain, a loose file-index using the production offsetBytes=0
  layout), plus failure endpoints - fake empty HTTP 200, mid-body
  connection drops, and purged (404) objects. Covers dry-run
  behavior, verified downloads, purge-is-soft semantics,
  `--allow-missing` hard/soft discrimination, skip/revalidate,
  corrupted-file re-download, archive and patch-archive
  verification, bounded range-based fragment acquisition, partial
  publication, interruption safety, resumable existing fragments,
  temp-file cleanup, and byte-identical archive output between
  `--jobs 1` and `--jobs 4`. No live CDN and no game process involved.
- `tests/negative_metadata_404_test.py`: end-to-end negative test
  against the real downloader binary. Its modern fixture gives root two
  EKey variants (first 404, second valid) and makes install required but
  unavailable. Asserts root fallback succeeds, install fails as
  required, process exit code is 1, manifest exit_code is 1, and
  completion is "failed".
- `tests/archive_retry_test.py`: deterministic transient 503-then-206
  and retry-exhaustion coverage. Both attempts remain ordered in the
  manifest.
- `tests/casc_storage_test.py` (with `tests/casc_storage_driver.cpp`):
  end-to-end storage writer test. Builds a staging tree whose archive
  payloads carry real 30-byte header spans, runs the writer through the
  test driver, then re-verifies the output with an independent lookup3
  port: all 16 bucket guards, every index entry's
  (archive, offset, size), byte-identical record copies at the storage
  offsets, and two runs producing identical trees. No CascLib process
  is involved.
- `tests/run_downloader_tests.sh`: optional Linux launcher that
  builds all suites and orchestrates the fixture server.
  Development convenience - not part of production operation.

Verified: Linux native (g++, ctest and script runner); 68/68 unit
(69/69 with `BFA_CASC_FIXTURE_BASELINE` set, which adds the byte-exact
golden rebuild of the real fixture's 16 bucket files), 14/14
integration, 10 negative metadata-404 checks, 2 retry checks, and 14
casc storage writer checks. Real-CDN measurement on archive fragment
acquisition (300 bounded fragments): 265 s with `--jobs 1` versus 45 s
with `--jobs 8` (5.9x), byte-identical payloads. Windows/Wine binaries were not rebuilt after
the encoding/EKey changes, so no Windows claim is made for this
revision.

## Known limitations

- Archive payloads are assembled from index fragments, not from a
  single whole-object checksum. The maximum fragment end is the
  sparse archive extent, not the transferred byte count. Data index
  keys observed in this build are not encoded-fragment MD5s, so data
  fragments additionally require a successful BLTE decode; existing
  data fragments in .part archives are copied out by their exact
  indexed range and fully decoded before being skipped. Patch fragments
  are checked against their indexed MD5 key.
- The Ribbit protocol is not implemented; discovery relies on the
  HTTP endpoints embedded in the executable (correct for this
  prepared build).
- Root encoded size is not published in the build config; root is
  verified by BLTE decode + decoded MD5 against its CKey.
- 15 of 106 patch archive indexes return HTTP 404 on every observed
  host/path (`/patch` and `/data`, both configured hosts). They are
  reported individually as unavailable; this is an observation, not
  proof of permanent purge.
- Metadata acquisition requires a CDN that still serves EKey objects;
  a CDN that 404s both CKey and EKey URLs cannot be used to recover
  those objects loose.
- Archive payload acquisition was validated with one bounded data
  fragment and one bounded patch fragment. Complete archive-set
  reconstruction and full archive payload completeness remain
  unverified.
- The local CASC storage writer covers only records whose exact
  `(offset, encoded size)` range was acquired. Missing ranges are
  reported and left absent, so a storage built from bounded
  acquisitions is `partial` by design. Patch archives are not mapped
  into the local storage; only data archives are written.
- Storage completeness is authoritative only against the acquired
  archive indexes. A storage can only open when the build config's
  encoding and root records are among the acquired records;
  `metadata_complete` reports that condition.
- The writer's index encoding is byte-identical to the real fixture's
  bucket files, but a full CascLib process-level readback of a storage
  assembled from a complete acquisition was not run in this revision.
- Native MSVC testing was not performed.
