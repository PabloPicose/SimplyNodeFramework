#pragma once

/**
 * @file RotatingFileLogSink.h
 * @brief Log sink that writes to a file, with rotation and retention.
 * @ingroup SNFCore_Logging
 */

#include <SNFCore/LogSink.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>

namespace snf {

/**
 * @class RotatingFileLogSink
 * @ingroup SNFCore_Logging
 * @brief Writes log messages to `<directory>/<baseName>.log`.
 *
 * When the active file reaches `Options::maxLines` it is renamed to
 * `<baseName>_YYYYMMDD_HHMMSS.log` (UTC), with a `_NN` suffix if that name
 * exists. An active file left by a previous run is rotated at start; an empty
 * one is reused.
 *
 * Retention is applied at start and after each rotation. It deletes rotated
 * files of this base name only, oldest first (by last write time), and never
 * the active file.
 *
 * Errors do not throw: they are printed once to stderr and returned by
 * `errorString()`. Opening the file is retried on the next message.
 *
 * Only one sink, in one process, should write a given directory and base name.
 *
 * @code
 * snf::RotatingFileLogSink::Options options;
 * options.directory = "/var/log/myservice";
 * options.baseName = "myservice";
 * options.maxLines = 100000;
 * options.maxAgeDays = 30;
 * app.logger().addSink(std::make_shared<snf::RotatingFileLogSink>(options));
 * @endcode
 */
class RotatingFileLogSink : public LogSink
{
public:
    /** @brief Builds the text of a message, without the final newline. */
    using Formatter = std::function<std::string(const LogMessage&)>;

    /**
     * @struct Options
     * @brief Settings of the sink. A limit set to 0 is disabled.
     */
    struct Options {
        std::filesystem::path directory;  ///< Created if missing.
        std::string baseName;
        std::size_t maxLines = 0;          ///< Lines per file.
        std::uint32_t maxAgeDays = 0;      ///< Age of a rotated file.
        std::uint64_t maxTotalSizeMB = 0;  ///< Size of all the log files, in MiB.
        double maxDiskPercent = 0.0;       ///< Share of the disk capacity used by all the log files.
        /// Permissions of the log files, applied regardless of the umask. The directory is not changed.
        std::filesystem::perms filePermissions = std::filesystem::perms::owner_read
            | std::filesystem::perms::owner_write | std::filesystem::perms::group_read
            | std::filesystem::perms::others_read;
        /// If empty, `YYYY-MM-DDTHH:MM:SS.mmm [LEVEL] text` (UTC). It must not log through this sink.
        Formatter formatter;
    };

    explicit RotatingFileLogSink(Options options);
    ~RotatingFileLogSink() override;

    RotatingFileLogSink(const RotatingFileLogSink&) = delete;
    RotatingFileLogSink& operator=(const RotatingFileLogSink&) = delete;

    void consume(const LogMessage& message) override;

    /** @brief Path of the active file. Thread-safe. */
    std::filesystem::path activeFilePath() const;

    /** @brief True if the active file is open. Thread-safe. */
    bool isOpen() const;

    /** @brief Last error, empty if there has been none. It is not cleared by a later success. Thread-safe. */
    std::string errorString() const;

private:
    bool openActiveFile();
    void closeActiveFile();
    bool rotate();
    void applyRetention();
    void reportError(const std::string& message);

    const Options m_options;
    mutable std::mutex m_mutex;
    int m_fd = -1;
    std::size_t m_lines = 0;
    bool m_started = false;
    std::string m_errorString;
};

}  // namespace snf
