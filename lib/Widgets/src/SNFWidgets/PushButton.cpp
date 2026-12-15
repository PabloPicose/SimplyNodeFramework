#include "SNFWidgets/PushButton.h"

#include <algorithm>

#include "imgui.h"  // internal to SNFWidgets, not part of the public API

namespace snf {
namespace widgets {

PushButton::PushButton(const std::string& label, snf::Node* parent)
    : Widget(parent), m_label(label)
{
    setDefaultSizePolicy(SizePolicy::Minimum, SizePolicy::Fixed);
}

void PushButton::setLabel(const std::string& label)
{
    m_label = label;
}

std::string PushButton::label() const
{
    return m_label;
}

Size PushButton::sizeHint() const
{
    if (ImGui::GetCurrentContext() == nullptr) {
        return {};
    }

    const ImVec2 textSize = ImGui::CalcTextSize(m_label.c_str(), nullptr, true);
    const ImGuiStyle& style = ImGui::GetStyle();
    return Size{
        textSize.x + style.FramePadding.x * 2.0f,
        textSize.y + style.FramePadding.y * 2.0f};
}

Size PushButton::minimumSizeHint() const { return sizeHint(); }

void PushButton::renderImGui()
{
    if (ImGui::Button(m_label.c_str())) {
        clicked.emit();
    }
}

void PushButton::renderImGuiConstrained(float width, float height)
{
    // Without a given width, shrink only if the natural size does not fit.
    float buttonWidth = width > 0.0f ? width : 0.0f;
    if (buttonWidth <= 0.0f && sizeHint().width > ImGui::GetContentRegionAvail().x) {
        buttonWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    }
    const ImVec2 size(buttonWidth, height > 0.0f ? height : 0.0f);
    if (ImGui::Button(m_label.c_str(), size)) {
        clicked.emit();
    }
}

}  // namespace widgets
}  // namespace snf
