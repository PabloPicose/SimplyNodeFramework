#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/CheckBox.h"
#include "SNFWidgets/ComboBox.h"
#include "SNFWidgets/FileOpenButton.h"
#include "SNFWidgets/FileSaveButton.h"
#include "SNFWidgets/Label.h"
#include "SNFWidgets/LineEdit.h"
#include "SNFWidgets/ProgressBar.h"
#include "SNFWidgets/PushButton.h"
#include "SNFWidgets/RadioButton.h"
#include "SNFWidgets/ScrollArea.h"
#include "SNFWidgets/Slider.h"
#include "SNFWidgets/SpinBox.h"
#include "SNFWidgets/Splitter.h"
#include "SNFWidgets/StackedWidget.h"
#include "SNFWidgets/TableView.h"
#include "SNFWidgets/Tabs.h"
#include "SNFWidgets/TextEdit.h"
#include "SNFWidgets/Widget.h"
#include "SNFWidgets/Window.h"
#include "imgui.h"

using namespace snf::widgets;

namespace {

class Plain final : public Widget
{
public:
    Size sizeHint() const override { return Size{200.0f, 100.0f}; }
    Size minimumSizeHint() const override { return Size{50.0f, 30.0f}; }

protected:
    void renderImGui() override {}
};

class SizePolicyFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; }

    snf::Application* app = nullptr;
};

}  // namespace

// Qt: QWidget uses Preferred in both directions by default.
TEST_F(SizePolicyFixture, defaultPolicyIsPreferredInBothDirections)
{
    Plain widget;
    EXPECT_EQ(widget.horizontalPolicy(), SizePolicy::Preferred);
    EXPECT_EQ(widget.verticalPolicy(), SizePolicy::Preferred);
}

TEST_F(SizePolicyFixture, policyRoundTripsPerAxis)
{
    Plain widget;
    widget.setSizePolicy(SizePolicy::Expanding, SizePolicy::Fixed);

    EXPECT_EQ(widget.horizontalPolicy(), SizePolicy::Expanding);
    EXPECT_EQ(widget.verticalPolicy(), SizePolicy::Fixed);
}

// Qt: each policy is a combination of grow, shrink, expand and ignore flags.
TEST_F(SizePolicyFixture, policyFlagsMatchQt)
{
    struct Row {
        SizePolicy policy;
        bool grow;
        bool shrink;
        bool expand;
        bool ignore;
    };
    const Row rows[] = {
        {SizePolicy::Fixed, false, false, false, false},
        {SizePolicy::Minimum, true, false, false, false},
        {SizePolicy::Maximum, false, true, false, false},
        {SizePolicy::Preferred, true, true, false, false},
        {SizePolicy::Expanding, true, true, true, false},
        {SizePolicy::MinimumExpanding, true, false, true, false},
        {SizePolicy::Ignored, true, true, false, true},
    };

    for (const Row& row : rows) {
        const int index = static_cast<int>(row.policy);
        EXPECT_EQ(canGrow(row.policy), row.grow) << index;
        EXPECT_EQ(canShrink(row.policy), row.shrink) << index;
        EXPECT_EQ(wantsExpand(row.policy), row.expand) << index;
        EXPECT_EQ(ignoresHint(row.policy), row.ignore) << index;
    }
}

// Qt: with no explicit minimum, the minimum is minimumSizeHint().
TEST_F(SizePolicyFixture, minimumSizeFallsBackToTheMinimumSizeHint)
{
    Plain widget;
    EXPECT_FLOAT_EQ(widget.minimumSize().width, 50.0f);
    EXPECT_FLOAT_EQ(widget.minimumSize().height, 30.0f);
}

// Qt: an explicit minimum replaces the hint, even when it is smaller.
TEST_F(SizePolicyFixture, explicitMinimumWinsOverTheHintOnThatAxisOnly)
{
    Plain widget;
    widget.setMinimumSize(Size{10.0f, 0.0f});

    EXPECT_FLOAT_EQ(widget.minimumSize().width, 10.0f);
    EXPECT_FLOAT_EQ(widget.minimumSize().height, 30.0f);
}

// Qt: the maximum is unlimited until it is set.
TEST_F(SizePolicyFixture, maximumDefaultsToNoLimit)
{
    Plain widget;
    EXPECT_FLOAT_EQ(widget.maximumSize().width, kNoSizeLimit);
    EXPECT_FLOAT_EQ(widget.maximumSize().height, kNoSizeLimit);

    widget.setMaximumSize(Size{300.0f, kNoSizeLimit});
    EXPECT_FLOAT_EQ(widget.maximumSize().width, 300.0f);
    EXPECT_FLOAT_EQ(widget.maximumSize().height, kNoSizeLimit);
}

// Qt: setFixedSize sets the minimum and the maximum to the same size.
TEST_F(SizePolicyFixture, fixedSizeSetsMinimumAndMaximum)
{
    Plain widget;
    widget.setFixedSize(Size{120.0f, 40.0f});

    EXPECT_FLOAT_EQ(widget.minimumSize().width, 120.0f);
    EXPECT_FLOAT_EQ(widget.minimumSize().height, 40.0f);
    EXPECT_FLOAT_EQ(widget.maximumSize().width, 120.0f);
    EXPECT_FLOAT_EQ(widget.maximumSize().height, 40.0f);
}

TEST_F(SizePolicyFixture, negativeSizesAreClampedToZero)
{
    Plain widget;
    widget.setMinimumSize(Size{-5.0f, -1.0f});
    widget.setMaximumSize(Size{-5.0f, -1.0f});

    // A zero minimum means "none", so the hint is used.
    EXPECT_FLOAT_EQ(widget.minimumSize().width, 50.0f);
    EXPECT_FLOAT_EQ(widget.maximumSize().width, 0.0f);
    EXPECT_FLOAT_EQ(widget.maximumSize().height, 0.0f);
}

