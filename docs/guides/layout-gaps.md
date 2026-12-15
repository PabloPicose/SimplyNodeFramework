# Layout gaps

Places where a widget or container does not yet behave like Qt Widgets. Each one
was found by a test. A gap stays open until its test is enabled and passes.
Close a gap in this order: write the test, see it fail, fix the code, see it
pass, tick the box and write the commit hash. Keep a test that still fails as
`DISABLED_` with the cause above it, so CI stays green.

The tests are in `lib/Widgets/test/LayoutCheckTests.cpp`. Run disabled ones with
`--gtest_also_run_disabled_tests --gtest_filter='*DISABLED_*'`.

## Open gaps

None known. Add a gap here, with a checkbox and the test that reproduces it,
when a test or a screen shows one.

## Closed gaps

- [x] **Not a gap: the 338 `Splitter` failures.** The probe gave `checkLayout()`
  exactly the minimum size, but its window keeps 8 px of padding free on each
  side, so a `Splitter` filling the space saw 16 px less and its panes were
  narrower than their content. The probe now adds the padding, as a real
  `Window` does (gap 4).
- [x] `HBoxLayout` shrank every widget in proportion, so a `CheckBox` or
  `RadioButton` next to a `TableView` went below its own minimum. Widgets now
  shrink only to their minimum width (gap 1).
- [x] A `FormLayout` rendered its rows at their preferred height instead of the
  height it was given, so a `TextEdit` or `TableView` in `Tabs` was cut by up to
  321 px. Rows now shrink toward their minimum (gap 3).
- [x] A resizable `ScrollArea` took `ItemSpacing` off a content already at its
  minimum, so a `TextEdit` or `TableView` was cut by 2 to 4 px (gap 2).
- [x] A stretched widget gets less than its minimum when stretch is uneven
  (`f7b5c7b`).
- [x] A resizable `ScrollArea` used the preferred size, not the minimum
  (`fe91e7c`).
- [x] A `TableView` narrower than its columns cut them off with no scrollbar
  (`a6c7552`).
- [x] A `Window` could be dragged down to nothing (`cfbde5c`, `3a3164e`).

## Covered, no known gap

- Each widget alone in a `VBoxLayout`, `HBoxLayout` and `FormLayout` at its
  minimum size.
- Every pair in a `VBoxLayout`, an `HBoxLayout`, a `FormLayout` and a
  horizontal and vertical `Splitter` at its minimum size.
- A `Splitter` holding `Tabs`, a `FormLayout` and a `ScrollArea`, and a
  `StackedWidget` nested the same way, for every tab combination.
- Per-widget minimum sizes, one test each, in `MinimumSizeTests.cpp`.
- Nested tabs for every tab combination, in `QtParityTests.cpp`.
