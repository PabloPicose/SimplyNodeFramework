#pragma once

/**
 * @file Node.h
 * @brief Base class for all objects in the node ownership tree.
 * @ingroup SNFCore_Nodes
 */

#include <SNFCore/NodeLifetimeBlock.h>
#include <SNFCore/Result.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace snf {

class EventLoop;
class Executor;
class ThreadPool;

/**
 * @enum MoveError
 * @ingroup SNFCore
 * @brief Why `Node::moveToThread()` or `Node::moveToThreadPool()` refused to migrate a node.
 */
enum class MoveError {
    NoApplication,         ///< There is no Application, so no EventLoop to move to.
    NoTargetLoop,          ///< The target thread has no EventLoop registered.
    TargetRetired,         ///< The target loop will never run again (its ThreadPool shut down).
    NoOwner,               ///< The node has no current owner to migrate from.
    ParentOwnedElsewhere,  ///< The parent lives on another thread: a child cannot leave it alone.
    NoWorker,              ///< `moveToThreadPool()` found no worker loop (for example after shutdown).
};

/**
 * @class Node
 * @ingroup SNFCore_Nodes
 * @brief Abstract base class for all framework-managed objects.
 *
 * Every `Node` participates in a parent-child ownership tree. When a parent
 * is destroyed it recursively destroys its children. A node without a parent
 * is called a *root node* and is tracked by the `Application`.
 *
 * Nodes must always be heap-allocated (via `new`). Stack allocation is
 * supported only for leaf nodes that are never passed to `addChild()` and
 * never call `deleteLater()`.
 *
 * Each node is bound to the thread on which it was constructed (or to the
 * thread it was moved to with `moveToThread()`). Use `ownerEventLoop()` to
 * post work back to that thread.
 *
 * A node must only be destroyed on its owner thread. From any other thread
 * use `deleteLater()`. Destroying it elsewhere is only safe once the owner
 * EventLoop has stopped; in Debug builds `~Node()` warns on `stderr` if a node
 * is destroyed from a foreign thread while its owner loop is running.
 *
 * Subclasses must implement `update()`, which is called once per event-loop
 * iteration by `run()`.
 */
class Node
{
public:
    virtual ~Node();

    /** @brief Sets a human-readable name for debugging purposes. */
    void setName(const std::string& name);

    /** @brief Returns the node's name, or an empty string if none was set. */
    std::string getName() const;

    /**
     * @brief Makes @p child a child of this node, which takes ownership.
     *
     * Same as `child->setParent(this)`, with the same rules and exceptions.
     *
     * @note If the child had been previously created as an object the use of
     * deleteLater in the child is not allowed and the program will crash. For
     * example, creating a Node myChild; and then add this child to another node
     * will crash in the moment of deleteLater moment.
     * @param child A valid pointer. The child must not be nullptr.
     */
    void addChild(Node* child);

    /**
     * @brief Returns the child at the given zero-based index.
     * @param index Must be less than `childrenCount()`.
     */
    Node* getChild(std::size_t index) const;

    /** @brief Returns `true` if @p child is a direct child of this node. */
    bool isChild(Node* child) const;

    /**
     * @brief Schedules this node for deletion on the next event-loop
     *        iteration.
     *
     * Safe to call from within `update()`, signal handlers, or any context
     * where immediate `delete` would be unsafe. The node's `NodePtr<T>`
     * references become expired immediately after this call.
     *
     * @note Do not call `deleteLater()` on stack-allocated nodes.
     */
    void deleteLater();

    /**
     * @brief Calls `update()` once.
     *
     * Normally called by the `Application` each event-loop iteration.
     * Can also be called manually to trigger an immediate update outside
     * the loop.
     */
    void run();

    /**
     * @brief Reparents this node to @p parent.
     *
     * The node leaves its previous parent (or the root list) and the new parent
     * takes ownership. With `nullptr` it becomes a root on its current owner.
     *
     * A node lives where its parent lives. If @p parent has another owner
     * (EventLoop or TaskPool strand) the call must be made inside this node's
     * owner, and is asynchronous: the node becomes a root at once, migrates as
     * with `moveToThread()`, and is attached inside the parent's owner. Until
     * then `parent()` returns `nullptr`. If the parent is destroyed or marked
     * for deletion first, this node is deleted; a later `setParent()` replaces
     * the pending one.
     *
     * @throws std::logic_error if @p parent is this node or one of its
     *         descendants, or, for a parent on another owner, if the caller is
     *         not inside this node's owner, the parent's owner has shut down,
     *         or the parent lives in a TaskPool and the subtree
     *         requiresEventLoop(). The tree is left as it was.
     */
    void setParent(Node* parent);

