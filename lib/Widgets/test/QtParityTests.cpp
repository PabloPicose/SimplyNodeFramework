// Qt parity tests.
//
// The widgets should behave like Qt Widgets. Each test here pins one Qt rule so
// that it cannot drift. The pattern is:
//
//   * the suite is named for the area:  QtParityTabs, QtParityWindow, ...
//   * the test name is the rule in plain words
//   * a comment above names the Qt class that defines the rule
//   * the body reads Given / When / Then
//
// A rule that is not implemented yet is added as a failing test first, then
// fixed. docs/guides/qt-parity.md lists the rules and where they are tested.

#include <SNFCore/AbstractTableModel.h>
#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <algorithm>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/Label.h"
#include "SNFWidgets/Layout.h"
#include "SNFWidgets/LayoutCheck.h"
#include "SNFWidgets/LineEdit.h"
#include "SNFWidgets/PushButton.h"
#include "SNFWidgets/TableView.h"
#include "SNFWidgets/Tabs.h"
#include "WindowTestSupport.h"
#include "imgui.h"

using namespace snf::widgets;
using snf::widgets::test::TestWindow;
using snf::widgets::test::WindowRig;

namespace {

class RowsModel final : public snf::AbstractTableModel
{
public:
    int rowCount() const override { return 60; }
    int columnCount() const override { return 3; }
    std::string data(int row, int column) const override
    {
        return "row " + std::to_string(row) + " col " + std::to_string(column);
    }
    std::string headerData(int section) const override { return "Col " + std::to_string(section); }
};

// A page that is wide and short: a row of buttons.
Widget* makeWidePage(snf::Node* parent)
{
    auto* row = new HBoxLayout(parent);
    for (const char* text : {"First wide button", "Second wide button", "Third wide button", "Fourth wide button"}) {
        row->addWidget(new PushButton(text, row));
    }
    return row;
}

// A page that is narrow and tall: a column of labels.
Widget* makeTallPage(snf::Node* parent)
{
    auto* column = new VBoxLayout(parent);
    for (int i = 0; i < 12; ++i) {
        column->addWidget(new Label("Tall " + std::to_string(i), column));
    }
    return column;
}

class QtParityFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; }

    // Hints measure text, so they need a live ImGui frame.
    template <typename Fn>
    void inFrame(Fn&& fn)
    {
        snf::widgets::test::ImGuiInteractionHarness harness;
        harness.beginFrame();
        fn();
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        harness.endFrame();
    }

    snf::Application* app = nullptr;
    RowsModel model;
};

}  // namespace

// Qt: QTabWidget -> QStackedLayout::minimumSize() takes the maximum over ALL
// pages, not only the visible one.
TEST_F(QtParityFixture, tabsMinimumSizeIsTheLargestOfAllPages)
{
    // Given a wide page and a tall page
    Tabs tabs;
    Widget* wide = makeWidePage(&tabs);
    Widget* tall = makeTallPage(&tabs);
    tabs.addTab("Wide", wide);
    tabs.addTab("Tall", tall);

    inFrame([&] {
        const Size min = tabs.minimumSizeHint();
        // Then the minimum covers the widest and the tallest page
        EXPECT_GE(min.width, wide->minimumSizeHint().width);
        EXPECT_GE(min.height, tall->minimumSizeHint().height + ImGui::GetFrameHeightWithSpacing());
    });
}

// Qt: the same rule means switching tabs does not change the minimum size.
TEST_F(QtParityFixture, switchingTabsDoesNotChangeTheMinimumSize)
{
    Tabs tabs;
    tabs.addTab("Wide", makeWidePage(&tabs));
    tabs.addTab("Tall", makeTallPage(&tabs));

    inFrame([&] {
        tabs.setCurrentIndex(0);
        const Size first = tabs.minimumSizeHint();
        tabs.setCurrentIndex(1);
        const Size second = tabs.minimumSizeHint();
        EXPECT_FLOAT_EQ(first.width, second.width);
        EXPECT_FLOAT_EQ(first.height, second.height);
    });
}

