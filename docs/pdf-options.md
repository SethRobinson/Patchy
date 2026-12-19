# PDF Options

Split from [pdf.md](pdf.md), which owns what the choices write (presets, compression, downsampling, the finishing pass, page sources). Read before changing the dialog.

`run_pdf_options_dialog` (`ui/multipage_pdf_export_dialog`, `multiPagePdfExportDialog`, widgets `multiPagePdf*`) is the one dialog every interactive PDF save shows, always after the file name, so it names no file:

- Save As and Export Flat Image to .pdf (`MainWindow::prompt_pdf_options`): title "PDF Options", button Save, this document's pages only. It starts on artboards, else an imported PDF's page folders, else the canvas.
- File > Export > Multi-Page PDF: button Export, adds one page per open document. It starts on the remembered `exportOptions/multiPagePdfSource` (`documents`/`groups`/`artboards`/`canvas`).

`apply_pdf_choice_to_save_options` hands Save As the answer, so `save_document_to_path` asks nothing more.

## What shows

A row that does not apply hides; it is not merely disabled (GitHub issues 854 and 832). The exceptions are page choices the document does not have, which stay and say so, the two group options, which gray out under another page choice, and layers for reopening past Photoshop's limits, where the note gives the reason. A hidden row never changes what is written and keeps its answer for when it shows again; it is stored only from a save it applied to.

