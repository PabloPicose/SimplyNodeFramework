# How each widget is checked inside layouts

Layout bugs (widgets drawn on top of each other, cut off, or wider than their
slot) do not need a window to find. `checkLayout()` renders a widget tree in an
ImGui context of its own, with no window, display or GPU, and reports every
rule that the result breaks. The tests run in a plain CLI and in the
`widgets-headless` CI job.

- Checker: `<SNFWidgets/LayoutCheck.h>`, `checkLayout(screen, {width, height})`.
- Tests: `lib/Widgets/test/LayoutCheckTests.cpp`.

## What `checkLayout()` reports

| Issue | Meaning |
|---|---|
| `Overlap` | Two sibling widgets are drawn on top of each other. |
| `Overflow` | A widget is drawn wider than the space it was given. |
| `Spacing` | Two widgets of a box layout are closer than its spacing. |
| `Invisible` | A visible widget takes no space or is outside the window. |
| `Clipped` | The bottom of a widget is cut by a container that does not scroll. |

The tolerance is 1.5 px. Content that a container can scroll to is not
reported as clipped. Only widgets that are drawn are checked: a closed tab, a
hidden widget or a table row scrolled out of view is not.

## The matrix

Each widget is built with a short and a long label and checked at widths of
800, 420 and 220 px. `factories()` in `LayoutCheckTests.cpp` is the list.

| Widget | `factories()` | In every VBox/HBox pair, Form row, nested layout and container |
|---|---|---|
| `Label` | yes | yes |
| `PushButton` | yes | yes |
| `CheckBox` | yes | yes |
| `RadioButton` | yes | yes |
| `ComboBox` | yes | yes |
| `LineEdit` | yes | yes |
| `SpinBox` | yes | yes |
| `Slider` | yes | yes |
| `ProgressBar` | yes | yes |
| `TextEdit` | yes | yes |
| `TableView` | yes | yes |
| `FileOpenButton` | yes | yes |
| `FileSaveButton` | yes | yes |

Where they are placed:

| Test | What it builds |
|---|---|
| `verticalPairs` | every widget above every widget in a `VBoxLayout` |
| `horizontalPairs` | every widget next to every widget in an `HBoxLayout`, with stretch 0 and 1 |
| `formRows` | every widget as a row of a `FormLayout` |
| `nestedLayouts` | `HBoxLayout` and `VBoxLayout` inside a `VBoxLayout`, with a button row |
| `containers` | a column of every widget inside `ScrollArea`, `Splitter`, `Tabs` and `StackedWidget` |

## Containers

| Container | Checked |
|---|---|
| `VBoxLayout`, `HBoxLayout`, `FormLayout` (`Layout.h`) | the matrix above |
| `ScrollArea` | a column of every widget |
| `Splitter` | a column of every widget in each pane; `collapsedSplitterPaneDoesNotOverlap` (a pane dragged to 0); `splitterWithMinimumsAtEveryRatio` (ratios 0 to 1 with minimum sizes) |
| `Tabs` | a column of every widget; `tabsWithTableViewInALayoutAtSeveralSizes` |
| `StackedWidget` | a column of every widget |

`SplitterTests.cpp` also drags the handle with simulated mouse input, which
`checkLayout()` cannot do.

## Resizing

`checkLayout()` renders in a fresh context, so a resize is modelled as one
check per window size. The resize tests use widths of 800, 420 and 220 px and
heights of 900, 500, 300 and 200 px:

- `tabsWithTableViewInALayoutAtSeveralSizes`: `Tabs` with a `TableView` page
  and a form page, in a `VBoxLayout`, with each tab selected.
- `tabsWithTableViewInASplitterAtSeveralSizes`: a `TableView` beside that
  `Tabs` in a `Splitter`, at ratios 0.2, 0.5 and 0.8.

## Not checked in layouts

| Header | Why |
|---|---|
| `ApplicationNode`, `WebApplicationNode` | own the window; not widgets |
| `Widget` | base class |
| `Window` | top-level, sizes itself; see `WindowTests.cpp` |
| `MessageBox` | modal popup, never placed in a layout |
| `ImGuiDemoWindow` | the Dear ImGui demo window |
| `DataWidgetMapper` | maps a model to widgets; not a widget |
| `LayoutCheck` | the checker itself |

## Keeping this list true

`WidgetLayoutCoverage.everyHeaderIsCheckedOrExcludedWithAReason` lists the
headers in `lib/Widgets/src/SNFWidgets` and fails if one is in none of three
groups: `factories()`, the containers set, or the excluded map with a reason.
A new widget therefore cannot be added without deciding how it is checked.

To add a widget:

1. Add it to `factories()` in `LayoutCheckTests.cpp`, with the name of its header.
2. Run `SNFWidgetsTests`. Every combination above runs on it.
3. Add a row to the matrix in this file.

## Limits

- The checker runs in one ImGui context per call, so it cannot drag or click.
  Interaction goes through `ImGuiInteractionHarness`.
- It checks geometry, not looks: colours, fonts and alignment are not covered.
- The layouts have no per-widget minimum size, so a very narrow pane squeezes
  an `HBoxLayout` row instead of stopping. The Splitter tests set minimum
  sizes for that reason.
