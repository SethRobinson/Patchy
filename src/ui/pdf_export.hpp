#pragma once

#include "color/color_management.hpp"
#include "core/document.hpp"
#include "formats/pdf_image_writer.hpp"
#include "formats/pdf_transparency_groups.hpp"
#include "support/atomic_file_write.hpp"

#include <QFile>
#include <QPageSize>
#include <QSize>
#include <QString>

#include <optional>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

class QImage;
class QPainter;
class QPdfWriter;

namespace patchy::ui {

// Single-page PDF export sized to the document itself, not to a sheet of paper: the
// page is pixels / document PPI inches per axis, matching Photoshop's Save As PDF.
// The paper-relative flow (page layout, margins, crop marks, scale-to-fit) stays in
// print_dialog.hpp's write_print_pdf.
//
// Image data. A page that is one image (flat mode always, editable mode when the page
// holds a single pixel layer) goes through Patchy's own writer (formats/pdf_image_writer):
// Flate when `lossless`, else JPEG at `jpeg_quality`, in one channel when the pixels are
// gray. A page with real vector or text objects goes through Qt's PDF engine, which
// knows only Flate RGB (lossless) or JPEG at a fixed quality 94 and ignores the quality.
// The struct default is lossless because scripts and the command line must not degrade
// pixels unasked; the dialogs default to the "high" preset (pdf_image_quality_presets).
// PdfExportOptions::pages. Persisted as the tokens "canvas", "artboards", "groups"
// (saveOptions/pdfPages, the script `pages` key); never renumber.
enum class PdfPageSource : int { Canvas = 0, Artboards = 1, Groups = 2 };
[[nodiscard]] QString pdf_page_source_token(PdfPageSource source);
[[nodiscard]] std::optional<PdfPageSource> pdf_page_source_from_token(const QString& token);

struct PdfExportOptions {
  bool lossless{true};
  // Keep layers as editable objects instead of one flattened image: shape layers become
  // PDF paths, text layers real text with embedded fonts, pixel and smart-object layers
  // images; a blend mode PDF has, a folder's opacity and a layer mask ride a transparency
  // group (transparency_groups, below). What is left (adjustment layers, layer styles,
  // blend modes PDF lacks, clipping masks) flattens into an image chunk with a notice.
  bool editable_layers{false};
  // Editable mode only: a text layer whose font is not installed is embedded as its pixels
  // instead of being drawn as real text in a substitute face (the default keeps it text,
  // with a notice naming the missing font). Persists as saveOptions/pdfMissingFontsAsImages.
  bool missing_fonts_as_images{false};
  // JPEG quality 1..100 for the lossy choice. New fields go after the three bools:
  // callers aggregate-initialize them positionally.
  int jpeg_quality{90};
  // Write one-channel image data when every visible pixel is gray (R == G == B).
  bool auto_grayscale{true};
  // A page imported from a PDF that was one image, and whose composite still hashes to
  // what the import produced, is written with that image's ORIGINAL encoded bytes
  // (DocumentMetadata::pdf_source_page): no re-encode, no quality loss, the source's
  // size. Off forces every page through the chosen quality. Persists as
  // saveOptions/pdfKeepOriginalImages.
  bool keep_original_image_data{true};
  // Image pages in CMYK (docs/cmyk.md): separated through this working space and tagged
  // with its profile as a four-component ICCBased space. Null writes RGB or gray. The
  // editable-layers writer has no CMYK form; original image data is not carried over.
  std::shared_ptr<const CmykWorkingSpace> cmyk_space{};
  // With cmyk_space: black and grays separate to black ink alone (SeparationOptions).
  bool cmyk_black_ink_only{false};
  // What a page is (docs/pdf.md): one page per artboard (documents_for_artboards) when
  // the document has artboards, one page per top-level group (documents_for_top_level_groups)
  // when it has groups, else, or with Canvas, one page of the whole canvas.
  PdfPageSource pages{PdfPageSource::Artboards};
  // With Groups (documents_for_top_level_groups): ungrouped root layers on every page,
  // and hidden groups as pages.
  bool include_ungrouped_layers{false};
  bool include_hidden_groups{true};
  // Recognized text (the document's Recognized Text groups, shown or hidden) is written
  // invisibly over each page that is an image, one run per line, so a reader finds, selects
  // and copies it (docs/pdf-searchable-text.md). A page through Qt's engine holds the text
  // it shows as real text instead. Persists as saveOptions/pdfSearchableText.
  bool searchable_text{true};
  // Editable mode: a layer or folder with a blend mode PDF has, a folder with an opacity
  // and a layer mask on a shape, text or folder are written as PDF transparency groups
  // (/BM, /ca, /SMask), so they stay objects (docs/pdf-editable-export.md). Off: the
  // rules of Qt's engine alone, where each of those flattens into an image. The writer
  // also falls back to that by itself when its pass over Qt's file refuses the file.
  bool transparency_groups{true};
  // Downsampling (docs/pdf.md, "Presets and downsampling"): an image whose resolution on the
  // page is above this many pixels per inch is resampled down to it (Bicubic), on image pages
  // and on the images of a page through Qt's engine alike; 0 never resamples, and nothing is
  // ever upsampled. A page that would be resampled is re-encoded even when
  // keep_original_image_data could pass it through.
  int downsample_ppi{0};
  // Layers for reopening (docs/pdf-photoshop-layers.md, "Writing"): the layered document goes
  // into the file beside the page in Photoshop's form, so Patchy and Photoshop open the PDF
  // with its layers. Kept only in a one-page PDF of a whole canvas at 8 or 16 bits up to
  // 30000 pixels a side (Photoshop's limits); otherwise the PDF is written without it and a
  // notice says why. Persists as saveOptions/pdfKeepLayersForReopening.
  bool photoshop_layers{false};
  // A password to open the document: the finished file is encrypted with AES-256
  // (formats/pdf_finish.hpp). Empty writes no encryption. Never persisted anywhere.
  QString open_password{};
  // With lossless off: image pages (encode_page_image) are JPEG 2000 (/JPXDecode) instead of
  // JPEG, sized against the JPEG that jpeg_quality would give (jp2::encode_jp2_like_reference:
  // no larger, at least as faithful where 9/7 can be). Pages through Qt's engine keep its
  // JPEG. Persists as saveOptions/pdfImageCompression "jpeg2000" (pdf_image_compression_ids).
  bool jpeg2000{false};
};

// The "did this page change since import" fingerprint: the size and RGBA bytes of
// flat_export_qimage(document, true). Import stamps it, export compares it, so an undo
// back to the imported pixels passes through again and any visible edit does not.
[[nodiscard]] std::uint64_t pdf_composite_hash(const QImage& composite);
// Stamps the document's size, resolution, and composite hash onto `source` (a
// PageProbe::source_page) and stores it as the document's pdf_source_page.
void attach_pdf_source_page(Document& document, const std::shared_ptr<const PdfSourcePage>& source);
// The stamp attach_pdf_source_page stores, without touching the document: safe on a worker
// while nothing changes `document`. Null when `source` carries no image data or the
// document has no composite.
[[nodiscard]] std::shared_ptr<const PdfSourcePage> stamped_pdf_source_page(
    const Document& document, const std::shared_ptr<const PdfSourcePage>& source);
// True when the document still is what its pdf_source_page stands for. `composite` is
// flat_export_qimage(document, true), passed in because the caller already has it.
[[nodiscard]] bool document_matches_pdf_source(const Document& document, const QImage& composite);

// The image-quality choices the PDF dialogs and app.exportPdf offer. The ids are
// persisted (saveOptions/pdfImageQuality) and scripted, so they never change.
struct PdfImageQualityPreset {
  const char* id;
  bool lossless;
  int jpeg_quality;
};
[[nodiscard]] std::span<const PdfImageQualityPreset> pdf_image_quality_presets();
inline constexpr const char* kDefaultPdfImageQualityId = "high";
// Sets lossless and jpeg_quality from a preset id (and jpeg2000 off: these ids mean JPEG);
// false (options untouched) when the id is unknown.
bool apply_pdf_image_quality(const QString& id, PdfExportOptions& options);
// The preset an option pair corresponds to (lossless wins; else the nearest quality).
[[nodiscard]] QString pdf_image_quality_id(bool lossless, int jpeg_quality);
// The stored dialog preference. saveOptions/pdfLossless is older and was rewritten to
// true after every flat save of any format, so only a stored FALSE there says anything
// (and it says "JPEG"); with the new key absent the answer is the default preset.
[[nodiscard]] QString stored_pdf_image_quality_id();
void store_pdf_image_quality_id(const QString& id);

// Image compression in PDF Options (docs/pdf.md, "Image compression"): "zip" (lossless
// Flate), "jpeg" or "jpeg2000", with a level ("high", "medium", "low", the lossy
// pdf_image_quality_presets ids) for the two lossy ones. Persisted ids, never changed. The
// level stays in saveOptions/pdfImageQuality ("lossless" for zip), so a build without this
// choice reads JPEG at the same level; the codec is saveOptions/pdfImageCompression, which
// only says something when pdfImageQuality holds a level.
inline constexpr const char* kPdfCompressionZipId = "zip";
inline constexpr const char* kPdfCompressionJpegId = "jpeg";
inline constexpr const char* kPdfCompressionJpeg2000Id = "jpeg2000";
[[nodiscard]] std::span<const char* const> pdf_image_compression_ids();
// The lossy levels, best first: the lossy pdf_image_quality_presets ids.
[[nodiscard]] std::span<const char* const> pdf_image_level_ids();
// Sets lossless, jpeg_quality and jpeg2000 from a compression and a level (the level is
// ignored for zip); false (options untouched) for an unknown id.
bool apply_pdf_image_compression(const QString& compression, const QString& level, PdfExportOptions& options);
// The compression id options stand for, and their level (the nearest one; "high" for zip).
[[nodiscard]] QString pdf_image_compression_id(const PdfExportOptions& options);
[[nodiscard]] QString pdf_image_level_id(const PdfExportOptions& options);
// The stored choice: zip when saveOptions/pdfImageQuality is "lossless" (whatever wrote it),
// else jpeg2000 when saveOptions/pdfImageCompression says so, else jpeg; the level is the
// stored quality id, or the default one for zip.
[[nodiscard]] QString stored_pdf_image_compression_id();
[[nodiscard]] QString stored_pdf_image_level_id();
void store_pdf_image_compression(const QString& compression, const QString& level);

// PDF presets (docs/pdf.md, "Presets and downsampling"): each sets a downsampling target and
// an image-quality preset together. The ids are persisted (saveOptions/pdfPreset) and never
// change; "custom" (kCustomPdfPresetId) takes the separate choices (saveOptions/pdfImageQuality
// and saveOptions/pdfDownsamplePpi).
struct PdfPreset {
  const char* id;
  int downsample_ppi;
  const char* image_quality_id;
};
[[nodiscard]] std::span<const PdfPreset> pdf_presets();
inline constexpr const char* kCustomPdfPresetId = "custom";
inline constexpr const char* kDefaultPdfPresetId = "print";
// Sets lossless, jpeg_quality (JPEG, jpeg2000 off) and downsample_ppi from a preset id other than "custom"; false
// (options untouched) for "custom" or an unknown id.
bool apply_pdf_preset(const QString& id, PdfExportOptions& options);
// The stored preset: saveOptions/pdfPreset when it names one; without it "custom" when an
// older build stored an image quality other than the default (that choice is kept), else
// the default preset, which writes exactly what those builds wrote by default.
[[nodiscard]] QString stored_pdf_preset_id();
void store_pdf_preset_id(const QString& id);
// The downsampling targets the Custom choice offers, 0 (none) first.
[[nodiscard]] std::span<const int> pdf_downsample_choices();
// saveOptions/pdfDownsamplePpi, one of pdf_downsample_choices (0 when unset or not one).
[[nodiscard]] int stored_pdf_downsample_ppi();
void store_pdf_downsample_ppi(int ppi);

// Writes a one-page PDF of the document. Flat mode holds the flattened composite
// (document alpha becomes a PDF /SMask); editable mode walks the layer stack (see
// pdf_export_editable.cpp). `notices` receives one line per structural loss in editable
// mode. Throws std::runtime_error when the file cannot be written. Both writers go
// through a sibling temporary file, so a failed export never truncates an existing
// file at `path` (AGENTS.md, docs/document-recovery.md).
void write_pdf_document_file(const Document& document, const QString& path, const PdfExportOptions& options = {},
                             std::vector<std::string>* notices = nullptr);

// A multi-page PDF, one page per document in order, each page sized from its own
// pixels and PPI exactly as the single-page writer sizes its page (File > Export
// Multi-Page PDF and app.exportPdf). Flat or editable per `options`, the same way per
// page; editable-mode losses land in `notices`. `progress` is called before each page
// (1-based page, page count); returning false cancels: the partial file is removed, an
// existing file at `path` is left as it was, and the function returns false. Returns
// true when the file was written. Throws std::runtime_error on an empty list, a null
// or empty document, or a file that cannot be written.
using PdfPageProgress = std::function<bool(int page, int page_count)>;
bool write_multipage_pdf_file(std::span<const Document* const> pages, const QString& path,
                              const PdfExportOptions& options = {}, std::vector<std::string>* notices = nullptr,
                              const PdfPageProgress& progress = {});

// "Print a folder as a page": one copy of the document per visible top-level layer
// group, with every other top-level layer hidden except, when
// `include_ungrouped_layers`, the non-group root layers (a shared background). Top of
// the layer stack first, so groups named Page 1, Page 2, ... in the panel come out in
// reading order. Empty when the document has no visible top-level group.
// One page per top-level group, top of the stack first, hidden groups included unless
// `include_hidden_groups` is false: each page is document_for_page_group's.
[[nodiscard]] std::vector<Document> documents_for_top_level_groups(const Document& document,
                                                                   bool include_ungrouped_layers,
                                                                   bool include_hidden_groups = true);
// The page one top-level group stands for: a copy holding that group (shown, even when it
// is hidden) and, with `include_ungrouped_layers`, the visible layers in no group (a
// Recognized Text group at the root counts as one: it is never a page of its own); cropped
// to the group's kLayerMetadataPdfPageRect when it has one (a PDF import's page), else the
// whole canvas. The group's imported page image (pdf_page_source_pages) rides along, and a
// plain group of one layer is unwrapped so a scanned page stays one image.
[[nodiscard]] Document document_for_page_group(const Document& document, LayerId group_id,
                                               bool include_ungrouped_layers = false);
// True when some top-level group (not an artboard, not a Recognized Text group) can be a page.
[[nodiscard]] bool document_has_page_groups(const Document& document) noexcept;
// True when a top-level group carries a PDF import's page rect (the default page source).
[[nodiscard]] bool document_has_imported_page_groups(const Document& document) noexcept;

// One page per visible artboard (docs/artboards.md), top of the layer stack first: a copy
// of the document holding just that artboard (and, with `include_loose_layers`, the layers
// on no artboard), cropped to the artboard's rect. The artboard becomes the plain layers
// every writer understands (convert_artboards_to_plain_groups); a background that nothing
// shows through is left out, and an artboard that then is a plain Normal group is
// unwrapped, so a scanned page stays one image. The artboard's imported page image
// (pdf_page_source_pages) rides along as the page's pdf_source_page. Empty when the
// document has no visible artboard.
[[nodiscard]] std::vector<Document> documents_for_artboards(const Document& document,
                                                            bool include_loose_layers = false);
[[nodiscard]] Document document_for_artboard(const Document& document, LayerId artboard_id,
                                             bool include_loose_layers = false);
// attach_pdf_source_page for one page of a merged import (an artboard or a page group):
// stamps `source` against the page its exporter derives and files it under the layer's id.
void attach_pdf_page_source(Document& document, LayerId page_layer_id,
                            const std::shared_ptr<const PdfSourcePage>& source);
// The page attach_pdf_page_source stamps against: document_for_artboard or
// document_for_page_group of that layer. Nullopt when the layer is gone.
[[nodiscard]] std::optional<Document> document_for_imported_page(const Document& document, LayerId page_layer_id);

namespace pdf_detail {
// The Qt engine's side of the atomic-write rule: QPdfWriter draws onto device(), a
// sibling temporary file, and commit() replaces the destination only once the whole
// file is on disk and, when `merge_text`, the text-merge pass has rewritten it.
// Destroyed without commit() (a cancel, a throw), the temporary is removed and the
// destination keeps what it held. Declare it before the QPdfWriter and QPainter that
// use device(), so they are gone before the file closes.
class QtPdfOutput {
public:
  // Throws std::runtime_error when the temporary file cannot be created.
  explicit QtPdfOutput(const QString& path);
  [[nodiscard]] QIODevice* device() noexcept { return &file_; }
  // Call once the painter on device() has ended. Runs the post-passes on the temporary
  // (apply_qt_pdf_post_passes) and replaces the destination. Throws std::runtime_error
  // when a write to the temporary failed or the rename does. False, with the destination
  // untouched, only when `groups` has groups and the group pass refused the file: export
  // again without groups.
  [[nodiscard]] bool commit(bool merge_text, const pdf::TransparencyPlan* groups = nullptr);

private:
  // Declared before file_ so the file closes before the temporary is removed.
  AtomicFileReplacement replacement_;
  QFile file_;
};
// The page a document exports to: pixels / PPI inches per axis, exact match, shrunk
// to the 14400 pt cap when larger.
[[nodiscard]] QPageSize document_page_size(const Document& document);
// Page sized from the document (pixels / PPI inches per axis, exact-match size, zero
// margins, the 14400 pt cap) and the device resolution pinned to the document PPI so the
// painter's logical grid is one unit per document pixel. Shared by both export modes.
void configure_document_page(QPdfWriter& writer, const Document& document);
// The editable-layers writer.
void write_editable_pdf_document_file(const Document& document, const QString& path, const PdfExportOptions& options,
                                      std::vector<std::string>* notices);
// The transparency groups of one file Qt's engine writes. A layer or folder that needs a
// blend mode, a group opacity or a soft mask is painted on a page of its own, started
// through `writer` right after the page it belongs to, and `plan` records which pages
// those are and how each group is drawn: what QtPdfOutput::commit hands to
// formats/pdf_transparency_groups.
struct EditablePdfGroups {
  QPdfWriter* writer{nullptr};
  pdf::TransparencyPlan plan{};
  std::uint32_t next_id{1};
};
// The editable walk onto a painter that is already begun on a PDF device: sets the
// window to the document's pixel grid and draws every layer. One page's worth; the
// multi-page writer calls it per page.
// `text_drawn` (optional) is set, never cleared, when a layer went out as real text.
// `groups` (optional) turns transparency groups on: the call adds the page it draws and
// the pages of its groups to the plan, and leaves the painter on the last of them. Null
// keeps to what Qt's engine expresses, flattening the rest.
void paint_editable_document(QPainter& painter, const Document& document, const PdfExportOptions& options,
                             std::vector<std::string>* notices, bool* text_drawn = nullptr,
                             EditablePdfGroups* groups = nullptr);
// Adds the notices `notices` does not hold yet (a null `notices` takes none).
void append_export_notices(std::vector<std::string>* notices, std::vector<std::string> more);
// True when the document's visible content is exactly one pixel layer (no shape, text,
// or second layer anywhere): an editable export of it could only ever be one image, so
// it takes the image writer and its codecs instead of Qt's engine.
[[nodiscard]] bool document_is_single_raster_layer(const Document& document);
// One page for the image writer: the composite encoded per `options` (gray detection,
// JPEG or Flate, an /SMask only when some pixel is not opaque), sized like
// document_page_size. Safe on a worker thread.
[[nodiscard]] pdf::ImagePage encode_page_image(const QImage& composite, double width_points, double height_points,
                                               const PdfExportOptions& options);
// The page an unchanged import writes: the source's bytes, page box, /Rotate, and placement.
[[nodiscard]] pdf::ImagePage source_image_page(const PdfSourcePage& source);
// How many of the document's pixels fall on an inch of its page (document_page_size, so a
// page shrunk to the 14400 pt cap counts its pixels as denser).
[[nodiscard]] double document_page_pixels_per_inch(const Document& document);
// The pixel size an image of `width` x `height` at `pixels_per_inch` takes once downsampled to
// `target_ppi`: unchanged when target_ppi is 0 or the image is not above it.
[[nodiscard]] QSize downsampled_size(int width, int height, double pixels_per_inch, int target_ppi);
// `image` resampled to `size` (Bicubic, alpha premultiplied while it is filtered), RGBA8888.
// Safe on a worker thread.
[[nodiscard]] QImage resampled_page_image(const QImage& image, QSize size);
// The passes over a file Qt just wrote, on the temporary file (QtPdfOutput::commit), never
// on the destination: they rewrite in place. With `merge_text`, the glyph-run merge
// (formats/pdf_text_merge.hpp), so importers see words rather than one object per letter;
// a file that pass cannot handle is left as written. With `groups`, the pages painted for
// transparency groups become those groups (formats/pdf_transparency_groups.hpp); false
// when that pass refuses the file, which is then unusable.
[[nodiscard]] bool apply_qt_pdf_post_passes(const QString& path, bool merge_text,
                                            const pdf::TransparencyPlan* groups);
}  // namespace pdf_detail

}  // namespace patchy::ui
