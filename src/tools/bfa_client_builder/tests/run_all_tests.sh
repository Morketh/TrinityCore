#!/usr/bin/env bash
# Run every bfa_client_builder test suite in sequence.
# Any suite failure aborts with a non-zero exit status.

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

SUITES=(
    run_pe_image_tests.sh
    run_atomic_output_tests.sh
    run_filesystem_backend_tests.sh
    run_patch_evidence_tests.sh
    run_patch_catalog_tests.sh
    run_patch_pipeline_tests.sh
    run_determinism_tests.sh
    run_inspector_tests.sh
    run_patcher_tests.sh
)

for suite in "${SUITES[@]}"; do
    echo
    echo "############################################################"
    echo "# SUITE: $suite"
    echo "############################################################"
    "$SCRIPT_DIR/$suite"
done

echo
echo "ALL BFA CLIENT BUILDER TEST SUITES PASSED"