// Window keeps its own setMinimumSize(width, height); the Widget overload that
// takes a Size must stay reachable on it.
TEST_F(SizePolicyFixture, windowKeepsBothMinimumSizeOverloads)
{
    Window window("SizePolicyWindow");
    window.setMinimumSize(200.0f, 100.0f);
    EXPECT_FLOAT_EQ(window.minimumWidth(), 200.0f);

    window.setMinimumSize(Size{300.0f, 0.0f});
    EXPECT_FLOAT_EQ(window.Widget::minimumSize().width, 300.0f);
}

namespace {

void expectPolicy(const Widget& widget, const char* name, SizePolicy horizontal, SizePolicy vertical)
{
    EXPECT_EQ(widget.horizontalPolicy(), horizontal) << name << " horizontal";
    EXPECT_EQ(widget.verticalPolicy(), vertical) << name << " vertical";
}

}  // namespace

// Qt: the default policy of each widget class, read from the constructors in
// qtbase (qabstractbutton.cpp, qlabel.cpp, qlineedit_p.cpp, qslider.cpp,
// qcombobox.cpp, qabstractspinbox.cpp, qprogressbar.cpp,
// qabstractscrollarea.cpp, qtabwidget.cpp, qsplitter.cpp).
TEST_F(SizePolicyFixture, buttonsAreMinimumWideAndFixedTall)
{
    PushButton button("A");
    CheckBox check("A");
    RadioButton radio("A");
    FileOpenButton open("A");
    FileSaveButton save("A");

    expectPolicy(button, "PushButton", SizePolicy::Minimum, SizePolicy::Fixed);
    expectPolicy(check, "CheckBox", SizePolicy::Minimum, SizePolicy::Fixed);
    expectPolicy(radio, "RadioButton", SizePolicy::Minimum, SizePolicy::Fixed);
    expectPolicy(open, "FileOpenButton", SizePolicy::Minimum, SizePolicy::Fixed);
    expectPolicy(save, "FileSaveButton", SizePolicy::Minimum, SizePolicy::Fixed);
}

TEST_F(SizePolicyFixture, inputsFollowQt)
{
    LineEdit line("A");
    Slider slider("A");
    ProgressBar bar;
    SpinBox spin("A", 0, 10);
    ComboBox combo("A");

    expectPolicy(line, "LineEdit", SizePolicy::Expanding, SizePolicy::Fixed);
    expectPolicy(slider, "Slider", SizePolicy::Expanding, SizePolicy::Fixed);
    expectPolicy(bar, "ProgressBar", SizePolicy::Expanding, SizePolicy::Fixed);
    expectPolicy(spin, "SpinBox", SizePolicy::Minimum, SizePolicy::Fixed);
    expectPolicy(combo, "ComboBox", SizePolicy::Preferred, SizePolicy::Fixed);
}

// A deliberate difference with Qt: QLabel is Preferred tall and centres its
// text in the extra height, while this Label draws at the top, so a taller
// Label would only push the rows apart. See docs/plans/widgets-size-policy.md.
TEST_F(SizePolicyFixture, labelIsPreferredWideAndFixedTall)
{
    Label label("A");
    expectPolicy(label, "Label", SizePolicy::Preferred, SizePolicy::Fixed);
}

TEST_F(SizePolicyFixture, viewsAndContainersExpandInBothDirections)
{
    TextEdit text("A");
    TableView table;
    ScrollArea area;
    Tabs tabs;

    expectPolicy(text, "TextEdit", SizePolicy::Expanding, SizePolicy::Expanding);
    expectPolicy(table, "TableView", SizePolicy::Expanding, SizePolicy::Expanding);
    expectPolicy(area, "ScrollArea", SizePolicy::Expanding, SizePolicy::Expanding);
    expectPolicy(tabs, "Tabs", SizePolicy::Expanding, SizePolicy::Expanding);
}

// Qt: QStackedWidget sets no policy of its own, so it stays Preferred.
TEST_F(SizePolicyFixture, stackedWidgetKeepsThePreferredDefault)
{
    StackedWidget stack;
    expectPolicy(stack, "StackedWidget", SizePolicy::Preferred, SizePolicy::Preferred);
}

// Qt: QSplitter is Expanding along its direction and Preferred across it, and
// switching the orientation transposes the policy.
TEST_F(SizePolicyFixture, splitterPolicyFollowsItsOrientation)
{
    Splitter horizontal(Splitter::Orientation::Horizontal);
    Splitter vertical(Splitter::Orientation::Vertical);
    expectPolicy(horizontal, "horizontal Splitter", SizePolicy::Expanding, SizePolicy::Preferred);
    expectPolicy(vertical, "vertical Splitter", SizePolicy::Preferred, SizePolicy::Expanding);

    horizontal.setOrientation(Splitter::Orientation::Vertical);
    expectPolicy(horizontal, "switched Splitter", SizePolicy::Preferred, SizePolicy::Expanding);
}

// Qt: a policy set by the user is kept when the orientation changes
// (WA_WState_OwnSizePolicy).
TEST_F(SizePolicyFixture, splitterKeepsAPolicyTheUserSet)
{
    Splitter splitter(Splitter::Orientation::Horizontal);
    splitter.setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    splitter.setOrientation(Splitter::Orientation::Vertical);

    expectPolicy(splitter, "user policy", SizePolicy::Fixed, SizePolicy::Fixed);
}
