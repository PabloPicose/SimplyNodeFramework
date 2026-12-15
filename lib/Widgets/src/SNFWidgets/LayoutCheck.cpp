#include "SNFWidgets/LayoutCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <typeinfo>

#include "../private/LayoutRecorder.h"
#include "SNFWidgets/Layout.h"
#include "SNFWidgets/ScrollArea.h"
#include "SNFWidgets/Window.h"

#if defined(__GNUC__)
#include <cxxabi.h>
#endif

namespace snf {
namespace widgets {

namespace detail {

LayoutRecorder*& activeLayoutRecorder()
{
    static thread_local LayoutRecorder* recorder = nullptr;
    return recorder;
}

namespace {

// The lowest point of @p window that the user can ever see.
float visibleBottomOf(const ImGuiWindow* window)
{
    float bottom = FLT_MAX;
    for (; window; window = window->ParentWindow) {
        const bool scrolls = (window->Flags & ImGuiWindowFlags_NoScrollbar) == 0 ||
                             (window->Flags & ImGuiWindowFlags_NoScrollWithMouse) == 0;
        if (scrolls) {
            break;
        }
        bottom = std::min(bottom, window->InnerRect.Max.y);
        if ((window->Flags & ImGuiWindowFlags_ChildWindow) == 0) {
            break;
        }
    }
    return bottom;
}

}  // namespace

LayoutRecordScope::LayoutRecordScope(const Widget* widget, float width) : m_recorder(activeLayoutRecorder())
{
    if (! m_recorder) {
        return;
    }

    m_window = ImGui::GetCurrentWindow();
    m_firstVertex = m_window->DrawList->VtxBuffer.Size;
    m_lastId = GImGui->LastItemData.ID;
    m_lastRect = GImGui->LastItemData.Rect;

    LayoutRecord record;
    record.widget = widget;
    record.parent = m_recorder->current;
    record.slotRight = width > 0.0f ? m_window->DC.CursorPos.x + width : m_window->WorkRect.Max.x;

    record.visibleBottom = visibleBottomOf(m_window);

    m_index = static_cast<int>(m_recorder->records.size());
    m_recorder->records.push_back(record);
    m_recorder->current = m_index;
}

LayoutRecordScope::~LayoutRecordScope()
{
    if (! m_recorder) {
        return;
    }

    LayoutRecord& record = m_recorder->records[static_cast<std::size_t>(m_index)];
    if (ImGui::GetCurrentWindow() == m_window) {
        const ImDrawList* drawList = m_window->DrawList;
        for (int i = m_firstVertex; i < drawList->VtxBuffer.Size; ++i) {
            record.drawn.Add(drawList->VtxBuffer[i].pos);
        }

        const ImGuiLastItemData& item = GImGui->LastItemData;
        if (item.ID != m_lastId || item.Rect.Min.x != m_lastRect.Min.x || item.Rect.Min.y != m_lastRect.Min.y ||
            item.Rect.Max.x != m_lastRect.Max.x || item.Rect.Max.y != m_lastRect.Max.y) {
            record.drawn.Add(item.Rect);
        }
    }

    m_recorder->current = record.parent;
}

}  // namespace detail

namespace {

// Anti-aliasing draws up to one pixel outside a shape.
constexpr float k_tolerance = 1.5f;

std::string typeName(const Widget& widget)
{
    std::string name = typeid(widget).name();
#if defined(__GNUC__)
    int status = 0;
    char* demangled = abi::__cxa_demangle(name.c_str(), nullptr, nullptr, &status);
    if (status == 0 && demangled) {
        name = demangled;
    }
    std::free(demangled);
#endif
    const std::string prefix = "snf::widgets::";
    for (std::size_t at = name.find(prefix); at != std::string::npos; at = name.find(prefix)) {
        name.erase(at, prefix.size());
    }
    return name;
}

std::string describe(const detail::LayoutRecord& record)
{
    std::string text = typeName(*record.widget);
    if (! record.widget->getName().empty()) {
        text += " '" + record.widget->getName() + "'";
    }
    char rect[96];
    std::snprintf(rect,
                  sizeof(rect),
                  " [x %.0f..%.0f, y %.0f..%.0f]",
                  record.drawn.Min.x,
                  record.drawn.Max.x,
                  record.drawn.Min.y,
                  record.drawn.Max.y);
    return text + rect;
}

std::string pixels(float value) { return std::to_string(std::lround(value)) + " px"; }

bool scrollsHorizontally(const Widget& widget)
{
    const auto* area = dynamic_cast<const ScrollArea*>(&widget);
    return area && area->horizontalScrollBarPolicy() != ScrollArea::ScrollBarPolicy::AlwaysOff;
}

std::vector<LayoutIssue> findIssues(const std::vector<detail::LayoutRecord>& records, Size window, ImVec2 itemSpacing)
{
    std::vector<LayoutIssue> issues;

    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& record = records[i];
        if (dynamic_cast<const Window*>(record.widget)) {
            continue;
        }

        const Size hint = record.widget->sizeHint();
        const bool empty = record.drawn.IsInverted() || record.drawn.GetWidth() < 1.0f;
        if (empty) {
            if (hint.width > 0.0f && hint.height > 0.0f) {
                issues.push_back({LayoutIssue::Kind::Invisible, typeName(*record.widget) + " takes no space"});
            }
            continue;
        }

        if (record.drawn.Min.x >= window.width) {
            issues.push_back({LayoutIssue::Kind::Invisible, describe(record) + " is outside the window"});
        }

        float slotRight = record.slotRight;
        for (int p = record.parent; p >= 0; p = records[static_cast<std::size_t>(p)].parent) {
            const auto& ancestor = records[static_cast<std::size_t>(p)];
            // What is wider than a scroll area can be scrolled to.
            if (scrollsHorizontally(*ancestor.widget)) {
                break;
            }
            slotRight = std::min(slotRight, ancestor.slotRight);
        }
        if (record.drawn.Max.x > slotRight + k_tolerance) {
            issues.push_back({LayoutIssue::Kind::Overflow,
                              describe(record) + " exceeds its space by " + pixels(record.drawn.Max.x - slotRight)});
        }

        // A widget is never given more than its maximum size: the explicit one,
        // or the hint of a widget whose policy cannot grow (qSmartMaxSize).
        const float maximumWidth = Layout::axisItem(record.widget, false, 0).maximum;
        const float maximumHeight = Layout::axisItem(record.widget, true, 0).maximum;
        if (record.drawn.GetWidth() > maximumWidth + k_tolerance) {
            issues.push_back({LayoutIssue::Kind::TooLarge,
                              describe(record) + " is " + pixels(record.drawn.GetWidth()) +
                                  " wide, more than its maximum of " + pixels(maximumWidth)});
        }
        if (record.drawn.GetHeight() > maximumHeight + k_tolerance) {
            issues.push_back({LayoutIssue::Kind::TooLarge,
                              describe(record) + " is " + pixels(record.drawn.GetHeight()) +
                                  " tall, more than its maximum of " + pixels(maximumHeight)});
        }

        if (record.drawn.Max.y > record.visibleBottom + k_tolerance) {
            issues.push_back(
                {LayoutIssue::Kind::Clipped,
                 describe(record) + " is cut at the bottom by " + pixels(record.drawn.Max.y - record.visibleBottom)});
        }

        // Compare with the next siblings.
        const Layout* parent =
            record.parent < 0 ? nullptr
                              : dynamic_cast<const Layout*>(records[static_cast<std::size_t>(record.parent)].widget);
        bool isNext = true;
        for (std::size_t j = i + 1; j < records.size(); ++j) {
            const auto& other = records[j];
            if (other.parent != record.parent || other.drawn.IsInverted()) {
                continue;
            }

            const float overlapX =
                std::min(record.drawn.Max.x, other.drawn.Max.x) - std::max(record.drawn.Min.x, other.drawn.Min.x);
            const float overlapY =
                std::min(record.drawn.Max.y, other.drawn.Max.y) - std::max(record.drawn.Min.y, other.drawn.Min.y);
            if (overlapX > k_tolerance && overlapY > k_tolerance) {
                issues.push_back({LayoutIssue::Kind::Overlap, describe(record) + " overlaps " + describe(other)});
            } else if (isNext && parent) {
                const bool vertical = dynamic_cast<const VBoxLayout*>(parent) != nullptr;
                const bool horizontal = dynamic_cast<const HBoxLayout*>(parent) != nullptr;
                const float spacing =
                    parent->spacing() >= 0.0f ? parent->spacing() : (vertical ? itemSpacing.y : itemSpacing.x);
                const float gap =
                    vertical ? other.drawn.Min.y - record.drawn.Max.y : other.drawn.Min.x - record.drawn.Max.x;
                if ((vertical || horizontal) && gap < spacing - k_tolerance) {
                    issues.push_back({LayoutIssue::Kind::Spacing,
                                      describe(record) + " and " + describe(other) + " are " +
                                          pixels(std::max(0.0f, gap)) + " apart, expected " + pixels(spacing)});
                }
            }
            isNext = false;
        }
    }

