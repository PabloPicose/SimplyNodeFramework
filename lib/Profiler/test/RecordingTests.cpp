// RecordingTests.cpp: SNF_PROFILER_RECORD, its limits, and recording on a system
// that does not allow the dashboard.

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/integration.h"
#include "SNFCore/Application.h"
#include "SNFCore/Logging.h"
#include "SNFJson/JsonDocument.h"
#include "SNFJson/JsonObject.h"
#include "SyscallFailure.h"

using namespace snf;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

class Recording : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_directory = fs::path(::testing::TempDir()) / ("snf_recording_" + std::to_string(::getpid()));
        fs::create_directories(m_directory);
    }

    void TearDown() override
    {
        SNF_PROFILER_RECORD("");
        fs::remove_all(m_directory);
    }

    std::string path() const { return (m_directory / "trace.json").string(); }

    std::vector<fs::path> files() const
    {
        std::vector<fs::path> result;
        for (const auto& entry : fs::directory_iterator(m_directory)) result.push_back(entry.path());
        std::sort(result.begin(), result.end());
        return result;
    }

    static std::string read(const fs::path& file)
    {
        std::ifstream in(file);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    void addFile(const std::string& name, std::size_t size = 10) const
    {
        std::ofstream(m_directory / name) << std::string(size, 'x');
    }

    // Records about `kilobytes` of marks.
    static void run(int kilobytes)
    {
        Application app(0, nullptr);
        for (int i = 0; i < kilobytes; ++i)
            TRACE_MARK("fill", "mark-" + std::to_string(i) + ' ' + std::string(900, 'f'));
        std::this_thread::sleep_for(250ms);
    }

    fs::path m_directory;
};

TEST_F(Recording, NothingIsWrittenUnlessAsked)
{
    run(1);
    EXPECT_TRUE(files().empty());
}

TEST_F(Recording, WithoutLimitsEverythingGoesToOneFile)
{
    addFile("trace.json");  // replaced
    SNF_PROFILER_RECORD(path());
    run(20);
    ASSERT_EQ(files(), std::vector<fs::path>{path()});
    const std::string content = read(path());
    EXPECT_EQ(content.rfind("{\"type\":\"recording\"", 0), 0u) << content.substr(0, 80);
    EXPECT_NE(content.find("mark-19 "), std::string::npos);
}

TEST_F(Recording, WorksWhenTheSystemDoesNotAllowTheDashboard)
{
    SNF_PROFILER_RECORD(path());
    {
        const SyscallFailure noSockets(Syscall::Socket, EPERM);
        Application app(0, nullptr);
        ASSERT_GT(noSockets.attempts(), 0);
        ASSERT_EQ(snf::profiler::detail::profilerServer()->port(), 0);
        TRACE_MARK("clients", "connected: paco");
        std::this_thread::sleep_for(1200ms);  // two system samples
        sWarning() << "said just before leaving";
    }
    const std::string content = read(path());
    EXPECT_NE(content.find("connected: paco"), std::string::npos);
    EXPECT_NE(content.find("\"type\":\"mem\""), std::string::npos);
    EXPECT_NE(content.find("\"type\":\"sys\""), std::string::npos);
    EXPECT_NE(content.find("\"main\""), std::string::npos);
    EXPECT_NE(content.find("said just before leaving"), std::string::npos);
}

TEST_F(Recording, BlocksRespectTheSizeAndAreReadableOnTheirOwn)
{
    constexpr std::size_t kMax = 20000;
    SNF_PROFILER_RECORD(path(), kMax);
    run(100);

    const auto blocks = files();
    ASSERT_GE(blocks.size(), 5u);
    std::string all;
    for (const fs::path& block : blocks) {
        EXPECT_LE(fs::file_size(block), kMax) << block;
        std::ifstream in(block);
        std::string line;
        int number = 0;
        while (std::getline(in, line)) {
            JsonDocument doc;
            ASSERT_TRUE(doc.loadFromString(line)) << block << ": " << line;
            // Only these two and the messages have a type: spans go bare.
            if (number == 0) EXPECT_EQ(doc.object()["type"].asString(), "recording") << block;
            if (number == 1) EXPECT_EQ(doc.object()["type"].asString(), "threads") << block;
            ++number;
        }
        all += read(block);
    }
    // Nothing is lost or repeated between blocks.
    for (int i = 0; i < 100; ++i) {
        const std::string mark = "mark-" + std::to_string(i) + ' ';
        const std::size_t first = all.find(mark);
        ASSERT_NE(first, std::string::npos) << mark;
        EXPECT_EQ(all.find(mark, first + 1), std::string::npos) << mark;
    }
}

TEST_F(Recording, TotalSizeKeepsTheNewestBlocks)
{
    SNF_PROFILER_RECORD(path(), 20000, 0s, 60000);
    run(200);
    std::uintmax_t total = 0;
    std::string all;
    for (const fs::path& block : files()) {
        total += fs::file_size(block);
        all += read(block);
    }
    EXPECT_LE(total, 60000u);
    EXPECT_NE(all.find("mark-199 "), std::string::npos);
    EXPECT_EQ(all.find("mark-0 "), std::string::npos);
}

TEST_F(Recording, OldBlocksOfEarlierRunsAreDeletedAndNothingElse)
{
    using Clock = std::chrono::system_clock;
    const auto stamp = [](Clock::time_point time) {
        const std::time_t seconds = Clock::to_time_t(time);
        std::tm utc{};
        ::gmtime_r(&seconds, &utc);
        char text[32];
        std::strftime(text, sizeof(text), "%Y%m%dT%H%M%S000Z", &utc);
        return std::string(text);
    };
    const std::string expired = "trace-" + stamp(Clock::now() - 49h) + "-1.json";
    const std::string recent = "trace-" + stamp(Clock::now() - 47h) + "-1.json";
    const std::vector<std::string> others = {
        "trace.json", "trace-notes.json", "other-20200101T000000000Z-1.json", "trace-20200101T000000000Z-1.json.bak"};
    addFile(expired);
    addFile(recent);
    for (const std::string& name : others) addFile(name);

    SNF_PROFILER_RECORD(path(), 0, 48h);
    run(1);

    EXPECT_FALSE(fs::exists(m_directory / expired));
    EXPECT_TRUE(fs::exists(m_directory / recent));
    for (const std::string& name : others) EXPECT_EQ(fs::file_size(m_directory / name), 10u) << name;
    EXPECT_EQ(files().size(), others.size() + 2);  // the recent block and the new one
}

TEST_F(Recording, AgeLimitAlsoAppliesWhileRunning)
{
    SNF_PROFILER_RECORD(path(), 0, 1s);
    {
        Application app(0, nullptr);
        TRACE_MARK("age", "at the start");
        std::this_thread::sleep_for(1800ms);
        TRACE_MARK("age", "at the end");
    }
    std::string all;
    for (const fs::path& block : files()) all += read(block);
    EXPECT_EQ(all.find("at the start"), std::string::npos);
    EXPECT_NE(all.find("at the end"), std::string::npos);
}

TEST_F(Recording, CreatesTheDirectory)
{
    SNF_PROFILER_RECORD((m_directory / "a" / "b" / "trace.json").string());
    run(1);
    EXPECT_TRUE(fs::exists(m_directory / "a" / "b" / "trace.json"));
}

}  // namespace
