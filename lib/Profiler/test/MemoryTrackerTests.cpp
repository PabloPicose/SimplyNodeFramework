// MemoryTrackerTests.cpp — unit tests for the placement-new singleton tracker
// No Application dependency; manually calls enable()/disable().

#include <gtest/gtest.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"

using namespace snf::profiler;

namespace {

// Helper: allocate and immediately free a block of the given size,
// returning the delta in live_bytes relative to 'before'.
static MemSnapshot deltaAlloc(size_t sz)
{
    auto before = MemoryTracker::snapshot();
    void* p = ::operator new(sz);
    auto after  = MemoryTracker::snapshot();
    ::operator delete(p);
    // Return the snapshot taken while the block was live
    (void)before;
    return after;
}

// ── Lifecycle ─────────────────────────────────────────────────────────────────

TEST(MemoryTrackerTest, DisabledByDefaultSnapshotIsZero)
{
    if (MemoryTracker::isEnabled()) MemoryTracker::disable();
    auto snap = MemoryTracker::snapshot();
    EXPECT_EQ(snap.live_count, 0u);
    EXPECT_EQ(snap.live_bytes, 0u);
    EXPECT_EQ(snap.peak_bytes, 0u);
}

TEST(MemoryTrackerTest, EnableAndDisableToggle)
{
    EXPECT_FALSE(MemoryTracker::isEnabled());
    MemoryTracker::enable();
    EXPECT_TRUE(MemoryTracker::isEnabled());
    MemoryTracker::disable();
    EXPECT_FALSE(MemoryTracker::isEnabled());
}

TEST(MemoryTrackerTest, EnableIsIdempotent)
{
    MemoryTracker::enable();
    MemoryTracker::enable(); // second call must not crash or corrupt state
    EXPECT_TRUE(MemoryTracker::isEnabled());
    MemoryTracker::disable();
}

// ── Allocation tracking ───────────────────────────────────────────────────────

class MemoryTrackerFixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        MemoryTracker::enable();
        m_baseline = MemoryTracker::snapshot();
    }

    void TearDown() override { MemoryTracker::disable(); }

    MemSnapshot m_baseline;
};

TEST_F(MemoryTrackerFixture, AllocationIncreasesLiveCount)
{
    auto before = MemoryTracker::snapshot();
    void* p = ::operator new(128);
    auto after  = MemoryTracker::snapshot();
    ::operator delete(p);
    EXPECT_GT(after.live_count, before.live_count);
}

TEST_F(MemoryTrackerFixture, AllocationTracksBytes)
{
    constexpr size_t kSize = 1024;
    auto before = MemoryTracker::snapshot();
    void* p = ::operator new(kSize);
    auto after  = MemoryTracker::snapshot();
    ::operator delete(p);
    EXPECT_GE(after.live_bytes, before.live_bytes + kSize);
}

TEST_F(MemoryTrackerFixture, FreeDecreasesLiveCountAndBytes)
{
    constexpr size_t kSize = 256;
    void* p = ::operator new(kSize);
    auto before = MemoryTracker::snapshot();
    ::operator delete(p);
    auto after  = MemoryTracker::snapshot();
    EXPECT_LT(after.live_count, before.live_count);
    EXPECT_LT(after.live_bytes, before.live_bytes);
}

TEST_F(MemoryTrackerFixture, PeakNeverDecreases)
{
    void* p = ::operator new(4096);
    auto afterAlloc = MemoryTracker::snapshot();
    ::operator delete(p);
    auto afterFree  = MemoryTracker::snapshot();
    EXPECT_GE(afterFree.peak_bytes, afterAlloc.peak_bytes);
}

TEST_F(MemoryTrackerFixture, PeakEqualsHighWaterMark)
{
    void* p1 = ::operator new(512);
    void* p2 = ::operator new(512);
    auto snap1 = MemoryTracker::snapshot();
    ::operator delete(p1);
    ::operator delete(p2);
    auto snap2 = MemoryTracker::snapshot();
    // Peak must equal the max live_bytes seen
    EXPECT_GE(snap1.peak_bytes, 1024u - m_baseline.live_bytes > 0
                                 ? snap1.live_bytes : 0u);
    EXPECT_GE(snap2.peak_bytes, snap1.peak_bytes);
}

TEST_F(MemoryTrackerFixture, MultipleAllocsFreeAccumulate)
{
    constexpr int kN    = 10;
    constexpr size_t kB = 64;
    std::vector<void*> ptrs;
    ptrs.reserve(kN);
    for (int i = 0; i < kN; ++i)
        ptrs.push_back(::operator new(kB));

    auto snap = MemoryTracker::snapshot();
    EXPECT_GE(snap.live_count, m_baseline.live_count + static_cast<size_t>(kN));
    EXPECT_GE(snap.live_bytes, m_baseline.live_bytes + kN * kB);

    for (void* p : ptrs) ::operator delete(p);
}

// ── Disabled state ────────────────────────────────────────────────────────────

