# Scan a Book to PDF: typed numbers and Tilt

[Back to Scan a Book to PDF](book-scan.md)

How the wizard's number boxes take typing: the two Tilt boxes (`bookScanCoverTiltSpin` in the cover step, `bookScanSpreadTiltSpin` in the scanning step) and the Binding margin boxes ([book-scan-binding-margin.md](book-scan-binding-margin.md)). Tests: [book-scan-tests.md](book-scan-tests.md) (`tests/ui/book_scan_tilt_typing_tests.cpp`).

## The rule

- **Typing applies when it is finished**: Enter, or leaving the box (`setKeyboardTracking(false)`, `make_tilt_spin`, `make_binding_margin_spin`). Enter presses no button of the step: no scan starts and the step stays. The arrows and the wheel apply at once, a number still being typed included. A box that applies every key and is then filled in again ("1.0 deg" after the 1 of 1.5, as `refresh_scanning_page` does) loses the keys that follow.
- **A number begun** ("-", or nothing) and **text that was not changed** change nothing, and neither does the number the box already shows typed again: no scan becomes one the user edited (`user_edited`) and book.json is not written.
- **Unfinished text is told by the text itself** (`spin_holds_typed_text`): a box whose text is not its own number written out. The line edit's modified flag does not say it: when the whole text, unit included, is typed over, the box puts the unit back after the first key and Qt clears the flag, so one digit typed that way would be missed.
- Tilt is -90 to 90 degrees with one decimal. A box shows a detected angle rounded to that decimal; the scan keeps its own value until a number is applied.

## A number left in a Tilt box

A margin is one value for the book or the cover, so a margin box can hand its text over at any time ([binding margins](book-scan-binding-margin.md#the-covers-margin), `apply_typed_margin`). Tilt belongs to one scan or cover: the one shown while the number was typed. The page strip and the box editor take no focus, a scan can arrive by itself, and the scanner's own button starts one, so the box cannot wait for the focus to leave it.

- **`apply_typed_tilt` finishes the number as Enter would**, through the box's own handler, which sets the angle of the scan or cover shown at that moment. Everything that changes what is shown, or uses the scan shown, calls it first: `strip_page_clicked` (Ctrl and Shift clicks too), `back_to_next_pages` (the empty click, the button), `edit_page`, `edit_scans`, `highlight_scans`, `select_all_scans`, `show_back_cover`, `rescan_selected`, `rescan_last`, `start_cover_scan`, `start_back_cover_scan`, `apply_page_scan`, `apply_cover_scan`, `delete_selected_scans`, `turn_selected_scan`, `set_scan_mode`, `set_up_turns`, a left press on a box editor (`BookScanPreview::on_press`), `start_page_scanning`, `finish_scanning`, `go_to` and `done`. A new path that changes `edit_cover_`, `back_cover_shown_`, the highlight or the step calls it before it changes them.
- **The number never reaches another scan.** `refresh_scanning_page` fills the box in again, which drops typed text. Before that it hands the text over only when the scan or cover the number was typed for (`typed_tilt_target_`, noted at each key) is still the one shown: a refresh that changed nothing about it, such as Use or Detect the pages on each scan. A path that changed what is shown without handing over first loses the number; it cannot put it on the scan shown next.
- **The action that follows treats the number as any edit made before it.**
  - Rescan This Scan and Rescan Last: the scan is one the user edited, so the rescan keeps its boxes, the new angle included ("Its boxes were kept."). The same for a number typed while the rescan runs: it is applied when the scan arrives, before the boxes are taken over.
  - Rescan Cover finds the outline again, as it always does: the number went to the scan it replaces and the box shows the new outline's angle.
  - A new scan: the number goes to the scan shown until then (the newest so far, a highlighted one, or the cover), never to the scan that arrives. With detection off the new scan then takes that scan's boxes as usual.
  - Delete: the number goes to the scan shown, which is deleted with the others or stays; no scan that stays takes it.
  - The turn buttons and Top of the book: half a turn turns the boxes with the angle; a quarter turn finds the pages again.
  - Pages for highlighted scans finds their pages again, so the number is gone with the other box edits.
  - A drag in the box editor: the press finishes the number, the box shows the new angle, and the drag moves it at that angle.
  - Use, Binding margin, Detect the pages on each scan, Resolution, Mode and Scan area leave the angle alone; the number is applied with them.
- **With several scans highlighted** the number is the scan shown's alone ([book-scan-several-scans.md](book-scan-several-scans.md)).
- **Nothing highlighted and no cover shown**: a click on the strip's empty space does nothing, so the number stays in the box, with the focus.
- **Closing the window** (`done`) finishes the Tilt and margin boxes and saves. A wizard destroyed while it is shown (no button of its own does that) silences its number boxes in the destructor: Qt hides the window from `QWidget`'s destructor, and a box hidden with text typed in it would report the number to a wizard whose book is already gone.
