#pragma once

/**
 * @file Widget.h
 * @brief Abstract base class for all SNFWidgets UI elements.
 * @ingroup SNFWidgets
 */

#include <SNFCore/Node.h>

#include <cfloat>
#include <vector>

namespace snf {
namespace widgets {

struct LayoutIssue;

/** @brief Value of a maximum size on an axis that has no limit. */
inline constexpr float kNoSizeLimit = FLT_MAX;

/**
 * @brief How a widget may grow or shrink along one axis, as in `QSizePolicy`.
 *
 * Each value is a combination of four flags, read with `canGrow()`,
 * `canShrink()`, `wantsExpand()` and `ignoresHint()`.
 */
enum class SizePolicy {
    Fixed,             ///< `sizeHint()` is the only valid size.
    Minimum,           ///< `sizeHint()` is the minimum; the widget may grow.
    Maximum,           ///< `sizeHint()` is the maximum; the widget may shrink.
    Preferred,         ///< `sizeHint()` is best; the widget may grow or shrink.
    Expanding,         ///< Like `Preferred`, and wants the free space.
    MinimumExpanding,  ///< Like `Minimum`, and wants the free space.
    Ignored            ///< `sizeHint()` is ignored; takes all it can get.
};

/** @brief Returns whether a widget with this policy may grow past its hint. */
constexpr bool canGrow(SizePolicy policy)
{
    return policy == SizePolicy::Minimum || policy == SizePolicy::Preferred || policy == SizePolicy::Expanding ||
           policy == SizePolicy::MinimumExpanding || policy == SizePolicy::Ignored;
}

/** @brief Returns whether a widget with this policy may shrink below its hint. */
constexpr bool canShrink(SizePolicy policy)
{
    return policy == SizePolicy::Maximum || policy == SizePolicy::Preferred || policy == SizePolicy::Expanding ||
           policy == SizePolicy::Ignored;
}

/** @brief Returns whether a widget with this policy wants the free space. */
constexpr bool wantsExpand(SizePolicy policy)
{
    return policy == SizePolicy::Expanding || policy == SizePolicy::MinimumExpanding;
}

/** @brief Returns whether a widget with this policy ignores its size hint. */
constexpr bool ignoresHint(SizePolicy policy) { return policy == SizePolicy::Ignored; }

struct Size
{
    float width = 0.0f;
    float height = 0.0f;
};

/**
 * @class Widget
 * @ingroup SNFWidgets
 * @brief Abstract base for every UI element managed by SNFWidgets.
 *
 * Widgets form a tree through the SNFCore Node parent-child relationship.
 * Attach a widget to an `ApplicationNode` (or another `Widget`) by passing
 * it as the `parent` argument:
 *
 * @code
 * snf::widgets::Window     win("My Window", &webApp);
 * snf::widgets::PushButton btn("OK",         &win);
 * @endcode
 *
 * The framework calls `renderImGui()` on every top-level widget each frame.
 * Container widgets (e.g. `Window`) forward the call recursively to their
 * Widget children.
 *
 * @note Application code never calls `renderImGui()` directly; it is an
 *       internal framework method.  Dear ImGui headers are NOT part of the
 *       public SNFWidgets API.
 */
class Widget : public snf::Node
{
public:
    explicit Widget(snf::Node* parent = nullptr);

    /** @brief Per-iteration SNFCore update hook (no-op for widgets). */
    void update() override {}

    /**
     * @brief Enables or disables user interaction with this widget.
     *
     * A disabled widget is still rendered, but user input is ignored and the
     * framework applies the platform's disabled visual treatment. Programmatic
     * setters keep working; this only affects interaction through the UI.
     *
     * Child widgets inherit the disabled state of their widget ancestors when
     * rendered through SNFWidgets containers/layouts.
     */
    void setEnabled(bool enabled);

    /** @brief Convenience inverse of `setEnabled()`. */
    void setDisabled(bool disabled);

    /** @brief Returns this widget's local enabled state. */
    bool isEnabled() const;

    /**
     * @brief Returns whether this widget and all widget ancestors are enabled.
     */
    bool isEffectivelyEnabled() const;

    /**
     * @brief Shows or hides this widget.
     *
     * A hidden widget is not rendered at all; it takes no space in the frame.
     * Container and layout widgets hidden via this method will also suppress
     * rendering of all their descendants.
     */
    void setVisible(bool visible);

    /** @brief Convenience inverse of `setVisible()`. */
    void setHidden(bool hidden);

    /** @brief Returns this widget's local visibility state. */
    bool isVisible() const;

