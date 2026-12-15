#include "SNFWidgets/Layout.h"

#include "imgui.h"

#include <algorithm>
#include <string>

namespace snf {
namespace widgets {

namespace {
int normalizedStretch(int stretch)
{
    return std::max(0, stretch);
}

int normalizedStretchItemFactor(int stretch)
{
    return std::max(1, stretch);
}

float normalizedSpacingSize(float pixels)
{
    return std::max(0.0f, pixels);
}

float defaultHorizontalSpacing()
{
    return ImGui::GetCurrentContext() ? ImGui::GetStyle().ItemSpacing.x : 0.0f;
}

float defaultVerticalSpacing()
{
    return ImGui::GetCurrentContext() ? ImGui::GetStyle().ItemSpacing.y : 0.0f;
}
}  // namespace

Layout::Layout(snf::Node* parent) : Widget(parent) {}

void Layout::addWidget(Widget* widget, int stretch)
{
    if (! widget || widget == this) {
        return;
    }

    for (auto& item : m_items) {
        if (item.type == Layout::LayoutItemType::Widget && item.widget == widget) {
            item.stretch = normalizedStretch(stretch);
            if (! widget->parent()) {
                widget->setParent(this);
            }
            return;
        }
    }

    if (! widget->parent()) {
        widget->setParent(this);
    }

    Item item;
    item.type = LayoutItemType::Widget;
    item.widget = snf::NodePtr<Widget>(widget);
    item.stretch = normalizedStretch(stretch);
    m_items.push_back(item);
}

void Layout::addSpacing(float pixels)
{
    Item item;
    item.type = LayoutItemType::FixedSpacer;
    item.fixedSize = normalizedSpacingSize(pixels);
    m_items.push_back(item);
}

void Layout::addStretch(int factor)
{
    Item item;
    item.type = LayoutItemType::StretchSpacer;
    item.stretch = normalizedStretchItemFactor(factor);
    m_items.push_back(item);
}

void Layout::removeWidget(Widget* widget)
{
    m_items.erase(
        std::remove_if(
            m_items.begin(),
            m_items.end(),
            [widget](const Item& item) {
                return item.type == Layout::LayoutItemType::Widget && item.widget == widget;
            }),
        m_items.end());
}

void Layout::setStretch(Widget* widget, int stretch)
{
    for (auto& item : m_items) {
        if (item.type == LayoutItemType::Widget && item.widget == widget) {
            item.stretch = normalizedStretch(stretch);
            return;
        }
    }
}

int Layout::count() const
{
    return static_cast<int>(m_items.size());
}

Layout::LayoutItemType Layout::itemTypeAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return LayoutItemType::Widget;
    }
    return m_items[static_cast<std::size_t>(index)].type;
}

Widget* Layout::widgetAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return nullptr;
    }

    const auto& item = m_items[static_cast<std::size_t>(index)];
    if (item.type != LayoutItemType::Widget) {
        return nullptr;
    }

    const auto& widget = item.widget;
    return widget ? widget.get() : nullptr;
}

int Layout::stretchAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return 0;
    }
    return m_items[static_cast<std::size_t>(index)].stretch;
}

float Layout::fixedSpacingAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return 0.0f;
    }

    const auto& item = m_items[static_cast<std::size_t>(index)];
    return item.type == LayoutItemType::FixedSpacer ? item.fixedSize : 0.0f;
}

bool Layout::containsWidget(const Widget* widget) const
{
    if (! widget) {
        return false;
    }

    for (const auto& item : m_items) {
        if (item.type != LayoutItemType::Widget) {
            continue;
        }

        if (! item.widget) {
            continue;
        }

        Widget* itemWidget = item.widget.get();
        if (itemWidget == widget) {
            return true;
        }

        if (itemWidget->containsWidget(widget)) {
            return true;
        }
    }

    return false;
}

void Layout::setSpacing(float spacing)
{
    m_spacing = spacing;
}

float Layout::spacing() const
{
    return m_spacing;
}

const std::vector<Layout::Item>& Layout::items() const
{
    return m_items;
}

std::vector<Layout::Item> Layout::activeItems() const
{
    std::vector<Item> active;
    active.reserve(m_items.size());

    for (const auto& item : m_items) {
        if (item.type != LayoutItemType::Widget) {
            active.push_back(item);
        } else if (item.widget && ! item.widget.isMarkedToDelete()) {
            active.push_back(item);
        }
    }

    return active;
}

