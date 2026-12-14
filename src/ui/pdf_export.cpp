#include "ui/pdf_export.hpp"

#include "ui/pdf_recognized_text.hpp"
#include "ui/save_progress.hpp"

#include "formats/metadata/metadata_edit.hpp"
#include "core/artboard.hpp"
#include "core/layer.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_tools.hpp"
#include "core/layer_metadata.hpp"
#include "core/vector_shape.hpp"
#include "core/worker_budget.hpp"
#include "core/resample.hpp"
#include "formats/miniz/miniz.h"
#include "formats/jp2_document_io.hpp"
#include "formats/pdf_finish.hpp"
#include "psd/psd_tiff.hpp"
#include "support/translate_noop.hpp"
#include "ui/app_settings.hpp"
#include "ui/background_workers.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/image_document_io.hpp"
#include "ui/print_internal.hpp"
#include "ui/qt_paths.hpp"
#include "ui/ui_profile.hpp"

#include <QBuffer>
#include <QFile>
#include <QByteArray>
#include <QImage>
#include <QImageWriter>
#include <QMarginsF>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRect>
#include <QSizeF>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace patchy::ui {
namespace {

constexpr double kPointsPerInch = 72.0;
// PDF 1.7 (ISO 32000-1, Annex C) caps a page at 14400 units, i.e. 200 inches. A very
// large document at a low PPI would exceed that, so the page shrinks to the cap and the
// image simply prints smaller; the pixels are untouched either way.
constexpr double kMaxPagePoints = 14400.0;

}  // namespace

namespace pdf_detail {

QPageSize document_page_size(const Document& document) {
  const double horizontal_ppi = print_detail::document_horizontal_ppi(document);
  const double vertical_ppi = print_detail::document_vertical_ppi(document);
  double page_width_points = document.width() / horizontal_ppi * kPointsPerInch;
  double page_height_points = document.height() / vertical_ppi * kPointsPerInch;
  if (const double longest = std::max(page_width_points, page_height_points); longest > kMaxPagePoints) {
    const double fit = kMaxPagePoints / longest;
    page_width_points *= fit;
    page_height_points *= fit;
  }
  // QPageSize defaults to FuzzyMatch, which would snap a nearly-Letter page to Letter and
  // change the document's physical size. Exact sizes only.
  return QPageSize(QSizeF(std::max(page_width_points, 1.0), std::max(page_height_points, 1.0)), QPageSize::Point,
                   QString(), QPageSize::ExactMatch);
}

void configure_document_page(QPdfWriter& writer, const Document& document) {
  const double horizontal_ppi = print_detail::document_horizontal_ppi(document);
  writer.setCreator(QStringLiteral("Patchy"));
  if (const auto title = metadata::read_fields(document.file_info()).title; !title.empty()) {
    writer.setTitle(QString::fromStdString(title));
  }
  writer.setPageSize(document_page_size(document));
  writer.setPageMargins(QMarginsF(0.0, 0.0, 0.0, 0.0));
  // The device resolution only sets the painter's logical grid; keeping it at the
  // document's own PPI makes that grid one unit per document pixel.
  writer.setResolution(std::clamp(static_cast<int>(std::lround(horizontal_ppi)), 72, 2400));
}

}  // namespace pdf_detail

namespace {

// Walks the visible tree: `leaves` counts visible non-group layers, `plain` stays true
// while every one of them is a pixel layer an image represents completely.
void count_visible_leaves(const std::vector<Layer>& layers, int& leaves, bool& plain) {
  for (const auto& layer : layers) {
    if (!layer.visible()) {
      continue;
    }
    if (layer.kind() == LayerKind::Group) {
      count_visible_leaves(layer.children(), leaves, plain);
      continue;
    }
    ++leaves;
    if (layer.kind() != LayerKind::Pixel || layer_is_vector_shape(layer) || layer_is_text(layer)) {
      plain = false;
    }
  }
}

// PNG "Up" prediction (every row carries filter type 2) ahead of Flate: scans and flat
// artwork both repeat vertically, and readers already need it for ordinary PDFs.
std::vector<std::uint8_t> flate_with_up_predictor(const std::vector<std::uint8_t>& samples, int width, int height,
                                                  int channels) {
  const auto stride = static_cast<std::size_t>(width) * static_cast<std::size_t>(channels);
  std::vector<std::uint8_t> filtered((stride + 1U) * static_cast<std::size_t>(height));
  for (int y = 0; y < height; ++y) {
    const auto* row = samples.data() + stride * static_cast<std::size_t>(y);
    auto* out = filtered.data() + (stride + 1U) * static_cast<std::size_t>(y);
    *out++ = 2;
    if (y == 0) {
      std::copy(row, row + stride, out);
      continue;
    }
    const auto* above = row - stride;
    for (std::size_t x = 0; x < stride; ++x) {
      out[x] = static_cast<std::uint8_t>(row[x] - above[x]);
    }
  }
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(filtered.size()));
  std::vector<std::uint8_t> compressed(bound);
  if (mz_compress2(compressed.data(), &bound, filtered.data(), static_cast<mz_ulong>(filtered.size()),
                   MZ_DEFAULT_LEVEL) != MZ_OK) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  compressed.resize(bound);
  return compressed;
}

std::string up_predictor_parms(int width, int channels) {
  return "<< /Predictor 12 /Colors " + std::to_string(channels) + " /BitsPerComponent 8 /Columns " +
         std::to_string(width) + " >>";
}

std::vector<std::uint8_t> jpeg_bytes(const QImage& image, int quality) {
  QByteArray encoded;
  QBuffer buffer(&encoded);
  buffer.open(QIODevice::WriteOnly);
  QImageWriter writer(&buffer, "JPEG");
  writer.setQuality(std::clamp(quality, 1, 100));
  writer.setOptimizedWrite(true);
  if (!writer.write(image)) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.constData());
  return std::vector<std::uint8_t>(data, data + encoded.size());
}

// The tightly packed 8-bit samples of a Grayscale8, RGB888 or CMYK8888 image.
std::vector<std::uint8_t> packed_samples(const QImage& image, int channels) {
  const auto row_bytes = static_cast<std::size_t>(image.width()) * static_cast<std::size_t>(channels);
  std::vector<std::uint8_t> samples(row_bytes * static_cast<std::size_t>(image.height()));
  for (int y = 0; y < image.height(); ++y) {
    std::memcpy(samples.data() + static_cast<std::size_t>(y) * row_bytes, image.constScanLine(y), row_bytes);
  }
  return samples;
}

