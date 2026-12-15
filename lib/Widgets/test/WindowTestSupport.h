#pragma once

#include <functional>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/Window.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace snf::widgets::test {

class TestWindow final : public Window
{
public:
    using Window::Window;

    void renderForTest() { renderImGui(); }
};

// Renders a Window frame by frame in a headless ImGui context and drags its
// resize grip like a user would. The harness only provides the context: its
// own frame window steals focus every frame, which would cancel a drag.
class WindowRig
{
public:
    WindowRig(TestWindow& window, const char* title) : m_window(window), m_title(title) {}

    void frame(ImVec2 mouse = ImVec2(-100.0f, -100.0f), bool down = false)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        m_window.renderForTest();
        ImGui::Render();
    }

    void frames(int count)
    {
        for (int i = 0; i < count; ++i) {
            frame();
        }
    }

    ImVec2 size() const { return ImGui::FindWindowByName(m_title)->Size; }

    // Drags the bottom-right grip to `target` and releases the mouse.
    ImVec2 dragCornerTo(ImVec2 target)
    {
        const ImGuiWindow* win = ImGui::FindWindowByName(m_title);
        const ImVec2 grip(win->Pos.x + win->Size.x - 4.0f, win->Pos.y + win->Size.y - 4.0f);

        frame(grip, false);
        frame(grip, true);
        for (int i = 1; i <= 20; ++i) {
            const float t = static_cast<float>(i) / 20.0f;
            frame(ImVec2(grip.x + (target.x - grip.x) * t, grip.y + (target.y - grip.y) * t), true);
        }
        frame(target, false);
        return win->Size;
    }

private:
    ImGuiInteractionHarness m_harness;
    TestWindow& m_window;
    const char* m_title;
};

inline ImVec2 dragCornerTo(TestWindow& window,
                           const char* title,
                           ImVec2 target,
                           const std::function<void()>& inspect = {})
{
    WindowRig rig(window, title);
    rig.frames(2);
    const ImVec2 size = rig.dragCornerTo(target);
    if (inspect) {
        inspect();
    }
    return size;
}

}  // namespace snf::widgets::test
