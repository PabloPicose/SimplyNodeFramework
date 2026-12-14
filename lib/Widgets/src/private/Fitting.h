#pragma once

// Keeps widgets and their side labels inside the width they are given. Not installed.

#include <algorithm>
#include <cfloat>
#include <string>

#include "imgui.h"

namespace snf {
namespace widgets {
namespace detail {

/** The width given by a layout, or what is left of the content region. */
inline float slotWidth(float requested)
{
    return std::max(1.0f, requested > 0.0f ? requested : ImGui::GetContentRegionAvail().x);
}

/** Draws @p text as an item of @p width, cutting what does not fit. */
inline void clippedText(const std::string& text, float width, float offsetY)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, ImGui::CalcTextSize(text.c_str()).y + offsetY * 2.0f);
    const ImVec4 clip(pos.x, pos.y, pos.x + width, pos.y + size.y);
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),
                                        ImGui::GetFontSize(),
                                        ImVec2(pos.x, pos.y + offsetY),
                                        ImGui::GetColorU32(ImGuiCol_Text),
                                        text.c_str(),
                                        nullptr,
                                        0.0f,
                                        &clip);
    ImGui::Dummy(size);
}

/**
 * A framed control with its label on the right (slider, combo box).
 *
 * @p width is the whole space for both, or <= 0 to use @p naturalFrame.
 * When the label does not fit it is cut; the control keeps a usable size.
 * @p draw receives the label to pass to Dear ImGui.
 */
template <typename Draw>
void labelledControl(const std::string& label, float width, float naturalFrame, Draw draw)
{
    const std::string text = label.substr(0, label.find("##"));
    const float available = slotWidth(width);
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float textWidth = text.empty() ? 0.0f : ImGui::CalcTextSize(text.c_str()).x;
    const float labelSpace = text.empty() ? 0.0f : textWidth + spacing;
    // A control that is naturally narrow is not widened.
    const float minimumFrame = std::min({available, naturalFrame, ImGui::GetFrameHeight() * 3.0f});
    const float wanted = width > 0.0f ? width - labelSpace : std::min(naturalFrame, available - labelSpace);

    if (wanted >= minimumFrame) {
        ImGui::SetNextItemWidth(wanted);
        draw(label.c_str());
        return;
    }

    const float frame = std::max(minimumFrame, std::min(naturalFrame, available - labelSpace));
    ImGui::SetNextItemWidth(frame);
    const std::string hidden = "##" + label;
    draw(hidden.c_str());

    const float textSpace = available - frame - spacing;
    if (! text.empty() && textSpace >= 1.0f) {
        ImGui::SameLine(0.0f, spacing);
        clippedText(text, std::min(textWidth, textSpace), ImGui::GetStyle().FramePadding.y);
    }
}

/**
 * A square control with its label on the right (check box, radio button).
 * @p draw receives the label to pass to Dear ImGui.
 */
template <typename Draw>
void toggleControl(const std::string& text, float width, Draw draw)
{
    const float available = slotWidth(width);
    const float box = ImGui::GetFrameHeight();
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float textWidth = ImGui::CalcTextSize(text.c_str()).x;

    if (text.empty() || box + spacing + textWidth <= available + 0.5f) {
        draw(text.c_str());
        return;
    }

    const std::string hidden = "##" + text;
    draw(hidden.c_str());
    const float textSpace = available - box - spacing;
    if (textSpace >= 1.0f) {
        ImGui::SameLine(0.0f, spacing);
        clippedText(text, textSpace, ImGui::GetStyle().FramePadding.y);
    }
}

}  // namespace detail
}  // namespace widgets
}  // namespace snf
