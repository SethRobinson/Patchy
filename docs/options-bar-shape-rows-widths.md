# Options bar: shape row widths

Split from [options-bar-shape-rows.md](options-bar-shape-rows.md): how wide each shape tool row is, which labels drop first, and how much room a new control has.

## Widths

Every shape row stays one line at 1366 px (1352 px of bar) in every mode. Natural widths on Windows with a fill and a stroke both drawn (a hidden group makes a row shorter), measured by `ui_shape_pixel_options_bar_follows_the_shape_mode_bar` and `ui_shape_options_bars_group_their_controls`; "compact" is the row at 1366 px, without its droppable labels:

| Row | Shape mode | Path mode | Pixels mode |
| --- | --- | --- | --- |
| Rectangle, Style Normal | 1150 | 561 | 1169 |
| Rectangle, Fixed Ratio | 1429 (1235 compact) | 840 | 1448 (1319 compact) |
| Rectangle, Fixed Size | 1441 (1247 compact) | 852 | 1460 (1331 compact) |
| Ellipse, Normal / Ratio / Size | 1020 / 1299 / 1311 | 431 / 710 / 722 | 1046 / 1325 / 1337 |
| Polygon | 1247 | 658 | 1266 |
| Polygon, a polygon selected | 1545 (1347 compact) | | |
| Custom Shape, Normal | 1202 | 613 | 1228 |
| Custom Shape, Fixed Ratio | 1481 (1236 compact) | 892 | 1507 (1327 compact) |
| Custom Shape, Fixed Size | 1493 (1248 compact) | 904 | 1519 (1339 compact) |
| Line | 1377 (1312 compact) | | its brush-like bar |
| Pen | 1110 | | none |

The droppable labels (`kOptionsBarCollapsibleProperty`, [options-bar.md](options-bar.md#duplicate-sliders-drop-first)) are Style, Width and Height on the Style row, Combine on every shape bar, Shape on Custom Shape's and Mode on Polygon's. A row that would wrap drops all of its own at once, and wider windows show them. The Polygon bar has its own Mode label for this (the other shape bars share one that never drops): a selected polygon's Shape row is 1545 px with every label and needs the room at 1366 px, and its Radius label has to stay, since Star inset and Radius are number fields side by side that only their names tell apart (GitHub #798 follow-up; the Radius label was the one that dropped at first, and was missing at the reporter's window width). `ui_shape_pixel_options_bar_follows_the_shape_mode_bar` checks that row at 1366 px. A Normal row with a live size shows the pixel pair and is as wide as its Fixed Size row. Linux and macOS measure 3 to 10 px narrower. The Custom Shape picker is 120 px, which is what keeps its Pixels rows on one line. The Custom Shape Pixels rows are 7 px longer than their Shape-mode groups add up to: with the own group after Mode, Opacity and Soft need a separator of their own there (GitHub #812 follow-up). The Polygon's Shape and Path rows gained the same 7 px when Star inset and Radius went back after Combine as a group of their own (follow-up 2). Line's Shape row drops its Combine label at 1366 px since the draw-mode buttons and the alignment list joined it (GitHub #716 follow-up 3) and has 40 px left there; with the stroke off (a new profile) it is 1009 px (`ui_line_options_bar_fits_one_row_with_room_to_spare`). A new control on these rows needs its width found first: the Pixels rows with a Fixed Size pair have 13 to 21 px left, and a selected polygon's Shape row 5 px.
