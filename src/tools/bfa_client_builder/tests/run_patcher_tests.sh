#!/usr/bin/env bash

set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../../../../" && pwd)

SOURCE_DIR="$REPO_ROOT/src/tools/bfa_client_builder"
REAL_INPUT="/home/admiral/bfa35662-Wow.exe"
TEST_SERVER="${BFA_TEST_SERVER:-cdn.example.test}"

EXPECTED_ENDPOINT="$TEST_SERVER"
case "$EXPECTED_ENDPOINT" in
    *:*) ;;
    *) EXPECTED_ENDPOINT="$EXPECTED_ENDPOINT:80" ;;
esac

BUILD_DIR=$(mktemp -d)
PATCHER="$BUILD_DIR/bfa_client_patcher"
OUTPUT="$BUILD_DIR/bfa-output-test.exe"

PASSED=0
FAILED=0

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT

pass()
{
    printf '[PASS] %s\n' "$1"
    PASSED=$((PASSED + 1))
}

fail()
{
    printf '[FAIL] %s\n' "$1"
    FAILED=$((FAILED + 1))
}

printf '========== PATCHER CLI TEST BUILD ==========\n'

if ! g++ \
    -std=c++11 \
    -Wall -Wextra -Wpedantic -Werror \
    "$SOURCE_DIR/pe_image.cpp" \
    "$SOURCE_DIR/platform/filesystem_posix.cpp" \
    "$SOURCE_DIR/patch_main.cpp" \
    -lcrypto \
    -o "$PATCHER"
then
    printf 'Patcher build failed.\n'
    exit 1
fi

printf '\n========== PATCHER CLI TEST EXECUTION ==========\n'

# Test 1: Missing arguments must return usage status 2.
if "$PATCHER" >"$BUILD_DIR/usage.txt" 2>&1; then
    STATUS=0
else
    STATUS=$?
fi

if [ "$STATUS" -eq 2 ] &&
   grep -Fq 'Usage:' "$BUILD_DIR/usage.txt"
then
    pass "Missing arguments rejected with usage status"
else
    fail "Missing arguments rejected with usage status"
fi

# Test 2: A missing input file must be rejected.
if "$PATCHER" \
    --in "$BUILD_DIR/missing.exe" \
    --out "$OUTPUT" \
    --server "$TEST_SERVER" >"$BUILD_DIR/missing.txt" 2>&1
then
    STATUS=0
else
    STATUS=$?
fi

if [ "$STATUS" -eq 1 ] &&
   [ ! -e "$OUTPUT" ]
then
    pass "Missing input rejected without publishing output"
else
    fail "Missing input rejected without publishing output"
fi

# Test 2b: --out and --server are required; invalid server values fail
# with usage status before touching the input.
if "$PATCHER" \
    --in "$REAL_INPUT" \
    --server "$TEST_SERVER" >"$BUILD_DIR/missing-out.txt" 2>&1
then
    STATUS_OUT=0
else
    STATUS_OUT=$?
fi

if "$PATCHER" \
    --in "$REAL_INPUT" \
    --out "$OUTPUT" >"$BUILD_DIR/missing-server.txt" 2>&1
then
    STATUS_SERVER=0
else
    STATUS_SERVER=$?
fi

if "$PATCHER" \
    --in "$REAL_INPUT" \
    --out "$OUTPUT" \
    --server "http://invalid.example" >"$BUILD_DIR/bad-server.txt" 2>&1
then
    STATUS_BAD_SERVER=0
else
    STATUS_BAD_SERVER=$?
fi

if "$PATCHER" --help >"$BUILD_DIR/help.txt" 2>&1 &&
   grep -Fq -- '--server ADDR' "$BUILD_DIR/help.txt" &&
   [ ! -e "$OUTPUT" ] &&
   [ "$STATUS_OUT" -eq 2 ] &&
   [ "$STATUS_SERVER" -eq 2 ] &&
   [ "$STATUS_BAD_SERVER" -eq 2 ]
then
    pass "Named arguments, server validation, and --help behave correctly"
else
    fail "Named arguments, server validation, and --help behave correctly"
fi

# Test 3: The known executable must pass identity validation and the
# verified catalog (P004) must publish the expected patched output.
if [ ! -f "$REAL_INPUT" ]; then
    printf 'Required production test input is missing: %s\n' "$REAL_INPUT"
    exit 1
fi

ORIGINAL_SHA=$(sha256sum "$REAL_INPUT" | awk '{print $1}')
ORIGINAL_SIZE=$(stat -c '%s' "$REAL_INPUT")

