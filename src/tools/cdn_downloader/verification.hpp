#pragma once

namespace cdn_downloader
{
    // Strength of the integrity evidence collected for one object. The
    // ladder is product neutral; each level implies every weaker level
    // was also satisfied.
    enum class VerificationLevel
    {
        None,            // no authoritative metadata available
        SizeOnly,        // exact size matched metadata
        ChecksumMd5,     // MD5(content) matched the authoritative name
        BlteFrames,      // every BLTE frame hash matched
        IndexStructure,  // archive index footer + naming chain verified
        ArchiveFragments // every indexed fragment starts with BLTE magic
    };

    inline const char* verificationLevelName(VerificationLevel level)
    {
        switch (level)
        {
            case VerificationLevel::None:
                return "none";
            case VerificationLevel::SizeOnly:
                return "size";
            case VerificationLevel::ChecksumMd5:
                return "md5";
            case VerificationLevel::BlteFrames:
                return "blte-frames";
            case VerificationLevel::IndexStructure:
                return "index-structure";
            case VerificationLevel::ArchiveFragments:
                return "archive-fragments";
        }

        return "unknown";
    }
}
