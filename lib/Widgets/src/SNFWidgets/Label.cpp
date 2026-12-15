#include "SNFWidgets/Label.h"

#include <algorithm>

#include "../private/Fitting.h"
#include "imgui.h"

namespace snf {
namespace widgets {

Label::Label(const std::string& text, snf::Node* parent)
    : Widget(parent), m_text(text)
{
    setDefaultSizePolicy(SizePolicy::Preferred, SizePolicy::Fixed);
}

void Label::setText(const std::string& text)
{
    m_text = text;
}

std::string Label::text() const
{
    return m_text;
}

Size Label::sizeHint() const
{
    if (ImGui::GetCurrentContext() == nullptr) {
        return {};
    }

    const ImVec2 textSize = ImGui::CalcTextSize(m_text.c_str(), nullptr, false);
    // A single line takes a frame; a text with line breaks takes all its lines.
    return Size{textSize.x, std::max(ImGui::GetFrameHeight(), textSize.y)};
}

Size Label::minimumSizeHint() const { return sizeHint(); }

void Label::renderImGui() { render(-1.0f); }

void Label::renderImGuiConstrained(float width, float height)
{
    (void) height;
    render(width);
}

void Label::render(float width)
{
    const float available = detail::slotWidth(width);
    if (ImGui::CalcTextSize(m_text.c_str()).x > available + 0.5f) {
        detail::clippedText(m_text, available, ImGui::GetStyle().FramePadding.y);
        return;
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(m_text.c_str());
}

}  // namespace widgets
}  // namespace snf
