#include "cdn_types.hpp"

namespace bfa_cdn_downloader
{
    bool KeyValueConfig::has(const std::string& key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] == key)
                return true;
        }

        return false;
    }

    std::string KeyValueConfig::first(const std::string& key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] == key && !values[i].empty())
                return values[i][0];
        }

        return std::string();
    }

    std::vector<std::string> KeyValueConfig::all(
        const std::string& key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (keys[i] == key)
                return values[i];
        }

        return std::vector<std::string>();
    }

    const char* verificationLevelName(VerificationLevel level)
    {
        switch (level)
        {
            case VerificationLevel::None:
                return "none";
            case VerificationLevel::SizeOnly:
                return "size-only";
            case VerificationLevel::ChecksumMd5:
                return "md5-checksum";
            case VerificationLevel::BlteFrames:
                return "blte-frames";
            case VerificationLevel::IndexStructure:
                return "index-structure";
            case VerificationLevel::ArchiveFragments:
                return "archive-fragments";
        }

        return "unknown";
    }

    const char* fileStatusName(FileStatus status)
    {
        switch (status)
        {
            case FileStatus::DryRun:
                return "dry-run";
            case FileStatus::Downloaded:
                return "downloaded";
            case FileStatus::SkippedExisting:
                return "skipped-existing";
            case FileStatus::Partial:
                return "partial";
            case FileStatus::Failed:
                return "failed";
        }

        return "unknown";
    }
}
