#include <gtest/gtest.h>

#include <SNFCore/Logger.h>
#include <SNFCore/RotatingFileLogSink.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace snf;
namespace fs = std::filesystem;

namespace {

class RotatingFileLogSinkTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::string pattern = (fs::temp_directory_path() / "snf-rotating-log-XXXXXX").string();
        ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
        root = pattern;
        directory = root / "logs";
    }

    void TearDown() override
    {
        std::error_code error;
        fs::permissions(directory, fs::perms::owner_all, fs::perm_options::add, error);
        fs::remove_all(root, error);
    }

    RotatingFileLogSink::Options options() const
    {
        RotatingFileLogSink::Options result;
        result.directory = directory;
        result.baseName = "app";
        result.formatter = [](const LogMessage& message) { return message.text; };
        return result;
    }

    static void log(LogSink& sink, const std::string& text)
    {
        LogMessage message;
        message.text = text;
        sink.consume(message);
    }

    static std::vector<std::string> lines(const fs::path& path)
    {
        std::ifstream input(path);
        std::vector<std::string> result;
        for (std::string line; std::getline(input, line);) {
            result.push_back(line);
        }
        return result;
    }

    // Names of every file in the log directory except the active one.
    std::vector<std::string> otherFiles() const
    {
        std::vector<std::string> names;
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (entry.path().filename() != "app.log") {
                names.push_back(entry.path().filename().string());
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    std::vector<std::string> allLines() const
    {
        std::vector<std::string> result = lines(directory / "app.log");
        for (const auto& name : otherFiles()) {
            const auto more = lines(directory / name);
            result.insert(result.end(), more.begin(), more.end());
        }
        return result;
    }

    void createFile(const std::string& name, int ageDays, std::size_t size = 1) const
    {
        fs::create_directories(directory);
        std::ofstream(directory / name) << std::string(size, 'x');
        fs::last_write_time(directory / name,
                            fs::file_time_type::clock::now() - std::chrono::hours(24) * ageDays);
    }

    fs::path root;
    fs::path directory;
};

TEST_F(RotatingFileLogSinkTest, CreatesDirectoryAndWritesInOrder)
{
    auto config = options();
    config.directory = directory / "nested";
    RotatingFileLogSink sink(config);
    log(sink, "one");
    log(sink, "two");
    log(sink, "three");

    EXPECT_TRUE(sink.isOpen());
    EXPECT_EQ(sink.errorString(), "");
    EXPECT_EQ(sink.activeFilePath(), config.directory / "app.log");
    EXPECT_EQ(lines(sink.activeFilePath()), (std::vector<std::string>{"one", "two", "three"}));
}

TEST_F(RotatingFileLogSinkTest, DefaultFormatHasTimestampAndLevel)
{
    auto config = options();
    config.formatter = nullptr;
    RotatingFileLogSink sink(config);

    LogMessage message;
    message.timestamp = std::chrono::system_clock::time_point(std::chrono::milliseconds(1500));
    message.level = LogLevel::Warning;
    message.text = "hello";
    sink.consume(message);

    EXPECT_EQ(lines(sink.activeFilePath()), std::vector<std::string>{"1970-01-01T00:00:01.500 [WARNING] hello"});
}

TEST_F(RotatingFileLogSinkTest, RotatesAtMaxLinesWithoutLosingAny)
{
    auto config = options();
    config.maxLines = 3;
    RotatingFileLogSink sink(config);
    for (int i = 0; i < 8; ++i) {
        log(sink, std::to_string(i));
    }

    EXPECT_EQ(lines(sink.activeFilePath()), (std::vector<std::string>{"6", "7"}));
    const auto rotated = otherFiles();
    ASSERT_EQ(rotated.size(), 2U);
    for (const auto& name : rotated) {
        EXPECT_EQ(lines(directory / name).size(), 3U) << name;
    }
    auto all = allLines();
    std::sort(all.begin(), all.end());
    EXPECT_EQ(all, (std::vector<std::string>{"0", "1", "2", "3", "4", "5", "6", "7"}));
}

TEST_F(RotatingFileLogSinkTest, MultiLineMessagesCountEveryLine)
{
    auto config = options();
    config.maxLines = 3;
    RotatingFileLogSink sink(config);
    log(sink, "a\nb\nc");

    EXPECT_EQ(otherFiles().size(), 1U);
    EXPECT_TRUE(lines(sink.activeFilePath()).empty());
}

TEST_F(RotatingFileLogSinkTest, RotatesExistingActiveFileAtStart)
{
    createFile("app.log", 0, 4);
    RotatingFileLogSink sink(options());
    log(sink, "new");

    EXPECT_EQ(lines(sink.activeFilePath()), std::vector<std::string>{"new"});
    const auto rotated = otherFiles();
    ASSERT_EQ(rotated.size(), 1U);
    EXPECT_EQ(lines(directory / rotated[0]), std::vector<std::string>{"xxxx"});
}

TEST_F(RotatingFileLogSinkTest, ReusesEmptyActiveFileAtStart)
{
    createFile("app.log", 0, 0);
    RotatingFileLogSink sink(options());

    EXPECT_TRUE(otherFiles().empty());
}

TEST_F(RotatingFileLogSinkTest, RotationsWithinOneSecondUseDifferentNames)
{
    auto config = options();
    config.maxLines = 1;
    RotatingFileLogSink sink(config);
    for (int i = 0; i < 20; ++i) {
        log(sink, std::to_string(i));
    }

    EXPECT_EQ(otherFiles().size(), 20U);
    const auto all = allLines();
    EXPECT_EQ(std::set<std::string>(all.begin(), all.end()).size(), 20U);
}

TEST_F(RotatingFileLogSinkTest, RetentionByAgeDeletesOnlyOldRotatedFiles)
{
    createFile("app_20200101_000000.log", 10);
    createFile("app_20200101_000000_01.log", 9);
    createFile("app_20200102_000000.log", 1);
    createFile("other_20200101_000000.log", 10);
    createFile("app_x_20200101_000000.log", 10);
    createFile("app_20200101.log", 10);
    createFile("app_20200101_000000_ab.log", 10);

    auto config = options();
    config.maxAgeDays = 5;
    RotatingFileLogSink sink(config);

    EXPECT_EQ(otherFiles(),
              (std::vector<std::string>{"app_20200101.log",
                                        "app_20200101_000000_ab.log",
                                        "app_20200102_000000.log",
                                        "app_x_20200101_000000.log",
                                        "other_20200101_000000.log"}));
}

TEST_F(RotatingFileLogSinkTest, RetentionBySizeDeletesOldestFirst)
{
    constexpr std::size_t kSize = 400 * 1024;
    createFile("app_20200101_000000.log", 3, kSize);
    createFile("app_20200102_000000.log", 2, kSize);
    createFile("app_20200103_000000.log", 1, kSize);
    createFile("other_20200101_000000.log", 9, kSize);

    auto config = options();
    config.maxTotalSizeMB = 1;
    RotatingFileLogSink sink(config);

    EXPECT_EQ(otherFiles(),
              (std::vector<std::string>{
                  "app_20200102_000000.log", "app_20200103_000000.log", "other_20200101_000000.log"}));
}

TEST_F(RotatingFileLogSinkTest, RetentionRunsAfterRotationAndKeepsActiveFile)
{
    auto config = options();
    config.maxLines = 1;
    config.maxTotalSizeMB = 1;
    RotatingFileLogSink sink(config);
    for (int i = 0; i < 5; ++i) {
        log(sink, std::string(400 * 1024, static_cast<char>('a' + i)));
    }

    const auto rotated = otherFiles();
    ASSERT_EQ(rotated.size(), 2U);
    EXPECT_TRUE(fs::exists(sink.activeFilePath()));
    std::set<char> kept;
    for (const auto& name : rotated) {
        kept.insert(lines(directory / name).at(0).front());
    }
    EXPECT_EQ(kept, (std::set<char>{'d', 'e'}));
}

TEST_F(RotatingFileLogSinkTest, RetentionByDiskPercent)
{
    createFile("app_20200101_000000.log", 1, 4096);

    auto config = options();
    config.maxDiskPercent = 1e-12;
    RotatingFileLogSink sink(config);
    log(sink, "kept");

    EXPECT_TRUE(otherFiles().empty());
    EXPECT_EQ(lines(sink.activeFilePath()), std::vector<std::string>{"kept"});
}

TEST_F(RotatingFileLogSinkTest, ZeroLimitsNeitherRotateNorDelete)
{
    createFile("app_20000101_000000.log", 10000, 2 * 1024 * 1024);
    RotatingFileLogSink sink(options());
    for (int i = 0; i < 1000; ++i) {
        log(sink, "line");
    }

    EXPECT_EQ(otherFiles(), std::vector<std::string>{"app_20000101_000000.log"});
    EXPECT_EQ(lines(sink.activeFilePath()).size(), 1000U);
}

TEST_F(RotatingFileLogSinkTest, AppliesFilePermissionsRegardlessOfUmask)
{
    auto config = options();
    config.maxLines = 1;
    config.filePermissions = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_write
        | fs::perms::others_write;

    const mode_t previous = ::umask(077);
    RotatingFileLogSink sink(config);
    log(sink, "line");
    ::umask(previous);

    EXPECT_EQ(fs::status(sink.activeFilePath()).permissions(), config.filePermissions);
    ASSERT_EQ(otherFiles().size(), 1U);
    EXPECT_EQ(fs::status(directory / otherFiles()[0]).permissions(), config.filePermissions);
}

TEST_F(RotatingFileLogSinkTest, ReportsUnwritableDirectoryAndRecovers)
{
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root ignores directory permissions";
    }
    fs::create_directories(directory);
    fs::permissions(directory, fs::perms::owner_read | fs::perms::owner_exec);

    RotatingFileLogSink sink(options());
    log(sink, "lost");
    EXPECT_FALSE(sink.isOpen());
    EXPECT_NE(sink.errorString(), "");

    fs::permissions(directory, fs::perms::owner_all);
    log(sink, "written");
    EXPECT_TRUE(sink.isOpen());
    EXPECT_EQ(lines(sink.activeFilePath()), std::vector<std::string>{"written"});
}

