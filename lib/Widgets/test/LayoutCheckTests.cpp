#include <SNFCore/AbstractTableModel.h>
#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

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
#include "SNFWidgets/Window.h"

using namespace snf::widgets;

// Every widget, in every container, at several widths. No expected positions:
// checkLayout() only verifies rules that any screen must follow.
namespace {

// A model with enough rows and columns to need scrolling at the small sizes.
class GridModel final : public snf::AbstractTableModel
{
public:
    int rowCount() const override { return 20; }
    int columnCount() const override { return 4; }
    std::string data(int row, int column) const override
    {
        return "r" + std::to_string(row) + "c" + std::to_string(column) + " some text";
    }
    std::string headerData(int section) const override { return "Column " + std::to_string(section); }
};

GridModel& sharedGridModel()
{
    static GridModel model;
    return model;
}

struct Factory {
    const char* name;
    std::function<Widget*(const std::string& label)> make;
};

const std::vector<Factory>& factories()
{
    static const std::vector<Factory> all = {
        {"Label", [](const std::string& l) -> Widget* { return new Label(l); }},
        {"PushButton", [](const std::string& l) -> Widget* { return new PushButton(l); }},
        {"CheckBox", [](const std::string& l) -> Widget* { return new CheckBox(l); }},
        {"RadioButton", [](const std::string& l) -> Widget* { return new RadioButton(l); }},
        {"ComboBox",
         [](const std::string& l) -> Widget* {
             auto* combo = new ComboBox(l);
             combo->addItems({"one", "a longer option"});
             return combo;
         }},
        {"LineEdit", [](const std::string& l) -> Widget* { return new LineEdit(l); }},
        {"SpinBox", [](const std::string& l) -> Widget* { return new SpinBox(l, 0, 100); }},
        {"Slider", [](const std::string& l) -> Widget* { return new Slider(l); }},
        {"ProgressBar", [](const std::string&) -> Widget* { return new ProgressBar(); }},
        {"TextEdit", [](const std::string& l) -> Widget* { return new TextEdit(l); }},
        {"TableView",
         [](const std::string&) -> Widget* {
             auto* table = new TableView();
             table->setModel(&sharedGridModel());
             return table;
         }},
        {"FileOpenButton", [](const std::string& l) -> Widget* { return new FileOpenButton(l); }},
        {"FileSaveButton", [](const std::string& l) -> Widget* { return new FileSaveButton(l); }},
    };
    return all;
}

const std::vector<std::string> k_labels = {"Name", "A much longer descriptive label"};
const std::vector<float> k_widths = {800.0f, 420.0f, 220.0f};

class LayoutCheckFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    // Reports only the first failing cases, to keep the log readable.
    void check(Widget& screen, float width, const std::string& name, float height = 900.0f)
    {
        const auto issues = checkLayout(screen, {width, height});
        if (issues.empty()) {
            return;
        }
        if (++failures <= 15) {
            std::string report;
            for (const auto& issue : issues) {
                report += "\n  " + issue.message;
            }
            ADD_FAILURE() << name << " at " << width << "x" << height << ":" << report;
        }
    }

    snf::Application* app = nullptr;
    int failures = 0;
};

}  // namespace