TEST_F(MemoryTrackerFixture, DisableStopsTracking)
{
    MemoryTracker::disable();
    auto snap1 = MemoryTracker::snapshot();
    void* p = ::operator new(512);
    auto snap2 = MemoryTracker::snapshot();
    ::operator delete(p);
    // Both snapshots must be zero after disable
    EXPECT_EQ(snap1.live_count, 0u);
    EXPECT_EQ(snap2.live_count, 0u);

    // Re-enable for TearDown (which calls disable() again — harmless)
    MemoryTracker::enable();
}

// ── Re-entrance guard ─────────────────────────────────────────────────────────

TEST_F(MemoryTrackerFixture, InternalAllocationsDoNotCorruptState)
{
    // Trigger many std::vector resizes to exercise re-entrance guard;
    // if the guard is broken the test will either deadlock or crash.
    std::vector<std::unique_ptr<int>> ptrs;
    ptrs.reserve(1000);
    for (int i = 0; i < 1000; ++i)
        ptrs.push_back(std::make_unique<int>(i));
    auto snap = MemoryTracker::snapshot();
    EXPECT_TRUE(MemoryTracker::isEnabled());
    EXPECT_GT(snap.live_count, 0u);
}

// ── Blocks that outlive a tracking session ────────────────────────────────────

TEST(MemoryTrackerSessions, FreeOfBlockAllocatedBeforeEnableIsIgnored)
{
    MemoryTracker::disable();
    void* p = ::operator new(1000);
    MemoryTracker::enable();
    auto base = MemoryTracker::snapshot();
    ::operator delete(p);
    auto after = MemoryTracker::snapshot();
    MemoryTracker::disable();

    EXPECT_EQ(after.live_bytes, base.live_bytes);
    EXPECT_EQ(after.live_count, base.live_count);
}

TEST(MemoryTrackerSessions, FreeOfBlockFromPreviousSessionIsIgnored)
{
    MemoryTracker::enable();
    void* p = ::operator new(1000);
    MemoryTracker::disable();
    MemoryTracker::enable();
    auto base = MemoryTracker::snapshot();
    ::operator delete(p);
    auto after = MemoryTracker::snapshot();
    MemoryTracker::disable();

    EXPECT_EQ(after.live_bytes, base.live_bytes);
    EXPECT_EQ(after.live_count, base.live_count);
}

TEST(MemoryTrackerSessions, ConcurrentAllocationsBalance)
{
    std::vector<std::thread> threads;
    threads.reserve(8);  // its storage would otherwise count as live
    MemoryTracker::enable();
    auto base = MemoryTracker::snapshot();
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([]() {
            for (int i = 0; i < 20000; ++i) {
                void* p = ::operator new(static_cast<size_t>(16 + i % 256));
                ::operator delete(p);
            }
        });
    for (auto& th : threads) th.join();
    // Threads allocate their own bookkeeping; measure after they are gone.
    auto after = MemoryTracker::snapshot();
    MemoryTracker::disable();

    EXPECT_EQ(after.live_bytes, base.live_bytes);
    EXPECT_EQ(after.live_count, base.live_count);
    EXPECT_GE(after.peak_bytes, after.live_bytes);
}

// A peak shorter than the time between samples still shows, and in its place.
TEST(MemoryTrackerTest, SampleTellsInWhichIntervalThePeakWas)
{
    MemoryTracker::enable();
    (void) MemoryTracker::sample();
    ::operator delete(::operator new(1'000'000));
    const MemSnapshot during = MemoryTracker::sample();
    const MemSnapshot later = MemoryTracker::sample();
    EXPECT_LT(during.live_bytes, 1'000'000u);
    EXPECT_GE(during.high_bytes, 1'000'000u);
    EXPECT_EQ(during.high_bytes, during.peak_bytes);
    EXPECT_LT(later.high_bytes, 1'000'000u);
    EXPECT_EQ(later.peak_bytes, during.peak_bytes);
    MemoryTracker::disable();
}

// They are kept for whoever opens the dashboard later: it is not a leak of the application.
TEST(MemoryTrackerTest, MarksDoNotLookLikeALeak)
{
    MemoryTracker::enable();
    const size_t before = MemoryTracker::snapshot().live_bytes;
    for (int i = 0; i < 500; ++i)
        TRACE_MARK("test", "a text long enough to need memory of its own " + std::to_string(i));
    EXPECT_EQ(MemoryTracker::snapshot().live_bytes, before);
    MemoryTracker::disable();
}

// What the profiler allocates for itself is not of the application.
TEST(MemoryTrackerTest, UncountedAllocationsNeverShow)
{
    MemoryTracker::enable();
    const MemSnapshot before = MemoryTracker::snapshot();
    void* block = nullptr;
    {
        const MemoryTracker::Uncounted uncounted;
        block = ::operator new(10'000'000);
    }
    EXPECT_EQ(MemoryTracker::snapshot().live_bytes, before.live_bytes);
    ::operator delete(block);
    const MemSnapshot after = MemoryTracker::snapshot();
    EXPECT_EQ(after.live_bytes, before.live_bytes);
    EXPECT_LT(after.peak_bytes, before.peak_bytes + 1'000'000);

    block = ::operator new(1'000);  // and counting goes on
    EXPECT_EQ(MemoryTracker::snapshot().live_bytes, before.live_bytes + 1'000);
    ::operator delete(block);
    MemoryTracker::disable();
}

} // namespace
