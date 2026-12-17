#include "ui/pdf_import.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/image_sequence_dialog.hpp"
#include "ui/memory_info.hpp"
#include "ui/ocr_controls.hpp"
#include "ui/ocr_recognition.hpp"
#include "ui/pdf_export.hpp"
#include "ui/theme_qss.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui/ui_profile.hpp"

#include "core/gray_conversion.hpp"
#include "core/pixel_depth.hpp"
#include "formats/pdf_content.hpp"
#include "formats/pdf_document_io.hpp"

#include "ui/background_workers.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QFile>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QIntValidator>
#include <QMessageBox>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPixmap>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QRect>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSize>
#include <QSizeF>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The real PDF importer, built only where the optional Qt PDF add-on is present (see
// pdf_import_stub.cpp for the other half). Qt PDF wraps PDFium; Patchy only ever renders
// pages to images, so nothing here interprets PDF vector content.

namespace patchy::ui {
namespace {

constexpr double kPointsPerInch = 72.0;
constexpr int kMinResolutionPpi = 12;
constexpr int kMaxResolutionPpi = 1200;
// One page at 1200 ppi on a large sheet would allocate gigabytes, so the render size is
// capped per axis and the effective resolution drops to match (reported as a notice).
constexpr int kMaxRenderedPagePixels = 20000;
constexpr int kThumbnailHeight = 96;
// A merged canvas ("Layers in one document", "Artboards in one document") from this many
// pixels on is slow to open and edit, and the Import PDF dialog says so before the import:
// every full refresh composites the whole canvas and the view keeps a frame of it (eight
// 29 x 44 inch scans at 300 ppi as artboards are 1,048 Mpx, a 4 GB frame).
constexpr double kHugeMergedCanvasPixels = 250.0e6;
// Set on a page-list row whose thumbnail has not been rendered yet.
constexpr int kThumbnailPendingRole = Qt::UserRole + 1;
// A Pages-list row's rendered page (QImage, transparent where the page paints nothing), kept so
// the White page background check can redraw its icon without rendering the page again.
constexpr int kPageThumbnailImageRole = Qt::UserRole + 2;

// What PDFium reads between two points of a page, for text whose font carries no Unicode
// table (pdf::UnmappedTextSpan). It knows Adobe's CJK character collections, which is how
// the viewer finds and copies such text; the editable reader does not, so it asks here.
// QPdfDocument maps a point with the top-left corner as its origin; the span is in the
// page's own units with y up.
std::string pdf_text_between(QPdfDocument& pdf, int page, const pdf::UnmappedTextSpan& span) {
  const double height = pdf.pagePointSize(page).height();
  const auto selection = pdf.getSelection(page, QPointF(span.first[0], height - span.first[1]),
                                          QPointF(span.last[0], height - span.last[1]));
  return selection.text().toStdString();
}

QString settings_key(const char* leaf) {
  return QStringLiteral("imports/pdf") + QLatin1String(leaf);
}

// imports/pdfColorMode tokens; permanent.
PdfImportColorMode color_mode_from_token(const QString& token) {
  if (token == QStringLiteral("grayscale")) {
    return PdfImportColorMode::Grayscale;
  }
  if (token == QStringLiteral("cmyk")) {
    return PdfImportColorMode::Cmyk;
  }
  if (token == QStringLiteral("palette")) {
    return PdfImportColorMode::Palette;
  }
  return PdfImportColorMode::Rgb;
}

BitDepth bit_depth_from_bits(int bits) {
  return bits == 16 ? BitDepth::UInt16 : bits == 32 ? BitDepth::Float32 : BitDepth::UInt8;
}

QPdfDocumentRenderOptions render_options(const PdfImportOptions& options) {
  QPdfDocumentRenderOptions render;
  QPdfDocumentRenderOptions::RenderFlags flags = QPdfDocumentRenderOptions::RenderFlag::None;
  if (options.annotations) {
    flags |= QPdfDocumentRenderOptions::RenderFlag::Annotations;
  }
  if (!options.anti_alias) {
    flags |= QPdfDocumentRenderOptions::RenderFlag::TextAliased;
    flags |= QPdfDocumentRenderOptions::RenderFlag::ImageAliased;
    flags |= QPdfDocumentRenderOptions::RenderFlag::PathAliased;
  }
  render.setRenderFlags(flags);
  return render;
}

// Page size in device pixels at the requested resolution, clamped so one huge page cannot
// exhaust memory. Returns an invalid size when the page has no usable size.
QSize rendered_page_size(QSizeF page_points, int resolution_ppi, bool* clamped) {
  if (page_points.width() <= 0.0 || page_points.height() <= 0.0) {
    return {};
  }
  double width = page_points.width() / kPointsPerInch * resolution_ppi;
  double height = page_points.height() / kPointsPerInch * resolution_ppi;
  if (const double longest = std::max(width, height); longest > kMaxRenderedPagePixels) {
    const double fit = kMaxRenderedPagePixels / longest;
    width *= fit;
    height *= fit;
    if (clamped != nullptr) {
      *clamped = true;
    }
  }
  return {std::max(1, static_cast<int>(std::lround(width))), std::max(1, static_cast<int>(std::lround(height)))};
}

// Drops a uniform border of one color. Qt PDF exposes no crop box selection, so trimming
// to the content happens after rendering. The comparison keeps alpha, because PDFium
// renders onto a TRANSPARENT page: a vector PDF with no painted background imports with a
// transparent border, and a scanned page imports with its own white one. Both trim.
QImage trimmed_to_content(const QImage& page) {
  if (page.isNull()) {
    return page;
  }
  const QImage source = page.convertToFormat(QImage::Format_ARGB32);
  const QRgb border = source.pixel(0, 0);
  int left = source.width();
  int right = -1;
  int top = source.height();
  int bottom = -1;
  for (int y = 0; y < source.height(); ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(source.constScanLine(y));
    for (int x = 0; x < source.width(); ++x) {
      if (row[x] == border) {
        continue;
      }
      left = std::min(left, x);
      right = std::max(right, x);
      top = std::min(top, y);
      bottom = std::max(bottom, y);
    }
  }
  if (right < left || bottom < top) {
    return page;  // a blank page: keep it whole rather than collapsing it to nothing
  }
  return page.copy(QRect(QPoint(left, top), QPoint(right, bottom)));
}

// The paper under a page: PDFium leaves everything the PDF does not paint transparent.
QImage on_white_page(const QImage& page) {
  if (page.isNull() || !page.hasAlphaChannel()) {
    return page;
  }
  QImage paper(page.size(), QImage::Format_RGB32);
  paper.fill(Qt::white);  // color-literal-ok: the PDF page's paper, not chrome
  QPainter painter(&paper);
  painter.drawImage(0, 0, page);
  painter.end();
  return paper;
}

// The Grayscale mode for rendered pages: the same weights as the editable reader's
// (core/gray_conversion.hpp), alpha untouched, still an RGB image.
QImage grayed(const QImage& page) {
  if (page.isNull()) {
    return page;
  }
  QImage gray = page.convertToFormat(page.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
  for (int y = 0; y < gray.height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(gray.scanLine(y));
    for (int x = 0; x < gray.width(); ++x) {
      const QRgb pixel = row[x];
      // ARGB32 is not premultiplied, so the color channels convert on their own.
      const int value = gray_from_rgb(static_cast<std::uint8_t>(qRed(pixel)), static_cast<std::uint8_t>(qGreen(pixel)),
                                      static_cast<std::uint8_t>(qBlue(pixel)));
      row[x] = qRgba(value, value, value, qAlpha(pixel));
    }
  }
  return gray;
}

// An Images-list thumbnail of a picture with transparency: the picture over the transparency
// checkerboard (its own two squares, the same in both themes), so a soft-masked image reads
// as transparent instead of blending into the list's background. Opaque in, same out.
QImage over_transparency_checkerboard(const QImage& image) {
  if (image.isNull() || !image.hasAlphaChannel()) {
    return image;
  }
  constexpr int kSquare = 8;
  QImage backed(image.size(), QImage::Format_RGB32);
  for (int y = 0; y < backed.height(); ++y) {
    auto* row = reinterpret_cast<QRgb*>(backed.scanLine(y));
    for (int x = 0; x < backed.width(); ++x) {
      const bool dark = (x / kSquare + y / kSquare) % 2 == 0;
      row[x] = (dark ? checkerboard_dark_square() : checkerboard_light_square()).rgb();
    }
  }
  QPainter painter(&backed);
  painter.drawImage(0, 0, image);
  painter.end();
  return backed;
}

// A Pages-list icon (#852): PDFium renders the page onto transparency, so dark text on it
// vanished into a dark list. On white when the page will be (White page background), else over
// the transparency checkerboard, as the import will open it. The selected row shows it as it is,
// as the Images list does: every row starts selected, and Qt washes a selected icon.
QIcon page_thumbnail_icon(const QImage& page, bool on_white) {
  QImage backed;
  if (on_white) {
    backed = QImage(page.size(), QImage::Format_RGB32);
    backed.fill(Qt::white);  // color-literal-ok: the page's paper, not chrome
    QPainter painter(&backed);
    painter.drawImage(0, 0, page);
    painter.end();
  } else {
    backed = over_transparency_checkerboard(page);
  }
  const QPixmap pixmap = QPixmap::fromImage(backed);
  QIcon icon(pixmap);
  icon.addPixmap(pixmap, QIcon::Selected);
  return icon;
}

// A page's original image can stand in for gray pixels only when it is gray itself.
bool source_page_is_gray(const PdfSourcePage& source) {
  return source.color_space == "/DeviceGray" || (source.icc_profile != nullptr && source.icc_components == 1);
}

QString error_message(QPdfDocument::Error error, const QString& file_name) {
  switch (error) {
    case QPdfDocument::Error::IncorrectPassword:
      return QObject::tr("%1 is password protected.").arg(file_name);
    case QPdfDocument::Error::FileNotFound:
      return QObject::tr("%1 could not be found.").arg(file_name);
    case QPdfDocument::Error::InvalidFileFormat:
      return QObject::tr("%1 is not a readable PDF file.").arg(file_name);
    case QPdfDocument::Error::UnsupportedSecurityScheme:
      return QObject::tr("%1 uses a security scheme Patchy cannot open.").arg(file_name);
    case QPdfDocument::Error::DataNotYetAvailable:
      return QObject::tr("%1 is still loading.").arg(file_name);
    case QPdfDocument::Error::None:
    case QPdfDocument::Error::Unknown:
      break;
  }
  return QObject::tr("%1 could not be opened.").arg(file_name);
}

// Opens the document, asking for a password (up to three tries) when it is encrypted.
// A null parent means the non-interactive path: a wrong or missing password just fails.
// The password that worked lands in *accepted_password so the editable importer can
// derive its own keys from the same secret.
QPdfDocument::Error open_pdf(QPdfDocument& document, const QString& path, const QString& password, QWidget* parent,
                             QString* accepted_password = nullptr) {
  if (!password.isEmpty()) {
    document.setPassword(password);
  }
  auto error = document.load(path);
  if (error == QPdfDocument::Error::None && accepted_password != nullptr) {
    *accepted_password = password;
  }
  if (error != QPdfDocument::Error::IncorrectPassword || parent == nullptr) {
    return error;
  }
  for (int attempt = 0; attempt < 3 && error == QPdfDocument::Error::IncorrectPassword; ++attempt) {
    bool accepted = false;
    const auto entered = QInputDialog::getText(parent, QObject::tr("Open PDF"),
                                               QObject::tr("Password for %1:").arg(QFileInfo(path).fileName()),
                                               QLineEdit::Password, QString(), &accepted);
    if (!accepted) {
      return QPdfDocument::Error::IncorrectPassword;
    }
    document.setPassword(entered);
    error = document.load(path);
    if (error == QPdfDocument::Error::None && accepted_password != nullptr) {
      *accepted_password = entered;
    }
  }
  return error;
}

std::string scanned_pages_notice(int count) {
  return QObject::tr("%n scanned page(s) had nothing to keep editable and were imported as flattened images.",
                     nullptr, count)
      .toStdString();
}

QString rasterized_pages_notice(int resolution_ppi) {
  return QObject::tr("PDF content was rasterized at %1 ppi; text and vectors are pixels now.").arg(resolution_ppi);
}

// One page in two steps, so an interactive import can overlap them: PDFium's render
// (about half a second for a 17 Mpx JPEG 2000 scan; single-threaded behind Qt PDF's
// global lock, so two pages can never render at once), then everything that only needs
// the pixels: the trim, and for separate documents the conversion and the pass-through
// capture, which can run while the NEXT page renders.
struct RenderedPage {
  QImage image;                      // kept only for the layers-in-one-document target
  std::optional<Document> document;  // separate documents: built where the pixels are hot
  std::shared_ptr<const PdfSourcePage> source;
};

struct RenderJob {
  int page{0};
  QSize size;
  QString title;
};

QImage render_page_image(QPdfDocument& pdf, const RenderJob& job, const QPdfDocumentRenderOptions& render) {
  const std::string profile_detail = "page=" + std::to_string(job.page + 1);
  const UiProfileScope profile_scope("pdf_import.render", profile_detail);
  return pdf.render(job.page, job.size, render);
}

// `reader_mutex` serializes the probe: a PageReader is one thread at a time, and two
// finishing steps can overlap when a render is quicker than the conversion before it.
RenderedPage finish_rendered_page(QImage image, const RenderJob& job, const PdfImportOptions& options,
                                  int resolution_ppi, const pdf::PageReader* reader, bool capture_source,
                                  std::mutex& reader_mutex) {
  const std::string profile_detail = "page=" + std::to_string(job.page + 1);
  RenderedPage result;
  result.image = std::move(image);
  if (options.white_background && options.merge != PdfPagesMerge::Artboards) {
    result.image = on_white_page(result.image);
  }
  const bool grayscale = options.color_mode == PdfImportColorMode::Grayscale;
  if (grayscale) {
    result.image = grayed(result.image);
  }
  bool trimmed = false;
  if (options.trim_to_bounding_box) {
    const UiProfileScope profile_scope("pdf_import.trim", profile_detail);
    const QSize before = result.image.size();
    result.image = trimmed_to_content(result.image);
    trimmed = result.image.size() != before;
  }
  // The page's own image can stand in for these pixels only if they ARE the page:
  // nothing trimmed away, and no annotation drawn over the image.
  if (capture_source && reader != nullptr && !trimmed) {
    const UiProfileScope profile_scope("pdf_import.probe", profile_detail);
    const std::lock_guard<std::mutex> lock(reader_mutex);
    const auto probe = reader->probe_page(job.page);
    if (!(options.annotations && probe.has_annotations) &&
        !(grayscale && probe.source_page != nullptr && !source_page_is_gray(*probe.source_page))) {
      result.source = probe.source_page;
    }
  }
  if (options.separate_documents) {
    const UiProfileScope profile_scope("pdf_import.to_document", profile_detail);
    Document document = document_from_qimage(result.image, job.title.toStdString());
    document.print_settings().horizontal_ppi = resolution_ppi;
    document.print_settings().vertical_ppi = resolution_ppi;
    attach_pdf_source_page(document, result.source);
    result.document = std::move(document);
    result.image = QImage();  // 70 MB a page: never hold the frame and the document both
  }
  return result;
}

std::optional<PdfImportResult> render_pages(QPdfDocument& pdf, const PdfImportOptions& options,
                                            const QString& file_name, QString* error,
                                            const pdf::PageReader* reader) {
  std::vector<int> pages = options.pages;
  if (pages.empty()) {
    pages.push_back(0);
  }
  const int resolution_ppi = std::clamp(options.resolution_ppi, kMinResolutionPpi, kMaxResolutionPpi);
  const auto render = render_options(options);

  bool clamped = false;
  std::vector<RenderJob> jobs;
  std::vector<int> job_positions;  // 1-based position in the selection, for progress
  int selection_position = 0;
  for (const int page : pages) {
    ++selection_position;
    if (page < 0 || page >= pdf.pageCount()) {
      continue;
    }
    const QSize size = rendered_page_size(pdf.pagePointSize(page), resolution_ppi, &clamped);
    if (!size.isValid()) {
      continue;
    }
    jobs.push_back({page, size, QObject::tr("Page %1").arg(page + 1)});
    job_positions.push_back(selection_position);
  }
  // Original image data only makes sense for a document that is one page.
  const bool capture_source = options.separate_documents || jobs.size() == 1U;
  // A caller that reports progress is interactive: the work goes to workers and this
  // thread pumps events, so the progress dialog paints and Cancel answers mid-page. The
  // non-interactive load may itself be on a worker, where pumping would be wrong.
  const bool pump = static_cast<bool>(options.progress) && !kBackgroundWorkRunsInline &&
                    QCoreApplication::instance() != nullptr &&
                    QThread::currentThread() == QCoreApplication::instance()->thread();
  std::mutex reader_mutex;
  const auto start_render = [&](std::size_t index) {
    return launch_async([&pdf, &render, job = jobs[index]] { return render_page_image(pdf, job, render); });
  };
  const auto start_finish = [&](std::size_t index, QImage image) {
    return launch_async([&options, &reader_mutex, reader, resolution_ppi, capture_source, job = jobs[index],
                         image = std::move(image)]() mutable {
      return finish_rendered_page(std::move(image), job, options, resolution_ppi, reader, capture_source,
                                  reader_mutex);
    });
  };
  const auto pump_until_ready = [](const auto& future) {
    while (future.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready) {
      QApplication::processEvents(QEventLoop::AllEvents, 15);
    }
  };

  std::vector<QImage> frames;
  QStringList layer_names;
  std::vector<std::shared_ptr<const PdfSourcePage>> sources;
  PdfImportResult result;
  int page_count = 0;
  // Files a finished page where its target wants it, in page order.
  const auto take = [&](std::size_t index, RenderedPage rendered) {
    ++page_count;
    if (options.separate_documents) {
      // Photoshop's behavior: every page is its own document at its own size. The
      // caller opens one session per entry, page 1 first.
      if (page_count == 1) {
        result.document = std::move(*rendered.document);
        result.document_title = jobs[index].title;
      } else {
        result.extra_documents.push_back({std::move(*rendered.document), jobs[index].title});
      }
    } else {
      frames.push_back(std::move(rendered.image));
      layer_names.push_back(jobs[index].title);
      sources.push_back(std::move(rendered.source));
    }
  };

  bool stopped = false;
  std::optional<std::size_t> failed_index;
  std::future<QImage> ahead;  // the render of the page the loop reaches next
  std::deque<std::pair<std::size_t, std::future<RenderedPage>>> finishing;
  const auto take_oldest = [&] {
    pump_until_ready(finishing.front().second);
    const auto index = finishing.front().first;
    auto rendered = finishing.front().second.get();
    finishing.pop_front();
    take(index, std::move(rendered));
  };
  for (std::size_t index = 0; index < jobs.size(); ++index) {
    if (options.progress && !options.progress(job_positions[index], static_cast<int>(pages.size()))) {
      stopped = true;
      break;
    }
    if (!pump) {
      QImage image = render_page_image(pdf, jobs[index], render);
      if (image.isNull()) {
        failed_index = index;
        break;
      }
      take(index, finish_rendered_page(std::move(image), jobs[index], options, resolution_ppi, reader,
                                       capture_source, reader_mutex));
      continue;
    }
    if (!ahead.valid()) {
      ahead = start_render(index);
    }
    pump_until_ready(ahead);
    QImage image = ahead.get();
    if (image.isNull()) {
      failed_index = index;
      break;
    }
    if (index + 1U < jobs.size()) {
      ahead = start_render(index + 1U);  // PDFium moves on while this page is converted
    }
    finishing.emplace_back(index, start_finish(index, std::move(image)));
    // At most two pages of pixels in flight besides the one rendering.
    while (finishing.size() > 1U) {
      take_oldest();
    }
  }
  if (ahead.valid()) {
    ahead.wait();  // a read-ahead nobody will take (Cancel, a failed page): finish before `pdf` goes away
  }
  while (!finishing.empty()) {
    take_oldest();
  }
  if (failed_index.has_value()) {
    if (error != nullptr) {
      *error = QObject::tr("Page %1 of %2 could not be rendered.").arg(jobs[*failed_index].page + 1).arg(file_name);
    }
    return std::nullopt;
  }
  if (page_count == 0) {
    if (error != nullptr) {
      *error = QObject::tr("%1 has no pages Patchy could render.").arg(file_name);
    }
    return std::nullopt;
  }

  if (!options.separate_documents) {
    auto document = document_from_frames(std::move(frames), layer_names);
    if (!document.has_value()) {
      if (error != nullptr) {
        *error = QObject::tr("%1 could not be turned into a document.").arg(file_name);
      }
      return std::nullopt;
    }
    document->print_settings().horizontal_ppi = resolution_ppi;
    document->print_settings().vertical_ppi = resolution_ppi;
    if (sources.size() == 1U) {
      attach_pdf_source_page(*document, sources.front());
    }
    result.document = std::move(*document);
  }

  result.color_mode = options.color_mode;
  result.bit_depth = options.bit_depth;
  result.merge = options.merge;
  result.white_background = options.white_background;
  // Each of these says what a choice in the dialog did: status bar only (#849).
  const auto restate = [&result](const QString& note) {
    result.notices.push_back(note.toStdString());
    result.answered_notices.push_back(result.notices.back());
  };
  restate(rasterized_pages_notice(resolution_ppi));
  if (page_count > 1 && options.merge == PdfPagesMerge::Artboards) {
    restate(QObject::tr("%1 pages became artboards.").arg(page_count));
  } else if (page_count > 1 && options.merge == PdfPagesMerge::Layers) {
    restate(QObject::tr("%1 pages imported as folders; only the first starts visible.").arg(page_count));
  } else if (page_count > 1 && options.separate_documents) {
    restate(QObject::tr("%1 pages opened as separate documents.").arg(page_count));
  } else if (page_count > 1) {
    restate(QObject::tr("%1 pages imported as layers; only the first starts visible.").arg(page_count));
  } else if (pdf.pageCount() > 1) {
    restate(QObject::tr("Only page 1 of %1 was imported.").arg(pdf.pageCount()));
  }
  if (!options.annotations) {
    restate(QObject::tr("Annotations were not drawn."));
  }
  if (options.trim_to_bounding_box) {
    restate(QObject::tr("Pages were trimmed to their content."));
  }
  if (clamped) {
    result.notices.push_back(
        QObject::tr("A page was too large to render at %1 ppi and was scaled down.").arg(resolution_ppi).toStdString());
  }
  if (stopped) {
    result.notices.push_back(QObject::tr("Import stopped after %1 of %2 pages.")
                                 .arg(page_count)
                                 .arg(static_cast<int>(pages.size()))
                                 .toStdString());
  }
  return result;
}

}  // namespace

bool pdf_import_is_available() {
  return true;
}

std::optional<PdfImportResult> load_pdf_document(const QString& path, const PdfImportOptions& options,
                                                 const QString& password, QString* error) {
  const auto file_name = QFileInfo(path).fileName();
  QPdfDocument pdf;
  if (const auto status = open_pdf(pdf, path, password, nullptr); status != QPdfDocument::Error::None) {
    if (error != nullptr) {
      *error = error_message(status, file_name);
    }
    return std::nullopt;
  }
  // The reader only adds the original image data for a later PDF export; a file Patchy's
  // own parser cannot open still renders through PDFium.
  std::unique_ptr<pdf::PageReader> reader;
  if (QFile file(path); file.open(QIODevice::ReadOnly)) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::max<qint64>(0, file.size())));
    const qint64 read = file.read(reinterpret_cast<char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(std::max<qint64>(0, read)));
    try {
      reader = std::make_unique<pdf::PageReader>(std::move(bytes), password.toStdString());
    } catch (const std::exception&) {
      reader.reset();
    }
  }
  return render_pages(pdf, options, file_name, error, reader.get());
}