// JPEG 2000 in place of the JPEG `jpeg` that `source` gave at the chosen quality
// (docs/pdf.md, "Image compression"): at least that JPEG's fidelity and never its size.
// CMYK is sized to the JPEG alone: Qt hands its Adobe-style inks back in a form the
// comparison cannot rely on.
std::vector<std::uint8_t> jpeg2000_like_jpeg(const QImage& source, int channels, const std::vector<std::uint8_t>& jpeg) {
  const auto samples = packed_samples(source, channels);
  const jp2::SampleImage image{samples, source.width(), source.height(), channels};
  if (channels != 4) {
    const QImage decoded = QImage::fromData(jpeg.data(), static_cast<int>(jpeg.size()), "JPEG");
    if (decoded.size() == source.size()) {
      const auto reference =
          packed_samples(decoded.convertToFormat(channels == 1 ? QImage::Format_Grayscale8 : QImage::Format_RGB888),
                         channels);
      return jp2::encode_jp2_like_reference(image, reference, jpeg.size());
    }
  }
  return jp2::encode_jp2_at_size(image, jpeg.size());
}

QSizeF document_page_points(const Document& document) {
  return pdf_detail::document_page_size(document).size(QPageSize::Point);
}

// A page's recognized text as the image writer's invisible lines, for a document that
// fills the page as displayed (docs/pdf-searchable-text.md, "From a document").
std::vector<pdf::TextLine> page_text_lines(const Document& document, const PdfExportOptions& options,
                                           QSizeF page_points, int rotate) {
  if (!options.searchable_text) {
    return {};
  }
  const auto lines = recognized_text_lines(document);
  if (lines.empty()) {
    return {};
  }
  return pdf_text_lines(lines,
                        document_to_pdf_page(QSize(document.width(), document.height()), page_points, rotate));
}

// Qt's engine writes the text a page shows as real text and has no invisible text: say so
// once when recognized text that does not show stays behind.
void note_hidden_recognized_text(std::span<const Document* const> pages, const PdfExportOptions& options,
                                 std::vector<std::string>* notices) {
  if (notices == nullptr || !options.searchable_text) {
    return;
  }
  if (std::any_of(pages.begin(), pages.end(),
                  [](const Document* page) { return document_has_hidden_recognized_text(*page); })) {
    notices->push_back("Hidden recognized text was left out: a PDF with editable layers holds only the text it shows");
  }
}

// Flat pages, or editable pages that could only ever be one image: composite on the
// calling thread (the compositor fans out over strips already), encode on workers a few
// pages deep, write in page order.
bool write_image_pages(std::span<const Document* const> pages, const QString& path, const PdfExportOptions& options,
                       const PdfPageProgress& progress) {
  pdf::ImageWriter writer(to_filesystem_path(path));
  if (!pages.empty()) {
    // File Info fields become the PDF's /Info (docs/file-info.md).
    const auto fields = metadata::read_fields(pages.front()->file_info());
    std::string authors;
    for (const auto& author : fields.authors) {
      authors += (authors.empty() ? "" : "; ") + author;
    }
    std::string keywords;
    for (const auto& keyword : fields.keywords) {
      keywords += (keywords.empty() ? "" : "; ") + keyword;
    }
    if (options.cmyk_space != nullptr) {
      writer.set_output_intent(std::make_shared<const std::vector<std::uint8_t>>(options.cmyk_space->profile_bytes()),
                               4, options.cmyk_space->profile_description());
    }
    writer.set_document_info({{"Title", fields.title}, {"Author", authors}, {"Subject", fields.description},
                              {"Keywords", keywords}});
  }
  const int workers = kBackgroundWorkRunsInline ? 1 : max_blocking_fanout_workers(hardware_worker_threads());
  const std::size_t window = workers >= 2 ? static_cast<std::size_t>(std::min(workers, 4)) : 1U;
  std::deque<std::future<pdf::ImagePage>> pending;
  const auto write_oldest = [&] {
    auto page = pending.front().get();
    pending.pop_front();
    const UiProfileScope profile_scope("pdf_export.write_page");
    writer.add_page(page);
  };
  for (std::size_t index = 0; index < pages.size(); ++index) {
    const Document& document = *pages[index];
    const std::string profile_detail = "page=" + std::to_string(index + 1);
    report_save_progress(static_cast<int>(index) + 1, static_cast<int>(pages.size()), SaveProgress::Kind::Pages);
    if (progress && !progress(static_cast<int>(index) + 1, static_cast<int>(pages.size()))) {
      pending.clear();  // each future joins its worker
      writer.abort();
      return false;
    }
    QImage image;
    {
      const UiProfileScope profile_scope("pdf_export.composite", profile_detail);
      image = flat_export_qimage(document, true);
    }
    if (image.isNull()) {
      throw std::runtime_error("The document could not be rendered for PDF export.");
    }
    const QSizeF points = document_page_points(document);
    // A page above the downsampling target is resampled and re-encoded, even when its
    // imported bytes could pass through.
    const QSize page_pixels = pdf_detail::downsampled_size(image.width(), image.height(),
                                                           image.width() * kPointsPerInch / points.width(),
                                                           options.downsample_ppi);
    const bool downsample = page_pixels != image.size();
    if (!downsample && options.keep_original_image_data && options.cmyk_space == nullptr &&
        document_matches_pdf_source(document, image)) {
      // Nothing visible changed since this page came out of a PDF: its own bytes go
      // back, in order behind whatever is still encoding.
      const UiProfileScope profile_scope("pdf_export.pass_through", profile_detail);
      std::promise<pdf::ImagePage> ready;
      auto source_page = pdf_detail::source_image_page(*document.metadata().pdf_source_page);
      source_page.text = page_text_lines(document, options,
                                         QSizeF(source_page.width_points, source_page.height_points),
                                         source_page.rotate);
      ready.set_value(std::move(source_page));
      pending.push_back(ready.get_future());
      if (pending.size() >= window) {
        write_oldest();
      }
      continue;
    }
    // The lines are read here, on the thread that owns the document; only the encode moves.
    auto text = page_text_lines(document, options, points, 0);
    if (window < 2U) {
      const UiProfileScope profile_scope("pdf_export.encode", profile_detail);
      if (downsample) {
        image = pdf_detail::resampled_page_image(image, page_pixels);
      }
      auto page = pdf_detail::encode_page_image(image, points.width(), points.height(), options);
      page.text = std::move(text);
      writer.add_page(page);
      continue;
    }
    pending.push_back(launch_async([image = std::move(image), points, options, text = std::move(text), downsample,
                                    page_pixels]() mutable {
      const UiProfileScope profile_scope("pdf_export.encode");
      if (downsample) {
        image = pdf_detail::resampled_page_image(image, page_pixels);
      }
      auto page = pdf_detail::encode_page_image(image, points.width(), points.height(), options);
      page.text = std::move(text);
      return page;
    }));
    if (pending.size() >= window) {
      write_oldest();
    }
  }
  while (!pending.empty()) {
    write_oldest();
  }
  const UiProfileScope profile_scope("pdf_export.finish");
  writer.finish();
  return true;
}

}  // namespace

