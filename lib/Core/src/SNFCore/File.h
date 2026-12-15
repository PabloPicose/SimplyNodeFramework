#pragma once

/**
 * @file File.h
 * @brief Node-based file access helper.
 * @ingroup SNFCore_IO
 */

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "SNFCore/ByteArray.h"
#include "SNFCore/FileDescriptor.h"
#include "SNFCore/IODevice.h"
#include "SNFCore/Result.h"

namespace snf {

/**
 * @class File
 * @ingroup SNFCore_IO
 * @brief Represents a file associated with a path.
 *
 * On Emscripten builds this class operates on the application's virtual
 * filesystem. It can read files embedded with `--preload-file` or
 * `--embed-file`, and writes only affect virtual filesystem paths.
 */
class File : public IODevice
{
public:
    enum class OpenMode : unsigned
    {
        NotOpen = 0,
        ReadOnly = 1u << 0u,
        WriteOnly = 1u << 1u,
        ReadWrite = (1u << 0u) | (1u << 1u),
        Append = 1u << 2u,
        Truncate = 1u << 3u
    };

    enum class FileError
    {
        NoError,
        InvalidFilePath,
        OpenFailed,
        NotOpen,
        ReadFailed,
        WriteFailed,
        FlushFailed,
        RemoveFailed,
        SizeFailed,
        PositionFailed
    };

    /** @brief Cause of a failed static operation. */
    struct Error {
        FileError code = FileError::NoError;
        std::string message;  ///< Includes the path and, when known, the system error.
    };

    explicit File(Node* parent = nullptr);
    explicit File(std::string filePath, Node* parent = nullptr);
    ~File() override;

    void setFilePath(std::string filePath);
    const std::string& filePath() const noexcept;

    /** @brief Opens the file. Use tryOpen() to learn why it failed. */
    bool open(OpenMode mode);
    Result<void, Error> tryOpen(OpenMode mode);
    void close() override;
    bool isOpen() const noexcept override;

    bool exists() const;
    std::optional<std::uintmax_t> size() const;
    Result<std::uintmax_t, Error> trySize() const;

    /**
     * @brief Writes @p data at the current position.
     * @return The bytes written, or 0 on failure (see errorString()). Emits `bytesWritten`, or `errorOccurred`.
     */
    std::size_t write(ByteArray data) override;
    Result<std::size_t, Error> tryWrite(const ByteArray& data);

    /**
     * @brief Reads the whole file, from its start.
     *
     * Empty on failure as well as for an empty file: use tryReadAll() to tell them apart.
     */
    ByteArray readAll() override;
    Result<ByteArray, Error> tryReadAll();

    /** @brief The size of the file when it is open for reading; 0 for files that report none (/proc). */
    std::size_t bytesAvailable() const override;

    bool flush();
    Result<void, Error> tryFlush();
    bool remove();
    Result<void, Error> tryRemove();

    FileError lastError() const noexcept;
    std::string errorString() const override;

    static bool exists(const std::string& filePath);
    static std::optional<ByteArray> readAll(const std::string& filePath);
    /** @brief Like readAll(), but returns why the file could not be read. */
    static Result<ByteArray, Error> tryReadAll(const std::string& filePath);
    static bool readAll(const std::string& filePath, ByteArray& output);
    /**
     * @brief Replaces the content of @p filePath.
     *
     * The data is written and synced to a temporary file that is then renamed over the target, so a
     * crash leaves the old content or the new one. The permissions are kept and symbolic links are
     * followed; other hard links keep the old content. A file without write permission is not replaced. Devices, pipes
     * and files whose directory does not allow creating the temporary are overwritten in place.
     */
    static bool writeAll(const std::string& filePath, const ByteArray& data);
    static bool remove(const std::string& filePath);

protected:
    void update() override;
    void clearError() const;
    void setError(FileError error, std::string errorString) const;
    /** @brief Records the failure, emits `errorOccurred` and returns it. */
    Error fail(FileError error, std::string message);

private:
    bool canRead() const noexcept;
    bool canWrite() const noexcept;

private:
    std::string m_filePath;
    FileDescriptor m_file;
    OpenMode m_openMode = OpenMode::NotOpen;
    bool m_readable = false;
    bool m_writable = false;
    mutable FileError m_lastError = FileError::NoError;
    mutable std::string m_errorString;
};

constexpr File::OpenMode operator|(File::OpenMode lhs, File::OpenMode rhs) noexcept
{
    return static_cast<File::OpenMode>(static_cast<unsigned>(lhs) | static_cast<unsigned>(rhs));
}

constexpr File::OpenMode operator&(File::OpenMode lhs, File::OpenMode rhs) noexcept
{
    return static_cast<File::OpenMode>(static_cast<unsigned>(lhs) & static_cast<unsigned>(rhs));
}

inline File::OpenMode& operator|=(File::OpenMode& lhs, File::OpenMode rhs) noexcept
{
    lhs = lhs | rhs;
    return lhs;
}

}  // namespace snf
