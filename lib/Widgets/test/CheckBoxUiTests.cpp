#include <vector>

#include "SNFWidgets/CheckBox.h"
#include "TestEngineFixture.h"

using namespace snf::widgets;

namespace {
using CheckBoxUi = test::TestEngineFixture;
}

TEST_F(CheckBoxUi, clickTogglesStateAndEmitsNewValue)
{
    test::TestWidget<CheckBox> box("Accept");
    std::vector<bool> emitted;
    box.stateChanged.connect([&](bool checked) { emitted.push_back(checked); });

    runUi([&] { box.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/Accept");
              IM_CHECK(box.isChecked());
              ctx->ItemClick("**/Accept");
              IM_CHECK(! box.isChecked());
          });

    EXPECT_EQ(emitted, (std::vector<bool>{true, false}));
}

TEST_F(CheckBoxUi, programmaticChangeDoesNotEmit)
{
    test::TestWidget<CheckBox> box("Accept");
    int changes = 0;
    box.stateChanged.connect([&](bool) { ++changes; });

    runUi([&] { box.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              box.setChecked(true);
              ctx->Yield(2);
              IM_CHECK(box.isChecked());
          });

    EXPECT_EQ(changes, 0);
}

TEST_F(CheckBoxUi, disabledIgnoresClick)
{
    test::TestWidget<CheckBox> box("Accept");
    box.setDisabled(true);
    int changes = 0;
    box.stateChanged.connect([&](bool) { ++changes; });

    runUi([&] { box.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              ctx->ItemClick("**/Accept");
              IM_CHECK(! box.isChecked());
          });

    EXPECT_EQ(changes, 0);
}

TEST_F(CheckBoxUi, hiddenIsNotDrawn)
{
    test::TestWidget<CheckBox> box("Accept");

    runUi([&] { box.renderForTest(); },
          [&](ImGuiTestContext* ctx) {
              IM_CHECK(ctx->ItemExists("**/Accept"));
              box.setVisible(false);
              ctx->Yield(2);
              IM_CHECK(! ctx->ItemExists("**/Accept"));
          });
}
