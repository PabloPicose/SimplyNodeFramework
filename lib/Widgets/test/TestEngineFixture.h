#pragma once

#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include <functional>
#include <string>

#include "ImGuiInteractionHarness.h"  // TestWidget
#include "imgui.h"
#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"

namespace snf::widgets::test {

/**
 * Runs UI scripts with Dear ImGui Test Engine, without a window or a GPU.
 *
 * Widgets are drawn inside an ImGui window called "W". The script finds them by
 * label with a wildcard ("**\/Accept"), because widgets push their address as ID.
 * Use IM_CHECK* inside the script; any failure fails the GoogleTest case.
 */
class TestEngineFixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = new snf::Application(0, nullptr);

        m_context = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_context);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.IniFilename = nullptr;
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

        m_engine = ImGuiTestEngine_CreateContext();
        ImGuiTestEngineIO& engineIo = ImGuiTestEngine_GetIO(m_engine);
        engineIo.ConfigRunSpeed = ImGuiTestRunSpeed_Fast;
        engineIo.ConfigLogToTTY = true;
        ImGuiTestEngine_Start(m_engine, m_context);
    }

    void TearDown() override
    {
        ImGuiTestEngine_Stop(m_engine);
        // The ImGui context must be destroyed before the engine context.
        ImGui::DestroyContext(m_context);
        ImGuiTestEngine_DestroyContext(m_engine);
        delete app;
        app = nullptr;
    }

    void runUi(const std::function<void()>& draw, const std::function<void(ImGuiTestContext*)>& script)
    {
        const std::string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();

        ImGuiTest* uiTest = IM_REGISTER_TEST(m_engine, "snf", name.c_str());
        uiTest->GuiFunc = [draw](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Appearing);
            ImGui::SetNextWindowSize(ImVec2(600.0f, 400.0f), ImGuiCond_Appearing);
            ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoSavedSettings);
            draw();
            ImGui::End();
        };
        uiTest->TestFunc = [script](ImGuiTestContext* context) {
            context->SetRef("W");
            script(context);
        };
        ImGuiTestEngine_QueueTest(m_engine, uiTest);

        constexpr int k_maxFrames = 100000;
        for (int frame = 0; frame < k_maxFrames && ! ImGuiTestEngine_IsTestQueueEmpty(m_engine); ++frame) {
            ImGui::NewFrame();
            ImGui::Render();
            ImGuiTestEngine_PostSwap(m_engine);
        }

        ASSERT_TRUE(ImGuiTestEngine_IsTestQueueEmpty(m_engine)) << "UI script did not finish";
        int tested = 0;
        int passed = 0;
        ImGuiTestEngine_GetResult(m_engine, tested, passed);
        ASSERT_EQ(tested, 1);
        EXPECT_EQ(passed, 1) << "UI script failed, see the test engine log above";
    }

    snf::Application* app = nullptr;

private:
    ImGuiContext* m_context = nullptr;
    ImGuiTestEngine* m_engine = nullptr;
};

}  // namespace snf::widgets::test