EXPECTED_OUTPUT_SHA=$(python3 - "$REAL_INPUT" "$TEST_SERVER" <<'PYEOF'
import hashlib, sys

image_path, server = sys.argv[1], sys.argv[2].encode()

p004_repl = b'http://127.0.0.1:1/Bnet/client/bgs-key-fingerprint' + b'\x00' * 9
p006_repl = b'Software\\AscEmu Server Emulator\\Battle.net\\Launch Options\\'

def padded(suffix, footprint):
    text = b'http://' + server + suffix
    assert len(text) <= footprint, "server authority does not fit URL footprint"
    return text + b'\x00' * (footprint - len(text))

p007_repl = padded(b'/versions/35662', 39)
p008_repl = padded(b'/cdns/35662', 35)

staged = bytearray(open(image_path, 'rb').read())
for offset, replacement in (
    (0x2372408, p004_repl),
    (0x22DD008, p006_repl),
    (0x212C250, p007_repl),
    (0x212C280, p008_repl),
):
    staged[offset:offset + len(replacement)] = replacement

print(hashlib.sha256(bytes(staged)).hexdigest())
PYEOF
)

if [ -z "$EXPECTED_OUTPUT_SHA" ]; then
    printf 'Could not compute expected output digest for server %s\n' "$TEST_SERVER"
    exit 1
fi

# Test 3 prerequisites: independently prove the P007/P008 targets are
# unique in the actual production input, exact, same-length, independent,
# and surrounded by the expected terminators/residue. This runs before
# the production executable is ever patched.
if python3 - "$REAL_INPUT" "$TEST_SERVER" <<'PYEOF'
import sys
image = open(sys.argv[1], 'rb').read()
server = sys.argv[2].encode()

def padded(suffix, footprint):
    text = b'http://' + server + suffix
    assert len(text) <= footprint, "server authority does not fit URL footprint"
    return text + b'\x00' * (footprint - len(text))

operations = (
    (0x212C250,
     b'http://WOW-CDN.FSTORM.EU/versions/35662',
     padded(b'/versions/35662', 39)),
    (0x212C280,
     b'http://WOW-CDN.FSTORM.EU/cdns/35662',
     padded(b'/cdns/35662', 35)),
)

for offset, original, replacement in operations:
    assert image.count(original) == 1, "target is not unique"
    assert image[offset:offset + len(original)] == original
    assert len(original) == len(replacement)
    assert image[offset + len(original)] == 0
    for i in range(len(operations)):
        other_offset = operations[i][0]
        other_length = len(operations[i][1])
        if other_offset == offset:
            continue
        assert offset + len(original) <= other_offset or \
               other_offset + other_length <= offset, "overlapping targets"

assert image[0x212C278:0x212C280] == b'ons\x00\x00\x00\x00\x00'
assert image[0x212C2A4:0x212C2AC] == b'dns\x00wow\x00'
assert image.count(b'.legion.logon.firestorm-servers.com') == 1
assert image.count(b'http://${region}.depot.battle.net:1119/${hash}.${usage}') == 1
assert image.count(b'http://${region}.depot.battlenet.com.cn:1119/${hash}.${usage}') == 1
PYEOF
then
    pass "P007/P008 production targets are unique, exact, and independent"
else
    fail "P007/P008 production targets are unique, exact, and independent"
fi

if "$PATCHER" \
    --in "$REAL_INPUT" \
    --out "$OUTPUT" \
    --server "$TEST_SERVER" >"$BUILD_DIR/production.txt" 2>&1
then
    STATUS=0
else
    STATUS=$?
fi

OUTPUT_SHA=""
OUTPUT_SIZE=0
if [ -f "$OUTPUT" ]; then
    OUTPUT_SHA=$(sha256sum "$OUTPUT" | awk '{print $1}')
    OUTPUT_SIZE=$(stat -c '%s' "$OUTPUT")
fi

if [ "$STATUS" -eq 0 ] &&
   grep -Fq 'Input validation: PASS' "$BUILD_DIR/production.txt" &&
   grep -Fq 'Catalog operations: 4' "$BUILD_DIR/production.txt" &&
   grep -Fq 'Catalog evidence records: 4' "$BUILD_DIR/production.txt" &&
   grep -Fq 'Patch pipeline: PASS' "$BUILD_DIR/production.txt" &&
   grep -Fq 'On-disk verification: PASS' "$BUILD_DIR/production.txt" &&
   grep -Fq "CDN server: $EXPECTED_ENDPOINT" "$BUILD_DIR/production.txt" &&
   grep -Fq "Output SHA-256: $EXPECTED_OUTPUT_SHA" "$BUILD_DIR/production.txt" &&
   grep -Fq 'P004' "$BUILD_DIR/production.txt" &&
   grep -Fq 'P006' "$BUILD_DIR/production.txt" &&
   grep -Fq 'P007' "$BUILD_DIR/production.txt" &&
   grep -Fq 'P008' "$BUILD_DIR/production.txt" &&
   [ "$OUTPUT_SHA" = "$EXPECTED_OUTPUT_SHA" ] &&
   [ "$OUTPUT_SIZE" = "$ORIGINAL_SIZE" ]
