#include "SNFWidgets/LayoutEngine.h"

#include <algorithm>
#include <cstddef>

namespace snf {
namespace widgets {

namespace {

// With a stretch, an element asks for its minimum first and the stretch shares
// the rest; otherwise it asks for its hint (QLayoutStruct::smartSizeHint).
float smartHint(const AxisItem& item) { return item.stretch > 0 ? item.minimum : item.hint; }

// Less space than the minimums: shrink the spacing, then cap every element at
// a common size, so that the biggest minimums give way first.
void distributeBelowMinimums(const std::vector<AxisItem>& items,
                             float space,
                             float spacing,
                             int gapCount,
                             float minimumTotal,
                             Distribution& result)
{
    const std::size_t count = items.size();
    result.spacing = minimumTotal > 0.0f ? spacing * space / minimumTotal : 0.0f;
    const float spaceLeft = space - result.spacing * static_cast<float>(gapCount);

    if (spaceLeft <= 0.0f) {
        std::fill(result.sizes.begin(), result.sizes.end(), 0.0f);
        return;
    }

    std::vector<float> minimums;
    minimums.reserve(count);
    for (const AxisItem& item : items) {
        minimums.push_back(item.minimum);
    }
    std::sort(minimums.begin(), minimums.end());

    float sum = 0.0f;
    float used = 0.0f;
    float current = 0.0f;
    std::size_t index = 0;
    while (index < count && used < spaceLeft) {
        current = minimums[index];
        used = sum + current * static_cast<float>(count - index);
        sum += current;
        ++index;
    }
    --index;
    const float deficit = used - spaceLeft;
    const float remaining = static_cast<float>(count - index);
    const float cap = current - deficit / remaining;

    for (std::size_t i = 0; i < count; ++i) {
        result.sizes[i] = std::max(0.0f, std::min(items[i].minimum, cap));
    }
}

// Between the minimums and the hints: every element gives up the same amount,
// and one that would go under its minimum is pinned there.
void distributeBelowHints(const std::vector<AxisItem>& items, float spaceLeft, float hintTotal, Distribution& result)
{
    const std::size_t count = items.size();
    std::vector<bool> done(count, false);
    float overdraft = hintTotal - spaceLeft;
    int remaining = static_cast<int>(count);

    for (std::size_t i = 0; i < count; ++i) {
        if (items[i].minimum >= smartHint(items[i])) {
            result.sizes[i] = smartHint(items[i]);
            done[i] = true;
            --remaining;
        }
    }

    bool finished = remaining == 0;
    while (! finished) {
        finished = true;
        const float share = overdraft / static_cast<float>(remaining);
        for (std::size_t i = 0; i < count; ++i) {
            if (done[i]) {
                continue;
            }
            result.sizes[i] = smartHint(items[i]) - share;
            if (result.sizes[i] < items[i].minimum) {
                done[i] = true;
                result.sizes[i] = items[i].minimum;
                finished = false;
                overdraft -= smartHint(items[i]) - items[i].minimum;
                --remaining;
                break;
            }
        }
        if (remaining == 0) {
            finished = true;
        }
    }
}

// More space than the hints: share the extra by stretch, else among the
// expansive elements, else among all that can grow, and cap at the maximums.
// Returns the space nobody could use.
float distributeAboveHints(const std::vector<AxisItem>& items, float spaceLeft, Distribution& result)
{
    const std::size_t count = items.size();
    std::vector<bool> done(count, false);
    int remaining = static_cast<int>(count);
    int sumStretch = 0;
    int expandingCount = 0;
    bool allEmptyNonstretch = true;
    for (const AxisItem& item : items) {
        sumStretch += item.stretch;
        if (item.expansive) {
            ++expandingCount;
        }
        allEmptyNonstretch = allEmptyNonstretch && item.empty && ! item.expansive && item.stretch <= 0;
    }

    auto pin = [&](std::size_t i, float size) {
        result.sizes[i] = size;
        done[i] = true;
        spaceLeft -= size;
        sumStretch -= items[i].stretch;
        if (items[i].expansive) {
            --expandingCount;
        }
        --remaining;
    };

    for (std::size_t i = 0; i < count; ++i) {
        const AxisItem& item = items[i];
        const bool fixedHint = item.maximum <= smartHint(item);
        const bool unwantedEmpty = ! allEmptyNonstretch && item.empty && ! item.expansive && item.stretch == 0;
        if (! done[i] && (fixedHint || unwantedEmpty)) {
            pin(i, smartHint(item));
        }
    }

    float extraSpace = spaceLeft;
    float surplus = 0.0f;
    float deficit = 0.0f;
    // Every pass pins at least one element or ends the loop; the bound is a guard.
    for (std::size_t pass = 0; pass <= count + 1 && remaining > 0; ++pass) {
        surplus = 0.0f;
        deficit = 0.0f;
        extraSpace = 0.0f;
        for (std::size_t i = 0; i < count; ++i) {
            if (done[i]) {
                continue;
            }
            float size = 0.0f;
            if (sumStretch > 0) {
                size = spaceLeft * static_cast<float>(items[i].stretch) / static_cast<float>(sumStretch);
            } else if (expandingCount > 0) {
                size = spaceLeft * (items[i].expansive ? 1.0f : 0.0f) / static_cast<float>(expandingCount);
            } else {
                size = spaceLeft / static_cast<float>(remaining);
            }
            result.sizes[i] = size;
            if (size < smartHint(items[i])) {
                deficit += smartHint(items[i]) - size;
            } else if (size > items[i].maximum) {
                surplus += size - items[i].maximum;
            }
        }

        if (deficit > 0.0f && surplus <= deficit) {
            for (std::size_t i = 0; i < count; ++i) {
                if (! done[i] && result.sizes[i] < smartHint(items[i])) {
                    pin(i, smartHint(items[i]));
                }
            }
        }
        if (surplus > 0.0f && surplus >= deficit) {
            for (std::size_t i = 0; i < count; ++i) {
                if (! done[i] && result.sizes[i] > items[i].maximum) {
                    pin(i, items[i].maximum);
                }
            }
        }
        if (surplus == deficit) {
            break;
        }
    }

    return remaining == 0 ? spaceLeft : extraSpace;
}

}  // namespace

Distribution distributeSpace(const std::vector<AxisItem>& items, float space, float spacing)
{
    Distribution result;
    result.sizes.assign(items.size(), 0.0f);
    result.spacing = std::max(0.0f, spacing);
    if (items.empty()) {
        return result;
    }

    float hintTotal = 0.0f;
    float minimumTotal = 0.0f;
    int nonEmpty = 0;
    for (const AxisItem& item : items) {
        hintTotal += smartHint(item);
        minimumTotal += item.minimum;
        if (! item.empty) {
            ++nonEmpty;
        }
    }
    const int gapCount = std::max(0, nonEmpty - 1);
    const float spacingTotal = result.spacing * static_cast<float>(gapCount);

    float extraSpace = 0.0f;
    if (space < minimumTotal + spacingTotal) {
        distributeBelowMinimums(items, space, result.spacing, gapCount, minimumTotal + spacingTotal, result);
    } else if (space < hintTotal + spacingTotal) {
        distributeBelowHints(items, space - spacingTotal, hintTotal, result);
    } else {
        extraSpace = distributeAboveHints(items, space - spacingTotal, result);
    }

    // What nobody could use goes to the gaps and to both ends.
    result.extraGap = std::max(0.0f, extraSpace) / static_cast<float>(gapCount + 2);
    return result;
}

AxisItem axisItemFor(float hint,
                     float minimumHint,
                     float explicitMinimum,
                     float explicitMaximum,
                     SizePolicy policy,
                     int stretch,
                     bool empty)
{
    AxisItem item;
    item.stretch = std::max(0, stretch);
    item.expansive = wantsExpand(policy) || item.stretch > 0;
    item.empty = empty;
    if (empty) {
        item.maximum = 0.0f;
        return item;
    }

    // qSmartMinSize
    float minimum = 0.0f;
    if (! ignoresHint(policy)) {
        minimum = canShrink(policy) ? minimumHint : std::max(hint, minimumHint);
    }
    minimum = std::min(minimum, explicitMaximum);
    if (explicitMinimum > 0.0f) {
        minimum = explicitMinimum;
    }
    item.minimum = std::max(0.0f, minimum);

    // qSmartMaxSize
    const float biggerHint = std::max({hint, minimumHint, explicitMinimum});
    item.maximum = explicitMaximum;
    if (explicitMaximum >= kNoSizeLimit && ! canGrow(policy)) {
        item.maximum = biggerHint;
    }

    // QWidgetItem::sizeHint
    item.hint = std::max(explicitMinimum, std::min(std::max(hint, minimumHint), explicitMaximum));
    return item;
}

}  // namespace widgets
}  // namespace snf
