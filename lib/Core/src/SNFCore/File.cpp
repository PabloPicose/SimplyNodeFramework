#include "SNFCore/File.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <utility>

namespace snf {

namespace {

bool hasMode(File::OpenMode modes, File::OpenMode mode) noexcept
{
    return static_cast<unsigned>(modes & mode) != 0u;
}

std::string systemErrorString(const std::string& prefix, const std::string& filePath)
{
    std::string error = prefix;
    if (! filePath.empty()) {
        error += ": " + filePath;
    }
    if (errno != 0) {
        error += " (";
        error += std::strerror(errno);
        error += ")";
    }
    return error;
}

/** @brief open(2) flags of @p mode, or -1 if it asks for no access. */
int openFlags(File::OpenMode mode, bool& readable, bool& writable)
{
    const bool append = hasMode(mode, File::OpenMode::Append);
    const bool truncate = hasMode(mode, File::OpenMode::Truncate);
    readable = hasMode(mode, File::OpenMode::ReadOnly);
    writable = hasMode(mode, File::OpenMode::WriteOnly) || append || truncate;

    if (! readable && ! writable) {
        return -1;
    }

    const int access = readable ? (writable ? O_RDWR : O_RDONLY) : O_WRONLY;
    if (append) {
        return access | O_CREAT | O_APPEND;
    }

    // Writing without reading replaces the content; ReadWrite needs an existing file.
    if (truncate || ! readable) {
        return access | O_CREAT | O_TRUNC;
    }

    return access;
}

std::optional<std::uintmax_t> sizeForPath(const std::string& filePath)
{
    struct stat status
    {
    };
    if (::stat(filePath.c_str(), &status) != 0) {
        return std::nullopt;
    }

    return static_cast<std::uintmax_t>(status.st_size);
}

/**
 * @brief Reads until end of file: the size that stat() reports is wrong for /proc and /sys.
 *
 * With @p fromStart the whole file is read and the file position does not move.
 */
std::optional<ByteArray> readToEnd(const FileDescriptor& file, bool fromStart)
{
    // A character device may have no end (/dev/zero, a terminal): it has no content to return.
    struct stat status{};
    if (::fstat(file.get(), &status) == 0 && S_ISCHR(status.st_mode)) {
        return ByteArray();
    }

    ByteArray::Storage storage;
    std::byte buffer[16384];
    while (true) {
        ssize_t count = 0;
        if (fromStart) {
            do {
                count = ::pread(file.get(), buffer, sizeof(buffer), static_cast<off_t>(storage.size()));
            } while (count < 0 && errno == EINTR);
        } else {
            count = file.read(buffer, sizeof(buffer));
        }

        if (count < 0) {
            return std::nullopt;
        }
        if (count == 0) {
            return ByteArray(std::move(storage));
        }
        storage.insert(storage.end(), buffer, buffer + count);
    }
}

bool writeData(const FileDescriptor& file, const ByteArray& data)
{
    const std::size_t size = data.remainingSize();
    return size == 0 || file.writeAll(data.remainingData(), size);
}

/** @brief Truncates and rewrites @p path. A crash in the middle leaves it incomplete. */
Result<void, File::Error> writeInPlace(const std::string& path, const ByteArray& data)
{
    using Res = Result<void, File::Error>;
    errno = 0;
    const FileDescriptor file = FileDescriptor::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
    if (! file.isValid()) {
        return Res::err({File::FileError::OpenFailed, systemErrorString("Failed to open file", path)});
    }

    errno = 0;
    if (! writeData(file, data)) {
        return Res::err({File::FileError::WriteFailed, systemErrorString("Failed to write file", path)});
    }
    return Res::ok();
}

/** @brief The file that writing to @p path would modify, following symbolic links. */
std::string resolveLinks(std::string path)
{
    for (int depth = 0; depth < 40; ++depth) {
        std::error_code error;
        const std::filesystem::path target = std::filesystem::read_symlink(path, error);
        if (error) {
            break;
        }
        path = target.is_absolute() ? target.string() : (std::filesystem::path(path).parent_path() / target).string();
    }
    return path;
}

}  // namespace

File::File(Node* parent)
    : IODevice(parent)
{
}

File::File(std::string filePath, Node* parent)
    : IODevice(parent)
    , m_filePath(std::move(filePath))
{
}

File::~File()
{
    close();
}

void File::setFilePath(std::string filePath)
{
    if (isOpen()) {
        close();
    }

    m_filePath = std::move(filePath);
    clearError();
}

const std::string& File::filePath() const noexcept
{
    return m_filePath;
}

Result<void, File::Error> File::open(OpenMode mode)
{
    using Failed = Result<void, Error>;

    if (isOpen()) {
        close();
    }

    if (m_filePath.empty()) {
        return Failed::err(fail(FileError::InvalidFilePath, "File path is empty"));
    }

    bool readable = false;
    bool writable = false;
    const int flags = openFlags(mode, readable, writable);
    if (flags < 0) {
        return Failed::err(fail(FileError::OpenFailed, "Invalid file open mode"));
    }

    errno = 0;
    m_file = FileDescriptor::open(m_filePath.c_str(), flags);
    if (! m_file.isValid()) {
        const std::string message = systemErrorString("Failed to open file", m_filePath);
        m_openMode = OpenMode::NotOpen;
        m_readable = false;
        m_writable = false;
        return Failed::err(fail(FileError::OpenFailed, message));
    }

    m_openMode = mode;
    m_readable = readable;
    m_writable = writable;
    clearError();
    return Failed::ok();
}

void File::close()
{
    m_file.reset();

    m_openMode = OpenMode::NotOpen;
    m_readable = false;
    m_writable = false;
}

bool File::isOpen() const noexcept { return m_file.isValid(); }

bool File::exists() const
{
    return exists(m_filePath);
}

Result<std::uintmax_t, File::Error> File::size() const
{
    using Failed = Result<std::uintmax_t, Error>;

    if (m_filePath.empty()) {
        setError(FileError::InvalidFilePath, "File path is empty");
        return Failed::err(Error{FileError::InvalidFilePath, m_errorString});
    }

    errno = 0;
    auto result = sizeForPath(m_filePath);
    if (! result.has_value()) {
        setError(FileError::SizeFailed, systemErrorString("Failed to read file size", m_filePath));
        return Failed::err(Error{FileError::SizeFailed, m_errorString});
    }

    clearError();
    return Failed::ok(*result);
}

ByteArray File::readAll()
{
    auto result = tryReadAll();
    if (result.isErr()) {
        return ByteArray();
    }

    return std::move(result).value();
}

Result<ByteArray, File::Error> File::tryReadAll()
{
    using Failed = Result<ByteArray, Error>;

    if (! isOpen()) {
        return Failed::err(fail(FileError::NotOpen, "File is not open"));
    }

    if (! canRead()) {
        return Failed::err(fail(FileError::ReadFailed, "File is not open for reading"));
    }

    errno = 0;
    auto result = readToEnd(m_file, true);
    if (! result.has_value()) {
        return Failed::err(fail(FileError::ReadFailed, systemErrorString("Failed to read file", m_filePath)));
    }

    clearError();
    return Failed::ok(std::move(*result));
}

std::size_t File::bytesAvailable() const
{
    if (! isOpen() || ! canRead()) {
        return 0;
    }

    struct stat status{};
    if (::fstat(m_file.get(), &status) != 0 || ! S_ISREG(status.st_mode)) {
        return 0;
    }

    return static_cast<std::size_t>(status.st_size);
}

std::size_t File::write(ByteArray data)
{
    auto result = tryWrite(data);
    if (result.isErr()) {
        return 0;
    }

    return result.value();
}

Result<std::size_t, File::Error> File::tryWrite(const ByteArray& data)
{
    using Failed = Result<std::size_t, Error>;

    if (! isOpen()) {
        return Failed::err(fail(FileError::NotOpen, "File is not open"));
    }

    if (! canWrite()) {
        return Failed::err(fail(FileError::WriteFailed, "File is not open for writing"));
    }

    const std::size_t size = data.remainingSize();
    if (size == 0) {
        clearError();
        return Failed::ok(0);
    }

    errno = 0;
    if (! writeData(m_file, data)) {
        return Failed::err(fail(FileError::WriteFailed, systemErrorString("Failed to write file", m_filePath)));
    }

    clearError();
    bytesWritten.emit(size);
    return Failed::ok(size);
}

Result<void, File::Error> File::flush()
{
    if (! isOpen()) {
        return Result<void, Error>::err(fail(FileError::NotOpen, "File is not open"));
    }

    // Writes are not buffered in the process, so there is nothing left to hand over.
    clearError();
    return Result<void, Error>::ok();
}

Result<void, File::Error> File::remove()
{
    using Failed = Result<void, Error>;

    if (m_filePath.empty()) {
        return Failed::err(fail(FileError::InvalidFilePath, "File path is empty"));
    }

    if (isOpen()) {
        close();
    }

    errno = 0;
    if (std::remove(m_filePath.c_str()) != 0) {
        return Failed::err(fail(FileError::RemoveFailed, systemErrorString("Failed to remove file", m_filePath)));
    }

    clearError();
    return Failed::ok();
}

File::FileError File::lastError() const noexcept
{
    return m_lastError;
}

std::string File::errorString() const
{
    return m_errorString;
}

bool File::exists(const std::string& filePath)
{
    if (filePath.empty()) {
        return false;
    }

    struct stat status
    {
    };
    return ::stat(filePath.c_str(), &status) == 0;
}

Result<ByteArray, File::Error> File::tryReadAll(const std::string& filePath)
{
    using ReadResult = Result<ByteArray, Error>;

    if (filePath.empty()) {
        return ReadResult::err({FileError::InvalidFilePath, "File path is empty"});
    }

    errno = 0;
    const FileDescriptor file = FileDescriptor::open(filePath.c_str(), O_RDONLY);
    if (! file.isValid()) {
        return ReadResult::err({FileError::OpenFailed, systemErrorString("Failed to open file", filePath)});
    }

    errno = 0;
    auto content = readToEnd(file, false);
    if (! content) {
        return ReadResult::err({FileError::ReadFailed, systemErrorString("Failed to read file", filePath)});
    }

    return ReadResult::ok(std::move(*content));
}

Result<void, File::Error> File::writeAll(const std::string& filePath, const ByteArray& data)
{
    using Res = Result<void, Error>;

    if (filePath.empty()) {
        return Res::err({FileError::InvalidFilePath, "File path is empty"});
    }

    const std::string target = resolveLinks(filePath);

    struct stat status{};
    const bool exists = ::stat(target.c_str(), &status) == 0;

    // Renaming over a device or a pipe would replace it with a regular file.
    if (exists && ! S_ISREG(status.st_mode)) {
        return writeInPlace(target, data);
    }

    // The rename only asks for permission on the directory: respect the one of the file.
    if (exists && ::faccessat(AT_FDCWD, target.c_str(), W_OK, AT_EACCESS) != 0) {
        return Res::err({FileError::OpenFailed, systemErrorString("Failed to open file", target)});
    }

    // Not named after the target, which may leave no room for a suffix.
    static std::atomic<unsigned> counter{0};
    const std::filesystem::path parent = std::filesystem::path(target).parent_path();
    const std::string directoryPath = parent.empty() ? "." : parent.string();

    // Private until it gets the permissions of the file it replaces.
    const mode_t mode = exists ? 0600 : 0666;
    std::string temporary;
    FileDescriptor file;
    do {
        temporary =
            directoryPath + "/.snf-tmp-" + std::to_string(::getpid()) + "-" + std::to_string(counter.fetch_add(1));
        file = FileDescriptor::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, mode);
    } while (! file.isValid() && errno == EEXIST);