then
    pass "Production executable patched; output matches expected digest"
else
    fail "Production patch run and expected output digest"
    cat "$BUILD_DIR/production.txt"
fi

# Test 3b: The build manifest must be valid machine-readable JSON and
# must record the verified input and output identities.
MANIFEST_OK=0
if sed -n '/^MANIFEST-BEGIN$/,/^MANIFEST-END$/p' "$BUILD_DIR/production.txt" |
   sed '1d;$d' > "$BUILD_DIR/manifest.json" &&
   python3 - "$BUILD_DIR/manifest.json" \
       "$EXPECTED_OUTPUT_SHA" "$ORIGINAL_SIZE" "$EXPECTED_ENDPOINT" <<'PYEOF'
import json, sys
manifest = json.load(open(sys.argv[1]))
expected_sha = sys.argv[2]
expected_size = int(sys.argv[3])
expected_server = sys.argv[4]
assert manifest["manifest_version"] == 1
assert manifest["cdn_server"] == expected_server
assert manifest["input"]["sha256"] == "8177403a8708fe643478cf16f5e053fe969363eadb68a7243f77751fe725bcf9"
assert manifest["input"]["size"] == expected_size
assert manifest["output"]["sha256"] == expected_sha
assert manifest["output"]["size"] == expected_size
assert manifest["output"]["verified_on_disk"] is True
assert len(manifest["patches"]) == 4
assert manifest["patches"][0]["patch_id"] == "P004"
assert manifest["patches"][0]["rva"] == "0x2373608"
assert manifest["patches"][0]["file_offset"] == "0x2372408"
assert manifest["patches"][0]["evidence_source"]
assert manifest["patches"][0]["evidence_observation"]
assert manifest["patches"][1]["patch_id"] == "P006"
assert manifest["patches"][1]["rva"] == "0x22de208"
assert manifest["patches"][1]["file_offset"] == "0x22dd008"
assert manifest["patches"][1]["evidence_source"]
assert manifest["patches"][1]["evidence_observation"]
assert manifest["patches"][2]["patch_id"] == "P007"
assert manifest["patches"][2]["rva"] == "0x212d450"
assert manifest["patches"][2]["file_offset"] == "0x212c250"
assert manifest["patches"][2]["evidence_source"]
assert manifest["patches"][2]["evidence_observation"]
assert manifest["patches"][3]["patch_id"] == "P008"
assert manifest["patches"][3]["rva"] == "0x212d480"
assert manifest["patches"][3]["file_offset"] == "0x212c280"
assert manifest["patches"][3]["evidence_source"]
assert manifest["patches"][3]["evidence_observation"]
PYEOF
then
    MANIFEST_OK=1
fi

if [ "$MANIFEST_OK" -eq 1 ]; then
    pass "Build manifest is valid and records verified identities"
else
    fail "Build manifest is valid and records verified identities"
    cat "$BUILD_DIR/production.txt"
fi

# Test 3c: Byte-level verification of the published output against the
# production input: only the four intended target ranges may differ, all
# replacement fields must match exactly, terminators and neighboring
# residue/logon/depot bytes must remain intact, and independent in-memory
# patch application must reproduce the exact published digest.
if python3 - "$REAL_INPUT" "$OUTPUT" "$EXPECTED_OUTPUT_SHA" "$TEST_SERVER" <<'PYEOF'
import hashlib, sys

input_path, output_path, expected_sha = sys.argv[1], sys.argv[2], sys.argv[3]
server = sys.argv[4].encode()
original = open(input_path, 'rb').read()
patched = open(output_path, 'rb').read()

assert len(original) == len(patched), "size changed"

P004_OFF, P004_LEN = 0x2372408, 59
P006_OFF, P006_LEN = 0x22DD008, 58
P007_OFF, P007_LEN = 0x212C250, 39
P008_OFF, P008_LEN = 0x212C280, 35

def padded(suffix, footprint):
    text = b'http://' + server + suffix
    assert len(text) <= footprint, "server authority does not fit URL footprint"
    return text + b'\x00' * (footprint - len(text))