TEST_F(RotatingFileLogSinkTest, ReportsDirectoryThatCannotBeCreated)
{
    std::ofstream(root / "file") << "not a directory";
    auto config = options();
    config.directory = root / "file" / "logs";
    RotatingFileLogSink sink(config);
    log(sink, "lost");

    EXPECT_FALSE(sink.isOpen());
    EXPECT_NE(sink.errorString(), "");
}

TEST_F(RotatingFileLogSinkTest, RejectsInvalidBaseName)
{
    for (const char* name : {"", "a/b"}) {
        auto config = options();
        config.baseName = name;
        RotatingFileLogSink sink(config);

        EXPECT_FALSE(sink.isOpen()) << name;
        EXPECT_NE(sink.errorString(), "") << name;
    }
}

TEST_F(RotatingFileLogSinkTest, WritesWholeLinesFromSeveralThreads)
{
    constexpr int kThreads = 8;
    constexpr int kMessages = 500;
    auto config = options();
    config.maxLines = 333;
    auto sink = std::make_shared<RotatingFileLogSink>(config);

    Logger logger(kThreads * kMessages);
    logger.addSink(sink);
    logger.start();

    std::set<std::string> expected;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        for (int i = 0; i < kMessages; ++i) {
            expected.insert("thread " + std::to_string(t) + " message " + std::to_string(i));
        }
        // Half through the logger, half calling the sink directly.
        threads.emplace_back([&, t]() {
            for (int i = 0; i < kMessages; ++i) {
                const std::string text = "thread " + std::to_string(t) + " message " + std::to_string(i);
                if (t % 2 == 0) {
                    logger.log(LogLevel::Info, text, __FILE__, __LINE__, __func__);
                } else {
                    log(*sink, text);
                }
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    logger.stop();

    const auto all = allLines();
    EXPECT_EQ(all.size(), expected.size());
    EXPECT_EQ(std::set<std::string>(all.begin(), all.end()), expected);
}

}  // namespace
