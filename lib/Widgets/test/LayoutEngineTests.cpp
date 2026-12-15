// Tests of the space-distribution engine, a port of Qt's qGeomCalc and of the
// qSmartMinSize / qSmartMaxSize rules that turn a size policy into limits.
//
// Every expected number was worked out by hand from the algorithm in
// qtbase/src/widgets/kernel/qlayoutengine.cpp, and the comment above each test
// shows the working. The engine is pure, so none of this needs ImGui.

#include <gtest/gtest.h>

#include <numeric>

#include "SNFWidgets/LayoutEngine.h"

using namespace snf::widgets;

namespace {

AxisItem item(float hint,
              float minimum = 0.0f,
              float maximum = kNoSizeLimit,
              bool expansive = false,
              int stretch = 0,
              bool empty = false)
{
    AxisItem result;
    result.hint = hint;
    result.minimum = minimum;
    result.maximum = maximum;
    result.expansive = expansive;
    result.stretch = stretch;
    result.empty = empty;
    return result;
}

float total(const Distribution& d) { return std::accumulate(d.sizes.begin(), d.sizes.end(), 0.0f); }

}  // namespace

TEST(LayoutEngine, noItemsGiveNoSizes) { EXPECT_TRUE(distributeSpace({}, 100.0f, 4.0f).sizes.empty()); }

// One item, no limits: it takes the whole space (case 3, n = 1).
TEST(LayoutEngine, aLoneGrowableItemTakesAllTheSpace)
{
    const auto d = distributeSpace({item(50.0f)}, 200.0f, 4.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 200.0f);
}

// Case 1, space < sum of minimums. Minimums 100, 100, 100 and space 150:
// sorted [100,100,100]; the first pass gives used = 100 * 3 = 300 > 150, so
// idx = 0, deficit = 300 - 150 = 150, items = 3, cap = 100 - 150 / 3 = 50.
TEST(LayoutEngine, belowTheMinimumsTheBiggestGiveWayFirstEqualMinimums)
{
    const auto d = distributeSpace({item(200, 100), item(200, 100), item(200, 100)}, 150.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[2], 50.0f);
}

// Case 1 with minimums 50 and 200 and space 150: sorted [50,200]. idx 0: used =
// 50 * 2 = 100 < 150, sum = 50. idx 1: used = 50 + 200 * 1 = 250, sum = 250,
// idx = 2. Then idx = 1, deficit = 250 - 150 = 100, items = 1, cap = 200 - 100 = 100.
// Sizes: min(50, 100) = 50 and min(200, 100) = 100.
TEST(LayoutEngine, belowTheMinimumsOnlyTheBiggestAreCut)
{
    const auto d = distributeSpace({item(300, 50), item(300, 200)}, 150.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 100.0f);
}

// Case 1 also shrinks the spacing. Minimums 50 + 50 and spacing 10: the minimum
// total is 110. With space 55 the spacing becomes 10 * 55 / 110 = 5, leaving 50
// for the items: cap = 50 - (100 - 50) / 2 = 25 each.
TEST(LayoutEngine, belowTheMinimumsTheSpacingShrinksInProportion)
{
    const auto d = distributeSpace({item(100, 50), item(100, 50)}, 55.0f, 10.0f);
    EXPECT_FLOAT_EQ(d.spacing, 5.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 25.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 25.0f);
}

// Case 2, between the minimums and the hints. Hint 100, minimum 40, three items,
// space 240: overdraft = 300 - 240 = 60, each gives 60 / 3 = 20, so 80 each.
// The shrink is equal, not in proportion to the hints.
TEST(LayoutEngine, betweenMinimumAndHintEveryItemGivesTheSameAmount)
{
    const auto d = distributeSpace({item(100, 40), item(100, 40), item(100, 40)}, 240.0f, 0.0f);
    for (const float size : d.sizes) {
        EXPECT_FLOAT_EQ(size, 80.0f);
    }
}

// Case 2 with unequal hints: hints 200 and 100, minimums 0, space 240: overdraft
// 60, each gives 30, so 170 and 70.
TEST(LayoutEngine, betweenMinimumAndHintUnequalHintsStillGiveEqualAmounts)
{
    const auto d = distributeSpace({item(200), item(100)}, 240.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 170.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 70.0f);
}

// Case 2, an item that cannot give enough is pinned at its minimum and the rest
// give more. A: hint 100 minimum 95. B: hint 100 minimum 0. Space 150: overdraft
// 50, each 25; A would be 75 < 95, so A = 95 and overdraft = 50 - 5 = 45, B = 55.
TEST(LayoutEngine, anItemThatHitsItsMinimumIsPinnedAndTheOthersGiveMore)
{
    const auto d = distributeSpace({item(100, 95), item(100, 0)}, 150.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 95.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 55.0f);
}

