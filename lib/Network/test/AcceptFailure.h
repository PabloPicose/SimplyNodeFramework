#pragma once

/**
 * @brief While it lives, every `accept4()` of the test executable fails with an error code.
 *
 * Lowering RLIMIT_NOFILE instead would also leave UBSan without the pipe it checks memory with.
 */
class AcceptFailure
{
public:
    explicit AcceptFailure(int errorCode);
    ~AcceptFailure();

    AcceptFailure(const AcceptFailure&) = delete;
    AcceptFailure& operator=(const AcceptFailure&) = delete;

    /** @brief Calls that failed since the construction. */
    int attempts() const;
};
