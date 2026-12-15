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
| The default size policy of each widget class | `SizePolicyFixture.*` in `SizePolicyTests.cpp`, read from the Qt constructors |
| The engine shares space like `qGeomCalc`: below the minimums, between minimums and hints, above the hints | `LayoutEngineTests.cpp`, 26 hand-worked cases |
| A `Fixed` widget never grows and is centred in the leftover space; `addStretch()` keeps it at the top | `aFixedWidgetNeverGrowsAndIsCentred`, `addStretchPushesFixedWidgetsToTheTop` |
| An `Expanding` widget takes the extra before a `Preferred` one, and a stretch factor beats the policy | `anExpandingWidgetTakesTheExtraBeforeAPreferredOne`, `stretchWinsOverThePolicy` |
| A maximum caps growth; a hidden widget takes no space and no spacing | `aMaximumCapsGrowthAndTheRestSpreadsOver`, `aHiddenWidgetTakesNoSpaceAndNoSpacing` |
| A spacer is an empty item: `[A, addSpacing(10), B]` leaves one spacing plus 10 | `horizontalLayoutSumsChildMinimumWidths` in `MinimumSizeTests.cpp` |
| A nested layout expands when one of its widgets does | `aNestedLayoutExpandsWhenItsChildExpands` |
| `QFormLayout` keeps the extra space under the last row when no row expands; an expanding row takes it | `formRowsThatDoNotExpandKeepTheirHintAndLeaveTheExtraAtTheBottom`, `anExpandingFormRowTakesTheExtra` |
| `setMaximumSize` stops the window from growing; the layout maximum does not reach it | `customMaximumSizeStopsTheResizeDrag`, `theLayoutMaximumDoesNotLimitTheWindow` in `WindowTests.cpp` |
| A resizable scroll area bounds its widget by the maximum (`qSmartMaxSize`) | `resizableContentNeverGetsMoreThanItsMaximum`, `aFixedPolicyContentKeepsItsHintInsideTheViewport` in `ScrollAreaTests.cpp` |
| Every widget under every size policy is fully shown in a box | `everyWidgetUnderEverySizePolicyFitsInABox` in `LayoutCheckTests.cpp` |

## Where SNF differs from Qt on purpose

Each one has a test that pins it, and the reason is in the plan
`docs/plans/widgets-size-policy.md`.

- `Label` is `Fixed` tall where `QLabel` is `Preferred`: its text is drawn at the
  top, so a taller label would only push rows apart.
- Below the sum of the minimums the spacing is kept, where `qGeomCalc` shrinks it
  first, because a child is drawn at its own minimum and would touch the next.
- Below the sum of the minimums a column keeps each item at its minimum and the
  content overflows the end, where Qt shrinks under it. A row does shrink,
  because widgets accept a narrower width; controls have a height of their own.

## What is not matched yet

The open gaps, with a checkbox each, are in `docs/guides/layout-gaps.md`. In short:

- The minimum of inputs, tables and sliders is a multiple of the frame height,
  not measured from the content.
- There is no per-item alignment, no contents margins, no `GridLayout` and no
  `heightForWidth`.
