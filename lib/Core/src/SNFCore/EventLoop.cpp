#include "EventLoop.h"

#include <SNFCore/Node.h>
#include <SNFCore/NodePtr.h>
#include <SNFCore/TimeLapse.h>
#include <SNFCore/Timer.h>
#include <SNFCore/EpollPoller.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace snf::profiler::detail {
    // Weak no-ops used by EventLoop when SNFProfiler is not linked.
    // The profiler library provides strong overrides that emit trace events.
    __attribute__((weak)) void onEventLoopProcessingBegin() {}
    __attribute__((weak)) void onEventLoopProcessingEnd() {}
}

namespace snf {

EventLoop::EventLoop()
    : m_ioPoller(std::make_unique<EpollPoller>()), m_owner(std::this_thread::get_id()), m_timeLapse(new TimeLapse)
{
}

EventLoop::~EventLoop()
{
    stopIoThread();
    delete m_timeLapse;
    m_timeLapse = nullptr;

    // Destroy root nodes owned by this loop. Iterate a copy because
    // ~Node() calls removeRootNode(), which mutates m_rootNodes.
    const std::vector<Node*> roots = [this] {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_rootNodes;
    }();
    for (Node* node : roots) {
        if (snf::NodePtr nodePtr(node); nodePtr) {
            delete node;
        }
    }
}

bool EventLoop::isInThisThread() const noexcept { return std::this_thread::get_id() == m_owner; }

std::thread::id EventLoop::ownerThreadId() const noexcept { return m_owner; }

bool EventLoop::isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }

void EventLoop::retire() noexcept { m_retired.store(true, std::memory_order_release); }

bool EventLoop::isRetired() const noexcept { return m_retired.load(std::memory_order_acquire); }

void EventLoop::enqueueDelete(Node* node)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // Idempotent: prevent the same node from appearing in the queue twice.
        // This covers the case where deleteLater() is called more than once on
        // the same node. Without this guard, the second processing attempt would
        // construct NodePtr(node) on already-freed memory.
        for (const Node* queued : m_nodesToDelete) {
            if (queued == node) {
                return;
            }
        }
        m_nodesToDelete.push_back(node);
    }
    m_condition.notify_one();
}

void EventLoop::addNode(Node* node)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_nodes.push_back(node);
}

void EventLoop::removeNode(Node* node)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_nodes.erase(std::remove(m_nodes.begin(), m_nodes.end(), node), m_nodes.end());
}

void EventLoop::addRootNode(Node* node)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_rootNodes.push_back(node);
    }
    m_condition.notify_one();
}

void EventLoop::removeRootNode(Node* node)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rootNodes.erase(std::remove(m_rootNodes.begin(), m_rootNodes.end(), node), m_rootNodes.end());
}

std::size_t EventLoop::getRootNodesCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_rootNodes.size();
}

Node* EventLoop::getRootNode(std::size_t index) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (index >= m_rootNodes.size()) {
        return nullptr;
    }
    return m_rootNodes[index];
}

std::size_t EventLoop::getRootNodesToDeleteCount() const { return pendingDeleteCount(); }

