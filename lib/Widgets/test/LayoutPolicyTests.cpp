// Qt parity of box layouts: how VBoxLayout and HBoxLayout share space between
// widgets with different size policies. Each test names the Qt rule it pins.
// The numbers follow qGeomCalc, see docs/plans/widgets-size-policy.md.
//
// The harness origin is (32, 32). ImGui's item spacing is 8 wide and 4 tall.

#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/Label.h"
#include "SNFWidgets/Layout.h"
#include "SNFWidgets/PushButton.h"
#include "imgui.h"

using namespace snf::widgets;

namespace {

constexpr float k_originX = 32.0f;
constexpr float k_originY = 32.0f;
constexpr float k_itemSpacingY = 4.0f;
constexpr float k_itemSpacingX = 8.0f;

// A widget that reports the hints it is told to and records what it was given.
class Probe final : public Widget
{
public:
    Probe(Size hint, Size minimum = Size{}) : m_hint(hint), m_minimum(minimum) {}

    Size sizeHint() const override { return m_hint; }
    Size minimumSizeHint() const override { return m_minimum; }

    float width = -1.0f;
    float height = -1.0f;
    float x = -1.0f;
    float y = -1.0f;
    int renders = 0;

protected:
    void renderImGui() override { renderImGuiConstrained(-1.0f, -1.0f); }

    void renderImGuiConstrained(float w, float h) override
    {
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        x = pos.x;
        y = pos.y;
        width = w;
        height = h;
        ++renders;
        ImGui::Dummy(ImVec2(std::max(1.0f, w > 0.0f ? w : m_hint.width), std::max(1.0f, h > 0.0f ? h : m_hint.height)));
    }

private:
    Size m_hint;
    Size m_minimum;
};

class TestVBox final : public VBoxLayout
{
public:
    void renderForTest(float w, float h) { renderImGuiConstrained(w, h); }
};

class TestHBox final : public HBoxLayout
{
public:
    void renderForTest(float w, float h) { renderImGuiConstrained(w, h); }
};

class BoxPolicyFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; }

    template <typename Box>
    void render(Box& box, float w, float h)
    {
        snf::widgets::test::ImGuiInteractionHarness harness;
        for (int i = 0; i < 2; ++i) {
            harness.beginFrame();
            box.renderForTest(w, h);
            harness.endFrame();
        }
    }

    snf::Application* app = nullptr;
};

}  // namespace

// Qt: a Fixed widget never grows, so the space it does not use goes to the gaps
// and both ends and the widget ends up centred (qGeomCalc, last resort).
TEST_F(BoxPolicyFixture, aFixedWidgetNeverGrowsAndIsCentred)
{
    TestVBox box;
    Probe a(Size{100.0f, 40.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    box.addWidget(&a);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 40.0f);
    // leftover 260 over 0 gaps + 2 ends = 130 at the top
    EXPECT_NEAR(a.y, k_originY + 130.0f, 0.01f);
}

// Qt: a Minimum widget can grow; alone, it takes all the space.
TEST_F(BoxPolicyFixture, aMinimumWidgetGrowsToTheSpace)
{
    TestVBox box;
    Probe a(Size{100.0f, 40.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Minimum);
    box.addWidget(&a);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 300.0f);
}

// Qt: when the widgets do not fit, a Minimum widget is pinned at its hint and
// the others give up the difference. 100 - 4 spacing = 96 for hints 40 and 100:
// the Preferred widget gives up 44 and gets 56.
TEST_F(BoxPolicyFixture, aMinimumWidgetKeepsItsHintWhileAnotherOneShrinks)
{
    TestVBox box;
    Probe a(Size{100.0f, 40.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Minimum);
    Probe b(Size{100.0f, 100.0f}, Size{10.0f, 10.0f});
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Preferred);
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 100.0f);

    EXPECT_FLOAT_EQ(a.height, 40.0f);
    EXPECT_FLOAT_EQ(b.height, 56.0f);
}

// Qt: a Maximum widget can shrink down to its minimum hint but never grows.
TEST_F(BoxPolicyFixture, aMaximumWidgetShrinksButNeverGrows)
{
    TestVBox big;
    Probe a(Size{100.0f, 100.0f}, Size{10.0f, 20.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Maximum);
    big.addWidget(&a);
    render(big, 400.0f, 300.0f);
    EXPECT_FLOAT_EQ(a.height, 100.0f);

    TestVBox small;
    Probe b(Size{100.0f, 100.0f}, Size{10.0f, 20.0f});
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Maximum);
    small.addWidget(&b);
    render(small, 400.0f, 60.0f);
    EXPECT_FLOAT_EQ(b.height, 60.0f);
}