void Layout::renderWidget(Widget* widget, float width, float height)
{
    if (! widget) {
        return;
    }

    ImGui::PushID(widget);
    widget->renderWidgetConstrained(width, height);
    ImGui::PopID();
}

void Layout::renderImGuiConstrained(float width, float height)
{
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const Size hint = sizeHint();

    const float childWidth = std::max(0.0f, width > 0.0f ? width : available.x);
    const float childHeight = std::max(0.0f, height > 0.0f ? height : hint.height);
    if (childWidth <= 0.0f || childHeight <= 0.0f) {
        renderImGui();
        return;
    }

    const ImGuiWindowFlags childFlags = ImGuiWindowFlags_NoSavedSettings
        | ImGuiWindowFlags_NoScrollbar
        | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushID(this);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool visible = ImGui::BeginChild("layout_bounds", ImVec2(childWidth, childHeight), ImGuiChildFlags_None, childFlags);
    ImGui::PopStyleVar();
    if (visible) {
        renderImGui();
    }
    ImGui::EndChild();
    ImGui::PopID();
}

VBoxLayout::VBoxLayout(snf::Node* parent) : Layout(parent) {}

Size VBoxLayout::sizeHint() const
{
    const auto active = activeItems();
    if (active.empty()) {
        return {};
    }

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : defaultVerticalSpacing();
    float width = 0.0f;
    float height = 0.0f;

    for (const auto& item : active) {
        if (item.type == LayoutItemType::Widget) {
            const Size hint = item.widget ? item.widget->sizeHint() : Size{};
            width = std::max(width, hint.width);
            height += std::max(0.0f, hint.height);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            height += item.fixedSize;
        }
    }

    height += effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    return Size{width, height};
}

Size VBoxLayout::minimumSizeHint() const
{
    const auto active = activeItems();
    if (active.empty()) {
        return {};
    }

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : defaultVerticalSpacing();
    float width = 0.0f;
    float height = 0.0f;

    for (const auto& item : active) {
        if (item.type == LayoutItemType::Widget) {
            const Size min = item.widget ? item.widget->minimumSizeHint() : Size{};
            width = std::max(width, min.width);
            height += std::max(0.0f, min.height);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            height += item.fixedSize;
        }
    }

    height += effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    return Size{width, height};
}

void VBoxLayout::renderImGui()
{
    const auto active = activeItems();
    if (active.empty()) {
        return;
    }

    ImGui::PushID(this);

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : ImGui::GetStyle().ItemSpacing.y;
    if (spacing() >= 0.0f) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, spacing()));
    }

    int totalStretch = 0;
    float fixedHeight = 0.0f;
    for (const auto& item : active) {
        if (item.type == LayoutItemType::Widget) {
            // A widget with stretch shares the free space; its hint is not
            // reserved, or a tall widget such as a table could never shrink.
            if (item.stretch <= 0) {
                fixedHeight += item.widget ? item.widget->sizeHint().height : 0.0f;
            }
            totalStretch += item.stretch;
        } else if (item.type == LayoutItemType::FixedSpacer) {
            fixedHeight += item.fixedSize;
        } else if (item.type == LayoutItemType::StretchSpacer) {
            totalStretch += item.stretch;
        }
    }

    const float availableHeight = ImGui::GetContentRegionAvail().y;
    const float spacingHeight = effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    const float stretchHeight = std::max(0.0f, availableHeight - fixedHeight - spacingHeight);

    // Share the free space by stretch factor, but never give a widget less
    // than its minimum. A widget that would get less is pinned to its minimum
    // and the others share what is left. Applying the minimums on top of plain
    // proportions would add up to more than the layout's minimum height.
    std::vector<float> allocated(active.size(), 0.0f);
    {
        std::vector<bool> pinned(active.size(), false);
        float pool = stretchHeight;
        int remainingStretch = totalStretch;
        bool changed = true;
        while (changed && remainingStretch > 0) {
            changed = false;
            for (std::size_t i = 0; i < active.size(); ++i) {
                const auto& item = active[i];
                if (pinned[i] || item.stretch <= 0 || item.type == LayoutItemType::FixedSpacer) {
                    continue;
                }
                const float minHeight =
                    item.type == LayoutItemType::Widget && item.widget ? item.widget->minimumSizeHint().height : 0.0f;
                const float share = pool * static_cast<float>(item.stretch) / static_cast<float>(remainingStretch);
                if (share < minHeight) {
                    pinned[i] = true;
                    allocated[i] = minHeight;
                    pool -= minHeight;
                    remainingStretch -= item.stretch;
                    changed = true;
                }
            }
        }
        pool = std::max(0.0f, pool);
        for (std::size_t i = 0; i < active.size(); ++i) {
            const auto& item = active[i];
            if (! pinned[i] && item.stretch > 0 && item.type != LayoutItemType::FixedSpacer && remainingStretch > 0) {
                allocated[i] = pool * static_cast<float>(item.stretch) / static_cast<float>(remainingStretch);
            }
        }
    }

    for (std::size_t i = 0; i < active.size(); ++i) {
        const auto& item = active[i];
        if (item.type == LayoutItemType::FixedSpacer) {
            ImGui::Dummy(ImVec2(0.0f, item.fixedSize));
            continue;
        }

        if (item.type == LayoutItemType::StretchSpacer) {
            ImGui::Dummy(ImVec2(0.0f, totalStretch > 0 ? allocated[i] : 0.0f));
            continue;
        }

        Widget* widget = item.widget.get();
        const Size hint = widget ? widget->sizeHint() : Size{};
        if (totalStretch > 0 && item.stretch > 0) {
            renderWidget(widget, -1.0f, std::max(1.0f, allocated[i]));
            continue;
        }
        renderWidget(widget, -1.0f, hint.height > 0.0f ? hint.height : -1.0f);
    }

    if (spacing() >= 0.0f) {
        ImGui::PopStyleVar();
    }

    ImGui::PopID();
}

