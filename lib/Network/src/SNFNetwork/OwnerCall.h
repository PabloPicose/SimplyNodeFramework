#pragma once

/**
 * @file OwnerCall.h
 * @brief Runs a call on a node's owner thread and waits for its result.
 * @internal
 */

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "SNFCore/Executor.h"

namespace snf::detail {

/**
 * @brief Runs @p fn on @p owner's thread and returns what it returns.
 *
 * If the owner does not start @p fn within 2 seconds, @p fn is dropped (it never
 * runs later) and @p fallback is returned. A null @p owner also gives @p fallback.
 * Never call it from the owner's own thread: check `owner->isCurrent()` first.
 */
template <typename T, typename Fn>
T invokeOnOwnerThreadAndWait(Executor* owner, Fn&& fn, T fallback)
{
    if (! owner) {
        return fallback;
    }

    // Shared with the posted task, which may outlive this call: if the owner
    // does not pick the task up in time we return and the task, when it
    // eventually runs, must not touch this stack frame.
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool done = false;
        bool abandoned = false;
        std::optional<T> result;
    };
    auto state = std::make_shared<State>();

    owner->post([state, fn = std::forward<Fn>(fn)]() mutable {
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->abandoned) {
                // The caller already gave up and reported failure.
                return;
            }
            state->started = true;
        }
        T result = fn();
        std::lock_guard<std::mutex> lock(state->mutex);
        state->result = std::move(result);
        state->done = true;
        state->cv.notify_one();
    });

    std::unique_lock<std::mutex> lock(state->mutex);
    if (! state->cv.wait_for(lock, std::chrono::seconds(2), [&]() { return state->started || state->done; })) {
        // Not started in time: drop the request so it is never applied later.
        state->abandoned = true;
        return fallback;
    }
    // Already running on the owner thread: wait for the real result.
    state->cv.wait(lock, [&]() { return state->done; });
    return std::move(*state->result);
}

}  // namespace snf::detail
