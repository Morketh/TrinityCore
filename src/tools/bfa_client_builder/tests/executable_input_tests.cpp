#include "../executable_input.hpp"
#include "pe_fixture.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>

namespace
{
    int passed = 0;
    int failed = 0;

    void expect(const std::string& name, bool condition)
    {
        if (condition)
        {
            ++passed;
            std::cout << "[PASS] " << name << '\n';
            return;
        }

        ++failed;
        std::cout << "[FAIL] " << name << '\n';
    }

    std::string temporaryPath(const std::string& suffix)
    {
        return "/tmp/bfa-identity-" +
            std::to_string(static_cast<long long>(getpid())) +
            "-" + suffix + ".exe";
    }

    bool writeFixture(
        const std::string& path,
        const std::vector<uint8_t>& data)
    {
        std::ofstream output(path.c_str(), std::ios::binary | std::ios::trunc);
        if (!output)
        {
            return false;
        }

        if (!data.empty())
        {
            output.write(
                reinterpret_cast<const char*>(data.data()),
                static_cast<std::streamsize>(data.size()));
        }

        output.close();
        return output.good();
    }

    bool makeExpectedIdentity(
        const std::vector<uint8_t>& data,
        bfa_client_builder::ExecutableIdentity& peIdentity,
        bfa_client_builder::FileIdentity& fileIdentity)
    {
        bfa_client_builder::PeImage image;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;

        if (!bfa_client_builder::parsePeImage(data, image, parseError))
        {
            return false;
        }

        peIdentity.machine = image.machine;
        peIdentity.sectionCount = image.sectionCount;
        peIdentity.timestamp = image.timestamp;
        peIdentity.optionalHeaderMagic = image.optionalHeaderMagic;
        peIdentity.imageBase = image.imageBase;
        peIdentity.sectionAlignment = image.sectionAlignment;
        peIdentity.fileAlignment = image.fileAlignment;
        peIdentity.imageSize = image.imageSize;
        peIdentity.headersSize = image.headersSize;
        peIdentity.peOffset = image.peOffset;

        fileIdentity.fileSize = data.size();

        return bfa_client_builder::computeSha256Hex(
            data, fileIdentity.sha256);
    }

    void testSyntheticInputLoadsAndValidates()
    {
        const std::vector<uint8_t> fixture =
            bfa_client_builder::tests::makeBfa35662Fixture();

        bfa_client_builder::ExecutableIdentity expectedPe = {};
        bfa_client_builder::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        const std::string path = temporaryPath("valid");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = bfa_client_builder::loadAndValidateExecutableInput(
                path,
                expectedPe,
                expectedFile,
                loaded,
                image,
                error,
                parseError,
                peError,
                fileError);
        }

        std::remove(path.c_str());

