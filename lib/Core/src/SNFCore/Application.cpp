#include "SNFCore/Application.h"

#include "ConsoleLogSink.h"
#include "Logger.h"

#if !defined(SNF_PLATFORM_WEB)
#include <fcntl.h>
#include <signal.h>
#include <sys/epoll.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "CommandLineParser.h"
#include "EventLoop.h"
#include "Node.h"
#include "NodePtr.h"
#include "ProfilerHooks.h"
#include "TaskPool.h"
#include "ThreadPool.h"

// Weak no-op fallbacks for the profiler integration points.
// When SNFProfiler is NOT linked these are the actual definitions (no-ops).
// When SNFProfiler IS linked its translation unit provides strong overrides
// that replace these — the linker picks the strong symbol automatically.
namespace snf::profiler::detail {
    __attribute__((weak)) void init() {}
    __attribute__((weak)) void shutdown() {}
    __attribute__((weak)) void disableMemoryTracker() {}
    __attribute__((weak)) void onWorkerThreadStarted(const char*, std::size_t) {}
    __attribute__((weak)) void onTimerBegin() {}
    __attribute__((weak)) void onTimerEnd() {}
    __attribute__((weak)) std::uint64_t taskQueued() { return 0; }
    __attribute__((weak)) void onTaskBegin(std::uint64_t) {}
    __attribute__((weak)) void onTaskEnd() {}
}