1. **Preset** (`multiPagePdfPresetCombo`), outside every group, a line (`multiPagePdfPresetSeparator`) under it (`ui_pdf_options_preset_sits_above_pages`).
2. **Pages** (`multiPagePdfPagesGroup`), in this order (`ui_pdf_options_page_choices_put_artboards_after_groups`):
   - The whole canvas (`multiPagePdfCanvasRadio`).
   - Each top-level group (`documents_for_top_level_groups`), with "Draw ungrouped layers on every page" and "Include hidden groups" under it (`PdfExportOptions::include_ungrouped_layers`/`include_hidden_groups`). The radio's "(N group(s))" counts hidden groups only while they are included, so it names the pages written (`ui_pdf_options_group_count_follows_hidden_groups`).
   - Each artboard, disabled without artboards, so it comes after the two choices every layered document has.
   - Each open document (Export only; its text counts them, and with only one open it is disabled with "(only one is open)", so a remembered `documents` starts on the canvas: `ui_pdf_options_documents_choice_needs_two_documents`), with the shared order list and its Select All, Move Up, Move Down, Auto Sort and Reverse under it, shown only while that choice is picked (`ui_pdf_options_document_list_shows_under_its_choice_only`).
   - What belongs to a choice starts where its text does: `radio_text_indent` (the style's `SE_RadioButtonContents`) as box-layout spacing, so right to left mirrors it (`ui_pdf_options_group_options_are_indented_under_their_choice`).
3. **Options** (`multiPagePdfOptionsGroup`), hidden when none of its rows shows, as for a flat image (`ui_pdf_options_section_hides_when_it_is_empty`):
   - Keep layers as editable objects (a layered document) starts from `pdfLayerPolicy` when set, else the last answer (`exportOptions/multiPagePdfEditableLayers`). Its note (`multiPagePdfEditableNote`) is indented to the check box's text by `SE_CheckBoxContents` and gets every line it wraps to (issue 830, `ui_pdf_options_editable_note_is_indented_and_never_clipped`).
   - The missing-fonts check and, under it, the count beside Resolve Missing Fonts... (`multiPagePdfMissingFontsRow`) show only while a document the pages come from has text in a missing font, hidden layers included. For the current document that is `PdfOptionsDialogContext::missing_font_count`; under One page per open document it is the union of `document_missing_fonts(session_id)` over the selected documents, asked once per document (`ui_pdf_options_missing_fonts_follow_the_selected_documents`). The button runs Type > Resolve Missing Fonts, which works on the current document, so it shows only while that document is written and has something to resolve (`ui_pdf_options_missing_font_line_offers_resolve_before_saving`, `ui_save_as_pdf_offers_resolve_missing_fonts`).
   - Layers for reopening: only for the whole canvas (`ui_pdf_options_reopen_layers_hide_without_the_whole_canvas`). Past Photoshop's limits (`reopen_layers_unavailable`) the box is unticked and disabled with the reason under it, and the stored answer stays.
   - Searchable text: only with recognized text.
4. **Images** (`multiPagePdfImagesGroup`, one `QFormLayout` so the combos line up): Compression (`multiPagePdfCompressionCombo`), Quality (`multiPagePdfImageQualityCombo`, levels only, enabled for JPEG and JPEG 2000) and Downsampling (`multiPagePdfDownsampleCombo`), always enabled (an edit selects Custom: [pdf.md](pdf.md), "Presets and downsampling"), then the JPEG 2000 note and the pass-through check (`ui_pdf_options_images_section_lines_up_compression_and_quality`).
5. **Security**: only its check box until it is ticked (`multiPagePdfPasswordFields` holds Password, Confirm and the AES note).

Under the groups, the summary (`multiPagePdfSummaryLabel`) shows only what keeps Save off ("Select at least one document.", a missing or mismatched password) and is hidden otherwise; there is no page count line (`ui_pdf_options_summary_shows_only_what_keeps_save_off`).

## Height

The groups sit in a scroll area (`multiPagePdfBodyScroll`, `PdfOptionsBodyScroll`) with the summary and the buttons below it. Its height-for-width is the whole body's; its minimum width keeps room for the vertical scroll bar at the bar's size hint, the width Qt lays it out at, which a themed bar makes wider than `PM_ScrollBarExtent` (18 against 14 px on macOS, where the narrower reserve scrolled the squeezed body sideways).

`PdfOptionsHeightFit` keeps the dialog as tall as that content at its width, up to the height the screen has room for, past which the body scrolls, and gives the height back when a section hides. A dialog the user made shorter or taller stays so. It replaces `keep_dialog_tall_enough_for_wrapped_text` here, whose minimum would be the whole content. At 100% text size the dialog fits a 1366 x 768 screen with Security unticked (`ui_pdf_options_fits_a_short_screen`, `ui_pdf_options_password_fields_show_when_ticked`).

The button row sits 12 px under whatever ends above it (the last section, the summary, or the scrolled part's edge) in every variant (`kButtonRowGap`, 832 follow-up 4, `ui_pdf_options_gap_above_buttons_is_the_same_everywhere`). Measure and capture this dialog under `make_themed_dialog_parent()`: without a themed parent `save_widget_artifact` restyles it after it took its height, which added 6 px above the buttons in one shot that the app never shows.

Save and Cancel must stay on screen where the window system does not say how much room there is (832 follow-up 3, reproduced on KWin 6.6 with a 44 px panel, `ui_pdf_options_height_fit_keeps_save_in_view`):

- **Never pin the minimum height to the content.** On Wayland KWin answers the first map with `xdg_toplevel.configure_bounds` (its work area less the frame it draws: 688 of 768 px there) and Qt resizes the dialog to it. The pinned minimum grew it back to 704, so the buttons sat under the panel. The fitter takes a resize before the first paint as the window system's answer and fits inside it.
- **On Wayland the dialog never grows past the height it was shown at.** KWin leaves a window that grows where it is, so ticking the password choice pushed Save under the panel on a 900 px screen too, and the application can neither learn its position nor move. The body scrolls to what opened instead. On X11, Windows and macOS the dialog grows and `place_dialog`'s filter moves it back onto the screen.
- **An X11 window under KWin's Xwayland sees no work area** (`_NET_WORKAREA` is not set), and Qt ignores it with several X11 screens, so `availableGeometry` is the whole screen. `unreported_panel_allowance` (`dialog_utils.hpp`) then leaves 64 px free, on Wayland as well.

Other tests: `ui_save_as_pdf_uses_the_pdf_options_dialog`, `ui_multipage_pdf_dialog_lists_documents_and_groups`, `ui_pdf_options_reopen_layers_and_open_password`.