std::span<const PdfImageQualityPreset> pdf_image_quality_presets() {
  static constexpr std::array<PdfImageQualityPreset, 4> kPresets{{
      {"lossless", true, 90},
      {"high", false, 90},
      {"medium", false, 75},
      {"low", false, 50},
  }};
  return kPresets;
}

bool apply_pdf_image_quality(const QString& id, PdfExportOptions& options) {
  for (const auto& preset : pdf_image_quality_presets()) {
    if (id == QLatin1String(preset.id)) {
      options.lossless = preset.lossless;
      options.jpeg_quality = preset.jpeg_quality;
      options.jpeg2000 = false;
      return true;
    }
  }
  return false;
}

QString pdf_image_quality_id(bool lossless, int jpeg_quality) {
  if (lossless) {
    return QStringLiteral("lossless");
  }
  const PdfImageQualityPreset* nearest = nullptr;
  for (const auto& preset : pdf_image_quality_presets()) {
    if (preset.lossless) {
      continue;
    }
    if (nearest == nullptr ||
        std::abs(preset.jpeg_quality - jpeg_quality) < std::abs(nearest->jpeg_quality - jpeg_quality)) {
      nearest = &preset;
    }
  }
  return QLatin1String(nearest->id);
}

QString stored_pdf_image_quality_id() {
  const auto settings = app_settings();
  const auto stored = settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString();
  PdfExportOptions probe;
  if (apply_pdf_image_quality(stored, probe)) {
    return stored;
  }
  return QLatin1String(kDefaultPdfImageQualityId);
}

void store_pdf_image_quality_id(const QString& id) {
  PdfExportOptions probe;
  if (!apply_pdf_image_quality(id, probe)) {
    return;
  }
  auto settings = app_settings();
  settings.setValue(QStringLiteral("saveOptions/pdfImageQuality"), id);
  // Builds before the presets read only this bool.
  settings.setValue(QStringLiteral("saveOptions/pdfLossless"), probe.lossless);
}

std::span<const char* const> pdf_image_compression_ids() {
  static constexpr std::array<const char*, 3> kIds{kPdfCompressionZipId, kPdfCompressionJpegId,
                                                   kPdfCompressionJpeg2000Id};
  return kIds;
}

std::span<const char* const> pdf_image_level_ids() {
  static constexpr std::array<const char*, 3> kIds{"high", "medium", "low"};
  return kIds;
}

bool apply_pdf_image_compression(const QString& compression, const QString& level, PdfExportOptions& options) {
  if (compression == QLatin1String(kPdfCompressionZipId)) {
    return apply_pdf_image_quality(QStringLiteral("lossless"), options);
  }
  const bool jpeg2000 = compression == QLatin1String(kPdfCompressionJpeg2000Id);
  if (!jpeg2000 && compression != QLatin1String(kPdfCompressionJpegId)) {
    return false;
  }
  const auto& levels = pdf_image_level_ids();
  if (std::none_of(levels.begin(), levels.end(), [&](const char* id) { return level == QLatin1String(id); })) {
    return false;
  }
  if (!apply_pdf_image_quality(level, options)) {
    return false;
  }
  options.jpeg2000 = jpeg2000;
  return true;
}

QString pdf_image_compression_id(const PdfExportOptions& options) {
  return QLatin1String(options.lossless ? kPdfCompressionZipId
                       : options.jpeg2000 ? kPdfCompressionJpeg2000Id
                                          : kPdfCompressionJpegId);
}

QString pdf_image_level_id(const PdfExportOptions& options) {
  return options.lossless ? QString::fromLatin1(kDefaultPdfImageQualityId)
                          : pdf_image_quality_id(false, options.jpeg_quality);
}

QString stored_pdf_image_compression_id() {
  const auto quality = stored_pdf_image_quality_id();
  if (quality == QLatin1String("lossless")) {
    return QLatin1String(kPdfCompressionZipId);
  }
  const auto stored = app_settings().value(QStringLiteral("saveOptions/pdfImageCompression")).toString();
  return QLatin1String(stored == QLatin1String(kPdfCompressionJpeg2000Id) ? kPdfCompressionJpeg2000Id
                                                                          : kPdfCompressionJpegId);
}

QString stored_pdf_image_level_id() {
  const auto quality = stored_pdf_image_quality_id();
  return quality == QLatin1String("lossless") ? QString::fromLatin1(kDefaultPdfImageQualityId) : quality;
}

void store_pdf_image_compression(const QString& compression, const QString& level) {
  PdfExportOptions probe;
  if (!apply_pdf_image_compression(compression, level, probe)) {
    return;
  }
  store_pdf_image_quality_id(pdf_image_quality_id(probe.lossless, probe.jpeg_quality));
  // Absent means JPEG; with "lossless" stored it says nothing at all.
  auto settings = app_settings();
  if (probe.jpeg2000) {
    settings.setValue(QStringLiteral("saveOptions/pdfImageCompression"), compression);
  } else {
    settings.remove(QStringLiteral("saveOptions/pdfImageCompression"));
  }
}

std::span<const PdfPreset> pdf_presets() {
  // Patchy's own three: everything at full resolution for print, 300 ppi for everyday use
  // (a sharp print, a smaller scan), and 150 ppi at medium quality for mail and screens.
  static constexpr std::array<PdfPreset, 3> kPresets{{
      {"print", 0, "high"},
      {"standard", 300, "high"},
      {"smallest", 150, "medium"},
  }};
  return kPresets;
}

bool apply_pdf_preset(const QString& id, PdfExportOptions& options) {
  for (const auto& preset : pdf_presets()) {
    if (id == QLatin1String(preset.id)) {
      PdfExportOptions updated = options;
      if (!apply_pdf_image_quality(QLatin1String(preset.image_quality_id), updated)) {
        return false;
      }
      updated.downsample_ppi = preset.downsample_ppi;
      options = std::move(updated);
      return true;
    }
  }
  return false;
}

