#pragma once

// Records the rectangle each widget draws, for checkLayout(). Not installed.

#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

namespace snf {
namespace widgets {

class Widget;

namespace detail {

struct LayoutRecord {
    const Widget* widget = nullptr;
    int parent = -1;
    ImRect drawn = ImRect(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    float slotRight = 0.0f;  ///< Right edge of the space given to the widget.
    float visibleBottom = FLT_MAX;  ///< Below this, the widget is cut and cannot be scrolled to.
};

struct LayoutRecorder {
    std::vector<LayoutRecord> records;
    int current = -1;
};

/** Recorder of the running checkLayout() call, or null. */
LayoutRecorder*& activeLayoutRecorder();

/** Measures one widget while it renders. Does nothing without a recorder. */
class LayoutRecordScope
{
public:
    LayoutRecordScope(const Widget* widget, float width);
    ~LayoutRecordScope();

    LayoutRecordScope(const LayoutRecordScope&) = delete;
    LayoutRecordScope& operator=(const LayoutRecordScope&) = delete;

private:
    LayoutRecorder* m_recorder = nullptr;
    int m_index = -1;
    ImGuiWindow* m_window = nullptr;
    int m_firstVertex = 0;
    ImGuiID m_lastId = 0;
    ImRect m_lastRect;
};

}  // namespace detail
}  // namespace widgets
}  // namespace snf
