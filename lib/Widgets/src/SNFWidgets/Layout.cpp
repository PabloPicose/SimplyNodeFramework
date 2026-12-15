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

bool Layout::mainAxisIsVertical() const { return true; }

bool Layout::expandsAlong(bool vertical) const
{
    const bool mainAlong = mainAxisIsVertical() == vertical;
    for (const auto& item : m_items) {
        if (item.type == LayoutItemType::StretchSpacer) {
            if (mainAlong) {
                return true;
            }
            continue;
        }
        if (item.type != LayoutItemType::Widget || ! item.widget || item.widget.isMarkedToDelete() ||
            ! item.widget->isEffectivelyVisible()) {
            continue;
        }
        if (mainAlong && item.stretch > 0) {
            return true;
        }
        const AxisItem element = axisItem(item.widget.get(), vertical, 0);
        if (element.expansive) {
            return true;
        }
    }
    return false;
}

AxisItem Layout::axisItem(const Widget* widget, bool vertical, int stretch)
{
    SizePolicy policy = vertical ? widget->m_verticalPolicy : widget->m_horizontalPolicy;
    // A layout expands when one of its widgets does, unless the user gave it a policy.
    if (const auto* layout = dynamic_cast<const Layout*>(widget); layout && ! widget->m_ownSizePolicy) {
        policy = layout->expandsAlong(vertical) ? SizePolicy::Expanding : SizePolicy::Preferred;
    }

    const Size hint = widget->sizeHint();
    const Size minimumHint = widget->minimumSizeHint();
    const Size explicitMinimum = widget->m_minimumSize;
    const Size explicitMaximum = widget->m_maximumSize;
    return axisItemFor(vertical ? hint.height : hint.width,
                       vertical ? minimumHint.height : minimumHint.width,
                       vertical ? explicitMinimum.height : explicitMinimum.width,
                       vertical ? explicitMaximum.height : explicitMaximum.width,
                       policy,
                       stretch,
                       ! widget->isEffectivelyVisible());
}

std::vector<AxisItem> Layout::boxElements(const std::vector<Item>& active, bool vertical) const
{
    std::vector<AxisItem> elements;
    elements.reserve(active.size());
    for (const auto& item : active) {
        AxisItem element;
        if (item.type == LayoutItemType::Widget) {
            element = axisItem(item.widget.get(), vertical, item.stretch);
        } else if (item.type == LayoutItemType::FixedSpacer) {
            element.hint = element.minimum = element.maximum = item.fixedSize;
            element.empty = true;
        } else {
            element.expansive = true;
            element.stretch = item.stretch;
            element.empty = true;
        }
        elements.push_back(element);
    }
    return elements;
}

Size Layout::boxMinimumSize(bool vertical) const
{
    const auto active = activeItems();
    if (active.empty()) {
        return {};
    }

    const float spacingValue =
        spacing() >= 0.0f ? spacing() : (vertical ? defaultVerticalSpacing() : defaultHorizontalSpacing());
    const auto elements = boxElements(active, vertical);

    float main = 0.0f;
    float cross = 0.0f;
    int nonEmpty = 0;
    for (std::size_t i = 0; i < active.size(); ++i) {
        main += elements[i].minimum;
        if (! elements[i].empty) {
            ++nonEmpty;
        }
        if (active[i].type == LayoutItemType::Widget && ! elements[i].empty) {
            cross = std::max(cross, axisItem(active[i].widget.get(), ! vertical, 0).minimum);
        }
    }
    main += spacingValue * static_cast<float>(nonEmpty > 1 ? nonEmpty - 1 : 0);
    return vertical ? Size{cross, main} : Size{main, cross};
}

