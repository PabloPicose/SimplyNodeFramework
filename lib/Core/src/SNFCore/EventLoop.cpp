#include "EventLoop.h"

#include <SNFCore/EpollPoller.h>
#include <SNFCore/Node.h>
#include <SNFCore/NodePtr.h>
#include <SNFCore/TimeLapse.h>
#include <SNFCore/Timer.h>

#include <algorithm>
#include <limits>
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
    std::shared_ptr<NodeLifetimeBlock> block = node->lifetimeBlock();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // Idempotent: prevent the same node from appearing in the queue twice.
        // This covers the case where deleteLater() is called more than once on
        // the same node. Compared by lifetime block: a new node may reuse the
        // address of a queued one that was deleted directly.
        for (const detail::PendingDelete& queued : m_nodesToDelete) {
            if (queued.block == block) {
                return;
            }
        }
        m_nodesToDelete.push_back({node, std::move(block)});
        m_ioPoller->wakeUp();
    }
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
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rootNodes.push_back(node);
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
        runPendingWork();

        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (! m_stop) {
                timeoutMs = waitTimeoutMsLocked();
            }
        }

        // Block until fd readiness, a timer deadline or a wakeUp(). The events
        // are discarded here: they are level-triggered, and runPendingWork()
        // collects them again after running tasks and timers, which may have
        // changed the set of watches.
        m_ioPoller->wait(timeoutMs);

        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop) {
            m_stop = false;
            break;
        }
    }
    m_running.store(false, std::memory_order_release);
}

int EventLoop::waitTimeoutMsLocked() const
{
    if (! m_tasks.empty() || ! m_nodesToDelete.empty()) {
        return 0;
    }

    // With manual time the deadlines are not in real time: only I/O and queued work wake the loop.
    std::chrono::steady_clock::time_point deadline;
    if (m_manualTime.load() || ! nextTimerDeadlineLocked(deadline)) {
        return -1;
    }

    // Round up so that the loop never wakes before the deadline.
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    constexpr std::chrono::milliseconds::rep maxTimeout = std::numeric_limits<int>::max();
    return static_cast<int>(std::clamp<std::chrono::milliseconds::rep>(remaining.count(), 0, maxTimeout));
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
}

bool EventLoop::deferUntilTaskEnds(Task task)
{
    if (! isInThisThread() || m_dispatching == 0) {
        return false;
    }
    m_afterTask.push_back(std::move(task));
    return true;
}

// Runs one piece of work, then whatever it left for when it ended.
template <typename Work>
void EventLoop::dispatch(Work&& work)
{
    struct Scope {
        EventLoop& loop;
        ~Scope()
        {
            if (--loop.m_dispatching == 0) {
                std::vector<Task> after;
                after.swap(loop.m_afterTask);
                for (Task& task : after) {
                    task();
                }
            }
        }
    };
    ++m_dispatching;
    const Scope scope{*this};
    work();
}

void EventLoop::runPendingWork()
{
    snf::profiler::detail::onEventLoopProcessingBegin();
    m_timeLapse->start();

    // Drain task queue.
    Task task;
    while (popNextTask(task)) {
        dispatch(task);
        m_timeLapse->touch();
    }

    // Drain deferred deletes.
    for (const detail::PendingDelete& pending : takePendingDeletes()) {
        // A node that moved away is deleted by its new owner.
        // One still in transit is queued again when it arrives.
        if (pending.block->alive.load(std::memory_order_acquire) &&
            pending.block->owner.load(std::memory_order_acquire) == this &&
            ! pending.block->inTransit.load(std::memory_order_acquire)) {
            dispatch([&pending]() { delete pending.node; });
            m_timeLapse->touch();
        }
    }

    // Fire any timers whose deadline has passed.
    dispatch([this]() { dispatchDueTimers(); });

    // Deliver ready I/O.
    for (const ReadyIOEntry& readyIO : pollReadyIO()) {
        std::function<void(std::uint32_t)> callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_ioWatches.find(readyIO.fd);
            // An earlier callback may have removed this watch, or reused the fd.
            if (it == m_ioWatches.end() || it->second.generation != readyIO.generation) {
                continue;
            }
            callback = it->second.callback;
        }
        if (callback) {
            dispatch([&]() { callback(readyIO.events); });
            m_timeLapse->touch();
        }
    }

    // Tick all root nodes.
    std::vector<Node*> roots;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        roots = m_rootNodes;
    }
    for (Node* node : roots) {
        dispatch([node]() { node->run(); });
        m_timeLapse->touch();
    }

    m_timeLapse->stop();
    snf::profiler::detail::onEventLoopProcessingEnd();
}

void EventLoop::post(EventLoop::Task t)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // The loop never sleeps with tasks queued, so only the first one has to
        // wake it. A syscall per post would let a busy producer starve the loop.
        const bool wasEmpty = m_tasks.empty();
        m_tasks.push(std::move(t));
        if (wasEmpty) {
            m_ioPoller->wakeUp();
        }
    }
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
        m_ioPoller->wakeUp();
    }
}

void EventLoop::cancelTimer(Timer* timer)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_timers.erase(
        std::remove_if(
            m_timers.begin(), m_timers.end(), [timer](const TimerEntry& entry) { return entry.timer == timer; }),
        m_timers.end());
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
    m_ioPoller->wakeUp();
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
        m_ioWatches[fd] = IOWatchEntry{events, std::move(callback), ++m_ioGeneration};
    }

    try {
        m_ioPoller->addOrUpdate(fd, events);
    } catch (...) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_ioWatches.erase(fd);
        throw;
    }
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
    }

    m_ioPoller->remove(fd);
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
    return ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_timers.empty() || ! m_ioWatches.empty();
}

bool EventLoop::hasPendingWorkLocked() const
{
    // Caller must hold m_mutex.
    return ! m_tasks.empty() || ! m_nodesToDelete.empty() || ! m_timers.empty() || ! m_ioWatches.empty();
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

std::vector<detail::PendingDelete> EventLoop::takePendingDeletes()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<detail::PendingDelete> nodesToDelete;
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

std::vector<EventLoop::ReadyIOEntry> EventLoop::pollReadyIO()
{
    const std::vector<EpollPoller::Event> nativeEvents = m_ioPoller->wait(0);

    std::vector<ReadyIOEntry> ready;
    ready.reserve(nativeEvents.size());

    std::lock_guard<std::mutex> lock(m_mutex);
    for (const EpollPoller::Event& event : nativeEvents) {
        const auto it = m_ioWatches.find(event.fd);
        if (it != m_ioWatches.end()) {
            ready.push_back(ReadyIOEntry{event.fd, event.events, it->second.generation});
        }
    }
    return ready;
}

}  // namespace snf