// Qt: with no stretch, an Expanding widget gets the extra space before a
// Preferred one. 300 - 4 spacing = 296; the Preferred one keeps its hint 50.
TEST_F(BoxPolicyFixture, anExpandingWidgetTakesTheExtraBeforeAPreferredOne)
{
    TestVBox box;
    Probe a(Size{100.0f, 50.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Preferred);
    Probe b(Size{100.0f, 50.0f});
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Expanding);
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 50.0f);
    EXPECT_FLOAT_EQ(b.height, 246.0f);
}

// Qt: with no stretch and nothing expanding, the widgets that can grow share the
// extra equally. (300 - 4) / 2 = 148 each.
TEST_F(BoxPolicyFixture, withNothingExpandingTheGrowableWidgetsShareEqually)
{
    TestVBox box;
    Probe a(Size{100.0f, 50.0f});
    Probe b(Size{100.0f, 50.0f});
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 148.0f);
    EXPECT_FLOAT_EQ(b.height, 148.0f);
}

// Qt: a stretch factor wins over the policy. A is Expanding without stretch and
// B is Preferred with stretch 1: B takes the extra and A keeps its hint.
TEST_F(BoxPolicyFixture, stretchWinsOverThePolicy)
{
    TestVBox box;
    Probe a(Size{100.0f, 50.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Expanding);
    Probe b(Size{100.0f, 50.0f});
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Preferred);
    box.addWidget(&a);
    box.addWidget(&b, 1);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 50.0f);
    EXPECT_FLOAT_EQ(b.height, 246.0f);
}

// Qt: a maximum caps growth and what is left spreads over the gaps and ends.
// Max 100 alone in 300: the widget is 100 and sits 100 down.
TEST_F(BoxPolicyFixture, aMaximumCapsGrowthAndTheRestSpreadsOver)
{
    TestVBox box;
    Probe a(Size{100.0f, 50.0f});
    a.setMaximumSize(Size{kNoSizeLimit, 100.0f});
    box.addWidget(&a);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 100.0f);
    EXPECT_NEAR(a.y, k_originY + 100.0f, 0.01f);
}

