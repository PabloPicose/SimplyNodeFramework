# Layout gaps

Places where a widget or container does not yet behave like Qt Widgets. Each one
was found by a test. A gap stays open until its test is enabled and passes.
Close a gap in this order: enable the `DISABLED_` test, see it fail, fix the
code, see it pass, tick the box and write the commit hash.

The tests are in `lib/Widgets/test/LayoutCheckTests.cpp`. Run the disabled ones
with `--gtest_also_run_disabled_tests --gtest_filter='*DISABLED_*'`.

## Open gaps

- [ ] **1. `HBoxLayout` shrinks every widget in proportion.** At its minimum
  width, a `CheckBox` or `RadioButton` next to a `TableView` is squeezed below
  its own minimum (4 pairs). Qt shrinks a widget only down to its minimum.
  Test: `DISABLED_everyPairFitsAtItsMinimumSize`.
- [ ] **2. A resizable `ScrollArea` takes `ItemSpacing` off the content height**
  even when the content is already at its minimum. A `TextEdit` or `TableView`
  is cut by 2 to 4 px at the bottom. Test:
  `DISABLED_nestedContainersFitAtTheirMinimumSize`.
- [ ] **3. A `FormLayout` inside `Tabs` renders its rows at their preferred
  height** instead of the height it was given. A `TextEdit` or `TableView` is
  cut by up to 321 px. Tests: `DISABLED_nestedContainersFitAtTheirMinimumSize`
  and `DISABLED_stackedWidgetNestedInContainersFitsAtItsMinimumSize`.
- [ ] **4. A `Splitter` at exactly its minimum size cuts its panes by 3 px at
  the bottom.** All 338 pairs fail, in both orientations. They pass from about
  20 px wider than the minimum, so a narrow pane is the trigger. At the minimum
  the content is 4 px wide, less than its text. The cause is not found yet.
  Test: `DISABLED_everyPairFitsAtItsMinimumSizeInASplitter`.

## Closed gaps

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
- Every pair in a `VBoxLayout` and in a `FormLayout` at its minimum size.
- Per-widget minimum sizes, one test each, in `MinimumSizeTests.cpp`.
- Nested tabs for every tab combination, in `QtParityTests.cpp`.
