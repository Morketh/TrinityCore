#!/usr/bin/env bash

set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../../../../" && pwd)

SOURCE_DIR="$REPO_ROOT/src/tools/bfa_client_builder"
REAL_INPUT="/home/admiral/bfa35662-Wow.exe"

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
    "$BUILD_DIR/missing.exe" \
    "$OUTPUT" >"$BUILD_DIR/missing.txt" 2>&1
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

# Test 3: The known executable must pass identity validation and the
# verified catalog (P004) must publish the expected patched output.
if [ ! -f "$REAL_INPUT" ]; then
    printf 'Required production test input is missing: %s\n' "$REAL_INPUT"
    exit 1
fi

ORIGINAL_SHA=$(sha256sum "$REAL_INPUT" | awk '{print $1}')
ORIGINAL_SIZE=$(stat -c '%s' "$REAL_INPUT")

EXPECTED_OUTPUT_SHA="2bfe311796d98c68def0564b14a748dc9474aab66c38ee9e5ee5f9e3305f2889"

if "$PATCHER" \
    "$REAL_INPUT" \
    "$OUTPUT" >"$BUILD_DIR/production.txt" 2>&1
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
   grep -Fq 'Catalog operations: 1' "$BUILD_DIR/production.txt" &&
   grep -Fq 'Catalog evidence records: 1' "$BUILD_DIR/production.txt" &&
   grep -Fq 'Patch pipeline: PASS' "$BUILD_DIR/production.txt" &&
   grep -Fq 'On-disk verification: PASS' "$BUILD_DIR/production.txt" &&
   grep -Fq "Output SHA-256: $EXPECTED_OUTPUT_SHA" "$BUILD_DIR/production.txt" &&
   grep -Fq 'P004' "$BUILD_DIR/production.txt" &&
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
       "$EXPECTED_OUTPUT_SHA" "$ORIGINAL_SIZE" <<'PYEOF'
import json, sys
manifest = json.load(open(sys.argv[1]))
expected_sha = sys.argv[2]
expected_size = int(sys.argv[3])
assert manifest["manifest_version"] == 1
assert manifest["input"]["sha256"] == "8177403a8708fe643478cf16f5e053fe969363eadb68a7243f77751fe725bcf9"
assert manifest["input"]["size"] == expected_size
assert manifest["output"]["sha256"] == expected_sha
assert manifest["output"]["size"] == expected_size
assert manifest["output"]["verified_on_disk"] is True
assert len(manifest["patches"]) == 1
assert manifest["patches"][0]["patch_id"] == "P004"
assert manifest["patches"][0]["rva"] == "0x2373608"
assert manifest["patches"][0]["file_offset"] == "0x2372408"
assert manifest["patches"][0]["evidence_source"]
assert manifest["patches"][0]["evidence_observation"]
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

# Test 4: A second run onto the same output path must refuse to
# overwrite and must leave the published file byte-for-byte identical.
if "$PATCHER" \
    "$REAL_INPUT" \
    "$OUTPUT" >"$BUILD_DIR/no-replace.txt" 2>&1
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