HBoxLayout::HBoxLayout(snf::Node* parent) : Layout(parent) {}

Size HBoxLayout::sizeHint() const
{
    const auto active = activeItems();
    if (active.empty()) {
        return {};
    }

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : defaultHorizontalSpacing();
    float width = 0.0f;
    float height = 0.0f;

    for (const auto& item : active) {
        if (item.type == LayoutItemType::Widget) {
            const Size hint = item.widget ? item.widget->sizeHint() : Size{};
            width += std::max(0.0f, hint.width);
            height = std::max(height, hint.height);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            width += item.fixedSize;
        }
    }

    width += effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    return Size{width, height};
}

Size HBoxLayout::minimumSizeHint() const
{
    const auto active = activeItems();
    if (active.empty()) {
        return {};
    }

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : defaultHorizontalSpacing();
    float width = 0.0f;
    float height = 0.0f;

    for (const auto& item : active) {
        if (item.type == LayoutItemType::Widget) {
            const Size min = item.widget ? item.widget->minimumSizeHint() : Size{};
            width += std::max(0.0f, min.width);
            height = std::max(height, min.height);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            width += item.fixedSize;
        }
    }

    width += effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    return Size{width, height};
}

void HBoxLayout::renderImGui()
{
    const auto active = activeItems();
    if (active.empty()) {
        return;
    }

    ImGui::PushID(this);

    const float effectiveSpacing = spacing() >= 0.0f ? spacing() : ImGui::GetStyle().ItemSpacing.x;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float availableWidth = ImGui::GetContentRegionAvail().x;

    // A widget without a preferred width and without stretch takes a share of
    // the free space, starting from a usable minimum.
    const float nominalWidth = ImGui::GetFrameHeight() * 3.0f;

    std::vector<float> widths(active.size(), 0.0f);
    std::vector<int> stretches(active.size(), 0);
    float widgetWidth = 0.0f;
    float spacerWidth = 0.0f;
    float maxHintHeight = 0.0f;
    int totalStretch = 0;
    for (std::size_t i = 0; i < active.size(); ++i) {
        const auto& item = active[i];
        stretches[i] = item.stretch;
        if (item.type == LayoutItemType::Widget) {
            const Size hint = item.widget ? item.widget->sizeHint() : Size{};
            widths[i] = std::max(0.0f, hint.width);
            if (widths[i] <= 0.0f && item.stretch <= 0) {
                widths[i] = nominalWidth;
                stretches[i] = 1;
            }
            widgetWidth += widths[i];
            maxHintHeight = std::max(maxHintHeight, hint.height);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            widths[i] = item.fixedSize;
            spacerWidth += item.fixedSize;
        }
        totalStretch += stretches[i];
    }

    const float totalSpacing = effectiveSpacing * static_cast<float>(active.size() > 1 ? active.size() - 1 : 0);
    const float budget = std::max(0.0f, availableWidth - spacerWidth - totalSpacing);
    const float layoutHeight = maxHintHeight > 0.0f ? maxHintHeight : ImGui::GetFrameHeight();

    // Widgets that do not fit shrink, but only down to their minimum width, and
    // each by how much it can give up, as in Qt. If even the minimums do not
    // fit, what is left is taken in proportion so that nothing spills out.
    float deficit = std::max(0.0f, widgetWidth - budget);
    if (deficit > 0.0f) {
        std::vector<float> capacity(active.size(), 0.0f);
        float totalCapacity = 0.0f;
        for (std::size_t i = 0; i < active.size(); ++i) {
            if (active[i].type != LayoutItemType::Widget || ! active[i].widget) {
                continue;
            }
            const float min = std::min(widths[i], std::max(0.0f, active[i].widget->minimumSizeHint().width));
            capacity[i] = widths[i] - min;
            totalCapacity += capacity[i];
        }
        const float taken = std::min(deficit, totalCapacity);
        for (std::size_t i = 0; i < active.size(); ++i) {
            if (totalCapacity > 0.0f) {
                widths[i] -= taken * capacity[i] / totalCapacity;
            }
        }
        widgetWidth -= taken;
        deficit -= taken;
    }
    const float shrink = deficit > 0.0f && widgetWidth > 0.0f ? (widgetWidth - deficit) / widgetWidth : 1.0f;
    const float remainingWidth = std::max(0.0f, budget - widgetWidth);

    float x = start.x;
    for (std::size_t i = 0; i < active.size(); ++i) {
        const auto& item = active[i];
        float itemWidth = item.type == LayoutItemType::Widget ? widths[i] * shrink : widths[i];
        if (totalStretch > 0 && stretches[i] > 0) {
            itemWidth += remainingWidth * static_cast<float>(stretches[i]) / static_cast<float>(totalStretch);
        }

        if (item.type == LayoutItemType::Widget) {
            ImGui::SetCursorScreenPos(ImVec2(x, start.y));
            renderWidget(item.widget.get(), std::max(1.0f, itemWidth), -1.0f);
        }

        x += itemWidth + effectiveSpacing;
    }

    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + std::max(0.0f, layoutHeight)));
    ImGui::Dummy(ImVec2(std::max(0.0f, availableWidth), 0.0f));

    ImGui::PopID();
}