void EventLoop::run()
{
    // m_stop is NOT reset here: a stop() issued from another thread before this
    // thread reaches run() must not be lost (otherwise the loop could block
    // forever). The request is consumed when run() returns, so the loop can be
    // run again afterwards.
    m_running.store(true, std::memory_order_release);
    for (;;) {

        // ── Active processing phase (measured by the profiler) ────────────
        snf::profiler::detail::onEventLoopProcessingBegin();
        m_timeLapse->start();

        // Drain task queue.
        Task task;
        while (popNextTask(task)) {
            task();
            m_timeLapse->touch();
        }

        // Drain deferred deletes.
        for (Node* node : takePendingDeletes()) {
            NodePtr nodePtr(node);
            if (nodePtr) {
                delete node;
                m_timeLapse->touch();
            }
        }

        dispatchDueTimers();

        for (ReadyIOEntry& readyIO : takeReadyIO()) {
            if (readyIO.callback) {
                readyIO.callback(readyIO.events);
                m_timeLapse->touch();
            }
            markReadyIOHandled(readyIO.fd);
        }

        // Tick all root nodes.
        std::vector<Node*> roots;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            roots = m_rootNodes;
        }
        for (Node* node : roots) {
            node->run();
            m_timeLapse->touch();
        }

        // ── End of active processing phase ───────────────────────────────
        m_timeLapse->stop();
        snf::profiler::detail::onEventLoopProcessingEnd();

        // Block until there is work, a timer deadline, or a stop request.
        // File-descriptor readiness is handled by the dedicated I/O thread,
        // which posts tasks back to this owner loop.
        bool stopRequested = false;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_stop) {
                stopRequested = true;
                m_stop = false;
            } else {
                std::chrono::steady_clock::time_point nextDeadline;
                if (m_manualTime.load()) {
                    // The deadlines are not in real time: only queued work can wake the loop.
                    m_condition.wait(lock, [this]() {
                        return m_stop || ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_readyIO.empty();
                    });
                } else if (nextTimerDeadlineLocked(nextDeadline)) {
                    m_condition.wait_until(lock, nextDeadline, [this]() {
                        return m_stop || ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_readyIO.empty();
                    });
                } else {
                    // A timer may be added from another thread between the
                    // nextTimerDeadlineLocked check and this wait.  Include
                    // !m_timers.empty() in the predicate so that the notify_one()
                    // inside scheduleTimer() breaks us out — the next iteration will
                    // then use wait_until with the proper deadline.
                    m_condition.wait(lock, [this]() {
                        return m_stop || ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_readyIO.empty() || ! m_timers.empty();
                    });
                }
                stopRequested = m_stop;
                m_stop = false;
            }
        }

        if (stopRequested) {
            break;
        }
    }
    m_running.store(false, std::memory_order_release);
}

void EventLoop::stop()
{
    // Wake the loop while still holding m_mutex. As soon as the owner thread
    // can observe m_stop it may leave run() and destroy this EventLoop (e.g. a
    // ThreadPool worker with a standalone loop), so nothing in this object may
    // be touched after the lock is released.
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stop = true;
    m_ioPoller->wakeUp();
    m_condition.notify_all();
}

void EventLoop::runPendingWork()
{
    snf::profiler::detail::onEventLoopProcessingBegin();
    m_timeLapse->start();

    // Drain task queue.
    Task task;
    while (popNextTask(task)) {
        task();
        m_timeLapse->touch();
    }

    // Drain deferred deletes.
    for (Node* node : takePendingDeletes()) {
        NodePtr nodePtr(node);
        if (nodePtr) {
            delete node;
            m_timeLapse->touch();
        }
    }

    // Fire any timers whose deadline has passed.
    dispatchDueTimers();

    // Deliver I/O callbacks posted by the dedicated I/O thread.
    for (ReadyIOEntry& readyIO : takeReadyIO()) {
        if (readyIO.callback) {
            readyIO.callback(readyIO.events);
            m_timeLapse->touch();
        }
        markReadyIOHandled(readyIO.fd);
    }

    // Tick all root nodes.
    std::vector<Node*> roots;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        roots = m_rootNodes;
    }
    for (Node* node : roots) {
        node->run();
        m_timeLapse->touch();
    }

    m_timeLapse->stop();
    snf::profiler::detail::onEventLoopProcessingEnd();
}

void EventLoop::post(EventLoop::Task t)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_tasks.push(std::move(t));
    }
    m_condition.notify_one();
}

std::size_t EventLoop::pendingDeleteCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_nodesToDelete.size();
}

std::size_t EventLoop::registeredNodesCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_nodes.size();
}

std::size_t EventLoop::activeTimerCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_timers.size();
}

std::uint64_t EventLoop::lastActivityAgeNanoseconds() const
{
    return m_timeLapse ? m_timeLapse->ageNanoseconds() : 0;
}

std::uint64_t EventLoop::lastIterationDurationNanoseconds() const
{
    return m_timeLapse ? m_timeLapse->lastDurationNanoseconds() : 0;
}

void EventLoop::scheduleTimer(Timer* timer, std::chrono::steady_clock::time_point deadline, std::uint64_t generation)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_timers.erase(
            std::remove_if(
                m_timers.begin(), m_timers.end(), [timer](const TimerEntry& entry) { return entry.timer == timer; }),
            m_timers.end());
        m_timers.push_back(TimerEntry{timer, deadline, generation});
    }
    m_condition.notify_one();
}

