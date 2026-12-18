# Open font downloads

Free fonts from Google Fonts, downloaded on the user's click into Patchy's own font store (GitHub issue 844). Desktop only. Binding limits: "Missing fonts and font downloads" in [legal-constraints-scanning.md](legal-constraints-scanning.md#missing-fonts-and-font-downloads), claim record [patent-research-font-replacement.md](patent-research-font-replacement.md), license terms [legal-licensing.md](legal-licensing.md#google-fonts-catalog). Read them before changing what is offered, when something downloads, or what a download holds.

Three parts: the Missing Fonts dialog offers downloads by name, Find Matching Font can search a list of letter pictures for fonts that are not installed, and the font lists mark what only Patchy has.

## Where it lives

- `src/ui/open-fonts/catalog.tsv` (embedded by `open_fonts.qrc`, about 0.3 MB in the program): every family's name, license, file names, sizes and SHA-256, pinned to one commit of `github.com/google/fonts`. Written by `scripts/dev/make-open-font-catalog.py`, never by hand.
- `src/ui/open-fonts/stand-ins.tsv` (same resource, about 0.07 MB): a missing font's name and the open families that look most like it, or the name alone ("Stand-ins" and "FontMatch" below).
- `src/ui/open_font_catalog.*`: reads both on first use; `find_family` and `stand_ins` look a name up.
- `src/ui/open_font_download.*`: `FontDownloader`, one family after another through `start_model_download`.
- `src/ui/open_font_download_dialog.*`: the Download Fonts window.
- `src/ui/open_font_install.*`: the install for other programs ("Install for all apps" below).
- `src/ui/user_fonts.*`: the store and `is_patchy_only_family`.
- `src/core/font_match_index.*` (Qt-free) and `src/ui/open_font_index.*`: the Google Fonts list ("The Google Fonts list" below), written by `scripts/dev/make-open-font-index.py`.
- `open_font_offers` (`main_window_missing_fonts.cpp`): what the Missing Fonts dialog offers.
- Tests: `tests/ui/open_font_tests.cpp` (`ui_open_font_`, `ui_missing_fonts_dialog_offers_open_fonts`, `ui_missing_fonts_dialog_uses_a_measured_stand_in`, `ui_missing_fonts_dialog_says_what_font_match_knows`, `ui_missing_font_edit_prompt_downloads_and_uses_a_stand_in`, `ui_missing_font_edit_prompt_picks_the_font`, `ui_font_picker_marks_fonts_only_patchy_has`). The install: `ui_open_font_install_copies_a_family_for_other_programs`, `ui_open_font_dialog_installs_for_all_apps_when_ticked`. Downloads in tests come from files on disk: `set_catalog_for_testing` and `set_stand_ins_for_testing`, never the network. `ui_open_font_download_live` is the exception, skipped unless `PATCHY_OPEN_FONT_LIVE=1`: run it after changing the list or the addresses (`ui_find_matching_font_google_fonts_live`, the same for a new index). The index: `font_index_` (core), `ui_open_font_index_`, `ui_find_matching_font_searches_google_fonts`; `tests/font_index_writer.hpp` writes a small one from fixture fonts.

## Names

A name matches by `font_substitute_key` (letters and digits, case ignored), then once more without its trailing face words: "Montserrat-SemiBold" finds Montserrat, and "Roboto Condensed" finds its own family, not Roboto. Other names a family's files give themselves are in the list too.

## The offer

The Missing Fonts dialog shows one line above its "Don't show" box, naming the fonts, with Download Fonts... beside it. For each missing font, by name only:

1. the font itself when the list has it ("Used in this document");
2. else the first font of the hand-written substitute table ([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#substitute-table)) that the list has, best match kind first;
3. else the closest measured stand-in.

The question before editing imported text in a missing font has a font list for each such font, starting on the same suggestion (chosen before, else by name, else Qt's fallback), and Download and Use for the same offers: the Download Fonts window opens already downloading (`OpenFontDownloadStart::at_once`, the user's click on that button being the click on those fonts), with the "Also install for all apps" box as the user last left it, and closes itself once every font arrived; a failure keeps it open on Try Again. When every font then has its download or a pick by hand, the edit opens in them without asking again; otherwise the question comes back with the new fonts suggested. The edit opens in the font picked there; the layer keeps its own until the edit is applied, and a pick by hand is remembered like one in the dialog. The list's Recent section holds whatever fonts the user used last, Find Matching Font's included; nothing here is ever chosen or ranked by how the text looks. An edit of several layers (Replace All, a size in the options bar) asks once for all its fonts and a Cancel ends it; a family picked in the options bar is the answer itself; scripts are never asked (`missing_font_questions_allowed`).

Nothing is offered when a substitute at least as close is installed, for a symbol font, or for an installed font that lacks the glyphs.

Opening a document contacts no server. After a download the dialog opens again on what is still missing, with the new fonts as suggestions; rows the user had changed keep their tick and picked font; a layer whose own font arrived keeps its saved pixels and is no longer marked. Unattended automation never sees the dialog, so it never downloads.

## FontMatch

The interface calls the stand-in lookup below FontMatch (Seth, December 2026: a feature name, no trademark wanted). It is not Find Matching Font: it reads the font's name only, never pixels, and never uses the Google Fonts list. Each row of the Missing Fonts dialog and each note of the question before an edit says what it found (`FontMatchStatus`, set by `set_font_match_status` in `main_window_missing_fonts.cpp`):

- A row starting on an installed stand-in is labeled "FontMatch:" instead of "Suggested:".
- A row starting on a same-type default or Qt's fallback says, under "FontMatch:", that a stand-in looks closest and is free to download, that FontMatch knows the font but no free font looks close (`open_fonts::font_match_knows`), or that it does not know the font, then on a second line which font the list starts on.
- Nothing is said for a font the catalog has itself, a font the hand-written table lists (that table answers, the download included), a symbol font, or an installed font without the glyphs.

## Stand-ins

`stand-ins.tsv` gives about 3,400 font names one to three catalog families each, closest first, with a closeness (0 is the same drawing at the same size: a replacement keeps the text's size, so a family whose letters come out larger or smaller counts as further away). It was made ahead of time by drawing fonts and comparing them with each other: no user document is ever involved, at run time only the name is looked up, and the list holds no width, size or spacing. Limits: [legal-constraints-scanning.md](legal-constraints-scanning.md#missing-fonts-and-font-downloads).

- **Lookup** (`open_fonts::stand_ins`, `font_match_knows`): an entry with stand-ins wins over a name standing alone, so "Name Std" alone never hides the stand-ins of "Name". The name as it is, then without its face words, each also without a maker's or format's mark at its end (Std, Pro, LT, MT, BT, ITC and the like), so "HelveticaNeueLTStd-Bd" finds "Helvetica Neue LT". A mark is dropped only when the shorter name is listed. A face with a design of its own (Arial Black) has its own line.
- **Use.** `installed_text_font_substitutes` puts an installed stand-in after the hand-written pairs and before the same-type default, so the dialog's suggestion, Replace All Missing Fonts, an edit session and the drawn text agree. The Missing Fonts dialog offers the closest one when none is installed.
- **Weights.** A replacement keeps the text's own bold and italic and gets the stand-in's regular or bold, so the list was ranked by those two alone: Arial Black names Archivo Black, not Archivo.
- **Tight boxes.** A replacement with slightly taller letters could hide the last line of a box that just fits its text. `grow_text_box_for_replaced_font` (`main_window.cpp`) then grows the box by what it lacks, at most a third of the text size, only when every line shows afterwards, and only for a line the imported picture shows: one Photoshop hid stays hidden (`ui_missing_font_replacement_keeps_the_last_line_of_a_tight_box`).
- **What is in it.** Text faces up to closeness 45, serifs among serifs up to 55, scripts only ever matched with scripts and up to 75. About 3,400 more names stand alone on their line: fonts that were measured with nothing close, so FontMatch can say it knows them. Left out: fonts for Chinese, Japanese, Korean and Indic scripts, symbol and math fonts, and fonts the catalog has itself. Never a stand-in: families of Asian scripts, families over 20 MB, and fonts drawn with an effect.
- **A wrong pair** is corrected in the hand-written table, which wins. The list itself is generated by a tool kept outside this repository; which fonts it looked at is not recorded here. Volunteers can add to it with the Patchy Font Donation program linked from the README: it measures the fonts on their own computer and makes a zip of names and scores that they email; it sends nothing itself. Those files are merged off-device under the rules above, and Patchy never reads one.

## The Google Fonts list

The optional one-time download (about 38 MB) behind "Also search Google Fonts" in Find Matching Font ([font-matching.md](font-matching.md)): small pictures of the printable ASCII characters of 7,685 styles in 1,718 families, with each character's advance and ink box and the kerning pairs. The interface calls it a list; the code calls it the index. Only Find Matching Font and its script call read it, never the missing-font code.

- **Rules.** Pictures only, never outlines; always composed into the whole typed line before anything is compared; fetched whole, on the user's click; never changed or added to on the user's computer. Its license is its own (OFL 1.1 with every font's notice beside it, [legal-licensing.md](legal-licensing.md#google-fonts-catalog)), so it is never bundled with Patchy or committed here.
- **Where it is.** `patchy-font-index-1.bin` and `patchy-font-index-1-licenses.txt` in the Patchy GitHub release `font-index-1`, pinned by size and SHA-256 in `open_font_index_files()`, under the rules of the model releases ([ai-selection-models.md](ai-selection-models.md#models-and-runtime)); on the user's computer in `<app local data>/font-index` (`PATCHY_FONT_INDEX_DIR` replaces the folder). Both files must be there for the list to count, so it never sits without its licenses. Find Matching Font and Preferences > Tools offer the download and the delete, and nothing else does: the missing-font windows never use it. Delete List removes exactly those files; `UninstallPatchy.cs` repeats their names.
- **Format.** Written down at the top of the generator: a header, then zstd blocks of up to 6 MB, each holding whole families. 24 pixels an em, 4 bits a pixel. `read_font_index_header` and `read_font_index_block` refuse anything out of bounds (`font_index_refuses_damaged_files` cuts it at every length and flips every byte).
- **Search.** `OpenFontIndex::match` unpacks a block at a time on worker threads, lays each style's line out with its kerning at the matcher's five letter spacings, samples it straight onto the selection's grid, and uses the matcher's own cost (`font_match_grid_cost`), so its numbers rank together with the installed fonts'. Styles that are installed are left out: those are drawn from the font itself.
- **What is left out.** Families that repeat another family's Latin letters for a different script, symbol and barcode fonts, and families without the letters A to Z and digits.
- **Names.** A style picked from the list is downloaded through the window below. 26 families name themselves otherwise than the catalog ("Fjord" for Fjord One): `user_fonts::open_font_listed_family` gives the listed name. About 4% of the styles, nearly all in variable fonts with unusual axes, are listed under another style name; the options bar then takes the family's matching bold or italic.
- **Accuracy**, December 17, 2026: 148 lines drawn by Chrome in Google Fonts from 18 to 64 px, a quarter of them JPEG and a quarter colored, searched with the installed fonts on: the right family first in 86%, in the first five in 97%. Hairline styles at small sizes are the main miss. The list adds about half a second to a search.

**A new list** needs the google/fonts checkout at the commit of `catalog.tsv` (update both together), the generator's packages, a raised version in the generator, `kFontIndexVersion` when the format changes, new file names, the new sizes and SHA-256, a new GitHub release, and the names in `UninstallPatchy.cs`.

## The window

One list before, during and after: a tick box, the size, a license tag (OFL, Apache, UFL; it opens the license text saved with the font, else its address), the state, and after a download Install for All Apps.... Under the list is "Also install for all apps". Cancel and Escape stop a running download and leave the window open on what was added. Try Again runs the failed ones once more.

**Install for All Apps...** (the button beside an added font) opens the font file, or the folder of a family with several files, with the system's own program. It shows for every added font that was not installed through the box.

## Install for all apps

"Also install for all apps" (`openFontInstallForAllAppsCheck`, stored as `openFonts/installForAllApps`, off until the user ticks it; Seth, December 2026: the choice belongs in the window before the download, not after it). The first line of the window says which of the two will happen. The first click on Download Fonts settles it for that window. Limits: [legal-constraints-scanning.md](legal-constraints-scanning.md#missing-fonts-and-font-downloads).

- **What it does.** `FontDownloader::set_install_for_all_apps`: each family that arrived whole and loaded goes through `install_open_font_family`, which copies its font files from Patchy's store, unchanged (`write_file_bytes_atomically`), into the current user's font folder. No administrator rights, nothing for other users, no license text or record beside the copies. The store keeps its own files: Patchy never draws from the installed copy in that session.
- **Where.** Windows: `%LOCALAPPDATA%\Microsoft\Windows\Fonts`, one value per file under the user's `Software\Microsoft\Windows NT\CurrentVersion\Fonts` key (the faces' full names plus "(TrueType)" or "(OpenType)", the absolute path, as Windows writes it for a font installed without elevation), `AddFontResourceW` for the running session, and one posted `WM_FONTCHANGE` after the run (posted, so a program that does not answer cannot hold Patchy up). macOS: `~/Library/Fonts`, which the system watches. Linux: `$XDG_DATA_HOME/fonts`, else `~/.local/share/fonts`, then a detached `fc-cache` on that folder when there is one. The Flatpak has the real home folder, so it writes `~/.local/share/fonts` there and runs no `fc-cache`.
- **Where it is not offered.** `font_install_target()` gives nothing, and the box is hidden, in the web version, in a Snap, and on the offscreen platform (`--headless` and the suites, which must never reach the real font folder; tests set a scratch target with `set_font_install_target_for_testing`).
- **Never over another font.** Every file of the family is checked before one is copied. The same bytes under the same name count as there already ("It was already installed for all apps"). Anything else under that name, or a system entry of that title pointing at another file, stays as it is, nothing of the family is copied, and the row reads "Added to Patchy only. A different font file with the same name is already installed." with the file's name as its tooltip. A copy that fails removes that run's copies; a file the system refuses goes again with those after it.
- **Afterwards.** The row says what happened, the summary counts the installed and the not installed, and `note_families_installed_for_all_apps` takes the family's P mark away. From the next launch on Windows the store's copy is a copy of an installed font and is no longer registered ([fonts.md](fonts.md#user-added-fonts-drag-and-drop)); on macOS and Linux both copies give the same names, so the family is listed once. The installed copy is the user's own font from then on: Remove Added Fonts and the uninstaller leave it.
- **Not covered by a test.** The Windows registry value, `AddFontResourceW` and the broadcast, and `fc-cache`: tests replace those steps.

## Downloads and failures

- Each file comes from `raw.githubusercontent.com` at the pinned commit, then from jsDelivr's copy of the same commit (only a partial backup: it refuses files over 20 MB, and with "Package size exceeded" any file of this large repository it does not hold already); its size and SHA-256 must match. The license text is the first file of every family.
- One family failing never stops the others. The window says which of five things went wrong: no connection, not at its address, damaged, could not be saved, could not be loaded. `ModelDownloadResult::failure` carries the kind; the English diagnostic is the state's tooltip.
- When no host answers, the remaining families fail at once instead of each waiting through its own tries.
- A family is registered only when all of its files arrived and load.

## The store

`<user-fonts>/open-fonts/<folder>/` holds a family's font files, its license text and `patchy-font.json` (family, license id, file names), which is written last: a folder without it is an unfinished download, never registered, and deleted when the window closes, or at a start at least a day later when Patchy was ended in between. Files of a failed family that the font system already took stay until that start. File names in a record must be plain names. Startup registers recorded folders after the loose added fonts. Remove Added Fonts marks every recorded folder, and the next launch deletes its files and the folder ([fonts.md](fonts.md#user-added-fonts-drag-and-drop)).

## The P mark

A family Patchy registered from its store that the system did not list before is Patchy's alone: `is_patchy_only_family`. The font picker draws a small boxed P after such a name (`kFontPickerPatchyOnlyRole`), dropped fonts included, with a tooltip. It matters because another program, Photoshop included, reports the font missing in a document that uses it.

## Updating the list

Clone `github.com/google/fonts` (`--depth 1`), run the script, check its counts, then run `ui_open_font_catalog_`. A family the new list lacks leaves the stand-ins too (`ui_open_font_stand_ins_are_in_the_catalog`). It refuses a file that differs from git's own blob id: a Windows checkout gives the license texts CRLF line ends, whose checksum no download would match. Families with no license file in their folder are left out unless `LICENSE_ELSEWHERE` pins the project's own copy (Tinos, M PLUS Rounded 1c). An added font keeps working after the list moves to another commit.
