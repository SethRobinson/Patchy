# Find Matching Font

Type > Find Matching Font... (GitHub issue 844) ranks the installed fonts by how closely each one draws the text of one selected line of raster text, and a pick sets the Type tool's font, style and size. Binding limits: "Font matching" in [legal-constraints-scanning.md](legal-constraints-scanning.md#font-matching), claim record [patent-research-font-matching.md](patent-research-font-matching.md). Read both before changing anything here. Suggesting or downloading a replacement for a missing font is a separate feature with its own limits ([entry](legal-constraints-scanning.md#missing-fonts-and-font-downloads)): never call this matcher from it.

## Where it lives

- `src/core/font_match.{hpp,cpp}`: the scorer (ink from pixels, ink box, area resample, blur, cost). Qt-free and deterministic.
- `src/ui/font_matcher.{hpp,cpp}`: the candidate faces, each face's rendering of the text, and the worker-thread run that ranks them.
- `src/ui/find_matching_font_dialog.{hpp,cpp}`: the dialog. `MainWindow::find_matching_font` (`main_window_ocr.cpp`) builds its context and applies the pick.
- `src/core/font_match_index.*`, `src/ui/open_font_index.*`: the optional Google Fonts list ([open-fonts.md](open-fonts.md#the-google-fonts-list)).
- `src/ui/script_font_match.cpp`: `doc.findMatchingFonts` and `layer.findMatchingFonts` ([scripting guide](../scripts/bundled/scripting-guide.md)).
- Tests: `tests/core/font_match_tests.cpp` (`font_match_`), `tests/ui/font_match_tests.cpp` (`ui_font_match_`, `ui_find_matching_font_`, `ui_script_find_matching_fonts_ranks_the_drawn_font_first`); the dialog is in `ui_offscreen_dialog_sweep_is_themed_in_both_schemes`.

## The command

- It needs a selection (its bounding box is the line). Without one it switches to the marquee and waits for one box, then opens; another tool ends the wait. A right-click on any selection offers it too. Quick Mask refuses it.
- The dialog shows the selection, a Text field, Read Text, "Compare all layers" (shown when there is an active layer; off compares the active layer alone; stored as `fontMatch/allLayers`), Find Fonts (Stop while running), a progress bar, and the result list: each row is the typed text drawn in that face with its best letter spacing, its name, and the fitted size in points.
- Read Text runs text recognition once over the selection with the user's stored engine and language ([ocr.md](ocr.md)) and fills the field with the first line read. It is off, with the reason as its tooltip, when no engine can run. Nothing recognizes unasked.
- "Also Search Google Fonts (38 MB Download)" fetches the list, and then the typed line is searched again; from then on a box (stored as `fontMatch/googleFonts`) turns that half on and off. The line under it says where the list comes from, then opens its licenses. Without it the status line says Google Fonts were not searched. A first result with a cost over 0.09 adds "No close match". Its fonts then rank among the installed ones, each family once with its closest style. Every row has a tag, Installed or Download, and the button reads Download and Use Font... on the latter. The eight closest installed fonts always stay in the list. Their rows are drawn from the list's small pictures, so they look softer. Text with characters outside printable ASCII is compared with the installed fonts alone, and the status line says so. Stop during the Google Fonts half keeps the installed ranking.
- Use Font on such a row opens the Download Fonts window for that one family; closed without adding it, the results stay.
- Enter in the Text field searches; Enter on a result is Use Font.
- Use Font (or a double-click) switches to the Type tool, sets the options bar's family, style and size, and puts the family first under Recent in the font lists. Nothing in the document changes: a selected text layer is not edited.

## Scoring

1. **Ink.** The selection's border ring gives the background: when a quarter of it is transparent (a layer read alone) the ink is the alpha; otherwise the per-channel median of the opaque border pixels is the background color and each pixel's ink is its RGB distance from it, a translucent pixel first laid over that color. Full ink is the 90th percentile of the pixels at least half as far as the farthest one, so dark-on-light, light-on-dark and colored text give the same ink, and a sparse line scales like a dense one.
2. **Ink box.** Every row and column whose largest value reaches 0.5.
3. **Grid.** The selection's ink box resampled (area average) to at most 32 px high, at its own width-to-height ratio, padded by a blank margin; each candidate's ink box is resampled onto exactly that grid (horizontal and vertical factors of its own).
4. **Compare.** Both grids get a Gaussian blur (sigma 1 grid pixel), mean removed and scaled to unit length; the cost is one minus their dot product (normalized correlation) plus 2 x ln(candidate ratio / selection ratio)^2, the ink boxes' width-to-height ratios. 0 is an identical drawing.
5. **Candidates.** Every family `QFontDatabase` lists (private ones left out; bundled and user-added fonts included) with each of its scalable styles (bitmap `.fon` faces are left out). A face missing a glyph for any typed character (other than spaces) is skipped and counted. Each face shapes the string once at 80 px (no font merging, no hinting, kerning on) and draws it at five letter spacings (0, -0.03, 0.05, 0.12 and 0.25 of the size, added after every glyph by moving the glyph run); its best cost counts.
6. **Threads.** The faces draw on the GUI thread, one after another, and `run_font_match` calls its pump about every 15 ms (the dialog turns the event loop there, the script call feeds the watchdog); `idealThreadCount() - 1` workers (at most 16) score them from a bounded queue. Drawing on worker threads went wrong on Windows: on threads that live on (std::async's pool) Qt's per-thread font caches gave one search's faces the glyphs of other faces in the next search. Never move the drawing back onto workers.
7. **Ranking.** A stable sort by cost (ties keep the database order). A face whose cost, size and spacing equal those of the face ranked just above it draws the same glyphs under another name ("Cambria Math", a family's "UI" twin) and is listed once.
8. **Size.** The fitted pixel size is 80 x (selection ink height / candidate ink height), shown in points at the document's resolution.

A `--headless` run on Windows (offscreen platform, installed fonts registered as application fonts) gets slower with each further search in the same process (about 2 s, 5 s, 9 s); the desktop app does not (about 2 s every time on BRAIN). Evaluation runs use the windowed app.

## Evaluation

Measured on the windowed app with 228 families (484 faces per search) on December 14, 2026; the corpus and scripts are local only (`local-test-fixtures/font-match/README.txt`). Family in the top 5, and the exact face first, per kind of text:

| Text | Family top-5 | Exact face first |
|---|---|---|
| Clean digital, cap height 20 px or more (Pillow, Chrome, Photoshop text layers) | 98% | 90% |
| Colors, inverted, gradient backgrounds; JPEG 20 to 75; letter spacing | 96 to 98% | 83 to 88% |
| Small web and UI text (cap 8 to 14 px) | 88% | 69% |
| Windows ClearType UI text, 9 to 14 pt | 67% | 40% |
| Blur 2 px; rotation 1.5 degrees | 86 to 88% | 57 to 62% |
| Rotation 4 degrees; text over a photo; photographed signs | 25 to 45% | 0 to 30% |

- Sans-serif misses are mostly clones: the Latin letters of Leelawadee UI, Nirmala UI or Microsoft YaHei UI against Segoe UI, MS Reference Sans Serif against Verdana, Microsoft Himalaya against Times New Roman.
- Text over a photo is weak because the background color comes from the selection's border; the fit is a level box, so a slanted line drifts.
- The fitted size of the true face was within 1 pt on every Photoshop sample. A search takes about 2 s (3 s for long strings); a low-end laptop with 184 faces about the same.
- Sweeps of the blur (0.7 to 1.5), ratio weight (1 to 4), grid height (24 to 48) and ink threshold moved family top-5 by at most 2 points.