void EventLoop::cancelTimer(Timer* timer)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_timers.erase(
            std::remove_if(
                m_timers.begin(), m_timers.end(), [timer](const TimerEntry& entry) { return entry.timer == timer; }),
            m_timers.end());
    }
    m_condition.notify_one();
}

std::chrono::steady_clock::time_point EventLoop::now() const
{
    using Clock = std::chrono::steady_clock;
    if (! m_manualTime.load()) {
        return Clock::now();
    }
    return Clock::time_point(Clock::duration(m_manualNow.load()));
}

void EventLoop::enableManualTime()
{
    if (m_manualTime.load()) {
        return;
    }
    m_manualNow.store(std::chrono::steady_clock::now().time_since_epoch().count());
    m_manualTime.store(true);
    m_condition.notify_one();
}

void EventLoop::advanceTime(std::chrono::milliseconds delay)
{
    using Clock = std::chrono::steady_clock;
    if (! m_manualTime.load()) {
        return;
    }
    drainQueuedWork();
    const Clock::time_point target = now() + delay;
    while (now() < target) {
        Clock::time_point next = target;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            Clock::time_point deadline;
            if (nextTimerDeadlineLocked(deadline)) {
                // At least 1 ms per step, so a timer with a zero interval cannot hold the time.
                next = std::min(target, std::max<Clock::time_point>(deadline, now() + std::chrono::milliseconds(1)));
            }
        }
        m_manualNow.store(next.time_since_epoch().count());
        drainQueuedWork();
    }
    // A zero-interval single shot started at the last instant is due but has not fired. The passes are bounded for a
    // callback that starts a new one every time.
    constexpr int maxPasses = 1000;
    for (int pass = 0; pass < maxPasses && hasDueSingleShotTimer(); ++pass) {
        drainQueuedWork();
    }
}

bool EventLoop::hasDueSingleShotTimer() const
{
    const std::chrono::steady_clock::time_point time = now();
    std::lock_guard<std::mutex> lock(m_mutex);
    return std::any_of(m_timers.begin(), m_timers.end(), [time](const TimerEntry& entry) {
        return entry.deadline <= time && entry.timer->isSingleShot();
    });
}

bool EventLoop::hasQueuedWork() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return ! m_tasks.empty() || ! m_nodesToDelete.empty();
}

void EventLoop::drainQueuedWork()
{
    do {
        runPendingWork();
    } while (hasQueuedWork());
}

void EventLoop::registerIO(int fd, std::uint32_t events, std::function<void(std::uint32_t)> callback)
{
    if (fd < 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_ioWatches[fd] = IOWatchEntry{events, std::move(callback), false};
    }

    m_ioPoller->addOrUpdate(fd, events);
    m_ioPoller->wakeUp();
    ensureIoThreadRunning();
}

void EventLoop::modifyIO(int fd, std::uint32_t events)
{
    if (fd < 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_ioWatches.find(fd);
        if (it == m_ioWatches.end()) {
            return;
        }
        it->second.events = events;
    }

    m_ioPoller->addOrUpdate(fd, events);
    m_ioPoller->wakeUp();
}

void EventLoop::unregisterIO(int fd)
{
    if (fd < 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_ioWatches.find(fd);
        if (it == m_ioWatches.end()) {
            return;
        }
        m_ioWatches.erase(it);
        m_readyIO.erase(std::remove_if(m_readyIO.begin(),
                                       m_readyIO.end(),
                                       [fd](const ReadyIOEntry& entry) { return entry.fd == fd; }),
                        m_readyIO.end());
    }

    m_ioPoller->remove(fd);
    m_ioPoller->wakeUp();
}

bool EventLoop::hasIOWatch(int fd) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_ioWatches.find(fd) != m_ioWatches.end();
}


bool EventLoop::hasPendingWork() const
{
    // Caller must not hold m_mutex.
    std::lock_guard<std::mutex> lock(m_mutex);
    return ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_timers.empty() || ! m_ioWatches.empty()
        || ! m_readyIO.empty();
}

