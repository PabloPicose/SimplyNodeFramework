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
| `TooLarge` | A widget is drawn larger than its maximum: the explicit one, or its hint when its policy cannot grow. |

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

## Minimum sizes

Every widget has a `minimumSizeHint()`: the size below which it is no longer
usable, such as a table cut down to its header and two rows. Layouts, `Tabs`,
`StackedWidget` and `Splitter` add up the minimums of their children, and a
`Window` cannot be resized below the minimum of its layout plus its own padding
and title bar, as in Qt. The tests in `MinimumSizeTests.cpp` and
`WindowTests.cpp` check three things:

- each widget reports a minimum, and the containers combine them correctly;
- `aScreenFitsAtItsMinimumSize` gives a screen exactly its minimum size and
  expects `checkLayout()` to find nothing;
- `windowCannotBeShrunkBelowItsLayoutMinimum` drags the resize grip of a real
  `Window` to the corner and expects it to stop at the layout minimum.

A widget that is added to the matrix should override `minimumSizeHint()` when
it can shrink below its `sizeHint()`.

## Size policies

`everyWidgetUnderEverySizePolicyFitsInABox` sets each of the seven policies on
each widget, one axis at a time, and checks the widget alone in a `VBoxLayout`
and in an `HBoxLayout`. It runs in a roomy window and in a window of exactly the
minimum of the box, plus the window padding. `Ignored` has a minimum of zero by
definition, so it only runs in the roomy window.

The shape of the distribution itself is tested without widgets in
`LayoutEngineTests.cpp`, and with real boxes in `LayoutPolicyTests.cpp`. The
rules that follow Qt are listed in `docs/guides/qt-parity.md`.

## Example screens

The screens of the examples in `examples/widgets` are checked too. Each example
keeps only a `main()` that creates the application and its window node. The
windows are built by `run<Name>Screen()` in `examples/widgets/screens`, which
builds them under a parent node and then calls a function in place of the event
loop, so every local and every signal the screen needs stays alive. The examples
pass the loop of the application. `ExampleScreenTests.cpp` passes a function
that runs `checkLayout()` on each window at the size it opens with, at 1600x1000,
at half its size and at 1x1 (where the window stops at its minimum), and expects
no issue. The library `SNFWidgetsExampleScreens` needs no GLFW, so the headless
build runs these tests.

To add an example, put its screen in `screens/`, declare it in
`ExampleScreens.h`, list it in `lib/Widgets/CMakeLists.txt` and in `screens()`
in `ExampleScreenTests.cpp`.

## Limits

- The checker runs in one ImGui context per call, so it cannot drag or click.
  Interaction goes through `ImGuiInteractionHarness`.
- It checks geometry, not looks: colours, fonts and alignment are not covered.
- A row given less than the sum of its minimums shrinks its widgets in
  proportion, keeping the spacing, as Qt does. A column keeps each item at its
  minimum and overflows the end. In a `Window` or a `Splitter` neither happens,
  because they never give a layout less than its minimum.
- The minimums are fixed multiples of the frame height for inputs, tables and
  sliders, not measured from the content.
