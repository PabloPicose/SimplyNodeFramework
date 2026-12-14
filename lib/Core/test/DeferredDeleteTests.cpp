#include <gtest/gtest.h>

#include <functional>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/Node.h"

using namespace snf;

namespace {

class DeferredDeleteFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }
    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
    // Members: nodes left alive are destroyed by TearDown(), after the test body.
    int destroyed = 0;
    int otherDestroyed = 0;
};

class CountedNode final : public Node
{
public:
    explicit CountedNode(int& destroyed, Node* parent = nullptr) : Node(parent), m_destroyed(destroyed) {}
    ~CountedNode() override { ++m_destroyed; }

    std::function<void(CountedNode&)> onUpdate;

protected:
    void update() override
    {
        if (onUpdate) {
            onUpdate(*this);
        }
    }

private:
    int& m_destroyed;
};

}  // namespace

TEST_F(DeferredDeleteFixture, severalChildrenMarkedInOneTurnAreAllDestroyed)
{
    auto* parent = new CountedNode(otherDestroyed);
    std::vector<CountedNode*> children;
    for (int i = 0; i < 5; ++i) {
        children.push_back(new CountedNode(destroyed, parent));
    }
    for (CountedNode* child : children) {
        child->deleteLater();
    }

    app->loopOnce();
    app->loopOnce();

    EXPECT_EQ(destroyed, 5);
    EXPECT_EQ(parent->childrenCount(), 0u);
}

TEST_F(DeferredDeleteFixture, childDeletingItselfInUpdateIsDestroyed)
{
    auto* parent = new CountedNode(otherDestroyed);
    auto* child = new CountedNode(destroyed, parent);
    child->onUpdate = [](CountedNode& self) { self.deleteLater(); };

    app->loopOnce();
    app->loopOnce();

    EXPECT_EQ(destroyed, 1);
}

// The new node usually gets the address of the one just freed: the pending
// delete of the old one must not take it.
TEST_F(DeferredDeleteFixture, rootReusingTheAddressOfAMarkedAndDeletedRootSurvives)
{
    auto* old = new CountedNode(destroyed);
    old->deleteLater();
    delete old;
    new CountedNode(otherDestroyed);

    app->loopOnce();

    EXPECT_EQ(destroyed, 1);
    EXPECT_EQ(otherDestroyed, 0);
}