    if (! file.isValid()) {
        // The directory does not take new files (read-only, /proc, /sys). Other errors, such as a
        // full disk, must not truncate the file.
        const int openError = errno;
        const bool notAllowed = openError == EACCES || openError == EPERM || openError == EROFS || openError == ENOENT;
        if (notAllowed) {
            return writeInPlace(target, data);
        }
        errno = openError;
        return Res::err({FileError::OpenFailed, systemErrorString("Failed to create a temporary file for", target)});
    }

    // Each step keeps its own errno for the message.
    std::string what;
    int failure = 0;
    bool ok = true;
    if (exists) {
        // Best effort: only a privileged process can give the file back to another owner.
        if (::fchown(file.get(), status.st_uid, status.st_gid) != 0) {
            errno = 0;
        }
        if (::fchmod(file.get(), status.st_mode & 07777) != 0) {
            ok = false;
            failure = errno;
            what = "Failed to set the permissions of";
        }
    }

    if (ok && ! writeData(file, data)) {
        ok = false;
        failure = errno;
        what = "Failed to write file";
    }
    if (ok && ::fsync(file.get()) != 0) {
        ok = false;
        failure = errno;
        what = "Failed to sync file";
    }
    file.reset();
    if (ok && std::rename(temporary.c_str(), target.c_str()) != 0) {
        ok = false;
        failure = errno;
        what = "Failed to replace file";
    }
    if (! ok) {
        ::unlink(temporary.c_str());
        errno = failure;
        return Res::err({FileError::WriteFailed, systemErrorString(what, target)});
    }

    // Makes the rename durable. The file is already complete if this fails.
    const FileDescriptor directory = FileDescriptor::open(directoryPath.c_str(), O_RDONLY | O_DIRECTORY);
    if (directory.isValid()) {
        ::fsync(directory.get());
    }
    return Res::ok();
}

Result<void, File::Error> File::remove(const std::string& filePath)
{
    using Res = Result<void, Error>;

    if (filePath.empty()) {
        return Res::err({FileError::InvalidFilePath, "File path is empty"});
    }

    errno = 0;
    if (std::remove(filePath.c_str()) != 0) {
        return Res::err({FileError::RemoveFailed, systemErrorString("Failed to remove file", filePath)});
    }
    return Res::ok();
}

void File::update() {}

File::Error File::fail(FileError error, std::string message)
{
    setError(error, message);
    errorOccurred.emit(message);
    return Error{error, std::move(message)};
}

void File::clearError() const
{
    m_lastError = FileError::NoError;
    m_errorString.clear();
}

void File::setError(FileError error, std::string errorString) const
{
    m_lastError = error;
    m_errorString = std::move(errorString);
}

bool File::canRead() const noexcept
{
    return m_readable;
}

bool File::canWrite() const noexcept
{
    return m_writable;
}

}  // namespace snf
