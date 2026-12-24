#include "Marks.h"

#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"
#include "SNFCore/Application.h"
#include "SNFCore/LogMessage.h"
#include "SNFCore/LogSink.h"
#include "SNFCore/Logger.h"

namespace snf::profiler::detail {

namespace {

// Marks are few and own their text, so a mutex is enough here; spans keep their
// lock-free ring buffers.
constexpr size_t kMaxPendingMarks = 4096;
constexpr size_t kMaxRecentMarks = 1000;
constexpr size_t kMaxTextBytes = 1024;

std::mutex g_marksMutex;
std::vector<Mark> g_marks;
uint64_t g_marksDropped = 0;
std::deque<Mark> g_recentMarks;
uint64_t g_lastSequence = 0;

void addMark(Mark mark)
{
    if (mark.text.size() > kMaxTextBytes) mark.text.resize(kMaxTextBytes);
    std::lock_guard<std::mutex> lock(g_marksMutex);
    mark.sequence = ++g_lastSequence;
    if (g_recentMarks.size() >= kMaxRecentMarks) g_recentMarks.pop_front();
    g_recentMarks.push_back(mark);
    if (g_marks.size() >= kMaxPendingMarks) {
        ++g_marksDropped;
        return;
    }
    g_marks.push_back(std::move(mark));
}

int64_t toWallMs(std::chrono::system_clock::time_point time)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

class ProfilerLogSink : public LogSink
{
public:
    void consume(const LogMessage& message) override
    {
        const MemoryTracker::Uncounted uncounted;
        // The message was written a moment ago in another thread, and only has
        // wall-clock time: subtract its age from the clock of the trace.
        const auto age =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now() - message.timestamp)
                .count();

        Mark mark;
        mark.timestamp_ns = now_ns() - (age > 0 ? static_cast<uint64_t>(age) : 0);
        mark.wall_ms = toWallMs(message.timestamp);
        mark.thread_id = static_cast<uint32_t>(std::hash<std::thread::id>{}(message.threadId));
        mark.isLog = true;
        mark.level = message.level;
        const char* file = message.file ? message.file : "";
        const char* slash = std::strrchr(file, '/');
        mark.category = std::string(slash ? slash + 1 : file) + ':' + std::to_string(message.line);
        mark.text = message.text;
        addMark(std::move(mark));
    }
};

std::shared_ptr<ProfilerLogSink> g_logSink;

}  // namespace

void pushMark(const char* category, const std::string& text)
{
    // The marks kept would look like memory that the application never returns.
    const MemoryTracker::Uncounted uncounted;
    Mark mark;
    mark.timestamp_ns = now_ns();
    mark.wall_ms = toWallMs(std::chrono::system_clock::now());
    mark.thread_id = tid();
    mark.category = category ? category : "";
    mark.text.assign(text);  // a copy: `text` was allocated by the application, and is counted
    addMark(std::move(mark));
}

uint64_t drainMarks(std::vector<Mark>& out)
{
    out.clear();
    std::lock_guard<std::mutex> lock(g_marksMutex);
    out.swap(g_marks);
    return std::exchange(g_marksDropped, 0);
}

std::vector<Mark> recentMarks()
{
    std::lock_guard<std::mutex> lock(g_marksMutex);
    return {g_recentMarks.begin(), g_recentMarks.end()};
}

void attachToLogger()
{
    if (g_logSink || ! Application::instance()) return;
    g_logSink = std::make_shared<ProfilerLogSink>();
    Application::instance()->logger().addSink(g_logSink);
}

void detachFromLogger()
{
    if (g_logSink && Application::instance()) {
        Logger& logger = Application::instance()->logger();
        (void) logger.flush(std::chrono::milliseconds(100));  // the last messages, if it is quick
        logger.removeSink(g_logSink);
    }
    g_logSink.reset();
    std::lock_guard<std::mutex> lock(g_marksMutex);
    g_recentMarks.clear();
}

}  // namespace snf::profiler::detail
