#include "archive_acquisition.hpp"

#include "blte.hpp"
#include "file_backend.hpp"
#include "hash_utils.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace bfa_cdn_downloader
{
    namespace
    {
        struct FragmentSink
        {
            std::ofstream* stream;
            uint64_t written;
        };

        bool fragmentSink(
            const uint8_t* data,
            size_t length,
            void* context)
        {
            FragmentSink* sink = static_cast<FragmentSink*>(context);

            if (sink == nullptr || sink->stream == nullptr)
                return false;

            sink->stream->write(
                reinterpret_cast<const char*>(data),
                static_cast<std::streamsize>(length));

            if (!*(sink->stream))
                return false;

            sink->written += length;
            return true;
        }

        bool md5FileRange(
            const std::string& path,
            uint64_t offset,
            uint64_t size,
            std::string& digestOut,
            std::string& errorOut)
        {
            std::ifstream input(path.c_str(), std::ios::binary);

            if (!input)
            {
                errorOut = "could not open archive for fragment check";
                return false;
            }

            input.seekg(static_cast<std::streamoff>(offset),
                std::ios::beg);

            if (!input)
            {
                errorOut = "could not seek archive fragment";
                return false;
            }

            Md5Streamer hasher;
            std::vector<uint8_t> buffer(65536);
            uint64_t remaining = size;

            while (remaining > 0)
            {
                size_t chunk = buffer.size();

                if (remaining < chunk)
                    chunk = static_cast<size_t>(remaining);
                input.read(
                    reinterpret_cast<char*>(buffer.data()),
                    static_cast<std::streamsize>(chunk));

                if (input.gcount() != static_cast<std::streamsize>(chunk))
                {
                    errorOut = "archive fragment is truncated";
                    return false;
                }

                hasher.update(buffer.data(), chunk);
                remaining -= chunk;
            }

            return hasher.finish(digestOut);
        }

        bool copyRangeToTemp(
            const std::string& source,
            uint64_t offset,
            uint64_t size,
            const std::string& destination,
            std::string& errorOut)
        {
            std::ifstream input(source.c_str(), std::ios::binary);

            if (!input)
            {
                errorOut = "could not open archive work file";
                return false;
            }

            input.seekg(static_cast<std::streamoff>(offset),
                std::ios::beg);

            if (!input)
            {
                errorOut = "could not seek archive fragment";
                return false;
            }

            std::ofstream output(
                destination.c_str(),
                std::ios::binary | std::ios::trunc);

            if (!output)
            {
                errorOut = "could not create fragment verification file";
                return false;
            }

            std::vector<char> buffer(65536);
            uint64_t remaining = size;

            while (remaining > 0)
            {
                size_t chunk = buffer.size();

                if (remaining < chunk)
                    chunk = static_cast<size_t>(remaining);

                input.read(buffer.data(),
                    static_cast<std::streamsize>(chunk));

                if (input.gcount() != static_cast<std::streamsize>(chunk))
                {
                    errorOut = "archive fragment range is truncated";
                    return false;
                }

                output.write(buffer.data(),
                    static_cast<std::streamsize>(chunk));

                if (!output)
                {
                    errorOut = "could not write fragment verification file";
                    return false;
                }

                remaining -= chunk;
            }

            return true;
        }

        bool fragmentContentMatches(
            const std::string& path,
            const ArchiveFragmentPlan& fragment,
            uint64_t sourceOffset,
            std::string& errorOut)
        {
            std::string digest;

            if (fragment.archiveClass != "data")
            {
                if (md5FileRange(
                        path, sourceOffset, fragment.size,
                        digest, errorOut) &&
                    digest == fragment.fragmentKey)
                {
                    return true;
                }

                errorOut = "fragment MD5 does not match its index EKey";
                return false;
            }

            // Data archive indexes in the observed build do not carry
            // a key that equals either the encoded or decoded fragment
            // MD5. Require a complete BLTE decode of exactly the indexed
            // range for every data fragment, including existing ones.
            const std::string verifyPath =
                path + ".verify-" + std::to_string(sourceOffset) +
                "-" + fragment.fragmentKey;
            std::string localError;

            removeFileIfExists(verifyPath, localError);

            if (!copyRangeToTemp(
                    path, sourceOffset, fragment.size,
                    verifyPath, localError))
            {
                removeFileIfExists(verifyPath, localError);
                errorOut = localError;
                return false;
            }

            std::vector<uint8_t> decoded;

            if (!decodeBlteFile(verifyPath, -1, decoded, localError))
            {
                removeFileIfExists(verifyPath, localError);
                errorOut =
                    "data fragment is not decodable BLTE: " + localError;
                return false;
            }

            removeFileIfExists(verifyPath, localError);
            return true;
        }

        bool fragmentPresent(
            const std::string& path,
            const ArchiveFragmentPlan& fragment,
            std::string& errorOut)
        {
            return fragmentContentMatches(
                path, fragment, fragment.offset, errorOut);
        }

        bool copyFileRange(
            const std::string& source,
            const std::string& destination,
            uint64_t offset,
            std::string& errorOut)
        {
            std::ifstream input(source.c_str(), std::ios::binary);
            std::fstream output(
                destination.c_str(),
                std::ios::in | std::ios::out | std::ios::binary);

            if (!output)
            {
                std::ofstream create(
                    destination.c_str(),
                    std::ios::binary | std::ios::trunc);
                create.close();
                output.open(
                    destination.c_str(),
                    std::ios::in | std::ios::out | std::ios::binary);
            }

            if (!input || !output)
            {
                errorOut = "could not open fragment or archive work file";
                return false;
            }

            output.seekp(static_cast<std::streamoff>(offset),
                std::ios::beg);

            if (!output)
            {
                errorOut = "could not seek archive work file";
                return false;
            }

            std::vector<char> buffer(65536);

            while (input)
            {
                input.read(buffer.data(),
                    static_cast<std::streamsize>(buffer.size()));
                const std::streamsize count = input.gcount();

                if (count <= 0)
                    break;

                output.write(buffer.data(), count);
            }

            if (!output)
            {
                errorOut = "could not write archive work file";
                return false;
            }

            return true;
        }

        bool extendFile(
            const std::string& path,
            uint64_t size,
            std::string& errorOut)
        {
            if (size == 0)
                return true;

            if (fileSize(path) >= static_cast<long long>(size))
                return true;

            std::fstream file(
                path.c_str(),
                std::ios::in | std::ios::out | std::ios::binary);

            if (!file)
            {
                std::ofstream create(
                    path.c_str(),
                    std::ios::binary | std::ios::trunc);
                create.close();
                file.open(
                    path.c_str(),
                    std::ios::in | std::ios::out | std::ios::binary);
            }

            if (!file)
            {
                errorOut = "could not open archive for extension";
                return false;
            }

            file.seekp(static_cast<std::streamoff>(size - 1),
                std::ios::beg);

            if (!file)
            {
                errorOut = "could not extend archive";
                return false;
            }

            const char zero = 0;
            file.write(&zero, 1);

            if (!file)
            {
                errorOut = "could not extend archive";
                return false;
            }

            return true;
        }

        ManifestAttempt makeAttempt(
            const ArchiveFragmentPlan& fragment,
            const std::string& url,
            long status,
            const std::string& contentRange,
            uint64_t bytesReceived,
            const std::string& verification,
            const std::string& error)
        {
            ManifestAttempt attempt;
            attempt.url = url;
            attempt.status = status;
            attempt.contentRange = contentRange;
            attempt.bytesReceived = bytesReceived;
            attempt.bytesRequested = fragment.size;
            attempt.fragmentKey = fragment.fragmentKey;
            attempt.archiveOffset = fragment.offset;
            attempt.fragmentSize = fragment.size;
            attempt.sourceIndex = fragment.sourceIndex;
            attempt.verification = verification;
            attempt.error = error;
            return attempt;
        }

        bool allFragmentsPresent(
            const std::string& path,
            const std::vector<ArchiveFragmentPlan>& plan,
            std::vector<ManifestAttempt>& attemptsOut)
        {
            if (!pathExists(path))
                return false;

            for (size_t i = 0; i < plan.size(); ++i)
            {
                std::string error;

                if (!fragmentPresent(path, plan[i], error))
                    return false;

                attemptsOut.push_back(makeAttempt(
                    plan[i], std::string(), 0, std::string(),
                    plan[i].size, "existing-fragment", std::string()));
            }

            return true;
        }
    }

    bool buildArchiveFragmentPlan(
        const ArchiveIndexInfo& index,
        const std::string& archiveHash,
        const std::string& archiveClass,
        const std::string& destinationPath,
        std::vector<ArchiveFragmentPlan>& planOut,
        std::string& errorOut)
    {
        planOut.clear();
        errorOut.clear();

        if (index.footer.offsetBytes == 0)
        {
            errorOut =
                "archive index has no offset table; fragment "
                "acquisition is not supported for this index";
            return false;
        }

        std::set<std::string> seen;

        for (size_t i = 0; i < index.entries.size(); ++i)
        {
            const ArchiveIndexEntry& entry = index.entries[i];

            if (entry.encodedSize == 0)
                continue;

            const std::string fragmentKey = toHexLower(
                entry.key.data(), entry.key.size());
            std::ostringstream identity;
            identity << fragmentKey << ':' << entry.archiveOffset
                << ':' << entry.encodedSize;

            if (seen.find(identity.str()) != seen.end())
                continue;

            seen.insert(identity.str());

            ArchiveFragmentPlan fragment;
            fragment.archiveClass = archiveClass;
            fragment.archiveHash = archiveHash;
            fragment.fragmentKey = fragmentKey;
            fragment.offset = entry.archiveOffset;
            fragment.size = entry.encodedSize;
            fragment.destinationPath = destinationPath;
            fragment.sourceIndex = archiveHash;

            std::ostringstream range;
            range << "bytes " << fragment.offset << '-'
                << (fragment.offset + fragment.size - 1);
            fragment.requiredRange = range.str();
            planOut.push_back(fragment);
        }

        std::sort(
            planOut.begin(), planOut.end(),
            [](const ArchiveFragmentPlan& left,
               const ArchiveFragmentPlan& right)
            {
                if (left.offset != right.offset)
                    return left.offset < right.offset;

                return left.fragmentKey < right.fragmentKey;
            });

        if (planOut.empty())
        {
            errorOut = "archive index produced no transferable fragments";
            return false;
        }

        return true;
    }

    bool parseContentRange(
        const std::string& value,
        uint64_t& startOut,
        uint64_t& endOut,
        uint64_t& totalOut)
    {
        startOut = 0;
        endOut = 0;
        totalOut = 0;

        const std::string prefix = "bytes ";
        if (value.compare(0, prefix.size(), prefix) != 0)
            return false;

        const size_t dash = value.find('-', prefix.size());
        size_t searchFrom = prefix.size();

        if (dash != std::string::npos)
            searchFrom = dash + 1;

        const size_t slash = value.find('/', searchFrom);

        if (dash == std::string::npos || slash == std::string::npos)
            return false;

        const std::string startText =
            value.substr(prefix.size(), dash - prefix.size());
        const std::string endText =
            value.substr(dash + 1, slash - dash - 1);
        const std::string totalText = value.substr(slash + 1);

        if (startText.empty() || endText.empty() || totalText.empty())
            return false;

        char* endPointer = nullptr;
        const unsigned long long start =
            strtoull(startText.c_str(), &endPointer, 10);

        if (endPointer == nullptr || *endPointer != '\0')
            return false;

        const unsigned long long end =
            strtoull(endText.c_str(), &endPointer, 10);

        if (endPointer == nullptr || *endPointer != '\0')
            return false;

        const unsigned long long total =
            strtoull(totalText.c_str(), &endPointer, 10);

        if (endPointer == nullptr || *endPointer != '\0')
            return false;

        if (end < start || total <= end)
            return false;

        startOut = start;
        endOut = end;
        totalOut = total;
        return true;
    }

    bool acquireArchivePayload(
        const std::vector<ArchiveFragmentPlan>& plan,
        const std::vector<std::string>& archiveUrls,
        const std::string& archivePath,
        const std::string& relativePath,
        size_t maxFragments,
        size_t jobs,
        const HttpRequestOptions& httpOptions,
        bool verbose,
        ProgressReporter* progress,
        std::ostream& log,
        std::vector<ManifestAttempt>& attemptsOut,
        bool& completeOut,
        bool& skippedExistingOut,
        std::string& errorOut)
    {
        completeOut = false;
        skippedExistingOut = false;
        (void)relativePath;
        errorOut.clear();
        attemptsOut.clear();

        if (plan.empty())
        {
            errorOut = "empty archive fragment plan";
            return false;
        }

        size_t fragmentLimit = plan.size();

        if (maxFragments > 0 && maxFragments < fragmentLimit)
            fragmentLimit = maxFragments;

        std::vector<ArchiveFragmentPlan> selected(
            plan.begin(), plan.begin() +
                static_cast<std::ptrdiff_t>(fragmentLimit));

        std::vector<ArchiveFragmentPlan> allPlan = plan;

        if (allFragmentsPresent(
                archivePath, allPlan, attemptsOut))
        {
            completeOut = true;
            skippedExistingOut = true;
            return true;
        }

        const std::string workPath = archivePath + ".part";
        std::string directoryError;

        if (!makeParentDirectories(workPath, directoryError))
        {
            errorOut = directoryError;
            return false;
        }

        uint64_t selectedBytes = 0;

        for (size_t i = 0; i < selected.size(); ++i)
            selectedBytes += selected[i].size;

        if (progress != nullptr)
        {
            progress->addExpected(
                selectedBytes, static_cast<uint64_t>(selected.size()));
        }

        std::vector<std::vector<ManifestAttempt> > perFragment(
            selected.size());
        std::vector<char> fragmentFailed(selected.size(), 0);
        std::vector<std::string> fragmentFailure(selected.size());
        std::mutex writeMutex;
        std::mutex logMutex;

        std::atomic<size_t> cursor(0);
        std::atomic<bool> stopWork(false);

        struct FragmentOutcome
        {
            bool complete;
            std::string error;
            std::vector<ManifestAttempt> attempts;

            FragmentOutcome()
                : complete(false)
            {
            }
        };

        // Processes one fragment. Only per-fragment state is written, so
        // workers never share a container. The work-file copy is
        // serialized because a single payload file is extended in place.
        auto processFragment = [&](size_t index, FragmentOutcome& outcome)
        {
            const ArchiveFragmentPlan& fragment = selected[index];
            std::string fragmentError;

            if (fragmentPresent(workPath, fragment, fragmentError))
            {
                outcome.attempts.push_back(makeAttempt(
                    fragment, std::string(), 0, std::string(),
                    fragment.size, "existing-fragment", std::string()));
                outcome.complete = true;
                return;
            }

            if (pathExists(workPath))
            {
                outcome.attempts.push_back(makeAttempt(
                    fragment, std::string(), 0, std::string(), 0,
                    "existing-fragment-rejected", fragmentError));
            }

            const std::string tempPath =
                workPath + ".frag-" + fragment.fragmentKey + "-" +
                std::to_string(fragment.offset);
            removeFileIfExists(tempPath, fragmentError);

            std::string lastError;

            for (size_t u = 0;
                u < archiveUrls.size() && !outcome.complete; ++u)
            {
                for (int retry = 0; retry < 2 && !outcome.complete;
                    ++retry)
                {
                    std::ofstream tempStream(
                        tempPath.c_str(), std::ios::binary);

                    if (!tempStream)
                    {
                        lastError = "could not create fragment temp file";
                        break;
                    }

                    FragmentSink sink;
                    sink.stream = &tempStream;
                    sink.written = 0;

                    HttpRequestOptions rangeOptions = httpOptions;
                    rangeOptions.hasRange = true;
                    rangeOptions.rangeStart = fragment.offset;
                    rangeOptions.rangeEnd =
                        fragment.offset + fragment.size - 1;

                    HttpResult result;
                    std::string httpError;
                    const bool ok = httpGet(
                        archiveUrls[u], rangeOptions, result,
                        fragmentSink, &sink, httpError);

                    tempStream.flush();
                    tempStream.close();

                    std::string verification = "archive-fragments";
                    std::string attemptError = httpError;

                    if (ok)
                    {
                        if (result.status == 200)
                        {
                            verification = "rejected";
                            attemptError =
                                "server returned HTTP 200 for a range "
                                "request; full-object response rejected";
                        }
                        else if (result.status != 206)
                        {
                            verification = "rejected";
                            attemptError =
                                "range request did not return HTTP 206";
                        }
                        else
                        {
                            uint64_t rangeStart = 0;
                            uint64_t rangeEnd = 0;
                            uint64_t rangeTotal = 0;

                            if (!parseContentRange(
                                    result.contentRange, rangeStart,
                                    rangeEnd, rangeTotal))
                            {
                                verification = "rejected";
                                attemptError =
                                    "invalid or missing Content-Range";
                            }
                            else if (rangeStart != fragment.offset ||
                                rangeEnd !=
                                    fragment.offset + fragment.size - 1)
                            {
                                verification = "rejected";
                                attemptError =
                                    "Content-Range does not match the "
                                    "requested range";
                            }
                            else if (sink.written != fragment.size)
                            {
                                verification = "rejected";
                                attemptError =
                                    "returned byte count does not match "
                                    "the requested range";
                            }
                            else if (!fragmentContentMatches(
                                         tempPath, fragment, 0,
                                         fragmentError))
                            {
                                verification = "checksum-error";
                                attemptError = fragmentError;
                            }
                            else
                            {
                                std::lock_guard<std::mutex> lock(
                                    writeMutex);

                                if (!copyFileRange(
                                        tempPath, workPath,
                                        fragment.offset, fragmentError))
                                {
                                    verification = "failed";
                                    attemptError = fragmentError;
                                }
                                else
                                {
                                    outcome.complete = true;
                                    attemptError.clear();
                                }
                            }
                        }
                    }

                    outcome.attempts.push_back(makeAttempt(
                        fragment, archiveUrls[u], result.status,
                        result.contentRange, sink.written,
                        verification, attemptError));

                    removeFileIfExists(tempPath, fragmentError);

                    if (outcome.complete)
                        break;

                    lastError = attemptError;

                    if (result.status >= 400 &&
                        result.status < 500)
                        break;
                }
            }

            if (!outcome.complete)
                outcome.error = lastError;
        };

        // Classify the outcome for the TUI: a recovered retry and a 404 are
        // different operational facts and must not be reported as one count.
        auto recordOutcome = [&](const FragmentOutcome& outcome,
                                 const std::string& key)
        {
            if (progress == nullptr)
                return;

            if (outcome.complete)
            {
                if (outcome.attempts.size() > 1)
                {
                    progress->addError(
                        ProgressReporter::ErrorClass::Retried,
                        "fragment " + key + " recovered after " +
                        std::to_string(outcome.attempts.size()) +
                        " attempts");
                }

                return;
            }

            int lastStatus = 0;

            if (!outcome.attempts.empty())
                lastStatus = outcome.attempts.back().status;

            if (lastStatus == 404)
            {
                progress->addError(
                    ProgressReporter::ErrorClass::NotFound,
                    "fragment " + key + " is not on this CDN (HTTP 404)");
                return;
            }

            progress->addError(
                ProgressReporter::ErrorClass::Retried,
                "fragment " + key + " failed after " +
                std::to_string(outcome.attempts.size()) +
                " attempts: " + outcome.error);
        };

        size_t workerCount = jobs;

        if (workerCount > selected.size())
            workerCount = selected.size();

        if (workerCount <= 1)
        {
            for (size_t i = 0; i < selected.size(); ++i)
            {
                FragmentOutcome outcome;
                processFragment(i, outcome);

                perFragment[i] = outcome.attempts;
                fragmentFailed[i] = outcome.complete ? 0 : 1;
                fragmentFailure[i] = outcome.error;

                recordOutcome(outcome, selected[i].fragmentKey);

                if (outcome.complete)
                {
                    if (progress != nullptr)
                    {
                        progress->addBytes(selected[i].size);
                        progress->addUnit();
                    }

                    continue;
                }

                if (progress != nullptr)
                    progress->addFailure();

                if (verbose)
                {
                    log << "  fragment " << selected[i].fragmentKey
                        << " at offset " << selected[i].offset
                        << " failed: " << outcome.error << "\n";
                }

                break;
            }
        }
        else
        {
            std::vector<std::thread> workers;

            for (size_t w = 0; w < workerCount; ++w)
            {
                workers.push_back(std::thread([&]()
                {
                    for (;;)
                    {
                        const size_t index = cursor.fetch_add(1);

                        if (index >= selected.size() || stopWork.load())
                            break;

                        FragmentOutcome outcome;
                        processFragment(index, outcome);

                        perFragment[index] = outcome.attempts;
                        fragmentFailed[index] =
                            outcome.complete ? 0 : 1;
                        fragmentFailure[index] = outcome.error;

                        recordOutcome(outcome, selected[index].fragmentKey);

                        if (outcome.complete)
                        {
                            if (progress != nullptr)
                            {
                                progress->addBytes(selected[index].size);
                                progress->addUnit();
                            }

                            continue;
                        }

                        if (progress != nullptr)
                            progress->addFailure();

                        {
                            std::lock_guard<std::mutex> lock(logMutex);

                            if (verbose)
                            {
                                log << "  fragment "
                                    << selected[index].fragmentKey
                                    << " at offset "
                                    << selected[index].offset
                                    << " failed: " << outcome.error
                                    << "\n";
                            }
                        }

                        stopWork = true;
                    }
                }));
            }

            for (size_t w = 0; w < workers.size(); ++w)
                workers[w].join();
        }

        bool allSelectedComplete = true;
        errorOut.clear();

        for (size_t i = 0; i < perFragment.size(); ++i)
        {
            attemptsOut.insert(
                attemptsOut.end(),
                perFragment[i].begin(), perFragment[i].end());

            if (fragmentFailed[i] != 0 && allSelectedComplete)
            {
                allSelectedComplete = false;
                errorOut = fragmentFailure[i];
            }
        }

        if (!allSelectedComplete)
        {
            completeOut = false;
            return false;
        }

        uint64_t extent = 0;

        for (size_t i = 0; i < selected.size(); ++i)
        {
            const uint64_t end =
                selected[i].offset + selected[i].size;

            if (end > extent)
                extent = end;
        }

        if (!extendFile(workPath, extent, errorOut))
            return false;

        if (fragmentLimit < plan.size())
        {
            completeOut = false;
            errorOut = "fragment limit reached; archive remains partial";
            return true;
        }

        if (!renameReplace(workPath, archivePath, errorOut))
            return false;

        completeOut = true;
        return true;
    }
}
