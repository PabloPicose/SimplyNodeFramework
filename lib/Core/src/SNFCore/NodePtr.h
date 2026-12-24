#pragma once

/**
 * @file NodePtr.h
 * @brief Generation-tracked safe pointer for Node subclasses.
 * @ingroup SNFCore_Nodes
 */

#include <SNFCore/Executor.h>
#include <SNFCore/Node.h>
#include <SNFCore/NodeLifetimeBlock.h>

#include "NodeRegistry.h"

#include <stdexcept>
#include <type_traits>

namespace snf {

/**
 * @class NodePtr
 * @ingroup SNFCore_Nodes
 * @brief A non-owning, generation-tracked pointer to a `Node` subclass.
 *
 * `NodePtr<T>` stores a raw pointer and the *generation counter* that was
 * assigned to the node at construction time. Before every dereference it
 * asks the `Application` whether the node is still alive and matches the
 * expected generation, preventing use-after-free bugs.
 *
 * A `NodePtr<T>` evaluates to `false` (expired) once the target node has
 * been deleted or its generation has changed.
 *
 * @tparam T A class that derives from `Node`.
 *
 * @code
 * NodePtr<MyNode> ptr(node);
 * if (ptr) {
 *     ptr->doWork(); // safe
 * }
 * @endcode
 */
template <typename T>
class NodePtr
{
    static_assert(std::is_base_of_v<Node, T>, "T must be a subclass of Node");

    T* m_node = nullptr;
    std::shared_ptr<NodeLifetimeBlock> m_block;

public:
    /** @brief Constructs a NodePtr wrapping @p node, sharing its lifetime block.
     *
     * Safe to call even if @p node has already been deleted — the registry
     * lookup never dereferences the raw pointer, eliminating use-after-free.
     */
    explicit NodePtr(T* node)
        : m_node(node)
        , m_block(node ? detail::NodeRegistry::instance().lookup(node) : nullptr)
    {
    }

    ~NodePtr() = default;

    /** @brief Returns the underlying raw pointer without performing a liveness check. */
    T* data() const { return m_node; }

    /** @brief Returns the underlying raw pointer without performing a liveness check. */
    T* get() const { return m_node; }

    /**
     * @brief Returns `true` if the node memory is accessible.
     *
     * Uses a lock-free atomic load on the control block. Does **not** check
     * whether the node is marked for deferred deletion.
     * Use `isMarkedToDelete()` for that check.
     */
    bool isAlive() const
    {
        return m_block && m_block->alive.load(std::memory_order_acquire);
    }

    /**
     * @brief Returns `true` if the node is marked for deferred deletion or
     *        is no longer memory-accessible.
     *
     * Uses lock-free atomic loads on the control block.
     */
    bool isMarkedToDelete() const
    {
        return ! m_block
            || ! m_block->alive.load(std::memory_order_acquire)
            || m_block->markedForDelete.load(std::memory_order_acquire);
    }

    /**
     * @brief Returns the owner Executor recorded in the control block.
     *
     * Lock-free and safe from any thread, even after the node is destroyed
     * (it then returns the last owner). Returns `nullptr` for a null pointer.
     */
    Executor* ownerExecutor() const
    {
        return m_block ? m_block->owner.load(std::memory_order_acquire) : nullptr;
    }

    /** @brief Returns the target's control block, or `nullptr` for a null pointer. */
    const std::shared_ptr<NodeLifetimeBlock>& lifetimeBlock() const { return m_block; }

    /**
     * @brief Returns the owner as an EventLoop, or `nullptr` if the owner is
     *        not an EventLoop (or for a null pointer).
     *
     * Unlike ownerExecutor() this asks the executor itself, so the executor
     * must still exist (EventLoops live as long as the Application).
     */
    EventLoop* ownerEventLoop() const
    {
        Executor* executor = ownerExecutor();
        return executor ? executor->eventLoop() : nullptr;
    }

    /**
     * @brief Dereferences the pointer.
     * @return A raw pointer to the node, or `nullptr` if the node is no
     *         longer alive.
     */
    T* operator->() const
    {
        if (m_node && isAlive()) {
            return m_node;
        }
        return nullptr;
    }

    /**
     * @brief Dereferences the pointer.
     * @return A reference to the node.
     * @throws std::runtime_error if the node is no longer alive.
     */
    T& operator*() const
    {
        if (m_node && isAlive()) {
            return *m_node;
        }
        throw std::runtime_error("Node is not alive");
    }

    /** @brief Returns `true` if the node is alive (not deleted and not marked for deletion). */
    explicit operator bool() const { return m_node && isAlive(); }

