#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/File.h"
#include "SNFCore/IODevice.h"

using namespace snf;

namespace {

class FileFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        for (const auto& path : pathsToDelete) {
            std::error_code errorCode;
            std::filesystem::remove(path, errorCode);
        }
        delete app;
        app = nullptr;
    }

    std::filesystem::path newTempPath()
    {
        const auto uniqueId = std::chrono::steady_clock::now().time_since_epoch().count();
        auto path = std::filesystem::temp_directory_path() /
                    ("snf_file_test_" + std::to_string(uniqueId) + "_" +
                     std::to_string(pathsToDelete.size()) + ".bin");
        pathsToDelete.push_back(path);
        return path;
    }

    Application* app = nullptr;
    std::vector<std::filesystem::path> pathsToDelete;
};

std::vector<std::uint8_t> toUInt8Vector(const ByteArray& bytes)
{
    std::vector<std::uint8_t> result;
    result.reserve(bytes.size());
    for (const std::byte byte : bytes.bytes()) {
        result.push_back(static_cast<std::uint8_t>(byte));
    }
    return result;
}

}  // namespace

TEST_F(FileFixture, CreatesWritesAndReadsFileWithByteArray)
{
    const auto path = newTempPath();
    File file(path.string());

    ASSERT_TRUE(file.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate)) << file.errorString();
    EXPECT_TRUE(file.write(ByteArray(std::string("hello")))) << file.errorString();
    EXPECT_TRUE(file.flush()) << file.errorString();
    file.close();

    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly)) << file.errorString();
    const auto content = file.tryReadAll();

    ASSERT_TRUE(content.isOk()) << file.errorString();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(content.value().data()), content.value().size()), "hello");
}

TEST_F(FileFixture, EmptyFileReadIsDistinctFromError)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray()));

    File file(path.string());
    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly)) << file.errorString();

    const auto content = file.tryReadAll();

    ASSERT_TRUE(content.isOk()) << file.errorString();
    EXPECT_TRUE(content.value().empty());
    EXPECT_EQ(file.lastError(), File::FileError::NoError);
}

TEST_F(FileFixture, ExistsBeforeAndAfterCreate)
{
    const auto path = newTempPath();
    File file(path.string());

    EXPECT_FALSE(file.exists());
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("data"))));
    EXPECT_TRUE(file.exists());
    EXPECT_TRUE(File::exists(path.string()));
}

TEST_F(FileFixture, SizeReportsFileLength)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("abcdef"))));

    File file(path.string());
    const auto size = file.size();

    ASSERT_TRUE(size.isOk()) << file.errorString();
    EXPECT_EQ(size.value(), 6U);
}

TEST_F(FileFixture, AppendAddsBytesAtEnd)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("one"))));

    File file(path.string());
    ASSERT_TRUE(file.open(File::OpenMode::Append)) << file.errorString();
    ASSERT_TRUE(file.write(ByteArray(std::string("two")))) << file.errorString();
    ASSERT_TRUE(file.flush()) << file.errorString();
    file.close();

    const auto content = File::tryReadAll(path.string());
    ASSERT_TRUE(content.isOk());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(content.value().data()), content.value().size()), "onetwo");
}

TEST_F(FileFixture, RemoveEliminatesFile)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("data"))));

    File file(path.string());
    ASSERT_TRUE(file.exists());
    EXPECT_TRUE(file.remove()) << file.errorString();
    EXPECT_FALSE(File::exists(path.string()));
}

TEST_F(FileFixture, OpenReadOnlyFailsForMissingPath)
{
    const auto path = newTempPath();
    File file(path.string());

    EXPECT_FALSE(file.open(File::OpenMode::ReadOnly));
    EXPECT_EQ(file.lastError(), File::FileError::OpenFailed);
    EXPECT_FALSE(file.errorString().empty());
}

TEST_F(FileFixture, StaticWriteAllAndReadAllWork)
{
    const auto path = newTempPath();

    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("static"))));
    const auto content = File::tryReadAll(path.string());

    ASSERT_TRUE(content.isOk());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(content.value().data()), content.value().size()), "static");
}

