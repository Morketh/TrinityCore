#pragma once

#include "cdn_types.hpp"

#include <string>
#include <vector>

namespace bfa_cdn_downloader
{
    // Parses an NGDP TSV table ("Name!STRING:0|Other!HEX:16|...")
    // into column names and string rows. Used for the versions and
    // cdns endpoints. Returns false when the content has no header
    // row or the column counts are inconsistent.
    bool parseNgdpTsv(
        const std::string& content,
        std::vector<std::string>& columnNames,
        std::vector<std::vector<std::string> >& rows,
        std::string& errorOut);

    // Selects the row whose first column (region) matches `region`.
    // Falls back to row "xx" when present and the exact region is
    // missing (the cdns table uses "xx" as a catch-all).
    bool selectTsvRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::vector<std::string> >& rows,
        const std::string& region,
        std::vector<std::string>& rowOut,
        std::string& errorOut);

    bool parseVersionsRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::string>& row,
        VersionsRow& versionsOut,
        std::string& errorOut);

    bool parseCdnsRow(
        const std::vector<std::string>& columnNames,
        const std::vector<std::string>& row,
        CdnsRow& cdnsOut,
        std::string& errorOut);

    // Parses a "# <Name> Configuration" key = value file. Values are
    // split on spaces. Comment lines start with '#'. Empty lines are
    // skipped. CRLF and LF line endings are both accepted.
    bool parseKeyValueConfig(
        const std::string& content,
        KeyValueConfig& configOut,
        std::string& errorOut);

    bool parseBuildConfig(
        const KeyValueConfig& config,
        BuildConfigInfo& infoOut,
        std::string& errorOut);

    bool parseCdnConfig(
        const KeyValueConfig& config,
        CdnConfigInfo& infoOut,
        std::string& errorOut);

    // True when the string is exactly `length` lowercase hex chars.
    bool isLowerHex(const std::string& value, size_t length);

    // Splits on a single character delimiter.
    std::vector<std::string> splitString(
        const std::string& text,
        char delimiter);
}
