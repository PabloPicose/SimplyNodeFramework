#pragma once

#include <cstdint>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <condition_variable>
#include <mutex>
#endif

namespace snf {

class EpollPoller
{
public:
    struct Event {
        int fd = -1;
        std::uint32_t events = 0;
        std::uint32_t tag = 0;  // as given to the addOrUpdate() in force
    };

    EpollPoller();
    ~EpollPoller();

    void addOrUpdate(int fd, std::uint32_t events, std::uint32_t tag = 0);
    void remove(int fd);
    void wakeUp();
    std::vector<Event> wait(int timeoutMs);

private:
    void drainWakeupFd();

private:
    int m_epollFd = -1;
    int m_wakeupFd = -1;
#ifdef __EMSCRIPTEN__
    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_wakeupPending = false;
#endif
};

}  // namespace snf
