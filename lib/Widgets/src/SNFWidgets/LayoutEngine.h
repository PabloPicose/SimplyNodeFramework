#pragma once

/**
 * @file LayoutEngine.h
 * @brief Space distribution along one axis, as Qt's `qGeomCalc` does it.
 * @ingroup SNFWidgets
 */

#include <SNFWidgets/Widget.h>

#include <vector>

namespace snf {
namespace widgets {

/**
 * @brief One element of a box layout along its main axis.
 *
 * It is what Qt calls a `QLayoutStruct`: the limits already take the size
 * policy into account, see axisItemFor().
 */
struct AxisItem {
    float hint = 0.0f;             ///< Preferred size.
    float minimum = 0.0f;          ///< The element is never smaller than this.
    float maximum = kNoSizeLimit;  ///< The element is never larger than this.
    bool expansive = false;        ///< Wants the extra space.
    int stretch = 0;               ///< Share of the extra space. Zero means none.
    bool empty = false;            ///< Hidden: no size and no spacing.
};

/** @brief Result of distributeSpace(). */
struct Distribution {
    std::vector<float> sizes;  ///< Size of each element, in the order given.
    float spacing = 0.0f;      ///< Space between two non-empty elements.
    float extraGap = 0.0f;     ///< Extra space added in every gap and at both ends.
};

/**
 * @brief Shares @p space among @p items, following Qt's `qGeomCalc`.
 *
 * With less space than the minimums, the biggest minimums give way first and
 * the spacing shrinks. Between the minimums and the hints, every element gives
 * up the same amount, down to its minimum. With more space than the hints, the
 * extra goes to the elements with a stretch, else to the expansive ones, else
 * to all that can grow, and no element passes its maximum. Space that nobody
 * can use is returned in `extraGap`, to be added in every gap and at both ends.
 *
 * It works in `float` and does not round, unlike Qt.
 */
Distribution distributeSpace(const std::vector<AxisItem>& items, float space, float spacing);

/**
 * @brief Turns a widget's hints and policy on one axis into an AxisItem.
 *
 * Follows `qSmartMinSize` and `qSmartMaxSize`. A policy that cannot shrink has
 * the larger of the hint and the minimum hint as its minimum. With no explicit
 * maximum, a policy that cannot grow has that same value as its maximum. An
 * explicit minimum above zero replaces the computed one.
 *
 * @param hint            `sizeHint()` on this axis.
 * @param minimumHint     `minimumSizeHint()` on this axis.
 * @param explicitMinimum Explicit minimum, or 0 for none.
 * @param explicitMaximum Explicit maximum, or `kNoSizeLimit` for none.
 * @param policy          Size policy on this axis.
 * @param stretch         Stretch factor from the layout.
 * @param empty           True for a hidden widget.
 */
AxisItem axisItemFor(float hint,
                     float minimumHint,
                     float explicitMinimum,
                     float explicitMaximum,
                     SizePolicy policy,
                     int stretch,
                     bool empty);

}  // namespace widgets
}  // namespace snf
