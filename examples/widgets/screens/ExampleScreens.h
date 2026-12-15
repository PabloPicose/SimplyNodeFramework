#pragma once

/**
 * @file ExampleScreens.h
 * @brief The screens of the widget examples, without a window around them.
 *
 * Each function builds the windows of one example as children of @p parent,
 * then calls @p run in place of the event loop. The screen and everything its
 * signals refer to stay alive until @p run returns. An example passes the loop
 * of the application, so it behaves as before, and a test passes a function
 * that checks the screen, so it needs no GLFW or display.
 */

#include <SNFCore/Node.h>

#include <functional>

namespace snf {
namespace widgets {
namespace examples {

int runEchoClientScreen(snf::Node* parent, const std::function<int()>& run);
int runLayoutsScreen(snf::Node* parent, const std::function<int()>& run);
int runScrollAreaScreen(snf::Node* parent, const std::function<int()>& run);
int runSplitterScreen(snf::Node* parent, const std::function<int()>& run);
int runStackedWidgetScreen(snf::Node* parent, const std::function<int()>& run);
int runTableModelScreen(snf::Node* parent, const std::function<int()>& run);
int runTabsScreen(snf::Node* parent, const std::function<int()>& run);

}  // namespace examples
}  // namespace widgets
}  // namespace snf