QString stored_pdf_preset_id() {
  const auto settings = app_settings();
  const auto stored = settings.value(QStringLiteral("saveOptions/pdfPreset")).toString();
  PdfExportOptions probe;
  if (stored == QLatin1String(kCustomPdfPresetId) || apply_pdf_preset(stored, probe)) {
    return stored;
  }
  // Before presets there was only the image quality: a choice other than the default stays.
  const auto quality = settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString();
  if (apply_pdf_image_quality(quality, probe) && quality != QLatin1String(kDefaultPdfImageQualityId)) {
    return QLatin1String(kCustomPdfPresetId);
  }
  return QLatin1String(kDefaultPdfPresetId);
}

void store_pdf_preset_id(const QString& id) {
  PdfExportOptions probe;
  if (id != QLatin1String(kCustomPdfPresetId) && !apply_pdf_preset(id, probe)) {
    return;
  }
  app_settings().setValue(QStringLiteral("saveOptions/pdfPreset"), id);
}

std::span<const int> pdf_downsample_choices() {
  static constexpr std::array<int, 7> kChoices{0, 600, 300, 200, 150, 96, 72};
  return kChoices;
}

int stored_pdf_downsample_ppi() {
  const int stored = app_settings().value(QStringLiteral("saveOptions/pdfDownsamplePpi"), 0).toInt();
  const auto choices = pdf_downsample_choices();
  return std::find(choices.begin(), choices.end(), stored) != choices.end() ? stored : 0;
}

void store_pdf_downsample_ppi(int ppi) {
  const auto choices = pdf_downsample_choices();
  if (std::find(choices.begin(), choices.end(), ppi) != choices.end()) {
    app_settings().setValue(QStringLiteral("saveOptions/pdfDownsamplePpi"), ppi);
  }
}

std::uint64_t pdf_composite_hash(const QImage& composite) {
  const QImage rgba =
      composite.format() == QImage::Format_RGBA8888 ? composite : composite.convertToFormat(QImage::Format_RGBA8888);
  const std::uint64_t seed =
      (static_cast<std::uint64_t>(static_cast<std::uint32_t>(rgba.width())) << 32U) |
      static_cast<std::uint64_t>(static_cast<std::uint32_t>(rgba.height()));
  const auto row_bytes = static_cast<std::size_t>(rgba.width()) * 4U;
  if (static_cast<std::size_t>(rgba.bytesPerLine()) == row_bytes) {
    return hash_pixel_bytes({rgba.constBits(), row_bytes * static_cast<std::size_t>(rgba.height())}, seed);
  }
  std::uint64_t hash = seed;  // padded rows: chain the rows so the padding never counts
  for (int y = 0; y < rgba.height(); ++y) {
    hash = hash_pixel_bytes({rgba.constScanLine(y), row_bytes}, hash);
  }
  return hash;
}

std::shared_ptr<const PdfSourcePage> stamped_pdf_source_page(const Document& document,
                                                             const std::shared_ptr<const PdfSourcePage>& source) {
  if (source == nullptr || source->image_bytes == nullptr || source->image_bytes->empty()) {
    return nullptr;
  }
  const QImage composite = flat_export_qimage(document, true);
  if (composite.isNull()) {
    return nullptr;
  }
  auto stamped = std::make_shared<PdfSourcePage>(*source);  // the byte payloads stay shared
  stamped->document_width = document.width();
  stamped->document_height = document.height();
  stamped->horizontal_ppi = document.print_settings().horizontal_ppi;
  stamped->vertical_ppi = document.print_settings().vertical_ppi;
  stamped->composite_hash = pdf_composite_hash(composite);
  stamped->composite_hash_valid = true;
  return stamped;
}

void attach_pdf_source_page(Document& document, const std::shared_ptr<const PdfSourcePage>& source) {
  if (auto stamped = stamped_pdf_source_page(std::as_const(document), source); stamped != nullptr) {
    document.metadata().pdf_source_page = std::move(stamped);
  }
}

bool document_matches_pdf_source(const Document& document, const QImage& composite) {
  const auto& source = document.metadata().pdf_source_page;
  if (source == nullptr || !source->composite_hash_valid || source->image_bytes == nullptr ||
      source->image_bytes->empty()) {
    return false;
  }
  // A changed resolution changes the page the pixels stand for even when they do not change.
  if (document.width() != source->document_width || document.height() != source->document_height ||
      document.print_settings().horizontal_ppi != source->horizontal_ppi ||
      document.print_settings().vertical_ppi != source->vertical_ppi) {
    return false;
  }
  return pdf_composite_hash(composite) == source->composite_hash;
}

