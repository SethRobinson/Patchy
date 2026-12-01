# Scan a Book to PDF: deleting scans

[Back to Scan a Book to PDF](book-scan.md)

The scanning step's Delete takes whole scans out of the book and out of its folder, without a trip to the review step. Binding legal boundary: "Book scanning" in [legal-constraints-scanning.md](legal-constraints-scanning.md#book-scanning): Delete is the user's own edit of the list of scans and adds no detection. The highlight it acts on: [book-scan-pages-per-scan.md](book-scan-pages-per-scan.md). Tests: [book-scan-tests.md](book-scan-tests.md).

## The button and the key

- **Delete** (`bookScanDeleteScanButton`, `delete_selected_scans`, `update_delete_button`) stands beside Rescan and names what it acts on as Rescan does: "Delete Last" with nothing highlighted (the newest scan, which the editor shows), "Delete This Scan" with one scan highlighted, "Delete N Scans" with several. Unlike Rescan it takes every highlighted scan (`picked_scans_`), not only the one shown. It is never the default button, so Space and Enter stay with Scan.
- **Whole scans only**, as the highlight is by scan: both pages of a spread go. One page of a spread is left out with Use (Left only, Right only), which changes the pages only in a book without a custom page order; in a book with one, the review step's Delete takes the page out.
- **The Delete key** does the same for highlighted scans and nothing with none highlighted, so the newest scan goes only by the button. A text field or number box with the focus keeps the key for its own text (it accepts the shortcut override), as with Select All. The strip stays NoFocus.
- **Off** with no scan and while a scan runs (every place that turns Rescan and Finished off, and on again in `scan_finished` and `refresh_scanning_page`); **hidden** while a cover is shown. Covers are not deleted here: Rescan Cover replaces one, Start Over removes the book.
- **The review step's Delete is unchanged**: it takes pages out of the page order and keeps their scans.

## The question

Delete asks first (`delete_scans_question`, the message box `bookScanDeleteScansMessageBox`, never when the wizard is quiet): the scans with the page numbers the strip shows for them ("Scan 2: pages 3 and 4"), which follow a custom page order, and "no page left in the book" for a scan whose pages were all taken out in the review step. More than 8 scans are counted instead ("Delete 9 scans?", "Together they hold 18 page(s) of the book."). It says that the scan files are deleted and that the pages come back only by scanning them again. The answers are Yes and No, and No is the default button, as in Start Over's question, so a stray Space or Enter deletes nothing. While the question is open a press of the scanner's own Scan button is dropped, as with every dialog ([book-scan-scanners.md](book-scan-scanners.md#the-scanners-own-scan-button)).

## What a deletion changes

- **The book first, then the files.** `remove_book_scans` takes the entries out, book.json is saved without them (`save_book_project`), and only then are the files deleted. A save that fails puts the book back as it was, deletes nothing and says so ("Nothing was deleted, because the book could not be saved: ...").
- **Exactly the files of the scans taken out**, one by one: the scan, its small copy `thumbs/<file name>` and its view copy `thumbs/<base name>-view.jpg`. A file that a scan left in the book or a cover still names is kept (a manifest written by hand can name one file twice). Never a recursive or wildcard delete. A scan file that cannot be deleted stays in the folder, the book no longer names it, and the status line counts it.
- **A custom page order follows** (`remove_scans_from_order`): the deleted scans' entries go and the later scans' entries get their new index (`BookPageRef::scan` is an index into the scans). Blank pages, covers, and the other entries' place, turn and output stay. A book without a custom order gets none: a new scan's pages are appended to the end of a custom order, which would put them after a back cover.
- **The last scan gone** drops the custom order for the same reason and clears `finished_scanning`, so Continue This Book opens the cover step and not a review step with nothing in it. The scanning step is as before the first scan, and the next first scan can bring the grayscale offer again.
- **Afterwards** the highlight and its anchor are gone, the editor shows the newest scan left (or nothing), the strip, the page numbers, the Finished count, the instruction, the binding margin row and Pages follow the scans left, and the status line says what was deleted ("Scan 2 was deleted.", "3 scans were deleted."). The one page size follows too and can shrink when the larger page went ("The book's pages are now ..."). The grayscale offer, which came from the first scan, goes with that scan. With detection off the next scan takes its boxes from the nearest scan before it that is left (`earlier_scan_layout`).

## Scan file names

A new scan's file was named by the count of scans plus one. After a deletion that count can be the number of a scan the book still holds: with scans 1 to 3 and the first deleted, the next scan would have been written over `spread-0003.png`. `next_scan_base_name` numbers a new scan above the count of scans and above every number a scan file of the book carries (the digits after `page-` or `spread-`, whatever follows them, so `spread-0004-new.png`, which a rescan leaves when its file could not be moved onto the old name, counts as 4), compares names without regard to case, and passes over any name a scan or cover of the book holds. A book that never had a scan deleted gets the names it always got. Surviving files are never renamed; a rescan keeps its scan's name as before. A file of the new name that lies in `scans/` without being in the book (a deleted scan's file that could not be removed then) is removed when the next scan comes, or, when it still cannot be, the scan takes the number after it (`apply_page_scan`, the `above` argument).

## Not built

Undo of a deletion, deleting a cover from the scanning step, and the Backspace key as Delete on a Mac keyboard without a forward Delete key (the button works there).