namespace snf {

#if ! defined(SNF_PLATFORM_WEB)
namespace {

// Lock-free atomics, the only state a signal handler may share.
std::atomic<int> g_signalPipe{-1};
std::atomic<int> g_runningHandlers{0};

void writeSignalToPipe(int number)
{
    const int savedErrno = errno;
    ++g_runningHandlers;
    const int fd = g_signalPipe.load();
    if (fd >= 0) {
        const auto byte = static_cast<unsigned char>(number);
        // A full pipe already has signals waiting to be read.
        [[maybe_unused]] const ssize_t written = ::write(fd, &byte, 1);
    }
    --g_runningHandlers;
    errno = savedErrno;
}

}  // namespace

struct Application::UnixSignals {
    int pipe[2] = {-1, -1};
    std::vector<std::pair<int, struct sigaction>> previous;
};
#else
struct Application::UnixSignals {
};
#endif

Application* Application::m_instance = nullptr;

Application::Application(int argc, char** argv)
    : m_threadId(std::this_thread::get_id()),
      m_argc(argc),
      m_argv(argv),
      m_unixSignal(std::make_unique<Signal<int>>()),
      unixSignal(*m_unixSignal)
{
    if (m_instance) {
        throw std::runtime_error("Only one instance of Application is allowed");
    } else {
        m_instance = this;
    }
    // Construct and start the central logger before anything else so that
    // nodes created during construction can already emit log messages.
    m_logger = std::make_unique<Logger>();
    m_logger->addSink(std::make_shared<ConsoleLogSink>());
    m_logger->start();
    // Eagerly create the main-thread EventLoop so it is always available.
    getOrCreateCurrentThreadEventLoop();
    m_threadPool = std::make_unique<ThreadPool>();
    m_taskPool = std::make_unique<TaskPool>();
    snf::profiler::detail::init();
}

Application::~Application()
{
    // First, so that a second signal can still end a slow shutdown.
    restoreUnixSignals();
    // Tasks may still post to EventLoops or emit to nodes, so the TaskPool
    // drains and joins first, while the loops and the logger still exist.
    // Shut down before reset(): while draining, tasks still find the global pools and get a refusal from them.
    m_taskPool->shutdown();
    m_taskPool.reset();
    m_threadPool->shutdown();
    m_threadPool.reset();
    snf::profiler::detail::shutdown();
    // Stop the logger after the thread pool so that pool tasks can still log,
    // but before clearing the event loops.
    m_logger->stop();
    // Clearing the event-loops map destroys each EventLoop, whose destructor
    // deletes its root nodes (and their subtrees) in the correct owner thread.
    m_eventLoops.clear();
    // Stop memory tracking last, so that it covers the whole shutdown.
    snf::profiler::detail::disableMemoryTracker();
    m_instance = nullptr;
}

bool Application::watchUnixSignals(const std::vector<int>& numbers)
{
#if defined(SNF_PLATFORM_WEB)
    static_cast<void>(numbers);
    return false;
#else
    if (! m_unixSignals) {
        auto signals = std::make_unique<UnixSignals>();
        if (::pipe2(signals->pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
            return false;
        }
        const int readEnd = signals->pipe[0];
        try {
            mainEventLoop()->registerIO(readEnd, EPOLLIN, [this, readEnd](std::uint32_t) {
                unsigned char number = 0;
                // One per pass: the loop calls again while there are more, and a slot may stop watching.
                if (::read(readEnd, &number, 1) == 1) {
                    m_unixSignal->emit(number);
                }
            });
        } catch (const std::system_error&) {
            ::close(signals->pipe[0]);
            ::close(signals->pipe[1]);
            return false;
        }
        g_signalPipe.store(signals->pipe[1]);
        m_unixSignals = std::move(signals);
    }

    bool allWatched = true;
    for (const int number : numbers) {
        const auto& previous = m_unixSignals->previous;
        if (std::any_of(
                previous.begin(), previous.end(), [number](const auto& entry) { return entry.first == number; })) {
            continue;
        }

        struct sigaction action = {};
        action.sa_handler = writeSignalToPipe;
        action.sa_flags = SA_RESTART;
        sigemptyset(&action.sa_mask);
        struct sigaction old = {};
        if (::sigaction(number, &action, &old) != 0) {
            allWatched = false;
            continue;
        }
        m_unixSignals->previous.emplace_back(number, old);
    }
    return allWatched;
#endif
}

void Application::restoreUnixSignals()
{
#if ! defined(SNF_PLATFORM_WEB)
    if (! m_unixSignals) {
        return;
    }
    for (const auto& [number, previous] : m_unixSignals->previous) {
        ::sigaction(number, &previous, nullptr);
    }
    g_signalPipe.store(-1);
    // A handler on another thread may still be writing.
    while (g_runningHandlers.load() != 0) {
        std::this_thread::yield();
    }
    mainEventLoop()->unregisterIO(m_unixSignals->pipe[0]);
    ::close(m_unixSignals->pipe[0]);
    ::close(m_unixSignals->pipe[1]);
    m_unixSignals.reset();
#endif
}

std::string Application::getFullExecutablePath() const
{
#if defined(SNF_PLATFORM_WEB)
    // No /proc filesystem in WebAssembly.
    return {};
#else
    constexpr size_t PATH_MAX = 4096;
    // linux
    char result[PATH_MAX];
    ssize_t count = readlink("/proc/self/exe", result, PATH_MAX);
    return (count != -1) ? std::string(result, count) : std::string();
#endif
}

Application* Application::instance() { return m_instance; }

std::thread::id Application::threadId() { return std::this_thread::get_id(); }

void Application::loopOnce()
{
    if (EventLoop* loop = mainEventLoop()) {
        loop->runPendingWork();
    }
}

int Application::run()
{
    RunLoopDriver driver;
    {
        std::lock_guard<std::mutex> lock(m_runLoopDriverMutex);
        driver = m_runLoopDriver;
    }
    if (driver) {
        return driver();
    }

    if (EventLoop* loop = mainEventLoop()) {
        loop->run();
    }
    return 0;
}

void Application::quit()
{
    m_quit = true;
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    for (auto& [threadId, loop] : m_eventLoops) {
        // A retired loop is stopped anyway: its thread id may now belong to another thread.
        if (loop->m_stopsOnQuit || loop->isRetired()) {
            loop->stop();
        }
    }
}

std::size_t Application::getRootNodesCount() const
{
    if (EventLoop* loop = mainEventLoop()) {
        return loop->getRootNodesCount();
    }
    return 0;
}

Node* Application::getRootNode(const std::size_t index) const
{
    if (EventLoop* loop = mainEventLoop()) {
        return loop->getRootNode(index);
    }
    return nullptr;
}

std::size_t Application::aliveNodeShardIndex(Node* node) const noexcept
{
    return std::hash<Node*>{}(node) % kAliveNodeShardCount;
}

bool Application::isNodeAlive(Node* node, std::uint64_t generation) const
{
    const std::size_t idx = aliveNodeShardIndex(node);
    const AliveNodeShard& shard = m_aliveNodeShards[idx];
    std::shared_lock<std::shared_mutex> lock(shard.mutex);
    auto it = shard.nodes.find(node);
    if (it == shard.nodes.cend()) {
        return false;
    }
    return it->second.generation == generation;
}

bool Application::isNodeMarkedToDelete(Node* node, std::uint64_t generation) const
{
    const std::size_t idx = aliveNodeShardIndex(node);
    const AliveNodeShard& shard = m_aliveNodeShards[idx];
    std::shared_lock<std::shared_mutex> lock(shard.mutex);
    auto it = shard.nodes.find(node);
    if (it == shard.nodes.cend()) {
        return true;
    }
    if (it->second.generation != generation) {
        return true;
    }
    return it->second.markedForDelete;
}

size_t Application::getRootNodesToDeleteCount() const
{
    if (EventLoop* loop = mainEventLoop()) {
        return loop->getRootNodesToDeleteCount();
    }
    return 0;
}

size_t Application::getAliveNodesCount() const
{
    size_t count = 0;
    for (const AliveNodeShard& shard : m_aliveNodeShards) {
        std::shared_lock<std::shared_mutex> lock(shard.mutex);
        count += shard.nodes.size();
    }
    return count;
}

size_t Application::getAliveNodesToDeleteCount() const
{
    size_t count = 0;
    for (const AliveNodeShard& shard : m_aliveNodeShards) {
        std::shared_lock<std::shared_mutex> lock(shard.mutex);
        for (const auto& [node, entry] : shard.nodes) {
            if (entry.markedForDelete) {
                ++count;
            }
        }
    }
    return count;
}

void Application::setApplicationVersion(const std::string& version) { m_version = version; }

CommandLineParser& Application::getCommandLineParser()
{
    if (!m_commandLineParser) {
        m_commandLineParser = std::make_unique<CommandLineParser>();
    }
    return *m_commandLineParser;
}

std::list<std::string> Application::getArguments() const
{
    std::list<std::string> output;
    for (int i = 0; i < m_argc; ++i) {
        std::string arg = m_argv[i];
        output.push_back(arg);
    }
    return output;
}

EventLoop* Application::mainEventLoop() const
{
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    auto it = m_eventLoops.find(m_threadId);
    if (it == m_eventLoops.end()) {
        return nullptr;
    }
    return it->second.get();
}

EventLoop* Application::getOrCreateCurrentThreadEventLoop()
{
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    return currentThreadEventLoopLocked();
}

EventLoop* Application::claimWorkerEventLoop(bool stopsOnQuit)
{
    // Under the same lock as the creation, so that quit() never sees the loop half configured.
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    EventLoop* loop = currentThreadEventLoopLocked();
    loop->m_stopsOnQuit = stopsOnQuit;
    loop->m_retired.store(false, std::memory_order_release);
    return loop;
}

EventLoop* Application::currentThreadEventLoopLocked()
{
    const std::thread::id currentThreadId = Application::threadId();
    auto it = m_eventLoops.find(currentThreadId);
    if (it != m_eventLoops.end()) {
        return it->second.get();
    }

    auto [newIt, inserted] = m_eventLoops.emplace(currentThreadId, std::make_unique<EventLoop>());
    if (! inserted) {
        throw std::runtime_error("Could not create EventLoop for thread");
    }
    return newIt->second.get();
}

EventLoop* Application::getEventLoopByThreadId(std::thread::id threadId) const
{
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    auto it = m_eventLoops.find(threadId);
    if (it == m_eventLoops.end()) {
        return nullptr;
    }
    return it->second.get();
}

size_t Application::getEventLoopCount() const
{
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    return m_eventLoops.size();
}

void Application::pushRootNodeDeleteLater(Node* node)
{
    if (EventLoop* loop = mainEventLoop()) {
        loop->enqueueDelete(node);
    }
}

void Application::registerAliveNode(Node* node)
{
    const std::size_t idx = aliveNodeShardIndex(node);
    AliveNodeShard& shard = m_aliveNodeShards[idx];
    std::unique_lock<std::shared_mutex> lock(shard.mutex);
    shard.nodes[node] = NodeEntry{node->generation(), false};
}

void Application::markToDelete(Node* node)
{
    const std::size_t idx = aliveNodeShardIndex(node);
    AliveNodeShard& shard = m_aliveNodeShards[idx];
    std::unique_lock<std::shared_mutex> lock(shard.mutex);
    auto it = shard.nodes.find(node);
    if (it == shard.nodes.cend()) {
        throw std::runtime_error("Node not found in the alive nodes");
    }
    it->second.markedForDelete = true;
}

void Application::unregisterAliveNode(Node* node)
{
    const std::size_t idx = aliveNodeShardIndex(node);
    AliveNodeShard& shard = m_aliveNodeShards[idx];
    std::unique_lock<std::shared_mutex> lock(shard.mutex);
    if (shard.nodes.find(node) == shard.nodes.cend()) {
        throw std::runtime_error("Node not found in the alive nodes");
    }
    shard.nodes.erase(node);
}

bool Application::allEventLoopsIdle() const
{
    std::lock_guard<std::mutex> lock(m_eventLoopsMutex);
    for (const auto& [threadId, loop] : m_eventLoops) {
        if (loop->hasPendingWork()) {
            return false;
        }
    }
    return true;
}

ThreadPool* Application::threadPool() const
{
    return m_threadPool.get();
}

TaskPool* Application::taskPool() const { return m_taskPool.get(); }

void Application::setRunLoopDriver(void* owner, RunLoopDriver driver)
{
    if (! owner) {
        throw std::invalid_argument("Run loop driver owner must not be null");
    }
    if (! driver) {
        throw std::invalid_argument("Run loop driver must not be empty");
    }

    std::lock_guard<std::mutex> lock(m_runLoopDriverMutex);
    if (m_runLoopDriverOwner && m_runLoopDriverOwner != owner) {
        throw std::runtime_error("Only one Application run loop driver can be registered");
    }

    m_runLoopDriverOwner = owner;
    m_runLoopDriver = std::move(driver);
}

void Application::clearRunLoopDriver(void* owner)
{
    std::lock_guard<std::mutex> lock(m_runLoopDriverMutex);
    if (m_runLoopDriverOwner == owner) {
        m_runLoopDriver = nullptr;
        m_runLoopDriverOwner = nullptr;
    }
}

Logger& Application::logger()
{
    return *m_logger;
}

}  // namespace snf