namespace pdf_detail {

pdf::ImagePage source_image_page(const PdfSourcePage& source) {
  pdf::ImagePage page;
  page.width_points = source.page_width_points;
  page.height_points = source.page_height_points;
  page.rotate = source.rotate;
  page.image_matrix = source.image_matrix;
  page.image.bytes = *source.image_bytes;
  page.image.filter = source.filter;
  page.image.color_space = source.icc_profile != nullptr ? std::string() : source.color_space;
  page.image.decode = source.decode;
  page.image.bits_per_component = source.bits_per_component;
  page.image.width = source.image_width;
  page.image.height = source.image_height;
  page.image.icc_profile = source.icc_profile;
  page.image.icc_components = source.icc_components;
  return page;
}

double document_page_pixels_per_inch(const Document& document) {
  const double points = document_page_size(document).size(QPageSize::Point).width();
  return points > 0.0 ? document.width() * kPointsPerInch / points : 0.0;
}

QSize downsampled_size(int width, int height, double pixels_per_inch, int target_ppi) {
  // Half a pixel per inch of slack, so a 300.2 ppi document is not resampled to 300.
  if (target_ppi <= 0 || pixels_per_inch <= target_ppi + 0.5 || width <= 0 || height <= 0) {
    return QSize(width, height);
  }
  const double scale = target_ppi / pixels_per_inch;
  return QSize(std::max(1, static_cast<int>(std::lround(width * scale))),
               std::max(1, static_cast<int>(std::lround(height * scale))));
}

QImage resampled_page_image(const QImage& image, QSize size) {
  if (image.isNull() || size == image.size() || size.isEmpty()) {
    return image;
  }
  const PixelBuffer pixels = pixels_from_image_rgba(image);
  const QImage resized =
      display_qimage_from_pixel_buffer(resample_pixels(pixels, size.width(), size.height(), ResampleMethod::Bicubic));
  return resized.format() == QImage::Format_RGBA8888 ? resized : resized.convertToFormat(QImage::Format_RGBA8888);
}

bool document_is_single_raster_layer(const Document& document) {
  int leaves = 0;
  bool plain = true;
  count_visible_leaves(document.layers(), leaves, plain);
  return leaves == 1 && plain;
}

pdf::ImagePage encode_page_image(const QImage& composite, double width_points, double height_points,
                                 const PdfExportOptions& options) {
  const QImage rgba =
      composite.format() == QImage::Format_RGBA8888 ? composite : composite.convertToFormat(QImage::Format_RGBA8888);
  const int width = rgba.width();
  const int height = rgba.height();
  if (width <= 0 || height <= 0) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  // One pass decides both questions. A fully transparent pixel has no colour to speak
  // of, so it never makes a gray page RGB. A CMYK page stays CMYK even when gray: the
  // profile decides how a gray prints.
  const bool cmyk = options.cmyk_space != nullptr;
  bool gray = options.auto_grayscale && !cmyk;
  bool opaque = true;
  for (int y = 0; y < height && (gray || opaque); ++y) {
    const auto* row = rgba.constScanLine(y);
    for (int x = 0; x < width; ++x) {
      const auto* pixel = row + static_cast<std::size_t>(x) * 4U;
      if (pixel[3] != 255U) {
        opaque = false;
        if (pixel[3] == 0U) {
          continue;
        }
      }
      if (pixel[0] != pixel[1] || pixel[1] != pixel[2]) {
        gray = false;
      }
    }
  }
  const int channels = cmyk ? 4 : gray ? 1 : 3;
  pdf::ImagePage page;
  page.width_points = width_points;
  page.height_points = height_points;
  page.image.width = width;
  page.image.height = height;
  page.image.bits_per_component = 8;
  page.image.color_space = gray ? "/DeviceGray" : "/DeviceRGB";

  if (cmyk) {
    std::vector<std::uint8_t> straight(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
    for (int y = 0; y < height; ++y) {
      std::memcpy(straight.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4U,
                  rgba.constScanLine(y), static_cast<std::size_t>(width) * 4U);
    }
    auto inks = options.cmyk_space->separate_rgba8(straight, SeparationOptions{options.cmyk_black_ink_only});
    page.image.icc_profile = std::make_shared<const std::vector<std::uint8_t>>(options.cmyk_space->profile_bytes());
    page.image.icc_components = 4;
    if (options.lossless) {
      page.image.bytes = flate_with_up_predictor(inks, width, height, 4);
      page.image.filter = "FlateDecode";
      page.image.decode_parms = up_predictor_parms(width, 4);
    } else {
      QImage source(width, height, QImage::Format_CMYK8888);
      for (int y = 0; y < height; ++y) {
        std::memcpy(source.scanLine(y), inks.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4U,
                    static_cast<std::size_t>(width) * 4U);
      }
      page.image.bytes = jpeg_bytes(source, options.jpeg_quality);
      if (options.jpeg2000) {
        page.image.bytes = jpeg2000_like_jpeg(source, 4, page.image.bytes);
        page.image.filter = "JPXDecode";
      } else {
        page.image.filter = "DCTDecode";
        // Qt writes Adobe-style CMYK JPEG, which stores every ink inverted.
        page.image.decode = "[1 0 1 0 1 0 1 0]";
      }
    }
  } else if (options.lossless) {
    std::vector<std::uint8_t> samples(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) *
                                      static_cast<std::size_t>(channels));
    auto* out = samples.data();
    for (int y = 0; y < height; ++y) {
      const auto* row = rgba.constScanLine(y);
      for (int x = 0; x < width; ++x) {
        const auto* pixel = row + static_cast<std::size_t>(x) * 4U;
        *out++ = pixel[0];
        if (!gray) {
          *out++ = pixel[1];
          *out++ = pixel[2];
        }
      }
    }
    page.image.bytes = flate_with_up_predictor(samples, width, height, channels);
    page.image.filter = "FlateDecode";
    page.image.decode_parms = up_predictor_parms(width, channels);
  } else {
    QImage source(width, height, gray ? QImage::Format_Grayscale8 : QImage::Format_RGB888);
    for (int y = 0; y < height; ++y) {
      const auto* row = rgba.constScanLine(y);
      auto* out = source.scanLine(y);
      for (int x = 0; x < width; ++x) {
        const auto* pixel = row + static_cast<std::size_t>(x) * 4U;
        *out++ = pixel[0];
        if (!gray) {
          *out++ = pixel[1];
          *out++ = pixel[2];
        }
      }
    }
    page.image.bytes = jpeg_bytes(source, options.jpeg_quality);
    page.image.filter = "DCTDecode";
    if (options.jpeg2000) {
      page.image.bytes = jpeg2000_like_jpeg(source, channels, page.image.bytes);
      page.image.filter = "JPXDecode";
    }
  }

  if (!opaque) {
    std::vector<std::uint8_t> alpha(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    auto* out = alpha.data();
    for (int y = 0; y < height; ++y) {
      const auto* row = rgba.constScanLine(y);
      for (int x = 0; x < width; ++x) {
        *out++ = row[static_cast<std::size_t>(x) * 4U + 3U];
      }
    }
    pdf::ImageStream mask;
    mask.width = width;
    mask.height = height;
    mask.bytes = flate_with_up_predictor(alpha, width, height, 1);
    mask.filter = "FlateDecode";
    mask.decode_parms = up_predictor_parms(width, 1);
    page.soft_mask = std::move(mask);
  }
  return page;
}

}  // namespace pdf_detail

namespace {

// The finishing pass (docs/pdf.md, "Finishing pass"; formats/pdf_finish.hpp): `write` makes
// the file at the path it is given, and when the options keep layers for reopening or set an
// open password that file is written to a reserved temporary beside `path`, finished there and
// only then renamed over `path`, so an existing file is never replaced by a half-done one and
// a protected file never appears unprotected at `path`. `layered_source` is the document a
// one-page PDF of a whole canvas shows, else null. Returns what `write` returns.
bool write_finished(const QString& path, const PdfExportOptions& options, const Document* layered_source,
                    std::vector<std::string>* notices, const std::function<bool(const QString&)>& write) {
  std::optional<psd::PhotoshopPdfLayers> layers;
  if (options.photoshop_layers) {
    if (layered_source == nullptr) {
      if (notices != nullptr) {
        notices->push_back(PATCHY_TRANSLATE_NOOP(
            "QObject", "Layers for reopening are kept only in a PDF of one page of the whole canvas, so this PDF "
                       "has none."));
      }
    } else {
      try {
        const UiProfileScope profile_scope("pdf_export.photoshop_layers");
        psd::LayeredTiffWriteOptions layer_options;
        layer_options.progress = [](int done, int total, const std::string& label) {
          report_save_progress(done, total, SaveProgress::Kind::Layers, QString::fromStdString(label));
        };
        layers = psd::photoshop_pdf_layers(*layered_source, layer_options);
      } catch (const std::runtime_error& error) {
        if (notices != nullptr) {
          notices->push_back(error.what());
        }
      }
    }
  }
  pdf::FinishOptions finish;
  finish.photoshop_layers = layers.has_value() ? &*layers : nullptr;
  if (!options.open_password.isEmpty()) {
    // Revision 6 wants the password prepared (SASLprep); NFKC is its normalization step.
    finish.open_password = options.open_password.normalized(QString::NormalizationForm_KC).toUtf8().toStdString();
  }
  if (!pdf::finish_needed(finish)) {
    return write(path);
  }
  constexpr const char* kWriteFailed = "The PDF file could not be written.";
  AtomicFileReplacement target(to_filesystem_path(path));
  if (!write(to_qstring(target.temporary_path()))) {
    return false;  // `target` removes the temporary; the destination keeps what it held
  }
  const UiProfileScope profile_scope("pdf_export.finish_pass");
  QFile written(to_qstring(target.temporary_path()));
  if (!written.open(QIODevice::ReadOnly)) {
    throw std::runtime_error(kWriteFailed);
  }
  const QByteArray unfinished = written.readAll();
  written.close();
  const auto finished = pdf::finish_pdf(
      std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(unfinished.constData()),
                                    static_cast<std::size_t>(unfinished.size())),
      finish);
  write_file_bytes_atomically(target.temporary_path(), finished, kWriteFailed, kWriteFailed);
  target.commit(kWriteFailed);
  return true;
}

bool write_multipage_pdf_file_unfinished(std::span<const Document* const> requested_pages, const QString& path,
                                         const PdfExportOptions& options, std::vector<std::string>* notices,
                                         const PdfPageProgress& progress);

}  // namespace

