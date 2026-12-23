#pragma once

enum class Syscall {
    Accept,    ///< accept4()
    EpollAdd,  ///< epoll_ctl() with EPOLL_CTL_ADD, the operation that needs memory and counts against max_user_watches
    Pipe,      ///< pipe2()
    Socket,    ///< socket()
};

/**
 * @brief While it lives, every call of one kind in the test executable fails with an error code.
 *
 * Only one at a time. Lowering RLIMIT_NOFILE instead would also leave UBSan without the pipe it
 * checks memory with.
 */
class SyscallFailure
{
public:
    /** @param skipped Calls that still work before the first failure. */
    SyscallFailure(Syscall call, int errorCode, int skipped = 0);
    ~SyscallFailure();

    SyscallFailure(const SyscallFailure&) = delete;
    SyscallFailure& operator=(const SyscallFailure&) = delete;

    /** @brief Calls that failed since the construction. */
    int attempts() const;
};
