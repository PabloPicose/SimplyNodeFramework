#pragma once

/**
 * @file LayoutCheck.h
 * @brief Headless layout verification for widget trees.
 * @ingroup SNFWidgets
 */

#include <string>
#include <vector>

#include "Widget.h"

namespace snf {
namespace widgets {

/** @brief One layout rule broken by a widget tree. */
struct LayoutIssue {
    enum class Kind {
        Overlap,    ///< Two sibling widgets are drawn on top of each other.
        Overflow,   ///< A widget is drawn wider than the space given to it.
        Spacing,    ///< Two widgets of a box layout are closer than its spacing.
        Invisible,  ///< A visible widget takes no space or is outside the window.
        Clipped,    ///< The bottom of a widget is cut by a container that does not scroll.
        TooLarge,   ///< A widget is drawn larger than its maximum size.
    };

    Kind kind;
    std::string message;
};

/**
 * @brief Renders @p screen off screen and checks what every widget drew.
 *
 * No window, GPU or display is needed, so it can run in unit tests and in CI.
 * @p window is the size of the area the screen is laid out in. A `Window`
 * widget keeps the size it configures for itself.
 *
 * Content that a container can scroll to is not reported as clipped.
 *
 * Only the widgets that are drawn are checked: closed tabs, hidden widgets and
 * rows scrolled out of a table are not.
 *
 * @code
 * const auto issues = snf::widgets::checkLayout(screen, {400.0f, 600.0f});
 * for (const auto& issue : issues) {
 *     std::printf("%s\n", issue.message.c_str());
 * }
 * @endcode
 */
std::vector<LayoutIssue> checkLayout(Widget& screen, Size window);

}  // namespace widgets
}  // namespace snf