    /** @brief Returns `true` if both pointers refer to the same node instance. */
    bool operator==(const NodePtr<T>& other) const { return m_node == other.m_node; }

    /** @brief Returns `true` if this pointer refers to @p other. */
    bool operator==(const Node* other) const { return m_node == other; }

    /** @brief Resets the pointer to @p pObj, sharing its lifetime block. */
    void reset(T* pObj = nullptr)
    {
        m_node = pObj;
        m_block = pObj ? detail::NodeRegistry::instance().lookup(pObj) : nullptr;
    }

    /**
     * @brief Performs a `dynamic_cast` to `NodePtr<U>`.
     * @tparam U Target node type.
     * @return A `NodePtr<U>` wrapping the cast result, sharing the same
     *         lifetime block; evaluates to `false` if the cast fails or
     *         the node is not alive.
     *
     * The same control block is reused so the cast does not touch the
     * node's memory when it is already known to be dead.
     */
    template <typename U>
    NodePtr<U> dynamicCast() const
    {
        if (! m_node) {
            return NodePtr<U>(nullptr);
        }
        auto* castPtr = dynamic_cast<U*>(m_node);
        if (! castPtr) {
            return NodePtr<U>(nullptr);
        }
        // Share the existing block rather than calling castPtr->lifetimeBlock()
        // to avoid accessing potentially-freed node memory.
        return NodePtr<U>(castPtr, m_block);
    }
private:
    // Used by dynamicCast() to share an existing control block without
    // accessing the (potentially dead) node object's memory.
    NodePtr(T* node, std::shared_ptr<NodeLifetimeBlock> block)
        : m_node(node), m_block(std::move(block))
    {
    }

    template <typename U>
    friend class NodePtr;
};

namespace detail {

inline void runDelivery(Executor* executor, const std::shared_ptr<NodeLifetimeBlock>& block, std::uint64_t epoch);

// One token per queued delivery: whichever runs first takes the oldest one.
inline void postDeliveryToken(Executor* executor, std::shared_ptr<NodeLifetimeBlock> block, std::uint64_t epoch)
{
    executor->post([executor, block = std::move(block), epoch]() { runDelivery(executor, block, epoch); });
}

inline void runDelivery(Executor* executor, const std::shared_ptr<NodeLifetimeBlock>& block, std::uint64_t epoch)
{
    std::function<void()> task;
    {
        std::lock_guard<std::mutex> lock(block->mutex);
        // A token left behind by a migration does nothing: the move posted a new
        // one for each delivery that was waiting.
        if (! block->alive.load(std::memory_order_acquire) || block->epoch != epoch || block->inbox.empty() ||
            block->owner.load(std::memory_order_acquire) != executor ||
            block->inTransit.load(std::memory_order_acquire)) {
            return;
        }
        task = std::move(block->inbox.front());
        block->inbox.pop_front();
    }
    task();
}

/** @brief For the profiler: the time at which a slot is queued. */
std::uint64_t slotQueued();

/** @brief For the profiler: around a slot that was in the queue since @p queuedAt. */
class SlotScope
{
public:
    explicit SlotScope(std::uint64_t queuedAt);
    ~SlotScope();
    SlotScope(const SlotScope&) = delete;
    SlotScope& operator=(const SlotScope&) = delete;
};

/**
 * @brief Runs @p task later, inside the owner of the node of @p block.
 *
 * The deliveries of one node run in the order they were made and never while
 * an earlier owner is still working on it. Dropped if the node is destroyed.
 */
inline void deliverToNode(const std::shared_ptr<NodeLifetimeBlock>& block, std::function<void()> task)
{
    Executor* owner = nullptr;
    std::uint64_t epoch = 0;
    {
        std::lock_guard<std::mutex> lock(block->mutex);
        owner = block->owner.load(std::memory_order_acquire);
        if (! owner || ! block->alive.load(std::memory_order_acquire)) {
            return;
        }
        block->inbox.push_back(std::move(task));
        epoch = block->epoch;
    }
    postDeliveryToken(owner, block, epoch);
}

/**
 * @brief Runs `task(*node)` later, inside the node's owner.
 *
 * For what a node posts to itself, such as its own signals.
 */
template <typename T, typename Task>
void postToNodeOwner(const NodePtr<T>& node, Task task)
{
    if (node.lifetimeBlock()) {
        deliverToNode(node.lifetimeBlock(), [node, task = std::move(task)]() mutable {
            if (node) {
                task(*node);
            }
        });
    }
}

}  // namespace detail
}  // namespace snf

// At the end: Application.h includes Connection.h, which needs NodePtr complete.
#include <SNFCore/Application.h>