void Layout::renderBox(bool vertical)
{
    const auto active = activeItems();
    if (active.empty()) {
        return;
    }

    ImGui::PushID(this);

    const ImGuiStyle& style = ImGui::GetStyle();
    const float spacingValue = spacing() >= 0.0f ? spacing() : (vertical ? style.ItemSpacing.y : style.ItemSpacing.x);
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float mainAvailable = vertical ? available.y : available.x;
    const float crossAvailable = vertical ? available.x : available.y;

    const std::vector<AxisItem> elements = boxElements(active, vertical);
    int nonEmpty = 0;
    float hintTotal = 0.0f;
    for (const auto& element : elements) {
        if (! element.empty) {
            ++nonEmpty;
        }
        hintTotal += element.stretch > 0 ? element.minimum : element.hint;
    }

    // With no known size, lay the items out at their preferred size.
    const float gapCount = static_cast<float>(nonEmpty > 1 ? nonEmpty - 1 : 0);
    const float space = mainAvailable > 0.0f ? mainAvailable : hintTotal + spacingValue * gapCount;
    // The spacing is kept even when the space is short: qGeomCalc would shrink
    // it first, but the children are drawn at their own minimum and would touch.
    const float totalSpacing = spacingValue * gapCount;
    Distribution distribution = distributeSpace(elements, std::max(0.0f, space - totalSpacing), 0.0f);
    distribution.spacing = spacingValue;

    // Below the sum of the minimums qGeomCalc shrinks the items under them. A
    // row keeps doing that, because widgets accept a narrower width. A column
    // does not: controls have a height of their own and would overlap the next
    // one, so its items keep their minimum and the content overflows the end,
    // where a ScrollArea can scroll it or a Window can grow.
    if (vertical) {
        float minimumTotal = 0.0f;
        for (const auto& element : elements) {
            minimumTotal += element.minimum;
        }
        if (space - totalSpacing < minimumTotal) {
            for (std::size_t i = 0; i < elements.size(); ++i) {
                distribution.sizes[i] = elements[i].minimum;
            }
            distribution.extraGap = 0.0f;
        }
    }

    float position = distribution.extraGap;
    float crossExtent = 0.0f;
    for (std::size_t i = 0; i < active.size(); ++i) {
        const auto& item = active[i];
        const float size = distribution.sizes[i];

        if (item.type == LayoutItemType::Widget && ! elements[i].empty) {
            // Across the axis a widget fills the available size if it can
            // grow, and keeps its hint if it cannot.
            const AxisItem cross = axisItem(item.widget.get(), ! vertical, 0);
            // Qt caps the size across the axis by the maximum only: when the
            // space is short, the window keeps the layout above its minimum.
            const float crossSize = crossAvailable > 0.0f ? std::min(crossAvailable, cross.maximum)
                                                          : (cross.hint > 0.0f ? cross.hint : -1.0f);
            crossExtent = std::max(crossExtent, crossSize);

            ImGui::SetCursorScreenPos(vertical ? ImVec2(start.x, start.y + position)
                                               : ImVec2(start.x + position, start.y));
            renderWidget(item.widget.get(), vertical ? crossSize : size, vertical ? size : crossSize);
        }

        position += size;
        if (! elements[i].empty) {
            position += distribution.spacing + distribution.extraGap;
        }
    }

    // Register the end of the content so ImGui sees where the layout stops.
    const float mainExtent =
        std::max(0.0f, position - (nonEmpty > 0 ? distribution.spacing + distribution.extraGap : 0.0f));
    ImGui::SetCursorScreenPos(vertical ? ImVec2(start.x, start.y + mainExtent) : ImVec2(start.x, start.y));
    ImGui::Dummy(vertical ? ImVec2(std::max(0.0f, crossAvailable), 0.0f)
                          : ImVec2(std::max(0.0f, mainExtent), std::max(0.0f, crossExtent)));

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

Size VBoxLayout::minimumSizeHint() const { return boxMinimumSize(true); }

void VBoxLayout::renderImGui() { renderBox(true); }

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

Size HBoxLayout::minimumSizeHint() const { return boxMinimumSize(false); }

void HBoxLayout::renderImGui() { renderBox(false); }

bool HBoxLayout::mainAxisIsVertical() const { return false; }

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

        // The same minimum the rows are laid out with, so a Fixed row counts its hint.
        const AxisItem vertical = row.widget ? axisItem(row.widget.get(), true, 0) : AxisItem{};
        const AxisItem horizontal = row.widget ? axisItem(row.widget.get(), false, 0) : AxisItem{};
        fieldWidth = std::max(fieldWidth, horizontal.minimum);
        height += std::max(rowHeight, vertical.minimum) + rowPadding;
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

    // Rows are shared out with the size policies, as QFormLayout does with
    // qGeomCalc. A row is as tall as the larger of its label and its field, and
    // the cell padding is part of it. With no row that expands, Qt adds a
    // stretch at the bottom, so the extra space stays under the last row.
    const float rowHeight = ImGui::GetFrameHeight();
    const float rowPadding = ImGui::GetStyle().CellPadding.y * 2.0f;
    std::vector<AxisItem> elements;
    bool anyExpansive = false;
    for (const auto& row : m_rows) {
        if (! row.widget || row.widget.isMarkedToDelete()) {
            continue;
        }
        AxisItem element = axisItem(row.widget.get(), true, 0);
        element.hint = std::max(rowHeight, element.hint) + rowPadding;
        element.minimum = std::max(rowHeight, element.minimum) + rowPadding;
        if (element.maximum < kNoSizeLimit) {
            element.maximum = std::max(element.minimum, element.maximum + rowPadding);
        }
        element.hint = std::max(element.minimum, std::min(element.hint, element.maximum));
        anyExpansive = anyExpansive || element.expansive || element.stretch > 0;
        elements.push_back(element);
    }
    if (! anyExpansive) {
        AxisItem bottom;
        bottom.expansive = true;
        bottom.stretch = 1;
        elements.push_back(bottom);
    }

    float hintTotal = 0.0f;
    float minimumTotal = 0.0f;
    for (const auto& element : elements) {
        hintTotal += element.hint;
        minimumTotal += element.minimum;
    }
    const float available = ImGui::GetContentRegionAvail().y;
    Distribution distribution;
    if (available > 0.0f) {
        distribution = distributeSpace(elements, available, 0.0f);
        // As in a column, below the minimums the rows keep their minimum and
        // the content overflows the end.
        if (available < minimumTotal) {
            for (std::size_t i = 0; i < elements.size(); ++i) {
                distribution.sizes[i] = elements[i].minimum;
            }
        }
    } else {
        distribution.sizes.assign(elements.size(), 0.0f);
        for (std::size_t i = 0; i < elements.size(); ++i) {
            distribution.sizes[i] = elements[i].hint;
        }
    }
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
            const float height = distribution.sizes[visibleRow] - rowPadding;
            ++visibleRow;
            renderWidget(row.widget.get(), width, row.widget->sizeHint().height > 0.0f ? height : -1.0f);
        }

        ImGui::EndTable();
    }

    ImGui::PopID();
}

}  // namespace widgets
}  // namespace snf
