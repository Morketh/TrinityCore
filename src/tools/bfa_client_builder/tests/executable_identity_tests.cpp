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

    bfa_client_builder::PeImage makeBfaImage()
    {
        const std::vector<uint8_t> fixture = bfa_client_builder::tests::makeBfa35662Fixture();
        bfa_client_builder::PeImage image;
        bfa_client_builder::PeParseError error =
            bfa_client_builder::PeParseError::None;

        const bool parsed =
            bfa_client_builder::parsePeImage(fixture, image, error);

        if (!parsed)
        {
            std::cerr << "Fixture parse failed: "
                      << bfa_client_builder::peParseErrorMessage(error)
                      << '\n';
        }

        return image;
    }

    void testBfa35662IdentityMatches()
    {
        const bfa_client_builder::PeImage image = makeBfaImage();
        const bfa_client_builder::ExecutableIdentity expected =
            bfa_client_builder::bfa837Build35662Identity();

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        expect(
            "BFA 35662 synthetic fixture matches expected identity",
            bfa_client_builder::validateExecutableIdentity(image, expected, error) &&
                error == bfa_client_builder::ExecutableIdentityError::None);
    }

    void testMachineMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        image.machine = 0x014C;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Machine mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::MachineMismatch);
    }

    void testSectionCountMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        image.sectionCount = 7;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Section count mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::SectionCountMismatch);
    }

    void testTimestampMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.timestamp;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Timestamp mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::TimestampMismatch);
    }

    void testImageBaseMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.imageBase;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Image base mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::ImageBaseMismatch);
    }

    void testImageSizeMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.imageSize;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Image size mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::ImageSizeMismatch);
    }

    void testOptionalHeaderMagicMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        image.optionalHeaderMagic = 0x010B;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image, bfa_client_builder::bfa837Build35662Identity(), error);

        expect("Optional-header magic mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::OptionalHeaderMagicMismatch);
    }

    void testSectionAlignmentMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.sectionAlignment;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image, bfa_client_builder::bfa837Build35662Identity(), error);

        expect("Section alignment mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::SectionAlignmentMismatch);
    }

    void testFileAlignmentMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.fileAlignment;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image, bfa_client_builder::bfa837Build35662Identity(), error);

        expect("File alignment mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::FileAlignmentMismatch);
    }

    void testHeadersSizeMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.headersSize;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image, bfa_client_builder::bfa837Build35662Identity(), error);

        expect("Headers size mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::HeadersSizeMismatch);
    }

    void testPeOffsetMismatchRejected()
    {
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.peOffset;

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image, bfa_client_builder::bfa837Build35662Identity(), error);

        expect("PE offset mismatch rejected",
            !accepted && error == bfa_client_builder::ExecutableIdentityError::PeOffsetMismatch);
    }

    void testSha256KnownVector()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        std::string digest;

        const bool computed = bfa_client_builder::computeSha256Hex(data, digest);

        expect(
            "SHA-256 matches standard abc test vector",
            computed &&
                digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    void testFileIdentityMatches()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        bfa_client_builder::FileIdentity expected = {};
        expected.fileSize = 3;
        expected.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        bfa_client_builder::FileIdentityError error =
            bfa_client_builder::FileIdentityError::Sha256Mismatch;

        const bool accepted =
            bfa_client_builder::validateFileIdentity(data, expected, error);

        expect(
            "Synthetic file identity accepted",
            accepted && error == bfa_client_builder::FileIdentityError::None);
    }

    void testFileSizeMismatchRejected()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        bfa_client_builder::FileIdentity expected = {};
        expected.fileSize = 4;
        expected.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        bfa_client_builder::FileIdentityError error =
            bfa_client_builder::FileIdentityError::None;

        const bool accepted =
            bfa_client_builder::validateFileIdentity(data, expected, error);

        expect(
            "File size mismatch rejected before digest comparison",
            !accepted && error == bfa_client_builder::FileIdentityError::FileSizeMismatch);
    }

    void testFileDigestMismatchRejected()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};

        bfa_client_builder::FileIdentity expected = {};
        expected.fileSize = 3;
        expected.sha256 =
            "0000000000000000000000000000000000000000000000000000000000000000";

        bfa_client_builder::FileIdentityError error =
            bfa_client_builder::FileIdentityError::None;

        const bool accepted =
            bfa_client_builder::validateFileIdentity(data, expected, error);

        expect(
            "File SHA-256 mismatch rejected",
            !accepted && error == bfa_client_builder::FileIdentityError::Sha256Mismatch);
    }

    void testCombinedInputIdentityAcceptsValidInput()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        const bfa_client_builder::PeImage image = makeBfaImage();

        bfa_client_builder::FileIdentity expectedFile = {};
        expectedFile.fileSize = 3;
        expectedFile.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::TimestampMismatch;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::Sha256Mismatch;

        const bool accepted = bfa_client_builder::validateExecutableInput(
            data,
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity accepts matching metadata and file",
            accepted &&
                peError == bfa_client_builder::ExecutableIdentityError::None &&
                fileError == bfa_client_builder::FileIdentityError::None);
    }

    void testCombinedInputIdentityRejectsMetadataFirst()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        bfa_client_builder::PeImage image = makeBfaImage();
        ++image.timestamp;

        bfa_client_builder::FileIdentity expectedFile = {};
        expectedFile.fileSize = 999;
        expectedFile.sha256 = "invalid";

        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::None;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::None;

        const bool accepted = bfa_client_builder::validateExecutableInput(
            data,
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity rejects PE metadata before file check",
            !accepted &&
                peError == bfa_client_builder::ExecutableIdentityError::TimestampMismatch &&
                fileError == bfa_client_builder::FileIdentityError::None);
    }

    void testCombinedInputIdentityRejectsFileMismatch()
    {
        const std::vector<uint8_t> data = {'a', 'b', 'c'};
        const bfa_client_builder::PeImage image = makeBfaImage();

        bfa_client_builder::FileIdentity expectedFile = {};
        expectedFile.fileSize = 4;
        expectedFile.sha256 =
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

        bfa_client_builder::ExecutableIdentityError peError =
            bfa_client_builder::ExecutableIdentityError::TimestampMismatch;
        bfa_client_builder::FileIdentityError fileError =
            bfa_client_builder::FileIdentityError::Sha256Mismatch;

        const bool accepted = bfa_client_builder::validateExecutableInput(
            data,
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            expectedFile,
            peError,
            fileError);

        expect(
            "Combined input identity rejects file mismatch after PE match",
            !accepted &&
                peError == bfa_client_builder::ExecutableIdentityError::None &&
                fileError == bfa_client_builder::FileIdentityError::FileSizeMismatch);
    }

    void testErrorOutputResetsOnSuccess()
    {
        const bfa_client_builder::PeImage image = makeBfaImage();

        bfa_client_builder::ExecutableIdentityError error =
            bfa_client_builder::ExecutableIdentityError::TimestampMismatch;

        const bool accepted = bfa_client_builder::validateExecutableIdentity(
            image,
            bfa_client_builder::bfa837Build35662Identity(),
            error);

        expect(
            "Successful validation resets previous error",
            accepted && error == bfa_client_builder::ExecutableIdentityError::None);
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