// Qt: a top-level window never changes size by itself when the user switches
// tabs; it was already at least as big as the most demanding page.
TEST_F(QtParityFixture, switchingTabsNeverResizesTheWindow)
{
    TestWindow window("TabSwitchWindow");
    window.setInitialSize(700.0f, 500.0f);
    window.setInitialPosition(20.0f, 20.0f);
    window.setResizable(true);
    auto* layout = new VBoxLayout(&window);
    window.setLayout(layout);
    auto* tabs = new Tabs(&window);
    layout->addWidget(tabs, 1);
    tabs->addTab("Wide", makeWidePage(tabs));
    tabs->addTab("Tall", makeTallPage(tabs));

    WindowRig rig(window, "TabSwitchWindow");
    rig.frames(3);
    const ImVec2 before = rig.size();

    tabs->setCurrentIndex(1);
    rig.frames(3);
    const ImVec2 afterTall = rig.size();
    tabs->setCurrentIndex(0);
    rig.frames(3);
    const ImVec2 afterWide = rig.size();

    EXPECT_FLOAT_EQ(afterTall.x, before.x);
    EXPECT_FLOAT_EQ(afterTall.y, before.y);
    EXPECT_FLOAT_EQ(afterWide.x, before.x);
    EXPECT_FLOAT_EQ(afterWide.y, before.y);
}

// Qt: the smallest the window can be dragged to is the same on every tab,
// because it comes from the largest page.
TEST_F(QtParityFixture, windowStopsAtTheSameMinimumOnEveryTab)
{
    ImVec2 sizes[2];
    for (int current = 0; current < 2; ++current) {
        TestWindow window("TabMinWindow");
        window.setInitialSize(700.0f, 500.0f);
        window.setInitialPosition(20.0f, 20.0f);
        window.setResizable(true);
        auto* layout = new VBoxLayout(&window);
        window.setLayout(layout);
        auto* tabs = new Tabs(&window);
        layout->addWidget(tabs, 1);
        tabs->addTab("Wide", makeWidePage(tabs));
        tabs->addTab("Tall", makeTallPage(tabs));
        tabs->setCurrentIndex(current);

        sizes[current] = snf::widgets::test::dragCornerTo(window, "TabMinWindow", ImVec2(21.0f, 21.0f));
    }

    EXPECT_FLOAT_EQ(sizes[0].x, sizes[1].x);
    EXPECT_FLOAT_EQ(sizes[0].y, sizes[1].y);
}

// Qt: a QTabWidget inside a QTabWidget page adds both tab bars to the minimum.
TEST_F(QtParityFixture, nestedTabsMinimumIncludesBothTabBars)
{
    Tabs outer;
    auto* inner = new Tabs(&outer);
    auto* table = new TableView(inner);
    table->setModel(&model);
    inner->addTab("Rows", table);
    inner->addTab("Tall", makeTallPage(inner));
    outer.addTab("Inner", inner);
    outer.addTab("Wide", makeWidePage(&outer));

    inFrame([&] {
        const Size innerMin = inner->minimumSizeHint();
        const Size outerMin = outer.minimumSizeHint();
        EXPECT_GE(outerMin.height, innerMin.height + ImGui::GetFrameHeightWithSpacing());
        EXPECT_GE(outerMin.width, innerMin.width);
    });
}

// Qt: a screen given exactly its minimum size shows every widget, whichever
// tab is selected at each level.
TEST_F(QtParityFixture, nestedTabsFitAtTheirMinimumForEveryTabCombination)
{
    auto* root = new VBoxLayout();
    auto* outer = new Tabs(root);
    root->addWidget(outer, 1);
    auto* inner = new Tabs(outer);
    auto* table = new TableView(inner);
    table->setModel(&model);
    inner->addTab("Rows", table);
    inner->addTab("Tall", makeTallPage(inner));
    outer->addTab("Inner", inner);
    outer->addTab("Wide", makeWidePage(outer));
    outer->addTab("Tall", makeTallPage(outer));

    Size min{};
    inFrame([&] { min = root->minimumSizeHint(); });

    for (int o = 0; o < outer->count(); ++o) {
        for (int i = 0; i < inner->count(); ++i) {
            outer->setCurrentIndex(o);
            inner->setCurrentIndex(i);
            for (const auto& issue : checkLayout(*root, {min.width, min.height})) {
                ADD_FAILURE() << issue.message << " (outer tab " << o << ", inner tab " << i << ") at " << min.width
                              << "x" << min.height;
            }
        }
    }
    delete root;
}
