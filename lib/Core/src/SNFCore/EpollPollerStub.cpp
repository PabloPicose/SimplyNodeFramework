/**
 * @file EpollPollerStub.cpp
 * @brief WebAssembly/Emscripten stub for EpollPoller.
 *
 * In a WebAssembly context there is no epoll, eventfd, or any blocking
 * kernel I/O multiplexer.  The browser drives its own event loop via
 * emscripten_set_main_loop_arg() (see SNFWidgets::WebApplicationNode).
 *
 * This stub fulfils the EpollPoller contract so that SNFCore compiles
 * cleanly with Emscripten:
 *   - addOrUpdate(), remove(), and drainWakeupFd() are no-ops.
 *   - wait() never reports events. It blocks until wakeUp() or the timeout.
 *
 * Raw file-descriptor I/O registered on an EventLoop (registerIO /
 * modifyIO / unregisterIO) is accepted at the API level but has no
 * effect in web builds.  The intended integration point for per-frame
 * event processing is EventLoop::runPendingWork(), called from within
 * the Emscripten main-loop callback.
 */

#include <chrono>

#include "SNFCore/EpollPoller.h"

namespace snf {

EpollPoller::EpollPoller() = default;

EpollPoller::~EpollPoller() = default;

void EpollPoller::addOrUpdate(int /*fd*/, std::uint32_t /*events*/, std::uint32_t /*tag*/) {}

void EpollPoller::remove(int /*fd*/) {}

void EpollPoller::wakeUp()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_wakeupPending = true;
    }
    m_condition.notify_one();
}

std::vector<EpollPoller::Event> EpollPoller::wait(int timeoutMs)
{
    // A zero timeout is a poll: leave any pending wakeUp() for the blocking wait.
    if (timeoutMs == 0) {
        return {};
    }

    std::unique_lock<std::mutex> lock(m_mutex);
    const auto woken = [this]() { return m_wakeupPending; };
    if (timeoutMs < 0) {
        m_condition.wait(lock, woken);
    } else {
        m_condition.wait_for(lock, std::chrono::milliseconds(timeoutMs), woken);
    }
    m_wakeupPending = false;
    return {};
}

void EpollPoller::drainWakeupFd() {}

}  // namespace snf
