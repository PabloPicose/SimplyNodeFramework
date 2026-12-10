#include "SNFCore/RotatingFileLogSink.h"

#include <SNFCore/LogLevel.h>
#include <SNFCore/LogMessage.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace snf {

namespace {

constexpr const char* kExtension = ".log";
constexpr std::size_t kStampLength = 15;  // YYYYMMDD_HHMMSS

std::tm utcTime(std::chrono::system_clock::time_point time)
{
    const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
    std::tm result{};
    gmtime_r(&seconds, &result);
    return result;
}

std::string defaultFormat(const LogMessage& message)
{
    const std::tm time = utcTime(message.timestamp);
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(message.timestamp.time_since_epoch()).count() % 1000;

    char date[32] = {};
    std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &time);
    char fraction[16] = {};
    std::snprintf(fraction, sizeof(fraction), ".%03d", static_cast<int>(milliseconds));

    return std::string(date) + fraction + " [" + logLevelToString(message.level) + "] " + message.text;
}

struct RotatedFile {
    fs::path path;
    std::string stamp;
    unsigned long sequence = 0;
    std::uint64_t size = 0;
    fs::file_time_type modified;
};

bool isDigits(const std::string& text)
{
    return ! text.empty() && text.find_first_not_of("0123456789") == std::string::npos;
}

// Accepts <base>_YYYYMMDD_HHMMSS[_NN].log and nothing else.
bool parseRotatedName(const std::string& name, const std::string& base, RotatedFile& file)
{
    const std::string prefix = base + "_";
    const std::size_t extensionLength = std::strlen(kExtension);
    if (name.size() < prefix.size() + kStampLength + extensionLength || name.compare(0, prefix.size(), prefix) != 0
        || name.compare(name.size() - extensionLength, extensionLength, kExtension) != 0) {
        return false;
    }

    const std::string middle = name.substr(prefix.size(), name.size() - prefix.size() - extensionLength);
    if (! isDigits(middle.substr(0, 8)) || middle[8] != '_' || ! isDigits(middle.substr(9, 6))) {
        return false;
    }

    file.stamp = middle.substr(0, kStampLength);
    file.sequence = 0;
    if (middle.size() == kStampLength) {
        return true;
    }

    const std::string suffix = middle.substr(kStampLength);
    if (suffix.size() < 3 || suffix.size() > 10 || suffix[0] != '_' || ! isDigits(suffix.substr(1))) {
        return false;
    }
    file.sequence = std::stoul(suffix.substr(1));
    return true;
}

std::vector<RotatedFile> rotatedFiles(const fs::path& directory, const std::string& base, std::error_code& error)
{
    std::vector<RotatedFile> files;
    for (fs::directory_iterator it(directory, error), end; ! error && it != end; it.increment(error)) {
        RotatedFile file;
        file.path = it->path();
        if (! parseRotatedName(file.path.filename().string(), base, file)) {
            continue;
        }

        std::error_code fileError;
        if (! fs::is_regular_file(fs::symlink_status(file.path, fileError))) {
            continue;
        }
        file.size = fs::file_size(file.path, fileError);
        if (fileError) {
            continue;
        }
        file.modified = fs::last_write_time(file.path, fileError);
        if (fileError) {
            continue;
        }
        files.push_back(std::move(file));
    }
    return files;
}

}  // namespace

RotatingFileLogSink::RotatingFileLogSink(Options options)
    : m_options(std::move(options))
{
    std::lock_guard<std::mutex> lock(m_mutex);
    openActiveFile();
}

RotatingFileLogSink::~RotatingFileLogSink()
{
    closeActiveFile();
}

void RotatingFileLogSink::consume(const LogMessage& message)
{
    std::string record = m_options.formatter ? m_options.formatter(message) : defaultFormat(message);
    record += '\n';

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fd < 0 && ! openActiveFile()) {
        return;
    }

    const char* data = record.data();
    std::size_t remaining = record.size();
    while (remaining > 0) {
        const ssize_t written = ::write(m_fd, data, remaining);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            reportError("Cannot write " + activeFilePath().string() + ": " + std::strerror(errno));
            return;
        }
        data += written;
        remaining -= static_cast<std::size_t>(written);
    }

    m_lines += static_cast<std::size_t>(std::count(record.begin(), record.end(), '\n'));
    if (m_options.maxLines != 0 && m_lines >= m_options.maxLines) {
        closeActiveFile();
        const bool rotated = rotate();
        // If the rename failed this reopens the same file, and rotation is retried on the next message.
        if (rotated) {
            m_lines = 0;
        }
        if (openActiveFile() && rotated) {
            applyRetention();
        }
    }
}

fs::path RotatingFileLogSink::activeFilePath() const
{
    return m_options.directory / (m_options.baseName + kExtension);
}

bool RotatingFileLogSink::isOpen() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fd >= 0;
}

