#pragma once

#include "ui/document_order_list.hpp"
#include "ui/image_save_options.hpp"
#include "ui/pdf_export.hpp"

#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

class QWidget;

namespace patchy::ui {

// PDF Options, the one dialog every interactive PDF save shows (docs/pdf-options.md): Save As and
// Export Flat Image to .pdf, and File > Export > Multi-Page PDF, each after the file name
// is chosen. It picks which pages go into the file and how. The writing itself is
// write_pdf_document_file / write_multipage_pdf_file (pdf_export.hpp); MainWindow resolves
// the choice into documents because only it owns the sessions.

// One open document as the dialog lists it (the shared document-order row).
using MultiPagePdfDocumentEntry = DocumentOrderEntry;

enum class MultiPagePdfSource {
  // Every checked open document, one page each, in the list's order (offered only from
  // File > Export > Multi-Page PDF).
  OpenDocuments,
  // Every top-level layer group of the active document (hidden ones too unless the
  // choice says otherwise), one page each, top of the layer stack first ("print a folder
  // as a page"; a PDF imported as page folders goes back page by page).
  TopLevelGroups,
  // Every visible artboard of the active document, one page each, sized to it
  // (documents_for_artboards, docs/artboards.md).
  Artboards,
  // The active document as one page of its whole canvas.
  Canvas,
};

struct MultiPagePdfExportChoice {
  MultiPagePdfSource source{MultiPagePdfSource::OpenDocuments};
  // OpenDocuments: the checked sessions in page order.
  std::vector<std::int64_t> session_ids;
  // TopLevelGroups: ungrouped root layers (a shared background, say) draw on every page.
  bool include_ungrouped_layers{true};
  // TopLevelGroups: hidden groups are pages too (a PDF imported as page folders shows
  // only page 1). Persists as exportOptions/multiPagePdfHiddenGroups.
  bool include_hidden_groups{true};
  PdfExportOptions options;
};

struct PdfOptionsDialogContext {
  // The open sessions for the OpenDocuments source; empty hides that source (Save As
  // writes the active document only).
  std::vector<MultiPagePdfDocumentEntry> documents;
  // The session whose groups and artboards the other sources page.
  std::int64_t active_session_id{0};
  int top_level_group_count{0};
  int hidden_group_count{0};
  int artboard_count{0};
  // Some page still carries the image data it was imported from a PDF with: the only
  // time "keep original image data" shows.
  bool original_image_data_available{false};
  // Some page holds recognized text: the only time "include recognized text" shows.
  bool recognized_text_available{false};
  // The pages hold more than one flat image, so "Keep layers as editable objects" (and
  // the missing-fonts choice under it) applies.
  bool layered{true};
  // Why the active document cannot keep its layers for reopening (32-bit, larger than
  // Photoshop's 30000 pixels), shown in place of that option's note; empty when it can.
  QString reopen_layers_unavailable;
  // How many font families the active document's text needs and cannot draw. Above zero the
  // missing-fonts check shows (GitHub issue 832), and a line under it names the count beside a
  // Resolve Missing Fonts button (issue 831), which calls resolve_missing_fonts (set it, or the
  // button hides): it runs Type > Resolve Missing Fonts and answers the count left after it.
  int missing_font_count{0};
  std::function<int()> resolve_missing_fonts;
  // The same families for one open document (compared as text), for the OpenDocuments source,
  // which counts them over the selected documents. Unset, missing_font_count stands in.
  std::function<QStringList(std::int64_t session_id)> document_missing_fonts;
  // The editable check's starting state; nullopt takes the remembered one
  // (exportOptions/multiPagePdfEditableLayers).
  std::optional<bool> editable_default;
  // The source to start on; nullopt takes the remembered one
  // (exportOptions/multiPagePdfSource), artboards first for an artboard document.
  std::optional<MultiPagePdfSource> default_source;
  QString title;        // the window title
  QString accept_text;  // "Save" or "Export"
};

// nullopt when cancelled.
[[nodiscard]] std::optional<MultiPagePdfExportChoice> run_pdf_options_dialog(QWidget* parent,
                                                                           const PdfOptionsDialogContext& context);

// Tests: makes the next dialog size itself as on Wayland, where it never grows past the height it
// was shown at (PdfOptionsHeightFit); nullopt asks the platform again.
void set_pdf_options_compositor_places_for_testing(std::optional<bool> places);

// The PDF fields of `options` (quality, editable layers, pass-through, missing fonts,
// pages and the group choices) from the dialog's answer, for the single-document writers.
void apply_pdf_choice_to_save_options(const MultiPagePdfExportChoice& choice, ImageSaveOptions& options);

// PDF Export Notes (pdfExportNotesDialog): after an interactive save with editable layers,
// the writer's notices that name text drawn in a substitute font (kSubstituteFontNote), one
// per line: the one case where the page can look different from the canvas
// (docs/pdf-editable-export.md). Other notices (a layer saved as an image looks the same)
// never open it. Nothing shows without such a notice or once "Don't show this again" turned
// it off; every notice still goes to the status bar. Callers skip it for quiet and
// unattended saves.
void show_pdf_export_notes(QWidget* parent, const std::vector<std::string>& notices);
// The persisted choice (saveOptions/pdfShowExportNotes, default on), also in Preferences.
[[nodiscard]] bool pdf_export_notes_shown_after_save();
void set_pdf_export_notes_shown_after_save(bool shown);

}  // namespace patchy::ui