void write_pdf_document_file(const Document& document, const QString& path, const PdfExportOptions& options,
                             std::vector<std::string>* notices) {
  if (document.width() <= 0 || document.height() <= 0) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  if ((options.pages == PdfPageSource::Artboards && document_has_artboards(document)) ||
      (options.pages == PdfPageSource::Groups && document_has_page_groups(document))) {
    // Photoshop's Artboards to PDF, or a page per top-level group: each page its own size.
    const Document* single = &document;
    static_cast<void>(write_multipage_pdf_file(std::span<const Document* const>(&single, 1), path, options, notices));
    return;
  }
  static_cast<void>(write_finished(path, options, &document, notices, [&](const QString& target) {
    if (options.editable_layers && !pdf_detail::document_is_single_raster_layer(document)) {
      const Document* editable_page = &document;
      note_hidden_recognized_text(std::span<const Document* const>(&editable_page, 1), options, notices);
      pdf_detail::write_editable_pdf_document_file(document, target, options, notices);
      return true;
    }
    const Document* page = &document;
    return write_image_pages(std::span<const Document* const>(&page, 1), target, options, {});
  }));
}

bool write_multipage_pdf_file(std::span<const Document* const> requested_pages, const QString& path,
                              const PdfExportOptions& options, std::vector<std::string>* notices,
                              const PdfPageProgress& progress) {
  // Only a single document that stays one page of its whole canvas can carry its layers.
  const Document* layered_source = nullptr;
  if (requested_pages.size() == 1U && requested_pages.front() != nullptr) {
    const Document& only = *requested_pages.front();
    const bool expands = (options.pages == PdfPageSource::Artboards && document_has_artboards(only)) ||
                         (options.pages == PdfPageSource::Groups && document_has_page_groups(only));
    if (!expands) {
      layered_source = &only;
    }
  }
  return write_finished(path, options, layered_source, notices, [&](const QString& target) {
    return write_multipage_pdf_file_unfinished(requested_pages, target, options, notices, progress);
  });
}