p004_repl = b'http://127.0.0.1:1/Bnet/client/bgs-key-fingerprint' + b'\x00' * 9
p006_repl = b'Software\\AscEmu Server Emulator\\Battle.net\\Launch Options\\'
p007_repl = padded(b'/versions/35662', P007_LEN)
p008_repl = padded(b'/cdns/35662', P008_LEN)
p004_orig = b'http://nydus.battle.net/Bnet/zxx/client/bgs-key-fingerprint'
p006_orig = b'Software\\Blizzard Entertainment\\Battle.net\\Launch Options\\'
p007_orig = b'http://WOW-CDN.FSTORM.EU/versions/35662'
p008_orig = b'http://WOW-CDN.FSTORM.EU/cdns/35662'

assert len(p004_repl) == P004_LEN
assert len(p006_repl) == P006_LEN and p006_repl.endswith(b'\\')
assert not p006_repl.endswith(b'\\\\')
assert len(p007_repl) == P007_LEN and len(p007_orig) == P007_LEN
assert len(p008_repl) == P008_LEN and len(p008_orig) == P008_LEN

operations = (
    (P004_OFF, p004_orig, p004_repl),
    (P006_OFF, p006_orig, p006_repl),
    (P007_OFF, p007_orig, p007_repl),
    (P008_OFF, p008_orig, p008_repl),
)

# Every differing byte must lie inside one of the four target ranges.
diff = [i for i in range(len(original)) if original[i] != patched[i]]
for i in diff:
    assert any(off <= i < off + len(repl)
               for off, _orig, repl in operations), \
        "unexpected change at 0x%X" % i
assert diff, "output identical to input"

# Patched fields must contain the exact expected bytes and NULs.
for off, orig, repl in operations:
    assert patched[off:off + len(repl)] == repl
    assert patched[off + len(repl)] == 0
    assert orig not in patched
    assert patched.count(repl) == 1

# Historical residue and unrelated endpoints remain byte-for-byte intact.
assert patched[0x212C278:0x212C280] == original[0x212C278:0x212C280]
assert patched[0x212C278:0x212C280] == b'ons\x00\x00\x00\x00\x00'
assert patched[0x212C2A4:0x212C2AC] == original[0x212C2A4:0x212C2AC]
assert patched[0x212C2A4:0x212C2AC] == b'dns\x00wow\x00'

logon = b'.legion.logon.firestorm-servers.com'
depot = b'http://${region}.depot.battle.net:1119/${hash}.${usage}'
depot_cn = b'http://${region}.depot.battlenet.com.cn:1119/${hash}.${usage}'
assert patched[0x2130E80:0x2130E80 + len(logon)] == logon
assert patched[0x236B150:0x236B150 + len(depot)] == depot
assert patched[0x236B188:0x236B188 + len(depot_cn)] == depot_cn

# Independent in-memory application must reproduce the published digest.
staged = bytearray(original)
for off, orig, repl in operations:
    staged[off:off + len(repl)] = repl
assert hashlib.sha256(bytes(staged)).hexdigest() == expected_sha
assert hashlib.sha256(patched).hexdigest() == expected_sha
PYEOF
then
    pass "Output bytes match expected patch operations exactly"
else
    fail "Output bytes match expected patch operations exactly"
fi

# Test 4: A second run onto the same output path must refuse to
# overwrite and must leave the published file byte-for-byte identical.
if "$PATCHER" \
    --in "$REAL_INPUT" \
    --out "$OUTPUT" \
    --server "$TEST_SERVER" >"$BUILD_DIR/no-replace.txt" 2>&1
then
    STATUS=0
else
    STATUS=$?
fi

RECHECK_SHA=$(sha256sum "$OUTPUT" | awk '{print $1}')

if [ "$STATUS" -eq 1 ] &&
   grep -Fq 'Could not publish patched executable' "$BUILD_DIR/no-replace.txt" &&
   [ "$RECHECK_SHA" = "$EXPECTED_OUTPUT_SHA" ]
then
    pass "Existing output never overwritten"
else
    fail "Existing output never overwritten"
    cat "$BUILD_DIR/no-replace.txt"
fi

# Test 5: The production input must remain byte-for-byte unchanged.
FINAL_SHA=$(sha256sum "$REAL_INPUT" | awk '{print $1}')
FINAL_SIZE=$(stat -c '%s' "$REAL_INPUT")

if [ "$ORIGINAL_SHA" = "$FINAL_SHA" ] &&
   [ "$ORIGINAL_SIZE" = "$FINAL_SIZE" ]
then
    pass "Production executable remained unchanged"
else
    fail "Production executable remained unchanged"
fi

printf '\n========== PATCHER CLI TEST SUMMARY ==========\n'
printf 'Passed: %s\n' "$PASSED"
printf 'Failed: %s\n' "$FAILED"

if [ "$FAILED" -ne 0 ]; then
    exit 1
fi

printf 'ALL PATCHER CLI TESTS PASSED\n'
