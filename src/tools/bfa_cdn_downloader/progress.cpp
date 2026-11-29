#include "progress.hpp"

#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <sstream>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace bfa_cdn_downloader
{
    namespace
    {
        double secondsNow()
        {
            const std::chrono::steady_clock::time_point now =
                std::chrono::steady_clock::now();
            static const std::chrono::steady_clock::time_point origin =
                now;
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                now - origin).count() / 1000.0;
        }

        // Tracks whether the TUI currently has the cursor hidden, so the
        // restore path only writes to the terminal when it actually changed
        // something.
        std::atomic<bool> cursorHidden(false);

        void writeCursorVisible()
        {
#if defined(_WIN32)
            const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
            CONSOLE_CURSOR_INFO info;

            if (GetConsoleCursorInfo(handle, &info))
            {
                info.bVisible = TRUE;
                SetConsoleCursorInfo(handle, &info);
            }
#else
            static const char show[] = "\x1b[?25h";
            const ssize_t written =
                ::write(STDOUT_FILENO, show, sizeof(show) - 1);
            (void)written;
#endif
        }

        void onTerminationSignal(int signalNumber)
        {
            if (cursorHidden.load())
                writeCursorVisible();

            std::signal(signalNumber, SIG_DFL);
            std::raise(signalNumber);
        }

        bool streamIsTerminal(std::ostream& out)
        {
            if (&out != &std::cout)
                return false;

#if defined(_WIN32)
            return _isatty(_fileno(stdout)) != 0;
#else
            return isatty(STDOUT_FILENO) != 0;
#endif
        }
    }

    std::string formatBytes(uint64_t bytes)
    {
        static const char* units[] =
            { "B", "KB", "MB", "GB", "TB" };

        double value = static_cast<double>(bytes);
        size_t unit = 0;

        while (value >= 1000.0 && unit + 1 < 5)
        {
            value /= 1000.0;
            ++unit;
        }

        char buffer[64];

        if (unit == 0)
            std::snprintf(buffer, sizeof(buffer), "%llu B",
                static_cast<unsigned long long>(bytes));
        else
            std::snprintf(buffer, sizeof(buffer), "%.1f %s", value,
                units[unit]);

        return std::string(buffer);
    }

    std::string formatDuration(double seconds)
    {
        if (seconds < 0.0 || seconds > 359999.0)
            return "--:--";

        const long long total =
            static_cast<long long>(seconds + 0.5);
        const long long hours = total / 3600;
        const long long minutes = (total % 3600) / 60;
        const long long secs = total % 60;

        char buffer[32];

        if (hours > 0)
            std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld:%02lld",
                hours, minutes, secs);
        else
            std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld",
                minutes, secs);

        return std::string(buffer);
    }

    const double RateEstimator::kWindowSeconds = 30.0;
    const double RateEstimator::kTimeConstantSeconds = 15.0;
    const double RateEstimator::kMinHistorySeconds = 10.0;
    const double RateEstimator::kProvisionalSeconds = 20.0;

    RateEstimator::RateEstimator()
        : firstTime_(0.0),
          lastTime_(0.0),
          rate_(0.0),
          windowRate_(0.0),
          started_(false)
    {
    }

    void RateEstimator::update(double now, uint64_t bytes)
    {
        if (!started_)
        {
            started_ = true;
            firstTime_ = now;
            lastTime_ = now;
            samples_.push_back(Sample(now, bytes));
            return;
        }

        if (now < lastTime_)
            now = lastTime_;

        const double delta = now - lastTime_;

        if (delta <= 0.0)
            return;

        if (!samples_.empty() && bytes < samples_.back().bytes)
            bytes = samples_.back().bytes;

        samples_.push_back(Sample(now, bytes));

        while (samples_.size() > 2 &&
               samples_[1].time <= now - kWindowSeconds)
        {
            samples_.pop_front();
        }

        const Sample& first = samples_.front();
        const double span = now - first.time;
        const uint64_t moved = bytes - first.bytes;

        windowRate_ = span > 0.0
            ? static_cast<double>(moved) / span
            : 0.0;

        if (rate_ <= 0.0)
        {
            rate_ = windowRate_;
        }
        else
        {
            const double alpha =
                1.0 - std::exp(-delta / kTimeConstantSeconds);
            rate_ += (windowRate_ - rate_) * alpha;
        }

        lastTime_ = now;
    }

    double RateEstimator::rate() const
    {
        return rate_;
    }

    double RateEstimator::windowRate() const
    {
        return windowRate_;
    }

    RateEstimator::State RateEstimator::state(double now) const
    {
        if (!started_)
            return State::Idle;

        const double elapsed = now - firstTime_;

        if (elapsed < kMinHistorySeconds)
            return State::Estimating;

        if (elapsed < kProvisionalSeconds)
            return State::Provisional;

        return State::Stable;
    }

    double RateEstimator::etaSeconds(uint64_t remaining, double now) const
    {
        if (remaining == 0)
            return 0.0;

        if (state(now) == State::Estimating || rate_ <= 1.0)
            return -1.0;

        return static_cast<double>(remaining) / rate_;
    }

    void restoreTerminalState()
    {
        if (cursorHidden.exchange(false))
            writeCursorVisible();
    }

    void installTerminalRestoreHandlers()
    {
        std::signal(SIGINT, onTerminationSignal);
        std::signal(SIGTERM, onTerminationSignal);

#if defined(SIGHUP)
        std::signal(SIGHUP, onTerminationSignal);
#endif

#if defined(SIGQUIT)
        std::signal(SIGQUIT, onTerminationSignal);
#endif
    }

    ProgressReporter::ProgressReporter(
OutputMode mode, std::ostream& out)
        : mode_(mode),
          out_(out),
          bytes_(0),
          expectedBytes_(0),
          unitsDone_(0),
          unitsExpected_(0),
          failures_(0),
          notFound_(0),
          retried_(0),
          running_(false),
          elapsed_(0.0)
    {
    }

    ProgressReporter::~ProgressReporter()
    {
        stop();
    }

    bool ProgressReporter::usingTerminal() const
    {
        return streamIsTerminal(out_);
    }

    void ProgressReporter::start()
    {
        if (mode_ != OutputMode::Tui || running_.exchange(true))
            return;

        if (usingTerminal())
        {
            std::lock_guard<std::mutex> lock(textMutex_);
            out_ << "\x1b[?25l\x1b[2J" << std::flush;
            cursorHidden.store(true);
        }

        renderer_ = std::thread(&ProgressReporter::renderLoop, this);
    }

    void ProgressReporter::stop()
    {
        if (!running_.exchange(false))
            return;

        if (renderer_.joinable())
            renderer_.join();

        if (mode_ == OutputMode::Tui)
        {
            renderFrame(true);

            std::lock_guard<std::mutex> lock(textMutex_);

            if (usingTerminal())
            {
                out_ << "\x1b[?25h" << std::flush;
                cursorHidden.store(false);
            }

            out_ << summaryLine(elapsed_) << std::endl;
        }
    }

    void ProgressReporter::setPhase(const std::string& phase)
    {
        std::lock_guard<std::mutex> lock(textMutex_);
        phase_ = phase;
    }

    void ProgressReporter::setArchive(
        size_t index,
        size_t total,
        const std::string& name)
    {
        std::lock_guard<std::mutex> lock(textMutex_);
        std::ostringstream text;
        text << index << " / " << total;

        if (!name.empty())
        {
            std::string shortName = name;

            if (shortName.size() > 16)
                shortName = shortName.substr(0, 16);

            text << "  " << shortName;
        }

        archiveLabel_ = text.str();
    }

    void ProgressReporter::addExpected(uint64_t bytes, uint64_t units)
    {
        expectedBytes_ += bytes;
        unitsExpected_ += units;
    }

    void ProgressReporter::addBytes(uint64_t bytes)
    {
        bytes_ += bytes;
    }

    void ProgressReporter::dropBytes(uint64_t bytes)
    {
        const uint64_t current = bytes_.load();
        bytes_ = current > bytes ? current - bytes : 0;
    }

    void ProgressReporter::addUnit()
    {
        ++unitsDone_;
    }

    void ProgressReporter::addError(
        ErrorClass errorClass,
        const std::string& detail)
    {
        if (errorClass == ErrorClass::NotFound)
            ++notFound_;
        else
            ++retried_;

        std::lock_guard<std::mutex> lock(errorMutex_);
        lastErrorText_ = detail;
    }

    uint64_t ProgressReporter::notFoundCount() const
    {
        return notFound_.load();
    }

    uint64_t ProgressReporter::retriedCount() const
    {
        return retried_.load();
    }

    std::string ProgressReporter::lastErrorText() const
    {
        std::lock_guard<std::mutex> lock(errorMutex_);
        return lastErrorText_;
    }

    void ProgressReporter::addFailure()
    {
        ++failures_;
    }

    void ProgressReporter::logLine(const std::string& line)
    {
        if (mode_ != OutputMode::Plain)
            return;

        std::lock_guard<std::mutex> lock(textMutex_);
        out_ << line << '\n';
    }

    void ProgressReporter::renderLoop()
    {
        double nextReport = 0.0;

        while (running_.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));

            if (!running_.load())
                break;

            elapsed_ = secondsNow();

            if (!usingTerminal())
            {
                if (elapsed_ < nextReport)
                    continue;

                nextReport = elapsed_ + 10.0;
            }

            renderFrame(false);
        }
    }

    void ProgressReporter::renderFrame(bool finalFrame)
    {
        if (mode_ != OutputMode::Tui)
            return;

        const uint64_t bytes = bytes_.load();
        const uint64_t expected = expectedBytes_.load();
        const uint64_t unitsDone = unitsDone_.load();
        const uint64_t unitsExpected = unitsExpected_.load();
        const uint64_t failures = failures_.load();

        estimator_.update(elapsed_, bytes);

        const uint64_t planned = expected > bytes ? expected : bytes;
        const uint64_t remaining = planned - bytes;
        const double eta = estimator_.etaSeconds(remaining, elapsed_);
        const RateEstimator::State state =
            estimator_.state(elapsed_);

        std::string phase;
        std::string archive;

        {
            std::lock_guard<std::mutex> lock(textMutex_);
            phase = phase_;
            archive = archiveLabel_;
        }

        std::ostringstream frame;

        if (usingTerminal())
            frame << "\x1b[H\x1b[J";
        else if (!finalFrame)
            frame << "";

        if (mode_ == OutputMode::Tui)
        {
            frame << "BFA CDN downloader";
            if (!phase.empty())
                frame << " - " << phase;
            frame << "\n";
            frame << "Archives:    " << (archive.empty() ? "-" : archive)
                  << "\n";
            frame << "Transfers:   " << unitsDone << " / "
                  << unitsExpected << "\n";
            frame << "Downloaded:  " << formatBytes(bytes) << " / "
                  << formatBytes(planned);

            if (planned > 0)
            {
                const double percent =
                    static_cast<double>(bytes) * 100.0 /
                    static_cast<double>(planned);
                char percentText[32];
                std::snprintf(percentText, sizeof(percentText),
                    "  (%.0f%%)", percent);
                frame << percentText;
            }

            frame << "\n";
            frame << "Rate:        " << formatBytes(
                static_cast<uint64_t>(estimator_.rate())) << "/s";

            if (state == RateEstimator::State::Estimating)
                frame << "  (estimating)";
            else if (state == RateEstimator::State::Provisional)
                frame << "  (provisional)";

            frame << "\n";
            frame << "Elapsed:     " << formatDuration(elapsed_) << "\n";

            if (remaining == 0)
                frame << "ETA:         complete\n";
            else if (eta < 0.0)
                frame << "ETA:         estimating...\n";
            else
                frame << "ETA:         " << formatDuration(eta) << "\n";
            frame << "Failures:    " << failures << "\n";
            frame << "Errors:      404: " << notFound_.load()
                  << "   retried: " << retried_.load() << "\n";

            const std::string lastError = lastErrorText();

            if (!lastError.empty())
            {
                std::string shortened = lastError;

                if (shortened.size() > 58)
                {
                    shortened.erase(58);
                    shortened += "...";
                }

                frame << "Last error:  " << shortened << "\n";
            }
        }

        std::lock_guard<std::mutex> lock(textMutex_);
        out_ << frame.str() << std::flush;
    }

    std::string ProgressReporter::summaryLine(double elapsedSeconds) const
    {
        std::ostringstream line;
        line << "Summary: " << formatBytes(bytes_.load()) << " satisfied, "
             << unitsDone_.load() << " / " << unitsExpected_.load()
             << " units, " << failures_.load() << " failures";

        if (notFound_.load() != 0)
            line << ", " << notFound_.load() << " purged (404)";

        if (retried_.load() != 0)
            line << ", " << retried_.load() << " retried";

        line << " in " << formatDuration(elapsedSeconds);

        return line.str();
    }
}