bool EventLoop::hasPendingWorkLocked() const
{
    // Caller must hold m_mutex.
    return ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_timers.empty() || ! m_ioWatches.empty()
        || ! m_readyIO.empty();
}

bool EventLoop::popNextTask(Task& task)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_tasks.empty()) {
        return false;
    }

    task = std::move(m_tasks.front());
    m_tasks.pop();
    return true;
}

std::vector<Node*> EventLoop::takePendingDeletes()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<Node*> nodesToDelete;
    nodesToDelete.swap(m_nodesToDelete);
    return nodesToDelete;
}

bool EventLoop::nextTimerDeadlineLocked(std::chrono::steady_clock::time_point& deadline) const
{
    if (m_timers.empty()) {
        return false;
    }

    const auto it =
        std::min_element(m_timers.begin(), m_timers.end(), [](const TimerEntry& lhs, const TimerEntry& rhs) {
            return lhs.deadline < rhs.deadline;
        });
    deadline = it->deadline;
    return true;
}

std::vector<EventLoop::TimerEntry> EventLoop::takeDueTimers(std::chrono::steady_clock::time_point now)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<TimerEntry> dueTimers;
    auto it = m_timers.begin();
    while (it != m_timers.end()) {
        if (it->deadline <= now) {
            dueTimers.push_back(*it);
            it = m_timers.erase(it);
            continue;
        }
        ++it;
    }
    return dueTimers;
}

void EventLoop::dispatchDueTimers()
{
    const std::vector<TimerEntry> dueTimers = takeDueTimers(now());
    // A timeout may destroy or move another timer of the same pass: track them all before the first one runs.
    std::vector<NodePtr<Timer>> timers;
    timers.reserve(dueTimers.size());
    for (const TimerEntry& entry : dueTimers) {
        timers.emplace_back(entry.timer);
    }

    for (std::size_t i = 0; i < timers.size(); ++i) {
        // A timer that moved away is already re-armed by its new owner.
        if (timers[i] && timers[i].ownerExecutor() == this) {
            timers[i]->dispatchTimeout(dueTimers[i].generation);
            m_timeLapse->touch();
        }
    }
}

std::vector<EventLoop::ReadyIOEntry> EventLoop::takeReadyIO()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<ReadyIOEntry> ready;
    ready.swap(m_readyIO);
    return ready;
}

void EventLoop::markReadyIOHandled(int fd)
{
    if (fd < 0) {
        return;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_ioWatches.find(fd);
    if (it != m_ioWatches.end()) {
        it->second.queued = false;
    }
}

void EventLoop::ensureIoThreadRunning()
{
#if !defined(SNF_PLATFORM_WEB)
    bool shouldStart = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (! m_ioThreadStarted) {
            m_ioThreadStarted = true;
            m_ioThreadStop.store(false);
            shouldStart = true;
        }
    }

    if (shouldStart) {
        m_ioThread = std::thread([this]() { ioThreadMain(); });
    }
#endif
}

void EventLoop::stopIoThread()
{
#if !defined(SNF_PLATFORM_WEB)
    m_ioThreadStop.store(true);
    if (m_ioPoller) {
        m_ioPoller->wakeUp();
    }

    if (m_ioThread.joinable() && m_ioThread.get_id() != std::this_thread::get_id()) {
        m_ioThread.join();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_ioThreadStarted = false;
    }
#endif
}

void EventLoop::ioThreadMain()
{
#if !defined(SNF_PLATFORM_WEB)
    while (! m_ioThreadStop.load()) {
        const std::vector<EpollPoller::Event> nativeEvents = m_ioPoller->wait(-1);
        if (nativeEvents.empty()) {
            continue;
        }

        bool queuedWork = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const EpollPoller::Event& event : nativeEvents) {
                auto it = m_ioWatches.find(event.fd);
                if (it == m_ioWatches.end() || it->second.queued) {
                    continue;
                }

                it->second.queued = true;
                m_readyIO.push_back(ReadyIOEntry{event.fd, event.events, it->second.callback});
                queuedWork = true;
            }
        }

        if (queuedWork) {
            m_condition.notify_one();
        }
    }
#endif
}

}  // namespace snf
