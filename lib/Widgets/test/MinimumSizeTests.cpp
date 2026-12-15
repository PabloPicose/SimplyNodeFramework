#include <SNFCore/AbstractTableModel.h>
#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <algorithm>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/CheckBox.h"
#include "SNFWidgets/ComboBox.h"
#include "SNFWidgets/FileOpenButton.h"
#include "SNFWidgets/FileSaveButton.h"
#include "SNFWidgets/Label.h"
#include "SNFWidgets/Layout.h"
#include "SNFWidgets/LayoutCheck.h"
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
#include "imgui.h"

using namespace snf::widgets;

namespace {

class RowsModel final : public snf::AbstractTableModel
{
public:
    int rowCount() const override { return 50; }
    int columnCount() const override { return 3; }
    std::string data(int row, int column) const override
    {
        return "row " + std::to_string(row) + " col " + std::to_string(column);
    }
    std::string headerData(int section) const override { return "Col " + std::to_string(section); }
};

// Hints measure text, so they need a live ImGui frame.
class MinimumSizeFixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = new snf::Application(0, nullptr);
        harness = new snf::widgets::test::ImGuiInteractionHarness();
        harness->beginFrame();
    }

    void TearDown() override
    {
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        harness->endFrame();
        delete harness;
        delete app;
    }

    snf::Application* app = nullptr;
    snf::widgets::test::ImGuiInteractionHarness* harness = nullptr;
    RowsModel model;
};

}  // namespace

TEST_F(MinimumSizeFixture, widgetsDefaultToNoMinimum)
{
    struct Plain final : Widget {
        void renderImGui() override {}
    } plain;
    EXPECT_FLOAT_EQ(plain.minimumSizeHint().width, 0.0f);
    EXPECT_FLOAT_EQ(plain.minimumSizeHint().height, 0.0f);
}

TEST_F(MinimumSizeFixture, textWidgetsNeverShrinkBelowTheirText)
{
    PushButton button("A fairly long button label");
    Label label("A fairly long label");
    CheckBox check("A check box");

    EXPECT_FLOAT_EQ(button.minimumSizeHint().width, button.sizeHint().width);
    EXPECT_FLOAT_EQ(button.minimumSizeHint().height, button.sizeHint().height);
    EXPECT_FLOAT_EQ(label.minimumSizeHint().width, label.sizeHint().width);
    EXPECT_FLOAT_EQ(check.minimumSizeHint().width, check.sizeHint().width);
}

TEST_F(MinimumSizeFixture, tablesAndInputsCanBeSmallerThanTheirHint)
{
    TableView table;
    table.setModel(&model);
    LineEdit edit("Name");

    EXPECT_GT(table.minimumSizeHint().height, 0.0f);
    EXPECT_LT(table.minimumSizeHint().height, table.sizeHint().height);
    EXPECT_GT(edit.minimumSizeHint().width, 0.0f);
    EXPECT_LE(edit.minimumSizeHint().width, edit.sizeHint().width);
}

TEST_F(MinimumSizeFixture, verticalLayoutSumsChildMinimums)
{
    VBoxLayout layout;
    auto* label = new Label("Header", &layout);
    auto* table = new TableView(&layout);
    table->setModel(&model);
    auto* button = new PushButton("Apply", &layout);
    layout.addWidget(label);
    layout.addWidget(table, 1);
    layout.addWidget(button);

    const float spacing = ImGui::GetStyle().ItemSpacing.y;
    const Size min = layout.minimumSizeHint();

    EXPECT_NEAR(min.height,
                label->minimumSizeHint().height + table->minimumSizeHint().height + button->minimumSizeHint().height +
                    2.0f * spacing,
                1.0f);
    EXPECT_FLOAT_EQ(
        min.width,
        std::max({label->minimumSizeHint().width, table->minimumSizeHint().width, button->minimumSizeHint().width}));
    // The table does not ask for its full height, as sizeHint() does.
    EXPECT_LT(min.height, layout.sizeHint().height);
}

TEST_F(MinimumSizeFixture, horizontalLayoutSumsChildMinimumWidths)
{
    HBoxLayout layout;
    auto* a = new PushButton("First", &layout);
    auto* b = new PushButton("Second", &layout);
    layout.addWidget(a);
    layout.addSpacing(10.0f);
    layout.addWidget(b);

    const Size min = layout.minimumSizeHint();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;

    // Qt: a spacer is an empty item, so only the gap between the two widgets
    // takes the spacing, and the spacer adds its own size to it.
    EXPECT_NEAR(min.width, a->minimumSizeHint().width + b->minimumSizeHint().width + 10.0f + spacing, 1.0f);
    EXPECT_FLOAT_EQ(min.height, std::max(a->minimumSizeHint().height, b->minimumSizeHint().height));
}

