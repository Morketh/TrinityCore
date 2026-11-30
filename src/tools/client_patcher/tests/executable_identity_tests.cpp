#include "../executable_identity.hpp"
#include "pe_fixture.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace
{
    int passed = 0;
    int failed = 0;

    void expect(
        const std::string& name,
        bool condition)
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

    client_patcher::PeImage makeBfaImage()
    {
        const std::vector<uint8_t> fixture = client_patcher::tests::makeBfa35662Fixture();
        client_patcher::PeImage image;
        client_patcher::PeParseError error =
            client_patcher::PeParseError::None;

        const bool parsed =
            client_patcher::parsePeImage(fixture, image, error);

        if (!parsed)
        {
            std::cerr << "Fixture parse failed: "
                      << client_patcher::peParseErrorMessage(error)
                      << '\n';
        }

        return image;
    }

    void testBfa35662IdentityMatches()
    {
        const client_patcher::PeImage image = makeBfaImage();
        const client_patcher::ExecutableIdentity expected =
            client_patcher::bfa837Build35662Identity();

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        expect(
            "BFA 35662 synthetic fixture matches expected identity",
            client_patcher::validateExecutableIdentity(image, expected, error) &&
                error == client_patcher::ExecutableIdentityError::None);
    }

    void testMachineMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        image.machine = 0x014C;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Machine mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::MachineMismatch);
    }

    void testSectionCountMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        image.sectionCount = 7;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Section count mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::SectionCountMismatch);
    }

    void testTimestampMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.timestamp;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Timestamp mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::TimestampMismatch);
    }

    void testImageBaseMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.imageBase;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Image base mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::ImageBaseMismatch);
    }

    void testImageSizeMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.imageSize;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Image size mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::ImageSizeMismatch);
    }

    void testOptionalHeaderMagicMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        image.optionalHeaderMagic = 0x010B;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image, client_patcher::bfa837Build35662Identity(), error);

        expect("Optional-header magic mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::OptionalHeaderMagicMismatch);
    }

    void testSectionAlignmentMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.sectionAlignment;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image, client_patcher::bfa837Build35662Identity(), error);

        expect("Section alignment mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::SectionAlignmentMismatch);
    }

    void testFileAlignmentMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.fileAlignment;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image, client_patcher::bfa837Build35662Identity(), error);

        expect("File alignment mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::FileAlignmentMismatch);
    }

    void testHeadersSizeMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.headersSize;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image, client_patcher::bfa837Build35662Identity(), error);

        expect("Headers size mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::HeadersSizeMismatch);
    }

    void testPeOffsetMismatchRejected()
    {
        client_patcher::PeImage image = makeBfaImage();
        ++image.peOffset;

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::None;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image, client_patcher::bfa837Build35662Identity(), error);

        expect("PE offset mismatch rejected",
            !accepted && error == client_patcher::ExecutableIdentityError::PeOffsetMismatch);
    }

    void testSha256KnownVector()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        std::string digest;

        const bool computed = client_patcher::computeSha256Hex(data, digest);

        expect(
            "SHA-256 matches standard abc test vector",
            computed &&
                digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    void testFileIdentityMatches()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        client_patcher::FileIdentity expected = {};
        expected.fileSize = 3;
        expected.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        client_patcher::FileIdentityError error =
            client_patcher::FileIdentityError::Sha256Mismatch;

        const bool accepted =
            client_patcher::validateFileIdentity(data, expected, error);

        expect(
            "Synthetic file identity accepted",
            accepted && error == client_patcher::FileIdentityError::None);
    }

    void testFileSizeMismatchRejected()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        client_patcher::FileIdentity expected = {};
        expected.fileSize = 4;
        expected.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        client_patcher::FileIdentityError error =
            client_patcher::FileIdentityError::None;

        const bool accepted =
            client_patcher::validateFileIdentity(data, expected, error);

        expect(
            "File size mismatch rejected before digest comparison",
            !accepted && error == client_patcher::FileIdentityError::FileSizeMismatch);
    }

    void testFileDigestMismatchRejected()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        client_patcher::FileIdentity expected = {};
        expected.fileSize = 3;
        expected.sha256 =
            "0000000000000000000000000000000000000000000000000000000000000000";

        client_patcher::FileIdentityError error =
            client_patcher::FileIdentityError::None;

        const bool accepted =
            client_patcher::validateFileIdentity(data, expected, error);

        expect(
            "File SHA-256 mismatch rejected",
            !accepted && error == client_patcher::FileIdentityError::Sha256Mismatch);
    }

    void testCombinedInputIdentityAcceptsValidInput()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        const client_patcher::PeImage image = makeBfaImage();

        client_patcher::FileIdentity expectedFile = {};
        expectedFile.fileSize = 3;
        expectedFile.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::TimestampMismatch;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::Sha256Mismatch;

        const bool accepted = client_patcher::validateExecutableInput(
            data,
            image,
            client_patcher::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity accepts matching metadata and file",
            accepted &&
                peError == client_patcher::ExecutableIdentityError::None &&
                fileError == client_patcher::FileIdentityError::None);
    }

    void testCombinedInputIdentityRejectsMetadataFirst()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        client_patcher::PeImage image = makeBfaImage();
        ++image.timestamp;

        client_patcher::FileIdentity expectedFile = {};
        expectedFile.fileSize = 999;
        expectedFile.sha256 = "invalid";

        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::None;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::None;

        const bool accepted = client_patcher::validateExecutableInput(
            data,
            image,
            client_patcher::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity rejects PE metadata before file check",
            !accepted &&
                peError == client_patcher::ExecutableIdentityError::TimestampMismatch &&
                fileError == client_patcher::FileIdentityError::None);
    }

    void testCombinedInputIdentityRejectsFileMismatch()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        const client_patcher::PeImage image = makeBfaImage();

        client_patcher::FileIdentity expectedFile = {};
        expectedFile.fileSize = 4;
        expectedFile.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        client_patcher::ExecutableIdentityError peError =
            client_patcher::ExecutableIdentityError::TimestampMismatch;
        client_patcher::FileIdentityError fileError =
            client_patcher::FileIdentityError::Sha256Mismatch;

        const bool accepted = client_patcher::validateExecutableInput(
            data,
            image,
            client_patcher::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity rejects file mismatch after PE match",
            !accepted &&
                peError == client_patcher::ExecutableIdentityError::None &&
                fileError == client_patcher::FileIdentityError::FileSizeMismatch);
    }

    void testErrorOutputResetsOnSuccess()
    {
        const client_patcher::PeImage image = makeBfaImage();

        client_patcher::ExecutableIdentityError error =
            client_patcher::ExecutableIdentityError::TimestampMismatch;

        const bool accepted = client_patcher::validateExecutableIdentity(
            image,
            client_patcher::bfa837Build35662Identity(),
            error);

        expect(
            "Successful validation resets previous error",
            accepted && error == client_patcher::ExecutableIdentityError::None);
    }
}

int main()
{
    std::cout << "========== EXECUTABLE IDENTITY TESTS ==========\n";

    testBfa35662IdentityMatches();
    testMachineMismatchRejected();
    testSectionCountMismatchRejected();
    testTimestampMismatchRejected();
    testImageBaseMismatchRejected();
    testImageSizeMismatchRejected();
    testOptionalHeaderMagicMismatchRejected();
    testSectionAlignmentMismatchRejected();
    testFileAlignmentMismatchRejected();
    testHeadersSizeMismatchRejected();
    testPeOffsetMismatchRejected();
    testSha256KnownVector();
    testFileIdentityMatches();
    testFileSizeMismatchRejected();
    testFileDigestMismatchRejected();
    testCombinedInputIdentityAcceptsValidInput();
    testCombinedInputIdentityRejectsMetadataFirst();
    testCombinedInputIdentityRejectsFileMismatch();
    testErrorOutputResetsOnSuccess();

    std::cout << "\n========== TEST SUMMARY ==========\n";
    std::cout << "Total:  " << passed + failed << '\n';
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';

    if (failed != 0)
    {
        return 1;
    }

    std::cout << "\nALL EXECUTABLE IDENTITY TESTS PASSED\n";
    return 0;
}
