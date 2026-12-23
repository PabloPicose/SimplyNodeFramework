#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

namespace snf::profiler::detail {

/// Where and how much to record. A limit of 0 is disabled.
struct RecordOptions {
    std::filesystem::path path;  ///< Empty: do not record.
    uint64_t maxFileBytes = 0;
    std::chrono::seconds maxAge{0};
    uint64_t maxTotalBytes = 0;

    bool limited() const { return maxFileBytes != 0 || maxAge.count() > 0 || maxTotalBytes != 0; }
};

/**
 * @brief Writes the trace, one JSON object per line.
 *
 * Without limits everything goes to `path`, which is replaced. With any limit the
 * trace is split into blocks named after the time they start,
 * `trace-20261223T221500123Z-1.json`, and the oldest ones are deleted, also those
 * of earlier runs. Every block starts with the prologue and ends at the end of a
 * line, so each one can be read on its own.
 */
class TraceRecorder
{
public:
    /// @p prologue returns the lines (each with its '\n') that every file starts with.
    TraceRecorder(RecordOptions options, std::function<std::string()> prologue);

    bool isOpen() const { return m_file.is_open(); }

    /// Writes one line; @p line has no '\n'.
    void write(const std::string& line);

    /// Hands what was written to the system, so that a crash does not lose it,
    /// and applies the age limit.
    void flush();

private:
    using Clock = std::chrono::system_clock;

    void openFile();
    void prune();
    void checkErrors();

    RecordOptions m_options;
    std::function<std::string()> m_prologue;
    std::ofstream m_file;
    std::filesystem::path m_currentPath;
    uint64_t m_bytes = 0;
    bool m_hasEvents = false;  ///< Something was written after the prologue.
    unsigned m_index = 0;
    Clock::time_point m_blockStart;
    Clock::time_point m_nextPrune;
};

}  // namespace snf::profiler::detail