FormLayout::FormLayout(snf::Node* parent) : Layout(parent) {}

void FormLayout::addRow(const std::string& label, Widget* widget, int stretch)
{
    if (! widget || widget == this) {
        return;
    }

    if (! widget->parent()) {
        widget->setParent(this);
    }

    m_rows.push_back({label, snf::NodePtr<Widget>(widget), normalizedStretch(stretch)});
}

int FormLayout::rowCount() const
{
    return static_cast<int>(m_rows.size());
}

std::string FormLayout::rowLabelAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_rows.size())) {
        return {};
    }
    return m_rows[static_cast<std::size_t>(index)].label;
}

Widget* FormLayout::rowWidgetAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_rows.size())) {
        return nullptr;
    }

    const auto& widget = m_rows[static_cast<std::size_t>(index)].widget;
    return widget ? widget.get() : nullptr;
}

int FormLayout::rowStretchAt(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_rows.size())) {
        return 0;
    }
    return m_rows[static_cast<std::size_t>(index)].stretch;
}

Size FormLayout::sizeHint() const
{
    if (m_rows.empty()) {
        return {};
    }

    float labelWidth = 0.0f;
    float fieldWidth = 0.0f;
    float height = 0.0f;

    const float columnSpacing = defaultHorizontalSpacing();
    const float rowHeight = ImGui::GetCurrentContext() ? ImGui::GetFrameHeight() : 0.0f;
    // The rows are table rows: ImGui pads each one above and below with the
    // cell padding and adds no item spacing between them.
    const float rowPadding = ImGui::GetCurrentContext() ? ImGui::GetStyle().CellPadding.y * 2.0f : 0.0f;

    for (const auto& row : m_rows) {
        if (ImGui::GetCurrentContext() && ! row.label.empty()) {
            labelWidth = std::max(labelWidth, ImGui::CalcTextSize(row.label.c_str()).x);
        }

        const Size hint = row.widget ? row.widget->sizeHint() : Size{};
        fieldWidth = std::max(fieldWidth, hint.width);
        height += std::max(rowHeight, hint.height) + rowPadding;
    }

    return Size{labelWidth + columnSpacing + fieldWidth, height};
}

