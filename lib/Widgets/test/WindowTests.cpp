#include <SNFCore/AbstractTableModel.h>
#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <functional>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/Label.h"
#include "SNFWidgets/Layout.h"
#include "SNFWidgets/PushButton.h"
#include "SNFWidgets/TableView.h"
#include "SNFWidgets/Window.h"
#include "WindowTestSupport.h"
#include "imgui.h"
#include "imgui_internal.h"

using namespace snf::widgets;

class WindowFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; app = nullptr; }

    snf::Application* app = nullptr;
};

TEST_F(WindowFixture, defaultStateKeepsExistingWindowBehaviour)
{
    Window window("Settings");

    EXPECT_EQ(window.title(), "Settings");
    EXPECT_TRUE(window.isOpen());
    EXPECT_EQ(window.mode(), Window::Mode::Normal);
    EXPECT_TRUE(window.isCollapsible());
    EXPECT_TRUE(window.isResizable());
    EXPECT_TRUE(window.isMovable());
    EXPECT_TRUE(window.isTitleBarVisible());
    EXPECT_FALSE(window.isCloseButtonVisible());
    EXPECT_TRUE(window.isScrollEnabled());
    EXPECT_FALSE(window.isFullSize());
}

TEST_F(WindowFixture, initialSizeAndPosition)
{
    Window window("Settings");

    window.setInitialSize(640.0f, 480.0f);
    window.setInitialPosition(20.0f, 30.0f);

    EXPECT_TRUE(window.hasInitialSize());
    EXPECT_FLOAT_EQ(window.initialWidth(), 640.0f);
    EXPECT_FLOAT_EQ(window.initialHeight(), 480.0f);
    EXPECT_TRUE(window.hasInitialPosition());
    EXPECT_FLOAT_EQ(window.initialX(), 20.0f);
    EXPECT_FLOAT_EQ(window.initialY(), 30.0f);

    window.clearInitialSize();
    window.clearInitialPosition();

    EXPECT_FALSE(window.hasInitialSize());
    EXPECT_FALSE(window.hasInitialPosition());
}

TEST_F(WindowFixture, initialSizeRejectsNonPositiveDimensions)
{
    Window window("Settings");

    window.setInitialSize(-1.0f, 200.0f);

    EXPECT_FALSE(window.hasInitialSize());
    EXPECT_FLOAT_EQ(window.initialWidth(), 0.0f);
    EXPECT_FLOAT_EQ(window.initialHeight(), 200.0f);
}

TEST_F(WindowFixture, fullSizeConfiguration)
{
    Window window("Root");

    window.setFullSize(true);
    EXPECT_TRUE(window.isFullSize());
    EXPECT_TRUE(window.fullSizeHidesTitleBar());

    window.setFullSizeHidesTitleBar(false);
    EXPECT_FALSE(window.fullSizeHidesTitleBar());

    window.setFullSize(false);
    EXPECT_FALSE(window.isFullSize());
}

TEST_F(WindowFixture, convenienceFlags)
{
    Window window("Settings");

    window.setCollapsible(false);
    window.setResizable(false);
    window.setMovable(false);
    window.setTitleBarVisible(false);
    window.setScrollEnabled(false);
    window.setCloseButtonVisible(true);

    EXPECT_FALSE(window.isCollapsible());
    EXPECT_FALSE(window.isResizable());
    EXPECT_FALSE(window.isMovable());
    EXPECT_FALSE(window.isTitleBarVisible());
    EXPECT_FALSE(window.isScrollEnabled());
    EXPECT_TRUE(window.isCloseButtonVisible());

    EXPECT_TRUE(window.testFlag(Window::Flag::NoCollapse));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoResize));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoMove));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoTitleBar));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoScrollbar));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoScrollWithMouse));
}

TEST_F(WindowFixture, customFlags)
{
    Window window("Settings");

    window.setFlag(Window::Flag::AlwaysAutoResize, true);
    window.setFlag(Window::Flag::NoSavedSettings, true);
    EXPECT_TRUE(window.testFlag(Window::Flag::AlwaysAutoResize));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoSavedSettings));

    window.setFlag(Window::Flag::AlwaysAutoResize, false);
    EXPECT_FALSE(window.testFlag(Window::Flag::AlwaysAutoResize));
    EXPECT_TRUE(window.testFlag(Window::Flag::NoSavedSettings));
}

TEST_F(WindowFixture, openCloseAndSignal)
{
    Window window("Settings");
    int closedCount = 0;
    window.closed.connect([&]() { ++closedCount; });

    window.close();
    EXPECT_FALSE(window.isOpen());
    EXPECT_EQ(closedCount, 1);

    window.close();
    EXPECT_EQ(closedCount, 1);

    window.open();
    EXPECT_TRUE(window.isOpen());

    window.close();
    EXPECT_EQ(closedCount, 2);
}

TEST_F(WindowFixture, popupAndModalModes)
{
    Window window("Dialog");

    window.setMode(Window::Mode::Popup);
    EXPECT_EQ(window.mode(), Window::Mode::Popup);

    window.setMode(Window::Mode::Modal);
    EXPECT_EQ(window.mode(), Window::Mode::Modal);

    window.close();
    EXPECT_FALSE(window.isOpen());
    window.open();
    EXPECT_TRUE(window.isOpen());
}

TEST_F(WindowFixture, alwaysOnTopConfiguration)
{
    Window window("Overlay");

    window.setAlwaysOnTop(true);
    EXPECT_TRUE(window.isAlwaysOnTop());

    window.setAlwaysOnTop(false);
    EXPECT_FALSE(window.isAlwaysOnTop());
}