TEST_F(MinimumSizeFixture, containersTakeTheirPagesMinimums)
{
    Tabs tabs;
    auto* small = new PushButton("Small", &tabs);
    auto* table = new TableView(&tabs);
    table->setModel(&model);
    tabs.addTab("One", small);
    tabs.addTab("Two", table);

    const Size tabMin = tabs.minimumSizeHint();
    EXPECT_GE(tabMin.width, table->minimumSizeHint().width);
    EXPECT_GT(tabMin.height, table->minimumSizeHint().height);  // plus the tab bar

    StackedWidget stack;
    auto* page = new TableView(&stack);
    page->setModel(&model);
    stack.addWidget(page);
    EXPECT_FLOAT_EQ(stack.minimumSizeHint().height, page->minimumSizeHint().height);

    Splitter split(Splitter::Orientation::Horizontal);
    auto* left = new PushButton("Left", &split);
    auto* right = new PushButton("Right", &split);
    split.setPrimaryWidget(left);
    split.setSecondaryWidget(right);
    EXPECT_GE(split.minimumSizeHint().width, left->minimumSizeHint().width + right->minimumSizeHint().width);
}

TEST_F(MinimumSizeFixture, splitterMinimumHonoursItsPaneMinimums)
{
    Splitter split(Splitter::Orientation::Horizontal);
    auto* left = new PushButton("L", &split);
    auto* right = new PushButton("R", &split);
    split.setPrimaryWidget(left);
    split.setSecondaryWidget(right);
    split.setMinimumSizes(300.0f, 200.0f);

    EXPECT_GE(split.minimumSizeHint().width, 500.0f);
}

// The point of a minimum: a screen given exactly that much space has nothing
// cut, overlapping or invisible.
TEST(MinimumSizeLayout, aScreenFitsAtItsMinimumSize)
{
    snf::Application app(0, nullptr);
    RowsModel model;

    auto* root = new VBoxLayout();
    new Label("Header", root);
    root->addWidget(new Label("Header", root));
    auto* tabs = new Tabs(root);
    auto* table = new TableView(tabs);
    table->setModel(&model);
    tabs->addTab("Rows", table);
    auto* form = new FormLayout(tabs);
    form->addRow("Name", new LineEdit("##n", form));
    form->addRow("Other", new LineEdit("##o", form));
    tabs->addTab("Form", form);
    root->addWidget(tabs, 1);
    root->addWidget(new PushButton("Apply", root));

    Size min{};
    {
        snf::widgets::test::ImGuiInteractionHarness harness;
        harness.beginFrame();
        min = root->minimumSizeHint();
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        harness.endFrame();
    }
    ASSERT_GT(min.width, 0.0f);
    ASSERT_GT(min.height, 0.0f);

    const auto issues = checkLayout(*root, {min.width, min.height});
    for (const auto& issue : issues) {
        ADD_FAILURE() << issue.message << " at " << min.width << "x" << min.height;
    }
    delete root;
}

// Stretch shares are proportional, but no widget may get less than its minimum.
// Floors applied on top of plain proportions add up to more than the layout
// minimum, and the last widgets fall off the bottom.
TEST(MinimumSizeLayout, unevenStretchFitsAtTheMinimumSize)
{
    snf::Application app(0, nullptr);
    RowsModel model;

    auto* root = new VBoxLayout();
    root->addWidget(new Label("A", root));
    auto* a = new TableView(root);
    a->setModel(&model);
    root->addWidget(a, 1);
    root->addWidget(new Label("B", root));
    auto* b = new TableView(root);
    b->setModel(&model);
    root->addWidget(b, 1);
    root->addWidget(new Label("C", root));
    auto* c = new TableView(root);
    c->setModel(&model);
    root->addWidget(c, 2);
    root->addWidget(new PushButton("Apply", root));

    Size min{};
    {
        snf::widgets::test::ImGuiInteractionHarness harness;
        harness.beginFrame();
        min = root->minimumSizeHint();
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        harness.endFrame();
    }

    const auto issues = checkLayout(*root, {min.width, min.height});
    for (const auto& issue : issues) {
        ADD_FAILURE() << issue.message << " at " << min.width << "x" << min.height;
    }
    delete root;
}

// The structure of the demo window: a Tabs page holding uneven stretch.
TEST(MinimumSizeLayout, tabsPageWithUnevenStretchFitsAtTheMinimumSize)
{
    snf::Application app(0, nullptr);
    RowsModel model;

    auto* root = new VBoxLayout();
    auto* tabs = new Tabs(root);
    root->addWidget(tabs, 1);
    auto* page = new VBoxLayout(tabs);
    page->addWidget(new Label("A", page));
    auto* a = new TableView(page);
    a->setModel(&model);
    page->addWidget(a, 1);
    page->addWidget(new Label("B", page));
    auto* b = new TableView(page);
    b->setModel(&model);
    page->addWidget(b, 1);
    page->addWidget(new Label("C", page));
    auto* c = new TableView(page);
    c->setModel(&model);
    page->addWidget(c, 2);
    page->addWidget(new PushButton("Apply", page));
    tabs->addTab("Page", page);

    Size min{};
    {
        snf::widgets::test::ImGuiInteractionHarness harness;
        harness.beginFrame();
        min = root->minimumSizeHint();
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        harness.endFrame();
    }

    const auto issues = checkLayout(*root, {min.width, min.height});
    for (const auto& issue : issues) {
        ADD_FAILURE() << issue.message << " at " << min.width << "x" << min.height;
    }
    delete root;
}

