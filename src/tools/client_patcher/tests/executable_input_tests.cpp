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
        client_patcher::ExecutableIdentity& peIdentity,
        client_patcher::FileIdentity& fileIdentity)
    {
        client_patcher::PeImage image;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;

        if (!client_patcher::parsePeImage(data, image, parseError))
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

        return client_patcher::computeSha256Hex(
            data, fileIdentity.sha256);
    }

    void testSyntheticInputLoadsAndValidates()
    {
        const std::vector<uint8_t> fixture =
            client_patcher::tests::makeBfa35662Fixture();

        client_patcher::ExecutableIdentity expectedPe = {};
        client_patcher::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        const std::string path = temporaryPath("valid");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = client_patcher::loadAndValidateExecutableInput(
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
                error == client_patcher::ExecutableInputError::None);
    }

    void testFileSizeMismatchRejectedBeforeRead()
    {
        const std::vector<uint8_t> fixture =
            client_patcher::tests::makeBfa35662Fixture();

        client_patcher::ExecutableIdentity expectedPe = {};
        client_patcher::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        expectedFile.fileSize += 1;

        const std::string path = temporaryPath("size-mismatch");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = client_patcher::loadAndValidateExecutableInput(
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
                error == client_patcher::ExecutableInputError::FileSizeMismatch);
    }

    void testPeIdentityMismatchRejected()
    {
        const std::vector<uint8_t> fixture =
            client_patcher::tests::makeBfa35662Fixture();

        client_patcher::ExecutableIdentity expectedPe = {};
        client_patcher::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        ++expectedPe.timestamp;

        const std::string path = temporaryPath("pe-mismatch");
        const bool written = writeFixture(path, fixture);

        std::vector<uint8_t> loaded;
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = client_patcher::loadAndValidateExecutableInput(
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
                error == client_patcher::ExecutableInputError::PeIdentityRejected &&
                peError == client_patcher::ExecutableIdentityError::TimestampMismatch);
    }

    void testMissingInputRejected()
    {
        const std::string path = temporaryPath("missing");
        std::remove(path.c_str());

        std::vector<uint8_t> loaded(3, 0xAA);
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        const bool accepted = client_patcher::loadAndValidateExecutableInput(
            path,
            client_patcher::bfa837Build35662Identity(),
            client_patcher::bfa837Build35662FileIdentity(),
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
                error == client_patcher::ExecutableInputError::OpenFailed);
    }

    void testMalformedPeRejected()
    {
        const std::vector<uint8_t> validFixture =
            client_patcher::tests::makeBfa35662Fixture();

        std::vector<uint8_t> malformedFixture = validFixture;
        malformedFixture[0] = 0;

        client_patcher::ExecutableIdentity expectedPe = {};
        client_patcher::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(validFixture, expectedPe, expectedFile);

        expectedFile.fileSize = malformedFixture.size();
        const bool digestReady = client_patcher::computeSha256Hex(
            malformedFixture, expectedFile.sha256);

        const std::string path = temporaryPath("malformed");
        const bool written = writeFixture(path, malformedFixture);

        std::vector<uint8_t> loaded;
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && digestReady && written)
        {
            accepted = client_patcher::loadAndValidateExecutableInput(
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
                error == client_patcher::ExecutableInputError::PeParseFailed &&
                parseError == client_patcher::PeParseError::InvalidDosSignature);
    }

    void testSameSizeDigestMismatchRejected()
    {
        const std::vector<uint8_t> fixture =
            client_patcher::tests::makeBfa35662Fixture();

        client_patcher::ExecutableIdentity expectedPe = {};
        client_patcher::FileIdentity expectedFile = {};

        const bool identityReady =
            makeExpectedIdentity(fixture, expectedPe, expectedFile);

        std::vector<uint8_t> alteredFixture = fixture;
        alteredFixture.back() ^= 0x01;

        const std::string path = temporaryPath("digest-mismatch");
        const bool written = writeFixture(path, alteredFixture);

        std::vector<uint8_t> loaded;
        client_patcher::PeImage image;
        client_patcher::ExecutableInputError error =
            client_patcher::ExecutableInputError::None;
        client_patcher::PeParseError parseError =
            client_patcher::PeParseError::None;
        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        bool accepted = false;

        if (identityReady && written)
        {
            accepted = client_patcher::loadAndValidateExecutableInput(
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
                error == client_patcher::ExecutableInputError::FileIdentityRejected &&
                fileError == client_patcher::FileIdentityError::Sha256Mismatch);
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
