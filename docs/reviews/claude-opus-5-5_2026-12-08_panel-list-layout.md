# Review: Spots and Masks tab layout, shared `RowList`

- Reviewer: Claude Opus 5.5
- Date: 2026-12-08
- Branch: `spots`, uncommitted diff (`CMakeLists.txt`, `MasksPanel.{h,cpp}`, `SpotsPanel.{h,cpp}`,
  new `RowList.{h,cpp}`, `tests/test_MasksPanel.cpp`, `tests/test_SpotsPanel.cpp`)

## Verdict

The change does what was asked: both panels end with a stretch, Spots has the requested order,
Masks keeps its order, the list's preferred and maximum height is 10 rows and the minimum is 2 or
5 rows, and the local `SpotList` is gone in favour of `RowList`. `just format-check` passes. In
the `[app]` widget tests, the only failure is the known brush one. `[panel]` passed three runs
in a row.

Two small defects should be fixed (findings 1 and 2). The rest are test gaps and nits.

## Claims checked

| Claim | Result |
|---|---|
| `heightForWidth()` override is needed for shrink-before-scroll | **Confirmed.** A probe (Spots panel in a resizable `QScrollArea`, Fusion, offscreen) compared the override with a subclass that calls `QWidget::heightForWidth`. Without the override, the panel stays at its preferred 380 px, the list stays at 172 px and the tab scrolls (`vmax` 68 at 312 px, 136 at 244 px). With the override, the list shrinks to 104 px and then 36 px with no scroll bar. |
| Old `max(row, font + 4)` made 10 rows about 12 rows tall | Confirmed: offscreen Fusion row = font = 17 px. |
| Sliders and buttons keep a fixed height | Confirmed by the probe. No visible `SettingSlider` is below its size hint at the least height, or 40 px under it, in either panel. |
| Horizontal scroll bar at 260 px | It cannot happen in the app. `DevelopPanel::minimumDockWidth()` already includes `spotsPanel_->minimumSizeHint().width()` (342 px offscreen) plus a scroll bar, and `MainWindow` sets it as the tab widget's minimum width. Open question 2 needs no fix. |
| No docs describe this layout | Agreed. ADR 048's amendment lists the Spots tab's contents but not their order. |

## Findings

### 1. `heightForWidth()` returns a wrong height when the layout has no height-for-width (should fix)

`MasksPanel::heightForWidth` and `SpotsPanel::heightForWidth` always return
`layout()->totalMinimumHeightForWidth(width)`. When the layout has no height-for-width item,
`QBoxLayout::minimumHeightForWidth` returns -1, so the result is -1 plus the margins. This happens
in Masks with a mask selected, because `hint_` is then hidden and it is the only word-wrapped item.
The probe returned **25** for a panel whose real minimum is about 668 px. `QWidget` itself returns
-1 in this case.

Today this is harmless, because `QScrollArea` asks only when `layout()->hasHeightForWidth()`.
But any other caller that trusts the override, for example a test that calls
`panel.heightForWidth(...)` with a mask selected (as finding 3 suggests), gets a wrong number.

Fix: return the base result when the layout has no height-for-width, for example
`if (!layout()->hasHeightForWidth()) { return QGroupBox::heightForWidth(width); }`.

### 2. The empty list uses a different row height from a filled one, so the panel jumps (should fix or decide)

When the model is empty, `RowList::heightOfRows` uses `fontMetrics().height()`. Otherwise it uses
`sizeHintForRow(0)`. Under Fusion, the style the app forces in `Theme.cpp`, the two differ at
some font sizes. A probe measured the list's preferred height with no rows and with one row:

| Font, style | Text list (Spots), empty → one row | Checkable list (Masks), empty → one row |
|---|---|---|
| 6 pt, Fusion | 112 → 112 | 112 → **142** |
| 8, 9, 10, 12, 14 pt, Fusion | equal | equal |
| 11 pt, Fusion | 202 → **212** | 202 → **212** |
| 10 pt, Breeze (for reference, not used by the app) | 180 → **240** | 180 → **260** |

So at some font settings, adding the first spot or mask moves everything below the list down by
10 to 30 px, and removing the last one moves it back. That breaks "10 rows whatever the number
of items". The tests run at a font where row height equals font height, so they cannot see this.

Options:
- a. Measure a sample row when there are none: `style()->sizeFromContents(QStyle::CT_ItemViewItem, ...)`
  with a `QStyleOptionViewItem` from `initViewItemOption`, with display text and, for Masks, a
  check indicator, perhaps passed as a constructor flag.
- b. Keep the largest row height measured so far. The first item still causes one jump, after
  which the height stays put.
- c. Accept the jump and change the comment in `RowList`, and the report's "slightly", to say
  when it happens.

### 3. The Masks tests do not cover a selected mask (test gap)

`Hosted` in `test_MasksPanel.cpp` adds a mask but never selects it, so `controls_` stays hidden.
That is open question 3's case, where the list should shrink to 5 rows before the tab scrolls to
the sliders. It is also the case where `hint_` is hidden, the panel has no height-for-width, and the
override is bypassed (finding 1). The probe shows it works: the list reaches 87 px, which is 5
rows, and no slider is squeezed. But no test locks that in. Add a case with `f.select(0)` that
checks the list height at a short height and the slider heights against their size hints.
Compute the threshold from `minimumSizeHint()` or `totalMinimumSize()`, not from
`heightForWidth()`.

### 4. Nits

- `RowList` relies on its owners to call `list_->updateGeometry()` in `showState`, and both panels
  carry the comment "The row height is known only once there is a row". If the list connected
  `rowsInserted`, `rowsRemoved` and `modelReset` to `updateGeometry()` itself, the panels would
  not need to know about its sizing. Optional. With option 2a the call is not needed at all.
- The `RowList` constructor brief has no `@param` for `minimumRows` and `parent`, unlike the
  panel constructors next to it.
- `minimumRows` is not checked against the 10 preferred rows. A value above 10 would give a
  minimum above the maximum. A `std::min`, or an assertion, would do.
- The tests take the threshold from `panel.heightForWidth(...)`, the code under test. The
  hint-not-clipped and list-at-minimum checks make up for that, so this is acceptable.

## Open questions (from the implementer, with the reviewer's view)

1. An empty list reserving 10 rows: as specified. Finding 2 decides whether the reserved height
   matches a filled list.
2. Horizontal scroll bar: not reachable in the app (see Claims checked).
3. 5 rows in Masks with a mask selected: this is a product decision for the user. The mechanism
   works (finding 3).
