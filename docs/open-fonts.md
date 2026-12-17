# Open font downloads

Free fonts from Google Fonts, downloaded on the user's click into Patchy's own font store (GitHub issue 844). Desktop only. Binding limits: "Missing fonts and font downloads" in [legal-constraints-scanning.md](legal-constraints-scanning.md#missing-fonts-and-font-downloads), claim record [patent-research-font-replacement.md](patent-research-font-replacement.md), license terms [legal-licensing.md](legal-licensing.md#google-fonts-catalog). Read them before changing what is offered, when something downloads, or what a download holds.

Built: the list, the downloads, the Download Fonts window, the Missing Fonts dialog's offer, the P mark. Planned: a prepared table of stand-ins for more fonts, and the Google Fonts index in Find Matching Font.

## Where it lives

- `src/ui/open-fonts/catalog.tsv` (embedded by `open_fonts.qrc`, about 0.3 MB in the program): every family's name, license, file names, sizes and SHA-256, pinned to one commit of `github.com/google/fonts`. Written by `scripts/dev/make-open-font-catalog.py`, never by hand.
- `src/ui/open_font_catalog.*`: reads the list on first use; `find_family` looks a name up.
- `src/ui/open_font_download.*`: `FontDownloader`, one family after another through `start_model_download`.
- `src/ui/open_font_download_dialog.*`: the Download Fonts window.
- `src/ui/user_fonts.*`: the store and `is_patchy_only_family`.
- `open_font_offers` (`main_window_missing_fonts.cpp`): what the Missing Fonts dialog offers.
- Tests: `tests/ui/open_font_tests.cpp` (`ui_open_font_`, `ui_missing_fonts_dialog_offers_open_fonts`, `ui_font_picker_marks_fonts_only_patchy_has`). Downloads in tests come from files on disk: `set_catalog_for_testing`, never the network. `ui_open_font_download_live` is the exception, skipped unless `PATCHY_OPEN_FONT_LIVE=1`: run it after changing the list or the addresses.

## Names

A name matches by `font_substitute_key` (letters and digits, case ignored), then once more without its trailing face words: "Montserrat-SemiBold" finds Montserrat, and "Roboto Condensed" finds its own family, not Roboto. Other names a family's files give themselves are in the list too.

## The offer

The Missing Fonts dialog shows one line above its "Don't show" box, naming the fonts, with Download Fonts... beside it. For each missing font, by name only:

1. the font itself when the list has it ("Used in this document");
2. else the first font of the hand-written substitute table ([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#substitute-table)) that the list has, best match kind first. Nothing is offered when a substitute at least as close is installed, for a symbol font, or for an installed font that lacks the glyphs.

Opening a document contacts no server. After a download the dialog opens again on what is still missing, with the new fonts as suggestions; a layer whose own font arrived keeps its saved pixels and is no longer marked. Unattended automation never sees the dialog, so it never downloads.

## The window

One list before, during and after: a tick box, the size, a license tag (OFL, Apache, UFL; it opens the license text saved with the font, else its address), the state, and after a download Install for All Apps.... Cancel and Escape stop a running download and leave the window open on what was added. Try Again runs the failed ones once more.

**Install for All Apps...** opens the font file, or the folder of a family with several files, with the system's own program. Patchy never installs a font itself.

## Downloads and failures

- Each file comes from `raw.githubusercontent.com` at the pinned commit, then from jsDelivr's copy of the same commit; its size and SHA-256 must match. The license text is the first file of every family.
- One family failing never stops the others. The window says which of five things went wrong: no connection, not at its address, damaged, could not be saved, could not be loaded. `ModelDownloadResult::failure` carries the kind; the English diagnostic is the state's tooltip.
- When no host answers, the remaining families fail at once instead of each waiting through its own tries.
- A family is registered only when all of its files arrived and load.

## The store

`<user-fonts>/open-fonts/<folder>/` holds a family's font files, its license text and `patchy-font.json` (family, license id, file names), which is written last: a folder without it is an unfinished download, never registered, and deleted when the window closes. File names in a record must be plain names. Startup registers recorded folders after the loose added fonts. Remove Added Fonts marks every recorded folder, and the next launch deletes its files and the folder ([fonts.md](fonts.md#user-added-fonts-drag-and-drop)).

## The P mark

A family Patchy registered from its store that the system did not list before is Patchy's alone: `is_patchy_only_family`. The font picker draws a small boxed P after such a name (`kFontPickerPatchyOnlyRole`), dropped fonts included, with a tooltip. It matters because another program, Photoshop included, reports the font missing in a document that uses it.

## Updating the list

Clone `github.com/google/fonts` (`--depth 1`), run the script, check its counts, then run `ui_open_font_catalog_`. It refuses a file that differs from git's own blob id: a Windows checkout gives the license texts CRLF line ends, whose checksum no download would match. Families with no license file in their folder are left out unless `LICENSE_ELSEWHERE` pins the project's own copy (Tinos, M PLUS Rounded 1c). An added font keeps working after the list moves to another commit.
