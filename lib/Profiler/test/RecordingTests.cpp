// RecordingTests.cpp: SNF_PROFILER_RECORD, its limits, and recording on a system
// that does not allow the dashboard.

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/integration.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Logging.h"
#include "SNFJson/JsonDocument.h"
#include "SNFJson/JsonObject.h"
#include "SyscallFailure.h"

#ifdef SNF_PROFILER_HAS_ZLIB
#include <zlib.h>
#endif

using namespace snf;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

#ifdef SNF_PROFILER_HAS_ZLIB
const std::string kSuffix = ".gz";
#else
const std::string kSuffix;
#endif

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
#ifdef SNF_PROFILER_HAS_ZLIB
        std::string content;
        gzFile in = ::gzopen(file.c_str(), "rb");  // also reads files that are not compressed
        if (! in) return content;
        char buffer[4096];
        int count = 0;
        while ((count = ::gzread(in, buffer, sizeof(buffer))) > 0) content.append(buffer, static_cast<size_t>(count));
        ::gzclose(in);
        return content;
#else
        std::ifstream in(file);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
#endif
    }

    void addFile(const std::string& name, std::size_t size = 10) const
    {
        std::ofstream(m_directory / name) << std::string(size, 'x');
    }

    // Records about `kilobytes` of marks.
    static void run(int kilobytes)
    {
        Application app(0, nullptr);
        std::minstd_rand random(1);  // text that hardly compresses, so that sizes mean the same with zlib
        for (int i = 0; i < kilobytes; ++i) {
            std::string filler(900, ' ');
            for (char& c : filler) c = static_cast<char>('0' + random() % 75);
            TRACE_MARK("fill", "mark-" + std::to_string(i) + ' ' + filler);
        }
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
    const std::string content = read(path() + kSuffix);
    EXPECT_EQ(content.rfind("{\"type\":\"recording\"", 0), 0u) << content.substr(0, 80);
    EXPECT_NE(content.find("mark-19 "), std::string::npos);
}

// A counter that stops changing is still known in the files that follow.
TEST_F(Recording, EveryFileStartsWithTheCounters)
{
    SNF_PROFILER_RECORD(path(), 5'000);
    {
        Application app(0, nullptr);
        TRACE_COUNTER("orders", 12);
        std::this_thread::sleep_for(250ms);
        for (int i = 0; i < 4; ++i) {
            std::minstd_rand random(static_cast<unsigned>(i));
            for (int k = 0; k < 10; ++k) {
                std::string filler(900, ' ');
                for (char& c : filler) c = static_cast<char>('0' + random() % 75);
                TRACE_MARK("fill", filler);
            }
            std::this_thread::sleep_for(150ms);
        }
    }
    const auto all = files();
    ASSERT_GE(all.size(), 2u);
    const std::string last = read(all.back());
    EXPECT_NE(last.find("\"name\":\"orders\""), std::string::npos) << last.substr(0, 400);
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
    const std::string content = read(path() + kSuffix);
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
    ASSERT_GE(blocks.size(), 3u);
    std::string all;
    for (const fs::path& block : blocks) {
        EXPECT_LE(fs::file_size(block), kMax) << block;
        std::istringstream in(read(block));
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
    ASSERT_GE(files().size(), 2u);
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
    EXPECT_TRUE(fs::exists((m_directory / "a" / "b" / "trace.json").string() + kSuffix));
}

#ifdef SNF_PROFILER_HAS_ZLIB
// What matters most is what was recorded just before a crash.
TEST_F(Recording, CanBeReadWithoutHavingBeenClosed)
{
    SNF_PROFILER_RECORD(path());
    Application app(0, nullptr);
    TRACE_MARK("crash", "last words");
    std::this_thread::sleep_for(300ms);
    EXPECT_NE(read(path() + kSuffix).find("last words"), std::string::npos);
}

TEST_F(Recording, RepetitiveTracesShrink)
{
    SNF_PROFILER_RECORD(path());
    {
        Application app(0, nullptr);
        for (int i = 0; i < 5000; ++i) {
            TRACE_EVENT("shrink", "the_same_function");
        }
    }
    const fs::path file = path() + kSuffix;
    EXPECT_LT(fs::file_size(file) * 5, read(file).size());
}
#endif

// The dashboard reads the files through the server, by pieces.
TEST_F(Recording, ServerListsAndServesOnlyTheRecording)
{
    addFile("trace-20260101T000000000Z-1.json", 1500000);
    addFile("secret.txt");
    SNF_PROFILER_RECORD(path(), 50000000);
    Application app(0, nullptr);
    const uint16_t port = snf::profiler::detail::profilerServer()->port();

    const auto get = [&](const std::string& target) {
        std::string reply;
        auto* loop = app.getOrCreateCurrentThreadEventLoop();
        std::thread client([&]() {
            const int s = ::socket(AF_INET, SOCK_STREAM, 0);
            timeval timeout{2, 0};
            ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(port);
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::connect(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
                const std::string request = "GET " + target + " HTTP/1.1\r\nHost: x\r\n\r\n";
                (void) ::send(s, request.data(), request.size(), 0);
                std::vector<char> buffer(65536);
                ssize_t count = 0;
                while ((count = ::recv(s, buffer.data(), buffer.size(), 0)) > 0)
                    reply.append(buffer.data(), static_cast<size_t>(count));
            }
            ::close(s);
            loop->post([loop]() { loop->stop(); });
        });
        app.run();
        client.join();
        return reply;
    };
    const auto bodySize = [](const std::string& reply) { return reply.size() - (reply.find("\r\n\r\n") + 4); };

    const std::string list = get("/recordings");
    EXPECT_NE(list.find(R"({"name":"trace-20260101T000000000Z-1.json","size":1500000})"), std::string::npos) << list;
    EXPECT_EQ(list.find("secret"), std::string::npos) << list;
    const auto number = [&](const std::string& key) { return std::stoull(list.substr(list.find(key) + key.size())); };
    EXPECT_GT(number("\"started\":"), 1'700'000'000'000u) << list;
    EXPECT_GE(number("\"now\":"), number("\"started\":")) << list;

    const std::string file = "/recordings/file?name=trace-20260101T000000000Z-1.json&offset=";
    EXPECT_EQ(bodySize(get(file + "0")), 1048576u);
    EXPECT_EQ(bodySize(get(file + "1048576")), 1500000u - 1048576u);
    EXPECT_EQ(bodySize(get(file + "1500000")), 0u);
    for (const char* name : {"secret.txt", "../secret.txt", "/etc/passwd", "..%2Fsecret.txt", ""})
        EXPECT_NE(get(std::string("/recordings/file?offset=0&name=") + name).find(" 404 "), std::string::npos) << name;
}

}  // namespace
