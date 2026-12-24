#include "Names.h"

#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"
#include "Profiler/Serialization.h"

namespace snf::profiler::detail {

namespace {

constexpr std::size_t kMaxInternedNames = 10000;

std::mutex g_threadsMutex;
bool g_threadNamesChanged = false;

thread_local bool t_profilerThread = false;
thread_local bool t_starting = false;  // the next turn is the first one of a ThreadPool thread
thread_local bool t_turnShown = false;
std::atomic<bool> g_startingProfilerThread{false};

struct ThreadInfo {
    std::string name;
    std::vector<std::string> about;
    long kernelId = 0;  // 0 once it has ended
};
std::map<uint32_t, ThreadInfo> g_threads;
constexpr std::size_t kMaxAboutLines = 10;

// With g_threadsMutex locked.
ThreadInfo& currentThread()
{
    thread_local const long kernelId = syscall(SYS_gettid);
    ThreadInfo& info = g_threads[tid()];
    if (info.kernelId != kernelId) {
        // A new thread, maybe with the id of one that ended: nothing of that one is its own.
        info = {};
        info.kernelId = kernelId;
    }
    return info;
}

// Nanoseconds, or false if the thread has ended.
bool readCpuTime(long kernelId, uint64_t& time)
{
    const std::string dir = "/proc/self/task/" + std::to_string(kernelId);
    // "<time running, ns> <time waiting, ns> <turns>"
    if (std::ifstream(dir + "/schedstat") >> time) return true;
    // Kernels without it: in clock ticks, usually of 10 ms.
    std::string line;
    if (! std::getline(std::ifstream(dir + "/stat"), line)) return false;
    return parseThreadStat(line, static_cast<uint64_t>(sysconf(_SC_CLK_TCK)), time);
}

}  // namespace

const char* internName(const std::string& name)
{
    // Never freed: events keep the pointer, and threads may still be tracing
    // while static objects are destroyed.
    static std::mutex& mutex = *new std::mutex;
    static auto& names = *new std::unordered_set<std::string>;

    std::lock_guard<std::mutex> lock(mutex);
    const auto it = names.find(name);
    if (it != names.end()) return it->c_str();
    if (names.size() >= kMaxInternedNames) return "(too many different names)";
    return names.insert(name).first->c_str();
}

bool parseThreadStat(const std::string& line, uint64_t ticksPerSecond, uint64_t& time)
{
    // "<id> (<name>) <state> ...": the name can contain spaces and parentheses.
    const std::size_t end = line.rfind(')');
    if (end == std::string::npos || ticksPerSecond == 0) return false;
    std::istringstream fields(line.substr(end + 1));
    std::string skipped;
    for (int i = 3; i < 14; ++i) fields >> skipped;
    uint64_t user = 0;
    uint64_t kernel = 0;
    if (! (fields >> user >> kernel)) return false;
    time = (user + kernel) * (1'000'000'000 / ticksPerSecond);
    return true;
}

void setThreadName(std::string name)
{
    const MemoryTracker::Uncounted uncounted;
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    ThreadInfo& info = currentThread();
    if (info.name == name) return;
    info.name.assign(name);
    g_threadNamesChanged = true;
}

void addThreadInfo(const std::string& text)
{
    const MemoryTracker::Uncounted uncounted;
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    std::vector<std::string>& about = currentThread().about;
    if (about.size() >= kMaxAboutLines || std::find(about.begin(), about.end(), text) != about.end()) return;
    about.push_back(text);
    g_threadNamesChanged = true;
}

void setDefaultThreadName(const char* name)
{
    const MemoryTracker::Uncounted uncounted;
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    ThreadInfo& info = currentThread();
    if (! info.name.empty()) return;
    info.name = name;
    g_threadNamesChanged = true;
}

void becomeProfilerThread()
{
    thread_local const MemoryTracker::Uncounted uncounted;
    (void) uncounted;
    t_profilerThread = true;
}

bool isProfilerThread() { return t_profilerThread; }

StartingProfilerThread::StartingProfilerThread() { g_startingProfilerThread.store(true); }
StartingProfilerThread::~StartingProfilerThread() { g_startingProfilerThread.store(false); }

bool turnBegins()
{
    t_turnShown = ! t_profilerThread && ! t_starting;
    t_starting = false;
    return t_turnShown;
}

bool turnEnds() { return t_turnShown; }

void registerThread()
{
    const MemoryTracker::Uncounted uncounted;
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    (void) currentThread();
}

std::map<uint32_t, uint64_t> threadCpuTimes()
{
    std::vector<std::pair<uint32_t, long>> running;
    {
        std::lock_guard<std::mutex> lock(g_threadsMutex);
        for (const auto& [id, info] : g_threads)
            if (info.kernelId != 0) running.emplace_back(id, info.kernelId);
    }
    std::map<uint32_t, uint64_t> times;
    for (const auto& [id, kernelId] : running) {
        uint64_t time = 0;
        if (readCpuTime(kernelId, time)) {
            times[id] = time;
            continue;
        }
        // It ended. Do not look for it again: the system reuses the ids.
        std::lock_guard<std::mutex> lock(g_threadsMutex);
        ThreadInfo& info = g_threads[id];
        if (info.kernelId == kernelId) info.kernelId = 0;
    }
    return times;
}

// Strong definition of the hook called by the threads of ThreadPool and TaskPool.
void onWorkerThreadStarted(const char* role, std::size_t index)
{
    const bool isPool = std::string(role) == "pool";
    if (isPool && g_startingProfilerThread.load()) {
        becomeProfilerThread();
        return;
    }
    t_starting = isPool;
    setThreadName(std::string(role) + '-' + std::to_string(index + 1));
    addThreadInfo(isPool ? "Thread of the ThreadPool of SNF: runs the nodes moved to it"
                         : "Thread of a TaskPool of SNF: runs its tasks");
}

std::string serializeThreadNames()
{
    std::string out = R"({"type":"threads","names":{)";
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    const char* separator = "";
    for (const auto& [id, info] : g_threads) {
        if (info.name.empty()) continue;
        out += separator;
        separator = ",";
        out += '"' + std::to_string(id) + "\":";
        appendJsonText(out, info.name);
    }
    out += R"(},"about":{)";
    separator = "";
    for (const auto& [id, info] : g_threads) {
        if (info.about.empty()) continue;
        out += separator;
        separator = ",";
        out += '"' + std::to_string(id) + "\":[";
        for (std::size_t i = 0; i < info.about.size(); ++i) {
            if (i != 0) out += ',';
            appendJsonText(out, info.about[i]);
        }
        out += ']';
    }
    out += "}}";
    return out;
}

bool takeThreadNamesChanged()
{
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    return std::exchange(g_threadNamesChanged, false);
}

}  // namespace snf::profiler::detail