namespace {

bool write_multipage_pdf_file_unfinished(std::span<const Document* const> requested_pages, const QString& path,
                                         const PdfExportOptions& options, std::vector<std::string>* notices,
                                         const PdfPageProgress& progress) {
  if (requested_pages.empty()) {
    throw std::runtime_error("There are no pages to export.");
  }
  for (const auto* page : requested_pages) {
    if (page == nullptr || page->width() <= 0 || page->height() <= 0) {
      throw std::runtime_error("The document could not be rendered for PDF export.");
    }
  }
  // A document with artboards stands for its artboards (or, with Groups, one with groups
  // for its groups), one page each.
  const auto expands = [&options](const Document& page) {
    return (options.pages == PdfPageSource::Artboards && document_has_artboards(page)) ||
           (options.pages == PdfPageSource::Groups && document_has_page_groups(page));
  };
  std::vector<Document> artboard_pages;
  std::vector<const Document*> expanded;
  if (std::any_of(requested_pages.begin(), requested_pages.end(),
                  [&](const Document* page) { return expands(*page); })) {
    std::vector<std::pair<std::size_t, std::size_t>> spans;  // [first, end) in artboard_pages, or SIZE_MAX
    for (const auto* page : requested_pages) {
      if (!expands(*page)) {
        spans.emplace_back(SIZE_MAX, 0);
        continue;
      }
      const auto first = artboard_pages.size();
      for (auto& derived : options.pages == PdfPageSource::Groups
                               ? documents_for_top_level_groups(*page, options.include_ungrouped_layers,
                                                                options.include_hidden_groups)
                               : documents_for_artboards(*page)) {
        artboard_pages.push_back(std::move(derived));
      }
      // Every artboard hidden: the document is one page of its canvas, like Save As.
      spans.emplace_back(artboard_pages.size() == first ? SIZE_MAX : first, artboard_pages.size());
    }
    for (std::size_t index = 0; index < requested_pages.size(); ++index) {
      if (spans[index].first == SIZE_MAX) {
        expanded.push_back(requested_pages[index]);
        continue;
      }
      for (auto page = spans[index].first; page < spans[index].second; ++page) {
        expanded.push_back(&artboard_pages[page]);
      }
    }
    if (expanded.empty()) {
      throw std::runtime_error("There are no pages to export.");
    }
  }
  const std::span<const Document* const> pages =
      expanded.empty() ? requested_pages : std::span<const Document* const>(expanded);
  // Qt's engine is needed only when some page holds a real vector or text object (or
  // several layers that should stay separate images). One writer makes one file, so a
  // single such page sends every page that way.
  const bool needs_qt_engine =
      options.editable_layers && std::any_of(pages.begin(), pages.end(), [](const Document* page) {
        return !pdf_detail::document_is_single_raster_layer(*page);
      });
  if (!needs_qt_engine) {
    return write_image_pages(pages, path, options, progress);
  }
  note_hidden_recognized_text(pages, options, notices);

  // With transparency groups first (docs/pdf-editable-export.md); should the pass over
  // Qt's file ever refuse it, once more under the flatten rules, which need no pass.
  for (const bool with_groups : {options.transparency_groups, false}) {
    std::vector<std::string> attempt_notices;
    pdf_detail::QtPdfOutput output(path);
    QPdfWriter writer(output.device());
    // The device resolution is fixed for the whole file (it only sets the painter's
    // logical grid), so it comes from page 1; every page maps its own pixel grid onto
    // its own sheet through the window/viewport pair below.
    pdf_detail::configure_document_page(writer, *pages.front());

    QPainter painter;
    if (!painter.begin(&writer)) {
      throw std::runtime_error("The PDF file could not be opened for writing.");
    }
    bool text_drawn = false;
    pdf_detail::EditablePdfGroups groups{&writer};
    for (std::size_t index = 0; index < pages.size(); ++index) {
      const Document& document = *pages[index];
      const std::string profile_detail = "page=" + std::to_string(index + 1);
      const UiProfileScope page_scope("pdf_export.page", profile_detail);
      report_save_progress(static_cast<int>(index) + 1, static_cast<int>(pages.size()), SaveProgress::Kind::Pages);
      if (progress && !progress(static_cast<int>(index) + 1, static_cast<int>(pages.size()))) {
        painter.end();
        return false;  // `output` removes the partial temporary; the destination is untouched
      }
      if (index > 0) {
        // A size set right before newPage() applies to the page it starts.
        const UiProfileScope profile_scope("pdf_export.new_page", profile_detail);
        writer.setPageSize(pdf_detail::document_page_size(document));
        if (!writer.newPage()) {
          painter.end();
          throw std::runtime_error("The PDF file could not start a new page.");
        }
      }
      painter.save();
      painter.setViewport(writer.pageLayout().paintRectPixels(writer.resolution()));
      painter.setWindow(QRect(0, 0, document.width(), document.height()));
      // The pages of this page's groups follow it, in its size.
      pdf_detail::paint_editable_document(painter, document, options, &attempt_notices, &text_drawn,
                                          with_groups ? &groups : nullptr);
      painter.restore();
    }
    {
      const UiProfileScope profile_scope("pdf_export.finish");
      painter.end();
    }
    if (output.commit(text_drawn, with_groups ? &groups.plan : nullptr)) {
      pdf_detail::append_export_notices(notices, std::move(attempt_notices));
      return true;
    }
  }
  throw std::runtime_error("The PDF file could not be written.");
}

// True when the artboard's children cover the whole page with opaque pixels, so its
// background could never show: one visible, fully opaque pixel layer over the page.
bool artboard_paper_is_hidden(const Layer& artboard, std::int32_t width, std::int32_t height) {
  for (const auto& child : artboard.children()) {
    if (!child.visible() || child.kind() != LayerKind::Pixel || child.opacity() < 1.0F || child.fill_opacity() < 1.0F ||
        child.blend_mode() != BlendMode::Normal || child.mask().has_value() || child.vector_mask() != nullptr ||
        !child.layer_style().empty()) {
      continue;
    }
    const auto bounds = child.bounds();
    if (bounds.x > 0 || bounds.y > 0 || bounds.x + bounds.width < width || bounds.y + bounds.height < height) {
      continue;
    }
    const auto& pixels = child.pixels();
    if (pixels.format().channels < 4) {
      return true;
    }
    if (pixels.format().bit_depth != BitDepth::UInt8) {
      continue;
    }
    bool opaque = true;
    for (std::int32_t y = std::max(0, -bounds.y); opaque && y < std::min(pixels.height(), height - bounds.y); ++y) {
      const auto row = pixels.row(y);
      for (std::int32_t x = std::max(0, -bounds.x); x < std::min(pixels.width(), width - bounds.x); ++x) {
        if (row[static_cast<std::size_t>(x) * 4U + 3U] != 255U) {
          opaque = false;
          break;
        }
      }
    }
    if (opaque) {
      return true;
    }
  }
  return false;
}

}  // namespace

Document document_for_artboard(const Document& document, LayerId artboard_id, bool include_loose_layers) {
  Document page = document;
  auto& layers = page.layers();
  std::optional<Rect> rect;
  // Keep only what the page shows: copying and cropping every other artboard per page
  // would make a long document's export quadratic.
  std::erase_if(layers, [&](const Layer& layer) {
    if (layer_is_artboard(layer)) {
      if (layer.id() == artboard_id) {
        rect = layer.artboard()->rect;
        return false;
      }
      return true;
    }
    return !include_loose_layers || !layer.visible();
  });
  if (!rect.has_value()) {
    return page;
  }
  page.metadata().pdf_source_page.reset();
  if (const auto found = document.metadata().pdf_page_source_pages.find(artboard_id);
      found != document.metadata().pdf_page_source_pages.end()) {
    page.metadata().pdf_source_page = found->second;
  }
  page.metadata().pdf_page_source_pages.clear();
  static_cast<void>(crop_document(page, *rect, EditColor{0, 0, 0, 0}));
  for (auto& layer : layers) {
    if (!layer_is_artboard(std::as_const(layer))) {
      continue;
    }
    auto artboard = *std::as_const(layer).artboard();
    if (artboard.background != ArtboardBackground::Transparent &&
        artboard_paper_is_hidden(std::as_const(layer), page.width(), page.height())) {
      artboard.background = ArtboardBackground::Transparent;
      layer.set_artboard(artboard);
    }
    // A Transparent, plain artboard is just its children on this page: unwrap it so a
    // page that is one image stays one image (the image writer and its pass-through).
    if (artboard.background == ArtboardBackground::Transparent && layers.size() == 1U && layer.opacity() >= 1.0F &&
        layer.fill_opacity() >= 1.0F &&
        (layer.blend_mode() == BlendMode::Normal || layer.blend_mode() == BlendMode::PassThrough) &&
        !std::as_const(layer).mask().has_value() && std::as_const(layer).vector_mask() == nullptr &&
        std::as_const(layer).layer_style().empty() && layer.visible()) {
      auto children = std::move(layer.children());
      layers = std::move(children);
      break;
    }
  }
  convert_artboards_to_plain_groups(page);
  if (const auto default_layer = default_non_group_layer_id(std::as_const(page).layers()); default_layer.has_value()) {
    page.set_active_layer(*default_layer);
  }
  return page;
}

