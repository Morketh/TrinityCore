#pragma once

#include <atomic>
#include <deque>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <ostream>
#include <streambuf>
#include <string>
#include <thread>

namespace bfa_cdn_downloader
{
    enum class OutputMode
    {
        Plain,      // current console output
        Tui,        // live single-screen progress display
        Headless    // no output at all
    };

    // "1.5 MB", "12.0 GB" - decimal units, one fractional digit.
    std::string formatBytes(uint64_t bytes);

    // "00:12:34" / "12:34" style duration.
    std::string formatDuration(double seconds);

    // Discards everything written to it (used to silence the session
    // log in TUI and headless modes without buffering).
    class NullStreamBuffer : public std::streambuf
    {
    protected:
        int overflow(int character) override
        {
            return character;
        }
    };

    // Thread-safe progress collector and renderer.
    //
    // Plain:    no rendering; callers keep their existing output.
    // Tui:      a background thread redraws a status screen about four
    //           times per second (speed, totals, ETA). If stdout is not
    //           a terminal it degrades to a periodic one-line report.
    // Headless: counters only, nothing is ever printed.
    // Smoothed transfer-rate estimator for the TUI.
    //
    // A rolling window (30 s) removes per-sample noise; a time-based EWMA
    // (tau 15 s) follows sustained changes without reacting to a burst.
    // No ETA is offered before kMinHistorySeconds of samples, so the first
    // seconds of a transfer never produce a confident-looking estimate.
    class RateEstimator
    {
    public:
        enum class State
        {
            Idle,
            Estimating,
            Provisional,
            Stable
        };

        static const double kWindowSeconds;
        static const double kTimeConstantSeconds;
        static const double kMinHistorySeconds;
        static const double kProvisionalSeconds;

        RateEstimator();

        void update(double now, uint64_t bytes);

        double rate() const;
        double windowRate() const;
        State state(double now) const;
        double etaSeconds(uint64_t remaining, double now) const;

    private:
        struct Sample
        {
            double time;
            uint64_t bytes;

            Sample(double when, uint64_t count)
                : time(when), bytes(count)
            {
            }
        };

        std::deque<Sample> samples_;
        double firstTime_;
        double lastTime_;
        double rate_;
        double windowRate_;
        bool started_;
    };

    class ProgressReporter
    {
    public:
        ProgressReporter(OutputMode mode, std::ostream& out);
        ~ProgressReporter();

        // Starts/stops the renderer thread. stop() prints the final
        // summary in TUI mode.
        void start();
        void stop();

        void setPhase(const std::string& phase);
        void setArchive(size_t index, size_t total, const std::string& name);

        // Adds work that is not finished yet (bytes and units).
        void addExpected(uint64_t bytes, uint64_t units);

        // Records transferred bytes. addBytes may be called per HTTP
        // chunk; dropBytes removes bytes counted for a failed attempt.
        void addBytes(uint64_t bytes);
        void dropBytes(uint64_t bytes);
        void addUnit();
        void addFailure();

        // Error classes surfaced by the TUI.
        //   NotFound: the CDN answered 404 for an object or fragment
        //             (purged from this CDN).
        //   Retried:  a transfer needed more than one attempt; the detail
        //             carries the last diagnostic seen.
        enum class ErrorClass
        {
            NotFound,
            Retried
        };

        void addError(ErrorClass errorClass, const std::string& detail);

        uint64_t notFoundCount() const;
        uint64_t retriedCount() const;
        std::string lastErrorText() const;

        // Plain-mode diagnostic line. Ignored in headless and TUI mode
        // (the TUI owns the screen; use the counters for detail).
        void logLine(const std::string& line);

        OutputMode mode() const
        {
            return mode_;
        }

        bool interactive() const
        {
            return mode_ == OutputMode::Tui;
        }

        // Final one-line summary (printed by stop() in TUI mode).
        std::string summaryLine(double elapsedSeconds) const;

    private:
        ProgressReporter(const ProgressReporter&);
        ProgressReporter& operator=(const ProgressReporter&);

        void renderLoop();
        void renderFrame(bool finalFrame);
        bool usingTerminal() const;

        OutputMode mode_;
        std::ostream& out_;

        std::atomic<uint64_t> bytes_;
        std::atomic<uint64_t> expectedBytes_;
        std::atomic<uint64_t> unitsDone_;
        std::atomic<uint64_t> unitsExpected_;
        std::atomic<uint64_t> failures_;
        std::atomic<uint64_t> notFound_;
        std::atomic<uint64_t> retried_;

        mutable std::mutex errorMutex_;
        std::string lastErrorText_;

        mutable std::mutex textMutex_;
        std::string phase_;
        std::string archiveLabel_;

        std::atomic<bool> running_;

        // Renderer-only state.
        RateEstimator estimator_;
        double elapsed_;

        std::thread renderer_;
    };

    // Put the terminal back into its normal state (cursor visible). Safe to
    // call more than once and safe from a signal handler.
    void restoreTerminalState();

    // Install handlers for SIGINT, SIGTERM, SIGHUP and SIGQUIT that restore
    // the terminal before the process dies, so an interrupted TUI run never
    // leaves the shell without a cursor.
    void installTerminalRestoreHandlers();
}
