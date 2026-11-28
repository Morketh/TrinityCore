#!/usr/bin/env bash

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)"
BUILDER_DIR="$ROOT_DIR/src/tools/bfa_client_builder"

EXECUTABLE="${1:-/home/admiral/bfa35662-Wow.exe}"
BUILD_DIR="$(mktemp -d /tmp/bfa-inspector-tests.XXXXXX)"

cleanup()
{
    rm -rf "$BUILD_DIR"
}

trap cleanup EXIT HUP INT TERM

INSPECTOR="$BUILD_DIR/bfa_client_inspector"
ALTERED="$BUILD_DIR/altered.exe"
TRUNCATED="$BUILD_DIR/truncated.exe"
OUTPUT="$BUILD_DIR/output.txt"

PASSED=0
FAILED=0

pass()
{
    PASSED=$((PASSED + 1))
    printf '[PASS] %s\n' "$1"
}

fail()
{
    FAILED=$((FAILED + 1))
    printf '[FAIL] %s\n' "$1"
}

printf '\n========== BUILD INSPECTOR ==========\n'

if ! g++ \
    -std=c++11 -Wall -Wextra -Wpedantic -Werror \
    "$BUILDER_DIR/pe_image.cpp" \
    "$BUILDER_DIR/inspect_main.cpp" \
    -lcrypto \
    -o "$INSPECTOR"
then
    printf 'Inspector build failed.\n'
    false
else
    printf 'Inspector build passed.\n'
fi

printf '\n========== PRODUCTION EXECUTABLE EVIDENCE ==========\n'

if [[ ! -f "$EXECUTABLE" ]]; then
    printf 'Executable not found: %s\n' "$EXECUTABLE"
    false
fi

stat -c 'File size: %s bytes' "$EXECUTABLE"
sha256sum "$EXECUTABLE"
file "$EXECUTABLE"

printf '\n========== RECORD ORIGINAL EXECUTABLE IDENTITY ==========\n'

ORIGINAL_SHA256="$(sha256sum "$EXECUTABLE" | awk '{print $1}')"
ORIGINAL_SIZE="$(stat -c '%s' "$EXECUTABLE")"

printf 'Original SHA-256: %s\n' "$ORIGINAL_SHA256"
printf 'Original size:    %s bytes\n' "$ORIGINAL_SIZE"

printf '\n========== VERIFY PRODUCTION EXECUTABLE IMMUTABILITY ==========\n'

FINAL_SHA256="$(sha256sum "$EXECUTABLE" | awk '{print $1}')"
FINAL_SIZE="$(stat -c '%s' "$EXECUTABLE")"

printf 'Final SHA-256: %s\n' "$FINAL_SHA256"
printf 'Final size:    %s bytes\n' "$FINAL_SIZE"

if [[ "$FINAL_SHA256" == "$ORIGINAL_SHA256" &&
      "$FINAL_SIZE" == "$ORIGINAL_SIZE" ]]; then
    pass "Production executable remained unchanged"
else
    fail "Production executable was modified"
    printf 'Original SHA-256: %s\n' "$ORIGINAL_SHA256"
    printf 'Final SHA-256:    %s\n' "$FINAL_SHA256"
    printf 'Original size:    %s\n' "$ORIGINAL_SIZE"
    printf 'Final size:       %s\n' "$FINAL_SIZE"
fi

printf '\n========== INSPECTOR ACCEPTANCE TEST ==========\n'

if "$INSPECTOR" "$EXECUTABLE" >"$OUTPUT" 2>&1; then
    if grep -Fq 'Validation: PASS' "$OUTPUT" &&
       grep -Fq 'Build: BFA 8.3.7 / 35662' "$OUTPUT" &&
       grep -Fq "$ORIGINAL_SHA256" "$OUTPUT" &&
       grep -Fq "Sections: 8" "$OUTPUT"
    then
        pass "Real build 35662 executable accepted and reported"
    else
        fail "Real executable returned success but report was incomplete"
        cat "$OUTPUT"
    fi
else
    fail "Real build 35662 executable rejected"
    cat "$OUTPUT"
fi

printf '\n========== ARGUMENT VALIDATION TESTS ==========\n'

if "$INSPECTOR" >"$OUTPUT" 2>&1; then
    fail "Missing argument unexpectedly accepted"
else
    STATUS=$?
    if [[ "$STATUS" -eq 2 ]] &&
       grep -Fq 'Usage:' "$OUTPUT"
    then
        pass "Missing argument rejected with usage status"
    else
        fail "Missing argument returned unexpected status or output"
        cat "$OUTPUT"
    fi
fi

if "$INSPECTOR" "$BUILD_DIR/does-not-exist.exe" >"$OUTPUT" 2>&1; then
    fail "Missing input path unexpectedly accepted"
else
    if grep -Fq 'Could not open executable input' "$OUTPUT"; then
        pass "Missing input path rejected"
    else
        fail "Missing input path returned unexpected diagnostic"
        cat "$OUTPUT"
    fi
fi

printf '\n========== FILE IDENTITY REJECTION TESTS ==========\n'

cp "$EXECUTABLE" "$ALTERED"
cp "$EXECUTABLE" "$TRUNCATED"

python3 - "$ALTERED" <<'PY'
import sys

path = sys.argv[1]

with open(path, "r+b") as executable:
    executable.seek(-1, 2)
    value = executable.read(1)
    executable.seek(-1, 2)
    executable.write(bytes([value[0] ^ 0x01]))
PY

if "$INSPECTOR" "$ALTERED" >"$OUTPUT" 2>&1; then
    fail "Same-size altered executable unexpectedly accepted"
else
    if grep -Fq 'SHA-256 does not match expected identity' "$OUTPUT"; then
        pass "Same-size altered executable rejected by SHA-256"
    else
        fail "Altered executable returned unexpected diagnostic"
        cat "$OUTPUT"
    fi
fi

truncate -s -1 "$TRUNCATED"

if "$INSPECTOR" "$TRUNCATED" >"$OUTPUT" 2>&1; then
    fail "Truncated executable unexpectedly accepted"
else
    if grep -Fq 'size does not match expected size' "$OUTPUT"; then
        pass "Truncated executable rejected by file-size check"
    else
        fail "Truncated executable returned unexpected diagnostic"
        cat "$OUTPUT"
    fi
fi

printf '\n========== INSPECTOR TEST SUMMARY ==========\n'
printf 'Passed: %s\n' "$PASSED"
printf 'Failed: %s\n' "$FAILED"

if [[ "$FAILED" -eq 0 ]]; then
    printf 'ALL INSPECTOR TESTS PASSED\n'
else
    printf 'INSPECTOR TESTS FAILED\n'
fi

[[ "$FAILED" -eq 0 ]]