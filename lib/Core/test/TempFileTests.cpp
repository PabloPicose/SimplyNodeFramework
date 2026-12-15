#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/TempFile.h"

using namespace snf;

namespace {

class TempFileFixture : public ::testing::Test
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

TEST_F(TempFileFixture, OpenCreatesValidTemporaryFile)
{
    TempFile file;

    ASSERT_TRUE(file.open()) << file.errorString();
    EXPECT_TRUE(file.isOpen());
    EXPECT_FALSE(file.filePath().empty());
    EXPECT_TRUE(File::exists(file.filePath()));
}

TEST_F(TempFileFixture, OpenReportsWhyTheTemporaryFileCannotBeCreated)
{
    const char* previous = std::getenv("TMPDIR");
    const std::string saved = previous != nullptr ? previous : "";
    ::setenv("TMPDIR", "/no/such/temp/directory", 1);

    TempFile file;
    std::string emitted;
    file.errorOccurred.connect([&](const std::string& message) { emitted = message; });
    const auto result = file.open();

    if (previous != nullptr) {
        ::setenv("TMPDIR", saved.c_str(), 1);
    } else {
        ::unsetenv("TMPDIR");
    }

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, File::FileError::OpenFailed);
    EXPECT_NE(result.error().message.find("/no/such/temp/directory"), std::string::npos);
    EXPECT_NE(result.error().message.find("No such file or directory"), std::string::npos);
    EXPECT_EQ(emitted, result.error().message);
    EXPECT_EQ(file.lastError(), File::FileError::OpenFailed);
    EXPECT_FALSE(file.isOpen());
}

TEST_F(TempFileFixture, WriteAndReadWork)
{
    TempFile file;

    ASSERT_TRUE(file.open()) << file.errorString();
    ASSERT_TRUE(file.write(ByteArray(std::string("temporary")))) << file.errorString();
    ASSERT_TRUE(file.flush()) << file.errorString();

    const auto content = file.tryReadAll();

    ASSERT_TRUE(content.isOk()) << file.errorString();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(content.value().data()), content.value().size()), "temporary");
}

TEST_F(TempFileFixture, FileExistsWhileObjectIsAlive)
{
    TempFile file;
    ASSERT_TRUE(file.open()) << file.errorString();

    EXPECT_TRUE(File::exists(file.filePath()));
}

TEST_F(TempFileFixture, AutoRemoveDeletesFileOnDestruction)
{
    std::string path;
    {
        TempFile file;
        ASSERT_TRUE(file.open()) << file.errorString();
        path = file.filePath();
        ASSERT_TRUE(File::exists(path));
    }

    EXPECT_FALSE(File::exists(path));
}

TEST_F(TempFileFixture, AutoRemoveFalseKeepsFileOnDestruction)
{
    std::string path;
    {
        TempFile file;
        file.setAutoRemove(false);
        ASSERT_TRUE(file.open()) << file.errorString();
        path = file.filePath();
        pathsToDelete.push_back(path);
        ASSERT_TRUE(File::exists(path));
    }

    EXPECT_TRUE(File::exists(path));
}

TEST_F(TempFileFixture, TwoOpenTempFilesHaveDistinctPaths)
{
    TempFile first;
    TempFile second;

    ASSERT_TRUE(first.open()) << first.errorString();
    ASSERT_TRUE(second.open()) << second.errorString();

    EXPECT_NE(first.filePath(), second.filePath());
}

TEST_F(TempFileFixture, CloseKeepsFilePath)
{
    TempFile file;
    ASSERT_TRUE(file.open()) << file.errorString();
    const std::string path = file.filePath();

    file.close();

    EXPECT_FALSE(file.isOpen());
    EXPECT_EQ(file.filePath(), path);
}

TEST_F(TempFileFixture, BinaryByteArrayRoundTrips)
{
    const std::vector<std::uint8_t> expected{0x00, 0x7f, 0x80, 0x00, 0xff};

    TempFile file;
    ASSERT_TRUE(file.open()) << file.errorString();
    ASSERT_TRUE(file.write(ByteArray(expected))) << file.errorString();
    ASSERT_TRUE(file.flush()) << file.errorString();

    const auto content = file.tryReadAll();

    ASSERT_TRUE(content.isOk()) << file.errorString();
    EXPECT_EQ(toUInt8Vector(content.value()), expected);
}