// The demo page inside a resizable ScrollArea: above its minimum it fills the
// viewport like in Qt, below it the area scrolls. Neither may overlap or hide
// a widget.
TEST(MinimumSizeLayout, scrollAreaAroundAStretchPageAtSeveralViewports)
{
    snf::Application app(0, nullptr);
    RowsModel model;

    auto* area = new ScrollArea();
    area->setWidgetResizable(true);
    auto* page = new VBoxLayout(area);
    page->addWidget(new Label("A", page));
    auto* a = new TableView(page);
    a->setModel(&model);
    page->addWidget(a, 1);
    page->addWidget(new Label("B", page));
    auto* b = new TableView(page);
    b->setModel(&model);
    page->addWidget(b, 2);
    page->addWidget(new PushButton("Apply", page));
    area->setWidget(page);

    for (const Size viewport : {Size{700.0f, 900.0f}, Size{400.0f, 500.0f}, Size{300.0f, 260.0f}}) {
        for (const auto& issue : checkLayout(*area, viewport)) {
            ADD_FAILURE() << issue.message << " at " << viewport.width << "x" << viewport.height;
        }
    }
    delete area;
}

// One test per widget, so a missing override is named in the failure.
TEST_F(MinimumSizeFixture, radioButtonAndFileButtonsNeverShrinkBelowTheirText)
{
    RadioButton radio("A radio button");
    FileOpenButton open("Open a file");
    FileSaveButton save("Save a file");

    EXPECT_FLOAT_EQ(radio.minimumSizeHint().width, radio.sizeHint().width);
    EXPECT_FLOAT_EQ(open.minimumSizeHint().width, open.sizeHint().width);
    EXPECT_FLOAT_EQ(save.minimumSizeHint().width, save.sizeHint().width);
    EXPECT_GT(radio.minimumSizeHint().height, 0.0f);
}

TEST_F(MinimumSizeFixture, comboBoxCanBeNarrowerThanItsLongestItem)
{
    ComboBox combo("Mode");
    combo.addItems({"Fast", "An extremely long option that would widen the box"});

    const Size min = combo.minimumSizeHint();
    EXPECT_GT(min.width, ImGui::GetFrameHeight());
    EXPECT_LT(min.width, combo.sizeHint().width);
    EXPECT_FLOAT_EQ(min.height, ImGui::GetFrameHeight());
}

TEST_F(MinimumSizeFixture, spinBoxMinimumIgnoresThePreferredInputWidth)
{
    SpinBox spin("Age", 0, 100);

    EXPECT_GT(spin.minimumSizeHint().width, 0.0f);
    EXPECT_LE(spin.minimumSizeHint().width, spin.sizeHint().width);
    EXPECT_FLOAT_EQ(spin.minimumSizeHint().height, ImGui::GetFrameHeight());
}

TEST_F(MinimumSizeFixture, slidersAndProgressBarsHaveAWidthEvenThoughTheyTakeAny)
{
    Slider slider("Volume");
    ProgressBar bar;

    // Their hint width is zero (any width); the minimum is still a usable bar.
    EXPECT_FLOAT_EQ(slider.sizeHint().width, 0.0f);
    EXPECT_FLOAT_EQ(slider.minimumSizeHint().width, ImGui::GetFrameHeight() * 3.0f);
    EXPECT_FLOAT_EQ(bar.minimumSizeHint().width, ImGui::GetFrameHeight() * 3.0f);
    EXPECT_FLOAT_EQ(slider.minimumSizeHint().height, ImGui::GetFrameHeight());
    EXPECT_FLOAT_EQ(bar.minimumSizeHint().height, ImGui::GetFrameHeight());
}

TEST_F(MinimumSizeFixture, textEditMinimumIsShorterThanItsSixLineHint)
{
    TextEdit edit("Notes");

    EXPECT_GT(edit.minimumSizeHint().height, 0.0f);
    EXPECT_LT(edit.minimumSizeHint().height, edit.sizeHint().height);
    EXPECT_GT(edit.minimumSizeHint().width, 0.0f);
}

TEST_F(MinimumSizeFixture, scrollAreaHasASmallMinimumOfItsOwn)
{
    ScrollArea area;

    EXPECT_FLOAT_EQ(area.minimumSizeHint().width, ImGui::GetFrameHeight() * 3.0f);
    EXPECT_FLOAT_EQ(area.minimumSizeHint().height, ImGui::GetFrameHeight() * 3.0f);
}