Size FormLayout::minimumSizeHint() const
{
    if (m_rows.empty()) {
        return {};
    }

    float labelWidth = 0.0f;
    float fieldWidth = 0.0f;
    float height = 0.0f;

    const float columnSpacing = defaultHorizontalSpacing();
    const float rowHeight = ImGui::GetCurrentContext() ? ImGui::GetFrameHeight() : 0.0f;
    const float rowPadding = ImGui::GetCurrentContext() ? ImGui::GetStyle().CellPadding.y * 2.0f : 0.0f;

    for (const auto& row : m_rows) {
        if (ImGui::GetCurrentContext() && ! row.label.empty()) {
            labelWidth = std::max(labelWidth, ImGui::CalcTextSize(row.label.c_str()).x);
        }

        const Size min = row.widget ? row.widget->minimumSizeHint() : Size{};
        fieldWidth = std::max(fieldWidth, min.width);
        height += std::max(rowHeight, min.height) + rowPadding;
    }

    return Size{labelWidth + columnSpacing + fieldWidth, height};
}

bool FormLayout::containsWidget(const Widget* widget) const
{
    if (! widget) {
        return false;
    }

    for (const auto& row : m_rows) {
        if (! row.widget) {
            continue;
        }

        Widget* rowWidget = row.widget.get();
        if (rowWidget == widget) {
            return true;
        }

        if (rowWidget->containsWidget(widget)) {
            return true;
        }
    }

    return false;
}

void FormLayout::renderImGui()
{
    if (m_rows.empty()) {
        return;
    }

    ImGui::PushID(this);

    const ImGuiTableFlags flags =
        ImGuiTableFlags_SizingStretchProp |
        ImGuiTableFlags_NoSavedSettings |
        ImGuiTableFlags_NoPadOuterX;

    // Rows keep their preferred height while it fits. When the form is given
    // less, each row shrinks toward its minimum in proportion to how much it
    // can shrink, as in Qt, instead of spilling out of the form.
    const float rowHeight = ImGui::GetFrameHeight();
    const float rowPadding = ImGui::GetStyle().CellPadding.y * 2.0f;
    std::vector<float> rowHeights;
    std::vector<float> rowShrink;
    float totalHeight = 0.0f;
    float totalShrink = 0.0f;
    for (const auto& row : m_rows) {
        if (! row.widget || row.widget.isMarkedToDelete()) {
            continue;
        }
        const float hint = std::max(rowHeight, row.widget->sizeHint().height);
        const float min = std::min(hint, std::max(rowHeight, row.widget->minimumSizeHint().height));
        rowHeights.push_back(hint);
        rowShrink.push_back(hint - min);
        totalHeight += hint + rowPadding;
        totalShrink += hint - min;
    }
    const float available = ImGui::GetContentRegionAvail().y;
    const float deficit = available > 0.0f ? std::max(0.0f, totalHeight - available) : 0.0f;
    const float taken = std::min(deficit, totalShrink);
    std::size_t visibleRow = 0;

    if (ImGui::BeginTable("FormLayout", 2, flags)) {
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthStretch);

        for (const auto& row : m_rows) {
            if (! row.widget || row.widget.isMarkedToDelete()) {
                continue;
            }

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (! row.label.empty()) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(row.label.c_str());
            }

            ImGui::TableSetColumnIndex(1);
            const float width = row.stretch > 0 ? ImGui::GetContentRegionAvail().x : -1.0f;
            const float shrink = totalShrink > 0.0f ? taken * rowShrink[visibleRow] / totalShrink : 0.0f;
            const float height = rowHeights[visibleRow] - shrink;
            ++visibleRow;
            renderWidget(row.widget.get(), width, row.widget->sizeHint().height > 0.0f ? height : -1.0f);
        }

        ImGui::EndTable();
    }

    ImGui::PopID();
}

}  // namespace widgets
}  // namespace snf
