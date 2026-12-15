#include "SNFWidgets/Widget.h"

#include <algorithm>

#include "../private/LayoutRecorder.h"
#include "imgui.h"

namespace snf {
namespace widgets {

Widget::Widget(snf::Node* parent) : snf::Node(parent) {}

void Widget::setEnabled(bool enabled)
{
    m_enabled = enabled;
}

void Widget::setDisabled(bool disabled)
{
    setEnabled(! disabled);
}

bool Widget::isEnabled() const
{
    return m_enabled;
}

bool Widget::isEffectivelyEnabled() const
{
    if (! m_enabled) {
        return false;
    }

    const snf::Node* current = parent();
    while (current) {
        const auto* widgetParent = dynamic_cast<const Widget*>(current);
        if (widgetParent && ! widgetParent->isEnabled()) {
            return false;
        }
        current = current->parent();
    }

    return true;
}

void Widget::setVisible(bool visible)
{
    m_visible = visible;
}

void Widget::setHidden(bool hidden)
{
    setVisible(! hidden);
}

bool Widget::isVisible() const
{
    return m_visible;
}

bool Widget::isEffectivelyVisible() const
{
    if (! m_visible) {
        return false;
    }

    const snf::Node* current = parent();
    while (current) {
        const auto* widgetParent = dynamic_cast<const Widget*>(current);
        if (widgetParent && ! widgetParent->isVisible()) {
            return false;
        }
        current = current->parent();
    }

    return true;
}

Size Widget::sizeHint() const
{
    return {};
}

Size Widget::minimumSizeHint() const { return {}; }

void Widget::setSizePolicy(SizePolicy horizontal, SizePolicy vertical)
{
    m_horizontalPolicy = horizontal;
    m_verticalPolicy = vertical;
    m_ownSizePolicy = true;
}

void Widget::setDefaultSizePolicy(SizePolicy horizontal, SizePolicy vertical)
{
    if (m_ownSizePolicy) {
        return;
    }
    m_horizontalPolicy = horizontal;
    m_verticalPolicy = vertical;
}

SizePolicy Widget::horizontalPolicy() const { return m_horizontalPolicy; }

SizePolicy Widget::verticalPolicy() const { return m_verticalPolicy; }

void Widget::setMinimumSize(Size size)
{
    m_minimumSize = Size{std::max(0.0f, size.width), std::max(0.0f, size.height)};
}

void Widget::setMaximumSize(Size size)
{
    m_maximumSize = Size{std::max(0.0f, size.width), std::max(0.0f, size.height)};
}

void Widget::setFixedSize(Size size)
{
    setMinimumSize(size);
    setMaximumSize(size);
}

Size Widget::minimumSize() const
{
    const Size hint = minimumSizeHint();
    return Size{m_minimumSize.width > 0.0f ? m_minimumSize.width : hint.width,
                m_minimumSize.height > 0.0f ? m_minimumSize.height : hint.height};
}

Size Widget::maximumSize() const { return m_maximumSize; }

bool Widget::containsWidget(const Widget* /*widget*/) const
{
    return false;
}

void Widget::renderWidget()
{
    if (! isEffectivelyVisible()) {
        return;
    }

    const bool disabled = ! isEffectivelyEnabled();
    if (disabled) {
        ImGui::BeginDisabled();
    }

    {
        const detail::LayoutRecordScope record(this, -1.0f);
        renderImGui();
    }

    if (disabled) {
        ImGui::EndDisabled();
    }
}

void Widget::renderWidgetConstrained(float width, float height)
{
    if (! isEffectivelyVisible()) {
        return;
    }

    const bool disabled = ! isEffectivelyEnabled();
    if (disabled) {
        ImGui::BeginDisabled();
    }

    {
        const detail::LayoutRecordScope record(this, width);
        renderImGuiConstrained(width, height);
    }

    if (disabled) {
        ImGui::EndDisabled();
    }
}

void Widget::renderImGuiConstrained(float width, float height)
{
    (void)height;

    const bool hasWidth = width > 0.0f;
    if (hasWidth) {
        ImGui::PushItemWidth(width);
    }

    renderImGui();

    if (hasWidth) {
        ImGui::PopItemWidth();
    }
}

void Widget::renderChildren()
{
    for (std::size_t i = 0; i < childrenCount(); ++i) {
        if (auto* child = dynamic_cast<Widget*>(getChild(i))) {
            child->renderWidget();
        }
    }
}

}  // namespace widgets
}  // namespace snf
