# Scan a Book to PDF: several scans at once

[Back to Scan a Book to PDF](book-scan.md)

What each control of the wizard changes while several scans are highlighted in the page strip, or several pages are selected in the review step. The highlight itself (clicks, Ctrl and Shift, Select All Scans, the click that clears it) is in [book-scan-pages-per-scan.md](book-scan-pages-per-scan.md). Binding legal boundary: "Book scanning" in [legal-constraints-scanning.md](legal-constraints-scanning.md#book-scanning). Tests: [book-scan-tests.md](book-scan-tests.md).

## The rule

A control whose change makes sense for many scans reaches every highlighted scan; a control that needs one scan's own geometry or its own pages on the glass stays with the scan the editor shows. With nothing highlighted, the single-scan controls act on the newest scan, which the editor shows (`scans_to_change`: the highlighted scans, else the newest; none while the cover is shown). The instruction, the tooltips (`update_scanning_tooltips`), the 180 degree button's text and the status line say which scans a change reaches.

## Scanning step

| Control | With several scans highlighted |
| --- | --- |
| Pages | Every highlighted scan (`set_scan_mode`); Mixed while they differ. |
| Use | Every highlighted scan that holds two pages (`set_scan_use`); one-page scans are left as they are. Mixed while the two-page ones differ. |
| Turn Left, Turn Right, the 180 degree turn | Every highlighted scan, each from the way it lies (`turn_selected_scan`, `turn_scan`). |
| Delete, the Delete key | Every highlighted scan, after the question ([book-scan-delete.md](book-scan-delete.md)). |
| The boxes, the divider, Tilt | The scan shown. Each scan lies at its own place and angle. A number typed into Tilt and left there goes to the scan shown while it was typed ([book-scan-typed-numbers.md](book-scan-typed-numbers.md)). |
| Rescan This Scan | The scan shown. Each scan needs its own pages on the glass, so one press cannot scan several. |
| Resolution, Mode, Scan area | What Rescan This Scan uses for the scan shown; no scan changes until it is scanned again. |
| Top of the book, Binding margin, Detect the pages on each scan | The whole book, whatever is highlighted. |
| Scan, Space, the scanner's own button | The next pages, whatever is highlighted. |
| Select All Scans, Back to Next Pages, Finished, Cancel Scan, Beep, the scanner button option, Switch to Grayscale, the zoom row | Not about scans made so far. |

- **The turns.** One press adds the same quarter turns to every highlighted scan's own turn (`BookScanEntry::extra_turns`), so two scans that lie differently each turn from their own. Each scan follows the single-scan rule: half a turn of boxes the user set, or with detection off, turns the boxes (`half_turned_spread`); any other turn finds that scan's pages again in its own page count, with no other scan's box to fall back on. Two-page and one-page scans turn together. A scan's Use choice and a custom page order stay as a single scan's turn leaves them: unchanged. One wait cursor, one save and one refresh for the action; the highlight, the scan shown and the keyboard focus stay, so Space still scans. Nothing turns while a scan runs or while the cover is shown.
- **The turns are the user's.** A press turns whole scans, both pages of a spread together, and nothing is read from an image to choose a turn or the scans it reaches ([legal entry](legal-constraints-scanning.md#book-scanning)).
- **The 180 degree button** reads Turn This Scan 180 Degrees with one scan to turn and Turn N Scans 180 Degrees with several highlighted, as Delete counts its scans. Its object name stays `bookScanRotateSpreadButton`.
- **Use.** The row is shown while a scan the change would reach holds two pages: with one scan highlighted that is the scan shown, with several any of them, also when the scan shown holds one page. The status line counts the two-page scans reached ("Left page only is now set for 2 of the highlighted scans."). A custom page order is not touched, as with one scan.
- **The status line** names one scan as before ("Scan 3 was turned. The other scans were not changed.") and counts several ("3 highlighted scans were turned, each from the way it lay. The other scans were not changed.").
- **Top of the book is not one of these.** It is one setting for the whole book (`up_turns`): it turns every scan and the covers, with one scan highlighted or several. A scan that lies differently from the rest is fixed with the turn buttons.

## Review step

| Control | With several pages selected |
| --- | --- |
| Delete, Turn 180 Degrees, Selected pages (output) | Every selected page. |
| Dragging pages | Every selected page moves to the drop. |
| Edit Scan | The scanning step with the scans of every selected scanned page highlighted and the current page's scan in the editor (`edit_scans`). A cover among them stays out; a cover as the current page is shown alone. |
| Insert Blank Page | One page, after the current one. |
| Page size, Binding margin, Output, Threshold, Resolution, Image quality, searchable PDF | The whole book. |
| A double click on a page | That page's scan alone (the click selects it alone). |