TEST_F(WindowFixture, resizingNeverShrinksTheWindowToNothing)
{
    snf::widgets::test::TestWindow window("MinSizeWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "MinSizeWindow", ImVec2(101.0f, 101.0f));

    EXPECT_GE(size.x, 100.0f);
    EXPECT_GE(size.y, 60.0f);
}

TEST_F(WindowFixture, minimumSizeDefaultsAndClamps)
{
    Window window("Minimum");
    EXPECT_FLOAT_EQ(window.minimumWidth(), Window::defaultMinimumWidth);
    EXPECT_FLOAT_EQ(window.minimumHeight(), Window::defaultMinimumHeight);

    window.setMinimumSize(250.0f, 180.0f);
    EXPECT_FLOAT_EQ(window.minimumWidth(), 250.0f);
    EXPECT_FLOAT_EQ(window.minimumHeight(), 180.0f);

    window.setMinimumSize(-5.0f, -1.0f);
    EXPECT_FLOAT_EQ(window.minimumWidth(), 0.0f);
    EXPECT_FLOAT_EQ(window.minimumHeight(), 0.0f);
}

TEST_F(WindowFixture, customMinimumSizeStopsTheResizeDrag)
{
    snf::widgets::test::TestWindow window("CustomMinWindow");
    window.setInitialSize(400.0f, 300.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);
    window.setMinimumSize(250.0f, 180.0f);

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "CustomMinWindow", ImVec2(101.0f, 101.0f));

    EXPECT_FLOAT_EQ(size.x, 250.0f);
    EXPECT_FLOAT_EQ(size.y, 180.0f);
}

TEST_F(WindowFixture, largerWindowsStillResizeFreely)
{
    snf::widgets::test::TestWindow window("FreeResizeWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "FreeResizeWindow", ImVec2(560.0f, 480.0f));

    EXPECT_GT(size.x, 400.0f);
    EXPECT_GT(size.y, 300.0f);
}

// Qt: setMaximumSize stops the window from growing past it.
TEST_F(WindowFixture, customMaximumSizeStopsTheResizeDrag)
{
    snf::widgets::test::TestWindow window("CustomMaxWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);
    window.setMaximumSize(Size{450.0f, 320.0f});

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "CustomMaxWindow", ImVec2(1500.0f, 1500.0f));

    EXPECT_FLOAT_EQ(size.x, 450.0f);
    EXPECT_FLOAT_EQ(size.y, 320.0f);
}

// A limit on one axis leaves the other free, as kNoSizeLimit means no maximum.
TEST_F(WindowFixture, aMaximumOnOneAxisLeavesTheOtherFree)
{
    snf::widgets::test::TestWindow window("OneAxisMaxWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);
    window.setMaximumSize(Size{kNoSizeLimit, 260.0f});

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "OneAxisMaxWindow", ImVec2(900.0f, 900.0f));

    EXPECT_GT(size.x, 600.0f);
    EXPECT_FLOAT_EQ(size.y, 260.0f);
}

// Qt: QLayout::maximumSize() only reaches the window with SetMaximumSize or
// SetFixedSize, so a layout of fixed widgets does not stop the window growing
// under the default constraint (qlayout.cpp, QLayout::activate).
TEST_F(WindowFixture, theLayoutMaximumDoesNotLimitTheWindow)
{
    snf::widgets::test::TestWindow window("LayoutMaxWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);
    auto* column = new VBoxLayout(&window);
    auto* button = new PushButton("Fixed", column);
    button->setFixedSize(Size{80.0f, 24.0f});
    column->addWidget(button);

    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "LayoutMaxWindow", ImVec2(900.0f, 900.0f));

    EXPECT_GT(size.x, 600.0f);
    EXPECT_GT(size.y, 500.0f);
}

TEST_F(WindowFixture, windowCannotBeShrunkBelowItsLayoutMinimum)
{
    class Model final : public snf::AbstractTableModel
    {
    public:
        int rowCount() const override { return 40; }
        int columnCount() const override { return 2; }
        std::string data(int r, int c) const override { return std::to_string(r + c); }
    } model;

    snf::widgets::test::TestWindow window("LayoutMinWindow");
    window.setInitialSize(500.0f, 400.0f);
    window.setInitialPosition(50.0f, 50.0f);
    window.setResizable(true);
    auto* layout = new VBoxLayout(&window);
    window.setLayout(layout);
    layout->addWidget(new Label("Header", &window));
    auto* table = new TableView(&window);
    table->setModel(&model);
    layout->addWidget(table, 1);
    layout->addWidget(new PushButton("Apply a long button label", &window));

    Size layoutMin{};
    float chromeWidth = 0.0f;
    float chromeHeight = 0.0f;
    const ImVec2 size = snf::widgets::test::dragCornerTo(window, "LayoutMinWindow", ImVec2(51.0f, 51.0f), [&] {
        layoutMin = layout->minimumSizeHint();
        const ImGuiStyle& style = ImGui::GetStyle();
        chromeWidth = style.WindowPadding.x * 2.0f;
        chromeHeight = style.WindowPadding.y * 2.0f + ImGui::GetFrameHeight();
    });

    ASSERT_GT(layoutMin.height, 0.0f);
    EXPECT_FLOAT_EQ(size.x, layoutMin.width + chromeWidth);
    EXPECT_FLOAT_EQ(size.y, layoutMin.height + chromeHeight);
}
