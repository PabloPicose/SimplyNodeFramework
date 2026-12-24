#pragma once

/**
 * @file AsyncResult.h
 * @brief A value that arrives later, with continuations run inside a node's owner.
 * @ingroup SNFCore_Signals
 */

#include <SNFCore/Connection.h>
#include <SNFCore/NodePtr.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace snf {

template <typename V>
class AsyncResult;
template <typename V>
class AsyncPromise;

namespace detail {

struct AsyncVoid {
};

template <typename V>
using AsyncStored = std::conditional_t<std::is_void_v<V>, AsyncVoid, V>;

template <typename V>
struct AsyncState {
    using Stored = AsyncStored<V>;
    using Consumer = std::function<void(std::shared_ptr<Stored>)>;

    std::mutex mutex;
    std::shared_ptr<Stored> value;  ///< Held only while there is no consumer.
    Consumer consumer;              ///< Held only while there is no value.
    bool resolved = false;
    bool consumed = false;
};

template <typename T>
struct AsyncUnwrap {
    using Type = T;
    static constexpr bool isAsync = false;
};

template <typename T>
struct AsyncUnwrap<AsyncResult<T>> {
    using Type = T;
    static constexpr bool isAsync = true;
};

template <typename Func, typename V>
struct AsyncInvoke {
    using Type = std::invoke_result_t<Func&, V>;
};

template <typename Func>
struct AsyncInvoke<Func, void> {
    using Type = std::invoke_result_t<Func&>;
};

}  // namespace detail

/**
 * @class AsyncResult
 * @ingroup SNFCore_Signals
 * @brief A value that arrives later. Add the continuation with then().
 *
 * @code
 * pool.submit(firstQuery)
 *     .then(this, [&pool](snf::SqlPoolResult<int> id) { return pool.submit(secondQuery(id)); })
 *     .then(this, [this](snf::SqlPoolResult<Rows> rows) { show(rows); });
 * @endcode
 *
 * A result takes one continuation, so the value is moved into it. Errors are
 * part of the value: they do not skip steps.
 *
 * Whatever a continuation captures by reference must live as long as its
 * context node. For example, a captured SqlConnectionPool must outlive the
 * context, or be owned by it.
 *
 * @tparam V Type of the value; may be `void` or move-only.
 */
template <typename V>
class AsyncResult
{
public:
    AsyncResult(AsyncResult&&) noexcept = default;
    AsyncResult& operator=(AsyncResult&&) noexcept = default;
    AsyncResult(const AsyncResult&) = delete;
    AsyncResult& operator=(const AsyncResult&) = delete;

    /**
     * @brief Runs @p continuation inside the owner of @p context once the value is there.
     *
     * It never runs inside this call, even if the value is already there.
     * If @p context is destroyed first, or is null, neither this continuation
     * nor any chained after it runs. An exception thrown by the continuation
     * is not caught, as in a slot, and ends the chain.
     *
     * @param context      Node that must be alive during this call.
     * @param continuation `R(V)`, or `R()` if V is `void`.
     * @return The result of @p continuation. If R is an `AsyncResult<U>`, an
     *         `AsyncResult<U>` that gets its value.
     * @throws std::logic_error if this result already has a continuation.
     */
    template <typename Context, typename Func>
    auto then(Context* context, Func continuation) &&
    {
        using R = typename detail::AsyncInvoke<Func, V>::Type;
        using U = typename detail::AsyncUnwrap<R>::Type;

        AsyncPromise<U> next;
        AsyncResult<U> chained = next.result();

        std::move(*this).subscribe([receiver = NodePtr<Context>(context),
                                    callable = std::make_shared<Func>(std::move(continuation)),
                                    next](std::shared_ptr<Stored> value) {
            Executor* owner = receiver.ownerExecutor();
            if (owner == nullptr || ! detail::canInvokeReceiver(receiver)) {
                return;
            }
            std::function<void()> task = [receiver,
                                          callable,
                                          next,
                                          value = std::move(value),
                                          queuedAt = detail::slotQueued()]() {
                if (! detail::canInvokeReceiver(receiver)) {
                    return;  // marked for deletion since it was queued
                }
                const detail::SlotScope profiled(queuedAt);
                const auto invoke = [&]() -> R {
                    if constexpr (std::is_void_v<V>) {
                        return (*callable)();
                    } else {
                        return (*callable)(std::move(*value));
                    }
                };

                if constexpr (detail::AsyncUnwrap<R>::isAsync) {
                    invoke().subscribe(
                        [next](std::shared_ptr<detail::AsyncStored<U>> inner) { next.deliver(std::move(inner)); });
                } else if constexpr (std::is_void_v<R>) {
                    invoke();
                    next.resolve();
                } else {
                    next.resolve(invoke());
                }
            };
            detail::deliverToNode(receiver.lifetimeBlock(), std::move(task));
        });

        return chained;
    }

private:
    using State = detail::AsyncState<V>;
    using Stored = typename State::Stored;

    explicit AsyncResult(std::shared_ptr<State> state)
        : m_state(std::move(state))
    {
    }

    // @p consumer runs on the thread that completes the pair value and consumer.
    void subscribe(typename State::Consumer consumer) &&
    {
        const std::shared_ptr<State> state = std::move(m_state);
        if (! state) {
            throw std::logic_error("AsyncResult already has a continuation");
        }

        std::shared_ptr<Stored> value;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->consumed) {
                throw std::logic_error("AsyncResult already has a continuation");
            }
            state->consumed = true;
            if (! state->resolved) {
                state->consumer = std::move(consumer);
                return;
            }
            value = std::move(state->value);
        }
        consumer(std::move(value));
    }

    std::shared_ptr<State> m_state;

    template <typename U>
    friend class AsyncResult;
    template <typename U>
    friend class AsyncPromise;
};

/**
 * @class AsyncPromise
 * @ingroup SNFCore_Signals
 * @brief The producer side of an AsyncResult.
 *
 * Copies share the same value. A promise destroyed without resolve() drops the
 * continuation without running it.
 */
template <typename V>
class AsyncPromise
{
public:
    AsyncPromise()
        : m_state(std::make_shared<State>())
    {
    }

    /** @brief The result that gets the value of this promise. */
    AsyncResult<V> result() const { return AsyncResult<V>(m_state); }

    /**
     * @brief Sets the value, built from @p args (none if V is `void`). Thread-safe.
     *
     * Only the first call counts.
     */
    template <typename... Args>
    void resolve(Args&&... args) const
    {
        deliver(std::make_shared<Stored>(Stored{std::forward<Args>(args)...}));
    }

private:
    using State = detail::AsyncState<V>;
    using Stored = typename State::Stored;

    void deliver(std::shared_ptr<Stored> value) const
    {
        typename State::Consumer consumer;
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            if (m_state->resolved) {
                return;
            }
            m_state->resolved = true;
            if (! m_state->consumer) {
                m_state->value = std::move(value);
                return;
            }
            consumer = std::move(m_state->consumer);
            m_state->consumer = nullptr;
        }
        consumer(std::move(value));
    }

    std::shared_ptr<State> m_state;

    template <typename U>
    friend class AsyncResult;
};

}  // namespace snf
