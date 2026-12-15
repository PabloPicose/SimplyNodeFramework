#include "Node.h"

#include <algorithm>
#include <atomic>
#include <future>
#include <iostream>
#include <stdexcept>

#include "NodeRegistry.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/Logging.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/Strand.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"

namespace snf {
Node::~Node()
{
    // Signal all NodePtr holders that this node is gone immediately,
    // before touching any framework state. Lock-free: the atomic store
    // is seen by any concurrent NodePtr::isAlive() check.
    m_lifetimeBlock->alive.store(false, std::memory_order_release);

    // Contract: a node is destroyed only inside its owner (use deleteLater()
    // from other threads). Destroying it elsewhere while the owner is running
    // races with the owner ticking the node.
    warnIfTouchedOffOwner("destroyed", "use deleteLater() from other threads");

    // Remove from the global registry so that NodePtr(raw_ptr) constructed
    // after this point correctly gets a null/dead block without dereferencing
    // the freed memory.
    detail::NodeRegistry::instance().unregisterNode(this);

    // Drop what was never delivered: it holds NodePtrs to this very block.
    std::deque<std::function<void()>> undelivered;
    {
        std::lock_guard<std::mutex> lock(m_lifetimeBlock->mutex);
        undelivered.swap(m_lifetimeBlock->inbox);
    }

    const auto app = Application::instance();
    Executor* const owner = ownerExecutor();
    if (m_isRoot && owner) {
        owner->removeRootNode(this);
    } else if (m_parent) {
        // Remove from active children
        auto& children = m_parent->m_children;
        children.erase(std::remove(children.begin(), children.end(), this), children.end());

        // Also remove from deferred-delete list to avoid dangling pointer
        // (handles the case where deleteLater() was called on a stack node)
        auto& toDelete = m_parent->m_childrenToDelete;
        toDelete.erase(std::remove(toDelete.begin(), toDelete.end(), this), toDelete.end());
    }
    // Move children out before deleting: each child's destructor removes
    // itself from m_parent->m_children, so iterating the member directly
    // would be undefined behaviour (iterator invalidation).
    auto children = std::move(m_children);
    for (auto* child : children) {
        delete child;
    }

    if (owner) {
        owner->removeNode(this);
    }
    app->unregisterAliveNode(this);
}

void Node::setName(const std::string& name) { m_name = name; }

std::string Node::getName() const { return m_name; }

void Node::addChild(Node* child)
{
    if (! child) {
        std::cerr << "Node::addChild(): Child is nullptr" << std::endl;
        return;
    }
    child->setParent(this);
}

Node* Node::getChild(const std::size_t index) const
{
    if (index >= m_children.size()) {
        return nullptr;
    }
    return m_children[index];
}

bool Node::isChild(Node* child) const
{
    // if (std::ranges::find(m_children, child) != m_children.end()) {
    //   return true;
    // }
    if (std::find(m_children.begin(), m_children.end(), child) != m_children.end()) {
        return true;
    }
    return false;
}

void Node::deleteLater()
{
    auto app = Application::instance();
    if (! app) {
        throw std::runtime_error("Application instance not exists");
    }

    Executor* const owner = ownerExecutor();
    if (owner && ! owner->isCurrent()) {
        // The block flag comes last: from then on the owner may destroy the
        // node (at the end of a move, or once the delete is posted), so only
        // the local copy of the block is used.
        const std::shared_ptr<NodeLifetimeBlock> block = m_lifetimeBlock;
        app->markToDelete(this);
        block->markedForDelete.store(true, std::memory_order_release);
        postDeleteToOwner(this, block);
        return;
    }

    // Seen at once by a concurrent NodePtr check (e.g. canInvokeReceiver in a
    // Queued signal) without taking a lock.
    m_lifetimeBlock->markedForDelete.store(true, std::memory_order_release);
    app->markToDelete(this);
    if (owner && ! owner->eventLoop()) {
        // Not an EventLoop (a strand): nothing walks the tree to delete
        // marked children, so every deferred delete goes to the executor.
        owner->enqueueDelete(this);
    } else if (m_parent) {
        m_parent->pushDeleteChild(this);
    } else if (owner) {
        owner->enqueueDelete(this);
    } else {
        throw std::runtime_error("Node owner EventLoop does not exist");
    }
}

void Node::postDeleteToOwner(Node* node, const std::shared_ptr<NodeLifetimeBlock>& block)
{
    detail::deliverToNode(block, [node]() { node->ownerExecutor()->enqueueDelete(node); });
}

void Node::postMoveToOwner(Node* node,
                           const std::shared_ptr<NodeLifetimeBlock>& block,
                           std::function<void(Node*)> apply)
{
    // Runs inside the owner, following the node if it migrates before.
    detail::deliverToNode(block, [node, apply = std::move(apply)]() { apply(node); });
}

void Node::update() { std::cerr << "Pure virtual function called from Node::update()" << std::endl; }

void Node::run()
{
    if (m_arriving.load(std::memory_order_acquire)) {
        return;  // moved here, onMovedToThread() still pending: not ticked yet
    }
    // Taken out of the member first: each destructor edits it. All the NodePtrs
    // are made before the first delete, which may destroy other marked nodes.
    std::vector<NodePtr<Node>> marked;
    marked.reserve(m_childrenToDelete.size());
    for (Node* child : m_childrenToDelete) {
        marked.emplace_back(child);
    }
    m_childrenToDelete.clear();
    for (const NodePtr<Node>& child : marked) {
        if (child) {
            delete child.get();
        }
    }

    // Children marked from here on are deleted by the next run().
    // By index: an update() may add or move children. The new ones wait for the
    // next turn.
    const std::size_t count = m_children.size();
    for (std::size_t i = 0; i < count && i < m_children.size(); ++i) {
        m_children[i]->run();
    }
    update();
}

void Node::setParent(Node* parent)
{
    Executor* const owner = ownerExecutor();
    Executor* const target = parent ? parent->ownerExecutor() : owner;

    if (parent && owner && target && owner != target) {
        if (! owner->isCurrent()) {
            throw std::logic_error(
                "snf::Node::setParent(): the parent has another owner: call it inside the child's owner");
        }
        if (m_lifetimeBlock->departing.load(std::memory_order_acquire)) {
            // The slot that moved this node here is still running elsewhere:
            // migrate once it has returned, like moveToThread() does.
            const std::uint64_t request = ++m_parentRequest;
            const std::shared_ptr<NodeLifetimeBlock> parentBlock = parent->m_lifetimeBlock;
            postMoveToOwner(this, m_lifetimeBlock, [parent, parentBlock, request](Node* child) {
                if (child->m_parentRequest != request || ! parentBlock->alive.load(std::memory_order_acquire) ||
                    parentBlock->markedForDelete.load(std::memory_order_acquire)) {
                    return;  // replaced by a later setParent(), or the parent is gone
                }
                try {
                    child->setParent(parent);
                } catch (const std::exception& error) {
                    sError() << "Node: '" << child->getName() << "' could not follow its new parent: " << error.what();
                }
            });
            return;
        }
        if (! migrateToParent(parent, parent->m_lifetimeBlock, target)) {
            throw std::logic_error(
                "snf::Node::setParent(): the parent's owner cannot take this node: it has shut down, "
                "or it is a TaskPool strand and the subtree requires an EventLoop");
        }
        return;
    }

    for (const Node* node = parent; node; node = node->m_parent) {
        if (node == this) {
            throw std::logic_error("snf::Node::setParent(): a node cannot hang from itself or its descendants");
        }
    }
    warnIfTouchedOffOwner("re-parented", "change the tree inside the node's owner");
    if (parent) {
        parent->warnIfTouchedOffOwner("given a child", "change the tree inside the parent's owner");
    }

    ++m_parentRequest;
    detachFromTree();
    attachTo(parent);
}

void Node::detachFromTree()
{
    if (m_parent) {
        auto& children = m_parent->m_children;
        children.erase(std::remove(children.begin(), children.end(), this), children.end());
        auto& toDelete = m_parent->m_childrenToDelete;
        toDelete.erase(std::remove(toDelete.begin(), toDelete.end(), this), toDelete.end());
        m_parent = nullptr;
    } else if (Executor* owner = ownerExecutor(); owner && m_isRoot) {
        owner->removeRootNode(this);
    }
    m_isRoot = false;
}

void Node::attachTo(Node* parent)
{
    Executor* const owner = ownerExecutor();
    if (parent) {
        m_parent = parent;
        parent->m_children.push_back(this);
    } else {
        m_isRoot = true;
        if (owner) {
            owner->addRootNode(this);
        }
    }
    // Its pending delete may have been in the list of the parent it left.
    if (owner && m_lifetimeBlock->markedForDelete.load(std::memory_order_acquire) &&
        (owner->eventLoop() || owner->isCurrent())) {
        owner->enqueueDelete(this);
    }
}

bool Node::migrateToParent(Node* parent, std::shared_ptr<NodeLifetimeBlock> parentBlock, Executor* target)
{
    if (target->isRetired() || (! target->eventLoop() && subtreeRequiresEventLoop())) {
        return false;
    }

    // Holds a strand so that a concurrent TaskPool::shutdown() waits until the
    // subtree is on it, and destroys it with the rest.
    struct Reservation {
        detail::Strand* strand = nullptr;
        ~Reservation() { detail::Strand::release(strand); }
    } reservation;
    if (auto* strand = dynamic_cast<detail::Strand*>(target)) {
        if (! detail::Strand::reserve(strand)) {
            return false;
        }
        reservation.strand = strand;
    }

    const std::uint64_t request = ++m_parentRequest;
    const std::shared_ptr<NodeLifetimeBlock> block = m_lifetimeBlock;
    detachFromTree();
    m_isRoot = true;  // a root until it gets there
    ownerExecutor()->addRootNode(this);
    applyMoveTo(target);

    // From here on the destination may destroy the node: only the copies.
    postMoveToOwner(this, block, [parent, parentBlock = std::move(parentBlock), request](Node* child) {
        if (child->m_parentRequest != request) {
            return;  // replaced by a later setParent()
        }
        if (! parentBlock->alive.load(std::memory_order_acquire) ||
            parentBlock->markedForDelete.load(std::memory_order_acquire)) {
            child->deleteLater();  // ownership had already passed to the parent
            return;
        }
        Executor* const parentOwner = parentBlock->owner.load(std::memory_order_acquire);
        if (parentOwner != child->ownerExecutor()) {
            // The parent moved meanwhile: follow it.
            if (! child->migrateToParent(parent, parentBlock, parentOwner)) {
                sError() << "Node: '" << child->getName() << "' cannot follow its new parent; it stays a root";
            }
            return;
        }
        for (const Node* node = parent; node; node = node->m_parent) {
            if (node == child) {
                sError() << "Node: '" << child->getName() << "' stays a root: its new parent now hangs from it";
                return;
            }
        }
        child->detachFromTree();
        child->attachTo(parent);
    });
    return true;
}

Node* Node::parent() const { return m_parent; }

std::size_t Node::childrenCount() const { return m_children.size(); }

bool Node::isRoot() const { return m_isRoot; }

size_t Node::childrenToDeleteCount() const { return m_childrenToDelete.size(); }

std::thread::id Node::ownerThreadId() const
{
    const EventLoop* loop = ownerEventLoop();
    return loop ? loop->ownerThreadId() : std::thread::id();
}

std::thread::id Node::threadId() const { return ownerThreadId(); }

Executor* Node::ownerExecutor() const { return m_lifetimeBlock->owner.load(std::memory_order_acquire); }

EventLoop* Node::ownerEventLoop() const
{
    Executor* executor = ownerExecutor();
    return executor ? executor->eventLoop() : nullptr;
}

void Node::setOwnerExecutor(Executor* executor) { m_lifetimeBlock->owner.store(executor, std::memory_order_release); }

void Node::warnIfTouchedOffOwner(const char* what, const char* hint) const
{
#ifndef NDEBUG
    const Executor* owner = ownerExecutor();
    if (owner && ! owner->isCurrent() && owner->isActive()) {
        std::cerr << "snf::Node: node '" << m_name << "' " << what
                  << " from a thread other than its owner while the owner is running; " << hint << std::endl;
    }
#else
    (void)what;
    (void)hint;
#endif
}

void Node::requireEventLoopOwner(const char* className) const
{
    if (! ownerEventLoop()) {
        throw std::logic_error(std::string("snf::") + className
                               + " needs an EventLoop owner: it cannot be created as a child of a node that lives in a "
                                 "TaskPool");
    }
}

bool Node::requiresEventLoop() const { return false; }

bool Node::subtreeRequiresEventLoop() const
{
    if (requiresEventLoop()) {
        return true;
    }
    return std::any_of(m_children.begin(), m_children.end(), [](const Node* child) {
        return child->subtreeRequiresEventLoop();
    });
}

std::uint64_t Node::generation() const { return m_generation; }

Node::Node(Node* parent) : m_parent(parent)
{
    // Checked before any registration, so a throw leaves nothing behind. A
    // TaskPool worker has no EventLoop: a node can only be created there
    // inside a strand (a PooledNode's slot), and it belongs to that strand:
    // as a child of a node of it, or as a new root of it.
    detail::Strand* const creatingStrand = TaskPool::isWorkerThread() ? detail::Strand::current() : nullptr;
    if (TaskPool::isWorkerThread()) {
        const Executor* parentOwner = m_parent ? m_parent->ownerExecutor() : nullptr;
        const bool valid = m_parent ? (parentOwner && parentOwner->isCurrent()) : (creatingStrand != nullptr);
        if (! valid) {
            throw std::logic_error(
                "snf::Node cannot be created on a TaskPool worker outside a strand: it has no EventLoop to deliver "
                "the node's queued signals and deferred deletes. Create nodes on a thread with an EventLoop (e.g. a "
                "ThreadPool worker), or from inside a PooledNode's slots");
        }
    }

    static std::atomic<std::uint64_t> s_nextGeneration{1};
    m_generation = s_nextGeneration.fetch_add(1, std::memory_order_relaxed);

    m_lifetimeBlock = std::make_shared<NodeLifetimeBlock>();

    // Register in the global registry immediately so that NodePtr(this)
    // can look up the block without dereferencing an arbitrary raw pointer.
    detail::NodeRegistry::instance().registerNode(this, m_lifetimeBlock);

    const auto app = Application::instance();
    if (! app) {
        throw std::runtime_error("Application instance not created");
    }

    Executor* owner = nullptr;
    if (m_parent) {
        m_parent->warnIfTouchedOffOwner("given a child", "create children inside the parent's owner");
        owner = m_parent->ownerExecutor();
        setOwnerExecutor(owner);
        m_parent->m_children.push_back(this);
    } else {
        if (creatingStrand) {
            owner = creatingStrand;  // a new root of the strand that creates it
        } else {
            owner = app->getOrCreateCurrentThreadEventLoop();
        }
        setOwnerExecutor(owner);
        m_isRoot = true;
        owner->addRootNode(this);
    }

    if (owner) {
        owner->addNode(this);
    }

    app->registerAliveNode(this);
}

void Node::pushDeleteChild(Node* child)
{
    for (auto it = m_children.begin(); it != m_children.end(); ++it) {
        if (*it == child) {
            m_childrenToDelete.push_back(child);
            break;
        }
    }
}

// ── Default (no-op) hooks ───────────────────────────────────────────────────

void Node::onAboutToMoveToThread(EventLoop* /*newLoop*/) {}

void Node::onMovedToThread(EventLoop* /*oldLoop*/) {}

std::shared_ptr<NodeLifetimeBlock> Node::lifetimeBlock() const
{
    return m_lifetimeBlock;
}

// ── Thread migration ────────────────────────────────────────────────────────

Result<void, MoveError> Node::moveToThread(std::thread::id targetThreadId)
{
    using Res = Result<void, MoveError>;

    const auto app = Application::instance();
    if (! app) {
        return Res::err(MoveError::NoApplication);
    }

    EventLoop* targetLoop = app->getEventLoopByThreadId(targetThreadId);
    if (! targetLoop) {
        // Target thread has no EventLoop registered yet.
        return Res::err(MoveError::NoTargetLoop);
    }
    if (targetLoop->isRetired()) {
        // The target loop will never run again (its ThreadPool shut down).
        return Res::err(MoveError::TargetRetired);
    }

    Executor* currentOwner = ownerExecutor();
    if (! currentOwner) {
        return Res::err(MoveError::NoOwner);
    }

    // If the parent belongs to a different thread than the target we would
    // break the parent/child affinity invariant.
    if (m_parent && m_parent->ownerThreadId() != targetThreadId) {
        return Res::err(MoveError::ParentOwnedElsewhere);
    }

    if (currentOwner->isCurrent() && ! m_lifetimeBlock->departing.load(std::memory_order_acquire)) {
        // Synchronous path: execute migration immediately.
        applyMoveTo(targetLoop);
        return Res::ok();
    }

    // Asynchronous path: post to the current owner (forwarded if the node
    // migrates again before the request runs). The preconditions were checked
    // here; the node may have been re-parented since then, and the target may
    // have been retired.
    postMoveToOwner(this, m_lifetimeBlock, [targetLoop](Node* node) {
        if (node->m_parent && node->m_parent->ownerEventLoop() != targetLoop) {
            return;  // never split a child from its parent
        }
        if (targetLoop->isRetired()) {
            return;
        }
        node->applyMoveTo(targetLoop);
    });
    return Res::ok();
}

Result<void, MoveError> Node::moveToThreadPool(ThreadPool* pool)
{
    using Res = Result<void, MoveError>;

    if (! pool) {
        pool = ThreadPool::globalInstance();
    }
    if (! pool) {
        throw std::runtime_error("Application global ThreadPool does not exist");
    }

    // Already on one of the pool's workers: keep it there. The selection
    // policy would otherwise see the node's own load on its current worker
    // and hop it to another one for no reason.
    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    if (std::find(workerIds.begin(), workerIds.end(), ownerThreadId()) != workerIds.end()) {
        return Res::ok();
    }

    const std::thread::id workerThreadId = pool->preferredWorkerThreadId();
    if (workerThreadId == std::thread::id()) {
        return Res::err(MoveError::NoWorker);
    }

    return moveToThread(workerThreadId);
}

void Node::applyMoveTo(Executor* target)
{
    Executor* old = ownerExecutor();
    if (old == target) {
        // Already owned by it: nothing to do.
        return;
    }

    // 1. On the old owner: let every node of the subtree release its
    //    resources there (disarm I/O, cancel timers). Nothing has been handed
    //    to the destination yet, so it keeps running undisturbed and a hook
    //    may even wait for work done there. The hooks get EventLoops; a
    //    strand side is passed as nullptr.
    notifyAboutToMove(target->eventLoop());

    // 2. The subtree, pre-order, as it stands now that no more code of it
    //    runs here before the move.
    std::vector<Node*> nodes;
    collectSubtree(nodes);
    std::vector<std::shared_ptr<NodeLifetimeBlock>> blocks;
    blocks.reserve(nodes.size());
    for (Node* node : nodes) {
        blocks.push_back(node->m_lifetimeBlock);
        if (old) {
            old->removeNode(node);
        }
    }
    if (old && m_isRoot) {
        old->removeRootNode(this);
    }

    // 3. Queue the rest of the move on the destination BEFORE any node gets
    //    its new owner: work for the subtree can only reach the destination
    //    after that (posted or forwarded once the owner changes, and I/O and
    //    timers re-armed by the hooks below), so it all runs after this task,
    //    on the destination thread, never alongside the move.
    auto ownersReady = std::make_shared<std::promise<void>>();
    std::shared_future<void> ownersSet = ownersReady->get_future().share();
    EventLoop* const oldLoop = old ? old->eventLoop() : nullptr;
    const bool isRoot = m_isRoot;
    Executor::Task arrival = [this, target, oldLoop, isRoot, nodes, blocks, ownersSet]() {
        // Step 4 below is a handful of atomic stores on the moving thread.
        ownersSet.wait();
        if (isRoot && blocks.front()->alive.load(std::memory_order_acquire)) {
            m_arriving.store(false, std::memory_order_release);  // ticked from now on
        }
        // A hook may destroy other nodes of the subtree: skip dead ones. And
        // the ones that moved on already: their next owner runs the hook.
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (blocks[i]->alive.load(std::memory_order_acquire) &&
                blocks[i]->owner.load(std::memory_order_acquire) == target) {
                nodes[i]->onMovedToThread(oldLoop);
            }
        }
        // Deletes still pending on the old owner are skipped there: queue them
        // here, where nothing else would find a marked child of a strand.
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (blocks[i]->alive.load(std::memory_order_acquire) &&
                blocks[i]->markedForDelete.load(std::memory_order_acquire) &&
                blocks[i]->owner.load(std::memory_order_acquire) == target) {
                target->enqueueDelete(nodes[i]);
            }
        }
        // Arrived: the deliveries queued behind this task can run.
        for (const auto& block : blocks) {
            if (block->owner.load(std::memory_order_acquire) == target) {
                block->inTransit.store(false, std::memory_order_release);
            }
        }
    };

    // Posts again, on the new owner, what each node has waiting: the tokens
    // left on the old one are void. Only once the owners are set.
    const auto repost = [target, blocks]() {
        for (const auto& block : blocks) {
            std::size_t waiting = 0;
            std::uint64_t epoch = 0;
            {
                std::lock_guard<std::mutex> lock(block->mutex);
                epoch = ++block->epoch;
                waiting = block->inbox.size();
            }
            for (; waiting > 0; --waiting) {
                detail::postDeliveryToken(target, block, epoch);
            }
        }
    };

    // The task running now may go on using the node: the destination must not
    // start before it ends.
    const bool deferred = old && old->deferUntilTaskEnds([target, blocks, arrival, repost]() {
        for (const auto& block : blocks) {
            block->departing.store(false, std::memory_order_release);
        }
        target->post(arrival);
        repost();
    });
    for (const auto& block : blocks) {
        block->departing.store(deferred, std::memory_order_release);
        block->inTransit.store(true, std::memory_order_release);
    }
    if (! deferred) {
        target->post(std::move(arrival));
    }

    // 4. Hand the subtree over. The root is registered right away, so that
    //    the destination's shutdown destroys the subtree even if the task
    //    above never runs; until it does, the root is not ticked. That
    //    registration is the last access: from then on the destination may
    //    destroy the subtree.
    if (isRoot) {
        m_arriving.store(true, std::memory_order_release);
    }
    for (Node* node : nodes) {
        node->setOwnerExecutor(target);
        target->addNode(node);
    }
    if (isRoot) {
        target->addRootNode(this);
    }
    ownersReady->set_value();
    if (! deferred) {
        repost();
    }
}

void Node::notifyAboutToMove(EventLoop* newLoop)
{
    onAboutToMoveToThread(newLoop);
    // By index: a hook may add or remove children.
    for (std::size_t i = 0; i < m_children.size(); ++i) {
        m_children[i]->notifyAboutToMove(newLoop);
    }
}

void Node::collectSubtree(std::vector<Node*>& nodes)
{
    nodes.push_back(this);
    for (Node* child : m_children) {
        child->collectSubtree(nodes);
    }
}

}  // namespace snf