    /** @brief Returns the parent node, or `nullptr` if this is a root node. */
    Node* parent() const;

    /** @brief Returns the number of direct children. */
    std::size_t childrenCount() const;

    /** @brief Returns `true` if this node has no parent. */
    bool isRoot() const;

    /** @brief Returns the number of children currently pending deferred deletion. */
    size_t childrenToDeleteCount() const;

    /**
     * @brief Returns the thread ID of the thread this node currently lives on.
     *
     * Derived from `ownerEventLoop()`; safe to call from any thread.
     */
    std::thread::id ownerThreadId() const;

    /** @brief Returns the thread ID of the thread this node currently lives on. */
    std::thread::id threadId() const;

    /**
     * @brief Returns the EventLoop of the owner thread.
     *
     * Returns `nullptr` if the owner thread has not yet called
     * `Application::getOrCreateCurrentThreadEventLoop()`.
     */
    EventLoop* ownerEventLoop() const;

    /**
     * @brief Returns the Executor that owns this node.
     *
     * Queued and `Auto` deliveries, `deleteLater()` and asynchronous
     * migrations run inside it. Today it is always the node's EventLoop
     * (`ownerEventLoop()`). Lock-free and safe to call from any thread.
     */
    Executor* ownerExecutor() const;

    /**
     * @brief Migrates this node and all its descendants to @p targetThreadId.
     *
     * If called from the owner thread the migration is applied immediately.
     * If called from any other thread the migration is posted to the owner
     * EventLoop and executed asynchronously; the method returns `true` to
     * indicate that the request was accepted.
     *
     * Preconditions (checked at call time; return `false` on failure):
     * - The current node must not have a parent whose ownerThreadId differs
     *   from the target (i.e. only whole subtrees or root nodes may migrate).
     * - The target thread must already have an EventLoop registered with the
     *   Application (call `Application::getOrCreateCurrentThreadEventLoop()`
     *   from that thread before migrating to it).
     * - The target EventLoop must not be retired (see `EventLoop::retire()`),
     *   e.g. a worker of a ThreadPool that has shut down. An asynchronous
     *   request whose target is retired before it applies is dropped.
     *
     * @param targetThreadId Thread ID to migrate to.
     * @return `Ok` if the migration was applied or successfully enqueued, or a
     *         `MoveError`: `NoApplication`, `NoTargetLoop`, `TargetRetired`, `NoOwner` or
     *         `ParentOwnedElsewhere`. Off the owner thread `Ok`
     *         only means "enqueued": the request is dropped later, without any
     *         signal, if the target is retired or the node is re-parented first.
     */
    Result<void, MoveError> moveToThread(std::thread::id targetThreadId);

    /**
     * @brief Migrates this node and its descendants to one worker of @p pool.
     *
     * The worker is chosen once, by the pool's WorkerSelectionPolicy (by
     * default the one hosting fewer nodes), and the node then stays there:
     * this is placement, not dynamic load balancing. It behaves like
     * `moveToThread()` to that worker, with the same preconditions.
     *
     * If the node already lives on one of the pool's workers it is left
     * where it is and `Ok` is returned.
     *
     * Called off the owner thread, the migration is applied later on the
     * owner thread, so the chosen worker's node count does not grow until
     * then: a burst of such calls may pick the same worker. Call it from the
     * owner thread to spread consecutive nodes.
     *
     * If @p pool is null, the Application-owned global ThreadPool is used.
     * Throws if the Application-owned global ThreadPool does not exist.
     *
     * @return `Ok`, or a `MoveError`: `NoWorker` when no worker EventLoop is available (e.g. after the
     *         pool has shut down), or any error of `moveToThread()`. Off the owner thread `Ok` only
     *         means "enqueued", as in `moveToThread()`.
     */
    Result<void, MoveError> moveToThreadPool(ThreadPool* pool = nullptr);

    /**
     * @brief Returns `true` if this node only works on an EventLoop.
     *
     * Override it to return `true` in nodes that need a resource only an
     * EventLoop thread provides (Process does). Timers and sockets do not:
     * they also work inside a TaskPool. Such a node cannot live in a
     * TaskPool: a subtree containing one is rejected by
     * `PooledNode::moveToTaskPool()`.
     */
    virtual bool requiresEventLoop() const;

    /** @brief Returns `true` if this node or any descendant requiresEventLoop(). */
    bool subtreeRequiresEventLoop() const;

    /**
     * @brief Returns the generation counter used by the Application registry.
     *
     * The counter is unique per node allocation and is incremented when the
     * node is registered with the `Application`.
     */
    std::uint64_t generation() const;