TEST_F(LayoutCheckFixture, verticalPairs)
{
    for (const auto& first : factories()) {
        for (const auto& second : factories()) {
            for (const auto& label : k_labels) {
                for (const float width : k_widths) {
                    VBoxLayout layout;
                    layout.addWidget(first.make(label));
                    layout.addWidget(second.make(label));
                    check(layout, width, std::string("VBox ") + first.name + "+" + second.name);
                }
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

TEST_F(LayoutCheckFixture, horizontalPairs)
{
    for (const auto& first : factories()) {
        for (const auto& second : factories()) {
            for (const auto& label : k_labels) {
                for (const float width : k_widths) {
                    for (int stretch = 0; stretch <= 1; ++stretch) {
                        HBoxLayout layout;
                        layout.addWidget(first.make(label), stretch);
                        layout.addWidget(second.make(label));
                        check(layout,
                              width,
                              std::string("HBox ") + first.name + "+" + second.name + " stretch " +
                                  std::to_string(stretch));
                    }
                }
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

TEST_F(LayoutCheckFixture, formRows)
{
    for (const auto& label : k_labels) {
        for (const float width : k_widths) {
            for (int stretch = 0; stretch <= 1; ++stretch) {
                FormLayout layout;
                for (const auto& factory : factories()) {
                    layout.addRow(factory.name, factory.make(label), stretch);
                }
                check(layout, width, "Form stretch " + std::to_string(stretch));
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

TEST_F(LayoutCheckFixture, nestedLayouts)
{
    for (const auto& factory : factories()) {
        for (const auto& label : k_labels) {
            for (const float width : k_widths) {
                VBoxLayout outer;
                auto* row = new HBoxLayout();
                auto* column = new VBoxLayout();
                column->addWidget(factory.make(label));
                column->addWidget(factory.make(label));
                row->addWidget(factory.make(label));
                row->addWidget(column, 1);
                outer.addWidget(row);
                outer.addWidget(factory.make(label), 1);
                auto* buttons = new HBoxLayout();
                buttons->addStretch();
                buttons->addWidget(new PushButton("Ok"));
                buttons->addWidget(new PushButton("Cancel"));
                outer.addWidget(buttons);
                check(outer, width, std::string("Nested ") + factory.name);
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

TEST_F(LayoutCheckFixture, containers)
{
    for (const auto& label : k_labels) {
        for (const float width : k_widths) {
            auto makeColumn = [&](snf::Node* parent) {
                auto* column = new VBoxLayout(parent);
                for (const auto& factory : factories()) {
                    column->addWidget(factory.make(label));
                }
                return column;
            };

            ScrollArea scroll;
            scroll.setWidget(makeColumn(&scroll));
            check(scroll, width, "ScrollArea");

            Splitter splitter;
            splitter.setWidget(0, makeColumn(&splitter));
            splitter.setWidget(1, makeColumn(&splitter));
            check(splitter, width, "Splitter");

            Tabs tabs;
            tabs.addTab("First", makeColumn(&tabs));
            check(tabs, width, "Tabs");

            StackedWidget stacked;
            stacked.addWidget(makeColumn(&stacked));
            check(stacked, width, "StackedWidget");
        }
    }
    EXPECT_EQ(failures, 0);
}

namespace {

void fillSplitter(Splitter& splitter)
{
    for (int pane = 0; pane < 2; ++pane) {
        auto* column = new VBoxLayout(&splitter);
        for (const auto& factory : factories()) {
            column->addWidget(factory.make("Label"));
        }
        splitter.setWidget(pane, column);
    }
}

}  // namespace

// Dragging a handle to either end collapses a pane to zero. The panes must
// still not be drawn on top of each other.
TEST_F(LayoutCheckFixture, collapsedSplitterPaneDoesNotOverlap)
{
    for (const auto orientation : {Splitter::Orientation::Horizontal, Splitter::Orientation::Vertical}) {
        for (const float ratio : {0.0f, 1.0f}) {
            for (const float width : k_widths) {
                Splitter splitter(orientation);
                fillSplitter(splitter);
                splitter.setRatio(ratio);
                for (const auto& issue : checkLayout(splitter, {width, 900.0f})) {
                    if (issue.kind == LayoutIssue::Kind::Overlap) {
                        ++failures;
                        ADD_FAILURE() << "ratio " << ratio << " width " << width << ": " << issue.message;
                    }
                }
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

// With a sane minimum width, no position of the handle may break the layout.
// Horizontal only: a vertical pane shorter than its column would be clipped by design.
TEST_F(LayoutCheckFixture, splitterWithMinimumsAtEveryRatio)
{
    {
        const auto orientation = Splitter::Orientation::Horizontal;
        for (const float ratio : {0.0f, 0.01f, 0.25f, 0.5f, 0.75f, 0.99f, 1.0f}) {
            for (const float width : k_widths) {
                Splitter splitter(orientation);
                fillSplitter(splitter);
                splitter.setMinimumSizes(100.0f, 100.0f);
                splitter.setRatio(ratio);
                check(splitter, width, "Splitter ratio " + std::to_string(ratio));
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

namespace {

// Two tabs that each hold a TableView next to other widgets, the way an
// application would put them.
Tabs* makeTabsWithTables(snf::Node* parent)
{
    auto* tabs = new Tabs(parent);

    auto* first = new VBoxLayout(tabs);
    auto* firstTable = new TableView(first);
    firstTable->setModel(&sharedGridModel());
    first->addWidget(firstTable, 1);
    auto* buttons = new HBoxLayout(first);
    buttons->addWidget(new Label("Rows", buttons));
    buttons->addStretch();
    buttons->addWidget(new PushButton("Add", buttons));
    buttons->addWidget(new PushButton("Remove", buttons));
    first->addWidget(buttons);
    tabs->addTab("People", first);

    auto* second = new VBoxLayout(tabs);
    auto* form = new FormLayout(second);
    form->addRow("Name", new LineEdit("##name"));
    auto* mode = new ComboBox("##mode");
    mode->addItems({"Fast", "Slow"});
    form->addRow("Mode", mode);
    second->addWidget(form);
    auto* secondTable = new TableView(second);
    secondTable->setModel(&sharedGridModel());
    second->addWidget(secondTable, 1);
    tabs->addTab("Details", second);
    return tabs;
}

const std::vector<float> k_resizeHeights = {900.0f, 500.0f, 300.0f, 200.0f};

}  // namespace

// Resizing is modelled as one check per window size: checkLayout renders in a
// context of its own, so each size starts from a clean state.
TEST_F(LayoutCheckFixture, tabsWithTableViewInALayoutAtSeveralSizes)
{
    for (const int tab : {0, 1}) {
        for (const float width : k_widths) {
            for (const float height : k_resizeHeights) {
                VBoxLayout root;
                root.addWidget(new Label("Title", &root));
                Tabs* tabs = makeTabsWithTables(&root);
                tabs->setCurrentIndex(tab);
                root.addWidget(tabs, 1);
                check(root, width, "Tabs+TableView in VBox, tab " + std::to_string(tab), height);
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

TEST_F(LayoutCheckFixture, tabsWithTableViewInASplitterAtSeveralSizes)
{
    for (const int tab : {0, 1}) {
        for (const float ratio : {0.2f, 0.5f, 0.8f}) {
            for (const float width : k_widths) {
                for (const float height : k_resizeHeights) {
                    Splitter splitter(Splitter::Orientation::Horizontal);
                    auto* left = new TableView(&splitter);
                    left->setModel(&sharedGridModel());
                    splitter.setPrimaryWidget(left);
                    Tabs* tabs = makeTabsWithTables(&splitter);
                    tabs->setCurrentIndex(tab);
                    splitter.setSecondaryWidget(tabs);
                    splitter.setMinimumSizes(100.0f, 100.0f);
                    splitter.setRatio(ratio);
                    check(splitter,
                          width,
                          "TableView | Tabs+TableView in Splitter, tab " + std::to_string(tab) + " ratio " +
                              std::to_string(ratio),
                          height);
                }
            }
        }
    }
    EXPECT_EQ(failures, 0);
}

// Every widget header must say how it is checked inside layouts. A new widget
// that is in none of the three groups fails here, so a gap cannot go unnoticed.
// The list is written up in docs/guides/widget-layout-testing.md.
TEST(WidgetLayoutCoverage, everyHeaderIsCheckedOrExcludedWithAReason)
{
    // Containers that are checked with a column of every factory widget inside.
    const std::set<std::string> containers = {"Layout", "ScrollArea", "Splitter", "Tabs", "StackedWidget"};

    // Not checked in layouts, and why.
    const std::map<std::string, std::string> excluded = {
        {"ApplicationNode", "owns the window; it is not a widget"},
        {"WebApplicationNode", "alias of ApplicationNode"},
        {"Widget", "base class"},
        {"Window", "top-level, sizes itself; see WindowTests"},
        {"MessageBox", "modal popup, never placed in a layout"},
        {"ImGuiDemoWindow", "the Dear ImGui demo window"},
        {"DataWidgetMapper", "maps a model to widgets; not a widget"},
        {"LayoutCheck", "the checker itself"},
        {"LayoutEngine", "pure functions, tested without widgets in LayoutEngineTests.cpp"},
    };

    std::set<std::string> checked;
    for (const auto& factory : factories()) {
        checked.insert(factory.name);
    }

    std::set<std::string> headers;
    for (const auto& entry : std::filesystem::directory_iterator(SNF_WIDGETS_SRC_DIR)) {
        if (entry.path().extension() == ".h") {
            headers.insert(entry.path().stem().string());
        }
    }
    ASSERT_FALSE(headers.empty()) << "no headers found in " << SNF_WIDGETS_SRC_DIR;

    for (const auto& header : headers) {
        const int groups = static_cast<int>(checked.count(header)) + static_cast<int>(containers.count(header)) +
                           static_cast<int>(excluded.count(header));
        EXPECT_EQ(groups, 1) << header << ".h must be in exactly one of: factories() in LayoutCheckTests.cpp, "
                             << "the containers set, or the excluded map with a reason.";
    }

    // A name with no header is a leftover of a renamed or removed widget.
    for (const auto& name : checked) {
        EXPECT_EQ(headers.count(name), 1u) << name << " is in factories() but has no header.";
    }
    for (const auto& name : containers) {
        EXPECT_EQ(headers.count(name), 1u) << name << " is a container here but has no header.";
    }
    for (const auto& entry : excluded) {
        EXPECT_EQ(headers.count(entry.first), 1u) << entry.first << " is excluded but has no header.";
    }
}

TEST_F(LayoutCheckFixture, reportsAnOverlap)
{
    // Guards the checker itself: a widget that ignores its width must be found.
    class Oversized : public ProgressBar
    {
    protected:
        void renderImGuiConstrained(float, float height) override
        {
            ProgressBar::renderImGuiConstrained(2000.0f, height);
        }
    };

    HBoxLayout layout;
    layout.addWidget(new Oversized());
    layout.addWidget(new PushButton("Next"));

    const auto issues = checkLayout(layout, {400.0f, 200.0f});

    bool overlap = false;
    for (const auto& issue : issues) {
        overlap = overlap || issue.kind == LayoutIssue::Kind::Overlap;
    }
    EXPECT_TRUE(overlap);
}

namespace {

bool hasIssue(const std::vector<LayoutIssue>& issues, LayoutIssue::Kind kind)
{
    for (const auto& issue : issues) {
        if (issue.kind == kind) {
            return true;
        }
    }
    return false;
}

// A window of 300x100 with more rows than fit in it.
std::vector<LayoutIssue> checkTallWindow(bool scrollEnabled)
{
    Window window("Tall");
    window.setInitialSize(300.0f, 100.0f);
    window.setInitialPosition(0.0f, 0.0f);
    window.setScrollEnabled(scrollEnabled);
    auto* column = new VBoxLayout(&window);
    for (int i = 0; i < 10; ++i) {
        column->addWidget(new PushButton("Row"));
    }
    return checkLayout(window, {400.0f, 400.0f});
}

}  // namespace

TEST_F(LayoutCheckFixture, reportsContentCutByAWindowWithoutScroll)
{
    EXPECT_TRUE(hasIssue(checkTallWindow(false), LayoutIssue::Kind::Clipped));
}

TEST_F(LayoutCheckFixture, acceptsContentThatCanBeScrolledTo)
{
    EXPECT_FALSE(hasIssue(checkTallWindow(true), LayoutIssue::Kind::Clipped));
}

TEST_F(LayoutCheckFixture, reportsWidgetTallerThanItsSizeHint)
{
    // A nested layout reserves the height of the hints, so the rest is cut.
    class Understated : public TextEdit
    {
    public:
        Size sizeHint() const override { return {100.0f, 20.0f}; }

    protected:
        void renderImGuiConstrained(float width, float) override { TextEdit::renderImGuiConstrained(width, 120.0f); }
    };

    VBoxLayout outer;
    auto* row = new HBoxLayout();
    auto* column = new VBoxLayout();
    column->addWidget(new Understated());
    row->addWidget(column, 1);
    // A layout that expands would take the space and hide the problem; a fixed
    // one reserves only the height of its hints.
    row->setSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
    outer.addWidget(row);

    EXPECT_TRUE(hasIssue(checkLayout(outer, {400.0f, 400.0f}), LayoutIssue::Kind::Clipped));
}

namespace {

constexpr float k_windowPadding = 8.0f;  // ImGui's default WindowPadding

// The minimum is measured in its own frame because hints measure text.
Size minimumOf(Widget& widget)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    const Size min = widget.minimumSizeHint();
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
    return min;
}

}  // namespace

// Qt rule: a screen given exactly its minimum size shows every widget.
TEST_F(LayoutCheckFixture, everyWidgetFitsAtItsMinimumSizeInEachLayout)
{
    for (const auto& first : factories()) {
        for (const auto& label : k_labels) {
            auto probe = [&](Layout& layout, const std::string& kind) {
                const Size min = minimumOf(layout);
                const auto issues = checkLayout(layout, {min.width, min.height});
                if (! issues.empty() && ++failures <= 15) {
                    std::string report;
                    for (const auto& issue : issues) {
                        report += "\n  " + issue.message;
                    }
                    ADD_FAILURE() << kind << " of " << first.name << " '" << label << "' at " << min.width << "x"
                                  << min.height << ":" << report;
                }
            };
            VBoxLayout vertical;
            vertical.addWidget(first.make(label), 1);
            probe(vertical, "VBox");
            HBoxLayout horizontal;
            horizontal.addWidget(first.make(label), 1);
            probe(horizontal, "HBox");
            FormLayout form;
            form.addRow("Row", first.make(label));
            probe(form, "Form");
        }
    }
}

// Qt rule: two widgets side by side or stacked, given exactly their
// minimum size, are both fully shown.
TEST_F(LayoutCheckFixture, everyPairFitsAtItsMinimumSize)
{
    for (const auto& first : factories()) {
        for (const auto& second : factories()) {
            for (const bool vertical : {true, false}) {
                std::unique_ptr<Layout> layout =
                    vertical ? std::unique_ptr<Layout>(new VBoxLayout) : std::unique_ptr<Layout>(new HBoxLayout);
                layout->addWidget(first.make("Name"), 1);
                layout->addWidget(second.make("Other"), 2);
                const Size min = minimumOf(*layout);
                const auto issues =
                    checkLayout(*layout, {min.width + 2.0f * k_windowPadding, min.height + 2.0f * k_windowPadding});
                if (! issues.empty() && ++failures <= 15) {
                    std::string report;
                    for (const auto& issue : issues) {
                        report += "\n  " + issue.message;
                    }
                    ADD_FAILURE() << (vertical ? "VBox " : "HBox ") << first.name << " + " << second.name << " at "
                                  << min.width << "x" << min.height << ":" << report;
                }
            }
        }
    }
}

// Containers nested in each other, as a real screen would be.
// Containers nested in each other, as a real screen would be.
TEST_F(LayoutCheckFixture, nestedContainersFitAtTheirMinimumSize)
{
    for (const auto& first : factories()) {
        auto* root = new VBoxLayout();
        auto* split = new Splitter(Splitter::Orientation::Horizontal, root);
        root->addWidget(split, 1);

        auto* tabs = new Tabs(split);
        auto* tabPage = new VBoxLayout(tabs);
        tabPage->addWidget(first.make("Name"), 1);
        tabPage->addWidget(new PushButton("Apply", tabPage));
        tabs->addTab("Page", tabPage);
        auto* inner = new Tabs(tabs);
        auto* innerPage = new FormLayout(inner);
        innerPage->addRow("Field", first.make("Name"));
        inner->addTab("Inner", innerPage);
        tabs->addTab("Nested", inner);
        split->setPrimaryWidget(tabs);

        auto* area = new ScrollArea(split);
        area->setWidgetResizable(true);
        auto* areaPage = new VBoxLayout(area);
        areaPage->addWidget(first.make("Name"), 1);
        areaPage->addWidget(first.make("Other"), 1);
        area->setWidget(areaPage);
        split->setSecondaryWidget(area);

        const Size min = minimumOf(*root);
        for (int outerTab = 0; outerTab < tabs->count(); ++outerTab) {
            tabs->setCurrentIndex(outerTab);
            const auto issues = checkLayout(*root, {min.width, min.height});
            if (! issues.empty() && ++failures <= 15) {
                std::string report;
                for (const auto& issue : issues) {
                    report += "\n  " + issue.message;
                }
                ADD_FAILURE() << "Splitter(Tabs(...), ScrollArea) of " << first.name << ", tab " << outerTab << " at "
                              << min.width << "x" << min.height << ":" << report;
            }
        }
        delete root;
    }
}

// Every widget in the matrix reports a usable minimum that is not larger than
// its preferred size: a minimum above the hint would make layouts grow.
TEST_F(LayoutCheckFixture, everyWidgetMinimumIsPositiveAndNotAboveItsHint)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    for (const auto& factory : factories()) {
        std::unique_ptr<Widget> widget(factory.make("Name"));
        const Size min = widget->minimumSizeHint();
        const Size hint = widget->sizeHint();
        EXPECT_GT(min.width, 0.0f) << factory.name;
        EXPECT_GT(min.height, 0.0f) << factory.name;
        // A hint of zero means "no preference" (sliders take any width).
        if (hint.width > 0.0f) {
            EXPECT_LE(min.width, hint.width + 0.5f) << factory.name;
        }
        if (hint.height > 0.0f) {
            EXPECT_LE(min.height, hint.height + 0.5f) << factory.name;
        }
    }
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
}

namespace {


// Gives a screen its minimum size and reports what checkLayout() finds.
void expectFitsAtMinimum(Widget& screen, const std::string& name, int& failures)
{
    // checkLayout() opens a window of the given size, and ImGui keeps its
    // padding free inside. A widget that fills the space it is given, such as
    // a Splitter, sees the window minus that padding, so the window is the
    // minimum plus the padding, as for a real Window.
    const Size min = minimumOf(screen);
    const float padding = 2.0f * k_windowPadding;
    const auto issues = checkLayout(screen, {min.width + padding, min.height + padding});
    if (! issues.empty() && ++failures <= 15) {
        std::string report;
        for (const auto& issue : issues) {
            report += "\n  " + issue.message;
        }
        ADD_FAILURE() << name << " at " << min.width + padding << "x" << min.height + padding << ":" << report;
    }
}

}  // namespace

TEST_F(LayoutCheckFixture, everyPairFitsAtItsMinimumSizeInAForm)
{
    for (const auto& first : factories()) {
        for (const auto& second : factories()) {
            FormLayout form;
            form.addRow("First", first.make("Name"));
            form.addRow("Second row", second.make("Other"));
            expectFitsAtMinimum(form, std::string("Form ") + first.name + " + " + second.name, failures);
        }
    }
}

TEST_F(LayoutCheckFixture, everyPairFitsAtItsMinimumSizeInASplitter)
{
    for (const auto orientation : {Splitter::Orientation::Horizontal, Splitter::Orientation::Vertical}) {
        for (const auto& first : factories()) {
            for (const auto& second : factories()) {
                Splitter split(orientation);
                auto* primary = new VBoxLayout(&split);
                primary->addWidget(first.make("Name"), 1);
                auto* secondary = new VBoxLayout(&split);
                secondary->addWidget(second.make("Other"), 1);
                split.setPrimaryWidget(primary);
                split.setSecondaryWidget(secondary);
                expectFitsAtMinimum(
                    split,
                    std::string(orientation == Splitter::Orientation::Horizontal ? "Horizontal " : "Vertical ") +
                        "Splitter " + first.name + " | " + second.name,
                    failures);
            }
        }
    }
}

TEST_F(LayoutCheckFixture, stackedWidgetNestedInContainersFitsAtItsMinimumSize)
{
    for (const auto& first : factories()) {
        auto* root = new VBoxLayout();
        auto* stack = new StackedWidget(root);
        root->addWidget(stack, 1);

        auto* pageOne = new VBoxLayout(stack);
        pageOne->addWidget(first.make("Name"), 1);
        pageOne->addWidget(new PushButton("Apply", pageOne));
        stack->addWidget(pageOne);

        auto* tabs = new Tabs(stack);
        auto* tabPage = new FormLayout(tabs);
        tabPage->addRow("Field", first.make("Name"));
        tabs->addTab("Form", tabPage);
        auto* area = new ScrollArea(tabs);
        area->setWidgetResizable(true);
        auto* areaPage = new VBoxLayout(area);
        areaPage->addWidget(first.make("Name"), 1);
        area->setWidget(areaPage);
        tabs->addTab("Scroll", area);
        stack->addWidget(tabs);

        for (int page = 0; page < stack->count(); ++page) {
            stack->setCurrentIndex(page);
            for (int tab = 0; tab < tabs->count(); ++tab) {
                tabs->setCurrentIndex(tab);
                expectFitsAtMinimum(*root,
                                    std::string("StackedWidget page ") + std::to_string(page) + " tab " +
                                        std::to_string(tab) + " of " + first.name,
                                    failures);
            }
        }
        delete root;
    }
}

// Qt: a form row is given the height left to it and shrinks down to its
// minimum; it does not keep its preferred height and spill out.
TEST_F(LayoutCheckFixture, formRowsShrinkToTheHeightTheyAreGiven)
{
    for (const auto& widget : factories()) {
        auto* root = new VBoxLayout();
        auto* form = new FormLayout(root);
        form->addRow("Row", widget.make("Name"));
        root->addWidget(form, 1);

        expectFitsAtMinimum(*root, std::string("Form in a VBox, row ") + widget.name, failures);
        delete root;
    }
}

namespace {

// A button that ignores the width it is given, so it can be made wider than its maximum.
class StubbornButton final : public PushButton
{
public:
    using PushButton::PushButton;

    float drawnWidth = 200.0f;

protected:
    void renderImGuiConstrained(float, float height) override
    {
        PushButton::renderImGuiConstrained(drawnWidth, height);
    }
};

}  // namespace

// Qt: a widget never gets more than its maximum size, so a widget drawn larger
// than it is a layout bug the checker has to report.
TEST_F(LayoutCheckFixture, reportsAWidgetDrawnLargerThanItsMaximum)
{
    VBoxLayout column;
    auto* button = new StubbornButton("Wide");
    button->setMaximumSize(Size{100.0f, kNoSizeLimit});
    column.addWidget(button);

    EXPECT_TRUE(hasIssue(checkLayout(column, {400.0f, 300.0f}), LayoutIssue::Kind::TooLarge));
}

TEST_F(LayoutCheckFixture, acceptsAWidgetWithinItsMaximum)
{
    VBoxLayout column;
    auto* button = new StubbornButton("Wide");
    button->drawnWidth = 90.0f;
    button->setMaximumSize(Size{100.0f, kNoSizeLimit});
    column.addWidget(button);

    EXPECT_FALSE(hasIssue(checkLayout(column, {400.0f, 300.0f}), LayoutIssue::Kind::TooLarge));
}

// A Fixed widget has its hint as maximum, so it is checked without setting one.
TEST_F(LayoutCheckFixture, aFixedWidgetDrawnLargerThanItsHintIsReported)
{
    VBoxLayout column;
    auto* button = new StubbornButton("Wide");
    button->setSizePolicy(SizePolicy::Fixed, SizePolicy::Fixed);
    column.addWidget(button);

    EXPECT_TRUE(hasIssue(checkLayout(column, {600.0f, 300.0f}), LayoutIssue::Kind::TooLarge));
}

namespace {

const std::vector<SizePolicy>& allPolicies()
{
    static const std::vector<SizePolicy> policies = {SizePolicy::Fixed,
                                                     SizePolicy::Minimum,
                                                     SizePolicy::Maximum,
                                                     SizePolicy::Preferred,
                                                     SizePolicy::Expanding,
                                                     SizePolicy::MinimumExpanding,
                                                     SizePolicy::Ignored};
    return policies;
}

const char* policyName(SizePolicy policy)
{
    switch (policy) {
    case SizePolicy::Fixed:
        return "Fixed";
    case SizePolicy::Minimum:
        return "Minimum";
    case SizePolicy::Maximum:
        return "Maximum";
    case SizePolicy::Preferred:
        return "Preferred";
    case SizePolicy::Expanding:
        return "Expanding";
    case SizePolicy::MinimumExpanding:
        return "MinimumExpanding";
    case SizePolicy::Ignored:
        return "Ignored";
    }
    return "?";
}

}  // namespace

// Qt rule: whatever its size policy, a widget in a box is fully shown, both in
// a roomy window and given exactly the minimum of the box. The policy is set
// on one axis at a time, the other keeps the default of the widget.
TEST_F(LayoutCheckFixture, everyWidgetUnderEverySizePolicyFitsInABox)
{
    for (const auto& factory : factories()) {
        for (const SizePolicy policy : allPolicies()) {
            for (const bool onHeight : {false, true}) {
                for (const bool vertical : {true, false}) {
                    std::unique_ptr<Layout> layout =
                        vertical ? std::unique_ptr<Layout>(new VBoxLayout) : std::unique_ptr<Layout>(new HBoxLayout);
                    Widget* widget = factory.make("Name");
                    if (onHeight) {
                        widget->setSizePolicy(widget->horizontalPolicy(), policy);
                    } else {
                        widget->setSizePolicy(policy, widget->verticalPolicy());
                    }
                    layout->addWidget(widget, 0);
                    layout->addStretch();

                    // With Ignored the minimum is zero by definition (qSmartMinSize),
                    // so a window of exactly that size cannot hold even the box of a
                    // check box. The roomy window still runs.
                    const Size min = minimumOf(*layout);
                    std::vector<Size> windows = {Size{800.0f, 600.0f}};
                    if (policy != SizePolicy::Ignored) {
                        windows.push_back(
                            Size{min.width + 2.0f * k_windowPadding, min.height + 2.0f * k_windowPadding});
                    }
                    for (const Size window : windows) {
                        const auto issues = checkLayout(*layout, window);
                        if (! issues.empty() && ++failures <= 15) {
                            std::string report;
                            for (const auto& issue : issues) {
                                report += "\n  " + issue.message;
                            }
                            ADD_FAILURE() << factory.name << " " << policyName(policy) << (onHeight ? " tall" : " wide")
                                          << " in a " << (vertical ? "VBox" : "HBox") << " at " << window.width << "x"
                                          << window.height << ":" << report;
                        }
                    }
                }
            }
        }
    }
    EXPECT_EQ(failures, 0);
}
