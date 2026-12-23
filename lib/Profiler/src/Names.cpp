#include "Names.h"

#include <cstddef>
#include <map>
#include <mutex>
#include <unordered_set>
#include <utility>

#include "Profiler/Macros.h"
#include "Profiler/Serialization.h"

namespace snf::profiler::detail {

namespace {

constexpr std::size_t kMaxInternedNames = 10000;

std::mutex g_threadsMutex;
std::map<uint32_t, std::string> g_threadNames;
bool g_threadNamesChanged = false;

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

void setThreadName(std::string name)
{
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    g_threadNames[tid()] = std::move(name);
    g_threadNamesChanged = true;
}

void setDefaultThreadName(const char* name)
{
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    if (g_threadNames.emplace(tid(), name).second) g_threadNamesChanged = true;
}

// Strong definition of the hook called by the threads of ThreadPool and TaskPool.
void onWorkerThreadStarted(const char* role, std::size_t index)
{
    setThreadName(std::string(role) + '-' + std::to_string(index + 1));
}

std::string serializeThreadNames()
{
    std::string out = R"({"type":"threads","names":{)";
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    bool first = true;
    for (const auto& [id, name] : g_threadNames) {
        if (! first) out += ',';
        first = false;
        out += '"' + std::to_string(id) + "\":";
        appendJsonText(out, name);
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