bool load_pdf_for_viewing(QWidget* parent, QPdfDocument& document, const QString& path,
                          QString* accepted_password) {
  if (const auto status = open_pdf(document, path, QString(), parent, accepted_password);
      status != QPdfDocument::Error::None) {
    QMessageBox box(QMessageBox::Warning, QObject::tr("Open PDF"), error_message(status, QFileInfo(path).fileName()),
                    QMessageBox::Ok, parent);
    box.setObjectName(QStringLiteral("pdfOpenFailedMessageBox"));
    exec_dialog(box);
    return false;
  }
  return true;
}

std::optional<PdfImportResult> run_pdf_import_dialog(QWidget* parent, const QString& path,
                                                     const PdfImportDialogStart& start) {
  const auto file_name = QFileInfo(path).fileName();
  QPdfDocument pdf;
  QString accepted_password;
  if (const auto status = open_pdf(pdf, path, start.password, parent, &accepted_password);
      status != QPdfDocument::Error::None) {
    QMessageBox box(QMessageBox::Warning, QObject::tr("Open PDF"), error_message(status, file_name), QMessageBox::Ok,
                    parent);
    box.setObjectName(QStringLiteral("pdfOpenFailedMessageBox"));
    exec_dialog(box);
    return std::nullopt;
  }

  auto settings = app_settings();
  PdfImportOptions options;
  options.resolution_ppi = std::clamp(settings.value(settings_key("Resolution"), options.resolution_ppi).toInt(),
                                      kMinResolutionPpi, kMaxResolutionPpi);
  options.annotations = settings.value(settings_key("Annotations"), options.annotations).toBool();
  options.anti_alias = settings.value(settings_key("AntiAlias"), options.anti_alias).toBool();
  options.trim_to_bounding_box = settings.value(settings_key("TrimToContent"), options.trim_to_bounding_box).toBool();
  const auto stored_pages_target = settings.value(settings_key("PagesTarget"), QStringLiteral("documents")).toString();
  options.separate_documents = stored_pages_target != QStringLiteral("layers");
  options.white_background = settings.value(settings_key("WhiteBackground"), options.white_background).toBool();
  const bool stored_reverse_order = settings.value(settings_key("ReverseOrder"), false).toBool();
  const auto stored_color_mode = settings.value(settings_key("ColorMode"), QStringLiteral("rgb")).toString();
  const int stored_bit_depth = settings.value(settings_key("BitDepth"), 8).toInt();

  // One reader for the whole import: the Images list, the editable pages, the scan probe,
  // and the original image data of flattened pages all come from it, so the file is parsed
  // once instead of once per page. It opens when first needed (the Images choice, or the
  // import itself). A file Patchy's own parser cannot open still imports its pages through
  // PDFium, just without any of those.
  std::unique_ptr<pdf::PageReader> reader;
  QString reader_failure;
  bool reader_opened = false;
  const auto open_reader_once = [&] {
    if (reader_opened) {
      return;
    }
    reader_opened = true;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      const auto read_started = std::chrono::steady_clock::now();
      std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::max<qint64>(0, file.size())));
      const qint64 read = file.read(reinterpret_cast<char*>(bytes.data()), static_cast<qint64>(bytes.size()));
      bytes.resize(static_cast<std::size_t>(std::max<qint64>(0, read)));
      log_ui_profile("pdf_import.read_file",
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - read_started).count());
      try {
        const UiProfileScope profile_scope("pdf_import.open_reader");
        reader = std::make_unique<pdf::PageReader>(std::move(bytes), accepted_password.toStdString());
      } catch (const std::exception& exception) {
        reader_failure = QString::fromUtf8(exception.what());
        if (reader_failure == QStringLiteral("This PDF is password protected.")) {
          reader_failure = QObject::tr("This PDF is password protected.");
        }
      }
    } else {
      reader_failure = file.errorString();
    }
  };

  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("pdfImportDialog"));
  dialog.setWindowTitle(QObject::tr("Import PDF - %1").arg(file_name));
  dialog.resize(620, 460);
  auto* layout = new QVBoxLayout(&dialog);

  // What to take from the file (GitHub issue 777): its pages, the default and everything
  // below, or the images embedded in it, each opened as a document of its own.
  auto* pages_radio = new QRadioButton(QObject::tr("Pages"), &dialog);
  pages_radio->setObjectName(QStringLiteral("pdfImportPagesRadio"));
  pages_radio->setChecked(true);
  auto* images_radio = new QRadioButton(QObject::tr("Images"), &dialog);
  images_radio->setObjectName(QStringLiteral("pdfImportImagesRadio"));
  auto* kind_row = new QHBoxLayout();
  kind_row->addWidget(pages_radio);
  kind_row->addWidget(images_radio);
  kind_row->addStretch(1);
  layout->addLayout(kind_row);
  if (start.pages_only) {
    pages_radio->hide();
    images_radio->hide();
  }

  auto* body = new QHBoxLayout();
  auto* pages_list = new QListWidget(&dialog);
  pages_list->setObjectName(QStringLiteral("pdfImportPagesList"));
  pages_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
  pages_list->setIconSize(QSize(kThumbnailHeight, kThumbnailHeight));
  // Thumbnails render at a fixed small size regardless of the chosen import resolution:
  // this is a page picker, not a preview of output quality. Every one is a PDFium page
  // render, so none happens before the dialog shows: each row starts with a blank icon
  // of the right shape (the text never shifts) and a zero timer fills them in one per
  // tick, rows on screen first, until the dialog closes.
  const auto thumbnail_size = [&pdf](int page) {
    const QSizeF page_points = pdf.pagePointSize(page);
    if (!(page_points.height() > 0.0) || !(page_points.width() > 0.0)) {
      return QSize();
    }
    const double aspect = page_points.width() / page_points.height();
    return aspect >= 1.0
               ? QSize(kThumbnailHeight, std::max(1, static_cast<int>(std::lround(kThumbnailHeight / aspect))))
               : QSize(std::max(1, static_cast<int>(std::lround(kThumbnailHeight * aspect))), kThumbnailHeight);
  };
  for (int page = 0; page < pdf.pageCount(); ++page) {
    auto* item = new QListWidgetItem(QObject::tr("Page %1").arg(page + 1), pages_list);
    if (const QSize size = thumbnail_size(page); size.isValid()) {
      QPixmap blank(size);
      blank.fill(Qt::transparent);
      item->setIcon(QIcon(blank));
      item->setData(kThumbnailPendingRole, true);
    }
  }
  // Follows the White page background check, created further down (#852).
  bool page_thumbnails_on_white = options.white_background;
  auto* thumbnail_timer = new QTimer(&dialog);
  thumbnail_timer->setObjectName(QStringLiteral("pdfImportThumbnailTimer"));
  thumbnail_timer->setInterval(0);
  QObject::connect(thumbnail_timer, &QTimer::timeout, &dialog,
                   [&pdf, &page_thumbnails_on_white, pages_list, thumbnail_timer, thumbnail_size] {
    const QRect viewport = pages_list->viewport()->rect();
    QListWidgetItem* next = nullptr;
    for (int row = 0; row < pages_list->count(); ++row) {
      auto* item = pages_list->item(row);
      if (!item->data(kThumbnailPendingRole).toBool()) {
        continue;
      }
      if (next == nullptr) {
        next = item;  // nothing pending on screen: keep going in page order
      }
      if (pages_list->visualItemRect(item).intersects(viewport)) {
        next = item;
        break;
      }
    }
    if (next == nullptr) {
      thumbnail_timer->stop();
      return;
    }
    next->setData(kThumbnailPendingRole, false);
    const int page = pages_list->row(next);
    const UiProfileScope profile_scope("pdf_import.thumbnail");
    const QImage thumbnail = pdf.render(page, thumbnail_size(page));
    if (!thumbnail.isNull()) {
      next->setData(kPageThumbnailImageRole, thumbnail);
      next->setIcon(page_thumbnail_icon(thumbnail, page_thumbnails_on_white));
    }
  });
  // The import renders through the same QPdfDocument from a worker: no thumbnail may
  // start once the dialog is on its way out.
  QObject::connect(&dialog, &QDialog::finished, thumbnail_timer, &QTimer::stop);
  thumbnail_timer->start();
  if (pages_list->count() > 0) {
    // Every page starts selected: importing a PDF usually means all of it, and one click
    // narrows the choice. The viewer's Edit... puts the keyboard on the page it showed
    // (the current row, in view) without narrowing the selection: a plain setCurrentRow
    // would select that row alone.
    pages_list->selectAll();
    int current_row = 0;
    for (const int page : start.pages) {
      if (pages_list->item(page) != nullptr) {
        current_row = page;
        break;
      }
    }
    pages_list->setCurrentRow(current_row, QItemSelectionModel::NoUpdate);
    pages_list->scrollToItem(pages_list->item(current_row));
  }
  // Never narrower than its rows (thumbnail and "Page N", measured with the list's own
  // font and style) plus the scroll bar. The list is the row's stretch item, and a box
  // layout hands a stretch item its bare minimum as soon as the column beside it asks for
  // more than there is: without this the thumbnails were cut to a sliver (local-050).
  const int page_rows_width = pages_list->sizeHintForColumn(0);  // polishes the list first
  pages_list->setMinimumWidth(page_rows_width + 2 * pages_list->frameWidth() +
                              pages_list->verticalScrollBar()->sizeHint().width());
  // The Images list takes the page list's place; it is filled the first time Images is
  // chosen, because listing the images walks every page of the file.
  auto* images_list = new QListWidget(&dialog);
  images_list->setObjectName(QStringLiteral("pdfImportImagesList"));
  images_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
  images_list->setIconSize(QSize(kThumbnailHeight, kThumbnailHeight));
  auto* lists = new QStackedWidget(&dialog);
  lists->setObjectName(QStringLiteral("pdfImportLists"));
  lists->addWidget(pages_list);
  lists->addWidget(images_list);
  body->addWidget(lists, 1);

  // The options column keeps its width when the page options are hidden for Images.
  auto* side_panel = new QWidget(&dialog);
  side_panel->setObjectName(QStringLiteral("pdfImportSidePanel"));
  auto* side = new QVBoxLayout(side_panel);
  side->setContentsMargins(0, 0, 0, 0);
  auto* select_all = new QPushButton(QObject::tr("Select All Pages"), &dialog);
  select_all->setObjectName(QStringLiteral("pdfImportSelectAllButton"));
  QObject::connect(select_all, &QPushButton::clicked, &dialog, [lists] {
    if (auto* list = qobject_cast<QListWidget*>(lists->currentWidget()); list != nullptr) {
      list->selectAll();
    }
  });
  side->addWidget(select_all);

  // Everything that shapes imported PAGES; hidden while Images is chosen, where an image
  // opens exactly as the file stores it.
  auto* page_options = new QWidget(&dialog);
  page_options->setObjectName(QStringLiteral("pdfImportPageOptions"));
  auto* page_options_layout = new QVBoxLayout(page_options);
  page_options_layout->setContentsMargins(0, 0, 0, 0);

  auto* form = new QFormLayout();
  form->setHorizontalSpacing(10);
  form->setVerticalSpacing(8);
  // Editable is the default: shapes stay shapes and text stays text, which is what
  // an image editor's import is FOR. Flatten remains for scanned pages and for
  // content the vector reader cannot model (it also serves as the automatic
  // fallback when editable import fails).
  auto* mode = new QComboBox(&dialog);
  mode->setObjectName(QStringLiteral("pdfImportModeCombo"));
  mode->addItem(QObject::tr("Editable shapes and text"), QStringLiteral("editable"));
  mode->addItem(QObject::tr("Flattened image per page"), QStringLiteral("flatten"));
  const auto stored_mode = settings.value(settings_key("Mode"), QStringLiteral("editable")).toString();
  mode->setCurrentIndex(std::max(0, mode->findData(stored_mode)));
  form->addRow(new QLabel(QObject::tr("Import as:"), &dialog), mode);
  // Separate documents is Photoshop's Import PDF behavior and the default; layers on
  // one canvas remains for flip-book style uses (it is what the image-sequence and
  // animated-GIF imports do too).
  auto* pages_target = new QComboBox(&dialog);
  pages_target->setObjectName(QStringLiteral("pdfImportPagesTargetCombo"));
  pages_target->addItem(QObject::tr("Separate documents"), QStringLiteral("documents"));
  pages_target->addItem(QObject::tr("Layers in one document"), QStringLiteral("layers"));
  // Every page an artboard of its own size, side by side in one document (GitHub issue 19).
  pages_target->addItem(QObject::tr("Artboards in one document"), QStringLiteral("artboards"));
  pages_target->setCurrentIndex(std::max(0, pages_target->findData(stored_pages_target)));
  form->addRow(new QLabel(QObject::tr("Pages become:"), &dialog), pages_target);
  // The common screen and print resolutions one pick away (GitHub issue 147), and still
  // a typed value for anything else in range.
  auto* resolution = new QComboBox(&dialog);
  resolution->setObjectName(QStringLiteral("pdfImportResolutionCombo"));
  resolution->setEditable(true);
  resolution->setInsertPolicy(QComboBox::NoInsert);
  for (const int preset : {72, 100, 150, 200, 300, 400, 600}) {
    resolution->addItem(QString::number(preset), preset);
  }
  resolution->lineEdit()->setValidator(new QIntValidator(kMinResolutionPpi, kMaxResolutionPpi, resolution));
  resolution->setCurrentText(QString::number(options.resolution_ppi));
  auto* resolution_row = new QHBoxLayout();
  resolution_row->setContentsMargins(0, 0, 0, 0);
  resolution_row->addWidget(resolution, 1);
  resolution_row->addWidget(new QLabel(QObject::tr("ppi"), &dialog));
  form->addRow(new QLabel(QObject::tr("Resolution:"), &dialog), resolution_row);
  // 0 while the typed text is not a resolution in range (the Import button waits).
  const auto resolution_value = [resolution] {
    bool ok = false;
    const int value = resolution->currentText().trimmed().toInt(&ok);
    return ok && value >= kMinResolutionPpi && value <= kMaxResolutionPpi ? value : 0;
  };
  // Photoshop's Import PDF Mode and Bit Depth (GitHub issue 152). Patchy edits RGB, so
  // Grayscale is gray content, CMYK is CMYK Proof, and Palette is Indexed editing.
  auto* color_mode = new QComboBox(&dialog);
  color_mode->setObjectName(QStringLiteral("pdfImportColorModeCombo"));
  color_mode->addItem(QObject::tr("RGB Color"), QStringLiteral("rgb"));
  color_mode->addItem(QObject::tr("Grayscale"), QStringLiteral("grayscale"));
  color_mode->addItem(QObject::tr("CMYK Color"), QStringLiteral("cmyk"));
  color_mode->addItem(QObject::tr("Indexed Color (Palette)"), QStringLiteral("palette"));
  color_mode->setCurrentIndex(std::max(0, color_mode->findData(stored_color_mode)));
  form->addRow(new QLabel(QObject::tr("Mode:"), &dialog), color_mode);
  auto* bit_depth = new QComboBox(&dialog);
  bit_depth->setObjectName(QStringLiteral("pdfImportBitDepthCombo"));
  bit_depth->addItem(QObject::tr("8 Bits/Channel"), 8);
  if (deep_editing_enabled()) {
    bit_depth->addItem(QObject::tr("16 Bits/Channel"), 16);
    if (depth_supported_on_platform(BitDepth::Float32)) {
      bit_depth->addItem(QObject::tr("32 Bits/Channel"), 32);
    }
  }
  bit_depth->setCurrentIndex(std::max(0, bit_depth->findData(stored_bit_depth)));
  form->addRow(new QLabel(QObject::tr("Bit depth:"), &dialog), bit_depth);
  page_options_layout->addLayout(form);

  auto* annotations = new QCheckBox(QObject::tr("Include annotations"), &dialog);
  annotations->setObjectName(QStringLiteral("pdfImportAnnotationsCheck"));
  annotations->setChecked(options.annotations);
  page_options_layout->addWidget(annotations);

  auto* anti_alias = new QCheckBox(QObject::tr("Anti-alias"), &dialog);
  anti_alias->setObjectName(QStringLiteral("pdfImportAntiAliasCheck"));
  anti_alias->setChecked(options.anti_alias);
  page_options_layout->addWidget(anti_alias);

  auto* trim = new QCheckBox(QObject::tr("Trim to content"), &dialog);
  trim->setObjectName(QStringLiteral("pdfImportTrimCheck"));
  trim->setChecked(options.trim_to_bounding_box);
  page_options_layout->addWidget(trim);

  // GitHub issue 153: PDF paints no paper, so without this a page's background is
  // transparent where a viewer shows white.
  auto* white_background = new QCheckBox(QObject::tr("White page background"), &dialog);
  white_background->setObjectName(QStringLiteral("pdfImportWhiteBackgroundCheck"));
  white_background->setChecked(options.white_background);
  page_options_layout->addWidget(white_background);
  // The page thumbnails show the paper the import will give the pages (#852), redrawn from the
  // pages already rendered.
  QObject::connect(white_background, &QCheckBox::toggled, &dialog,
                   [&page_thumbnails_on_white, pages_list](bool on_white) {
                     page_thumbnails_on_white = on_white;
                     for (int row = 0; row < pages_list->count(); ++row) {
                       auto* item = pages_list->item(row);
                       if (const auto page = item->data(kPageThumbnailImageRole).value<QImage>(); !page.isNull()) {
                         item->setIcon(page_thumbnail_icon(page, on_white));
                       }
                     }
                   });

  auto* reverse_order = new QCheckBox(QObject::tr("Open in reverse order"), &dialog);
  reverse_order->setObjectName(QStringLiteral("pdfImportReverseOrderCheck"));
  reverse_order->setChecked(stored_reverse_order);
  page_options_layout->addWidget(reverse_order);

  // Text recognition on the pages that bring no text of their own (docs/ocr.md, "Import
  // PDF"). Off by default and never run unasked; the engine, language and what the text
  // becomes are the user's picks in Options.
  auto* ocr_check = new QCheckBox(QObject::tr("Recognize text on scanned pages (OCR)"), &dialog);
  ocr_check->setObjectName(QStringLiteral("pdfImportOcrCheck"));
  ocr_check->setToolTip(QObject::tr("Reads the text on every page that has no editable text of its own (scanned "
                                    "pages, and every page with \"Flattened image per page\") and adds it as "
                                    "text layers."));
  auto* ocr_options = new QPushButton(QObject::tr("Options..."), &dialog);
  ocr_options->setObjectName(QStringLiteral("pdfImportOcrOptionsButton"));
  auto* ocr_row = new QHBoxLayout();
  ocr_row->setContentsMargins(0, 0, 0, 0);
  ocr_row->addWidget(ocr_check, 1);
  ocr_row->addWidget(ocr_options);
  page_options_layout->addLayout(ocr_row);
  auto* ocr_summary = new QLabel(&dialog);
  ocr_summary->setObjectName(QStringLiteral("pdfImportOcrSummaryLabel"));
  ocr_summary->setWordWrap(true);
  auto ocr_summary_policy = ocr_summary->sizePolicy();
  ocr_summary_policy.setHorizontalPolicy(QSizePolicy::Ignored);  // wraps in the column, as the size note does
  ocr_summary->setSizePolicy(ocr_summary_policy);
  page_options_layout->addWidget(ocr_summary);
  side->addWidget(page_options);
  // The tick the user left last time comes back whenever an engine can run; while none
  // can, the box is off and says why, and the stored tick is left alone.
  ocr_check->setChecked(settings.value(settings_key("Ocr"), false).toBool());
  const auto sync_ocr = [ocr_check, ocr_summary] {
    QString unavailable;
    const auto choice = resolve_ocr_choice({}, {}, &unavailable);
    const bool available = choice.engine != nullptr;
    if (!available && ocr_check->isChecked()) {
      const QSignalBlocker blocker(ocr_check);
      ocr_check->setChecked(false);
    }
    ocr_check->setEnabled(available);
    QString text;
    if (!available) {
      // Options is where a missing language or a missing download is put right.
      text = QObject::tr("%1 Options shows what to do.").arg(unavailable);
    } else if (ocr_check->isChecked()) {
      text = QObject::tr("%1: %2").arg(ocr_choice_summary(choice),
                                       pdf_import_ocr_result_label(stored_pdf_import_ocr_choice().mode));
    }
    ocr_summary->setText(text);
    ocr_summary->setVisible(!text.isEmpty());
  };
  sync_ocr();
  QObject::connect(ocr_check, &QCheckBox::toggled, &dialog, sync_ocr);
  QObject::connect(ocr_options, &QPushButton::clicked, &dialog, [&dialog, &start, sync_ocr] {
    RecognizeTextDialogContext context;
    context.purpose = RecognizeTextPurpose::PdfImport;
    context.type_tool_family = start.type_tool_family;
    // Accepting stores the picks; the summary line reads them back.
    (void)request_recognize_text(&dialog, context);
    sync_ocr();
  });

  // The one option of the Images view (GitHub issue 777): a picture's transparency as an
  // editable layer mask over its full colours, which a PDF image keeps under its soft mask,
  // instead of plain layer transparency. It starts where it was left, and before that where
  // Preferences has the same choice for image files (imports/flatAlphaAsLayerMask, off).
  auto* images_mask_check = new QCheckBox(QObject::tr("Open image transparency as a layer mask"), &dialog);
  images_mask_check->setObjectName(QStringLiteral("pdfImportImagesMaskCheck"));
  images_mask_check->setToolTip(
      QObject::tr("An image with transparency opens with its full colors and an editable layer mask that holds "
                  "the transparency. Saving it as PNG writes the mask back as transparency."));
  images_mask_check->setChecked(
      settings
          .value(settings_key("ImagesAlphaAsMask"),
                 settings.value(QStringLiteral("imports/flatAlphaAsLayerMask"), false).toBool())
          .toBool());
  images_mask_check->hide();
  side->addWidget(images_mask_check);

  auto* size_label = new QLabel(&dialog);
  size_label->setObjectName(QStringLiteral("pdfImportSizeLabel"));
  size_label->setWordWrap(true);
  // The note never sizes the options column: it wraps inside the width the controls above
  // it ask for. A wrapped label asks for up to 80 characters of width, so the long warning
  // widened the column and the page list paid for it (local-050). The dialog grows taller
  // instead when the wrapped note needs more lines than there is room for.
  auto size_label_policy = size_label->sizePolicy();
  size_label_policy.setHorizontalPolicy(QSizePolicy::Ignored);
  size_label->setSizePolicy(size_label_policy);
  side->addWidget(size_label);
  side->addStretch(1);
  body->addWidget(side_panel);
  layout->addLayout(body);

  auto* buttons = new QDialogButtonBox(&dialog);
  auto* import_button = buttons->addButton(QObject::tr("Import"), QDialogButtonBox::AcceptRole);
  import_button->setObjectName(QStringLiteral("pdfImportButton"));
  import_button->setDefault(true);
  buttons->addButton(QDialogButtonBox::Cancel);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);

  const auto selected_pages = [pages_list] {
    std::vector<int> pages;
    for (int row = 0; row < pages_list->count(); ++row) {
      if (pages_list->item(row)->isSelected()) {
        pages.push_back(row);
      }
    }
    return pages;
  };
  const auto selected_images = [images_list] {
    std::vector<int> images;
    for (int row = 0; row < images_list->count(); ++row) {
      if (images_list->item(row)->isSelected()) {
        images.push_back(row);
      }
    }
    return images;
  };
  const auto sync_size_label = [&] {
    if (images_radio->isChecked()) {
      // Images open as they are stored: nothing to estimate, only what will open and what
      // the list could not show.
      size_label->setProperty("importWarning", false);
      set_themed_style(*size_label, QString());
      const int picked = static_cast<int>(selected_images().size());
      import_button->setEnabled(picked > 0);
      QString text;
      if (reader == nullptr) {
        text = reader_failure;
      } else if (images_list->count() == 0) {
        text = QObject::tr("This PDF has no images Patchy can open.");
      } else if (picked == 0) {
        text = QObject::tr("Select at least one image.");
      } else {
        text = QObject::tr("%n document(s), each at its image's own size.", nullptr, picked);
      }
      if (const int unreadable = reader != nullptr ? reader->images().unreadable : 0; unreadable > 0) {
        text += QLatin1Char('\n');
        text += QObject::tr("%n image(s) in a format Patchy cannot read (JPEG 2000, CCITT or JBIG2) are not "
                            "listed.",
                            nullptr, unreadable);
      }
      size_label->setText(text);
      return;
    }
    const auto pages = selected_pages();
    import_button->setEnabled(!pages.empty());
    if (pages.empty()) {
      size_label->setText(QObject::tr("Select at least one page."));
      return;
    }
    const int ppi = resolution_value();
    if (ppi == 0) {
      import_button->setEnabled(false);
      size_label->setText(
          QObject::tr("Enter a resolution from %1 to %2 ppi.").arg(kMinResolutionPpi).arg(kMaxResolutionPpi));
      return;
    }
    const QSize size = rendered_page_size(pdf.pagePointSize(pages.front()), ppi, nullptr);
    const auto target = pages_target->currentData().toString();
    QString text = (target == QStringLiteral("documents")   ? QObject::tr("%1 document(s), first page %2 x %3 px")
                    : target == QStringLiteral("artboards") ? QObject::tr("%1 artboard(s), first page %2 x %3 px")
                                                            : QObject::tr("%1 layer(s), first page %2 x %3 px"))
                       .arg(pages.size())
                       .arg(size.width())
                       .arg(size.height());
    // Every page is held as RGBA pixels, which a long scanned PDF turns into gigabytes
    // (85 pages at 300 ppi is about 6 GB). Say so before the import, not after.
    const double bytes_per_channel = bit_depth->isEnabled() ? bit_depth->currentData().toInt() / 8.0 : 1.0;
    double bytes = 0.0;
    QSize cell(0, 0);
    for (const int page : pages) {
      const QSize page_size = rendered_page_size(pdf.pagePointSize(page), ppi, nullptr);
      if (page_size.isValid()) {
        bytes += 4.0 * bytes_per_channel * page_size.width() * page_size.height();
        cell = cell.expandedTo(page_size);
      }
    }
    // What the chosen target really builds: the one canvas every page shares (the largest
    // page for layers, the artboard grid with its gaps and any empty cell for artboards),
    // and the 8-bit RGBA frame of its canvas the open document keeps for the view.
    const auto merge = target == QStringLiteral("artboards") ? PdfPagesMerge::Artboards
                       : target == QStringLiteral("layers")  ? PdfPagesMerge::Layers
                                                              : PdfPagesMerge::None;
    const QSize canvas = merge == PdfPagesMerge::None || cell.isEmpty()
                             ? size
                             : pdf_merged_canvas_size(cell, static_cast<int>(pages.size()), merge);
    const double canvas_pixels = canvas.isValid() ? static_cast<double>(canvas.width()) * canvas.height() : 0.0;
    bytes += 4.0 * canvas_pixels;
    bool warning = false;
    if (merge != PdfPagesMerge::None && pages.size() > 1U && canvas.isValid()) {
      text += QLatin1Char('\n');
      if (canvas_pixels >= kHugeMergedCanvasPixels) {
        warning = true;
        text += QObject::tr("One canvas of %1 x %2 px, which is very large: it will be slow to open and "
                            "edit. Fewer pages, a lower resolution or \"Separate documents\" will be faster.")
                    .arg(canvas.width())
                    .arg(canvas.height());
      } else {
        text += QObject::tr("One canvas of %1 x %2 px.").arg(canvas.width()).arg(canvas.height());
      }
    }
    const double gigabytes = bytes / (1024.0 * 1024.0 * 1024.0);
    if (gigabytes >= 0.5) {
      const qint64 ram_mb = total_physical_ram_mb();
      const double ram_gb = ram_mb > 0 ? static_cast<double>(ram_mb) / 1024.0 : 0.0;
      text += QLatin1Char('\n');
      if (ram_gb > 0.0 && gigabytes > ram_gb / 2.0) {
        warning = true;
        text += QObject::tr("About %1 GB of memory, more than half of this computer's %2 GB. Fewer pages "
                            "or a lower resolution will open faster.")
                    .arg(QLocale().toString(gigabytes, 'f', 1), QLocale().toString(ram_gb, 'f', 0));
      } else {
        text += QObject::tr("About %1 GB of memory.").arg(QLocale().toString(gigabytes, 'f', 1));
      }
    }
    size_label->setText(text);
    // The firm cases are hard to miss: warning color and weight (the property is for tests).
    size_label->setProperty("importWarning", warning);
    set_themed_style(*size_label, warning ? QStringLiteral("color: @console_warning_text; font-weight: 600;")
                                          : QString());
  };
  QObject::connect(pages_list, &QListWidget::itemSelectionChanged, &dialog, sync_size_label);
  QObject::connect(resolution, &QComboBox::currentTextChanged, &dialog, sync_size_label);
  QObject::connect(pages_target, &QComboBox::currentIndexChanged, &dialog, sync_size_label);
  // The render toggles only shape the raster path; graying them out in editable
  // mode says so without a second dialog layout. Indexed color needs flattened pages:
  // the conversion refuses shapes, text and images, which keep full color.
  const auto sync_mode_controls = [mode, annotations, anti_alias, trim, color_mode, bit_depth] {
    const bool flatten = mode->currentData().toString() == QStringLiteral("flatten");
    annotations->setEnabled(flatten);
    anti_alias->setEnabled(flatten);
    trim->setEnabled(flatten);
    const int palette_row = color_mode->findData(QStringLiteral("palette"));
    if (auto* model = qobject_cast<QStandardItemModel*>(color_mode->model()); model != nullptr && palette_row >= 0) {
      if (auto* item = model->item(palette_row); item != nullptr) {
        item->setEnabled(flatten);
        item->setToolTip(flatten ? QString()
                                 : QObject::tr("Indexed color needs \"Flattened image per page\": shapes, text and "
                                               "images cannot be converted to a palette."));
      }
    }
    if (!flatten && color_mode->currentIndex() == palette_row) {
      color_mode->setCurrentIndex(std::max(0, color_mode->findData(QStringLiteral("rgb"))));
    }
    // Indexed editing is 8-bit only.
    const bool palette = color_mode->currentIndex() == palette_row;
    if (palette) {
      bit_depth->setCurrentIndex(0);
    }
    bit_depth->setEnabled(!palette && bit_depth->count() > 1);
  };
  QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, sync_mode_controls);
  QObject::connect(color_mode, &QComboBox::currentIndexChanged, &dialog, sync_mode_controls);
  sync_mode_controls();
  // After the mode sync, which may disable the depth (the size estimate reads it).
  QObject::connect(bit_depth, &QComboBox::currentIndexChanged, &dialog, sync_size_label);
  QObject::connect(color_mode, &QComboBox::currentIndexChanged, &dialog, sync_size_label);
  sync_size_label();

  // The Images list: one row per image XObject, numbered as its document will be named,
  // with its pixel size. Like the page list it shows before anything is decoded: each row
  // starts with a blank icon of the image's shape and a zero timer reads one image per
  // tick for its thumbnail, rows on screen first, until the dialog closes.
  const auto image_thumbnail_size = [](int width, int height) {
    if (width <= 0 || height <= 0) {
      return QSize();
    }
    const double aspect = static_cast<double>(width) / height;
    return aspect >= 1.0
               ? QSize(kThumbnailHeight, std::max(1, static_cast<int>(std::lround(kThumbnailHeight / aspect))))
               : QSize(std::max(1, static_cast<int>(std::lround(kThumbnailHeight * aspect))), kThumbnailHeight);
  };
  // A selected row shows the picture as it is: Qt's default icon for the selected state is
  // the pixmap washed with the highlight colour, which every row starts in and which makes
  // a photo look blue. The row's own highlight already says it is selected.
  const auto image_row_icon = [](const QPixmap& pixmap) {
    QIcon icon(pixmap);
    icon.addPixmap(pixmap, QIcon::Selected);
    return icon;
  };
  auto* image_thumbnail_timer = new QTimer(&dialog);
  image_thumbnail_timer->setObjectName(QStringLiteral("pdfImportImageThumbnailTimer"));
  image_thumbnail_timer->setInterval(0);
  QObject::connect(image_thumbnail_timer, &QTimer::timeout, &dialog,
                   [&reader, images_list, image_thumbnail_timer, image_thumbnail_size, image_row_icon] {
    const QRect viewport = images_list->viewport()->rect();
    QListWidgetItem* next = nullptr;
    for (int row = 0; row < images_list->count(); ++row) {
      auto* item = images_list->item(row);
      if (!item->data(kThumbnailPendingRole).toBool()) {
        continue;
      }
      if (next == nullptr) {
        next = item;  // nothing pending on screen: keep going in list order
      }
      if (images_list->visualItemRect(item).intersects(viewport)) {
        next = item;
        break;
      }
    }
    if (next == nullptr || reader == nullptr) {
      image_thumbnail_timer->stop();
      return;
    }
    next->setData(kThumbnailPendingRole, false);
    const UiProfileScope profile_scope("pdf_import.image_thumbnail");
    try {
      const QImage image = qimage_from_pdf_image(reader->read_image(static_cast<std::size_t>(images_list->row(next))));
      if (const QSize size = image_thumbnail_size(image.width(), image.height()); size.isValid()) {
        next->setIcon(image_row_icon(QPixmap::fromImage(over_transparency_checkerboard(
            image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)))));
      }
    } catch (const std::exception&) {
      // The row keeps its blank icon; opening the image reports why it cannot be read.
    }
  });
  // The import reads through the same reader from a worker: no thumbnail may start once
  // the dialog is on its way out.
  QObject::connect(&dialog, &QDialog::finished, image_thumbnail_timer, &QTimer::stop);
  bool images_listed = false;
  const auto list_images_once = [&] {
    if (images_listed) {
      return;
    }
    images_listed = true;
    open_reader_once();
    if (reader == nullptr) {
      return;
    }
    const UiProfileScope profile_scope("pdf_import.list_images");
    int number = 0;
    for (const auto& info : reader->images().images) {
      auto* item = new QListWidgetItem(pdf_image_title(path, ++number) + QLatin1Char('\n') +
                                           QObject::tr("%1 x %2 px").arg(info.width).arg(info.height),
                                       images_list);
      if (const QSize size = image_thumbnail_size(info.width, info.height); size.isValid()) {
        QPixmap blank(size);
        blank.fill(Qt::transparent);
        item->setIcon(image_row_icon(blank));
        item->setData(kThumbnailPendingRole, true);
      }
    }
    if (images_list->count() > 0) {
      // Every image starts selected, as every page does.
      images_list->selectAll();
      images_list->setCurrentRow(0, QItemSelectionModel::NoUpdate);
      image_thumbnail_timer->start();
    }
  };
  QObject::connect(images_list, &QListWidget::itemSelectionChanged, &dialog, sync_size_label);
  const auto sync_import_kind = [&] {
    const bool images = images_radio->isChecked();
    if (images) {
      const QSignalBlocker blocker(images_list);  // one label update below, not one per row
      list_images_once();
    }
    lists->setCurrentWidget(images ? images_list : pages_list);
    page_options->setVisible(!images);
    images_mask_check->setVisible(images);
    select_all->setText(images ? QObject::tr("Select All Images") : QObject::tr("Select All Pages"));
    sync_size_label();
  };
  QObject::connect(images_radio, &QRadioButton::toggled, &dialog, sync_import_kind);
  // With the page options showing, so hiding them for Images leaves the column as wide; and
  // never narrower than the Images view's own checkbox, in whatever language.
  side_panel->setMinimumWidth(std::max(side_panel->sizeHint().width(), images_mask_check->sizeHint().width()));

  keep_dialog_tall_enough_for_wrapped_text(dialog);
  remember_dialog_position(dialog);
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }

  QElapsedTimer import_clock;
  import_clock.start();
  if (images_radio->isChecked()) {
    // Each picked image becomes its own document. The read and the decode run on a worker
    // (the reader is Qt-free and one thread at a time) while this thread keeps the progress
    // dialog painting; Cancel keeps the images already read.
    const auto picked = selected_images();
    const int picked_count = static_cast<int>(picked.size());
    const bool alpha_as_layer_mask = images_mask_check->isChecked();
    settings.setValue(settings_key("ImagesAlphaAsMask"), alpha_as_layer_mask);
    QProgressDialog progress(QObject::tr("Opening image %1 of %2...").arg(1).arg(picked_count),
                             QObject::tr("Cancel"), 0, picked_count, parent);
    progress.setObjectName(QStringLiteral("pdfImportProgressDialog"));
    set_progress_dialog_title(progress, QObject::tr("Import PDF - %1"), file_name);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    remember_dialog_position(progress);
    progress.setValue(0);
    PdfImportResult result;
    QString first_failure;
    bool stopped = false;
    for (int position = 0; position < picked_count; ++position) {
      progress.setLabelText(QObject::tr("Opening image %1 of %2...").arg(position + 1).arg(picked_count));
      progress.setValue(position);
      QApplication::processEvents(QEventLoop::AllEvents);
      if (progress.wasCanceled()) {
        stopped = true;
        break;
      }
      const int index = picked[static_cast<std::size_t>(position)];
      const std::string profile_detail = "image=" + std::to_string(index + 1);
      const UiProfileScope profile_scope("pdf_import.image", profile_detail);
      auto future = launch_async([image_reader = reader.get(), index, path, alpha_as_layer_mask] {
        return imported_pdf_image(image_reader->read_image(static_cast<std::size_t>(index)), path, index + 1,
                                  alpha_as_layer_mask);
      });
      while (future.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready) {
        QApplication::processEvents(QEventLoop::AllEvents, 15);
      }
      QString failure;
      try {
        if (auto imported = future.get(); imported.has_value()) {
          result.images.push_back(std::move(*imported));
          continue;
        }
        failure = QObject::tr("A PDF image used a colour format Patchy could not decode and was skipped.");
      } catch (const std::exception& exception) {
        failure = QCoreApplication::translate("QObject", exception.what());
      }
      const auto notice = QObject::tr("Image %1 could not be read (%2).").arg(index + 1).arg(failure);
      if (first_failure.isEmpty()) {
        first_failure = notice;
      }
      result.notices.push_back(notice.toStdString());
    }
    if (result.images.empty()) {
      if (!first_failure.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, QObject::tr("Open PDF"), first_failure, QMessageBox::Ok, parent);
        box.setObjectName(QStringLiteral("pdfOpenFailedMessageBox"));
        exec_dialog(box);
      }
      return std::nullopt;
    }
    if (stopped) {
      result.notices.push_back(QObject::tr("Import stopped after %1 of %2 images.")
                                   .arg(result.images.size())
                                   .arg(picked_count)
                                   .toStdString());
    }
    result.import_ms = import_clock.elapsed();
    return result;
  }
  options.pages = selected_pages();
  if (reverse_order->isChecked()) {
    std::reverse(options.pages.begin(), options.pages.end());
  }
  options.resolution_ppi = resolution_value();
  options.white_background = white_background->isChecked();
  options.color_mode = color_mode_from_token(color_mode->currentData().toString());
  options.bit_depth = options.color_mode == PdfImportColorMode::Palette
                          ? BitDepth::UInt8
                          : bit_depth_from_bits(bit_depth->currentData().toInt());
  options.annotations = annotations->isChecked();
  options.anti_alias = anti_alias->isChecked();
  options.trim_to_bounding_box = trim->isChecked();
  const auto chosen_target = pages_target->currentData().toString();
  const bool editable = mode->currentData().toString() == QStringLiteral("editable");
  // Every target imports one document per page: Documents keeps them, Layers and
  // Artboards (raster or editable) come back to MainWindow::merge_imported_pdf_pages,
  // which makes one folder or one artboard per page.
  options.separate_documents = true;
  options.merge = chosen_target == QStringLiteral("artboards") ? PdfPagesMerge::Artboards
                  : chosen_target == QStringLiteral("layers") ? PdfPagesMerge::Layers
                                                              : PdfPagesMerge::None;
  settings.setValue(settings_key("Mode"), mode->currentData().toString());
  settings.setValue(settings_key("PagesTarget"), pages_target->currentData().toString());
  settings.setValue(settings_key("Resolution"), options.resolution_ppi);
  settings.setValue(settings_key("Annotations"), options.annotations);
  settings.setValue(settings_key("AntiAlias"), options.anti_alias);
  settings.setValue(settings_key("TrimToContent"), options.trim_to_bounding_box);
  settings.setValue(settings_key("WhiteBackground"), options.white_background);
  settings.setValue(settings_key("ReverseOrder"), reverse_order->isChecked());
  settings.setValue(settings_key("ColorMode"), color_mode->currentData().toString());
  settings.setValue(settings_key("BitDepth"), bit_depth->currentData().toInt());
  // What the pages' text becomes, when the user asked for it: the stored options, with the
  // engine and language resolved when the recognition runs.
  std::optional<RecognizeTextChoice> ocr_choice;
  if (ocr_check->isEnabled()) {
    settings.setValue(settings_key("Ocr"), ocr_check->isChecked());
    if (ocr_check->isChecked()) {
      ocr_choice = stored_pdf_import_ocr_choice();
    }
  }

  // A multi-page import runs on the UI thread page by page (QPdfDocument renders here;
  // the vector reader runs on a worker while this pumps events), so the dialog is what
  // keeps the app visibly alive. Cancel keeps the pages already imported.
  const int selected_count = static_cast<int>(std::max<std::size_t>(1, options.pages.size()));
  QProgressDialog progress(QObject::tr("Importing page %1 of %2...").arg(1).arg(selected_count),
                           QObject::tr("Cancel"), 0, selected_count, parent);
  progress.setObjectName(QStringLiteral("pdfImportProgressDialog"));
  set_progress_dialog_title(progress, QObject::tr("Import PDF - %1"), file_name);
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(0);
  progress.setAutoClose(false);
  progress.setAutoReset(false);
  remember_dialog_position(progress);
  progress.setValue(0);
  options.progress = [&progress, selected_count](int position, int count) {
    progress.setLabelText(QObject::tr("Importing page %1 of %2...").arg(position).arg(count));
    progress.setValue(std::min(position - 1, selected_count));
    QApplication::processEvents(QEventLoop::AllEvents);
    return !progress.wasCanceled();
  };

  // The file is parsed here unless the Images list already opened it.
  open_reader_once();

  QString editable_failure;
  int scanned_pages = 0;
  if (editable && reader == nullptr) {
    editable_failure = reader_failure;
  } else if (editable) {
    // The vector reader builds one page per call, every selected page its own document;
    // the Layers and Artboards targets merge them afterwards (one folder or artboard per
    // page), so editable shapes and text from several pages never share one canvas.
    const std::vector<int> editable_pages = options.pages.empty() ? std::vector<int>{0} : options.pages;
    // A page that is (mostly) an image in a codec the editable reader cannot decode is a
    // scan: there is nothing to keep editable, and importing it "editable" would drop
    // the image and keep only what little sits on top of it. Such pages flatten.
    std::vector<pdf::PageProbe> probes;
    probes.reserve(editable_pages.size());
    {
      const UiProfileScope profile_scope("pdf_import.probe_pages");
      for (const int page : editable_pages) {
        probes.push_back(reader->probe_page(page));
      }
    }
    const auto is_scan = [](const pdf::PageProbe& probe) {
      return probe.only_undecodable_images() || probe.undecodable_coverage >= 0.5;
    };
    scanned_pages = static_cast<int>(std::count_if(probes.begin(), probes.end(), is_scan));
    const bool all_scanned = scanned_pages == static_cast<int>(probes.size());

    PdfImportResult result;
    bool first_page_done = false;
    bool unmodelled = false;
    bool stopped = false;
    int position = 0;
    // Every page a scan: the flatten path below does them all, with read-ahead.
    for (std::size_t index = 0; !all_scanned && index < editable_pages.size(); ++index) {
      const int page = editable_pages[index];
      ++position;
      if (!options.progress(position, static_cast<int>(editable_pages.size()))) {
        stopped = true;
        break;
      }
      pdf::VectorReadOptions vector_options;
      vector_options.page = page;
      vector_options.pixels_per_point = options.resolution_ppi / 72.0;
      vector_options.grayscale = options.color_mode == PdfImportColorMode::Grayscale;
      // Runs on the reader's worker, like the page renders that share this document.
      vector_options.unmapped_text = [&pdf, page](const pdf::UnmappedTextSpan& span) {
        return pdf_text_between(pdf, page, span);
      };
      // A page that is one opaque image covering the sheet needs no paper under it, and
      // staying one raster layer keeps its original image data for export.
      vector_options.white_background = options.white_background && probes[index].source_page == nullptr &&
                                        options.merge != PdfPagesMerge::Artboards;
      const auto title = QObject::tr("Page %1").arg(page + 1);
      std::optional<Document> page_document;
      const std::string profile_detail = "page=" + std::to_string(page + 1);
      const auto flatten_this_page = [&]() -> bool {
        PdfImportOptions page_options = options;
        page_options.pages = {page};
        // This page is already counted; the callback only says "interactive", which
        // sends the render to a worker so the progress dialog stays alive.
        page_options.progress = [](int, int) { return true; };
        const UiProfileScope profile_scope("pdf_import.raster_fallback", profile_detail);
        QString page_error;
        auto rendered = render_pages(pdf, page_options, file_name, &page_error, reader.get());
        if (!rendered.has_value()) {
          return false;
        }
        page_document = std::move(rendered->document);
        return true;
      };
      if (is_scan(probes[index])) {
        if (!flatten_this_page()) {
          break;
        }
      } else {
        try {
          const UiProfileScope profile_scope("pdf_import.vector_page", profile_detail);
          // The Qt-free reader is safe on a worker; pumping here keeps the progress
          // dialog painting and its Cancel button live during a slow page.
          auto future = launch_async([page_reader = reader.get(), vector_options] {
            return page_reader->read_page(vector_options);
          });
          while (future.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready) {
            QApplication::processEvents(QEventLoop::AllEvents, 15);
          }
          auto vectors = future.get();
          page_document = std::move(vectors.document);
          // A page that is one decodable image keeps its original bytes for export too;
          // the composite is only final after the Qt-side image pass, which stamps it.
          if (const auto& source = probes[index].source_page;
              source != nullptr && (!vector_options.grayscale || source_page_is_gray(*source))) {
            page_document->metadata().pdf_source_page = source;
          }
          unmodelled = unmodelled || vectors.has_unmodelled_content;
          for (auto& notice : vectors.notices) {
            pdf::add_pdf_notice(result.notices, std::move(notice));
          }
        } catch (const std::exception& exception) {
          editable_failure = QString::fromUtf8(exception.what());
          // One page the vector reader cannot model does not sink the others: that
          // page flattens (with the notice) and the rest stay editable.
          if (!flatten_this_page()) {
            break;
          }
          result.notices.push_back(QObject::tr("Editable import was not possible for page %1 (%2); it was "
                                               "flattened instead.")
                                       .arg(page + 1)
                                       .arg(editable_failure)
                                       .toStdString());
          editable_failure.clear();
        }
      }
      if (!first_page_done) {
        result.document = std::move(*page_document);
        result.document_title = title;
        first_page_done = true;
      } else {
        result.extra_documents.push_back({std::move(*page_document), title});
      }
    }
    if (first_page_done && editable_failure.isEmpty()) {
      result.color_mode = options.color_mode;
      result.bit_depth = options.bit_depth;
      result.merge = options.merge;
      result.white_background = options.white_background;
      if (scanned_pages > 0) {
        result.notices.push_back(scanned_pages_notice(scanned_pages));
      }
      // How the pages opened is what the dialog's "Pages become" said: status bar only (#849).
      const auto restate = [&result](const QString& note) {
        result.notices.push_back(note.toStdString());
        result.answered_notices.push_back(result.notices.back());
      };
      const auto opened_pages = static_cast<int>(1 + result.extra_documents.size());
      if (options.merge == PdfPagesMerge::Layers && editable_pages.size() > 1) {
        restate(QObject::tr("%1 pages imported as folders; only the first starts visible.").arg(opened_pages));
      } else if (options.merge == PdfPagesMerge::Artboards && editable_pages.size() > 1) {
        restate(QObject::tr("%1 pages became artboards.").arg(opened_pages));
      } else if (options.separate_documents && editable_pages.size() > 1) {
        restate(QObject::tr("%1 pages opened as separate documents.").arg(opened_pages));
      }
      if (stopped) {
        result.notices.push_back(QObject::tr("Import stopped after %1 of %2 pages.")
                                     .arg(1 + result.extra_documents.size())
                                     .arg(editable_pages.size())
                                     .toStdString());
      }
      if (unmodelled) {
        result.notices.push_back(
            QObject::tr("Some artwork could not be kept editable; reimport with \"Flattened image per "
                        "page\" for an exact copy.")
                .toStdString());
      }
      result.import_ms = import_clock.elapsed();
      result.ocr = ocr_choice;
      return result;
    }
  }

  QString error;
  auto result = render_pages(pdf, options, file_name, &error, reader.get());
  if (!result.has_value()) {
    QMessageBox box(QMessageBox::Warning, QObject::tr("Open PDF"), error, QMessageBox::Ok, parent);
    box.setObjectName(QStringLiteral("pdfOpenFailedMessageBox"));
    exec_dialog(box);
    return std::nullopt;
  }
  if (editable) {
    // The user asked for editable: that the pages are pixels now is news, not a restated choice.
    std::erase(result->answered_notices,
               rasterized_pages_notice(std::clamp(options.resolution_ppi, kMinResolutionPpi, kMaxResolutionPpi))
                   .toStdString());
  }
  if (!editable_failure.isEmpty()) {
    // The user asked for editable and got a flattened page instead: that swap must
    // never be silent.
    result->notices.insert(result->notices.begin(),
                           QObject::tr("Editable import was not possible (%1); the page was flattened instead.")
                               .arg(editable_failure)
                               .toStdString());
  } else if (scanned_pages > 0) {
    // The user asked for editable and got flattened pages: never silent, and once
    // for the whole file rather than once per page.
    result->notices.insert(result->notices.begin(), scanned_pages_notice(scanned_pages));
  }
  result->import_ms = import_clock.elapsed();
  result->ocr = ocr_choice;
  return result;
}

}  // namespace patchy::ui
