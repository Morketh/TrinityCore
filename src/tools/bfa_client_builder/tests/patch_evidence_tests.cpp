#include "../patch_evidence.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace bfa_client_builder;

namespace
{
    PatchOperation makeOperation()
    {
        return PatchOperation(
            0x1234,
            std::vector<uint8_t>{0x11, 0x22, 0x33},
            std::vector<uint8_t>{0xAA, 0xBB, 0xCC},
            "TEST-001",
            "Evidence validator test");
    }

    PatchEvidence makeEvidence()
    {
        PatchEvidence evidence;
        evidence.patchId = "TEST-001";
        evidence.rva = 0x1234;
        evidence.originalBytes = {0x11, 0x22, 0x33};
        evidence.replacementBytes = {0xAA, 0xBB, 0xCC};
        evidence.source = "Synthetic PE fixture";
        evidence.observation = "Known bytes at the test RVA";

        return evidence;
    }

    bool validate(
        const std::vector<PatchOperation>& operations,
        const std::vector<PatchEvidence>& evidence,
        PatchEvidenceError expectedError)
    {
        PatchEvidenceError error = PatchEvidenceError::None;
        size_t failedIndex = static_cast<size_t>(-1);

        const bool result = validatePatchEvidenceCatalog(
            operations,
            evidence,
            error,
            failedIndex);

        if (expectedError == PatchEvidenceError::None)
        {
            return result &&
                error == PatchEvidenceError::None &&
                failedIndex == static_cast<size_t>(-1);
        }

        return !result && error == expectedError;
    }

    bool runTest(const char* name, bool (*test)())
    {
        if (!test())
        {
            std::cerr << "[FAIL] " << name << '\n';
            return false;
        }

        std::cout << "[PASS] " << name << '\n';
        return true;
    }

    bool testValidEvidence()
    {
        return validate(
            {makeOperation()},
            {makeEvidence()},
            PatchEvidenceError::None);
    }

    bool testMissingEvidence()
    {
        return validate(
            {makeOperation()},
            {},
            PatchEvidenceError::OperationEvidenceCountMismatch);
    }

    bool testEmptyPatchId()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.patchId.clear();

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::EmptyPatchId);
    }

    bool testDuplicateEvidenceIds()
    {
        std::vector<PatchOperation> operations;
        operations.push_back(makeOperation());

        PatchOperation secondOperation = makeOperation();
        secondOperation.rva = 0x2000;
        secondOperation.patchId = "TEST-002";
        operations.push_back(secondOperation);

        std::vector<PatchEvidence> evidence;
        evidence.push_back(makeEvidence());

        PatchEvidence secondEvidence = makeEvidence();
        secondEvidence.rva = 0x2000;
        evidence.push_back(secondEvidence);

        return validate(
            operations,
            evidence,
            PatchEvidenceError::DuplicatePatchId);
    }

    bool testEmptySource()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.source.clear();

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::EmptySource);
    }

    bool testEmptyObservation()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.observation.clear();

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::EmptyObservation);
    }

    bool testEmptyOriginalBytes()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.originalBytes.clear();

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::EmptyOriginalBytes);
    }

    bool testEmptyReplacementBytes()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.replacementBytes.clear();

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::EmptyReplacementBytes);
    }

    bool testPatchIdMismatch()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.patchId = "OTHER-ID";

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::PatchIdMismatch);
    }

    bool testRvaMismatch()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.rva = 0x5678;

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::RvaMismatch);
    }

    bool testOriginalBytesMismatch()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.originalBytes[1] = 0xFE;

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::OriginalBytesMismatch);
    }

    bool testReplacementBytesMismatch()
    {
        PatchEvidence evidence = makeEvidence();
        evidence.replacementBytes[1] = 0xFE;

        return validate(
            {makeOperation()},
            {evidence},
            PatchEvidenceError::ReplacementBytesMismatch);
    }
}

int main()
{
    size_t passed = 0;
    size_t failed = 0;

    std::cout << "========== PATCH EVIDENCE TESTS ==========\n";

    const struct
    {
        const char* name;
        bool (*test)();
    } tests[] =
    {
        {"Valid evidence accepted", testValidEvidence},
        {"Missing evidence rejected", testMissingEvidence},
        {"Empty patch ID rejected", testEmptyPatchId},
        {"Duplicate evidence IDs rejected", testDuplicateEvidenceIds},
        {"Empty evidence source rejected", testEmptySource},
        {"Empty observation rejected", testEmptyObservation},
        {"Empty original bytes rejected", testEmptyOriginalBytes},
        {"Empty replacement bytes rejected", testEmptyReplacementBytes},
        {"Patch ID mismatch rejected", testPatchIdMismatch},
        {"RVA mismatch rejected", testRvaMismatch},
        {"Original bytes mismatch rejected", testOriginalBytesMismatch},
        {"Replacement bytes mismatch rejected", testReplacementBytesMismatch}
    };

    for (size_t index = 0; index < sizeof(tests) / sizeof(tests[0]); ++index)
    {
        if (runTest(tests[index].name, tests[index].test))
            ++passed;
        else
            ++failed;
    }

    std::cout << "\n========== TEST SUMMARY ==========\n";
    std::cout << "Total:  " << passed + failed << '\n';
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';

    if (failed != 0)
        return 1;

    std::cout << "ALL PATCH EVIDENCE TESTS PASSED\n";
    return 0;
}