// Case 2, an item whose minimum is at least its hint (a Fixed one) keeps its
// hint. A: hint 100 minimum 100. B: hint 100 minimum 0. Space 150: A = 100, B = 50.
TEST(LayoutEngine, anItemWithMinimumAtLeastItsHintDoesNotShrink)
{
    const auto d = distributeSpace({item(100, 100), item(100, 0)}, 150.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 100.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 50.0f);
}

// Case 3, stretch 1 and 2 with no hint: the space is shared 100 / 200.
TEST(LayoutEngine, extraSpaceFollowsTheStretch)
{
    const auto d =
        distributeSpace({item(0, 0, kNoSizeLimit, false, 1), item(0, 0, kNoSizeLimit, false, 2)}, 300.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 100.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 200.0f);
}

// A stretched item has its minimum as its smart hint, not its hint, so the hint
// of a stretched table does not take space before the others.
TEST(LayoutEngine, aStretchedItemDoesNotReserveItsHint)
{
    const auto d = distributeSpace({item(400, 20, kNoSizeLimit, false, 1), item(40)}, 100.0f, 0.0f);
    // The second keeps 40 (its hint, fixed by case 3's deficit step), the first gets 60.
    EXPECT_FLOAT_EQ(d.sizes[0], 60.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 40.0f);
}

// Case 3, a maximum is a cap and the rest is shared again. Stretch 1 and 1,
// maximum 50 on the first, space 300: the trial gives 150 each, so the first is
// pinned at 50 and the second takes the remaining 250.
TEST(LayoutEngine, anItemAtItsMaximumIsPinnedAndTheRestTakesTheRest)
{
    const auto d = distributeSpace({item(0, 0, 50.0f, false, 1), item(0, 0, kNoSizeLimit, false, 1)}, 300.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 250.0f);
}

// Case 3, with no stretch the expanding item gets the extra space. A is expansive
// with hint 50, B is not and has hint 50. Space 200: the trial gives A 200 and B 0;
// B is below its hint so it is pinned at 50, and A takes the remaining 150.
TEST(LayoutEngine, withoutStretchTheExpandingItemTakesTheExtraSpace)
{
    const auto d = distributeSpace({item(50, 0, kNoSizeLimit, true), item(50)}, 200.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 150.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 50.0f);
}

// Case 3, with no stretch and no expanding item, all that can grow share equally.
TEST(LayoutEngine, withoutStretchOrExpandingTheGrowableItemsShareEqually)
{
    const auto d = distributeSpace({item(50), item(50)}, 200.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 100.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 100.0f);
}

// Case 3, an item whose maximum is its hint (a Fixed one) never grows.
TEST(LayoutEngine, anItemWithMaximumAtMostItsHintNeverGrows)
{
    const auto d = distributeSpace({item(50, 50, 50), item(50)}, 200.0f, 0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 150.0f);
}

// When nothing can take the extra space it is spread over the gaps and the two
// ends. Two Fixed items of 50, spacing 10, space 300: the leftover is
// 300 - 10 - 100 = 190, divided over 1 gap + 2 ends = 3 parts of 63.33.
TEST(LayoutEngine, leftoverSpaceIsSpreadOverTheGapsAndTheEnds)
{
    const auto d = distributeSpace({item(50, 50, 50), item(50, 50, 50)}, 300.0f, 10.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 50.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 50.0f);
    EXPECT_NEAR(d.extraGap, 190.0f / 3.0f, 0.001f);
    EXPECT_FLOAT_EQ(d.spacing, 10.0f);
}

// A hidden item takes no space and adds no spacing: three items of which the
// middle is empty have one gap, not two.
TEST(LayoutEngine, anEmptyItemAddsNoSpacing)
{
    const auto d = distributeSpace({item(50, 50, 50), item(0, 0, 0, false, 0, true), item(50, 50, 50)}, 300.0f, 10.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 0.0f);
    // leftover 300 - 10 - 100 = 190 over 1 gap + 2 ends
    EXPECT_NEAR(d.extraGap, 190.0f / 3.0f, 0.001f);
}

// The sizes of a distribution never add up to more than the space when the
// minimums fit.
TEST(LayoutEngine, sizesNeverExceedTheSpaceWhenTheMinimumsFit)
{
    const std::vector<AxisItem> items = {item(100, 30), item(200, 60, kNoSizeLimit, false, 2), item(50, 50, 50)};
    for (float space = 160.0f; space <= 700.0f; space += 10.0f) {
        const auto d = distributeSpace(items, space, 6.0f);
        EXPECT_LE(total(d) + 12.0f, space + 0.01f) << "space " << space;
    }
}