    /**
     * @brief Returns the lifetime control block shared with all `NodePtr<T>`
     *        copies of this node.
     *
     * The block is heap-allocated separately from the node and survives
     * node destruction as long as at least one `NodePtr<T>` exists.
     * All liveness checks in `NodePtr` use this block atomically,
     * without taking any global lock.
     */
    std::shared_ptr<NodeLifetimeBlock> lifetimeBlock() const;

protected:
    /**
     * @brief Throws std::logic_error unless the node's owner is an EventLoop.
     *
     * Call it from the constructor of a node that requiresEventLoop(), so that
     * creating one as a child of a node living in a TaskPool fails loudly.
     */
    void requireEventLoopOwner(const char* className) const;

    /**
     * @brief Constructs a Node, optionally attaching it to @p parent.
     * @param parent If non-null, the new node becomes a child of @p parent.
     *               If null, the node is registered as a root node with the
     *               Application.
     */
    explicit Node(Node* parent = nullptr);

    /**
     * @brief Called once per event-loop iteration by `run()`.
     *
     * Override to implement per-frame logic. The implementation must not
     * block; long-running work should be posted to the event loop or run on
     * a separate thread.
     */
    virtual void update();

    /**
     * @brief Called on the owner thread just before the node is migrated to
     *        a new EventLoop.
     *
     * Override in subclasses that hold EventLoop resources (e.g. IOEvent)
     * to release those resources from the current loop before the affinity
     * fields are updated. The default implementation is a no-op.
     *
     * It runs for every node of the moving subtree before any of them is
     * handed over; the destination keeps running meanwhile.
     *
     * @param newLoop The EventLoop the node is about to be moved to.
     */
    virtual void onAboutToMoveToThread(EventLoop* newLoop);

    /**
     * @brief Called on the owner thread immediately after the node's affinity
     *        fields have been updated to the new EventLoop.
     *
     * Override in subclasses to re-acquire EventLoop resources on the new
     * loop. The default implementation is a no-op.
     *
     * It runs on the new owner thread (EventLoop or TaskPool strand), for
     * every node of the moved subtree in pre-order, after all of them have
     * their new owner and before any other work of the subtree runs there.
     * The migration call may already have returned by then. Like any slot,
     * it must not wait for work of its own thread.
     *
     * @param oldLoop The EventLoop the node was migrated away from.
     */
    virtual void onMovedToThread(EventLoop* oldLoop);

private:
    void pushDeleteChild(Node* child);

    // Posts the deferred delete of @p node to @p loop. If by the time the
    // task runs the node has migrated to another loop, the task forwards
    // itself to the current owner so the node is always destroyed on its
    // owner thread. Off the owner thread only @p block is read, never the
    // node, which the owner may destroy at any moment.
    static void postDeleteToOwner(Node* node, const std::shared_ptr<NodeLifetimeBlock>& block);

    // Same forwarding scheme for a migration requested from outside the
    // owner: @p apply runs inside the node's owner, whichever it is by then.
    static void postMoveToOwner(Node* node,
                                const std::shared_ptr<NodeLifetimeBlock>& block,
                                std::function<void(Node*)> apply);

    // The two halves of a reparent, both inside this node's owner.
    void detachFromTree();
    void attachTo(Node* parent);

    // Takes this subtree to @p target, the owner of @p parent, and queues the
    // attach there. @p parent is not touched: another thread may own it.
    // Returns false, changing nothing, if @p target cannot take the subtree.
    bool migrateToParent(Node* parent, std::shared_ptr<NodeLifetimeBlock> parentBlock, Executor* target);

    // Moves this subtree to @p target. Must run inside the current owner.
    // onAboutToMoveToThread() runs here, onMovedToThread() later on @p target.
    void applyMoveTo(Executor* target);
    void notifyAboutToMove(EventLoop* newLoop);
    void collectSubtree(std::vector<Node*>& nodes);

    // Sets the owner; only from inside the owner (or during construction).
    void setOwnerExecutor(Executor* executor);

    // Debug builds: prints a warning if the node is being @p what (e.g.
    // "destroyed") from outside its owner while the owner is running, which
    // races with the owner touching the same node. No-op in release builds.
    void warnIfTouchedOffOwner(const char* what, const char* hint) const;

    friend class PooledNode;

private:
    Node* m_parent = nullptr;
    std::vector<Node*> m_children;
    std::vector<Node*> m_childrenToDelete;
    // Root moved to a new owner whose end-of-move task (onMovedToThread())
    // has not run yet: run() does nothing until then.
    std::atomic<bool> m_arriving{false};
    bool m_isRoot = false;
    std::string m_name;
    std::uint64_t m_parentRequest = 0;  // a pending attach is dropped once this moves on
    std::uint64_t m_generation = 0;
    std::shared_ptr<NodeLifetimeBlock> m_lifetimeBlock;
};

}  // namespace snf