// Qt: a hidden widget is empty: it takes no space and adds no spacing. Two
// Fixed widgets of 30 around it have one gap of 4; leftover 300 - 4 - 60 = 236
// over 1 gap + 2 ends.
TEST_F(BoxPolicyFixture, aHiddenWidgetTakesNoSpaceAndNoSpacing)
{
    TestVBox box;
    Probe a(Size{100.0f, 30.0f});
    Probe hidden(Size{100.0f, 30.0f});
    Probe c(Size{100.0f, 30.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    c.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    hidden.setVisible(false);
    box.addWidget(&a);
    box.addWidget(&hidden);
    box.addWidget(&c);

    render(box, 400.0f, 300.0f);

    const float extra = 236.0f / 3.0f;
    EXPECT_EQ(hidden.renders, 0);
    EXPECT_NEAR(a.y, k_originY + extra, 0.01f);
    EXPECT_NEAR(c.y, k_originY + extra + 30.0f + k_itemSpacingY + extra, 0.01f);
}

// Qt: the gap between two widgets is the spacing plus the shared extra.
TEST_F(BoxPolicyFixture, widgetsAreSeparatedBySpacingPlusTheSharedExtra)
{
    TestVBox box;
    Probe a(Size{100.0f, 30.0f});
    Probe b(Size{100.0f, 30.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 200.0f);

    // leftover 200 - 4 - 60 = 136 over 3 parts
    const float extra = 136.0f / 3.0f;
    EXPECT_NEAR(b.y - a.y, 30.0f + k_itemSpacingY + extra, 0.01f);
}

// Qt: addStretch() soaks up the extra space, so the widgets keep their size and
// stick to the other end.
TEST_F(BoxPolicyFixture, addStretchPushesFixedWidgetsToTheTop)
{
    TestVBox box;
    Probe a(Size{100.0f, 30.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    box.addWidget(&a);
    box.addStretch();

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 30.0f);
    EXPECT_NEAR(a.y, k_originY, 0.01f);
}

// Qt, cross axis: a widget that can grow across fills the width; a Fixed one
// keeps its hint.
TEST_F(BoxPolicyFixture, acrossTheBoxAFixedWidgetKeepsItsWidthAndOthersFill)
{
    TestVBox box;
    Probe fixed(Size{100.0f, 30.0f});
    fixed.setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    Probe filling(Size{100.0f, 30.0f});
    filling.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    box.addWidget(&fixed);
    box.addWidget(&filling);

    render(box, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(fixed.width, 100.0f);
    EXPECT_FLOAT_EQ(filling.width, 400.0f);
}

// Qt, QHBoxLayout: the same rules along the width. A Minimum widget keeps its
// hint and an Expanding one takes the rest: 400 - 8 spacing = 392, so 80 and 312.
TEST_F(BoxPolicyFixture, inARowAnExpandingWidgetTakesTheWidth)
{
    TestHBox box;
    Probe a(Size{80.0f, 20.0f});
    a.setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    Probe b(Size{80.0f, 20.0f});
    b.setSizePolicy(SizePolicy::Expanding, SizePolicy::Fixed);
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 100.0f);

    EXPECT_FLOAT_EQ(a.width, 80.0f);
    EXPECT_FLOAT_EQ(b.width, 312.0f);
}

// Qt, QHBoxLayout: across the row an Expanding widget fills the row height and a
// Fixed one keeps its hint, at the top.
TEST_F(BoxPolicyFixture, inARowAnExpandingWidgetFillsTheRowHeight)
{
    TestHBox box;
    Probe fixed(Size{80.0f, 20.0f});
    fixed.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    Probe expanding(Size{80.0f, 20.0f});
    expanding.setSizePolicy(SizePolicy::Preferred, SizePolicy::Expanding);
    box.addWidget(&fixed);
    box.addWidget(&expanding);

    render(box, 400.0f, 100.0f);

    EXPECT_FLOAT_EQ(fixed.height, 20.0f);
    EXPECT_FLOAT_EQ(expanding.height, 100.0f);
    EXPECT_NEAR(fixed.y, k_originY, 0.01f);
}

// Qt: a Fixed widget in a row is centred along the row, like in a column.
TEST_F(BoxPolicyFixture, inARowFixedWidgetsAreSpreadOverTheWidth)
{
    TestHBox box;
    Probe a(Size{80.0f, 20.0f});
    Probe b(Size{80.0f, 20.0f});
    a.setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    b.setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 400.0f, 100.0f);

    // leftover 400 - 8 - 160 = 232 over 1 gap + 2 ends
    const float extra = 232.0f / 3.0f;
    EXPECT_NEAR(a.x, k_originX + extra, 0.01f);
    EXPECT_NEAR(b.x, k_originX + extra + 80.0f + k_itemSpacingX + extra, 0.01f);
}

// A nested layout expands when one of its children does, so an outer box gives
// it the extra space (QWidgetItem::expandingDirections, layout case).
TEST_F(BoxPolicyFixture, aNestedLayoutExpandsWhenItsChildExpands)
{
    TestVBox outer;
    Probe top(Size{100.0f, 30.0f});
    top.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    VBoxLayout inner;
    Probe filler(Size{100.0f, 30.0f});
    filler.setSizePolicy(SizePolicy::Preferred, SizePolicy::Expanding);
    inner.addWidget(&filler);
    outer.addWidget(&top);
    outer.addWidget(&inner);

    render(outer, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(top.height, 30.0f);
    EXPECT_FLOAT_EQ(filler.height, 266.0f);
}

// Deliberate difference with qGeomCalc: below the sum of the minimums Qt shrinks
// the spacing first. In Qt a window never gets that small, but a Splitter or a
// ScrollArea here can, and the children are drawn at their own minimum, so a
// shrunk spacing would make them touch. The spacing is kept and the widgets
// give up the difference.
TEST_F(BoxPolicyFixture, belowTheMinimumsTheSpacingIsKept)
{
    TestHBox box;
    Probe a(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    Probe b(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 150.0f, 100.0f);

    EXPECT_NEAR(b.x - a.x - a.width, k_itemSpacingX, 0.01f);
}

// Deliberate difference with qGeomCalc: below the sum of the minimums Qt shrinks
// the items under their minimum. A column does not: controls have a height of
// their own, so a smaller slot would make a child overlap the next one and hide
// the cut from the layout checker. Items keep their minimum and the content
// overflows the end, where a ScrollArea can scroll it or a Window can grow.
TEST_F(BoxPolicyFixture, belowTheMinimumsAColumnKeepsTheMinimumAndOverflows)
{
    TestVBox box;
    Probe a(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    Probe b(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 100.0f, 30.0f);

    EXPECT_FLOAT_EQ(a.height, 20.0f);
    EXPECT_FLOAT_EQ(b.height, 20.0f);
    EXPECT_NEAR(b.y, a.y + 20.0f + k_itemSpacingY, 0.01f);
}

// A row does shrink under the minimums, as qGeomCalc does: widgets accept a
// narrower width and nothing spills out. The 8 px spacing stays: 150 - 8 = 142
// is shared in proportion to the minimums.
TEST_F(BoxPolicyFixture, belowTheMinimumsARowShrinksItsWidgets)
{
    TestHBox box;
    Probe a(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    Probe b(Size{100.0f, 20.0f}, Size{100.0f, 20.0f});
    box.addWidget(&a);
    box.addWidget(&b);

    render(box, 150.0f, 100.0f);

    EXPECT_FLOAT_EQ(a.width, 71.0f);
    EXPECT_FLOAT_EQ(b.width, 71.0f);
}

namespace {

class TestForm final : public FormLayout
{
public:
    void renderForTest(float w, float h) { renderImGuiConstrained(w, h); }
};

constexpr float k_rowPadding = 4.0f;  // ImGui's default CellPadding.y, twice

}  // namespace

// Qt, QFormLayout: with no row that expands, a stretch is added at the bottom,
// so rows keep their hint and the extra space stays under the last one.
TEST_F(BoxPolicyFixture, formRowsThatDoNotExpandKeepTheirHintAndLeaveTheExtraAtTheBottom)
{
    TestForm form;
    Probe a(Size{100.0f, 30.0f});
    Probe b(Size{100.0f, 30.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Preferred);
    form.addRow("A", &a);
    form.addRow("B", &b);

    render(form, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 30.0f);
    EXPECT_FLOAT_EQ(b.height, 30.0f);
    EXPECT_NEAR(b.y - a.y, 30.0f + k_rowPadding, 0.01f);
}

// Qt, QFormLayout: an expanding row takes the extra. Rows are 34 and 34 with
// the cell padding; 300 - 34 = 266 goes to the second, so its widget gets 262.
TEST_F(BoxPolicyFixture, anExpandingFormRowTakesTheExtra)
{
    TestForm form;
    Probe a(Size{100.0f, 30.0f});
    Probe b(Size{100.0f, 30.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Expanding);
    form.addRow("A", &a);
    form.addRow("B", &b);

    render(form, 400.0f, 300.0f);

    EXPECT_FLOAT_EQ(a.height, 30.0f);
    EXPECT_FLOAT_EQ(b.height, 262.0f);
}

// Qt, QFormLayout: the row height is the larger of the label and the field, and
// a field smaller than a label row is not squeezed below it.
TEST_F(BoxPolicyFixture, aFormRowIsAtLeastAsTallAsALabelRow)
{
    TestForm form;
    Probe a(Size{100.0f, 4.0f});
    Probe b(Size{100.0f, 4.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    b.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    form.addRow("A", &a);
    form.addRow("B", &b);

    render(form, 400.0f, 300.0f);

    EXPECT_GE(b.y - a.y, 4.0f + k_rowPadding);
}

// Same deliberate difference as a column: below the sum of the minimums the
// rows keep their minimum and the content overflows the end.
TEST_F(BoxPolicyFixture, belowTheMinimumsFormRowsKeepTheirMinimumAndOverflow)
{
    TestForm form;
    Probe a(Size{100.0f, 40.0f}, Size{100.0f, 40.0f});
    Probe b(Size{100.0f, 40.0f}, Size{100.0f, 40.0f});
    form.addRow("A", &a);
    form.addRow("B", &b);

    render(form, 400.0f, 50.0f);

    EXPECT_FLOAT_EQ(a.height, 40.0f);
    EXPECT_FLOAT_EQ(b.height, 40.0f);
}

// The minimum of the form is the sum of its rows, each at least a label row tall.
TEST_F(BoxPolicyFixture, aFormMinimumIsTheSumOfItsRowMinimums)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    TestForm form;
    Probe a(Size{100.0f, 40.0f}, Size{100.0f, 40.0f});
    Probe b(Size{100.0f, 40.0f}, Size{100.0f, 40.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    form.addRow("A", &a);
    form.addRow("B", &b);

    EXPECT_FLOAT_EQ(form.minimumSizeHint().height, 2.0f * (40.0f + k_rowPadding));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
}

// Qt: a Fixed row cannot shrink, so its minimum is its hint and not the smaller
// minimum hint of the widget. The form's minimum must agree with its layout.
TEST_F(BoxPolicyFixture, aFixedFormRowCountsItsHintInTheMinimum)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    TestForm form;
    Probe a(Size{100.0f, 40.0f}, Size{100.0f, 10.0f});
    a.setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    form.addRow("A", &a);

    EXPECT_FLOAT_EQ(form.minimumSizeHint().height, 40.0f + k_rowPadding);
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
}