std::vector<Document> documents_for_artboards(const Document& document, bool include_loose_layers) {
  std::vector<Document> pages;
  for (const auto* artboard : document_artboards(document)) {
    if (artboard->visible()) {
      pages.push_back(document_for_artboard(document, artboard->id(), include_loose_layers));
    }
  }
  return pages;
}

void attach_pdf_page_source(Document& document, LayerId page_layer_id,
                            const std::shared_ptr<const PdfSourcePage>& source) {
  const auto page = document_for_imported_page(std::as_const(document), page_layer_id);
  if (!page.has_value()) {
    return;
  }
  if (auto stamped = stamped_pdf_source_page(*page, source); stamped != nullptr) {
    document.metadata().pdf_page_source_pages[page_layer_id] = std::move(stamped);
  }
}

std::optional<Document> document_for_imported_page(const Document& document, LayerId page_layer_id) {
  const auto* layer = document.find_layer(page_layer_id);
  if (layer == nullptr) {
    return std::nullopt;
  }
  return layer_is_artboard(*layer) ? document_for_artboard(document, page_layer_id)
                                   : document_for_page_group(document, page_layer_id);
}

QString pdf_page_source_token(PdfPageSource source) {
  switch (source) {
    case PdfPageSource::Canvas:
      return QStringLiteral("canvas");
    case PdfPageSource::Groups:
      return QStringLiteral("groups");
    case PdfPageSource::Artboards:
      break;
  }
  return QStringLiteral("artboards");
}

std::optional<PdfPageSource> pdf_page_source_from_token(const QString& token) {
  if (token == QStringLiteral("canvas")) {
    return PdfPageSource::Canvas;
  }
  if (token == QStringLiteral("artboards")) {
    return PdfPageSource::Artboards;
  }
  if (token == QStringLiteral("groups")) {
    return PdfPageSource::Groups;
  }
  return std::nullopt;
}

bool document_has_page_groups(const Document& document) noexcept {
  return std::any_of(document.layers().begin(), document.layers().end(), [](const Layer& layer) {
    return layer.kind() == LayerKind::Group && !layer.artboard().has_value() &&
           !layer_is_recognized_text_group(layer);
  });
}

bool document_has_imported_page_groups(const Document& document) noexcept {
  return std::any_of(document.layers().begin(), document.layers().end(), [](const Layer& layer) {
    return layer.kind() == LayerKind::Group && layer.metadata().contains(kLayerMetadataPdfPageRect);
  });
}

Document document_for_page_group(const Document& document, LayerId group_id, bool include_ungrouped_layers) {
  Document page = document;
  auto& layers = page.layers();
  std::optional<Rect> page_rect;
  // Keep only what the page shows (copying every other page per page would make a long
  // document's export quadratic).
  std::erase_if(layers, [&](const Layer& layer) {
    if (layer.id() == group_id) {
      return false;
    }
    // Recognized text over the whole canvas is not a page: it rides along like a layer
    // in no group.
    return !(include_ungrouped_layers &&
             (layer.kind() != LayerKind::Group || layer_is_recognized_text_group(layer)) && layer.visible());
  });
  for (auto& layer : layers) {
    if (layer.id() != group_id) {
      continue;
    }
    layer.set_visible(true);  // a hidden page is still a page
    if (const auto found = std::as_const(layer).metadata().find(kLayerMetadataPdfPageRect);
        found != std::as_const(layer).metadata().end()) {
      const auto parts = QString::fromStdString(found->second).split(QLatin1Char(','));
      std::array<int, 4> values{};
      bool valid = parts.size() == 4;
      for (qsizetype index = 0; valid && index < 4; ++index) {
        values[static_cast<std::size_t>(index)] = parts[index].toInt(&valid);
      }
      if (valid && values[2] > 0 && values[3] > 0) {
        page_rect = Rect{values[0], values[1], values[2], values[3]};
      }
    }
  }
  page.metadata().pdf_source_page.reset();
  if (const auto found = document.metadata().pdf_page_source_pages.find(group_id);
      found != document.metadata().pdf_page_source_pages.end()) {
    page.metadata().pdf_source_page = found->second;
  }
  page.metadata().pdf_page_source_pages.clear();
  if (page_rect.has_value() && !(*page_rect == Rect::from_size(page.width(), page.height()))) {
    static_cast<void>(crop_document(page, *page_rect, EditColor{0, 0, 0, 0}));
  }
  // An imported page folder holding one layer is just that layer on this page: unwrap it
  // so a page that is one image stays one image (the image writer and its pass-through).
  if (page_rect.has_value() && layers.size() == 1U && layers.front().kind() == LayerKind::Group &&
      layers.front().children().size() == 1U) {
    const auto& group = std::as_const(layers.front());
    if (!group.artboard().has_value() && group.opacity() >= 1.0F && group.fill_opacity() >= 1.0F &&
        (group.blend_mode() == BlendMode::Normal || group.blend_mode() == BlendMode::PassThrough) &&
        !group.mask().has_value() && group.vector_mask() == nullptr && group.layer_style().empty()) {
      auto children = std::move(layers.front().children());
      layers = std::move(children);
      layers.front().set_visible(true);
    }
  }
  convert_artboards_to_plain_groups(page);
  if (const auto default_layer = default_non_group_layer_id(std::as_const(page).layers()); default_layer.has_value()) {
    page.set_active_layer(*default_layer);
  }
  return page;
}

std::vector<Document> documents_for_top_level_groups(const Document& document, bool include_ungrouped_layers,
                                                     bool include_hidden_groups) {
  std::vector<Document> pages;
  const auto& layers = document.layers();
  for (std::size_t index = layers.size(); index-- > 0;) {
    const Layer& group = layers[index];
    if (group.kind() != LayerKind::Group || group.artboard().has_value() || layer_is_recognized_text_group(group) ||
        (!group.visible() && !include_hidden_groups)) {
      continue;
    }
    pages.push_back(document_for_page_group(document, group.id(), include_ungrouped_layers));
  }
  return pages;
}

}  // namespace patchy::ui