    return issues;
}

}  // namespace

std::vector<LayoutIssue> checkLayout(Widget& screen, Size window)
{
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(window.width, window.height);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    unsigned char* fontPixels = nullptr;
    int fontWidth = 0;
    int fontHeight = 0;
    io.Fonts->GetTexDataAsRGBA32(&fontPixels, &fontWidth, &fontHeight);

    detail::LayoutRecorder recorder;
    detail::LayoutRecorder* previousRecorder = detail::activeLayoutRecorder();
    const ImVec2 itemSpacing = ImGui::GetStyle().ItemSpacing;

    // Dear ImGui needs a few frames to settle sizes; only the last one is measured.
    constexpr int k_frames = 4;
    for (int frame = 0; frame < k_frames; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("layout_check", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        detail::activeLayoutRecorder() = frame == k_frames - 1 ? &recorder : nullptr;
        screen.renderWidget();
        detail::activeLayoutRecorder() = nullptr;
        ImGui::End();
        ImGui::Render();
    }

    // sizeHint() measures text, so the issues are built while the context exists.
    ImGui::NewFrame();
    std::vector<LayoutIssue> issues = findIssues(recorder.records, window, itemSpacing);
    ImGui::EndFrame();

    detail::activeLayoutRecorder() = previousRecorder;
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
    return issues;
}

}  // namespace widgets
}  // namespace snf