// Stretch 1, 1, 2 with minimums of 100 and space 350: the trial gives 87.5, 87.5
// and 175. The first two are below their smart hint (100), so they are pinned at
// 100 and the last takes 150. The sum is exactly the space.
TEST(LayoutEngine, unevenStretchPinsTheSmallestAtTheirMinimum)
{
    const auto d = distributeSpace({item(100, 100, kNoSizeLimit, false, 1),
                                    item(100, 100, kNoSizeLimit, false, 1),
                                    item(100, 100, kNoSizeLimit, false, 2)},
                                   350.0f,
                                   0.0f);
    EXPECT_FLOAT_EQ(d.sizes[0], 100.0f);
    EXPECT_FLOAT_EQ(d.sizes[1], 100.0f);
    EXPECT_FLOAT_EQ(d.sizes[2], 150.0f);
}

// qSmartMinSize: a policy that cannot shrink has the larger of the hint and the
// minimum hint as its minimum.
TEST(LayoutEngine, smartMinimumOfAPolicyThatCannotShrinkIsTheLargerHint)
{
    const AxisItem fixed = axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Fixed, 0, false);
    EXPECT_FLOAT_EQ(fixed.minimum, 100.0f);

    const AxisItem minimum = axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Minimum, 0, false);
    EXPECT_FLOAT_EQ(minimum.minimum, 100.0f);
}

// qSmartMinSize: a policy that can shrink has the minimum hint as its minimum.
TEST(LayoutEngine, smartMinimumOfAPolicyThatCanShrinkIsTheMinimumHint)
{
    for (const SizePolicy policy : {SizePolicy::Maximum, SizePolicy::Preferred, SizePolicy::Expanding}) {
        const AxisItem result = axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, policy, 0, false);
        EXPECT_FLOAT_EQ(result.minimum, 30.0f) << static_cast<int>(policy);
    }
}

// qSmartMinSize: an ignored policy has no minimum, and an explicit minimum
// replaces whatever the policy gave.
TEST(LayoutEngine, smartMinimumIgnoredAndExplicit)
{
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Ignored, 0, false).minimum, 0.0f);
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 10.0f, kNoSizeLimit, SizePolicy::Fixed, 0, false).minimum, 10.0f);
}

// qSmartMinSize: the minimum is bounded by the explicit maximum.
TEST(LayoutEngine, smartMinimumIsBoundedByTheMaximum)
{
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, 60.0f, SizePolicy::Fixed, 0, false).minimum, 60.0f);
}

// qSmartMaxSize: with no explicit maximum, a policy that cannot grow has the
// larger hint as its maximum; one that can grow has no limit.
TEST(LayoutEngine, smartMaximumFollowsTheGrowFlag)
{
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Fixed, 0, false).maximum, 100.0f);
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Maximum, 0, false).maximum, 100.0f);
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Preferred, 0, false).maximum,
                    kNoSizeLimit);
    EXPECT_FLOAT_EQ(axisItemFor(100.0f, 30.0f, 0.0f, 250.0f, SizePolicy::Fixed, 0, false).maximum, 250.0f);
}

// An item is expansive if its policy expands or its stretch is above zero.
TEST(LayoutEngine, expansiveComesFromThePolicyOrTheStretch)
{
    EXPECT_TRUE(axisItemFor(10.0f, 0.0f, 0.0f, kNoSizeLimit, SizePolicy::Expanding, 0, false).expansive);
    EXPECT_TRUE(axisItemFor(10.0f, 0.0f, 0.0f, kNoSizeLimit, SizePolicy::MinimumExpanding, 0, false).expansive);
    EXPECT_FALSE(axisItemFor(10.0f, 0.0f, 0.0f, kNoSizeLimit, SizePolicy::Preferred, 0, false).expansive);
    EXPECT_TRUE(axisItemFor(10.0f, 0.0f, 0.0f, kNoSizeLimit, SizePolicy::Preferred, 2, false).expansive);
}

// A hidden widget is an empty item with no size at all.
TEST(LayoutEngine, aHiddenWidgetIsAnEmptyItemOfSizeZero)
{
    const AxisItem result = axisItemFor(100.0f, 30.0f, 0.0f, kNoSizeLimit, SizePolicy::Expanding, 3, true);
    EXPECT_TRUE(result.empty);
    EXPECT_FLOAT_EQ(result.hint, 0.0f);
    EXPECT_FLOAT_EQ(result.minimum, 0.0f);
    EXPECT_FLOAT_EQ(result.maximum, 0.0f);
}
