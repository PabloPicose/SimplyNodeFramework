#include <SNFCore/Application.h>
#include <gtest/gtest.h>

#include "ImGuiInteractionHarness.h"
#include "SNFWidgets/Label.h"
#include "imgui.h"

using namespace snf::widgets;

class LabelFixture : public ::testing::Test
{
public:
    void SetUp() override   { app = new snf::Application(0, nullptr); }
    void TearDown() override { delete app; app = nullptr; }
    snf::Application* app = nullptr;
};

TEST_F(LabelFixture, defaultConstruction)
{
    Label lbl;
    EXPECT_EQ(lbl.text(), "");
}

TEST_F(LabelFixture, constructionWithText)
{
    Label lbl("Hello");
    EXPECT_EQ(lbl.text(), "Hello");
}

TEST_F(LabelFixture, setText)
{
    Label lbl("Initial");
    lbl.setText("Updated");
    EXPECT_EQ(lbl.text(), "Updated");
}

TEST_F(LabelFixture, setTextEmpty)
{
    Label lbl("Something");
    lbl.setText("");
    EXPECT_EQ(lbl.text(), "");
}

TEST_F(LabelFixture, constructionWithParentNull)
{
    Label lbl("Test", nullptr);
    EXPECT_EQ(lbl.text(), "Test");
}

// A label with line breaks is as tall as its lines. Its Fixed vertical policy
// takes the hint as its maximum, so a hint of one line made a layout reserve
// less height than the label draws.
TEST_F(LabelFixture, aMultiLineLabelIsAsTallAsItsLines)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    Label oneLine("One");
    Label threeLines("One\nTwo\nThree");

    const float lineHeight = ImGui::CalcTextSize("One").y;
    EXPECT_GE(threeLines.sizeHint().height, 3.0f * lineHeight);
    EXPECT_GE(threeLines.minimumSizeHint().height, 3.0f * lineHeight);
    EXPECT_GT(threeLines.sizeHint().height, oneLine.sizeHint().height);
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
}

TEST_F(LabelFixture, aSingleLineLabelKeepsTheHeightOfAFrame)
{
    snf::widgets::test::ImGuiInteractionHarness harness;
    harness.beginFrame();
    Label label("One");

    EXPECT_FLOAT_EQ(label.sizeHint().height, ImGui::GetFrameHeight());
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    harness.endFrame();
}