TEST_F(FileFixture, ReadsBinaryDataWithEmbeddedNullBytes)
{
    const auto path = newTempPath();
    const std::vector<std::uint8_t> expected{0x41, 0x00, 0x42, 0xff, 0x00, 0x43};

    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(expected)));
    const auto content = File::tryReadAll(path.string());

    ASSERT_TRUE(content.isOk());
    EXPECT_EQ(toUInt8Vector(content.value()), expected);
}

TEST(FileTryReadAllTest, ReturnsContent)
{
    const auto path =
        std::filesystem::temp_directory_path() /
        ("snf_try_read_all_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("hello"))));

    const auto result = File::tryReadAll(path.string());
    std::filesystem::remove(path);

    ASSERT_TRUE(result.isOk());
    EXPECT_EQ(result.value().toString(), "hello");
}

TEST(FileTryReadAllTest, ReportsMissingFileWithSystemError)
{
    const auto result = File::tryReadAll("/nonexistent/snf_missing");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::OpenFailed);
    EXPECT_NE(result.error().message.find("/nonexistent/snf_missing"), std::string::npos);
    EXPECT_NE(result.error().message.find(std::strerror(ENOENT)), std::string::npos);
}

TEST(FileTryReadAllTest, ReportsEmptyPath)
{
    const auto result = File::tryReadAll("");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::InvalidFilePath);
}

TEST(FileTryReadAllTest, RejectsDirectory)
{
    const std::string directory = std::filesystem::temp_directory_path().string();

    const auto result = File::tryReadAll(directory);

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::ReadFailed);
    EXPECT_FALSE(File::tryReadAll(directory).isOk());
}

// /proc and /sys announce a size that is not the size of their content.
TEST_F(FileFixture, readsFilesWhoseSizeIsNotAnnounced)
{
    const auto content = File::tryReadAll("/proc/self/status");
    ASSERT_TRUE(content.isOk());
    EXPECT_GT(content.value().remainingSize(), 0u);

    File file("/proc/self/status");
    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly));
    const auto read = file.tryReadAll();
    ASSERT_TRUE(read.isOk());
    EXPECT_GT(read.value().remainingSize(), 0u);

    const std::string mtu = "/sys/class/net/lo/mtu";
    if (File::exists(mtu)) {
        const auto value = File::tryReadAll(mtu);
        ASSERT_TRUE(value.isOk());
        EXPECT_GT(value.value().remainingSize(), 0u);
    }
}

TEST_F(FileFixture, writeAllKeepsPermissionsAndLeavesNoTemporaries)
{
    const auto directory = newTempPath();
    std::filesystem::create_directory(directory);
    const auto path = directory / "data";
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("first"))));
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);

    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("second"))));

    EXPECT_EQ(std::filesystem::status(path).permissions(),
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    EXPECT_EQ(File::tryReadAll(path.string()).value().toString(), "second");
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator()), 1);
    std::filesystem::remove_all(directory);
}

TEST_F(FileFixture, writeAllWritesThroughASymlink)
{
    const auto target = newTempPath();
    const auto link = newTempPath();
    ASSERT_TRUE(File::writeAll(target.string(), ByteArray(std::string("old"))));
    std::filesystem::create_symlink(target, link);

    ASSERT_TRUE(File::writeAll(link.string(), ByteArray(std::string("new"))));

    EXPECT_TRUE(std::filesystem::is_symlink(link));
    EXPECT_EQ(File::tryReadAll(target.string()).value().toString(), "new");
}

TEST_F(FileFixture, writeAllDoesNotReplaceADevice)
{
    ASSERT_TRUE(File::writeAll("/dev/null", ByteArray(std::string("x"))));
    EXPECT_TRUE(std::filesystem::is_character_file("/dev/null"));
}

TEST_F(FileFixture, writeAllDoesNotReplaceAReadOnlyFile)
{
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root may write any file";
    }

    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("old"))));
    std::filesystem::permissions(path, std::filesystem::perms::owner_read);

    EXPECT_FALSE(File::writeAll(path.string(), ByteArray(std::string("new"))));
    EXPECT_EQ(File::tryReadAll(path.string()).value().toString(), "old");
}

