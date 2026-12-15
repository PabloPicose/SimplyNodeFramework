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

namespace {

class TestWindow final : public Window
{
public:
    using Window::Window;

    void renderForTest() { renderImGui(); }
};

// Drags the bottom-right resize grip of the window toward `target` over many
// frames, as a user would, and returns the final ImGui window size. The
// harness only provides the ImGui context: its own frame window steals focus
// every frame, which would cancel the drag.
ImVec2 dragCornerTo(TestWindow& window, const char* title, ImVec2 target, const std::function<void()>& inspect = {})
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    auto frame = [&](ImVec2 mouse, bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        window.renderForTest();
        ImGui::Render();
    };

    const ImVec2 away(-100.0f, -100.0f);
    frame(away, false);
    frame(away, false);
    const ImGuiWindow* win = ImGui::FindWindowByName(title);
    const ImVec2 grip(win->Pos.x + win->Size.x - 4.0f, win->Pos.y + win->Size.y - 4.0f);

    frame(grip, false);
    frame(grip, true);
    for (int i = 1; i <= 20; ++i) {
        const float t = static_cast<float>(i) / 20.0f;
        frame(ImVec2(grip.x + (target.x - grip.x) * t, grip.y + (target.y - grip.y) * t), true);
    }
    frame(target, false);
    if (inspect) {
        inspect();
    }
    return win->Size;
}

}  // namespace

TEST_F(WindowFixture, resizingNeverShrinksTheWindowToNothing)
{
    TestWindow window("MinSizeWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);

    const ImVec2 size = dragCornerTo(window, "MinSizeWindow", ImVec2(101.0f, 101.0f));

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
    TestWindow window("CustomMinWindow");
    window.setInitialSize(400.0f, 300.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);
    window.setMinimumSize(250.0f, 180.0f);

    const ImVec2 size = dragCornerTo(window, "CustomMinWindow", ImVec2(101.0f, 101.0f));

    EXPECT_FLOAT_EQ(size.x, 250.0f);
    EXPECT_FLOAT_EQ(size.y, 180.0f);
}

TEST_F(WindowFixture, largerWindowsStillResizeFreely)
{
    TestWindow window("FreeResizeWindow");
    window.setInitialSize(300.0f, 200.0f);
    window.setInitialPosition(100.0f, 100.0f);
    window.setResizable(true);

    const ImVec2 size = dragCornerTo(window, "FreeResizeWindow", ImVec2(560.0f, 480.0f));

    EXPECT_GT(size.x, 400.0f);
    EXPECT_GT(size.y, 300.0f);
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

    TestWindow window("LayoutMinWindow");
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
    const ImVec2 size = dragCornerTo(window, "LayoutMinWindow", ImVec2(51.0f, 51.0f), [&] {
        layoutMin = layout->minimumSizeHint();
        const ImGuiStyle& style = ImGui::GetStyle();
        chromeWidth = style.WindowPadding.x * 2.0f;
        chromeHeight = style.WindowPadding.y * 2.0f + ImGui::GetFrameHeight();
    });

    ASSERT_GT(layoutMin.height, 0.0f);
    EXPECT_FLOAT_EQ(size.x, layoutMin.width + chromeWidth);
    EXPECT_FLOAT_EQ(size.y, layoutMin.height + chromeHeight);
}
