#include "SNFWidgets/Slider.h"

#include <algorithm>

#include "../private/Fitting.h"
#include "imgui.h"

namespace snf {
namespace widgets {

namespace {
void normalizeRange(int& minimum, int& maximum)
{
    if (minimum > maximum) {
        std::swap(minimum, maximum);
    }
}
}  // namespace

Slider::Slider(const std::string& label, int minimum, int maximum, snf::Node* parent)
    : Widget(parent), m_label(label), m_minimum(minimum), m_maximum(maximum)
{
    setDefaultSizePolicy(SizePolicy::Expanding, SizePolicy::Fixed);
    normalizeRange(m_minimum, m_maximum);
    m_value = m_minimum;
}

void Slider::setLabel(const std::string& label)
{
    m_label = label;
}

std::string Slider::label() const
{
    return m_label;
}

void Slider::setValue(int value)
{
    m_value = std::clamp(value, m_minimum, m_maximum);
}

int Slider::value() const
{
    return m_value;
}

void Slider::setRange(int minimum, int maximum)
{
    normalizeRange(minimum, maximum);
    m_minimum = minimum;
    m_maximum = maximum;
    m_value   = std::clamp(m_value, m_minimum, m_maximum);
}

int Slider::minimum() const
{
    return m_minimum;
}

int Slider::maximum() const
{
    return m_maximum;
}

Size Slider::sizeHint() const
{
    if (ImGui::GetCurrentContext() == nullptr) {
        return {};
    }

    return Size{0.0f, ImGui::GetFrameHeight()};
}

Size Slider::minimumSizeHint() const
{
    if (ImGui::GetCurrentContext() == nullptr) {
        return {};
    }
    return Size{ImGui::GetFrameHeight() * 3.0f, ImGui::GetFrameHeight()};
}

void Slider::renderImGui() { render(-1.0f); }

void Slider::renderImGuiConstrained(float width, float height)
{
    (void) height;
    render(width);
}

void Slider::render(float width)
{
    detail::labelledControl(m_label, width, ImGui::CalcItemWidth(), [this](const char* label) {
        const int prev = m_value;
        if (ImGui::SliderInt(label, &m_value, m_minimum, m_maximum)) {
            if (m_value != prev) {
                valueChanged.emit(m_value);
            }
        }
    });
}

}  // namespace widgets
}  // namespace snf