// A device that never reaches the end of file must not be read until the memory runs out.
TEST_F(FileFixture, readingAnEndlessDeviceReturnsNothing)
{
    const auto content = File::tryReadAll("/dev/zero");
    ASSERT_TRUE(content.isOk());
    EXPECT_EQ(content.value().remainingSize(), 0u);

    File file("/dev/zero");
    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly));
    const auto read = file.tryReadAll();
    ASSERT_TRUE(read.isOk());
    EXPECT_EQ(read.value().remainingSize(), 0u);
}

// A rename gives the path a new inode; rewriting in place would keep it.
TEST_F(FileFixture, writeAllStaysAtomicWithALongNameOrLeftoverTemporaries)
{
    const auto directory = newTempPath();
    std::filesystem::create_directory(directory);
    const std::string longName = (directory / std::string(250, 'n')).string();
    const std::string plain = (directory / "data").string();

    const auto inode = [](const std::string& path) {
        struct stat status{};
        EXPECT_EQ(::stat(path.c_str(), &status), 0);
        return status.st_ino;
    };

    ASSERT_TRUE(File::writeAll(longName, ByteArray(std::string("old"))));
    ASSERT_TRUE(File::writeAll(plain, ByteArray(std::string("old"))));
    // Temporaries that a crashed process with the same pid would have left.
    for (int i = 0; i < 64; ++i) {
        const std::string leftover = ".snf-tmp-" + std::to_string(::getpid()) + "-" + std::to_string(i);
        ASSERT_TRUE(File::writeAll((directory / "seed").string(), ByteArray(std::string("x"))));
        std::filesystem::rename(directory / "seed", directory / leftover);
    }

    for (const std::string& path : {longName, plain}) {
        const auto before = inode(path);
        ASSERT_TRUE(File::writeAll(path, ByteArray(std::string("new"))));
        EXPECT_NE(inode(path), before) << path;
    }
    std::filesystem::remove_all(directory);
}

namespace {

/** Writes @p text and reads it back through the common interface only. */
std::string roundTrip(IODevice& writer, IODevice& reader, const std::string& text)
{
    EXPECT_EQ(writer.write(ByteArray(text)), text.size());
    return reader.readAll().toString();
}

}  // namespace

TEST_F(FileFixture, FileIsAnIODevice)
{
    const auto path = newTempPath();
    File writer(path.string());
    File reader(path.string());
    ASSERT_TRUE(writer.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate));
    ASSERT_TRUE(reader.open(File::OpenMode::ReadOnly));

    IODevice& base = writer;
    EXPECT_TRUE(base.isOpen());
    EXPECT_EQ(roundTrip(writer, reader, "generic"), "generic");

    EXPECT_EQ(static_cast<IODevice&>(reader).bytesAvailable(), 7u);
    base.close();
    EXPECT_FALSE(base.isOpen());
}

TEST_F(FileFixture, OpenReportsWhyItFailed)
{
    File file(newTempPath().string());

    const auto result = file.open(File::OpenMode::ReadOnly);

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::OpenFailed);
    EXPECT_FALSE(result.error().message.empty());
    EXPECT_EQ(file.errorString(), result.error().message);
}

TEST_F(FileFixture, TryOpenSucceedsWithoutValue)
{
    File file(newTempPath().string());

    const auto result = file.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate);

    EXPECT_TRUE(result.isOk());
    EXPECT_TRUE(file.isOpen());
}

TEST_F(FileFixture, TryWriteReturnsWrittenBytesOrWhyItFailed)
{
    File file(newTempPath().string());

    const auto closed = file.tryWrite(ByteArray(std::string("x")));
    ASSERT_TRUE(closed.isErr());
    EXPECT_EQ(closed.error().code, File::FileError::NotOpen);

    ASSERT_TRUE(file.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate).isOk());
    EXPECT_EQ(file.tryWrite(ByteArray(std::string("abcd"))).value(), 4u);

    file.close();
    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly).isOk());
    const auto readOnly = file.tryWrite(ByteArray(std::string("x")));
    ASSERT_TRUE(readOnly.isErr());
    EXPECT_EQ(readOnly.error().code, File::FileError::WriteFailed);
}

