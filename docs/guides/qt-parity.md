# Qt parity tests

SNFWidgets should behave like Qt Widgets. Each Qt rule that the widgets follow
is pinned by a test, so a later change cannot drift away from it. The tests are
in `lib/Widgets/test/QtParityTests.cpp` and run headless, with no window.

## The pattern

- The test suite is named for the area, such as `QtParityFixture` for the
  fixture and one `// Qt: ...` comment per test.
- The test name is the rule in plain words.
- The comment above the test names the Qt class that defines the rule.
- The body reads Given, When, Then.
- A rule that is not implemented yet is added as a failing test first, then
  fixed.
- To drag a window, use `WindowRig` from `WindowTestSupport.h`. It renders a
  `Window` frame by frame and drags its resize grip like a user.

## Rules that are pinned

| Qt rule | Where it is tested |
|---|---|
| A `QTabWidget` minimum size is the largest of all its pages, not only the visible one | `tabsMinimumSizeIsTheLargestOfAllPages` |
| Switching tabs does not change the minimum size | `switchingTabsDoesNotChangeTheMinimumSize` |
| Switching tabs never resizes the window | `switchingTabsNeverResizesTheWindow` |
| The window stops at the same minimum on every tab | `windowStopsAtTheSameMinimumOnEveryTab` |
| Nested tab widgets add both tab bars to the minimum | `nestedTabsMinimumIncludesBothTabBars` |
| A screen at its minimum size shows every widget, for every tab combination | `nestedTabsFitAtTheirMinimumForEveryTabCombination` |
| A layout minimum is the sum of its children's minimums | `verticalLayoutSumsChildMinimums`, `horizontalLayoutSumsChildMinimumWidths` in `MinimumSizeTests.cpp` |
| A stretched widget never gets less than its minimum, and the layout still fits at its minimum | `unevenStretchFitsAtTheMinimumSize`, `tabsPageWithUnevenStretchFitsAtTheMinimumSize` |
| A window cannot be dragged below the minimum of its layout | `windowCannotBeShrunkBelowItsLayoutMinimum` in `WindowTests.cpp` |
| A resizable scroll area gives its widget `max(viewport, minimum size)` | `resizableContentShrinksBelowItsPreferredSizeToFitTheViewport`, `resizableContentNeverGetsLessThanItsMinimum` in `ScrollAreaTests.cpp` |
| A table narrower than its columns scrolls sideways | `wideTableInTheAreaScrollsInsideItself` in `ScrollAreaTests.cpp` |

## What is not matched yet

The open gaps, with a checkbox each, are in `docs/guides/layout-gaps.md`. In short:

- The minimum of inputs, tables and sliders is a multiple of the frame height,
  not measured from the content.
- `HBoxLayout` still squeezes a widget below its minimum when it is given less
  space than the minimum. Windows and splitters never give it less.
- There is no per-widget size policy, maximum size or alignment.
