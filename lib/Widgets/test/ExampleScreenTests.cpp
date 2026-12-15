// The screens of the examples under examples/widgets, checked in the headless
// layout checker. They are built by the same functions the examples run, with
// the checker in place of the event loop, so a layout that breaks an example
// breaks a test and no window or GPU is needed.

#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

#include "ExampleScreens.h"
#include "SNFWidgets/LayoutCheck.h"
#include "SNFWidgets/Window.h"

using namespace snf::widgets;

namespace {

class RootNode final : public snf::Node
{
public:
    RootNode() : snf::Node(nullptr) {}
};

struct ExampleScreen {
    const char* name;
    int (*run)(snf::Node*, const std::function<int()>&);
};

const std::vector<ExampleScreen>& screens()
{
    static const std::vector<ExampleScreen> list = {
        {"EchoClient", &examples::runEchoClientScreen},
        {"Layouts", &examples::runLayoutsScreen},
        {"ScrollArea", &examples::runScrollAreaScreen},
        {"Splitter", &examples::runSplitterScreen},
        {"StackedWidget", &examples::runStackedWidgetScreen},
        {"TableModel", &examples::runTableModelScreen},
        {"Tabs", &examples::runTabsScreen},
    };
    return list;
}

class ExampleScreenFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; }

    snf::Application* app = nullptr;
};

std::string describe(const std::vector<LayoutIssue>& issues)
{
    std::string report;
    for (const auto& issue : issues) {
        report += "\n  " + issue.message;
    }
    return report;
}

}  // namespace

// Qt rule: a screen shows every widget at the size it is opened with, when it is
// made larger, and when it is shrunk to the minimum its layout allows.
TEST_F(ExampleScreenFixture, everyExampleWindowIsFullyShownAtSeveralSizes)
{
    for (const auto& screen : screens()) {
        RootNode root;
        int windowsChecked = 0;
        screen.run(&root, [&]() {
            for (std::size_t i = 0; i < root.childrenCount(); ++i) {
                auto* window = dynamic_cast<Window*>(root.getChild(i));
                if (! window) {
                    continue;
                }
                ++windowsChecked;
                const float openedWidth = window->initialWidth();
                const float openedHeight = window->initialHeight();
                for (const Size size : {Size{openedWidth, openedHeight},
                                        Size{1600.0f, 1000.0f},
                                        Size{openedWidth * 0.5f, openedHeight * 0.5f},
                                        Size{1.0f, 1.0f}}) {
                    // At the origin, so a large window still fits the 1920x1080 display of the check.
                    window->setInitialPosition(0.0f, 0.0f);
                    window->setInitialSize(size.width, size.height);
                    const auto issues = checkLayout(*window, {1920.0f, 1080.0f});
                    EXPECT_TRUE(issues.empty()) << screen.name << " window '" << window->title() << "' at "
                                                << size.width << "x" << size.height << ":" << describe(issues);
                }
            }
            return 0;
        });
        EXPECT_GT(windowsChecked, 0) << screen.name << " built no window";
    }
}