TEST_F(FileFixture, TryReadAllDistinguishesEmptyFromError)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray()));
    File file(path.string());

    const auto closed = file.tryReadAll();
    ASSERT_TRUE(closed.isErr());
    EXPECT_EQ(closed.error().code, File::FileError::NotOpen);

    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly).isOk());
    const auto empty = file.tryReadAll();
    ASSERT_TRUE(empty.isOk());
    EXPECT_EQ(empty.value().remainingSize(), 0u);
}

TEST_F(FileFixture, ReadAllOfAClosedFileIsEmptyAndKeepsTheError)
{
    File file(newTempPath().string());

    EXPECT_TRUE(file.readAll().empty());
    EXPECT_EQ(file.lastError(), File::FileError::NotOpen);
    EXPECT_FALSE(file.errorString().empty());
}

TEST_F(FileFixture, FlushRemoveAndSizeReturnResults)
{
    const auto path = newTempPath();
    File file(path.string());

    EXPECT_EQ(file.flush().error().code, File::FileError::NotOpen);
    EXPECT_EQ(file.size().error().code, File::FileError::SizeFailed);

    ASSERT_TRUE(file.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate).isOk());
    ASSERT_EQ(file.tryWrite(ByteArray(std::string("12345"))).value(), 5u);
    EXPECT_TRUE(file.flush().isOk());
    EXPECT_EQ(file.size().value(), 5u);

    EXPECT_TRUE(file.remove().isOk());
    EXPECT_EQ(file.remove().error().code, File::FileError::RemoveFailed);
}

TEST_F(FileFixture, StaticRemoveReportsWhyItFailed)
{
    const auto path = newTempPath();
    ASSERT_TRUE(File::writeAll(path.string(), ByteArray(std::string("data"))));

    EXPECT_TRUE(File::remove(path.string()).isOk());

    const auto missing = File::remove(path.string());
    ASSERT_TRUE(missing.isErr());
    EXPECT_EQ(missing.error().code, File::FileError::RemoveFailed);
    EXPECT_NE(missing.error().message.find(path.string()), std::string::npos);

    const auto empty = File::remove("");
    ASSERT_TRUE(empty.isErr());
    EXPECT_EQ(empty.error().code, File::FileError::InvalidFilePath);
}

TEST_F(FileFixture, WriteAllReportsWhyItFailed)
{
    const auto empty = File::writeAll("", ByteArray(std::string("x")));
    ASSERT_TRUE(empty.isErr());
    EXPECT_EQ(empty.error().code, File::FileError::InvalidFilePath);

    const auto missingDirectory = File::writeAll("/no/such/directory/file.bin", ByteArray(std::string("x")));
    ASSERT_TRUE(missingDirectory.isErr());
    EXPECT_EQ(missingDirectory.error().code, File::FileError::OpenFailed);
    EXPECT_NE(missingDirectory.error().message.find("/no/such/directory/file.bin"), std::string::npos);
}

TEST_F(FileFixture, WriteAllToAFullDeviceReportsAWriteError)
{
    if (! File::exists("/dev/full")) {
        GTEST_SKIP() << "/dev/full is not available";
    }

    const auto result = File::writeAll("/dev/full", ByteArray(std::string("x")));

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::WriteFailed);
}

TEST_F(FileFixture, WriteEmitsBytesWrittenAndFailuresEmitErrorOccurred)
{
    File file(newTempPath().string());
    std::size_t written = 0;
    std::string reported;
    file.bytesWritten.connect([&written](std::size_t count) { written += count; });
    file.errorOccurred.connect([&reported](const std::string& message) { reported = message; });

    EXPECT_EQ(file.write(ByteArray(std::string("x"))), 0u);
    EXPECT_EQ(reported, file.errorString());
    EXPECT_FALSE(reported.empty());

    ASSERT_TRUE(file.open(File::OpenMode::WriteOnly | File::OpenMode::Truncate));
    EXPECT_EQ(file.write(ByteArray(std::string("abc"))), 3u);
    EXPECT_EQ(written, 3u);
}