        expect(
            "Synthetic disk input loads and validates",
            accepted &&
                loaded == fixture &&
                error == bfa_client_builder::ExecutableInputError::None);
    }

    void testFileSizeMismatchRejectedBeforeRead()
    {
        const std::vector<uint8_t> fixture =
            bfa_client_builder::tests::makeBfa35662Fixture();

        bfa_client_builder::ExecutableIdentity expectedPe = {};
        bfa_client_builder::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        expectedFile.fileSize += 1;

        const std::string path = temporaryPath("size-mismatch");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = bfa_client_builder::loadAndValidateExecutableInput(
                path,
                expectedPe,
                expectedFile,
                loaded,
                image,
                error,
                parseError,
                peError,
                fileError);
        }

        std::remove(path.c_str());

        expect(
            "Disk input size mismatch rejected",
            !accepted &&
                loaded.empty() &&
                error == bfa_client_builder::ExecutableInputError::FileSizeMismatch);
    }

    void testPeIdentityMismatchRejected()
    {
        const std::vector<uint8_t> fixture =
            bfa_client_builder::tests::makeBfa35662Fixture();

        bfa_client_builder::ExecutableIdentity expectedPe = {};
        bfa_client_builder::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        ++expectedPe.timestamp;

        const std::string path = temporaryPath("pe-mismatch");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = bfa_client_builder::loadAndValidateExecutableInput(
                path,
                expectedPe,
                expectedFile,
                loaded,
                image,
                error,
                parseError,
                peError,
                fileError);
        }

        std::remove(path.c_str());

        expect(
            "Disk input PE identity mismatch rejected",
            !accepted &&
                loaded.empty() &&
                error == bfa_client_builder::ExecutableInputError::PeIdentityRejected &&
                peError == bfa_client_builder::ExecutableIdentityError::TimestampMismatch);
    }

    void testMissingInputRejected()
    {
        const std::string path = temporaryPath("missing");
        std::remove(path.c_str());

        std::vector<uint8_t> loaded(3, 0xAA);
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        const bool accepted = bfa_client_builder::loadAndValidateExecutableInput(
            path,
            bfa_client_builder::bfa837Build35662Identity(),
            bfa_client_builder::bfa837Build35662FileIdentity(),
            loaded,
            image,
            error,
            parseError,
            peError,
            fileError);

        expect(
            "Missing input file rejected and output cleared",
            !accepted &&
                loaded.empty() &&
                error == bfa_client_builder::ExecutableInputError::OpenFailed);
    }

    void testMalformedPeRejected()
    {
        const std::vector<uint8_t> validFixture =
            bfa_client_builder::tests::makeBfa35662Fixture();

        std::vector<uint8_t> malformedFixture = validFixture;
        malformedFixture[0] = 0;

        bfa_client_builder::ExecutableIdentity expectedPe = {};
        bfa_client_builder::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(validFixture, expectedPe, expectedFile);

        expectedFile.fileSize = malformedFixture.size();
        const bool digestReady = bfa_client_builder::computeSha256Hex(
            malformedFixture, expectedFile.sha256);

        const std::string path = temporaryPath("malformed");
        const bool written = writeFixture(path, malformedFixture);

        std::vector<uint8_t> loaded;
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && digestReady && written)
        {
            accepted = bfa_client_builder::loadAndValidateExecutableInput(
                path,
                expectedPe,
                expectedFile,
                loaded,
                image,
                error,
                parseError,
                peError,
                fileError);
        }

        std::remove(path.c_str());

        expect(
            "Malformed PE rejected before identity validation",
            !accepted &&
                loaded.empty() &&
                error == bfa_client_builder::ExecutableInputError::PeParseFailed &&
                parseError == bfa_client_builder::PeParseError::InvalidDosSignature);
    }

    void testSameSizeDigestMismatchRejected()
    {
        const std::vector<uint8_t> fixture =
            bfa_client_builder::tests::makeBfa35662Fixture();

        bfa_client_builder::ExecutableIdentity expectedPe = {};
        bfa_client_builder::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        std::vector<uint8_t> alteredFixture = fixture;
        alteredFixture.back() ^= 0x01;

        const std::string path = temporaryPath("digest-mismatch");
        const bool written = writeFixture(path, alteredFixture);

        std::vector<uint8_t> loaded;
        bfa_client_builder::PeImage image;
        bfa_client_builder::ExecutableInputError error =
            bfa_client_builder::ExecutableInputError::None;
        bfa_client_builder::PeParseError parseError =
            bfa_client_builder::PeParseError::None;
        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = bfa_client_builder::loadAndValidateExecutableInput(
                path,
                expectedPe,
                expectedFile,
                loaded,
                image,
                error,
                parseError,
                peError,
                fileError);
        }

        std::remove(path.c_str());

        expect(
            "Same-size altered input rejected by SHA-256",
            !accepted &&
                loaded.empty() &&
                error == bfa_client_builder::ExecutableInputError::FileIdentityRejected &&
                fileError == bfa_client_builder::FileIdentityError::Sha256Mismatch);
    }

}

int main()
{
    std::cout << "========== EXECUTABLE INPUT TESTS ==========\n";

    testSyntheticInputLoadsAndValidates();
    testFileSizeMismatchRejectedBeforeRead();
    testPeIdentityMismatchRejected();
    testMissingInputRejected();
    testMalformedPeRejected();
    testSameSizeDigestMismatchRejected();

    std::cout << "\n========== TEST SUMMARY ==========\n";
    std::cout << "Total:  " << passed + failed << '\n';
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';

    if (failed != 0)
    {
        return 1;
    }

    std::cout << "\nALL EXECUTABLE INPUT TESTS PASSED\n";
    return 0;
}