    /**
     * @brief Returns whether this widget and all widget ancestors are visible.
     */
    bool isEffectivelyVisible() const;

    /**
     * @brief Returns the preferred size used by layout containers.
     *
     * Widgets that cannot know their natural size without rendering may return
     * zero for either dimension. Layouts treat that as an unconstrained axis.
     */
    virtual Size sizeHint() const;

    /**
     * @brief Returns the smallest size at which the widget is still usable.
     *
     * Layouts never give a widget less than this and a Window cannot be
     * resized below the minimum of its layout, as in Qt. Unlike sizeHint(),
     * which is the preferred size, this is what is left once the widget has
     * shrunk as far as it can, for example a table down to a few rows.
     * Zero in either dimension means no minimum on that axis.
     */
    virtual Size minimumSizeHint() const;

    /** @brief Sets how the widget may grow or shrink on each axis. */
    void setSizePolicy(SizePolicy horizontal, SizePolicy vertical);

    /** @brief Returns the horizontal size policy. Preferred by default. */
    SizePolicy horizontalPolicy() const;

    /** @brief Returns the vertical size policy. Preferred by default. */
    SizePolicy verticalPolicy() const;

    /**
     * @brief Sets an explicit minimum size.
     *
     * A zero on an axis means no explicit minimum there, so minimumSizeHint()
     * is used. Negative values are clamped to zero.
     */
    void setMinimumSize(Size size);

    /**
     * @brief Sets an explicit maximum size.
     *
     * `kNoSizeLimit` on an axis means no maximum there. Negative values are
     * clamped to zero.
     */
    void setMaximumSize(Size size);

    /** @brief Sets the minimum and the maximum size to @p size. */
    void setFixedSize(Size size);

    /**
     * @brief Returns the minimum size layouts use for this widget.
     *
     * On each axis it is the explicit minimum when one is set, and
     * minimumSizeHint() otherwise.
     */
    Size minimumSize() const;

    /** @brief Returns the maximum size, `kNoSizeLimit` on an axis without one. */
    Size maximumSize() const;

    /**
     * @brief Returns whether this widget logically contains @p widget.
     *
     * Container widgets (Layout, Splitter) override this to report whether
     * a given widget is managed by their rendering tree. Used by Window to
     * avoid rendering a widget twice when it is already rendered through a
     * layout or splitter.
     */
    virtual bool containsWidget(const Widget* widget) const;

protected:
    /**
     * @brief Sets the policy a widget class starts with.
     *
     * Unlike setSizePolicy(), it does nothing once the user has set a policy,
     * so a widget can change its default, for example when its orientation
     * changes, without undoing what the user chose.
     */
    void setDefaultSizePolicy(SizePolicy horizontal, SizePolicy vertical);

    /**
     * @brief Called by the framework inside an active Dear ImGui frame.
     *
     * Subclasses implement the ImGui draw calls for their visual appearance.
     * Container subclasses should also call `renderChildren()` to forward
     * rendering to their Widget children.
     */
    virtual void renderImGui() = 0;

    /**
     * @brief Renders the widget with optional layout constraints.
     *
     * Layout containers call this instead of `renderImGui()` when they want
     * the next ImGui item to consume a specific width or height.  The default
     * implementation applies an ImGui item width when @p width is positive and
     * then delegates to `renderImGui()`. Widgets that support an explicit
     * height (for example buttons) may override it.
     */
    virtual void renderImGuiConstrained(float width, float height);

    /**
     * @brief Iterates direct children and calls `renderImGui()` on each
     *        `Widget` child.
     *
     * Container widgets (e.g. `Window`) call this from within their own
     * `renderImGui()` to render their contents.
     */
    void renderChildren();

    /** @brief Framework entry point that applies common widget state. */
    void renderWidget();

    /** @brief Framework entry point with layout constraints and common state. */
    void renderWidgetConstrained(float width, float height);

private:
    friend class ApplicationNode;
    friend class Layout;
    friend class ScrollArea;
    friend class Splitter;
    friend class StackedWidget;
    friend class Tabs;
    friend class Window;
    friend std::vector<LayoutIssue> checkLayout(Widget& screen, Size window);

    bool m_enabled = true;
    bool m_visible = true;
    SizePolicy m_horizontalPolicy = SizePolicy::Preferred;
    SizePolicy m_verticalPolicy = SizePolicy::Preferred;
    bool m_ownSizePolicy = false;
    Size m_minimumSize{};
    Size m_maximumSize{kNoSizeLimit, kNoSizeLimit};
};

}  // namespace widgets
}  // namespace snf
