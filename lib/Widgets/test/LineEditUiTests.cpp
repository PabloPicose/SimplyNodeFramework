#include <string>
#include <vector>

#include "SNFWidgets/LineEdit.h"
#include "TestEngineFixture.h"

using namespace snf::widgets;

namespace {
using LineEditUi = test::TestEngineFixture;
}

TEST_F(LineEditUi, typingUpdatesTextAndEmitsEachChange)
{
    test::TestWidget<LineEdit> edit;
    std::vector<std::string> changes;
    edit.textChanged.connect([&](const std::string& text) { changes.push_back(text); });

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "abc");
          });

    ASSERT_FALSE(changes.empty());
    EXPECT_EQ(changes.back(), "abc");
}

TEST_F(LineEditUi, enterEmitsEditingFinishedOnce)
{
    test::TestWidget<LineEdit> edit;
    std::vector<std::string> finished;
    edit.editingFinished.connect([&](const std::string& text) { finished.push_back(text); });

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->KeyPress(ImGuiKey_Enter);
              ctx->Yield(2);
          });

    EXPECT_EQ(finished, (std::vector<std::string>{"abc"}));
}

// Disabled: known bug. The buffer only grows between frames, so text arriving in
// one frame (a paste) is cut to the current capacity.
TEST_F(LineEditUi, DISABLED_textLongerThanInitialBufferIsKept)
{
    test::TestWidget<LineEdit> edit;
    const std::string longText(600, 'x');

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars(longText.c_str());
              ctx->Yield(2);
              IM_CHECK_EQ(static_cast<int>(edit.text().size()), static_cast<int>(longText.size()));
          });
}

TEST_F(LineEditUi, readOnlyIgnoresTyping)
{
    test::TestWidget<LineEdit> edit;
    edit.setText("fixed");
    edit.setReadOnly(true);
    int changes = 0;
    edit.textChanged.connect([&](const std::string&) { ++changes; });

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "fixed");
          });

    EXPECT_EQ(changes, 0);
}

TEST_F(LineEditUi, disabledIgnoresTyping)
{
    test::TestWidget<LineEdit> edit;
    edit.setDisabled(true);
    int changes = 0;
    edit.textChanged.connect([&](const std::string&) { ++changes; });

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "");
          });

    EXPECT_EQ(changes, 0);
}

TEST_F(LineEditUi, escapeRevertsByDefault)
{
    test::TestWidget<LineEdit> edit;

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->KeyPress(ImGuiKey_Escape);
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "");
          });
}

TEST_F(LineEditUi, escapeClearsAllWhenEnabled)
{
    test::TestWidget<LineEdit> edit;
    edit.setText("start");
    edit.setEscapeClearsAll(true);

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyPress(ImGuiKey_Escape);
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "");
          });
}

// Disabled: known bug. While the field is active, ImGui keeps its own copy of the
// text, which overwrites the value given to setText().
TEST_F(LineEditUi, DISABLED_setTextWhileEditingWins)
{
    test::TestWidget<LineEdit> edit;

    runUi([&] { edit.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/##input");
              ctx->KeyChars("abc");
              ctx->Yield(2);
              edit.setText("replaced");
              ctx->Yield(2);
              IM_CHECK_STR_EQ(edit.text().c_str(), "replaced");
          });
}
