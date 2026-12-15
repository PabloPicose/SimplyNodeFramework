#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

#include "SNFWidgets/CheckBox.h"
#include "SNFWidgets/ComboBox.h"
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
#include "SNFWidgets/Tabs.h"
#include "SNFWidgets/TextEdit.h"
#include "SNFWidgets/Window.h"

using namespace snf::widgets;

// Every widget, in every container, at several widths. No expected positions:
// checkLayout() only verifies rules that any screen must follow.
namespace {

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
    void check(Widget& screen, float width, const std::string& name)
    {
        const auto issues = checkLayout(screen, {width, 900.0f});
        if (issues.empty()) {
            return;
        }
        if (++failures <= 15) {
            std::string report;
            for (const auto& issue : issues) {
                report += "\n  " + issue.message;
            }
            ADD_FAILURE() << name << " at width " << width << ":" << report;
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
    outer.addWidget(row);

    EXPECT_TRUE(hasIssue(checkLayout(outer, {400.0f, 400.0f}), LayoutIssue::Kind::Clipped));
}
