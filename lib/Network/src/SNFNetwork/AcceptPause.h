#pragma once

/**
 * @file AcceptPause.h
 * @brief Stops a server from accepting for a while when the system has no resources.
 * @internal
 */

#include <cerrno>
#include <chrono>
#include <functional>
#include <utility>

#include "SNFCore/Timer.h"

namespace snf::detail {

/**
 * @brief Pause between attempts of `accept4()` while the process or the system is out of resources.
 *
 * The connection stays in the kernel's queue, so a level-triggered watch would report the
 * listening socket again at once. Use it only inside the owner of the server.
 */
class AcceptPause
{
public:
    static constexpr std::chrono::milliseconds kRetryDelay{1000};

    /** @brief Whether @p errorCode, from `accept4()`, lasts until something is released. */
    static bool isNeededFor(int errorCode)
    {
        return errorCode == EMFILE || errorCode == ENFILE || errorCode == ENOBUFS || errorCode == ENOMEM;
    }

    /** @brief Whether the server must not accept now. */
    bool isActive() const { return m_active; }

    /**
     * @brief Starts a pause, after which @p retry runs.
     * @param server Node that owns the timer. Always the same one.
     * @return Whether it is the first pause since `finish()`: the one to report.
     */
    bool begin(Node* server, std::function<void()> retry)
    {
        if (! m_timer) {
            // A child, so that it moves with the server and is deleted with it.
            m_timer = new Timer(server);
            m_timer->setSingleShot(true);
            m_timer->timeout.connect([this, retry = std::move(retry)]() {
                m_active = false;
                retry();
            });
        }
        m_active = true;
        m_timer->start(kRetryDelay);
        return ! std::exchange(m_reported, true);
    }

    /** @brief Resources are back, or the server closes: the next pause is a new one. */
    void finish()
    {
        m_reported = false;
        if (std::exchange(m_active, false)) {
            m_timer->stop();
        }
    }

private:
    Timer* m_timer = nullptr;
    bool m_active = false;
    bool m_reported = false;
};

}  // namespace snf::detail