std::string RotatingFileLogSink::errorString() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_errorString;
}

bool RotatingFileLogSink::openActiveFile()
{
    if (m_options.baseName.empty() || m_options.baseName.find('/') != std::string::npos) {
        reportError("Invalid log base name: '" + m_options.baseName + "'");
        return false;
    }

    std::error_code error;
    fs::create_directories(m_options.directory, error);
    if (error) {
        reportError("Cannot create log directory " + m_options.directory.string() + ": " + error.message());
        return false;
    }

    const fs::path path = activeFilePath();
    const bool starting = ! m_started;
    if (starting) {
        const std::uint64_t size = fs::file_size(path, error);
        if (! error && size > 0 && ! rotate()) {
            return false;
        }
    }

    const auto mode = static_cast<mode_t>(m_options.filePermissions & fs::perms::mask);
    m_fd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, mode);
    if (m_fd < 0) {
        reportError("Cannot open " + path.string() + ": " + std::strerror(errno));
        return false;
    }

    // open() applies the umask to the mode.
    if (::fchmod(m_fd, mode) != 0) {
        reportError("Cannot set permissions of " + path.string() + ": " + std::strerror(errno));
    }

    if (starting) {
        m_started = true;
        applyRetention();
    }
    return true;
}

void RotatingFileLogSink::closeActiveFile()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
}

bool RotatingFileLogSink::rotate()
{
    const std::tm time = utcTime(std::chrono::system_clock::now());
    char stamp[32] = {};
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &time);

    std::error_code error;
    const std::vector<RotatedFile> files = rotatedFiles(m_options.directory, m_options.baseName, error);
    if (error) {
        reportError("Cannot list " + m_options.directory.string() + ": " + error.message());
        return false;
    }

    // Continue after the highest suffix, so that a deleted name is not reused out of order.
    bool taken = false;
    unsigned long highest = 0;
    for (const RotatedFile& file : files) {
        if (file.stamp == stamp) {
            taken = true;
            highest = std::max(highest, file.sequence);
        }
    }

    std::string name = m_options.baseName + "_" + stamp;
    if (taken) {
        char suffix[32] = {};
        std::snprintf(suffix, sizeof(suffix), "_%02lu", highest + 1);
        name += suffix;
    }

    fs::rename(activeFilePath(), m_options.directory / (name + kExtension), error);
    if (error) {
        reportError("Cannot rotate " + activeFilePath().string() + ": " + error.message());
        return false;
    }
    return true;
}

void RotatingFileLogSink::applyRetention()
{
    if (m_options.maxAgeDays == 0 && m_options.maxTotalSizeMB == 0 && m_options.maxDiskPercent <= 0.0) {
        return;
    }

    std::error_code error;
    std::vector<RotatedFile> files = rotatedFiles(m_options.directory, m_options.baseName, error);
    if (error) {
        reportError("Cannot list " + m_options.directory.string() + ": " + error.message());
        return;
    }
    std::sort(files.begin(), files.end(), [](const RotatedFile& lhs, const RotatedFile& rhs) {
        return std::tie(lhs.modified, lhs.stamp, lhs.sequence) < std::tie(rhs.modified, rhs.stamp, rhs.sequence);
    });

    std::uint64_t total = fs::file_size(activeFilePath(), error);
    if (error) {
        total = 0;
    }
    for (const RotatedFile& file : files) {
        total += file.size;
    }

    std::uint64_t limit = UINT64_MAX;
    if (m_options.maxTotalSizeMB != 0) {
        limit = m_options.maxTotalSizeMB * 1024 * 1024;
    }
    if (m_options.maxDiskPercent > 0.0) {
        const fs::space_info space = fs::space(m_options.directory, error);
        if (error) {
            reportError("Cannot read the disk size of " + m_options.directory.string() + ": " + error.message());
        } else {
            const double share = static_cast<double>(space.capacity) * m_options.maxDiskPercent / 100.0;
            limit = std::min(limit, static_cast<std::uint64_t>(share));
        }
    }

    const auto now = fs::file_time_type::clock::now();
    const auto maxAge = std::chrono::hours(24) * m_options.maxAgeDays;
    for (const RotatedFile& file : files) {
        const bool tooOld = m_options.maxAgeDays != 0 && now - file.modified > maxAge;
        if (! tooOld && total <= limit) {
            // Sorted oldest first: the remaining files are newer and the size already fits.
            break;
        }

        fs::remove(file.path, error);
        if (error) {
            reportError("Cannot delete " + file.path.string() + ": " + error.message());
            continue;
        }
        total -= file.size;
    }
}

void RotatingFileLogSink::reportError(const std::string& message)
{
    // Printed only when it changes, so that a persistent failure does not flood stderr.
    if (message != m_errorString) {
        m_errorString = message;
        std::fprintf(stderr, "[RotatingFileLogSink] %s\n", message.c_str());
    }
}

}  // namespace snf
