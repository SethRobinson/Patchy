#include "ui/book_scan_dialog.hpp"

#include "core/photo_divide.hpp"
#include "ui/app_settings.hpp"
#include "ui/background_workers.hpp"
#include "ui/book_pdf_export.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/localization.hpp"
#include "ui/modifier_names.hpp"
#include "ui/ocr_controls.hpp"
#include "ui/ocr_recognition.hpp"
#include "ui/options_flow_layout.hpp"
#include "ui/qt_paths.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"
#include "ui/zoomable_image_preview.hpp"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QImageWriter>
#include <QLabel>
#include <QLinearGradient>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QResizeEvent>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStyle>
#include <QStorageInfo>
#include <QTimer>
#include <QTransform>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kCoverDpi = 300;
constexpr double kBookAreaMarginInches = 15.0 / 25.4;
constexpr double kBedFitMarginInches = 0.1;
constexpr int kThumbnailDpi = 24;
constexpr int kReviewPreviewDpi = 60;
constexpr double kSmallScanDpi = 36.0;
// The view copy's longest side: the box editor shows at most this many pixels, and the
// review preview (kReviewPreviewDpi) stays under the copy's resolution for any bed.
constexpr int kViewLongestSide = 1600;
constexpr std::size_t kViewCacheCapacity = 12;
constexpr int kViewJpegQuality = 90;
// The scan's own pixels, read for the box editor's zoom, may hold this many bytes (a color
// page of 8.5 x 11.7 inches at 600 dpi is 143 MB); a larger scan is kept reduced. The
// halved copies beside it add up to a third. One scan at a time: the one shown.
constexpr qint64 kDetailMaxBytes = 200LL * 1024 * 1024;
constexpr qint64 kLowDiskBytes = 2LL * 1024 * 1024 * 1024;
constexpr double kEdgeWarningPixels = 3.0;
// A press of the scanner's own button within this time of the last accepted press or of a
// scan finishing is dropped: some drivers send the event twice, or once more when a scan
// that software started ends. Turning a page takes longer.
constexpr qint64 kScannerButtonQuietMs = 1500;

bool metric_units() {
  return QLocale().measurementSystem() == QLocale::MetricSystem;
}

QString size_text(const BookPageSize& size) {
  if (metric_units()) {
    return QObject::tr("%1 x %2 mm")
        .arg(QLocale().toString(size.width * 25.4, 'f', 0), QLocale().toString(size.height * 25.4, 'f', 0));
  }
  return QObject::tr("%1 x %2 in")
      .arg(QLocale().toString(size.width, 'f', 2), QLocale().toString(size.height, 'f', 2));
}

QString scans_dir_name() {
  return QStringLiteral("scans");
}

QString thumbnail_key(const BookPageRef& page, const BookPageSize& size) {
  return QStringLiteral("%1/%2/%3/%4/%5x%6")
      .arg(static_cast<int>(page.kind))
      .arg(page.scan)
      .arg(page.side == BookPageSide::Right ? 1 : 0)
      .arg(page.turns)
      .arg(std::lround(size.width * 100.0))
      .arg(std::lround(size.height * 100.0));
}

QVariant page_variant(const BookPageRef& page) {
  return QVariantList{static_cast<int>(page.kind), page.scan, page.side == BookPageSide::Right ? 1 : 0, page.turns,
                      page.output ? static_cast<int>(*page.output) : -1};
}

BookPageRef page_from_variant(const QVariant& value) {
  const QVariantList list = value.toList();
  BookPageRef page;
  if (list.size() == 5) {
    page.kind = static_cast<BookPageRef::Kind>(list[0].toInt());
    page.scan = list[1].toInt();
    page.side = list[2].toInt() == 1 ? BookPageSide::Right : BookPageSide::Left;
    page.turns = list[3].toInt();
    if (list[4].toInt() >= 0) {
      page.output = static_cast<BookOutputMode>(list[4].toInt());
    }
  }
  return page;
}

// The view copy of a scan, beside its small copy in thumbs/.
QString view_copy_file(const QString& file) {
  return QStringLiteral("thumbs/") + QFileInfo(file).completeBaseName() + QStringLiteral("-view.jpg");
}

QImage read_scan_image(const QString& path) {
  QImageReader reader(path);
  reader.setAutoTransform(false);
  return reader.read();
}

PixelBuffer upright_pixels(const QImage& image, int turns) {
  const PixelBuffer pixels = book_pixels_from_image(image);
  const int normalized = ((turns % 4) + 4) % 4;
  return normalized == 0 || pixels.empty() ? pixels : rotated_quarter_turns(pixels, normalized);
}

// Removes the files a book project wrote, one by one, then its scans and thumbs folders
// if they are empty and, with `remove_folder`, the project folder too: never a
// recursive delete. Other files in the folder (an exported PDF) stay.
void delete_book_project_files(const BookProject& project, bool remove_folder) {
  const QDir folder(project.folder);
  if (project.folder.isEmpty() || !folder.exists(QString::fromLatin1(kBookProjectFileName))) {
    return;
  }
  const auto remove_scan = [&folder](const QString& file) {
    QFile::remove(folder.filePath(file));
    QFile::remove(folder.filePath(QStringLiteral("thumbs/") + QFileInfo(file).fileName()));
    QFile::remove(folder.filePath(view_copy_file(file)));
  };
  if (project.cover) {
    remove_scan(project.cover->file);
  }
  if (project.back_cover) {
    remove_scan(project.back_cover->file);
  }
  for (const auto& scan : project.scans) {
    remove_scan(scan.file);
  }
  folder.rmdir(scans_dir_name());
  folder.rmdir(QStringLiteral("thumbs"));
  QFile::remove(folder.filePath(QString::fromLatin1(kBookProjectFileName)));
  if (remove_folder) {
    QDir parent = folder;
    if (parent.cdUp()) {
      parent.rmdir(folder.dirName());
    }
  }
}

// The binding margin the last book used, in inches (bookScan/bindingMargin).
double stored_binding_margin(const QSettings& settings) {
  const double inches = settings.value(QStringLiteral("bookScan/bindingMargin"), 0.0).toDouble();
  return std::isfinite(inches) ? std::clamp(inches, 0.0, kBookBindingMarginMax) : 0.0;
}

// A new book as the wizard starts one: the choices remembered from the last book
// (bookScan/*), everything else at its default. The constructor and the return to the
// setup step after an export both start from this, so nothing of an exported book reaches
// the next one.
BookProject new_book_project() {
  const QSettings settings = app_settings();
  BookProject project;
  project.capture_dpi = settings.value(QStringLiteral("bookScan/dpi"), 300).toInt();
  project.capture_mode = settings.value(QStringLiteral("bookScan/colorMode")).toString() == QLatin1String("gray")
                             ? ScanColorMode::Grayscale
                             : ScanColorMode::Color;
  project.direction = settings.value(QStringLiteral("bookScan/readingDirection")).toString() == QLatin1String("rtl")
                          ? BookReadingDirection::RightToLeft
                          : BookReadingDirection::LeftToRight;
  project.include_covers = settings.value(QStringLiteral("bookScan/includeCovers"), true).toBool();
  project.scan_book_area = settings.value(QStringLiteral("bookScan/scanArea")).toString() != QLatin1String("glass");
  project.device_id = settings.value(QStringLiteral("bookScan/deviceId")).toString();
  project.cover_style = settings.value(QStringLiteral("bookScan/coverStyle")).toString() == QLatin1String("separate")
                            ? BookCoverStyle::Separate
                            : BookCoverStyle::Spread;
  // The last book's binding margin starts the next book. Detection always starts on: a
  // new book lies elsewhere on the glass, and its first scan has no boxes to take over.
  project.binding_margin = stored_binding_margin(settings);
  // So does the last Top of the book: someone who always lays books the same way sets it
  // once, and a new book's first cover or page is already detected upright.
  project.up_turns = ((settings.value(QStringLiteral("bookScan/upTurns"), 0).toInt() % 4) + 4) % 4;
  return project;
}

// The page sizes the review step offers besides the measured ones (inches).
struct SizePreset {
  const char* token;
  double width;
  double height;
};
constexpr SizePreset kSizePresets[] = {
    {"a4", 210.0 / 25.4, 297.0 / 25.4}, {"a5", 148.0 / 25.4, 210.0 / 25.4}, {"letter", 8.5, 11.0},
    {"6x9", 6.0, 9.0},                  {"5.5x8.5", 5.5, 8.5},
};

}  // namespace

namespace {

// The upright full scan for the box editor's zoom: the scan's own pixels and halved copies
// of them, so any zoom between the screen-sized copy and 100% draws from a copy less than
// twice as large as it needs. Read off the UI thread, for the scan shown only, and dropped
// when another image is shown or the editor is hidden.
struct BookScanDetail {
  std::vector<QImage> levels;  // [0] the largest kept; each next one half its size
  double scale{1.0};           // levels[0] pixels per scan pixel: 1 unless the scan is over the budget
};

// What the workers that read a scan for the editor share with it. A worker opens the scan
// file only under `file_mutex` and only while `generation` is still its own, so the wizard
// can replace or delete that file (a rescan, Delete) after raising the generation under the
// same mutex: no worker holds the file open then, and none opens it afterwards.
struct BookScanDetailState {
  std::mutex file_mutex;
  quint64 generation{0};
};

// The upright scan at `path` with its halved copies down to `stop_scale` (the scale of the
// screen-sized copy, which serves every zoom below it). nullopt when the request is no
// longer the newest one or the file cannot be read.
std::optional<BookScanDetail> load_book_scan_detail(BookScanDetailState& state, quint64 generation, const QString& path,
                                                    int turns, double stop_scale) {
  QByteArray bytes;
  {
    const std::scoped_lock lock(state.file_mutex);
    if (state.generation != generation) {
      return std::nullopt;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      return std::nullopt;
    }
    bytes = file.readAll();
  }
  QImage image;
  {
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(false);
    image = reader.read();
  }
  bytes.clear();
  if (image.isNull()) {
    return std::nullopt;
  }
  // Formats the painter draws without converting on every repaint.
  if (image.format() != QImage::Format_RGB32 && image.format() != QImage::Format_ARGB32 &&
      image.format() != QImage::Format_Grayscale8) {
    image = image.convertToFormat(image.format() == QImage::Format_Mono || image.format() == QImage::Format_MonoLSB
                                      ? QImage::Format_Grayscale8
                                      : QImage::Format_RGB32);
  }
  BookScanDetail detail;
  // Bounded memory: a scan larger than the budget is kept reduced. Tests set a small
  // budget (PATCHY_BOOK_SCAN_DETAIL_BYTES) to reach this with a small scan.
  const qint64 test_budget = qEnvironmentVariable("PATCHY_BOOK_SCAN_DETAIL_BYTES").toLongLong();
  const qint64 budget = test_budget > 0 ? test_budget : kDetailMaxBytes;
  const qint64 needed = image.sizeInBytes();
  if (needed > budget) {
    detail.scale = std::sqrt(static_cast<double>(budget) / static_cast<double>(needed));
    image = image.scaled(std::max(1, static_cast<int>(image.width() * detail.scale)),
                         std::max(1, static_cast<int>(image.height() * detail.scale)), Qt::IgnoreAspectRatio,
                         Qt::SmoothTransformation);
  }
  const int normalized = ((turns % 4) + 4) % 4;
  if (normalized != 0) {
    // Clockwise quarter turns, as rotated_quarter_turns turns the screen-sized copy.
    image = image.transformed(QTransform().rotate(90.0 * normalized));
  }
  const int full_width = std::max(1, static_cast<int>(std::lround(image.width() / detail.scale)));
  detail.scale = static_cast<double>(image.width()) / full_width;
  detail.levels.push_back(std::move(image));
  while (detail.levels.size() < 8) {
    const QImage& last = detail.levels.back();
    const QSize half((last.width() + 1) / 2, (last.height() + 1) / 2);
    if (half.width() < 64 || half.height() < 64 ||
        static_cast<double>(half.width()) / full_width <= stop_scale) {
      break;
    }
    detail.levels.push_back(last.scaled(half, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
  }
  return detail;
}

}  // namespace

// The scan with its editable boxes: the cover outline and two spine lines, a spread
// and its gutter, or one page. Drag inside a box to move it, near an edge to move that
// edge, near a line to move the line. Coordinates are the full upright scan's.
//
// Zoom and pan are ZoomableImagePreview's (docs/book-scan-zoom.md): the wheel zooms at the
// pointer and a drag with the middle or the right button moves the view, while the left
// button keeps editing the boxes. Its logical size is the scan in device-independent
// pixels, so 100% is one scan pixel per screen pixel on a scaled display too. The view
// never takes the focus: Space stays the wizard's Scan.
//
// Fit shows the scan and the whole box: a box that reaches past the scan makes the view
// zoom out, so every edge stays in sight and can be grabbed. The view is fixed from the
// press of a drag to its release, so the pointer keeps its place on the scan while the
// box changes under it. The part of the box that lies past the scan holds no scan data and
// is drawn as hatched white: that is what a page gets there.
//
// Up to the screen-sized copy's scale the editor draws that copy; zoomed in further it
// draws the scan's own pixels, read in a worker once the zoom first needs them.
class BookScanPreview final : public ZoomableImagePreview {
public:
  enum class Kind { Cover, Spread, Page };

  explicit BookScanPreview(QWidget* parent)
      : ZoomableImagePreview(parent), detail_state_(std::make_shared<BookScanDetailState>()) {
    setMinimumSize(360, 260);
    setMouseTracking(true);
    // Space scans and the wizard's shortcuts stay with its buttons.
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::ArrowCursor);
    // The left button edits the boxes; the middle and the right one move the view.
    set_pan_buttons(Qt::MiddleButton | Qt::RightButton);
    // Every motion of a pan repaints the scan: only the newest move of an event-loop pass
    // is applied (docs/interactive-previews-drag-coalescing.md).
    coalesce_widget_drag_moves(*this);
    const QString tip = QObject::tr("Drag a box, an edge or a line to move it. The mouse wheel zooms at the pointer, "
                                    "and a drag with the middle or right mouse button moves the view.");
    setToolTip(tip);
    setAccessibleDescription(tip);
    publish_state();
    publish_detail_state();
  }

  std::function<void()> on_edited;
  // A left press that may start a drag of a box or a line, before the box is read for it.
  std::function<void()> on_press;

  // `display` is a copy of the scan at any scale; boxes are in `full_size` coordinates.
  // `detail_path` is the scan's file and `detail_turns` the quarter turns that make it
  // upright: what the editor reads when the zoom asks for more than `display` holds. The
  // same image set again (a refresh after an edit) keeps the view; another one, a rescan
  // or a changed turn (each a new `display`) returns to Fit.
  void set_image(const QImage& display, QSize full_size, const QString& detail_path = {}, int detail_turns = 0) {
    if (display.isNull() || full_size.isEmpty()) {
      clear_image();
      return;
    }
    if (!display_.isNull() && display.cacheKey() == display_key_ && full_size == full_size_ &&
        detail_path == detail_path_ && detail_turns == detail_turns_) {
      return;
    }
    release_detail();
    display_key_ = display.cacheKey();
    full_size_ = full_size;
    detail_path_ = detail_path;
    detail_turns_ = detail_turns;
    const int longest = std::max(display.width(), display.height());
    const double scale = longest > kViewLongestSide ? static_cast<double>(kViewLongestSide) / longest : 1.0;
    display_ = scale < 1.0 ? display.scaled(display.size() * scale, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                           : display;
    display_scale_ = static_cast<double>(display_.width()) / full_size_.width();
    wheel_remainder_ = 0;
    // Fit first: a view still zoomed in from the image before would ask for this image's
    // full scan the moment its size is set.
    zoom_to_fit();
    set_logical_size(logical_scan_size());
    update_view();
    update();
  }
  void clear_image() {
    release_detail();
    display_ = QImage();
    display_key_ = 0;
    full_size_ = QSize();
    detail_path_.clear();
    detail_turns_ = 0;
    set_view_bounds({});
    set_logical_size({});
    zoom_to_fit();
    update();
  }
  // Drops the full scan read for the zoom and stops a read in flight from opening the scan
  // file: called before that file is replaced or deleted. The editor reads it again when
  // its zoom still needs it.
  void release_detail() {
    {
      const std::scoped_lock lock(detail_state_->file_mutex);
      detail_generation_ = ++detail_state_->generation;
    }
    detail_ = {};
    detail_load_ = DetailLoad::None;
    publish_detail_state();
    update();
  }
  void set_kind(Kind kind) { kind_ = kind; }
  void set_box(const OrientedBox& box) {
    box_ = box;
    update_view();
    update();
  }
  void set_lines(double first, double second) {
    line_a_ = first;
    line_b_ = second;
    update();
  }
  // The binding margin, in the full scan's pixels. A spread: the strip left out on each side
  // of the gutter line. A cover: the strip left out next to each spine line, on the side of
  // that line's own cover. It follows the lines and the box while they are dragged.
  void set_binding_margin(double pixels) {
    binding_margin_ = std::isfinite(pixels) ? std::max(0.0, pixels) : 0.0;
    update();
  }
  // Names drawn over the two outer parts of a cover (the covers either side of the spine).
  void set_region_labels(const QString& left, const QString& right) {
    left_label_ = left;
    right_label_ = right;
    update();
  }
  [[nodiscard]] const OrientedBox& box() const { return box_; }
  [[nodiscard]] double line_a() const { return line_a_; }
  [[nodiscard]] double line_b() const { return line_b_; }

protected:
  void paint_backdrop(QPainter& painter) override { painter.fillRect(rect(), palette().window()); }

  void paint_content(QPainter& painter, const QRectF&) override {
    if (display_.isNull() || full_size_.isEmpty()) {
      publish_drawn_source(QRect(), 0.0);
      return;
    }
    // A zoom that began while the editor could not read (hidden, a file being replaced).
    request_detail();
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF target = image_rect();
    draw_scan(painter, target);
    const auto corners = oriented_box_corners(box_);
    QPolygonF polygon;
    for (int i = 0; i < 4; ++i) {
      polygon << to_widget({corners[static_cast<std::size_t>(i * 2)], corners[static_cast<std::size_t>(i * 2 + 1)]});
    }
    // Shade what lies outside the box so the kept area stands out. Only the part in view:
    // zoomed in, the scan's rectangle is far larger than the widget.
    const QRectF view = QRectF(rect()).adjusted(-4.0, -4.0, 4.0, 4.0);
    QPainterPath outside;
    outside.addRect(target);
    QPainterPath inside;
    inside.addPolygon(polygon);
    inside.closeSubpath();
    QPainterPath in_view;
    in_view.addRect(view);
    // The box past the scan: no scan data there, so the page is white. Hatched, so it is
    // not taken for a white part of the scan.
    const QPainterPath no_data = inside.subtracted(outside).intersected(in_view);
    if (!no_data.isEmpty()) {
      painter.fillPath(no_data, QColor(255, 255, 255));  // color-literal-ok: the page's white where the scan holds nothing
      painter.fillPath(no_data, QBrush(QColor(0, 0, 0, 90), Qt::BDiagPattern));  // color-literal-ok: hatch over that white
    }
    painter.fillPath(outside.intersected(in_view).subtracted(inside), QColor(0, 0, 0, 110));  // color-literal-ok: shade over scan content
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(255, 255, 255), 2.0));  // color-literal-ok: outline over scan content
    painter.drawPolygon(polygon);
    painter.setPen(QPen(QColor(0, 0, 0), 1.0, Qt::DashLine));  // color-literal-ok: outline over scan content
    painter.drawPolygon(polygon);
    const auto draw_line = [&](double fraction, const QColor& color) {
      const auto ends = line_ends(fraction);
      painter.setPen(QPen(color, 2.0));
      painter.drawLine(to_widget(ends.first), to_widget(ends.second));
    };
    // A strip no page takes, between two fractions of the box's width: shaded like the
    // outside, with a dashed line at each end that is the margin's own edge.
    const auto shade_strip = [&](double from_fraction, double to_fraction, const QColor& edge, bool from_edge,
                                 bool to_edge) {
      const auto from = line_ends(std::clamp(from_fraction, 0.0, 1.0));
      const auto to = line_ends(std::clamp(to_fraction, 0.0, 1.0));
      QPolygonF strip;
      strip << to_widget(from.first) << to_widget(to.first) << to_widget(to.second) << to_widget(from.second);
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 110));  // color-literal-ok: shade over scan content
      painter.drawPolygon(strip);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(edge, 1.0, Qt::DashLine));
      if (from_edge) {
        painter.drawLine(to_widget(from.first), to_widget(from.second));
      }
      if (to_edge) {
        painter.drawLine(to_widget(to.first), to_widget(to.second));
      }
    };
    const double margin = box_.width > 0.0 ? binding_margin_ / box_.width : 0.0;
    if (kind_ == Kind::Cover) {
      const double first = std::min(line_a_, line_b_);
      const double second = std::max(line_a_, line_b_);
      if (margin > 0.0) {
        // Outward of each spine line: the left cover ends before its strip and the right
        // cover starts after its own.
        const QColor edge(255, 200, 0);  // color-literal-ok: margin edge over scan content
        shade_strip(first - margin, first, edge, true, false);
        shade_strip(second, second + margin, edge, false, true);
      }
      draw_line(line_a_, QColor(255, 200, 0));  // color-literal-ok: spine marker over scan content
      draw_line(line_b_, QColor(255, 200, 0));  // color-literal-ok: spine marker over scan content
      draw_label(painter, first / 2.0, left_label_);
      draw_label(painter, (second + 1.0) / 2.0, right_label_);
    } else if (kind_ == Kind::Spread) {
      if (margin > 0.0) {
        // The strip beside the divider that no page takes.
        const QColor edge(0, 200, 255);  // color-literal-ok: margin edge over scan content
        shade_strip(line_a_ - margin, line_a_ + margin, edge, true, true);
      }
      draw_line(line_a_, QColor(0, 200, 255));  // color-literal-ok: gutter marker over scan content
    }
  }

  [[nodiscard]] QCursor interaction_cursor(bool is_panning) const override {
    return is_panning ? Qt::ClosedHandCursor : Qt::ArrowCursor;
  }

  void view_changed() override {
    // Where the scan is shown: the box drawing and the hit tests use it, and so do tests
    // that drive the editor with the mouse.
    const QRectF shown = displayed_rect();
    view_origin_ = shown.topLeft();
    view_scale_ = full_size_.isEmpty() ? 1.0 : shown.width() / full_size_.width();
    setProperty("bookScanViewOrigin", view_origin_);
    setProperty("bookScanViewScale", view_scale_);
    request_detail();
  }

  bool event(QEvent* event) override {
    if (event->type() == QEvent::DevicePixelRatioChange && !full_size_.isEmpty()) {
      // 100% is one scan pixel per screen pixel on the new screen too.
      set_logical_size(logical_scan_size());
      update_view();
    } else if (event->type() == QEvent::NativeGesture) {
      // A trackpad pinch zooms at the pointer.
      auto* gesture = static_cast<QNativeGestureEvent*>(event);
      if (gesture->gestureType() == Qt::ZoomNativeGesture) {
        if (!display_.isNull() && drag_ == Drag::None && !panning()) {
          zoom_to(zoom() * (1.0 + gesture->value()), gesture->position());
        }
        event->accept();
        return true;
      }
    }
    return ZoomableImagePreview::event(event);
  }

  void hideEvent(QHideEvent* event) override {
    // Another step is shown: the full scan is not kept for a view nobody sees.
    release_detail();
    ZoomableImagePreview::hideEvent(event);
  }

  void wheelEvent(QWheelEvent* event) override {
    event->accept();
    // The view holds still under a box drag and under a pan.
    if (display_.isNull() || drag_ != Drag::None || panning()) {
      return;
    }
    if (CanvasWidget::wheel_event_is_continuous_scroll(*event)) {
      // A trackpad's two-finger scroll moves the view, as on the canvas; with Ctrl or Alt
      // held it zooms in proportion to the travel.
      if ((event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) != 0) {
        zoom_to(zoom() * CanvasWidget::wheel_zoom_factor(*event), event->position());
      } else {
        pan_by(event->pixelDelta().isNull() ? QPointF(event->angleDelta()) / 8.0 : QPointF(event->pixelDelta()));
      }
      return;
    }
    // A wheel: one zoom step per notch at the pointer. Alt moves the step onto the x axis on
    // Windows and Linux; a wheel that reports fractions of a notch adds them up.
    const QPoint angle = event->angleDelta();
    const int delta = angle.y() != 0 ? angle.y() : angle.x();
    if (delta == 0) {
      return;
    }
    if ((delta > 0) != (wheel_remainder_ > 0)) {
      wheel_remainder_ = 0;
    }
    wheel_remainder_ += delta;
    const int steps = wheel_remainder_ / 120;
    wheel_remainder_ -= steps * 120;
    for (int step = 0; step < std::abs(steps); ++step) {
      zoom_step(steps > 0 ? 1 : -1, event->position());
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton) {
      // The middle or the right button moves the view, but never under a box drag: the
      // scan stays where it is under the pointer until the box is let go.
      if (drag_ == Drag::None && !display_.isNull()) {
        ZoomableImagePreview::mousePressEvent(event);
      } else {
        event->accept();
      }
      return;
    }
    // A left press during a pan starts no box drag.
    if (display_.isNull() || panning() || drag_ != Drag::None) {
      event->accept();
      return;
    }
    // Before the drag reads the box: what the wizard still has to apply to it (a Tilt
    // being typed) is applied now.
    if (on_press) {
      on_press();
    }
    drag_ = hit_test(event->position());
    press_ = to_image(event->position());
    press_box_ = box_;
    press_line_a_ = line_a_;
    press_line_b_ = line_b_;
  }
  void mouseDoubleClickEvent(QMouseEvent* event) override {
    // The second press of a fast pair is a press like the first; it never toggles Fit.
    mousePressEvent(event);
  }
  void mouseMoveEvent(QMouseEvent* event) override {
    if (panning()) {
      ZoomableImagePreview::mouseMoveEvent(event);
      return;
    }
    if (drag_ != Drag::None && (event->buttons() & Qt::LeftButton) == 0) {
      // The release went elsewhere (a popup took the mouse): the drag ends where it stands.
      finish_drag();
    }
    if (drag_ == Drag::None) {
      update_hover_cursor(event->position());
      return;
    }
    const QPointF now = to_image(event->position());
    if (drag_ == Drag::LineEither) {
      // Both spine lines under the press: the drag direction picks one.
      const double moved = (now.x() - press_.x()) * std::cos(press_box_.angle_degrees * kPi / 180.0) +
                           (now.y() - press_.y()) * std::sin(press_box_.angle_degrees * kPi / 180.0);
      if (std::abs(moved) < 1e-9) {
        return;
      }
      drag_ = (moved < 0.0) == (line_a_ <= line_b_) ? Drag::LineA : Drag::LineB;
    }
    const double radians = press_box_.angle_degrees * kPi / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const double dx = now.x() - press_.x();
    const double dy = now.y() - press_.y();
    const double along = dx * c + dy * s;    // along the box's x axis
    const double across = -dx * s + dy * c;  // along its y axis
    OrientedBox box = press_box_;
    const auto shift = [&](double local_x, double local_y) {
      box.center_x += local_x * c - local_y * s;
      box.center_y += local_x * s + local_y * c;
    };
    switch (drag_) {
      case Drag::Move:
        box.center_x += dx;
        box.center_y += dy;
        break;
      case Drag::Left:
        box.width = std::max(8.0, press_box_.width - along);
        shift((press_box_.width - box.width) / 2.0, 0.0);
        break;
      case Drag::Right:
        box.width = std::max(8.0, press_box_.width + along);
        shift((box.width - press_box_.width) / 2.0, 0.0);
        break;
      case Drag::Top:
        box.height = std::max(8.0, press_box_.height - across);
        shift(0.0, (press_box_.height - box.height) / 2.0);
        break;
      case Drag::Bottom:
        box.height = std::max(8.0, press_box_.height + across);
        shift(0.0, (box.height - press_box_.height) / 2.0);
        break;
      case Drag::LineA:
        line_a_ = std::clamp(press_line_a_ + along / press_box_.width, 0.0, 1.0);
        break;
      case Drag::LineB:
        line_b_ = std::clamp(press_line_b_ + along / press_box_.width, 0.0, 1.0);
        break;
      case Drag::LineEither:
      case Drag::None:
        break;
    }
    if (drag_ != Drag::LineA && drag_ != Drag::LineB) {
      box_ = box;
    }
    update();
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton) {
      ZoomableImagePreview::mouseReleaseEvent(event);
      if (!panning() && drag_ == Drag::None) {
        update_hover_cursor(event->position());
      }
      return;
    }
    if (drag_ != Drag::None) {
      finish_drag();
    }
  }

private:
  enum class Drag { None, Move, Left, Right, Top, Bottom, LineA, LineB, LineEither };
  enum class DetailLoad { None, Loading, Ready, Failed };

  void finish_drag() {
    drag_ = Drag::None;
    // The drag is over: at Fit the view may move again, to show the box as it is now.
    update_view();
    update();
    // A spine line dragged across the other one: they stay ordered left to right. A
    // spread has one gutter line (line_b_ only mirrors its old place), so never swap there.
    if (kind_ == Kind::Cover && line_a_ > line_b_) {
      std::swap(line_a_, line_b_);
    }
    if (on_edited) {
      on_edited();
    }
  }

  void update_hover_cursor(QPointF position) {
    const Drag hover = display_.isNull() ? Drag::None : hit_test(position);
    setCursor(hover == Drag::Move               ? Qt::SizeAllCursor
              : hover == Drag::None             ? Qt::ArrowCursor
              : (hover == Drag::Top || hover == Drag::Bottom) ? Qt::SizeVerCursor
                                                             : Qt::SizeHorCursor);
  }

  void draw_label(QPainter& painter, double fraction, const QString& text) const {
    if (text.isEmpty()) {
      return;
    }
    const double radians = box_.angle_degrees * kPi / 180.0;
    const double local_x = (fraction - 0.5) * box_.width;
    const QPointF at = to_widget({box_.center_x + local_x * std::cos(radians), box_.center_y + local_x * std::sin(radians)});
    QRectF plate = QFontMetricsF(painter.font()).boundingRect(text).adjusted(-6.0, -3.0, 6.0, 3.0);
    plate.moveCenter(at);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 170));  // color-literal-ok: label plate over scan content
    painter.drawRoundedRect(plate, 4.0, 4.0);
    painter.setPen(QColor(255, 255, 255));  // color-literal-ok: label text over scan content
    painter.drawText(plate, Qt::AlignCenter, text);
    painter.setBrush(Qt::NoBrush);
  }

  // The scan at 100%, in device-independent pixels: the preview's zoom 1 is then one scan
  // pixel per screen pixel whatever the display's scale.
  [[nodiscard]] QSize logical_scan_size() const {
    const double ratio = std::max(devicePixelRatioF(), 0.01);
    return {std::max(1, static_cast<int>(std::lround(full_size_.width() / ratio))),
            std::max(1, static_cast<int>(std::lround(full_size_.height() / ratio)))};
  }

  // What Fit shows and the pan is held to: the scan and, where the box reaches past the
  // scan, the box too. Not during a drag: the scan must stay where it is under the pointer
  // until the button is released.
  void update_view() {
    if (drag_ != Drag::None) {
      return;
    }
    QRectF bounds;
    if (!display_.isNull() && !full_size_.isEmpty() && box_.width > 0.0 && box_.height > 0.0) {
      const QRectF content(0.0, 0.0, full_size_.width(), full_size_.height());
      const auto corners = oriented_box_corners(box_);
      QPolygonF polygon;
      for (int i = 0; i < 4; ++i) {
        polygon << QPointF(corners[static_cast<std::size_t>(i * 2)], corners[static_cast<std::size_t>(i * 2 + 1)]);
      }
      const QRectF box_bounds = polygon.boundingRect();
      // Half a pixel of rounding does not count as past the scan.
      if (!content.adjusted(-0.5, -0.5, 0.5, 0.5).contains(box_bounds)) {
        // In the preview's logical units. With room around it, so an edge at the border of
        // the view can still be grabbed.
        const double unit = static_cast<double>(logical_size().width()) / full_size_.width();
        const QRectF all = content.united(box_bounds);
        bounds = QRectF(all.topLeft() * unit, all.size() * unit);
      }
    }
    set_view_bounds(bounds, kViewMargin);
  }

  // Draws the part of the scan that is in view: from the screen-sized copy up to that
  // copy's scale, from the scan's own pixels (the copy of them that fits best) beyond it.
  void draw_scan(QPainter& painter, const QRectF& target) {
    const QRectF visible = target.intersected(QRectF(rect()));
    if (visible.isEmpty() || view_scale_ <= 0.0) {
      publish_drawn_source(QRect(), 0.0);
      return;
    }
    const double device_scale = view_scale_ * devicePixelRatioF();  // screen pixels per scan pixel
    const QImage* source = &display_;
    bool own_pixels = false;
    if (detail_load_ == DetailLoad::Ready && !detail_.levels.empty() && device_scale > display_scale_ * kDetailZoomSlack &&
        detail_.scale > display_scale_) {
      std::size_t level = 0;
      const auto level_scale = [this](std::size_t at) {
        return static_cast<double>(detail_.levels[at].width()) / full_size_.width();
      };
      while (level + 1 < detail_.levels.size() && level_scale(level + 1) >= device_scale) {
        ++level;
      }
      source = &detail_.levels[level];
      own_pixels = level == 0 && detail_.scale >= 1.0;
    }
    const double source_scale = static_cast<double>(source->width()) / full_size_.width();
    const double per_widget = source_scale / view_scale_;  // source pixels per widget pixel
    const QRect wanted = QRectF((visible.topLeft() - target.topLeft()) * per_widget, visible.size() * per_widget)
                             .toAlignedRect()
                             .adjusted(-1, -1, 1, 1);
    const QRect from = wanted.intersected(source->rect());
    publish_drawn_source(from, source_scale);
    if (from.isEmpty()) {
      return;
    }
    const QRectF to(target.topLeft() + QPointF(from.topLeft()) / per_widget, QSizeF(from.size()) / per_widget);
    // Smooth, except where the scan's own pixels are shown as whole pixels or at twice
    // their size and more: those stay exact, as on the canvas (docs/view-navigation.md).
    const double magnified = device_scale / source_scale;
    const bool exact = own_pixels && (magnified >= 2.0 - 1e-6 || std::abs(magnified - 1.0) < 1e-3);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !exact);
    painter.drawImage(to, *source, from);
  }

  // For tests: the part of the image the last repaint drew from, in that image's pixels, and
  // its pixels per scan pixel (0 when nothing was drawn). A repaint reads what is in view, so
  // far in this is the widget's size at that zoom, not the scan. Qt sends no change event for
  // an unchanged value, so a repaint of the same view costs nothing here.
  void publish_drawn_source(const QRect& from, double source_scale) {
    setProperty("bookScanDrawnSource", from);
    setProperty("bookScanDrawnScale", from.isEmpty() ? 0.0 : source_scale);
  }

  // Reads the scan itself once the zoom shows more than the screen-sized copy holds.
  void request_detail() {
    if (detail_load_ != DetailLoad::None || detail_path_.isEmpty() || display_.isNull() || fit_mode() ||
        !isVisible()) {
      return;
    }
    if (view_scale_ * devicePixelRatioF() <= display_scale_ * kDetailZoomSlack) {
      return;
    }
    detail_load_ = DetailLoad::Loading;
    {
      const std::scoped_lock lock(detail_state_->file_mutex);
      detail_generation_ = ++detail_state_->generation;
    }
    publish_detail_state();
    auto* app = QCoreApplication::instance();
    const QPointer<BookScanPreview> guard(this);
    run_tracked_background_worker([state = detail_state_, generation = detail_generation_, path = detail_path_,
                                   turns = detail_turns_, stop_scale = display_scale_, app, guard] {
      auto detail = load_book_scan_detail(*state, generation, path, turns, stop_scale);
      QMetaObject::invokeMethod(
          app,
          [guard, generation, detail = std::move(detail)]() mutable {
            if (guard) {
              guard->detail_loaded(generation, std::move(detail));
            }
          },
          Qt::QueuedConnection);
    });
  }

  void detail_loaded(quint64 generation, std::optional<BookScanDetail> detail) {
    if (generation != detail_generation_) {
      // Another scan, another turn or a rescan since the request: not this image's pixels.
      ++stale_loads_;
      publish_detail_state();
      return;
    }
    if (detail && !detail->levels.empty()) {
      detail_ = std::move(*detail);
      detail_load_ = DetailLoad::Ready;
    } else {
      // The screen-sized copy stays; no retry for this image.
      detail_load_ = DetailLoad::Failed;
    }
    publish_detail_state();
    update();
  }

  // For tests: what the editor holds of the full scan, and the reads it dropped as stale.
  void publish_detail_state() {
    setProperty("bookScanDetailState", detail_load_ == DetailLoad::Ready     ? QStringLiteral("ready")
                                       : detail_load_ == DetailLoad::Loading ? QStringLiteral("loading")
                                       : detail_load_ == DetailLoad::Failed  ? QStringLiteral("failed")
                                                                             : QStringLiteral("none"));
    setProperty("bookScanDetailScale", detail_load_ == DetailLoad::Ready ? detail_.scale : 0.0);
    qint64 bytes = 0;
    for (const QImage& level : detail_.levels) {
      bytes += level.sizeInBytes();
    }
    setProperty("bookScanDetailBytes", bytes);
    setProperty("bookScanDetailStaleLoads", stale_loads_);
  }

  [[nodiscard]] QRectF image_rect() const {
    return {view_origin_.x(), view_origin_.y(), full_size_.width() * view_scale_, full_size_.height() * view_scale_};
  }
  [[nodiscard]] double view_scale() const { return view_scale_; }
  [[nodiscard]] QPointF to_widget(QPointF image) const { return view_origin_ + image * view_scale_; }
  [[nodiscard]] QPointF to_image(QPointF widget) const {
    return view_scale_ > 0.0 ? (widget - view_origin_) / view_scale_ : QPointF();
  }
  [[nodiscard]] std::pair<QPointF, QPointF> line_ends(double fraction) const {
    const double radians = box_.angle_degrees * kPi / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const double local_x = (fraction - 0.5) * box_.width;
    const double half = box_.height / 2.0;
    return {{box_.center_x + local_x * c + half * s, box_.center_y + local_x * s - half * c},
            {box_.center_x + local_x * c - half * s, box_.center_y + local_x * s + half * c}};
  }
  [[nodiscard]] Drag hit_test(QPointF widget) const {
    const QPointF point = to_image(widget);
    // Screen pixels at every zoom.
    const double tolerance = 8.0 / std::max(view_scale(), 1e-6);
    const double radians = box_.angle_degrees * kPi / 180.0;
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    const double dx = point.x() - box_.center_x;
    const double dy = point.y() - box_.center_y;
    const double local_x = dx * c + dy * s;
    const double local_y = -dx * s + dy * c;
    const double half_w = box_.width / 2.0;
    const double half_h = box_.height / 2.0;
    const bool within_y = std::abs(local_y) <= half_h + tolerance;
    const bool within_x = std::abs(local_x) <= half_w + tolerance;
    if (kind_ != Kind::Page && within_y) {
      const double to_a = std::abs(local_x - (line_a_ - 0.5) * box_.width);
      const double to_b = kind_ == Kind::Cover ? std::abs(local_x - (line_b_ - 0.5) * box_.width) : tolerance * 2.0;
      if (to_a <= tolerance || to_b <= tolerance) {
        // The nearer line; lines on top of each other wait for the drag direction.
        if (std::abs(to_a - to_b) < 1.0) {
          return Drag::LineEither;
        }
        return to_a < to_b ? Drag::LineA : Drag::LineB;
      }
    }
    if (within_y && std::abs(local_x + half_w) <= tolerance) {
      return Drag::Left;
    }
    if (within_y && std::abs(local_x - half_w) <= tolerance) {
      return Drag::Right;
    }
    if (within_x && std::abs(local_y + half_h) <= tolerance) {
      return Drag::Top;
    }
    if (within_x && std::abs(local_y - half_h) <= tolerance) {
      return Drag::Bottom;
    }
    if (std::abs(local_x) < half_w && std::abs(local_y) < half_h) {
      return Drag::Move;
    }
    return Drag::None;
  }

  // Widget pixels kept free around a box that reaches past the scan.
  static constexpr double kViewMargin = 14.0;
  // The zoom must pass the screen-sized copy's scale by this much before the scan is read.
  static constexpr double kDetailZoomSlack = 1.0005;

  Kind kind_{Kind::Spread};
  QImage display_;
  qint64 display_key_{0};
  // display_ pixels per scan pixel.
  double display_scale_{1.0};
  QSize full_size_;
  // Where the scan's top left corner is drawn, and widget pixels per scan pixel.
  QPointF view_origin_;
  double view_scale_{1.0};
  OrientedBox box_;
  double line_a_{0.5};
  double line_b_{0.5};
  double binding_margin_{0.0};
  QString left_label_;
  QString right_label_;
  Drag drag_{Drag::None};
  QPointF press_;
  OrientedBox press_box_;
  double press_line_a_{0.5};
  double press_line_b_{0.5};
  int wheel_remainder_{0};
  // The full scan for the zoom: its file, the read in flight and what was read.
  QString detail_path_;
  int detail_turns_{0};
  std::shared_ptr<BookScanDetailState> detail_state_;
  quint64 detail_generation_{0};
  DetailLoad detail_load_{DetailLoad::None};
  BookScanDetail detail_;
  int stale_loads_{0};
};

// The scanning step's page strip. The wizard owns its highlight (whole scans, both pages of
// a spread together), so a click is only reported, with the modifiers of its own event, and
// the view's item selection by mouse is not used. A click is a left press and release on
// the same thing: the same page, or the strip's empty space both times. These handlers see
// the viewport's events only, so the scroll bar keeps its own clicks.
class BookPageStrip final : public QListWidget {
public:
  explicit BookPageStrip(QWidget* parent) : QListWidget(parent) {}

  // The row clicked and that click's modifiers.
  std::function<void(int, Qt::KeyboardModifiers)> on_page_clicked;
  // A click on the strip's empty space, beside the pages, and that click's modifiers.
  std::function<void(Qt::KeyboardModifiers)> on_empty_clicked;

protected:
  void mousePressEvent(QMouseEvent* event) override {
    // Another button pressed meanwhile ends a left press: no click comes of it.
    pressed_row_ = event->button() == Qt::LeftButton ? std::optional<int>(row_at(event->position().toPoint()))
                                                     : std::nullopt;
    event->accept();
  }
  void mouseMoveEvent(QMouseEvent* event) override { event->accept(); }
  void mouseDoubleClickEvent(QMouseEvent* event) override {
    // The second press of a fast pair of clicks is a click like the first.
    mousePressEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    event->accept();
    if (event->button() != Qt::LeftButton) {
      return;
    }
    // No press before it (kNoRow is a press on empty space, not "no press"), or a release
    // somewhere else than the press: not a click.
    const std::optional<int> pressed = std::exchange(pressed_row_, std::nullopt);
    if (!pressed || *pressed != row_at(event->position().toPoint())) {
      return;
    }
    if (*pressed != kNoRow) {
      if (on_page_clicked) {
        on_page_clicked(*pressed, event->modifiers());
      }
    } else if (on_empty_clicked) {
      on_empty_clicked(event->modifiers());
    }
  }

private:
  static constexpr int kNoRow = -1;

  [[nodiscard]] int row_at(const QPoint& point) const {
    const QListWidgetItem* item = itemAt(point);
    return item != nullptr ? row(item) : kNoRow;
  }

  // The row a left press landed on, kNoRow for empty space; nothing while no press is held.
  std::optional<int> pressed_row_;
};

// The review step's page thumbnails. A drag moves the selected pages to the gap under
// the drop, shown as a bar; the items keep their grid places (an icon view would
// otherwise just move icons around without changing the order).
class BookPagesList final : public QListWidget {
public:
  static constexpr const char* kMimeType = "application/x-patchy-book-pages";

  explicit BookPagesList(QWidget* parent) : QListWidget(parent) {
    setViewMode(QListView::IconMode);
    // Static first: it turns dragging and the viewport's drops off; InternalMove turns
    // dragging back on, but drops only on the list itself, not its viewport.
    setMovement(QListView::Static);
    setDragDropMode(QAbstractItemView::InternalMove);
    viewport()->setAcceptDrops(true);
    setDefaultDropAction(Qt::MoveAction);
  }

  // Rows in the order shown, and the row they go before (count() for the end).
  std::function<void(const std::vector<int>&, int)> on_move;

  // What a drag of `rows` carries; a drop is taken only from this list.
  [[nodiscard]] QByteArray drag_payload(const std::vector<int>& rows) const {
    QStringList parts;
    for (const int row : rows) {
      parts << QString::number(row);
    }
    return QByteArray::number(reinterpret_cast<quintptr>(this)) + ':' + parts.join(QLatin1Char(',')).toLatin1();
  }

  // The gap a drop at `pos` (viewport coordinates) falls into: before the nearest page
  // when left of its middle, after it otherwise.
  [[nodiscard]] int insertion_row(QPoint pos) const {
    const int rows = count();
    int best = -1;
    qint64 best_score = std::numeric_limits<qint64>::max();
    for (int row = 0; row < rows; ++row) {
      const QRect rect = visualItemRect(item(row));
      const int dy = pos.y() < rect.top() ? rect.top() - pos.y() : pos.y() > rect.bottom() ? pos.y() - rect.bottom() : 0;
      const qint64 score = static_cast<qint64>(dy) * 100000 + std::abs(pos.x() - rect.center().x());
      if (score < best_score) {
        best_score = score;
        best = row;
      }
    }
    if (best < 0) {
      return 0;
    }
    return pos.x() < visualItemRect(item(best)).center().x() ? best : best + 1;
  }

protected:
  void startDrag(Qt::DropActions) override {
    std::vector<int> rows;
    for (int row = 0; row < count(); ++row) {
      if (item(row)->isSelected()) {
        rows.push_back(row);
      }
    }
    if (rows.empty()) {
      return;
    }
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kMimeType), drag_payload(rows));
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    QListWidgetItem* lead = currentItem() != nullptr && currentItem()->isSelected() ? currentItem() : item(rows.front());
    const QPixmap pixmap = lead->icon().pixmap(iconSize());
    if (!pixmap.isNull()) {
      drag->setPixmap(pixmap);
      drag->setHotSpot(QPoint(pixmap.width() / 2, pixmap.height() / 2));
    }
    drag->exec(Qt::MoveAction, Qt::MoveAction);
    end_drag();
  }
  void dragEnterEvent(QDragEnterEvent* event) override {
    if (!dragged_rows(event->mimeData())) {
      event->ignore();
      return;
    }
    setState(DraggingState);
    event->setDropAction(Qt::MoveAction);
    event->accept();
  }
  void dragMoveEvent(QDragMoveEvent* event) override {
    if (!dragged_rows(event->mimeData())) {
      event->ignore();
      return;
    }
    const int row = insertion_row(event->position().toPoint());
    if (row != drop_row_) {
      drop_row_ = row;
      viewport()->update();
    }
    startAutoScroll();
    event->setDropAction(Qt::MoveAction);
    event->accept();
  }
  void dragLeaveEvent(QDragLeaveEvent*) override { end_drag(); }
  void dropEvent(QDropEvent* event) override {
    const auto rows = dragged_rows(event->mimeData());
    if (!rows) {
      event->ignore();
      return;
    }
    const int before = insertion_row(event->position().toPoint());
    end_drag();
    // The rows are moved here; the drag must not remove anything afterwards.
    event->setDropAction(Qt::MoveAction);
    event->accept();
    if (on_move) {
      on_move(*rows, before);
    }
  }
  void paintEvent(QPaintEvent* event) override {
    QListWidget::paintEvent(event);
    if (drop_row_ < 0 || count() == 0) {
      return;
    }
    const bool at_end = drop_row_ >= count();
    const QRect rect = visualItemRect(item(at_end ? count() - 1 : drop_row_));
    const int gap = std::max(2, spacing());
    const int x = at_end ? rect.right() + gap / 2 + 1 : rect.left() - gap / 2;
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    QColor halo = theme().drop_indicator_border;
    halo.setAlpha(180);
    painter.setPen(QPen(halo, 5, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPoint(x, rect.top() + 2), QPoint(x, rect.bottom() - 2));
    painter.setPen(QPen(theme().drop_indicator_bg, 3, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPoint(x, rect.top() + 2), QPoint(x, rect.bottom() - 2));
  }

private:
  [[nodiscard]] std::optional<std::vector<int>> dragged_rows(const QMimeData* mime) const {
    if (mime == nullptr || !mime->hasFormat(QString::fromLatin1(kMimeType))) {
      return std::nullopt;
    }
    const QByteArray payload = mime->data(QString::fromLatin1(kMimeType));
    const qsizetype colon = payload.indexOf(':');
    if (colon < 0 || payload.left(colon) != QByteArray::number(reinterpret_cast<quintptr>(this))) {
      return std::nullopt;
    }
    std::vector<int> rows;
    for (const QByteArray& part : payload.mid(colon + 1).split(',')) {
      bool ok = false;
      const int row = part.toInt(&ok);
      if (ok && row >= 0 && row < count()) {
        rows.push_back(row);
      }
    }
    if (rows.empty()) {
      return std::nullopt;
    }
    return rows;
  }
  void end_drag() {
    stopAutoScroll();
    setState(NoState);
    if (drop_row_ >= 0) {
      drop_row_ = -1;
      viewport()->update();
    }
  }

  int drop_row_{-1};
};

// The wizard's steps across the top of the window: done steps carry a check, the current
// one is filled with the accent. Painted from theme roles, so it follows the color scheme.
class BookScanStepBar final : public QWidget {
public:
  explicit BookScanStepBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("bookScanStepBar"));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  }

  void set_steps(QStringList names) {
    names_ = std::move(names);
    updateGeometry();
    update();
  }
  void set_current(int index) {
    current_ = index;
    update();
  }

  [[nodiscard]] QSize sizeHint() const override {
    return {480, static_cast<int>(std::ceil(2.0 * kRadius + 14.0 + QFontMetricsF(font()).height()))};
  }
  [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    if (names_.isEmpty()) {
      return;
    }
    const ThemePalette& colors = theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto count = static_cast<int>(names_.size());
    const double slot = width() / static_cast<double>(count);
    const double cy = kRadius + 3.0;
    for (int i = 0; i + 1 < count; ++i) {
      painter.setPen(QPen(i < current_ ? colors.accent : colors.panel_card_border, 2.0));
      painter.drawLine(QPointF(slot * (i + 0.5) + kRadius + 6.0, cy), QPointF(slot * (i + 1.5) - kRadius - 6.0, cy));
    }
    QFont number_font = font();
    number_font.setBold(true);
    for (int i = 0; i < count; ++i) {
      const QPointF center(slot * (i + 0.5), cy);
      const bool done = i < current_;
      const bool now = i == current_;
      painter.setPen(QPen(now || done ? colors.accent : colors.panel_card_border, 2.0));
      painter.setBrush(now ? QBrush(colors.accent) : done ? QBrush(colors.panel_card_bg) : QBrush(Qt::NoBrush));
      painter.drawEllipse(center, kRadius, kRadius);
      if (done) {
        QPainterPath check;
        check.moveTo(center + QPointF(-5.5, 0.5));
        check.lineTo(center + QPointF(-1.5, 4.5));
        check.lineTo(center + QPointF(6.0, -4.5));
        painter.setPen(QPen(colors.accent, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(check);
      } else {
        painter.setFont(number_font);
        painter.setPen(now ? colors.text_on_accent : colors.hint_text);
        painter.drawText(QRectF(center.x() - kRadius, center.y() - kRadius, 2.0 * kRadius, 2.0 * kRadius),
                         Qt::AlignCenter, QString::number(i + 1));
      }
      QFont label_font = font();
      label_font.setBold(now);
      painter.setFont(label_font);
      painter.setPen(now ? colors.text_bright : done ? colors.text_secondary : colors.hint_text);
      painter.drawText(QRectF(slot * i, cy + kRadius + 5.0, slot, height() - (cy + kRadius + 5.0)),
                       Qt::AlignHCenter | Qt::AlignTop, names_[i]);
    }
  }

private:
  static constexpr double kRadius = 13.0;
  QStringList names_;
  int current_{0};
};

// How the book lies on the glass for the cover scan, as the scanner sees it. One scan: the
// open book's back cover, spine and front cover side by side. One cover at a time: two
// panes, the closed book front cover down, then turned over for the back cover. The scan
// light passes under the glass.
class BookPlacementPicture final : public QWidget {
public:
  BookPlacementPicture(QString back, QString spine, QString front, QWidget* parent)
      : QWidget(parent), back_(std::move(back)), spine_(std::move(spine)), front_(std::move(front)) {
    setObjectName(QStringLiteral("bookScanPlacementPicture"));
    setFixedSize(280, 196);
  }

  void set_style(BookCoverStyle style) {
    style_ = style;
    update();
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double label_height = QFontMetricsF(font()).height() + 6.0;
    const QRectF area = QRectF(rect()).adjusted(4.0, 4.0, -4.0, -4.0 - label_height);
    if (style_ == BookCoverStyle::Separate) {
      const double gap = 26.0;
      const double pane_width = (area.width() - gap) / 2.0;
      const QRectF first(area.left(), area.top(), pane_width, area.height());
      const QRectF second(first.right() + gap, area.top(), pane_width, area.height());
      paint_closed_book(painter, first, front_, true, 1);
      paint_closed_book(painter, second, back_, false, 2);
      // "Turn the book over" between the panes.
      const ThemePalette& colors = theme();
      const QPointF mid(first.right() + gap / 2.0, area.center().y());
      painter.setPen(QPen(colors.accent_bright, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(Qt::NoBrush);
      painter.drawLine(mid + QPointF(-7.0, 0.0), mid + QPointF(6.0, 0.0));
      painter.drawLine(mid + QPointF(1.5, -4.5), mid + QPointF(6.0, 0.0));
      painter.drawLine(mid + QPointF(1.5, 4.5), mid + QPointF(6.0, 0.0));
      return;
    }
    paint_glass(painter, area);
    const ThemePalette& colors = theme();
    // The open book: two covers and the spine between them.
    const QRectF book(area.center().x() - area.width() * 0.4, area.center().y() - area.height() * 0.36,
                      area.width() * 0.8, area.height() * 0.72);
    const double spine_width = book.width() * 0.08;
    const double cover_width = (book.width() - spine_width) / 2.0;
    const QRectF back(book.left(), book.top(), cover_width, book.height());
    const QRectF spine(back.right(), book.top(), spine_width, book.height());
    const QRectF front(spine.right(), book.top(), cover_width, book.height());
    paint_cover(painter, back, back_, false);
    paint_cover(painter, front, front_, true);
    painter.setPen(QPen(colors.accent_bright, 1.5));
    painter.setBrush(colors.accent_bright);
    painter.drawRect(spine);
    paint_scan_light(painter, area);
    // The spine named under the glass.
    painter.setFont(font());
    painter.setPen(QPen(colors.text_secondary, 1.0));
    painter.drawLine(QPointF(spine.center().x(), book.bottom() + 2.0), QPointF(spine.center().x(), area.bottom() + 3.0));
    painter.drawText(QRectF(0.0, area.bottom() + 4.0, width(), label_height), Qt::AlignHCenter | Qt::AlignTop, spine_);
  }

private:
  static void paint_glass(QPainter& painter, const QRectF& glass) {
    const ThemePalette& colors = theme();
    painter.setPen(QPen(colors.panel_inset_border, 1.5));
    painter.setBrush(colors.panel_inset_bg);
    painter.drawRoundedRect(glass, 8.0, 8.0);
  }

  static void paint_scan_light(QPainter& painter, const QRectF& glass) {
    const double light_x = glass.left() + glass.width() * 0.16;
    QLinearGradient gradient(light_x - 14.0, 0.0, light_x + 14.0, 0.0);
    QColor glow = theme().accent_bright;
    glow.setAlphaF(0.0F);
    gradient.setColorAt(0.0, glow);
    glow.setAlphaF(0.5F);
    gradient.setColorAt(0.5, glow);
    glow.setAlphaF(0.0F);
    gradient.setColorAt(1.0, glow);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawRect(QRectF(light_x - 14.0, glass.top() + 1.0, 28.0, glass.height() - 2.0));
  }

  // One cover, named on it; the front cover carries a title so the picture reads as a book.
  void paint_cover(QPainter& painter, const QRectF& cover, const QString& name, bool front) const {
    const ThemePalette& colors = theme();
    painter.setPen(QPen(colors.accent_bright, 1.5));
    painter.setBrush(colors.accent);
    painter.drawRoundedRect(cover, 3.0, 3.0);
    if (front) {
      QColor title = colors.text_on_accent;
      title.setAlphaF(0.55F);
      painter.setPen(QPen(title, 3.0, Qt::SolidLine, Qt::RoundCap));
      const double inset = cover.width() * 0.2;
      painter.drawLine(QPointF(cover.left() + inset, cover.top() + cover.height() * 0.2),
                       QPointF(cover.right() - inset, cover.top() + cover.height() * 0.2));
      painter.drawLine(QPointF(cover.left() + inset * 1.5, cover.top() + cover.height() * 0.3),
                       QPointF(cover.right() - inset * 1.5, cover.top() + cover.height() * 0.3));
    }
    QFont label_font = font();
    label_font.setBold(true);
    painter.setFont(label_font);
    painter.setPen(colors.text_on_accent);
    painter.drawText(cover.adjusted(4.0, front ? cover.height() * 0.3 : 0.0, -4.0, 0.0),
                     Qt::AlignCenter | Qt::TextWordWrap, name);
  }

  // A pane of glass with the closed book on it, one cover down, numbered under the pane.
  void paint_closed_book(QPainter& painter, const QRectF& glass, const QString& name, bool front, int number) const {
    paint_glass(painter, glass);
    const QRectF cover(glass.center().x() - glass.width() * 0.32, glass.center().y() - glass.height() * 0.36,
                       glass.width() * 0.64, glass.height() * 0.72);
    paint_cover(painter, cover, name, front);
    // The spine along the cover's bound edge, as in the open book seen from below: left of
    // the front cover, right of the back cover.
    const ThemePalette& colors = theme();
    const double spine_width = cover.width() * 0.1;
    painter.setPen(QPen(colors.accent_bright, 1.5));
    painter.setBrush(colors.accent_bright);
    painter.drawRect(front ? QRectF(cover.left(), cover.top(), spine_width, cover.height())
                           : QRectF(cover.right() - spine_width, cover.top(), spine_width, cover.height()));
    paint_scan_light(painter, glass);
    QFont number_font = font();
    number_font.setBold(true);
    painter.setFont(number_font);
    painter.setPen(colors.text_secondary);
    painter.drawText(QRectF(glass.left(), glass.bottom() + 4.0, glass.width(), height() - glass.bottom() - 4.0),
                     Qt::AlignHCenter | Qt::AlignTop, QString::number(number));
  }

  QString back_;
  QString spine_;
  QString front_;
  BookCoverStyle style_{BookCoverStyle::Spread};
};

BookScanDialog::BookScanDialog(QWidget* parent) : QDialog(parent) {
  setObjectName(QStringLiteral("bookScanDialog"));
  setWindowTitle(tr("Scan a Book to PDF"));
  setModal(false);
  resize(980, 720);
  project_ = new_book_project();
  session_ = create_scanner_session(this);

  auto* root = new QVBoxLayout(this);
  step_bar_ = new BookScanStepBar(this);
  step_bar_->set_steps({tr("Set up"), tr("Check the book"), tr("Scan the pages"), tr("Review and export")});
  root->addWidget(step_bar_);
  root->addSpacing(6);
  stack_ = new QStackedWidget(this);
  root->addWidget(stack_, 1);
  build_setup_page();
  build_cover_page();
  build_scanning_page();
  build_review_page();
  auto* close_row = new QHBoxLayout;
  close_row->addStretch(1);
  auto* close_button = new QPushButton(tr("Close"), this);
  close_button->setObjectName(QStringLiteral("bookScanCloseButton"));
  close_button->setAutoDefault(false);
  // One text for every step: what closing keeps (done() saves the book and cancels a scan).
  close_button->setToolTip(tr("Closes this window. Everything scanned so far stays in the book's folder, and Continue "
                              "This Book in the first step opens it again. A scan that is running is cancelled."));
  connect(close_button, &QPushButton::clicked, this, &QDialog::reject);
  close_row->addWidget(close_button);
  root->addLayout(close_row);

  connect_session();
  refresh_devices();
  go_to(Step::Setup);
  // The last book's folder: the setup step then offers to continue that book.
  folder_edit_->setText(QDir::toNativeSeparators(default_project_folder()));
  refresh_folder_state();
}

BookScanDialog::~BookScanDialog() {
  // A window destroyed while shown is hidden by QWidget's destructor, and a number box that
  // is hidden with text still typed in it reports that number. By then the book is gone:
  // the boxes say nothing from here on. Closing the window (done) finishes the numbers.
  for (QAbstractSpinBox* box : findChildren<QAbstractSpinBox*>()) {
    box->blockSignals(true);
  }
}

QString BookScanDialog::default_project_folder() const {
  const QString last = app_settings().value(QStringLiteral("bookScan/lastFolder")).toString();
  if (!last.isEmpty()) {
    return last;
  }
  return QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(tr("Patchy Book Scans"));
}

void BookScanDialog::build_setup_page() {
  auto* page = new QWidget(stack_);
  page->setObjectName(QStringLiteral("bookScanSetupPage"));
  auto* layout = new QVBoxLayout(page);
  layout->setSpacing(12);
  // What the export just wrote, shown after the wizard returns here for the next book.
  setup_result_label_ = new QLabel(page);
  setup_result_label_->setObjectName(QStringLiteral("bookScanSetupResult"));
  setup_result_label_->setWordWrap(true);
  setup_result_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  setup_result_label_->setVisible(false);
  layout->addWidget(setup_result_label_);
  // The book and the scanner side by side.
  auto* fields = new QHBoxLayout;
  fields->setSpacing(12);
  auto* book_group = new QGroupBox(tr("Book"), page);
  auto* form = new QFormLayout(book_group);
  title_edit_ = new QLineEdit(book_group);
  title_edit_->setObjectName(QStringLiteral("bookScanTitleEdit"));
  title_edit_->setPlaceholderText(tr("Shown in the PDF's document properties"));
  author_edit_ = new QLineEdit(book_group);
  author_edit_->setObjectName(QStringLiteral("bookScanAuthorEdit"));
  author_edit_->setPlaceholderText(tr("Optional"));
  form->addRow(tr("Title:"), title_edit_);
  form->addRow(tr("Author:"), author_edit_);
  auto* folder_row = new QHBoxLayout;
  folder_edit_ = new QLineEdit(book_group);
  folder_edit_->setObjectName(QStringLiteral("bookScanFolderEdit"));
  auto* browse = new QPushButton(tr("Browse..."), book_group);
  browse->setAutoDefault(false);
  folder_row->addWidget(folder_edit_, 1);
  folder_row->addWidget(browse);
  form->addRow(tr("Project folder:"), folder_row);
  folder_status_label_ = new QLabel(book_group);
  folder_status_label_->setObjectName(QStringLiteral("bookScanFolderStatus"));
  folder_status_label_->setWordWrap(true);
  QFont status_font = folder_status_label_->font();
  status_font.setBold(true);
  folder_status_label_->setFont(status_font);
  form->addRow(QString(), folder_status_label_);
  disk_label_ = new QLabel(book_group);
  disk_label_->setObjectName(QStringLiteral("bookScanDiskLabel"));
  disk_label_->setWordWrap(true);
  form->addRow(QString(), disk_label_);
  fields->addWidget(book_group, 3);
  auto* scanner_group = new QGroupBox(tr("Scanner"), page);
  auto* scanner_layout = new QVBoxLayout(scanner_group);
  auto* device_row = new QHBoxLayout;
  device_combo_ = new QComboBox(scanner_group);
  device_combo_->setObjectName(QStringLiteral("bookScanDeviceCombo"));
  auto* refresh = new QPushButton(tr("Refresh"), scanner_group);
  refresh->setAutoDefault(false);
  device_row->addWidget(device_combo_, 1);
  device_row->addWidget(refresh);
  scanner_layout->addLayout(device_row);
  system_dialog_check_ = new QCheckBox(tr("Use the system scan dialog for each scan"), scanner_group);
  system_dialog_check_->setObjectName(QStringLiteral("bookScanSystemDialogCheck"));
  system_dialog_check_->setToolTip(
      tr("For scanners Patchy cannot control directly. You then choose the resolution and mode in the dialog each time."));
  scanner_layout->addWidget(system_dialog_check_);
  scanner_layout->addStretch(1);
  fields->addWidget(scanner_group, 2);
  layout->addLayout(fields);

  // What to do next, large: a picture of the book on the glass and three numbered steps.
  auto* guide = new QFrame(page);
  guide->setObjectName(QStringLiteral("bookScanSetupGuide"));
  auto* guide_layout = new QHBoxLayout(guide);
  guide_layout->setContentsMargins(18, 18, 18, 18);
  guide_layout->setSpacing(22);
  placement_picture_ = new BookPlacementPicture(tr("Back cover"), tr("Spine"), tr("Front cover"), guide);
  guide_layout->addWidget(placement_picture_, 0, Qt::AlignTop);
  auto* guide_text = new QVBoxLayout;
  guide_text->setSpacing(10);
  // Text sizes live in the page's sheet below: the application sheet sets label fonts, which
  // a setFont would lose to. The texts follow the cover style (update_setup_guide).
  guide_heading_ = new QLabel(guide);
  guide_heading_->setObjectName(QStringLiteral("bookScanGuideHeading"));
  guide_text->addWidget(guide_heading_);
  auto* style_row = new QHBoxLayout;
  style_row->setSpacing(8);
  auto* style_label = new QLabel(tr("Covers:"), guide);
  cover_style_combo_ = new QComboBox(guide);
  cover_style_combo_->setObjectName(QStringLiteral("bookScanCoverStyleCombo"));
  cover_style_combo_->addItem(tr("Both covers in one scan"), QStringLiteral("spread"));
  cover_style_combo_->addItem(tr("One cover at a time"), QStringLiteral("separate"));
  cover_style_combo_->setToolTip(tr("One cover at a time suits a book too large to lie open on the glass."));
  style_row->addWidget(style_label);
  style_row->addWidget(cover_style_combo_);
  style_row->addStretch(1);
  guide_text->addLayout(style_row);
  for (int i = 0; i < 3; ++i) {
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* badge = new QLabel(QString::number(i + 1), guide);
    badge->setProperty("bookScanStepBadge", true);
    badge->setAlignment(Qt::AlignCenter);
    auto* text = new QLabel(guide);
    text->setProperty("bookScanStepText", true);
    text->setWordWrap(true);
    row->addWidget(badge, 0, Qt::AlignTop);
    row->addWidget(text, 1);
    guide_text->addLayout(row);
    guide_steps_.push_back(text);
  }
  guide_hint_ = new QLabel(tr("No cover to scan? Skip Cover measures the book from its first pages instead, and the "
                              "covers are left out of the PDF."),
                           guide);
  guide_hint_->setObjectName(QStringLiteral("bookScanGuideHint"));
  guide_hint_->setWordWrap(true);
  guide_text->addSpacing(4);
  guide_text->addWidget(guide_hint_);
  guide_text->addStretch(1);
  cover_style_combo_->setCurrentIndex(separate_covers() ? 1 : 0);
  update_setup_guide();
  connect(cover_style_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    set_cover_style(index == 1 ? BookCoverStyle::Separate : BookCoverStyle::Spread);
  });
  guide_layout->addLayout(guide_text, 1);
  setup_instructions_ = guide;
  layout->addWidget(guide);
  layout->addStretch(1);
  auto* buttons = new QHBoxLayout;
  start_over_button_ = new QPushButton(tr("Start Over..."), page);
  start_over_button_->setObjectName(QStringLiteral("bookScanStartOverButton"));
  start_over_button_->setAutoDefault(false);
  start_over_button_->setToolTip(tr("Delete this folder's book scans and scan a new book here"));
  buttons->addWidget(start_over_button_);
  buttons->addStretch(1);
  skip_cover_button_ = new QPushButton(tr("Skip Cover"), page);
  skip_cover_button_->setObjectName(QStringLiteral("bookScanSkipCoverButton"));
  skip_cover_button_->setAutoDefault(false);
  scan_cover_button_ = new QPushButton(tr("Scan Cover"), page);
  scan_cover_button_->setObjectName(QStringLiteral("bookScanCoverButton"));
  scan_cover_button_->setDefault(true);
  continue_button_ = new QPushButton(tr("Continue This Book"), page);
  continue_button_->setObjectName(QStringLiteral("bookScanContinueButton"));
  buttons->addWidget(skip_cover_button_);
  buttons->addWidget(scan_cover_button_);
  buttons->addWidget(continue_button_);
  layout->addLayout(buttons);
  stack_->addWidget(page);
  // The guide card, the step numbers, the folder note and a larger primary button. Only
  // enabled buttons get the primary colors: the application sheet styles disabled ones.
  append_themed_style(*page, ThemedQss(QStringLiteral(R"(
    QFrame#bookScanSetupGuide {
      background: @panel_card_bg;
      border: 1px solid @panel_card_border;
      border-radius: 10px;
    }
    QFrame#bookScanSetupGuide QLabel,
    QFrame#bookScanSetupGuide QWidget#bookScanPlacementPicture {
      background: transparent;
      border: none;
    }
    QFrame#bookScanSetupGuide QLabel#bookScanGuideHeading {
      color: @text_bright;
      font-size: 22px;
      font-weight: 700;
    }
    QFrame#bookScanSetupGuide QLabel[bookScanStepText="true"] {
      color: @text_bright;
      font-size: 15px;
    }
    QFrame#bookScanSetupGuide QLabel[bookScanStepBadge="true"] {
      background: @accent;
      color: @text_on_accent;
      border-radius: 13px;
      font-size: 13px;
      font-weight: 700;
      min-width: 26px;
      max-width: 26px;
      min-height: 26px;
      max-height: 26px;
    }
    QFrame#bookScanSetupGuide QLabel#bookScanGuideHint {
      color: @hint_text;
      font-size: 12px;
    }
    QLabel#bookScanFolderStatus,
    QLabel#bookScanSetupResult {
      background: @panel_inset_bg;
      border: 1px solid @panel_inset_border;
      border-left: 3px solid @accent;
      border-radius: 4px;
      padding: 5px 9px;
    }
    QPushButton#bookScanSkipCoverButton {
      min-height: 28px;
      padding: 4px 18px;
    }
    /* Weight and padding in the state-free rule: the button is sized from it, so a bold
       label set only on :enabled was drawn wider than its button and clipped. */
    QPushButton#bookScanCoverButton,
    QPushButton#bookScanContinueButton {
      min-height: 28px;
      padding: 4px 28px;
      font-weight: 700;
    }
    QPushButton#bookScanCoverButton:enabled,
    QPushButton#bookScanContinueButton:enabled {
      background: @primary_bg;
      border: 1px solid @primary_border;
    }
    QPushButton#bookScanCoverButton:enabled:hover,
    QPushButton#bookScanContinueButton:enabled:hover {
      background: @primary_hover_bg;
    }
    /* The application sheet's keyboard focus mark, restated: the rules above outrank it. */
    QPushButton#bookScanCoverButton[keyboardFocus="true"]:focus,
    QPushButton#bookScanContinueButton[keyboardFocus="true"]:focus {
      border-color: @dlg_focus_ring;
    }
  )")));

  connect(browse, &QPushButton::clicked, this, [this] {
    const QString chosen = QFileDialog::getExistingDirectory(this, tr("Choose Project Folder"),
                                                             QFileInfo(folder_edit_->text()).absolutePath());
    if (!chosen.isEmpty()) {
      folder_edit_->setText(QDir::toNativeSeparators(chosen));
    }
  });
  connect(title_edit_, &QLineEdit::textEdited, this, [this] { title_from_folder_book_ = false; });
  connect(author_edit_, &QLineEdit::textEdited, this, [this] { title_from_folder_book_ = false; });
  connect(folder_edit_, &QLineEdit::textChanged, this, [this] {
    refresh_folder_state();
    refresh_disk_label();
  });
  connect(refresh, &QPushButton::clicked, this, &BookScanDialog::refresh_devices);
  connect(system_dialog_check_, &QCheckBox::toggled, this, [this](bool on) {
    session_ = on ? create_dialog_scanner_session(this) : create_scanner_session(this);
    session_open_ = false;
    drop_after_scan_ = false;
    connect_session();
    refresh_devices();
  });
  // Another scanner picked after one was opened: open the new one on the next scan.
  connect(device_combo_, &QComboBox::currentIndexChanged, this, [this] {
    if (session_open_ && !scan_in_progress() && device_combo_->currentData().toString() != project_.device_id) {
      drop_session();
    }
  });
  connect(scan_cover_button_, &QPushButton::clicked, this, &BookScanDialog::start_cover_scan);
  connect(skip_cover_button_, &QPushButton::clicked, this, &BookScanDialog::skip_cover);
  connect(continue_button_, &QPushButton::clicked, this, &BookScanDialog::continue_book);
  connect(start_over_button_, &QPushButton::clicked, this, &BookScanDialog::start_over);
}

void BookScanDialog::refresh_disk_label() {
  const QStorageInfo storage(QFileInfo(QDir::fromNativeSeparators(folder_edit_->text())).absolutePath());
  if (!storage.isValid()) {
    disk_label_->clear();
    return;
  }
  const qint64 free = storage.bytesAvailable();
  QString text = tr("Free space: %1 GB. A color book at 300 dpi needs about 2 to 4 GB of scans.")
                     .arg(QLocale().toString(static_cast<double>(free) / (1024.0 * 1024.0 * 1024.0), 'f', 1));
  if (free >= 0 && free < kLowDiskBytes) {
    text = tr("Low disk space: %1 GB free. A color book at 300 dpi needs about 2 to 4 GB of scans.")
               .arg(QLocale().toString(static_cast<double>(free) / (1024.0 * 1024.0 * 1024.0), 'f', 1));
  }
  disk_label_->setText(text);
}

QVBoxLayout* BookScanDialog::scan_view_column(BookScanPreview* preview, QWidget* page, const QString& prefix) {
  auto* column = new QVBoxLayout;
  column->addWidget(preview, 1);
  // The zoom row every dialog preview has (add_preview_zoom_controls), centered under the
  // scan. Its buttons never take the focus or the default: Space and Enter stay with Scan.
  auto* row = new QHBoxLayout;
  row->addStretch(1);
  const PreviewZoomControls zoom = add_preview_zoom_controls(*row, page, prefix);
  row->addStretch(1);
  column->addLayout(row);
  // Tooltips that say what each does to the scan, and how the mouse zooms and moves the view.
  zoom.zoom_out->setToolTip(tr("Zooms out of the scan. The mouse wheel zooms too, at the pointer."));
  zoom.zoom_in->setToolTip(tr("Zooms in on the scan to see it better. The mouse wheel zooms too, at the pointer."));
  zoom.zoom_100->setToolTip(tr("Shows the scan at its real size: one scan pixel for each screen pixel. Drag with the "
                               "middle or right mouse button to move the view."));
  zoom.fit->setToolTip(tr("Fits the whole scan in the view, and its boxes where they reach past it. Another scan "
                          "starts fitted."));
  const QString amount_tip = tr("How large the scan is shown. The mouse wheel zooms at the pointer, and a drag with "
                                "the middle or right mouse button moves the view.");
  zoom.caption->setToolTip(amount_tip);
  zoom.amount->setToolTip(amount_tip);
  connect_preview_zoom_controls(zoom, preview);
  return column;
}

void BookScanDialog::release_scan_details() {
  for (BookScanPreview* preview : {cover_preview_, spread_preview_}) {
    if (preview != nullptr) {
      preview->release_detail();
    }
  }
}

void BookScanDialog::build_cover_page() {
  auto* page = new QWidget(stack_);
  page->setObjectName(QStringLiteral("bookScanCoverPage"));
  auto* layout = new QHBoxLayout(page);
  cover_preview_ = new BookScanPreview(page);
  cover_preview_->setObjectName(QStringLiteral("bookScanCoverPreview"));
  cover_preview_->set_kind(BookScanPreview::Kind::Cover);
  layout->addLayout(scan_view_column(cover_preview_, page, QStringLiteral("bookScanCover")), 1);
  auto* side = new QVBoxLayout;
  // Its text follows the cover style (update_cover_style_controls).
  cover_hint_ = new QLabel(page);
  cover_hint_->setObjectName(QStringLiteral("bookScanCoverHint"));
  cover_hint_->setWordWrap(true);
  side->addWidget(cover_hint_);
  auto* form = new QFormLayout;
  cover_form_ = form;
  // Covers one at a time: which cover the editor shows.
  cover_side_combo_ = new QComboBox(page);
  cover_side_combo_->setObjectName(QStringLiteral("bookScanCoverSideCombo"));
  cover_side_combo_->addItems({tr("Front cover"), tr("Back cover")});
  form->addRow(tr("Show:"), cover_side_combo_);
  up_combo_ = new QComboBox(page);
  up_combo_->setObjectName(QStringLiteral("bookScanUpCombo"));
  up_combo_->addItems({tr("Up"), tr("Right"), tr("Down"), tr("Left")});
  up_combo_->setToolTip(tr("Which way the top of the book points in the scan"));
  form->addRow(tr("Top of the book points:"), up_combo_);
  direction_combo_ = new QComboBox(page);
  direction_combo_->setObjectName(QStringLiteral("bookScanDirectionCombo"));
  direction_combo_->addItems({tr("Left to right"), tr("Right to left")});
  form->addRow(tr("Reading direction:"), direction_combo_);
  cover_tilt_spin_ = make_tilt_spin(page, QStringLiteral("bookScanCoverTiltSpin"));
  form->addRow(tr("Tilt:"), cover_tilt_spin_);
  // Only for a cover scanned in one piece (refresh_cover_margin): its own length, not the pages'.
  cover_margin_spin_ = make_binding_margin_spin(page, QStringLiteral("bookScanCoverBindingMarginSpin"), true);
  form->addRow(tr("Binding margin:"), cover_margin_spin_);
  page_size_label_ = new QLabel(page);
  page_size_label_->setObjectName(QStringLiteral("bookScanPageSizeLabel"));
  form->addRow(tr("Page size:"), page_size_label_);
  side->addLayout(form);
  auto* capture = new QGroupBox(tr("Page scans"), page);
  auto* capture_form = new QFormLayout(capture);
  resolution_combo_ = new QComboBox(capture);
  resolution_combo_->setObjectName(QStringLiteral("bookScanResolutionCombo"));
  capture_form->addRow(tr("Resolution:"), resolution_combo_);
  color_combo_ = new QComboBox(capture);
  color_combo_->setObjectName(QStringLiteral("bookScanColorCombo"));
  color_combo_->addItems({tr("Color"), tr("Grayscale")});
  capture_form->addRow(tr("Mode:"), color_combo_);
  area_combo_ = new QComboBox(capture);
  area_combo_->setObjectName(QStringLiteral("bookScanAreaCombo"));
  area_combo_->addItems({tr("Book area (faster)"), tr("Whole glass")});
  capture_form->addRow(tr("Scan area:"), area_combo_);
  mode_combo_ = new QComboBox(capture);
  mode_combo_->setObjectName(QStringLiteral("bookScanModeCombo"));
  mode_combo_->addItems({tr("Two pages per scan"), tr("One page per scan")});
  capture_form->addRow(tr("Pages:"), mode_combo_);
  mode_notice_ = new QLabel(capture);
  mode_notice_->setObjectName(QStringLiteral("bookScanModeNotice"));
  mode_notice_->setWordWrap(true);
  capture_form->addRow(mode_notice_);
  covers_check_ = new QCheckBox(tr("Include the covers in the PDF"), capture);
  covers_check_->setObjectName(QStringLiteral("bookScanCoversCheck"));
  capture_form->addRow(covers_check_);
  side->addWidget(capture);
  side->addStretch(1);
  auto* buttons = new QHBoxLayout;
  auto* rescan = new QPushButton(tr("Rescan Cover"), page);
  rescan->setObjectName(QStringLiteral("bookScanRescanCoverButton"));
  rescan->setAutoDefault(false);
  back_cover_button_ = new QPushButton(tr("Scan Back Cover"), page);
  back_cover_button_->setObjectName(QStringLiteral("bookScanBackCoverButton"));
  back_cover_button_->setVisible(false);
  auto* start = new QPushButton(tr("Start Scanning Pages"), page);
  start->setObjectName(QStringLiteral("bookScanStartPagesButton"));
  start->setDefault(true);
  buttons->addWidget(rescan);
  buttons->addStretch(1);
  buttons->addWidget(back_cover_button_);
  buttons->addWidget(start);
  side->addLayout(buttons);
  layout->addLayout(side);
  stack_->addWidget(page);

  cover_preview_->on_edited = [this] {
    BookCover* cover = shown_cover();
    if (cover == nullptr) {
      return;
    }
    cover->layout.outline = cover_preview_->box();
    if (!separate_covers()) {
      cover->layout.spine_left = cover_preview_->line_a();
      cover->layout.spine_right = cover_preview_->line_b();
    }
    cover->user_edited = true;
    cover_settings_changed();
  };
  connect(cover_side_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (!refreshing_) {
      show_back_cover(index == 1);
    }
  });
  connect(back_cover_button_, &QPushButton::clicked, this, &BookScanDialog::start_back_cover_scan);
  // A press on the box editor finishes a Tilt still being typed first, so the drag moves the
  // outline at that angle.
  cover_preview_->on_press = [this] { apply_typed_tilt(); };
  connect(up_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (refreshing_) {
      return;
    }
    set_up_turns((4 - index) % 4);
    refresh_cover_page();
    cover_settings_changed();
  });
  connect(direction_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (!refreshing_) {
      project_.direction = index == 1 ? BookReadingDirection::RightToLeft : BookReadingDirection::LeftToRight;
      update_cover_labels();
      cover_settings_changed();
    }
  });
  connect(cover_tilt_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    BookCover* cover = shown_cover();
    if (!refreshing_ && cover != nullptr) {
      cover->layout.outline.angle_degrees = value;
      cover->user_edited = true;
      cover_preview_->set_box(cover->layout.outline);
      cover_settings_changed();
    }
  });
  for (QComboBox* combo : {resolution_combo_, color_combo_, area_combo_, mode_combo_}) {
    connect(combo, &QComboBox::currentIndexChanged, this, [this] {
      if (!refreshing_) {
        cover_settings_changed();
      }
    });
  }
  connect(covers_check_, &QCheckBox::toggled, this, [this] {
    if (!refreshing_) {
      cover_settings_changed();
    }
  });
  // Rescan Cover scans the cover shown again.
  connect(rescan, &QPushButton::clicked, this, [this] {
    if (separate_covers() && back_cover_shown_) {
      start_back_cover_scan();
    } else {
      start_cover_scan();
    }
  });
  connect(start, &QPushButton::clicked, this, &BookScanDialog::start_page_scanning);
}

void BookScanDialog::build_scanning_page() {
  auto* page = new QWidget(stack_);
  page->setObjectName(QStringLiteral("bookScanScanningPage"));
  auto* layout = new QVBoxLayout(page);
  auto* top = new QHBoxLayout;
  spread_preview_ = new BookScanPreview(page);
  spread_preview_->setObjectName(QStringLiteral("bookScanSpreadPreview"));
  top->addLayout(scan_view_column(spread_preview_, page, QStringLiteral("bookScanSpread")), 1);
  auto* side = new QVBoxLayout;
  instruction_label_ = new QLabel(page);
  instruction_label_->setObjectName(QStringLiteral("bookScanInstructionLabel"));
  instruction_label_->setWordWrap(true);
  QFont instruction_font = instruction_label_->font();
  instruction_font.setPointSizeF(instruction_font.pointSizeF() * 1.15);
  instruction_label_->setFont(instruction_font);
  side->addWidget(instruction_label_);
  // Shown while a press of the scanner's own scan button would start the scan. It wraps
  // inside the column and never widens it.
  scanner_button_hint_ = new QLabel(tr("The scanner's own Scan button starts the scan too."), page);
  scanner_button_hint_->setObjectName(QStringLiteral("bookScanScannerButtonHint"));
  scanner_button_hint_->setWordWrap(true);
  scanner_button_hint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  scanner_button_hint_->setVisible(false);
  side->addWidget(scanner_button_hint_);
  status_label_ = new QLabel(page);
  status_label_->setObjectName(QStringLiteral("bookScanStatusLabel"));
  status_label_->setWordWrap(true);
  side->addWidget(status_label_);
  progress_bar_ = new QProgressBar(page);
  progress_bar_->setObjectName(QStringLiteral("bookScanProgressBar"));
  progress_bar_->setVisible(false);
  side->addWidget(progress_bar_);
  edge_warning_ = new QLabel(page);
  edge_warning_->setObjectName(QStringLiteral("bookScanEdgeWarning"));
  edge_warning_->setWordWrap(true);
  // Its text follows the scan shown (refresh_scanning_page); it wraps inside the column.
  edge_warning_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  edge_warning_->setVisible(false);
  side->addWidget(edge_warning_);
  grayscale_hint_ = new QLabel(tr("These pages look grayscale. Scanning in Grayscale is faster and makes a smaller PDF."),
                               page);
  grayscale_hint_->setObjectName(QStringLiteral("bookScanGrayscaleHint"));
  grayscale_hint_->setWordWrap(true);
  grayscale_hint_->setVisible(false);
  side->addWidget(grayscale_hint_);
  grayscale_switch_ = new QPushButton(tr("Switch to Grayscale"), page);
  grayscale_switch_->setObjectName(QStringLiteral("bookScanGrayscaleSwitch"));
  grayscale_switch_->setAutoDefault(false);
  grayscale_switch_->setToolTip(tr("Scans the next pages in grayscale. The scans made so far stay as they are."));
  grayscale_switch_->setVisible(false);
  side->addWidget(grayscale_switch_);
  auto* form = new QFormLayout;
  scan_form_ = form;
  pages_combo_ = new QComboBox(page);
  pages_combo_->setObjectName(QStringLiteral("bookScanPagesCombo"));
  pages_combo_->addItems({tr("Two pages per scan"), tr("One page per scan")});
  // Shown while the highlighted scans do not all hold the same number of pages.
  pages_combo_->setPlaceholderText(tr("Mixed", "the highlighted scans differ in pages per scan"));
  form->addRow(tr("Pages:"), pages_combo_);
  // What the Pages choice changes now: the next scans, or the highlighted ones. It wraps
  // inside the column and never widens it.
  pages_note_ = new QLabel(page);
  pages_note_->setObjectName(QStringLiteral("bookScanPagesNote"));
  pages_note_->setWordWrap(true);
  pages_note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  form->addRow(pages_note_);
  use_combo_ = new QComboBox(page);
  use_combo_->setObjectName(QStringLiteral("bookScanUseCombo"));
  use_combo_->addItems({tr("Both pages"), tr("Left page only"), tr("Right page only")});
  // Shown while the highlighted two-page scans do not all have the same choice.
  use_combo_->setPlaceholderText(tr("Mixed", "the highlighted scans differ in their Use choice"));
  form->addRow(tr("Use:"), use_combo_);
  // The whole book's orientation, always shown: a book scanned without a cover first sees
  // its pages here, and a sideways page needs a quarter turn of every scan.
  scan_up_combo_ = new QComboBox(page);
  scan_up_combo_->setObjectName(QStringLiteral("bookScanScanningUpCombo"));
  scan_up_combo_->addItems({tr("Up"), tr("Right"), tr("Down"), tr("Left")});
  scan_up_combo_->setToolTip(tr("Which way the top of the book points on the glass. Changing it turns every scan."));
  form->addRow(tr("Top of the book points:"), scan_up_combo_);
  spread_tilt_spin_ = make_tilt_spin(page, QStringLiteral("bookScanSpreadTiltSpin"));
  // The number being typed belongs to what is shown now (typed_tilt_target_).
  if (const auto* tilt_edit = spread_tilt_spin_->findChild<QLineEdit*>()) {
    connect(tilt_edit, &QLineEdit::textEdited, this, [this] { typed_tilt_target_ = tilt_target(); });
  }
  form->addRow(tr("Tilt:"), spread_tilt_spin_);
  binding_margin_spin_ = make_binding_margin_spin(page, QStringLiteral("bookScanBindingMarginSpin"));
  form->addRow(tr("Binding margin:"), binding_margin_spin_);
  // The cover's own margin has its own box, shown in place of the pages' while a cover
  // scanned in one piece is shown: a length typed into one never reaches the other value.
  scan_cover_margin_spin_ =
      make_binding_margin_spin(page, QStringLiteral("bookScanScanningCoverBindingMarginSpin"), true);
  form->addRow(tr("Binding margin:"), scan_cover_margin_spin_);
  // Capture settings can change between scans: a few pages in color, a plate at a higher
  // resolution. With an earlier scan selected they are what Rescan This Scan uses, and
  // their tooltips say which of the two they set now (refresh_capture_controls).
  scan_resolution_combo_ = new QComboBox(page);
  scan_resolution_combo_->setObjectName(QStringLiteral("bookScanScanningResolutionCombo"));
  form->addRow(tr("Resolution:"), scan_resolution_combo_);
  scan_color_combo_ = new QComboBox(page);
  scan_color_combo_->setObjectName(QStringLiteral("bookScanScanningColorCombo"));
  scan_color_combo_->addItems({tr("Color"), tr("Grayscale")});
  form->addRow(tr("Mode:"), scan_color_combo_);
  // Shown where the book area applies (two pages per scan, with a cover scan that gave the
  // area): the next scans' area, or with a scan highlighted what Rescan This Scan uses.
  scan_area_combo_ = new QComboBox(page);
  scan_area_combo_->setObjectName(QStringLiteral("bookScanScanningAreaCombo"));
  scan_area_combo_->addItems({tr("Book area (faster)"), tr("Whole glass")});
  form->addRow(tr("Scan area:"), scan_area_combo_);
  side->addLayout(form);
  capture_note_ = new QLabel(page);
  capture_note_->setObjectName(QStringLiteral("bookScanCaptureNote"));
  capture_note_->setWordWrap(true);
  side->addWidget(capture_note_);
  // A quarter turn of whole scans, the highlighted ones or the newest: for a page laid along
  // the other side of the glass, because it is longer than the glass the way the book lies.
  // The user's press only. The tooltips of the three turns name the scans they turn
  // (update_scanning_tooltips), and the 180 degree button's text follows the highlight.
  auto* turns = new QHBoxLayout;
  turn_left_button_ = new QPushButton(tr("Turn Left"), page);
  turn_left_button_->setObjectName(QStringLiteral("bookScanTurnLeftButton"));
  turn_right_button_ = new QPushButton(tr("Turn Right"), page);
  turn_right_button_->setObjectName(QStringLiteral("bookScanTurnRightButton"));
  for (QPushButton* button : {turn_left_button_, turn_right_button_}) {
    button->setAutoDefault(false);
    turns->addWidget(button);
  }
  // One row for the three turns: the column has no height to spare for a row each.
  auto* rotate = new QPushButton(tr("Turn This Scan 180 Degrees"), page);
  rotate->setObjectName(QStringLiteral("bookScanRotateSpreadButton"));
  rotate->setAutoDefault(false);
  rotate_scan_button_ = rotate;
  turns->addWidget(rotate, 1);
  side->addLayout(turns);
  detect_check_ = new QCheckBox(tr("Detect the pages on each scan"), page);
  detect_check_->setObjectName(QStringLiteral("bookScanDetectCheck"));
  detect_check_->setToolTip(tr("Finds the book's outline and divider again on every scan. Turn it off once they are "
                               "right: each new scan then uses the boxes of the scan before it, and a scan that is "
                               "scanned again keeps its own."));
  detect_check_->setChecked(project_.detect_each_scan);
  side->addWidget(detect_check_);
  // Shown only for a scanner that declares a scan button (update_scanner_button).
  scanner_button_check_ = new QCheckBox(tr("The scanner's Scan button starts a scan"), page);
  scanner_button_check_->setObjectName(QStringLiteral("bookScanScannerButtonCheck"));
  scanner_button_check_->setToolTip(tr("While this step is shown, pressing a scan button on the scanner does what Scan "
                                       "does here. Turn it off if the scanner starts scans by itself."));
  scanner_button_check_->setChecked(app_settings().value(QStringLiteral("bookScan/scannerButton"), true).toBool());
  scanner_button_check_->setVisible(false);
  side->addWidget(scanner_button_check_);
  beep_check_ = new QCheckBox(tr("Beep when a scan finishes"), page);
  beep_check_->setObjectName(QStringLiteral("bookScanBeepCheck"));
  beep_check_->setToolTip(tr("Plays the system sound when a scan is done, so you need not watch the screen."));
  beep_check_->setChecked(app_settings().value(QStringLiteral("bookScan/beep"), true).toBool());
  side->addWidget(beep_check_);
  side->addStretch(1);
  top->addLayout(side);
  layout->addLayout(top, 1);
  auto* strip = new BookPageStrip(page);
  strip_ = strip;
  strip_->setObjectName(QStringLiteral("bookScanPageStrip"));
  strip_->setViewMode(QListView::IconMode);
  strip_->setFlow(QListView::LeftToRight);
  strip_->setWrapping(false);
  strip_->setIconSize(QSize(64, 90));
  // Each item is as wide as its label; a selected one would otherwise lose the end of it.
  strip_->setTextElideMode(Qt::ElideNone);
  strip_->setFixedHeight(150);
  strip_->setMovement(QListView::Static);
  strip_->setFocusPolicy(Qt::NoFocus);
  // The highlighted scans' pages are selected here by refresh_scanning_page alone: the
  // strip reports clicks and the wizard decides which scans they highlight.
  strip_->setSelectionMode(QAbstractItemView::MultiSelection);
  strip_->setToolTip(resolve_modifier_names(
      tr("Click a page to adjust or rescan its scan. %CTRL%+click or Shift+click highlights several scans, and "
         "%CTRL%+A all of them: Pages then changes the highlighted scans, and Delete deletes them.") +
      QLatin1Char(' ') + tr("A click on empty space in the strip clears the highlight.")));
  layout->addWidget(strip_);
  auto* buttons = new QHBoxLayout;
  rescan_button_ = new QPushButton(tr("Rescan Last"), page);
  rescan_button_->setObjectName(QStringLiteral("bookScanRescanButton"));
  rescan_button_->setAutoDefault(false);
  // Deletes whole scans, files included, after asking (delete_selected_scans). Never the
  // default button: Space and Enter stay with Scan. Its tooltip follows its text
  // (update_delete_button), as Rescan's does (update_scanning_tooltips).
  delete_scan_button_ = new QPushButton(tr("Delete Last"), page);
  delete_scan_button_->setObjectName(QStringLiteral("bookScanDeleteScanButton"));
  delete_scan_button_->setAutoDefault(false);
  select_all_button_ = new QPushButton(tr("Select All Scans"), page);
  select_all_button_->setObjectName(QStringLiteral("bookScanSelectAllButton"));
  select_all_button_->setAutoDefault(false);
  select_all_button_->setToolTip(resolve_modifier_names(
      tr("Highlights every scan (%CTRL%+A), so that Pages changes them all or Delete deletes them all. The covers "
         "are not included.")));
  cancel_scan_button_ = new QPushButton(tr("Cancel Scan"), page);
  cancel_scan_button_->setObjectName(QStringLiteral("bookScanCancelButton"));
  cancel_scan_button_->setAutoDefault(false);
  cancel_scan_button_->setToolTip(
      tr("Asks the scanner to stop. It stops as soon as it can, and the book stays as it was before this scan."));
  cancel_scan_button_->setVisible(false);
  back_to_next_button_ = new QPushButton(tr("Back to Next Pages"), page);
  back_to_next_button_->setObjectName(QStringLiteral("bookScanBackToNextButton"));
  back_to_next_button_->setAutoDefault(false);
  back_to_next_button_->setToolTip(tr("Clears the highlight, so Pages, Resolution, Mode and Scan area set the next "
                                      "scans again. A click on empty space in the page strip does the same."));
  back_to_next_button_->setVisible(false);
  finished_button_ = new QPushButton(tr("Finished"), page);
  finished_button_->setObjectName(QStringLiteral("bookScanFinishedButton"));
  finished_button_->setAutoDefault(false);
  finished_button_->setToolTip(tr("Goes to the review step: page order, page size, output and the PDF. Back there "
                                  "returns to scanning."));
  scan_button_ = new QPushButton(tr("Scan"), page);
  scan_button_->setObjectName(QStringLiteral("bookScanScanButton"));
  scan_button_->setDefault(true);
  scan_button_->setToolTip(
      tr("Scans the next pages, whatever is highlighted in the strip. The Space key does the same."));
  scan_button_->setMinimumWidth(140);
  // The buttons that act on scans wrap onto a second line where their labels are too long
  // for one (some languages, with Cancel Scan and Back to Next Pages both shown), so the
  // row never makes the window wider. Finished and Scan keep their place at the right.
  auto* actions = new QWidget(page);
  actions->setObjectName(QStringLiteral("bookScanActionRow"));
  // The gap the row's own layout leaves between buttons (some styles report none: 6 then).
  const int style_gap = page->style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, page);
  const int gap = style_gap >= 0 ? style_gap : 6;
  auto* actions_layout = new FlowLayout(actions, gap, gap);
  actions_layout->setContentsMargins(0, 0, 0, 0);
  for (QPushButton* button :
       {rescan_button_, delete_scan_button_, cancel_scan_button_, back_to_next_button_, select_all_button_}) {
    actions_layout->addWidget(button);
  }
  buttons->addWidget(actions, 1);
  buttons->addWidget(finished_button_, 0, Qt::AlignTop);
  buttons->addWidget(scan_button_, 0, Qt::AlignTop);
  layout->addLayout(buttons);
  stack_->addWidget(page);

  // Space scans too, so the user never reaches for the mouse while handling the book.
  auto* space = new QShortcut(QKeySequence(Qt::Key_Space), page);
  space->setContext(Qt::WidgetWithChildrenShortcut);
  connect(space, &QShortcut::activated, this, [this] {
    if (step_ == Step::Scanning && scan_button_->isEnabled()) {
      start_page_scan();
    }
  });
  // Select All highlights every scan. A text field with the focus keeps the key for its
  // own text (it accepts the shortcut override).
  auto* select_all = new QShortcut(QKeySequence(QKeySequence::SelectAll), page);
  select_all->setContext(Qt::WidgetWithChildrenShortcut);
  connect(select_all, &QShortcut::activated, this, [this] {
    if (step_ == Step::Scanning) {
      select_all_scans();
    }
  });
  connect(select_all_button_, &QPushButton::clicked, this, &BookScanDialog::select_all_scans);
  // The Delete key deletes the highlighted scans, and only those: with none highlighted it
  // does nothing, so the newest scan goes only by the button. A text field or a number box
  // with the focus keeps the key for its own text, as with Select All.
  auto* delete_key = new QShortcut(QKeySequence(Qt::Key_Delete), page);
  delete_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(delete_key, &QShortcut::activated, this, [this] {
    if (step_ == Step::Scanning && !picked_scans_.empty() && delete_scan_button_->isEnabled()) {
      delete_selected_scans();
    }
  });
  connect(delete_scan_button_, &QPushButton::clicked, this, &BookScanDialog::delete_selected_scans);
  strip->on_page_clicked = [this](int row, Qt::KeyboardModifiers modifiers) { strip_page_clicked(row, modifiers); };
  strip->on_empty_clicked = [this](Qt::KeyboardModifiers modifiers) { strip_empty_clicked(modifiers); };
  // A press on the box editor finishes a Tilt still being typed first, so the drag moves the
  // boxes at that angle.
  spread_preview_->on_press = [this] { apply_typed_tilt(); };
  spread_preview_->on_edited = [this] {
    if (edit_cover_) {
      BookCover* cover = shown_cover();
      if (cover == nullptr) {
        return;
      }
      cover->layout.outline = spread_preview_->box();
      if (!separate_covers()) {
        cover->layout.spine_left = spread_preview_->line_a();
        cover->layout.spine_right = spread_preview_->line_b();
      }
      cover->user_edited = true;
      update_book_area();
      thumbnails_.clear();
      save_project_quietly();
      refresh_scanning_page();
      return;
    }
    const int index = selected_scan();
    if (index < 0) {
      return;
    }
    auto& scan = project_.scans[static_cast<std::size_t>(index)];
    scan.layout.spread = spread_preview_->box();
    scan.layout.gutter = spread_preview_->line_a();
    scan.user_edited = true;
    thumbnails_.clear();
    save_project_quietly();
    refresh_scanning_page();
  };
  connect(pages_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (!refreshing_ && index >= 0) {
      set_scan_mode(index == 1 ? BookScanMode::OnePage : BookScanMode::TwoPages);
    }
  });
  connect(use_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    // No item: the highlighted scans differ ("Mixed"), which is shown, never chosen.
    if (refreshing_ || index < 0) {
      return;
    }
    set_scan_use(index == 1 ? BookPageUse::LeftOnly : index == 2 ? BookPageUse::RightOnly : BookPageUse::Both);
  });
  connect(scan_up_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (refreshing_ || scan_in_progress()) {
      return;
    }
    set_up_turns((4 - index) % 4);
    if (!project_.scans.empty() || project_.cover) {
      status_label_->setText(tr("Every scan of this book was turned."));
    }
    refresh_scanning_page();
  });
  connect(spread_tilt_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    if (refreshing_) {
      return;
    }
    if (edit_cover_) {
      BookCover* cover = shown_cover();
      if (cover == nullptr) {
        return;
      }
      cover->layout.outline.angle_degrees = value;
      cover->user_edited = true;
      update_book_area();
    } else if (const int scan = selected_scan(); scan >= 0) {
      project_.scans[static_cast<std::size_t>(scan)].layout.spread.angle_degrees = value;
      project_.scans[static_cast<std::size_t>(scan)].user_edited = true;
    } else {
      return;
    }
    thumbnails_.clear();
    save_project_quietly();
    refresh_scanning_page();
  });
  connect(rotate, &QPushButton::clicked, this, [this] { turn_selected_scan(2); });
  connect(turn_left_button_, &QPushButton::clicked, this, [this] { turn_selected_scan(3); });
  connect(turn_right_button_, &QPushButton::clicked, this, [this] { turn_selected_scan(1); });
  for (QComboBox* combo : {scan_resolution_combo_, scan_color_combo_, scan_area_combo_}) {
    connect(combo, &QComboBox::currentIndexChanged, this, [this] {
      if (!refreshing_) {
        capture_controls_changed();
      }
    });
  }
  connect(grayscale_switch_, &QPushButton::clicked, this, [this] {
    project_.capture_mode = ScanColorMode::Grayscale;
    grayscale_hint_->setVisible(false);
    grayscale_switch_->setVisible(false);
    save_project_quietly();
    refresh_capture_controls();
    status_label_->setText(tr("The next pages are scanned in Grayscale."));
  });
  connect(beep_check_, &QCheckBox::toggled, this,
          [](bool on) { app_settings().setValue(QStringLiteral("bookScan/beep"), on); });
  connect(scanner_button_check_, &QCheckBox::toggled, this, [this](bool on) {
    app_settings().setValue(QStringLiteral("bookScan/scannerButton"), on);
    scanner_log(on ? QStringLiteral("the scan button option was turned on") : QStringLiteral("the scan button option was turned off"));
    update_scanner_button();
  });
  connect(detect_check_, &QCheckBox::toggled, this, [this](bool on) {
    if (!refreshing_) {
      set_detect_each_scan(on);
    }
  });
  connect(scan_button_, &QPushButton::clicked, this, &BookScanDialog::start_page_scan);
  connect(rescan_button_, &QPushButton::clicked, this, &BookScanDialog::rescan_selected);
  connect(back_to_next_button_, &QPushButton::clicked, this, &BookScanDialog::back_to_next_pages);
  connect(cancel_scan_button_, &QPushButton::clicked, this, &BookScanDialog::cancel_scan);
  connect(finished_button_, &QPushButton::clicked, this, &BookScanDialog::finish_scanning);
}

void BookScanDialog::build_review_page() {
  auto* page = new QWidget(stack_);
  page->setObjectName(QStringLiteral("bookScanReviewPage"));
  auto* layout = new QHBoxLayout(page);
  auto* left = new QVBoxLayout;
  auto* pages_list = new BookPagesList(page);
  pages_list_ = pages_list;
  pages_list_->setObjectName(QStringLiteral("bookScanPagesList"));
  pages_list_->setIconSize(QSize(80, 112));
  pages_list_->setResizeMode(QListView::Adjust);
  pages_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  pages_list_->setToolTip(tr("Drag pages to change their order"));
  // Each item is as wide as its label, so a page's own output ("4 (Color)") shows in full.
  pages_list_->setTextElideMode(Qt::ElideNone);
  pages_list_->setSpacing(6);
  left->addWidget(pages_list_, 1);
  auto* list_buttons = new QHBoxLayout;
  auto* remove = new QPushButton(tr("Delete"), page);
  remove->setObjectName(QStringLiteral("bookScanDeletePagesButton"));
  auto* rotate = new QPushButton(tr("Turn 180 Degrees"), page);
  rotate->setObjectName(QStringLiteral("bookScanRotatePagesButton"));
  auto* blank = new QPushButton(tr("Insert Blank Page"), page);
  blank->setObjectName(QStringLiteral("bookScanBlankPageButton"));
  // Back to the scanning step, first in the row as a wizard's Back is.
  auto* back = new QPushButton(tr("Back"), page);
  back->setObjectName(QStringLiteral("bookScanReviewBackButton"));
  back->setToolTip(tr("Return to scanning to add pages or scan some again"));
  edit_page_button_ = new QPushButton(tr("Edit Scan"), page);
  edit_page_button_->setObjectName(QStringLiteral("bookScanEditPageButton"));
  edit_page_button_->setToolTip(tr("Show this page's scan with its boxes, to adjust them or scan it again. With "
                                   "several pages selected, their scans are highlighted together."));
  for (QPushButton* button : {back, remove, rotate, blank, edit_page_button_}) {
    button->setAutoDefault(false);
    list_buttons->addWidget(button);
    if (button == back) {
      list_buttons->addSpacing(12);
    }
  }
  list_buttons->addStretch(1);
  left->addLayout(list_buttons);
  layout->addLayout(left, 1);

  auto* side = new QVBoxLayout;
  review_preview_ = new QLabel(page);
  review_preview_->setObjectName(QStringLiteral("bookScanReviewPreview"));
  review_preview_->setMinimumSize(260, 340);
  review_preview_->setAlignment(Qt::AlignCenter);
  side->addWidget(review_preview_, 1);
  auto* form = new QFormLayout;
  review_form_ = form;
  size_combo_ = new QComboBox(page);
  size_combo_->setObjectName(QStringLiteral("bookScanSizeCombo"));
  size_combo_->addItem(tr("Measured (fits larger pages)"), QStringLiteral("median"));
  size_combo_->addItem(tr("Largest measured page"), QStringLiteral("largest"));
  size_combo_->addItem(tr("From the cover"), QStringLiteral("cover"));
  size_combo_->addItem(tr("Custom"), QStringLiteral("custom"));
  size_combo_->addItem(tr("A4"), QStringLiteral("a4"));
  size_combo_->addItem(tr("A5"), QStringLiteral("a5"));
  size_combo_->addItem(tr("US Letter"), QStringLiteral("letter"));
  size_combo_->addItem(tr("6 x 9 in"), QStringLiteral("6x9"));
  size_combo_->addItem(tr("5.5 x 8.5 in"), QStringLiteral("5.5x8.5"));
  size_combo_->setToolTip(tr("Measured: the usual size of the scanned pages. A page that is clearly larger makes "
                             "every page of the PDF large enough to hold it, and the smaller pages get white "
                             "around them. Any other size cuts off what does not fit on it."));
  form->addRow(tr("Page size:"), size_combo_);
  auto* custom_row = new QHBoxLayout;
  custom_width_ = new QDoubleSpinBox(page);
  custom_width_->setObjectName(QStringLiteral("bookScanCustomWidth"));
  custom_height_ = new QDoubleSpinBox(page);
  custom_height_->setObjectName(QStringLiteral("bookScanCustomHeight"));
  for (QDoubleSpinBox* spin : {custom_width_, custom_height_}) {
    if (metric_units()) {
      spin->setRange(20.0, 1000.0);
      spin->setDecimals(0);
      spin->setSuffix(tr(" mm"));
    } else {
      spin->setRange(1.0, 40.0);
      spin->setDecimals(2);
      spin->setSuffix(tr(" in"));
    }
  }
  custom_row->addWidget(custom_width_);
  custom_row->addWidget(new QLabel(QStringLiteral("x"), page));
  custom_row->addWidget(custom_height_);
  form->addRow(QString(), custom_row);
  review_margin_spin_ = make_binding_margin_spin(page, QStringLiteral("bookScanReviewBindingMarginSpin"));
  form->addRow(tr("Binding margin:"), review_margin_spin_);
  output_combo_ = new QComboBox(page);
  output_combo_->setObjectName(QStringLiteral("bookScanOutputCombo"));
  output_combo_->addItems({tr("Color"), tr("Grayscale"), tr("Black and white")});
  form->addRow(tr("Output:"), output_combo_);
  page_output_combo_ = new QComboBox(page);
  page_output_combo_->setObjectName(QStringLiteral("bookScanPageOutputCombo"));
  page_output_combo_->addItem(tr("Same as the book"), -1);
  page_output_combo_->addItem(tr("Color"), static_cast<int>(BookOutputMode::Color));
  page_output_combo_->addItem(tr("Grayscale"), static_cast<int>(BookOutputMode::Grayscale));
  page_output_combo_->addItem(tr("Black and white"), static_cast<int>(BookOutputMode::BlackAndWhite));
  page_output_combo_->setToolTip(tr("Give the selected pages their own output, such as color plates in a black and "
                                    "white book"));
  form->addRow(tr("Selected pages:"), page_output_combo_);
  threshold_slider_ = new QSlider(Qt::Horizontal, page);
  threshold_slider_->setObjectName(QStringLiteral("bookScanThresholdSlider"));
  threshold_slider_->setRange(1, 255);
  form->addRow(tr("Threshold:"), threshold_slider_);
  output_dpi_combo_ = new QComboBox(page);
  output_dpi_combo_->setObjectName(QStringLiteral("bookScanOutputDpiCombo"));
  output_dpi_combo_->addItem(tr("As scanned"), 0);
  for (const int dpi : {600, 400, 300, 200, 150}) {
    output_dpi_combo_->addItem(tr("%1 dpi").arg(dpi), dpi);
  }
  form->addRow(tr("Resolution:"), output_dpi_combo_);
  quality_combo_ = new QComboBox(page);
  quality_combo_->setObjectName(QStringLiteral("bookScanQualityCombo"));
  populate_pdf_image_quality_combo(*quality_combo_, project_.quality_id);
  form->addRow(tr("Image quality:"), quality_combo_);
  // Recognition runs only when the PDF is exported with this ticked, with the engine and
  // language picked here; its text goes into the PDF and nowhere else (docs/book-scan.md).
  searchable_check_ = new QCheckBox(tr("Make the PDF searchable (recognize text)"), page);
  searchable_check_->setObjectName(QStringLiteral("bookScanSearchableCheck"));
  searchable_check_->setToolTip(tr("Reads the text on every page when the PDF is exported and writes it invisibly "
                                   "over the page image, so PDF readers can find, select and copy it. The pages "
                                   "look the same, and exporting takes longer."));
  form->addRow(searchable_check_);
  // Engine and Language are two more rows of this form, in its label column.
  ocr_picker_ = new OcrEnginePicker(QStringLiteral("bookScanOcr"), page, form);
  side->addLayout(form);
  review_summary_ = new QLabel(page);
  review_summary_->setObjectName(QStringLiteral("bookScanReviewSummary"));
  review_summary_->setWordWrap(true);
  side->addWidget(review_summary_);
  // Which pages the chosen page size cuts off, when it does.
  review_cut_note_ = new QLabel(page);
  review_cut_note_->setObjectName(QStringLiteral("bookScanReviewCutNote"));
  review_cut_note_->setWordWrap(true);
  review_cut_note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  review_cut_note_->setVisible(false);
  side->addWidget(review_cut_note_);
  auto* buttons = new QHBoxLayout;
  auto* open_folder = new QPushButton(tr("Open Book Folder"), page);
  open_folder->setObjectName(QStringLiteral("bookScanOpenFolderButton"));
  open_folder->setToolTip(tr("Show the scans in the file manager. This window stays open."));
  open_folder->setAutoDefault(false);
  auto* export_button = new QPushButton(tr("Export PDF..."), page);
  export_button->setObjectName(QStringLiteral("bookScanExportButton"));
  export_button->setDefault(true);
  buttons->addWidget(open_folder);
  buttons->addStretch(1);
  buttons->addWidget(export_button);
  side->addLayout(buttons);
  layout->addLayout(side);
  stack_->addWidget(page);

  pages_list->on_move = [this](const std::vector<int>& rows, int before) {
    // Later: the list is rebuilt, which must not happen inside its own drop.
    QTimer::singleShot(0, this, [this, rows, before] { move_review_pages(rows, before); });
  };
  connect(pages_list_, &QListWidget::currentRowChanged, this, &BookScanDialog::refresh_review_preview);
  connect(pages_list_, &QListWidget::itemSelectionChanged, this, &BookScanDialog::update_page_output_combo);
  connect(page_output_combo_, &QComboBox::currentIndexChanged, this, [this] {
    if (!refreshing_) {
      page_output_changed();
    }
  });
  connect(remove, &QPushButton::clicked, this, &BookScanDialog::delete_selected_pages);
  connect(rotate, &QPushButton::clicked, this, &BookScanDialog::rotate_selected_pages);
  connect(blank, &QPushButton::clicked, this, &BookScanDialog::insert_blank_page);
  connect(back, &QPushButton::clicked, this, [this] {
    project_.finished_scanning = false;
    edit_cover_ = false;
    clear_picked_scans();
    save_project_quietly();
    go_to(Step::Scanning);
  });
  const auto edit_current = [this] {
    QListWidgetItem* item = pages_list_->currentItem();
    if (item == nullptr) {
      return;
    }
    const BookPageRef page = page_from_variant(item->data(Qt::UserRole));
    // Several pages selected, the current one a scanned page among them: all their scans
    // are highlighted in the scanning step, with the current page's scan in the editor.
    std::vector<int> scans;
    if (page.kind == BookPageRef::Kind::Scan && item->isSelected()) {
      for (const int row : selected_review_rows()) {
        const BookPageRef other = page_from_variant(pages_list_->item(row)->data(Qt::UserRole));
        if (other.kind == BookPageRef::Kind::Scan && std::find(scans.begin(), scans.end(), other.scan) == scans.end()) {
          scans.push_back(other.scan);
        }
      }
    }
    QTimer::singleShot(0, this, [this, page, scans] {
      if (scans.size() > 1) {
        edit_scans(scans, page.scan);
      } else {
        edit_page(page);
      }
    });
  };
  connect(edit_page_button_, &QPushButton::clicked, this, edit_current);
  connect(pages_list_, &QListWidget::itemDoubleClicked, this, edit_current);
  connect(size_combo_, &QComboBox::currentIndexChanged, this, [this] {
    if (refreshing_) {
      return;
    }
    const QString token = size_combo_->currentData().toString();
    if (token == QLatin1String("median")) {
      project_.size_policy = BookPageSizePolicy::Median;
    } else if (token == QLatin1String("largest")) {
      project_.size_policy = BookPageSizePolicy::Largest;
    } else if (token == QLatin1String("cover")) {
      project_.size_policy = BookPageSizePolicy::Cover;
    } else {
      const BookPageSize current = resolved_page_size(project_);
      project_.size_policy = BookPageSizePolicy::Custom;
      project_.custom_size = current;
      for (const auto& preset : kSizePresets) {
        if (token == QLatin1String(preset.token)) {
          project_.custom_size = {preset.width, preset.height};
        }
      }
    }
    thumbnails_.clear();
    save_project_quietly();
    refresh_review_page();
  });
  const auto custom_changed = [this] {
    if (refreshing_) {
      return;
    }
    const double factor = metric_units() ? 25.4 : 1.0;
    project_.size_policy = BookPageSizePolicy::Custom;
    project_.custom_size = {custom_width_->value() / factor, custom_height_->value() / factor};
    thumbnails_.clear();
    save_project_quietly();
    refresh_review_page();
  };
  connect(custom_width_, &QDoubleSpinBox::editingFinished, this, custom_changed);
  connect(custom_height_, &QDoubleSpinBox::editingFinished, this, custom_changed);
  connect(output_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (refreshing_) {
      return;
    }
    project_.output.mode = index == 1   ? BookOutputMode::Grayscale
                           : index == 2 ? BookOutputMode::BlackAndWhite
                                        : BookOutputMode::Color;
    save_project_quietly();
    refresh_review_page();
  });
  connect(threshold_slider_, &QSlider::valueChanged, this, [this](int value) {
    if (refreshing_) {
      return;
    }
    project_.output.threshold = value;
    refresh_review_preview();
  });
  connect(threshold_slider_, &QSlider::sliderReleased, this, &BookScanDialog::save_project_quietly);
  connect(output_dpi_combo_, &QComboBox::currentIndexChanged, this, [this] {
    if (!refreshing_) {
      project_.output_dpi = output_dpi_combo_->currentData().toInt();
      save_project_quietly();
      refresh_review_page();
    }
  });
  connect(quality_combo_, &QComboBox::currentIndexChanged, this, [this] {
    if (!refreshing_) {
      project_.quality_id = quality_combo_->currentData().toString();
      save_project_quietly();
    }
  });
  connect(searchable_check_, &QCheckBox::toggled, this, [this](bool checked) {
    ocr_picker_->set_rows_visible(checked);
    if (checked) {
      ocr_picker_->refresh();
    }
    if (!refreshing_) {
      project_.output_searchable = checked;
      save_project_quietly();
    }
  });
  connect(open_folder, &QPushButton::clicked, this, &BookScanDialog::open_book_folder);
  connect(export_button, &QPushButton::clicked, this, [this] {
    // The name becomes a file name, so the translated fallback loses its direction isolate.
    QString name =
        without_direction_isolates(project_.title.trimmed().isEmpty() ? tr("Book") : project_.title.trimmed());
    for (const QChar bad : QStringLiteral("\\/:*?\"<>|")) {
      name.replace(bad, QLatin1Char('_'));
    }
    const QString path = get_save_file_name(this, tr("Export Book PDF"), QDir(project_.folder).filePath(name + QStringLiteral(".pdf")),
                                            tr("PDF (*.pdf)"), nullptr, QStringLiteral("bookScanExportFileDialog"));
    if (!path.isEmpty()) {
      export_pdf(path, true);
    }
  });
}

void BookScanDialog::connect_session() {
  if (session_ == nullptr) {
    return;
  }
  connect(session_.get(), &ScannerSession::finished, this, &BookScanDialog::scan_finished);
  connect(session_.get(), &ScannerSession::progress, this, [this](int percent) {
    progress_bar_->setRange(0, 100);
    progress_bar_->setValue(percent);
  });
  connect(session_.get(), &ScannerSession::status_message, this,
          [this](const QString& text) { status_label_->setText(text); });
  connect(session_.get(), &ScannerSession::devices_changed, this, &BookScanDialog::devices_changed);
  connect(session_.get(), &ScannerSession::scan_button_pressed, this, &BookScanDialog::scanner_button_pressed);
}

void BookScanDialog::refresh_devices() {
  if (device_combo_ == nullptr) {
    return;
  }
  if (session_ == nullptr) {
    device_combo_->clear();
    device_combo_->addItem(tr("Scanning is not available here"));
    scan_cover_button_->setEnabled(false);
    return;
  }
  // Refresh also lets go of the open scanner: one switched off and on since then has a
  // dead handle.
  if (!scan_in_progress()) {
    drop_session();
  }
  apply_devices(session_->devices());
}

void BookScanDialog::apply_devices(const std::vector<ScannerDeviceInfo>& devices) {
  // A book under way keeps its scanner selected; the setup step keeps the user's pick.
  const QString preferred = step_ != Step::Setup && !project_.device_id.isEmpty()
                                ? project_.device_id
                                : device_combo_->currentData().toString();
  {
    const QSignalBlocker blocker(device_combo_);
    device_combo_->clear();
    for (const auto& device : devices) {
      device_combo_->addItem(device.name, device.id);
    }
    if (devices.empty()) {
      device_combo_->addItem(tr("No scanner found"));
    }
    int index = preferred.isEmpty() ? -1 : device_combo_->findData(preferred);
    if (index < 0 && !project_.device_id.isEmpty()) {
      index = device_combo_->findData(project_.device_id);
    }
    if (index >= 0) {
      device_combo_->setCurrentIndex(index);
    }
  }
  const bool found = !devices.empty();
  scan_cover_button_->setEnabled(found && !scan_in_progress());
  skip_cover_button_->setEnabled(found);
  const QString hint = found ? QString() : tr("Switch on or connect a scanner. This list updates when one appears.");
  scan_cover_button_->setToolTip(hint);
  device_combo_->setToolTip(hint);
  // Past the setup step: is the book's scanner still there?
  const bool listed = step_ == Step::Setup || project_.device_id.isEmpty() ||
                      std::any_of(devices.begin(), devices.end(),
                                  [this](const ScannerDeviceInfo& device) { return device.id == project_.device_id; });
  const QString off_text = tr("The scanner is switched off or disconnected. Switch it on to keep scanning.");
  if (!listed) {
    status_label_->setText(off_text);
  } else if (status_label_->text() == off_text) {
    status_label_->clear();
  }
  if (listed != device_listed_) {
    device_listed_ = listed;
    resolution_combo_->setEnabled(capabilities_.direct_control && device_listed_);
    color_combo_->setEnabled(capabilities_.direct_control && device_listed_);
    refresh_capture_controls();
  }
}

void BookScanDialog::devices_changed(const std::vector<ScannerDeviceInfo>& devices) {
  apply_devices(devices);
  // The open scanner's handle may be dead now (switched off and on): open it again on
  // the next scan, which also reads its resolutions and bed size again.
  if (scan_in_progress()) {
    drop_after_scan_ = session_open_;
  } else {
    drop_session();
  }
  // A scanner that is off is not listened for; one that is back is listened for again.
  update_scanner_button();
}

void BookScanDialog::update_scanner_button() {
  if (scanner_button_check_ == nullptr) {
    return;
  }
  const bool declared = session_ != nullptr && session_->has_scan_button();
  scanner_button_check_->setVisible(declared);
  // Only the scanning step listens: on every other step, and with the window closed, the
  // scanner's buttons do in Windows what they always did.
  const bool listen = declared && step_ == Step::Scanning && isVisible() && device_listed_ &&
                      scanner_button_check_->isChecked();
  if (session_ != nullptr) {
    session_->set_scan_button_listening(listen);
  }
  if (listen != scanner_button_listening_) {
    scanner_button_listening_ = listen;
    scanner_log(listen ? QStringLiteral("the scanning step listens for the scanner's scan button")
                       : QStringLiteral("the scanning step stopped listening for the scanner's scan button"));
  }
  show_instruction();
}

void BookScanDialog::prepare_scanner_button() {
  // A book that is continued has not opened its scanner yet. Opening it here, without any
  // message when that fails, lets the step show the option before the first scan. With the
  // option off nothing changes: the scanner is opened by the first scan, as always.
  if (step_ == Step::Scanning && session_ != nullptr && !session_open_ && !scan_in_progress() && device_listed_ &&
      scanner_button_check_->isChecked()) {
    QApplication::setOverrideCursor(Qt::WaitCursor);
    ensure_session_open(false);
    QApplication::restoreOverrideCursor();
  }
  update_scanner_button();
}

void BookScanDialog::show_instruction() {
  if (instruction_label_ == nullptr || scanner_button_hint_ == nullptr) {
    return;
  }
  instruction_label_->setText(instruction_text_);
  scanner_button_hint_->setVisible(instruction_names_scan_ && scanner_button_listening_);
}

void BookScanDialog::scanner_button_pressed(const QString& device_id) {
  // Exactly what the Scan button does at this moment, or nothing: a press is never kept
  // for later. Every drop is written to the scanner log with its reason.
  const auto dropped = [](const QString& why) { scanner_log(QStringLiteral("scan button press dropped: ") + why); };
  if (step_ != Step::Scanning || !scanner_button_listening_) {
    dropped(QStringLiteral("the scanning step is not listening"));
    return;
  }
  if (!project_.device_id.isEmpty() && device_id.compare(project_.device_id, Qt::CaseInsensitive) != 0) {
    dropped(QStringLiteral("it came from another scanner (%1)").arg(device_id));
    return;
  }
  if (scan_in_progress()) {
    dropped(QStringLiteral("a scan is running"));
    return;
  }
  if (!isVisible() || !scan_button_->isVisible() || !scan_button_->isEnabled()) {
    dropped(QStringLiteral("the Scan button is not available now"));
    return;
  }
  if (QApplication::activeModalWidget() != nullptr) {
    dropped(QStringLiteral("a dialog is open"));
    return;
  }
  if (scanner_button_quiet_.isValid() && scanner_button_quiet_.elapsed() < kScannerButtonQuietMs) {
    dropped(QStringLiteral("it came %1 ms after the last press or scan (under %2 ms counts as a double)")
                .arg(scanner_button_quiet_.elapsed())
                .arg(kScannerButtonQuietMs));
    return;
  }
  scanner_log(QStringLiteral("scan button press accepted: scanning the next pages"));
  scanner_button_quiet_.start();
  start_page_scan();
}

void BookScanDialog::drop_session() {
  if (!session_open_) {
    return;
  }
  session_open_ = false;
  if (session_ != nullptr) {
    session_->close();
  }
}

void BookScanDialog::start_session_scan(const ScanRequest& request) {
  last_request_ = request;
  scan_retried_ = false;
  session_->start_scan(last_request_);
}

bool BookScanDialog::retry_after_device_loss() {
  drop_after_scan_ = false;
  drop_session();
  if (!ensure_session_open(false)) {
    return false;
  }
  scan_retried_ = true;
  ScanRequest request = last_request_;
  if (pending_ != PendingScan::Cover && pending_ != PendingScan::RescanCover) {
    request.dpi = nearest_offered_dpi(request.dpi);  // the reopened scanner may offer other resolutions
  }
  status_label_->setText(tr("Reconnected to the scanner. Scanning again..."));
  session_->start_scan(request);
  return true;
}

void BookScanDialog::go_to(Step step) {
  // A Tilt still being typed belongs to the step that is left.
  apply_typed_tilt();
  step_ = step;
  if (step != Step::Setup && setup_result_label_ != nullptr) {
    // The next book is started or continued: the last export's result line goes.
    setup_result_label_->clear();
    setup_result_label_->setVisible(false);
  }
  switch (step) {
    case Step::Setup:
      step_bar_->setAccessibleName(tr("1. Set up and scan the cover"));
      stack_->setCurrentIndex(0);
      break;
    case Step::Cover:
      step_bar_->setAccessibleName(tr("2. Check the book"));
      stack_->setCurrentIndex(1);
      refresh_cover_page();
      break;
    case Step::Scanning:
      step_bar_->setAccessibleName(tr("3. Scan the pages"));
      stack_->setCurrentIndex(2);
      refresh_scanning_page();
      scan_button_->setFocus();
      break;
    case Step::Review:
      step_bar_->setAccessibleName(tr("4. Review and export"));
      stack_->setCurrentIndex(3);
      refresh_review_page();
      break;
  }
  step_bar_->set_current(static_cast<int>(step));
  // Leaving the scanning step stops the listening at once. Entering it starts it after the
  // page is shown (the scanner may have to be opened first).
  update_scanner_button();
  if (step == Step::Scanning) {
    QTimer::singleShot(0, this, &BookScanDialog::prepare_scanner_button);
  }
}

void BookScanDialog::set_project_folder(const QString& folder) {
  folder_edit_->setText(QDir::toNativeSeparators(folder));
}

void BookScanDialog::set_title(const QString& title) {
  title_edit_->setText(title);
  project_.title = title;
}

bool BookScanDialog::ensure_project_folder() {
  if (!project_.folder.isEmpty()) {
    return true;
  }
  const QString folder = QDir::fromNativeSeparators(folder_edit_->text().trimmed());
  if (folder.isEmpty()) {
    show_scan_error(tr("Choose a project folder first."));
    return false;
  }
  const QDir dir(folder);
  if (dir.exists(QString::fromLatin1(kBookProjectFileName))) {
    show_scan_error(tr("That folder already holds a book scan. Continue it, start over, or choose another folder."));
    return false;
  }
  if (!QDir().mkpath(QDir(folder).filePath(scans_dir_name()))) {
    show_scan_error(tr("The project folder %1 could not be created.").arg(QDir::toNativeSeparators(folder)));
    return false;
  }
  project_.folder = QDir(folder).absolutePath();
  project_.title = title_edit_->text().trimmed();
  project_.author = author_edit_->text().trimmed();
  app_settings().setValue(QStringLiteral("bookScan/lastFolder"), QDir::toNativeSeparators(project_.folder));
  return true;
}

void BookScanDialog::refresh_folder_state() {
  if (folder_status_label_ == nullptr || continue_button_ == nullptr || step_ != Step::Setup ||
      !project_.folder.isEmpty()) {
    return;
  }
  const QString folder = QDir::fromNativeSeparators(folder_edit_->text().trimmed());
  folder_book_.reset();
  QString error;
  const bool has_manifest =
      !folder.isEmpty() && QFileInfo::exists(QDir(folder).filePath(QString::fromLatin1(kBookProjectFileName)));
  if (has_manifest) {
    folder_book_ = load_book_project(folder, &error);
  }
  const bool has_book = folder_book_.has_value();
  if (has_book) {
    const QString title = folder_book_->title.trimmed().isEmpty() ? tr("Untitled") : folder_book_->title.trimmed();
    const int scans = static_cast<int>(folder_book_->scans.size()) + (folder_book_->cover ? 1 : 0) + (folder_book_->back_cover ? 1 : 0);
    folder_status_label_->setText(
        folder_book_->finished_scanning
            ? tr("This folder holds \"%1\" (%n scan(s)), ready to export. Continue This Book reviews and exports it; "
                 "Start Over deletes its scans so a new book can be scanned here.",
                 nullptr, scans)
                  .arg(title)
            : tr("This folder holds \"%1\" (%n scan(s) so far). Continue This Book picks up where you stopped; "
                 "Start Over deletes its scans so a new book can be scanned here.",
                 nullptr, scans)
                  .arg(title));
    if (title_edit_->text().isEmpty() || title_from_folder_book_) {
      title_edit_->setText(folder_book_->title);
      author_edit_->setText(folder_book_->author);
      title_from_folder_book_ = true;
    }
    const int device = device_combo_->findData(folder_book_->device_id);
    if (device >= 0) {
      device_combo_->setCurrentIndex(device);
    }
  } else {
    if (title_from_folder_book_) {
      title_edit_->clear();
      author_edit_->clear();
      title_from_folder_book_ = false;
    }
    folder_status_label_->setText(has_manifest ? tr("This folder holds a book scan Patchy cannot read: %1").arg(error)
                                               : tr("A new book is saved in this folder."));
  }
  continue_button_->setVisible(has_book);
  start_over_button_->setVisible(has_book);
  scan_cover_button_->setVisible(!has_book);
  skip_cover_button_->setVisible(!has_book);
  setup_instructions_->setVisible(!has_book);
  scan_cover_button_->setDefault(!has_book);
  continue_button_->setDefault(has_book);
}

void BookScanDialog::continue_book() {
  if (scan_in_progress() || step_ != Step::Setup) {
    return;
  }
  const QString folder = QDir::fromNativeSeparators(folder_edit_->text().trimmed());
  QString error;
  auto loaded = load_book_project(folder, &error);
  if (!loaded) {
    show_scan_error(error);
    refresh_folder_state();
    return;
  }
  // The settings step needs to know what the scanner can do; the other steps open it
  // on the first scan.
  const bool to_cover = loaded->scans.empty() && !loaded->finished_scanning;
  if (to_cover && !ensure_session_open()) {
    return;
  }
  const QString device = device_combo_->currentData().toString();
  project_ = std::move(*loaded);
  // The scanner picked in the setup step (the book's own when it is listed).
  if (!device.isEmpty()) {
    project_.device_id = device;
  }
  if (!title_edit_->text().trimmed().isEmpty()) {
    project_.title = title_edit_->text().trimmed();
  }
  project_.author = author_edit_->text().trimmed();
  thumbnails_.clear();
  small_scans_.clear();
  preview_key_.clear();
  scan_views_.clear();
  scan_view_order_.clear();
  strip_signature_.clear();
  grayscale_hint_shown_ = !project_.scans.empty();
  edit_cover_ = false;
  back_cover_shown_ = false;
  clear_picked_scans();
  folder_book_.reset();
  app_settings().setValue(QStringLiteral("bookScan/lastFolder"), QDir::toNativeSeparators(project_.folder));
  save_project_quietly();
  go_to(project_.finished_scanning ? Step::Review : to_cover ? Step::Cover : Step::Scanning);
}

void BookScanDialog::start_over() {
  if (scan_in_progress() || step_ != Step::Setup || !folder_book_) {
    return;
  }
  const BookProject old = *folder_book_;
  if (!quiet_) {
    const int scans = static_cast<int>(old.scans.size()) + (old.cover ? 1 : 0) + (old.back_cover ? 1 : 0);
    const auto answer = show_warning_message(
        this, tr("Scan a Book to PDF"),
        tr("Delete the %n scan(s) of \"%1\" in %2 and start a new book there? Other files in the folder, such as an "
           "exported PDF, are kept. This cannot be undone.",
           nullptr, scans)
            .arg(old.title.trimmed().isEmpty() ? tr("Untitled") : old.title.trimmed(), QDir::toNativeSeparators(old.folder)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No, QStringLiteral("bookScanStartOverMessageBox"));
    if (answer != QMessageBox::Yes) {
      return;
    }
  }
  release_scan_details();
  delete_book_project_files(old, false);
  thumbnails_.clear();
  small_scans_.clear();
  preview_key_.clear();
  scan_views_.clear();
  scan_view_order_.clear();
  strip_signature_.clear();
  refresh_folder_state();
}

void BookScanDialog::open_book_folder() {
  save_project_quietly();
  if (project_.folder.isEmpty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(project_.folder))) {
    show_scan_error(tr("The book folder %1 could not be opened.").arg(QDir::toNativeSeparators(project_.folder)));
  }
}

bool BookScanDialog::ensure_session_open(bool report) {
  if (session_ == nullptr) {
    if (report) {
      show_scan_error(tr("Scanning is not available here."));
    }
    return false;
  }
  if (session_open_) {
    return true;
  }
  // Once the book is under way it keeps its scanner, even while another one is listed.
  QString device = device_combo_->currentData().toString();
  if (step_ != Step::Setup && !project_.device_id.isEmpty()) {
    device = project_.device_id;
  }
  QString error;
  if (!session_->open(device, &error)) {
    if (report) {
      show_scan_error(error.isEmpty() ? tr("The scanner could not be opened.") : error);
      if (!system_dialog_check_->isChecked()) {
        status_label_->setText(tr("Try \"Use the system scan dialog for each scan\" in step 1."));
      }
    }
    return false;
  }
  session_open_ = true;
  const std::vector<int> old_resolutions = capabilities_.resolutions;
  capabilities_ = session_->capabilities();
  project_.device_id = device;
  app_settings().setValue(QStringLiteral("bookScan/deviceId"), device);
  device_listed_ = true;
  // Opened again past the setup step (after the scanner turned off and on, say): keep the
  // capture settings to what it offers now.
  if (step_ != Step::Setup && capabilities_.resolutions != old_resolutions) {
    const int wanted = project_.capture_dpi;
    const auto& offered = capabilities_.resolutions;
    if (!offered.empty() && std::find(offered.begin(), offered.end(), wanted) == offered.end()) {
      int nearest = offered.front();
      for (const int dpi : offered) {
        if (std::abs(dpi - wanted) < std::abs(nearest - wanted)) {
          nearest = dpi;
        }
      }
      project_.capture_dpi = nearest;
      status_label_->setText(tr("The scanner does not offer %1 dpi now; scanning at %2 dpi.").arg(wanted).arg(nearest));
    }
    rescan_dpi_ = nearest_offered_dpi(rescan_dpi_);
    fill_resolution_combo();
    refresh_capture_controls();
  }
  update_scanner_button();
  if (step_ == Step::Scanning) {
    // What the scanner offers decides whether Scan area is shown.
    refresh_capture_controls();
  }
  return true;
}

void BookScanDialog::show_scan_error(const QString& text) {
  last_error_ = text;
  if (quiet_) {
    return;
  }
  (void)show_warning_message(this, tr("Scan a Book to PDF"), text, QMessageBox::Ok, QMessageBox::Ok,
                             QStringLiteral("bookScanErrorMessageBox"));
}

void BookScanDialog::save_project_quietly() {
  if (project_.folder.isEmpty()) {
    return;
  }
  try {
    save_book_project(project_);
  } catch (const std::exception& error) {
    last_error_ = QString::fromStdString(error.what());
    status_label_->setText(last_error_);
  }
}

bool BookScanDialog::scan_in_progress() const {
  return pending_ != PendingScan::None;
}

void BookScanDialog::start_cover_scan() {
  // A Tilt typed for the cover that is scanned again is that cover's edit, made before the
  // rescan (which finds the outline again).
  apply_typed_tilt();
  if (scan_in_progress() || !ensure_project_folder() || !ensure_session_open()) {
    return;
  }
  const ScanRequest request = cover_scan_request();
  pending_ = PendingScan::Cover;
  scanning_back_cover_ = false;
  scan_cover_button_->setEnabled(false);
  status_label_->setText(separate_covers() ? tr("Scanning the front cover...") : tr("Scanning the cover..."));
  progress_bar_->setRange(0, 0);
  progress_bar_->setVisible(true);
  start_session_scan(request);
}

void BookScanDialog::start_back_cover_scan() {
  apply_typed_tilt();
  if (scan_in_progress() || !separate_covers() || !project_.cover || !ensure_session_open()) {
    return;
  }
  const ScanRequest request = cover_scan_request();
  // A rescan of a back cover already scanned keeps the book's settings, as Rescan Cover does.
  pending_ = project_.back_cover ? PendingScan::RescanCover : PendingScan::Cover;
  scanning_back_cover_ = true;
  // The status line is on the scanning step: the button says the scan is running.
  back_cover_button_->setEnabled(false);
  back_cover_button_->setText(tr("Scanning..."));
  status_label_->setText(tr("Scanning the back cover..."));
  progress_bar_->setRange(0, 0);
  progress_bar_->setVisible(true);
  start_session_scan(request);
}

void BookScanDialog::set_cover_style(BookCoverStyle style) {
  // The style is the setup step's choice; a scanned cover keeps the style it was scanned in.
  if (style != project_.cover_style && !project_.cover && !scan_in_progress()) {
    project_.cover_style = style;
    back_cover_shown_ = false;
    app_settings().setValue(QStringLiteral("bookScan/coverStyle"),
                            style == BookCoverStyle::Separate ? QStringLiteral("separate") : QStringLiteral("spread"));
  }
  if (cover_style_combo_ != nullptr) {
    const QSignalBlocker blocker(cover_style_combo_);
    cover_style_combo_->setCurrentIndex(separate_covers() ? 1 : 0);
  }
  update_setup_guide();
}

void BookScanDialog::update_setup_guide() {
  if (guide_heading_ == nullptr || placement_picture_ == nullptr) {
    return;
  }
  const bool separate = separate_covers();
  placement_picture_->set_style(project_.cover_style);
  guide_heading_->setText(separate ? tr("Scan the covers first") : tr("Scan the cover first"));
  const QStringList steps =
      separate ? QStringList{tr("Close the book and lay it on the glass with the front cover face down."),
                             tr("Press Scan Cover to scan the front cover."),
                             tr("In the next step, turn the book over and scan the back cover.")}
               : QStringList{tr("Open the book and lay it face down on the glass."),
                             tr("Fit the back cover, the spine and the front cover all on the glass."),
                             tr("Press Scan Cover. Patchy measures the book from this scan.")};
  for (std::size_t i = 0; i < guide_steps_.size() && i < static_cast<std::size_t>(steps.size()); ++i) {
    guide_steps_[i]->setText(steps[static_cast<qsizetype>(i)]);
  }
}

BookCover* BookScanDialog::shown_cover() {
  if (separate_covers() && back_cover_shown_ && project_.back_cover) {
    return &*project_.back_cover;
  }
  return project_.cover ? &*project_.cover : nullptr;
}

void BookScanDialog::show_back_cover(bool back) {
  // A Tilt typed for the cover shown so far stays with that cover.
  apply_typed_tilt();
  back_cover_shown_ = back && separate_covers() && project_.back_cover.has_value();
  if (step_ == Step::Cover) {
    refresh_cover_page();
  } else if (step_ == Step::Scanning) {
    edit_page({back_cover_shown_ ? BookPageRef::Kind::BackCover : BookPageRef::Kind::FrontCover, -1,
               BookPageSide::Left, 0});
  }
}

ScanRequest BookScanDialog::cover_scan_request() const {
  ScanRequest request;
  request.dpi = kCoverDpi;
  if (!capabilities_.resolutions.empty() &&
      std::find(capabilities_.resolutions.begin(), capabilities_.resolutions.end(), kCoverDpi) ==
          capabilities_.resolutions.end()) {
    request.dpi = capabilities_.resolutions.back();
    for (const int dpi : capabilities_.resolutions) {
      if (dpi >= kCoverDpi) {
        request.dpi = dpi;
        break;
      }
    }
  }
  request.mode = ScanColorMode::Color;
  request.output_base_path = QDir(project_.folder).filePath(scans_dir_name() + QStringLiteral("/cover-incoming"));
  return request;
}

void BookScanDialog::skip_cover() {
  // The scanner is opened here too, so the next step shows what it can do.
  if (scan_in_progress() || !ensure_project_folder() || !ensure_session_open()) {
    return;
  }
  project_.cover.reset();
  project_.back_cover.reset();
  back_cover_shown_ = false;
  project_.include_covers = false;
  save_project_quietly();
  go_to(Step::Cover);
}

QString BookScanDialog::store_scan_file(const QString& file, const QString& base_name) {
  // Scans are kept as lossless PNG; drivers hand over BMP (WIA) or other formats.
  const QString relative = scans_dir_name() + QLatin1Char('/') + base_name + QStringLiteral(".png");
  const QString target = QDir(project_.folder).filePath(relative);
  if (QFileInfo(file).suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive) == 0) {
    QFile::remove(target);
    if (QFile::rename(file, target)) {
      return relative;
    }
  }
  QImage image;
  {
    // Closed again before the driver's file is removed: Windows keeps an open file.
    QImageReader reader(file);
    reader.setAutoTransform(false);
    image = reader.read();
  }
  if (image.isNull()) {
    return {};
  }
  QFile::remove(target);
  QImageWriter writer(target, "png");
  if (!writer.write(image)) {
    return {};
  }
  QFile::remove(file);
  return relative;
}

void BookScanDialog::cancel_scan() {
  if (session_ == nullptr || !scan_in_progress() || !cancel_scan_button_->isEnabled()) {
    return;
  }
  session_->cancel();
  cancel_requested_ = true;
  // A scanner stops at its next chance, often only after the pass it is making: say at once
  // that the click took, and keep saying so until the scanner reports back.
  cancel_scan_button_->setEnabled(false);
  cancel_scan_button_->setText(tr("Cancelling..."));
  status_label_->setText(tr("Cancelling the scan..."));
  auto* notice = new QProgressDialog(
      tr("Cancelling the scan. The scanner stops as soon as it can, which can take a moment if it is in the "
         "middle of a pass."),
      tr("Hide"), 0, 0, this);
  notice->setObjectName(QStringLiteral("bookScanCancellingDialog"));
  notice->setWindowTitle(tr("Cancelling Scan"));
  notice->setWindowModality(Qt::WindowModal);
  notice->setAutoClose(false);
  notice->setAutoReset(false);
  notice->setMinimumDuration(0);
  notice->setAttribute(Qt::WA_DeleteOnClose);
  // Hide only closes the notice: the scan is already being cancelled.
  connect(notice, &QProgressDialog::canceled, notice, &QWidget::close);
  cancel_notice_ = notice;
  notice->show();
}

void BookScanDialog::close_cancel_notice() {
  if (cancel_notice_ != nullptr) {
    cancel_notice_->close();
    cancel_notice_ = nullptr;
  }
  cancel_scan_button_->setText(tr("Cancel Scan"));
  cancel_scan_button_->setEnabled(true);
}

void BookScanDialog::scan_finished(const ScanResult& result) {
  close_cancel_notice();
  scanner_button_quiet_.start();
  // A cancelled scan that ends with the scanner gone is not tried again.
  const bool cancel_requested = std::exchange(cancel_requested_, false);
  if (result.device_lost && pending_ != PendingScan::None && !scan_retried_ && !cancel_requested &&
      retry_after_device_loss()) {
    return;
  }
  if (drop_after_scan_ || result.device_lost) {
    drop_after_scan_ = false;
    drop_session();
  }
  const PendingScan pending = pending_;
  pending_ = PendingScan::None;
  const bool back_cover = std::exchange(scanning_back_cover_, false);
  progress_bar_->setVisible(false);
  cancel_scan_button_->setVisible(false);
  scan_cover_button_->setEnabled(true);
  back_cover_button_->setEnabled(true);
  back_cover_button_->setText(tr("Scan Back Cover"));
  scan_button_->setEnabled(true);
  rescan_button_->setEnabled(!project_.scans.empty() || edit_cover_);
  update_delete_button();
  finished_button_->setEnabled(true);
  const int rescan_target = rescan_target_;
  rescan_target_ = -1;
  if (result.status == ScannerAcquireStatus::Cancelled) {
    status_label_->setText(tr("Scan cancelled."));
    return;
  }
  if (result.status != ScannerAcquireStatus::Acquired) {
    const QString text = result.status == ScannerAcquireStatus::NoDevice ? tr("No scanner was found.")
                         : result.error.isEmpty()                         ? tr("The scan failed.")
                                                                          : result.error;
    status_label_->setText(text);
    show_scan_error(text);
    return;
  }
  const double dpi = result.horizontal_dpi > 0.0 ? result.horizontal_dpi : last_request_.dpi;
  // A rescan moves the new file onto the old one's name: no read for the editor's zoom may
  // hold that file open.
  release_scan_details();
  if (pending == PendingScan::Cover || pending == PendingScan::RescanCover) {
    apply_cover_scan(result.file_path, result.horizontal_dpi > 0.0 ? result.horizontal_dpi : kCoverDpi,
                     pending == PendingScan::RescanCover, back_cover);
  } else if (pending == PendingScan::Page) {
    apply_page_scan(result.file_path, dpi, last_request_.mode, -1);
  } else if (pending == PendingScan::Rescan) {
    apply_page_scan(result.file_path, dpi, last_request_.mode, rescan_target);
  }
  if (beep_check_->isChecked() && !quiet_) {
    QApplication::beep();
  }
}

void BookScanDialog::apply_cover_scan(const QString& file, double dpi, bool keep_settings, bool back) {
  // A Tilt typed while the scan ran goes to what was shown then, before the new cover is.
  apply_typed_tilt();
  std::optional<BookCover>& target = back ? project_.back_cover : project_.cover;
  // A new cover scan is written beside the old one first, so a failure keeps the old one.
  const bool replace = target.has_value();
  const QString base = back ? QStringLiteral("back-cover") : QStringLiteral("cover");
  QString relative = store_scan_file(file, replace ? base + QStringLiteral("-new") : base);
  if (relative.isEmpty()) {
    show_scan_error(tr("The cover scan could not be saved in the project folder."));
    return;
  }
  if (replace) {
    const QString old_file = target->file;
    const QDir folder(project_.folder);
    QFile::remove(folder.filePath(old_file));
    if (QFile::rename(folder.filePath(relative), folder.filePath(old_file))) {
      relative = old_file;
    }
    forget_scan(old_file);
  }
  forget_scan(relative);
  BookCover cover;
  cover.file = relative;
  cover.dpi = dpi;
  const QImage full = read_scan_image(QDir(project_.folder).filePath(relative));
  remember_scan_copies(relative, dpi, full);
  const PixelBuffer upright = upright_pixels(full, project_.up_turns);
  BookDetectOptions options;
  options.source_ppi = dpi;
  const auto outline = detect_book_outline(upright, options);
  cover.layout = default_cover_layout(
      outline.value_or(OrientedBox{upright.width() / 2.0, upright.height() / 2.0, static_cast<double>(upright.width()),
                                   static_cast<double>(upright.height()), 0.0}));
  target = cover;
  if (back) {
    // The back cover joins a book whose settings are chosen; the editor shows it.
    back_cover_shown_ = true;
    thumbnails_.clear();
    save_project_quietly();
    if (step_ == Step::Scanning) {
      edit_cover_ = true;
      clear_picked_scans();
      status_label_->setText(replace ? tr("The back cover was scanned again.") : tr("The back cover was scanned."));
      refresh_scanning_page();
    } else {
      status_label_->clear();
      refresh_cover_page();
    }
    return;
  }
  back_cover_shown_ = false;
  if (keep_settings) {
    // Rescanned while scanning pages: the book's settings stay, its sizing follows the new outline.
    update_book_area();
    thumbnails_.clear();
    save_project_quietly();
    edit_cover_ = true;
    clear_picked_scans();
    status_label_->setText(tr("The cover was scanned again."));
    refresh_scanning_page();
    return;
  }
  project_.include_covers = app_settings().value(QStringLiteral("bookScan/includeCovers"), true).toBool();
  // Two pages per scan unless the user picks otherwise: a book that fills the glass may
  // still fit, so a wide outline only brings up the notice that offers one page per scan.
  project_.mode = BookScanMode::TwoPages;
  save_project_quietly();
  status_label_->clear();
  go_to(Step::Cover);
}

bool BookScanDialog::book_area_offered(BookScanMode mode) const {
  return capabilities_.scan_area && mode == BookScanMode::TwoPages && !separate_covers() &&
         project_.book_area_inches.has_value() && !project_.book_area_inches->isEmpty();
}

std::optional<QRectF> BookScanDialog::scan_area_for_pages(BookScanMode mode, bool book_area) const {
  if (!book_area || !book_area_offered(mode)) {
    return std::nullopt;
  }
  return project_.book_area_inches;
}

void BookScanDialog::fill_resolution_combo() {
  fill_resolution_items(resolution_combo_, project_.capture_dpi);
}

void BookScanDialog::fill_resolution_items(QComboBox* combo, int dpi) {
  const bool was_refreshing = refreshing_;
  refreshing_ = true;
  std::vector<int> resolutions = capabilities_.resolutions;
  if (resolutions.empty()) {
    resolutions = {150, 200, 300, 400, 600};
  }
  bool same = combo->count() == static_cast<int>(resolutions.size());
  for (int i = 0; same && i < combo->count(); ++i) {
    same = combo->itemData(i).toInt() == resolutions[static_cast<std::size_t>(i)];
  }
  if (!same) {
    combo->clear();
    for (const int offered : resolutions) {
      combo->addItem(tr("%1 dpi").arg(offered), offered);
    }
  }
  int index = combo->findData(dpi);
  if (index < 0) {
    index = combo->findData(nearest_offered_dpi(dpi));
  }
  if (index < 0) {
    index = combo->findData(300);
  }
  combo->setCurrentIndex(std::max(0, index));
  combo->setEnabled(capabilities_.direct_control && device_listed_);
  refreshing_ = was_refreshing;
}

int BookScanDialog::nearest_offered_dpi(int dpi) const {
  const auto& offered = capabilities_.resolutions;
  if (offered.empty() || std::find(offered.begin(), offered.end(), dpi) != offered.end()) {
    return dpi;
  }
  int nearest = offered.front();
  for (const int candidate : offered) {
    if (std::abs(candidate - dpi) < std::abs(nearest - dpi)) {
      nearest = candidate;
    }
  }
  return nearest;
}

void BookScanDialog::refresh_capture_controls() {
  if (scan_resolution_combo_ == nullptr) {
    return;
  }
  const bool was_refreshing = refreshing_;
  refreshing_ = true;
  const bool earlier = editing_picked_scan();
  const int dpi = earlier ? rescan_dpi_ : project_.capture_dpi;
  const ScanColorMode mode = earlier ? rescan_mode_ : project_.capture_mode;
  fill_resolution_items(scan_resolution_combo_, dpi);
  scan_color_combo_->setCurrentIndex(mode == ScanColorMode::Grayscale ? 1 : 0);
  const bool controllable = capabilities_.direct_control && device_listed_;
  scan_resolution_combo_->setEnabled(controllable);
  scan_color_combo_->setEnabled(controllable);
  scan_form_->setRowVisible(scan_resolution_combo_, !edit_cover_);
  scan_form_->setRowVisible(scan_color_combo_, !edit_cover_);
  // Scan area: the next scans', or what Rescan This Scan uses for the highlighted scan.
  // Only where a book area exists for scans of that many pages; a single page is always
  // scanned as the whole glass.
  const BookScanMode area_mode =
      earlier ? project_.scans[static_cast<std::size_t>(selected_scan())].page_mode : project_.mode;
  scan_area_combo_->setCurrentIndex((earlier ? rescan_book_area_ : project_.scan_book_area) ? 0 : 1);
  scan_area_combo_->setEnabled(!scan_in_progress());
  scan_form_->setRowVisible(scan_area_combo_, !edit_cover_ && book_area_offered(area_mode));
  QString note;
  if (!edit_cover_ && !capabilities_.direct_control && session_open_) {
    note = tr("The scan dialog sets the resolution and mode for each scan.");
  } else if (earlier) {
    const auto& scan = project_.scans[static_cast<std::size_t>(selected_scan())];
    const int scanned_dpi = static_cast<int>(std::lround(scan.dpi));
    note = scan.capture_mode == ScanColorMode::Grayscale ? tr("Scanned at %1 dpi in grayscale.").arg(scanned_dpi)
                                                         : tr("Scanned at %1 dpi in color.").arg(scanned_dpi);
    if (scanned_dpi != rescan_dpi_ || scan.capture_mode != rescan_mode_) {
      note += QLatin1Char(' ') + tr("Rescan This Scan scans it again with the settings above.");
    }
  }
  capture_note_->setText(note);
  capture_note_->setVisible(!note.isEmpty());
  // What the three set right now: the next scans, or with a scan highlighted what Rescan
  // This Scan uses for the scan shown. Through the system scan dialog they set nothing.
  const QString rescan_only =
      tr("The scan changes only when it is scanned again, and the next scans keep their setting.");
  const int shown_number = selected_scan() + 1;
  const auto rescan_tip = [&rescan_only](const QString& what) { return what + QLatin1Char(' ') + rescan_only; };
  const QString dialog_sets = tr("The scan dialog sets the resolution and mode for each scan.");
  const bool dialog_decides = !capabilities_.direct_control && session_open_;
  scan_resolution_combo_->setToolTip(
      dialog_decides ? dialog_sets
      : earlier      ? rescan_tip(tr("The resolution Rescan This Scan uses for scan %1.").arg(shown_number))
                     : tr("The resolution of the next scans. Earlier scans keep their own."));
  scan_color_combo_->setToolTip(
      dialog_decides ? dialog_sets
      : earlier      ? rescan_tip(tr("Color or grayscale for Rescan This Scan on scan %1.").arg(shown_number))
                     : tr("Scan the next pages in color or grayscale. Earlier scans keep their own."));
  scan_area_combo_->setToolTip(
      earlier ? rescan_tip(tr("How much of the glass Rescan This Scan takes for scan %1.").arg(shown_number))
              : tr("How much of the glass the next scans take. Choose Whole glass for pages that reach past the "
                   "book area. Earlier scans keep their own."));
  refreshing_ = was_refreshing;
}

void BookScanDialog::capture_controls_changed() {
  const int dpi = scan_resolution_combo_->currentData().toInt() > 0 ? scan_resolution_combo_->currentData().toInt() : 300;
  const ScanColorMode mode = scan_color_combo_->currentIndex() == 1 ? ScanColorMode::Grayscale : ScanColorMode::Color;
  // The area only where its row is shown: hidden, the combo holds no choice of the user's.
  const bool area_shown = scan_form_->isRowVisible(scan_area_combo_);
  const bool book_area = scan_area_combo_->currentIndex() == 0;
  if (editing_picked_scan()) {
    rescan_dpi_ = dpi;
    rescan_mode_ = mode;
    if (area_shown) {
      rescan_book_area_ = book_area;
    }
  } else {
    project_.capture_dpi = dpi;
    project_.capture_mode = mode;
    if (area_shown) {
      project_.scan_book_area = book_area;
    }
    if (mode == ScanColorMode::Grayscale) {
      grayscale_hint_->setVisible(false);
      grayscale_switch_->setVisible(false);
    }
    save_project_quietly();
  }
  refresh_capture_controls();
}

void BookScanDialog::refresh_cover_page() {
  refreshing_ = true;
  up_combo_->setCurrentIndex((4 - project_.up_turns) % 4);
  direction_combo_->setCurrentIndex(project_.direction == BookReadingDirection::RightToLeft ? 1 : 0);
  fill_resolution_combo();
  color_combo_->setCurrentIndex(project_.capture_mode == ScanColorMode::Grayscale ? 1 : 0);
  color_combo_->setEnabled(capabilities_.direct_control && device_listed_);
  // One cover's scan does not show where the open book lies: pages scan the whole glass,
  // which the box shows without changing the book area choice.
  area_combo_->setCurrentIndex(project_.scan_book_area && !separate_covers() ? 0 : 1);
  area_combo_->setEnabled(capabilities_.scan_area && project_.cover.has_value() && !separate_covers());
  mode_combo_->setCurrentIndex(project_.mode == BookScanMode::OnePage ? 1 : 0);
  covers_check_->setChecked(project_.include_covers && project_.cover.has_value());
  covers_check_->setEnabled(project_.cover.has_value());
  update_cover_style_controls();
  if (const BookCover* cover = shown_cover(); cover != nullptr) {
    const UprightView& view = upright_preview(cover->file, cover->dpi, project_.up_turns);
    cover_preview_->set_image(view.image, view.full_size, QDir(project_.folder).filePath(cover->file),
                              project_.up_turns);
    cover_preview_->set_box(cover->layout.outline);
    cover_preview_->set_lines(cover->layout.spine_left, cover->layout.spine_right);
    cover_tilt_spin_->setValue(cover->layout.outline.angle_degrees);
    cover_tilt_spin_->setEnabled(true);
  } else {
    // Without a cover scan, Top of the book stays available: it is how the pages will lie.
    cover_preview_->clear_image();
    cover_tilt_spin_->setEnabled(false);
  }
  refresh_cover_margin();
  if (!capabilities_.direct_control) {
    mode_notice_->setText(tr("The scan dialog sets the resolution and mode for each scan."));
  }
  refreshing_ = false;
  update_cover_labels();
  if (project_.cover) {
    cover_settings_changed();  // the book area and the notice for the measured book
  }
  update_page_size_label();
}

void BookScanDialog::cover_settings_changed() {
  project_.capture_dpi = resolution_combo_->currentData().toInt() > 0 ? resolution_combo_->currentData().toInt() : 300;
  project_.capture_mode = color_combo_->currentIndex() == 1 ? ScanColorMode::Grayscale : ScanColorMode::Color;
  if (!separate_covers()) {
    project_.scan_book_area = area_combo_->currentIndex() == 0;
  }
  // The next scans' pages per scan. A scan already made keeps its own (BookScanEntry::page_mode).
  project_.mode = mode_combo_->currentIndex() == 1 ? BookScanMode::OnePage : BookScanMode::TwoPages;
  project_.include_covers = covers_check_->isChecked() && project_.cover.has_value();
  if (project_.cover) {
    update_book_area();
    const double dpi = project_.cover->dpi;
    // One cover alone: the open book is about two covers wide.
    const double width_in = project_.cover->layout.outline.width / dpi * (separate_covers() ? 2.0 : 1.0);
    const double height_in = project_.cover->layout.outline.height / dpi;
    const bool fits = book_spread_fits_bed(width_in, height_in, capabilities_.bed_width_inches,
                                           capabilities_.bed_height_inches, kBedFitMarginInches);
    // The cover scan cannot show more than the glass, so a book that reaches its edges
    // may or may not fit open: say so and leave the choice to the user.
    if (!fits && project_.mode == BookScanMode::TwoPages) {
      mode_notice_->setText(tr("The open book reaches the edges of the glass. If both pages do not fit on the "
                               "glass, choose One page per scan."));
    } else if (capabilities_.direct_control) {
      mode_notice_->clear();
    }
  }
  QSettings settings = app_settings();
  settings.setValue(QStringLiteral("bookScan/dpi"), project_.capture_dpi);
  settings.setValue(QStringLiteral("bookScan/colorMode"),
                    project_.capture_mode == ScanColorMode::Grayscale ? QStringLiteral("gray") : QStringLiteral("color"));
  if (!separate_covers()) {
    settings.setValue(QStringLiteral("bookScan/scanArea"),
                      project_.scan_book_area ? QStringLiteral("book") : QStringLiteral("glass"));
  }
  settings.setValue(QStringLiteral("bookScan/readingDirection"),
                    project_.direction == BookReadingDirection::RightToLeft ? QStringLiteral("rtl") : QStringLiteral("ltr"));
  // Without a cover the box is unchecked and disabled: that is no choice for the next book.
  if (project_.cover) {
    settings.setValue(QStringLiteral("bookScan/includeCovers"), covers_check_->isChecked());
  }
  save_project_quietly();
  update_page_size_label();
}

void BookScanDialog::update_book_area() {
  if (!project_.cover) {
    return;
  }
  if (separate_covers()) {
    // A closed book's outline says nothing about where the open book will lie.
    project_.book_area_inches.reset();
    return;
  }
  // The book area in scanner coordinates: the outline's bounds in the unturned scan,
  // grown by a margin, in inches.
  const QSize raw = QImageReader(QDir(project_.folder).filePath(project_.cover->file)).size();
  const Rect upright_bounds = oriented_box_bounds(project_.cover->layout.outline);
  const Rect raw_bounds = unturned_rect(upright_bounds, project_.up_turns, raw.width(), raw.height());
  const double dpi = project_.cover->dpi;
  const QRectF area(raw_bounds.x / dpi - kBookAreaMarginInches, raw_bounds.y / dpi - kBookAreaMarginInches,
                    raw_bounds.width / dpi + 2.0 * kBookAreaMarginInches,
                    raw_bounds.height / dpi + 2.0 * kBookAreaMarginInches);
  const QRectF bed(0.0, 0.0, capabilities_.bed_width_inches > 0.0 ? capabilities_.bed_width_inches : raw.width() / dpi,
                   capabilities_.bed_height_inches > 0.0 ? capabilities_.bed_height_inches : raw.height() / dpi);
  project_.book_area_inches = area.intersected(bed);
}

void BookScanDialog::set_up_turns(int turns) {
  // A Tilt still being typed is an edit made before the turn: half a turn keeps it with the
  // boxes, a quarter turn finds every box again.
  apply_typed_tilt();
  turns = ((turns % 4) + 4) % 4;
  // A book without a cover scan still needs its top set: it turns the page scans alone.
  if (turns == project_.up_turns) {
    return;
  }
  const bool half = (turns - project_.up_turns + 4) % 4 == 2;
  project_.up_turns = turns;
  // The user's choice starts the next book too (a continued book keeps its own).
  app_settings().setValue(QStringLiteral("bookScan/upTurns"), turns);
  const QDir folder(project_.folder);
  const auto upright_size = [&folder](const QString& file, int quarter_turns) {
    const QSize raw = QImageReader(folder.filePath(file)).size();
    return quarter_turns % 2 != 0 ? raw.transposed() : raw;
  };
  QApplication::setOverrideCursor(Qt::WaitCursor);
  // Half a turn: the same outline, spine and pages, turned, so edits survive. A quarter
  // turn changes which way the spine runs: detect again on the turned scans. A book
  // without a cover scan turns only its page scans.
  const auto turn_cover = [&](std::optional<BookCover>& cover, bool spine_lines) {
    if (!cover) {
      return;
    }
    if (half) {
      const QSize size = upright_size(cover->file, turns);
      if (spine_lines) {
        cover->layout = half_turned_cover(cover->layout, size.width(), size.height());
      } else {
        cover->layout.outline = half_turned_spread({cover->layout.outline, 0.5}, size.width(), size.height()).spread;
      }
      return;
    }
    const PixelBuffer upright = load_upright_scan(project_, cover->file, turns);
    const auto outline = detect_book_outline(upright, {});
    cover->layout = default_cover_layout(
        outline.value_or(OrientedBox{upright.width() / 2.0, upright.height() / 2.0, static_cast<double>(upright.width()),
                                     static_cast<double>(upright.height()), 0.0}));
    cover->user_edited = false;
  };
  turn_cover(project_.cover, !separate_covers());
  turn_cover(project_.back_cover, false);
  for (auto& scan : project_.scans) {
    if (half) {
      const QSize size = upright_size(scan.file, turns + scan.extra_turns);
      scan.layout = half_turned_spread(scan.layout, size.width(), size.height());
      // A spread's left page is now on the right; a one-page scan has no sides.
      if (scan.page_mode == BookScanMode::TwoPages) {
        scan.use = scan.use == BookPageUse::LeftOnly    ? BookPageUse::RightOnly
                   : scan.use == BookPageUse::RightOnly ? BookPageUse::LeftOnly
                                                        : scan.use;
      }
    } else {
      // Each scan in its own number of pages.
      const PixelBuffer upright = load_upright_scan(project_, scan.file, turns + scan.extra_turns);
      scan.layout = detect_scan_layout(scan.page_mode, upright, scan.dpi, std::nullopt);
      scan.user_edited = false;
    }
  }
  if (half && project_.custom_order) {
    for (auto& page : *project_.custom_order) {
      // Only a spread's pages swap sides; a one-page scan's entry stays as it is.
      if (page.kind == BookPageRef::Kind::Scan && page.scan >= 0 &&
          page.scan < static_cast<int>(project_.scans.size()) &&
          project_.scans[static_cast<std::size_t>(page.scan)].page_mode == BookScanMode::TwoPages) {
        page.side = page.side == BookPageSide::Left ? BookPageSide::Right : BookPageSide::Left;
      }
    }
  }
  QApplication::restoreOverrideCursor();
  update_book_area();
  thumbnails_.clear();
  preview_key_.clear();
  save_project_quietly();
}

void BookScanDialog::update_cover_labels() {
  const bool rtl = project_.direction == BookReadingDirection::RightToLeft;
  // Seen from outside, a left-to-right book has its front cover on the right.
  cover_preview_->set_region_labels(rtl ? tr("Front cover") : tr("Back cover"), rtl ? tr("Back cover") : tr("Front cover"));
}

void BookScanDialog::update_page_size_label() {
  if (page_size_label_ == nullptr) {
    return;
  }
  if (const auto size = book_cover_page_size(project_)) {
    page_size_label_->setText(tr("about %1").arg(size_text(*size)));
  } else {
    page_size_label_->setText(tr("measured from the pages"));
  }
}

void BookScanDialog::update_cover_style_controls() {
  const bool separate = separate_covers();
  const bool front = project_.cover.has_value();
  const bool back = project_.back_cover.has_value();
  if (!back) {
    back_cover_shown_ = false;
  }
  cover_preview_->set_kind(separate ? BookScanPreview::Kind::Page : BookScanPreview::Kind::Cover);
  cover_form_->setRowVisible(cover_side_combo_, separate && front);
  cover_side_combo_->setCurrentIndex(back_cover_shown_ ? 1 : 0);
  if (auto* model = qobject_cast<QStandardItemModel*>(cover_side_combo_->model())) {
    model->item(1)->setEnabled(back);
  }
  // After the front cover, the back cover is the next thing to do.
  back_cover_button_->setVisible(separate && front && !back);
  if (!separate) {
    cover_hint_->setText(tr("Check the outline of the book and drag the two spine lines onto the spine's edges."));
  } else if (front && !back) {
    cover_hint_->setText(tr("Check the outline of the front cover. Then turn the book over, lay the back cover face "
                            "down on the glass and press Scan Back Cover."));
  } else {
    cover_hint_->setText(tr("Check the outline of each cover: drag its edges or the whole box. Show picks the cover."));
  }
}

void BookScanDialog::start_page_scanning() {
  apply_typed_tilt();
  if (!ensure_project_folder()) {
    return;
  }
  if (project_.cover) {
    cover_settings_changed();
  }
  edit_cover_ = false;
  clear_picked_scans();
  save_project_quietly();
  go_to(Step::Scanning);
}

void BookScanDialog::start_page_scan() {
  if (scan_in_progress() || !ensure_project_folder() || !ensure_session_open()) {
    return;
  }
  ScanRequest request;
  request.dpi = project_.capture_dpi;
  request.mode = project_.capture_mode;
  request.area_inches = scan_area_for_pages(project_.mode, project_.scan_book_area);
  request.output_base_path =
      QDir(project_.folder).filePath(scans_dir_name() + QStringLiteral("/incoming-%1").arg(project_.scans.size() + 1));
  pending_ = PendingScan::Page;
  scan_button_->setEnabled(false);
  rescan_button_->setEnabled(false);
  delete_scan_button_->setEnabled(false);
  finished_button_->setEnabled(false);
  cancel_scan_button_->setVisible(capabilities_.direct_control);
  status_label_->setText(tr("Scanning..."));
  progress_bar_->setRange(0, 0);
  progress_bar_->setVisible(true);
  start_session_scan(request);
}

void BookScanDialog::rescan_last() {
  apply_typed_tilt();
  if (project_.scans.empty() || scan_in_progress()) {
    return;
  }
  edit_cover_ = false;
  clear_picked_scans();
  rescan_selected();
}

int BookScanDialog::selected_scan() const {
  if (edit_cover_ || project_.scans.empty()) {
    return -1;
  }
  const int last = static_cast<int>(project_.scans.size()) - 1;
  return edit_scan_ ? std::clamp(*edit_scan_, 0, last) : last;
}

bool BookScanDialog::editing_picked_scan() const {
  return !edit_cover_ && edit_scan_.has_value() && !project_.scans.empty();
}

void BookScanDialog::clear_picked_scans() {
  picked_scans_.clear();
  edit_scan_ = std::nullopt;
  strip_anchor_scan_ = -1;
}

void BookScanDialog::set_picked_scans(std::vector<int> scans, int shown) {
  const int count = static_cast<int>(project_.scans.size());
  std::erase_if(scans, [count](int scan) { return scan < 0 || scan >= count; });
  std::sort(scans.begin(), scans.end());
  scans.erase(std::unique(scans.begin(), scans.end()), scans.end());
  if (scans.empty()) {
    clear_picked_scans();
    return;
  }
  if (!std::binary_search(scans.begin(), scans.end(), shown)) {
    shown = scans.back();
  }
  if (edit_scan_ != std::optional<int>(shown)) {
    // Rescan This Scan starts from the scan's own settings.
    const auto& entry = project_.scans[static_cast<std::size_t>(shown)];
    rescan_dpi_ = nearest_offered_dpi(static_cast<int>(std::lround(entry.dpi)));
    rescan_mode_ = entry.capture_mode;
    // Its own scan area; a scan that does not know it takes the next scans'.
    rescan_book_area_ = entry.area == BookScanArea::Book ||
                        (entry.area == BookScanArea::Unknown && project_.scan_book_area);
  }
  edit_cover_ = false;
  picked_scans_ = std::move(scans);
  edit_scan_ = shown;
}

void BookScanDialog::edit_page(const BookPageRef& page) {
  apply_typed_tilt();
  if (page.kind == BookPageRef::Kind::FrontCover || page.kind == BookPageRef::Kind::BackCover) {
    if (!project_.cover) {
      return;
    }
    edit_cover_ = true;
    back_cover_shown_ =
        separate_covers() && page.kind == BookPageRef::Kind::BackCover && project_.back_cover.has_value();
    clear_picked_scans();
  } else if (page.kind == BookPageRef::Kind::Scan && page.scan >= 0 &&
             page.scan < static_cast<int>(project_.scans.size())) {
    // This scan alone, the newest included: what is highlighted is what Pages changes.
    set_picked_scans({page.scan}, page.scan);
    strip_anchor_scan_ = page.scan;
  } else {
    return;
  }
  if (step_ == Step::Scanning) {
    refresh_scanning_page();
  } else if (step_ == Step::Review) {
    go_to(Step::Scanning);
  }
}

void BookScanDialog::edit_scans(std::vector<int> scans, int shown) {
  apply_typed_tilt();
  set_picked_scans(std::move(scans), shown);
  if (picked_scans_.empty()) {
    return;
  }
  edit_cover_ = false;
  strip_anchor_scan_ = *edit_scan_;
  if (step_ == Step::Scanning) {
    refresh_scanning_page();
  } else if (step_ == Step::Review) {
    go_to(Step::Scanning);
  }
}

void BookScanDialog::select_scan_for_editing(int index) {
  edit_page({BookPageRef::Kind::Scan, index, BookPageSide::Left, 0});
}

void BookScanDialog::select_cover_for_editing() {
  edit_page({BookPageRef::Kind::FrontCover, -1, BookPageSide::Left, 0});
}

void BookScanDialog::highlight_scans(const std::vector<int>& scans, int shown) {
  if (step_ != Step::Scanning) {
    return;
  }
  apply_typed_tilt();
  edit_cover_ = false;
  set_picked_scans(scans, shown);
  if (!picked_scans_.empty()) {
    strip_anchor_scan_ = *edit_scan_;
  }
  refresh_scanning_page();
}

void BookScanDialog::select_all_scans() {
  if (project_.scans.empty() || step_ != Step::Scanning) {
    return;
  }
  apply_typed_tilt();
  std::vector<int> all(project_.scans.size());
  for (std::size_t i = 0; i < all.size(); ++i) {
    all[i] = static_cast<int>(i);
  }
  // The scan the editor shows stays in it (the newest, coming from the cover).
  const int shown = selected_scan();
  set_picked_scans(std::move(all), shown);
  if (strip_anchor_scan_ < 0) {
    strip_anchor_scan_ = *edit_scan_;
  }
  refresh_scanning_page();
}

void BookScanDialog::strip_page_clicked(int row, Qt::KeyboardModifiers modifiers) {
  if (step_ != Step::Scanning || row < 0 || row >= strip_->count()) {
    return;
  }
  // The strip takes no focus, so a Tilt still being typed is finished here, for the scan or
  // cover shown until now. That may fill the strip again, with the same pages at the same rows.
  apply_typed_tilt();
  if (row >= strip_->count()) {
    return;
  }
  const auto page_at = [this](int at) { return page_from_variant(strip_->item(at)->data(Qt::UserRole)); };
  const BookPageRef page = page_at(row);
  const bool scan_page = page.kind == BookPageRef::Kind::Scan && page.scan >= 0 &&
                         page.scan < static_cast<int>(project_.scans.size());
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  if (shift && !edit_cover_ && strip_anchor_scan_ >= 0 && !picked_scans_.empty()) {
    // Every scan with a page between the anchor's pages and the page clicked, as the strip
    // shows them. Covers in between are not scans and stay out.
    int low = row;
    int high = row;
    for (int at = 0; at < strip_->count(); ++at) {
      const BookPageRef other = page_at(at);
      if (other.kind == BookPageRef::Kind::Scan && other.scan == strip_anchor_scan_) {
        low = std::min(low, at);
        high = std::max(high, at);
      }
    }
    std::vector<int> range;
    for (int at = low; at <= high; ++at) {
      const BookPageRef other = page_at(at);
      if (other.kind == BookPageRef::Kind::Scan) {
        range.push_back(other.scan);
      }
    }
    if (!range.empty()) {
      const int anchor = strip_anchor_scan_;
      set_picked_scans(std::move(range), scan_page ? page.scan : anchor);
      strip_anchor_scan_ = anchor;
      refresh_scanning_page();
      return;
    }
  }
  if (!scan_page) {
    // A cover is shown alone, whatever keys are held: it never joins the scans.
    edit_page(page);
    return;
  }
  if (ctrl && !edit_cover_ && !picked_scans_.empty()) {
    std::vector<int> scans = picked_scans_;
    const auto found = std::find(scans.begin(), scans.end(), page.scan);
    int shown = page.scan;
    if (found != scans.end()) {
      // Taken out again; the editor keeps the scan it shows while that one stays highlighted.
      scans.erase(found);
      shown = edit_scan_ && *edit_scan_ != page.scan ? *edit_scan_ : -1;
    } else {
      scans.push_back(page.scan);
    }
    if (scans.empty()) {
      back_to_next_pages();
      return;
    }
    set_picked_scans(std::move(scans), shown);
    strip_anchor_scan_ = page.scan;
    refresh_scanning_page();
    return;
  }
  edit_page(page);
}

void BookScanDialog::strip_empty_clicked(Qt::KeyboardModifiers modifiers) {
  // With Ctrl or Shift held the click was meant for a page and missed it: the scans
  // highlighted so far stay highlighted.
  if (step_ != Step::Scanning || modifiers.testFlag(Qt::ControlModifier) || modifiers.testFlag(Qt::ShiftModifier)) {
    return;
  }
  // Nothing highlighted and no cover shown: nothing to clear, so the strip is not
  // scrolled and the focus stays where it is.
  if (!edit_cover_ && picked_scans_.empty()) {
    return;
  }
  back_to_next_pages();
}

void BookScanDialog::back_to_next_pages() {
  apply_typed_tilt();
  edit_cover_ = false;
  clear_picked_scans();
  if (step_ == Step::Scanning) {
    refresh_scanning_page();
    scan_button_->setFocus();
  }
}

void BookScanDialog::rescan_selected() {
  // A Tilt still being typed is an edit of the scan that is scanned again: a rescan keeps
  // boxes the user set. (A cover's outline is found again.)
  apply_typed_tilt();
  if (scan_in_progress() || !ensure_session_open()) {
    return;
  }
  if (edit_cover_) {
    if (!project_.cover) {
      return;
    }
    const ScanRequest request = cover_scan_request();
    pending_ = PendingScan::RescanCover;
    scanning_back_cover_ = separate_covers() && back_cover_shown_ && project_.back_cover.has_value();
    scan_button_->setEnabled(false);
    rescan_button_->setEnabled(false);
    delete_scan_button_->setEnabled(false);
    finished_button_->setEnabled(false);
    cancel_scan_button_->setVisible(capabilities_.direct_control);
    status_label_->setText(scanning_back_cover_ ? tr("Scanning the back cover...") : tr("Scanning the cover..."));
    progress_bar_->setRange(0, 0);
    progress_bar_->setVisible(true);
    start_session_scan(request);
    return;
  }
  const int target = selected_scan();
  if (target < 0) {
    return;
  }
  rescan_target_ = target;
  ScanRequest request;
  // A highlighted scan is scanned again with its own settings (or those picked for it);
  // the newest, shown without a highlight, with the next scans' settings. Either way the
  // scan keeps its own number of pages: one page is always the whole glass, and a spread
  // takes the scan area chosen (its own until Scan area is changed for it).
  const bool earlier = editing_picked_scan();
  request.dpi = earlier ? rescan_dpi_ : project_.capture_dpi;
  request.mode = earlier ? rescan_mode_ : project_.capture_mode;
  request.area_inches = scan_area_for_pages(project_.scans[static_cast<std::size_t>(target)].page_mode,
                                            earlier ? rescan_book_area_ : project_.scan_book_area);
  request.output_base_path = QDir(project_.folder).filePath(scans_dir_name() + QStringLiteral("/incoming-rescan"));
  pending_ = PendingScan::Rescan;
  scan_button_->setEnabled(false);
  rescan_button_->setEnabled(false);
  delete_scan_button_->setEnabled(false);
  finished_button_->setEnabled(false);
  cancel_scan_button_->setVisible(capabilities_.direct_control);
  status_label_->setText(tr("Scanning again..."));
  progress_bar_->setRange(0, 0);
  progress_bar_->setVisible(true);
  start_session_scan(request);
}

void BookScanDialog::apply_page_scan(const QString& file, double dpi, ScanColorMode mode, int replace_index) {
  // A Tilt typed while the scan ran goes to the scan or cover shown until now: a new scan
  // is shown next, and a rescan keeps the boxes of a scan the user edited.
  apply_typed_tilt();
  const bool replace = replace_index >= 0 && replace_index < static_cast<int>(project_.scans.size());
  const QString old_file = replace ? project_.scans[static_cast<std::size_t>(replace_index)].file : QString();
  // A rescan keeps the number of pages its scan holds, whatever the next scans' setting
  // is now; a new scan takes that setting. The image never decides it.
  const BookScanMode page_mode =
      replace ? project_.scans[static_cast<std::size_t>(replace_index)].page_mode : project_.mode;
  // A new scan's name is numbered above every scan the book holds: after scans were
  // deleted, the count of scans plus one can be the name of a scan that is still there.
  QString base = replace ? QFileInfo(old_file).completeBaseName() : next_scan_base_name(project_, page_mode);
  if (!replace) {
    // A file of that name the book does not hold (a deleted scan's file that could not be
    // removed then) is removed now, or the scan takes the next number: it must not fail
    // because of a file the book has nothing to do with.
    const QDir scans_folder(QDir(project_.folder).filePath(scans_dir_name()));
    for (int tries = 0; tries < 64; ++tries) {
      const QString leftover = scans_folder.filePath(base + QStringLiteral(".png"));
      if (!QFile::exists(leftover) || QFile::remove(leftover)) {
        break;
      }
      base = next_scan_base_name(project_, page_mode, base.section(QLatin1Char('-'), 1, 1).toInt());
    }
  }
  // A rescan writes beside the old scan first, so a failure keeps the old one.
  const QString relative = store_scan_file(file, replace ? base + QStringLiteral("-new") : base);
  if (relative.isEmpty()) {
    show_scan_error(tr("The scan could not be saved in the project folder."));
    return;
  }
  // The page size before this scan, to say so when the scan makes the book's pages larger.
  // A flag and a plain value rather than an optional: GCC 12 reports the optional's value as
  // maybe uninitialized at the read below (-Wmaybe-uninitialized).
  const bool compare_size =
      !replace && !project_.scans.empty() && project_.size_policy == BookPageSizePolicy::Median;
  const BookPageSize size_before = compare_size ? resolved_page_size(project_) : BookPageSize{};
  BookScanEntry entry;
  entry.file = relative;
  entry.dpi = dpi;
  entry.page_mode = page_mode;
  // A rescan keeps the quarter turn the user gave its scan: the page lies along the other
  // side of the glass, and it still does. A plain 180 degree turn starts over, as it always did.
  if (replace && project_.scans[static_cast<std::size_t>(replace_index)].extra_turns % 2 != 0) {
    entry.extra_turns = project_.scans[static_cast<std::size_t>(replace_index)].extra_turns;
  }
  // What the scanner was asked for. The system scan dialog sets the area itself: not known.
  if (capabilities_.direct_control) {
    entry.area = last_request_.area_inches ? BookScanArea::Book : BookScanArea::Glass;
    entry.area_inches = last_request_.area_inches.value_or(QRectF());
  }
  // Read once: detection, the thumbnail and the box editor's view all come from it.
  const QImage full = read_scan_image(QDir(project_.folder).filePath(relative));
  // The system scan dialog picks the mode itself; a gray file says which it was.
  entry.capture_mode = capabilities_.direct_control ? mode
                       : full.isGrayscale()         ? ScanColorMode::Grayscale
                                                    : ScanColorMode::Color;
  const PixelBuffer upright = upright_pixels(full, project_.up_turns + entry.extra_turns);
  const QSize upright_size(upright.width(), upright.height());
  // The scan before this one that holds the same number of pages and lies the same way at
  // the same place on the glass (rescaled for another resolution): its box is what a
  // distrusted detection falls back on, and what a new scan takes over with detection off.
  // A spread's box never serves a one-page scan, nor the reverse, and a scan of another
  // scan area, another size or with a quarter turn this one does not have is passed over:
  // its boxes would not lie on this scan's pages.
  const std::optional<SpreadLayout> earlier = earlier_scan_layout(
      replace ? replace_index : static_cast<int>(project_.scans.size()), entry, upright_size);
  // Boxes taken over instead of detected: a rescan keeps boxes the user set by hand, and
  // with "Detect the pages on each scan" off a rescan keeps its own boxes and a new scan
  // takes those of the scan before it. The first scan of its kind is still detected.
  std::optional<SpreadLayout> taken;
  bool taken_edit = false;
  if (replace) {
    const auto& target = project_.scans[static_cast<std::size_t>(replace_index)];
    if (target.user_edited || !project_.detect_each_scan) {
      taken = carried_scan_layout(target, entry, upright_size);
      // A rescan's boxes are still the user's.
      taken_edit = taken.has_value() && target.user_edited;
    }
  } else if (!project_.detect_each_scan) {
    // A new scan's boxes are not its own edit.
    taken = earlier;
  }
  if (taken) {
    entry.layout = *taken;
    entry.user_edited = taken_edit;
  } else {
    entry.layout = detect_scan_layout(page_mode, upright, dpi,
                                      earlier ? std::optional<OrientedBox>(earlier->spread) : std::nullopt,
                                      known_spread_sizes(replace ? replace_index : -1, dpi));
  }
  if (replace) {
    auto& target = project_.scans[static_cast<std::size_t>(replace_index)];
    // The rescanned spread keeps its place, its Use choice and any custom page order.
    entry.use = target.use;
    // Move the new scan onto the old name so the folder stays numbered.
    const QDir folder(project_.folder);
    QFile::remove(folder.filePath(old_file));
    if (QFile::rename(folder.filePath(relative), folder.filePath(old_file))) {
      entry.file = old_file;
    }
    forget_scan(old_file);
    forget_scan(entry.file);
    remember_scan_copies(entry.file, dpi, full);
    target = entry;
    // What was highlighted stays highlighted: Rescan Last leaves the newest scan without
    // one, Rescan This Scan leaves its scans highlighted.
    edit_cover_ = false;
  } else {
    edit_cover_ = false;
    clear_picked_scans();
    remember_scan_copies(entry.file, dpi, full);
    project_.scans.push_back(entry);
    if (project_.custom_order) {
      const int index = static_cast<int>(project_.scans.size()) - 1;
      if (page_mode == BookScanMode::OnePage) {
        project_.custom_order->push_back({BookPageRef::Kind::Scan, index, BookPageSide::Left, 0});
      } else {
        const bool rtl = project_.direction == BookReadingDirection::RightToLeft;
        project_.custom_order->push_back({BookPageRef::Kind::Scan, index, rtl ? BookPageSide::Right : BookPageSide::Left, 0});
        project_.custom_order->push_back({BookPageRef::Kind::Scan, index, rtl ? BookPageSide::Left : BookPageSide::Right, 0});
      }
    }
  }
  thumbnails_.clear();
  save_project_quietly();
  // After the first spread of a color capture, offer grayscale when the pages hold no color.
  if (!grayscale_hint_shown_ && project_.scans.size() == 1 && project_.capture_mode == ScanColorMode::Color) {
    grayscale_hint_shown_ = true;
    BookScanCache cache(project_);
    const BookPageSize size = resolved_page_size(project_);
    bool gray = true;
    for (const auto& page : generated_page_order(project_)) {
      if (page.kind == BookPageRef::Kind::Scan) {
        gray = gray && book_page_looks_grayscale(render_book_page(project_, page, size, 50, cache, false));
      }
    }
    grayscale_hint_->setVisible(gray);
    grayscale_switch_->setVisible(gray);
  }
  // A scan that made every page of the book larger says so: the strip changes with it.
  const BookPageSize size_now = resolved_page_size(project_);
  const bool grew = compare_size && (book_length_clearly_larger(size_now.width, size_before.width) ||
                                     book_length_clearly_larger(size_now.height, size_before.height));
  status_label_->setText(replace && taken ? tr("Scan %1 was scanned again. Its boxes were kept.")
                                                .arg(replace_index + 1)
                         : replace        ? tr("Scan %1 was scanned again.").arg(replace_index + 1)
                         : grew           ? tr("Scan %1 done. The book's pages are now %2 to fit it.")
                                                .arg(project_.scans.size())
                                                .arg(size_text(size_now))
                                          : tr("Scan %1 done.").arg(project_.scans.size()));
  refresh_scanning_page();
}

std::optional<SpreadLayout> BookScanDialog::earlier_scan_layout(int before, const BookScanEntry& to,
                                                                QSize upright_size) const {
  before = std::min(before, static_cast<int>(project_.scans.size()));
  for (int index = before - 1; index >= 0; --index) {
    const auto& scan = project_.scans[static_cast<std::size_t>(index)];
    if (scan.page_mode != to.page_mode) {
      continue;
    }
    if (auto layout = carried_scan_layout(scan, to, upright_size)) {
      return layout;
    }
  }
  return std::nullopt;
}

std::optional<SpreadLayout> BookScanDialog::carried_scan_layout(const BookScanEntry& from, const BookScanEntry& to,
                                                                QSize upright_size) const {
  if (from.dpi <= 0.0 || to.dpi <= 0.0) {
    return std::nullopt;
  }
  // Another part of the glass has another origin: the boxes would lie beside the pages. A
  // scan that does not know its area (an older book, the system scan dialog) is told
  // apart by its size alone, below.
  if (from.area != BookScanArea::Unknown && to.area != BookScanArea::Unknown) {
    if (from.area != to.area) {
      return std::nullopt;
    }
    // The same rectangle, to a fiftieth of an inch.
    const auto same_inch = [](double a, double b) { return std::abs(a - b) <= 0.02; };
    if (from.area == BookScanArea::Book &&
        !(same_inch(from.area_inches.x(), to.area_inches.x()) && same_inch(from.area_inches.y(), to.area_inches.y()) &&
          same_inch(from.area_inches.width(), to.area_inches.width()) &&
          same_inch(from.area_inches.height(), to.area_inches.height()))) {
      return std::nullopt;
    }
  }
  // How the other scan lies against this one. A quarter turn between them: its boxes
  // describe pages lying the other way. Half a turn: the same boxes, turned.
  const int between = (((to.extra_turns - from.extra_turns) % 4) + 4) % 4;
  if (between % 2 != 0) {
    return std::nullopt;
  }
  QSize from_size = QImageReader(QDir(project_.folder).filePath(from.file)).size();
  if (!from_size.isValid()) {
    return std::nullopt;
  }
  if ((project_.up_turns + from.extra_turns) % 2 != 0) {
    from_size.transpose();
  }
  SpreadLayout layout =
      between == 2 ? half_turned_spread(from.layout, from_size.width(), from_size.height()) : from.layout;
  const double ratio = to.dpi / from.dpi;
  // The same area of the glass gives the same size (a few pixels of rounding at another
  // resolution); another size is another scan area.
  const auto same = [ratio](int from_edge, int edge) {
    return std::abs(from_edge * ratio - edge) <= std::max(4.0, edge * 0.01);
  };
  if (!same(from_size.width(), upright_size.width()) || !same(from_size.height(), upright_size.height())) {
    return std::nullopt;
  }
  layout.spread.center_x *= ratio;
  layout.spread.center_y *= ratio;
  layout.spread.width *= ratio;
  layout.spread.height *= ratio;
  return layout;
}

std::vector<int> BookScanDialog::scans_to_change() const {
  if (edit_cover_ || project_.scans.empty()) {
    return {};
  }
  const int count = static_cast<int>(project_.scans.size());
  if (!picked_scans_.empty()) {
    std::vector<int> scans;
    for (const int index : picked_scans_) {
      if (index >= 0 && index < count) {
        scans.push_back(index);
      }
    }
    return scans;
  }
  return {count - 1};
}

void BookScanDialog::turn_scan(int index, int quarter_turns) {
  auto& scan = project_.scans[static_cast<std::size_t>(index)];
  // On top of the turn the scan has: two scans that lie differently each turn from their own.
  scan.extra_turns = (scan.extra_turns + quarter_turns) % 4;
  const int turns = project_.up_turns + scan.extra_turns;
  if (quarter_turns == 2 && (scan.user_edited || !project_.detect_each_scan)) {
    // Half a turn of boxes the user set, or of a book whose scans are not detected: the
    // same boxes, turned.
    QSize size = QImageReader(QDir(project_.folder).filePath(scan.file)).size();
    if (turns % 2 != 0) {
      size.transpose();
    }
    scan.layout = half_turned_spread(scan.layout, size.width(), size.height());
  } else {
    // A quarter turn changes which way the page runs, so its old boxes say nothing about
    // it: its pages are found again whatever "Detect the pages on each scan" says, in the
    // scan's own page count, with no other scan's box to fall back on (they lie the other way).
    const PixelBuffer upright = load_upright_scan(project_, scan.file, turns);
    scan.layout = detect_scan_layout(scan.page_mode, upright, scan.dpi, std::nullopt);
    scan.user_edited = false;
  }
}

void BookScanDialog::turn_selected_scan(int quarter_turns) {
  quarter_turns = ((quarter_turns % 4) + 4) % 4;
  // Every highlighted scan, or with none highlighted the newest, which the editor shows.
  // Whole scans only, at the user's press: nothing here reads an image to choose a turn,
  // and both pages of a spread turn together.
  const std::vector<int> scans = scans_to_change();
  if (scans.empty() || quarter_turns == 0 || scan_in_progress()) {
    return;
  }
  // A Tilt still being typed is an edit of the scan shown, made before the turn: half a
  // turn then turns its boxes with it.
  apply_typed_tilt();
  // One wait cursor, one save and one refresh for the whole action.
  QApplication::setOverrideCursor(Qt::WaitCursor);
  for (const int index : scans) {
    turn_scan(index, quarter_turns);
  }
  QApplication::restoreOverrideCursor();
  thumbnails_.clear();
  save_project_quietly();
  const int count = static_cast<int>(scans.size());
  if (count > 1) {
    // Several: the count is two or more, so the text needs no "(s)".
    status_label_->setText(tr("%n highlighted scans were turned, each from the way it lay. The other scans were "
                              "not changed.",
                              nullptr, count));
  } else if (quarter_turns != 2) {
    status_label_->setText(tr("Scan %1 was turned. The other scans were not changed.").arg(scans.front() + 1));
  }
  // The highlight, the scan shown and the keyboard focus stay as they are.
  refresh_scanning_page();
}

void BookScanDialog::set_scan_use(BookPageUse use) {
  if (edit_cover_) {
    return;
  }
  // Every scan the change reaches that holds two pages; a scan of one page has no sides.
  int reached = 0;
  bool changed = false;
  for (const int index : scans_to_change()) {
    auto& scan = project_.scans[static_cast<std::size_t>(index)];
    if (scan.page_mode != BookScanMode::TwoPages) {
      continue;
    }
    ++reached;
    if (scan.use != use) {
      scan.use = use;
      changed = true;
    }
  }
  if (reached == 0) {
    refresh_scanning_page();
    return;
  }
  if (changed) {
    save_project_quietly();
  }
  if (picked_scans_.size() > 1) {
    // How many of the highlighted scans hold two pages and took the choice.
    status_label_->setText(use == BookPageUse::LeftOnly
                               ? tr("Left page only is now set for %n of the highlighted scans.", nullptr, reached)
                           : use == BookPageUse::RightOnly
                               ? tr("Right page only is now set for %n of the highlighted scans.", nullptr, reached)
                               : tr("Both pages is now set for %n of the highlighted scans.", nullptr, reached));
  }
  refresh_scanning_page();
}

void BookScanDialog::set_detect_each_scan(bool detect) {
  if (detect == project_.detect_each_scan) {
    return;
  }
  project_.detect_each_scan = detect;
  save_project_quietly();
  if (step_ == Step::Scanning) {
    status_label_->setText(detect ? tr("The pages are detected on each scan.")
                                  : tr("New scans use the boxes of the scan before them."));
    refresh_scanning_page();
  }
}

namespace {

// True while a number box shows text the user typed and has not finished: anything but its
// own number written out. The line edit's "modified" flag does not say this: it is cleared
// again when the whole text is typed over and the box puts the unit back after the first key.
bool spin_holds_typed_text(const QDoubleSpinBox& spin) {
  const auto* edit = spin.findChild<QLineEdit*>();
  return edit != nullptr && edit->text() != spin.prefix() + spin.textFromValue(spin.value()) + spin.suffix();
}

}  // namespace

QDoubleSpinBox* BookScanDialog::make_binding_margin_spin(QWidget* parent, const QString& object_name, bool cover) {
  auto* spin = new QDoubleSpinBox(parent);
  spin->setObjectName(object_name);
  if (metric_units()) {
    spin->setRange(0.0, kBookBindingMarginMax * 25.4);
    spin->setDecimals(1);
    spin->setSingleStep(0.5);
    spin->setSuffix(tr(" mm"));
  } else {
    spin->setRange(0.0, kBookBindingMarginMax);
    spin->setDecimals(2);
    spin->setSingleStep(0.02);
    spin->setSuffix(tr(" in"));
  }
  // Typing applies when it is finished; the arrows apply at once.
  spin->setKeyboardTracking(false);
  spin->setToolTip(cover ? tr("Leaves out a strip this wide next to each spine line, on the front cover and on the "
                              "back cover, so the edge of the spine stays off the cover pages. The pages have "
                              "their own binding margin.")
                         : tr("Leaves out a strip this wide on each side of the divider on every scan that holds "
                              "two pages, so the dark area by the binding stays off the pages. A cover scanned in "
                              "one piece has its own margin, set while the cover is shown."));
  connect(spin, &QDoubleSpinBox::valueChanged, this, [this, cover](double value) {
    if (refreshing_) {
      return;
    }
    const double inches = value / (metric_units() ? 25.4 : 1.0);
    if (cover) {
      set_cover_binding_margin(inches);
    } else {
      set_binding_margin(inches);
    }
  });
  return spin;
}

void BookScanDialog::apply_typed_margin(QDoubleSpinBox* spin) {
  // Typing applies when it is finished (no keyboard tracking), and a click on the page strip
  // does not take the focus away. Text the user changed is read now, by its own box.
  if (spin != nullptr && spin_holds_typed_text(*spin)) {
    spin->interpretText();
  }
}

QDoubleSpinBox* BookScanDialog::make_tilt_spin(QWidget* parent, const QString& object_name) {
  auto* spin = new QDoubleSpinBox(parent);
  spin->setObjectName(object_name);
  // A quarter turn either way: a book or page laid sideways can be tilted upright.
  spin->setRange(-90.0, 90.0);
  spin->setDecimals(1);
  spin->setSuffix(tr(" deg"));
  // Typing applies when it is finished (Enter, leaving the box); the arrows apply at once.
  // Applied key by key, each key filled the box in again and the next keys were lost.
  spin->setKeyboardTracking(false);
  return spin;
}

BookScanDialog::TiltTarget BookScanDialog::tilt_target() const {
  if (edit_cover_) {
    return {true, separate_covers() && back_cover_shown_ && project_.back_cover.has_value(), -1};
  }
  return {false, false, selected_scan()};
}

void BookScanDialog::apply_typed_tilt() {
  // While the boxes are being filled their handlers do nothing: the text would be lost.
  if (refreshing_) {
    return;
  }
  // The box of the step shown; the other one holds no typed text (a hidden box finishes its own).
  QDoubleSpinBox* spin = step_ == Step::Cover ? cover_tilt_spin_ : step_ == Step::Scanning ? spread_tilt_spin_ : nullptr;
  if (spin == nullptr) {
    return;
  }
  // As Enter does: the box reads its text and, when the number changed, its handler sets it
  // on the scan or cover shown. A number begun ("-") or the same number changes nothing.
  if (spin_holds_typed_text(*spin)) {
    spin->interpretText();
  }
}

void BookScanDialog::set_cover_binding_margin(double inches) {
  inches = std::isfinite(inches) ? std::clamp(inches, 0.0, kBookBindingMarginMax) : 0.0;
  // Covers scanned one at a time have no spine lines, so no margin beside them.
  if (separate_covers() || std::abs(inches - project_.cover_binding_margin) < 1e-9) {
    return;
  }
  // This book's alone: the next book starts at 0, so no cover art is cut unasked.
  project_.cover_binding_margin = inches;
  // Both cover pages change with it, and the page size measured from the cover.
  thumbnails_.clear();
  save_project_quietly();
  if (step_ == Step::Cover) {
    refresh_cover_margin();
    update_page_size_label();
  } else if (step_ == Step::Scanning) {
    refresh_scanning_page();
  } else if (step_ == Step::Review) {
    refresh_review_page();
  }
}

void BookScanDialog::refresh_cover_margin() {
  const bool offered = project_.cover.has_value() && !separate_covers();
  cover_form_->setRowVisible(cover_margin_spin_, offered);
  {
    const QSignalBlocker blocker(cover_margin_spin_);
    cover_margin_spin_->setValue(project_.cover_binding_margin * (metric_units() ? 25.4 : 1.0));
  }
  cover_preview_->set_binding_margin(offered ? project_.cover_binding_margin * project_.cover->dpi : 0.0);
}

void BookScanDialog::set_binding_margin(double inches) {
  inches = std::isfinite(inches) ? std::clamp(inches, 0.0, kBookBindingMarginMax) : 0.0;
  if (std::abs(inches - project_.binding_margin) < 1e-9) {
    return;
  }
  project_.binding_margin = inches;
  app_settings().setValue(QStringLiteral("bookScan/bindingMargin"), inches);
  // Every spread's pages and the measured page size change with it.
  thumbnails_.clear();
  save_project_quietly();
  if (step_ == Step::Scanning) {
    refresh_scanning_page();
  } else if (step_ == Step::Review) {
    refresh_review_page();
  }
}

std::vector<BookBoxSize> BookScanDialog::known_spread_sizes(int except, double dpi) const {
  std::vector<BookBoxSize> sizes;
  if (dpi <= 0.0) {
    return sizes;
  }
  for (int index = 0; index < static_cast<int>(project_.scans.size()); ++index) {
    const auto& scan = project_.scans[static_cast<std::size_t>(index)];
    if (index != except && scan.page_mode == BookScanMode::TwoPages && scan.dpi > 0.0) {
      const double ratio = dpi / scan.dpi;
      sizes.push_back({scan.layout.spread.width * ratio, scan.layout.spread.height * ratio});
    }
  }
  // The open book's outside is about as large as its spreads.
  if (project_.cover && !separate_covers() && project_.cover->dpi > 0.0) {
    const double ratio = dpi / project_.cover->dpi;
    sizes.push_back({project_.cover->layout.outline.width * ratio, project_.cover->layout.outline.height * ratio});
  }
  return sizes;
}

SpreadLayout BookScanDialog::detect_scan_layout(BookScanMode mode, const PixelBuffer& upright, double dpi,
                                                const std::optional<OrientedBox>& fallback,
                                                const std::vector<BookBoxSize>& known_sizes) const {
  // The same options for every scan of the book; only the number of pages, which the user
  // chose for the scan, picks between the spread and the single page outline.
  BookDetectOptions options;
  options.source_ppi = dpi;
  if (mode != BookScanMode::OnePage) {
    return detect_spread(upright, options, fallback, {}, known_sizes);
  }
  SpreadLayout layout;
  layout.spread = detect_book_outline(upright, options)
                      .value_or(fallback.value_or(OrientedBox{upright.width() / 2.0, upright.height() / 2.0,
                                                              static_cast<double>(upright.width()),
                                                              static_cast<double>(upright.height()), 0.0}));
  return layout;
}

void BookScanDialog::set_scan_mode(BookScanMode mode) {
  // A Tilt still being typed is an edit made before the change, which finds the pages of
  // the highlighted scans again.
  apply_typed_tilt();
  // The cover is not a page scan: with it shown the choice is hidden and changes nothing.
  if (scan_in_progress() || edit_cover_) {
    refresh_scanning_page();
    return;
  }
  const bool one_page = mode == BookScanMode::OnePage;
  if (picked_scans_.empty()) {
    // Nothing highlighted: only the scans made from now on. No scan so far is touched.
    if (mode != project_.mode) {
      project_.mode = mode;
      save_project_quietly();
      status_label_->setText(one_page ? tr("The next scans hold one page each. Earlier scans were not changed.")
                                      : tr("The next scans hold two pages each. Earlier scans were not changed."));
    }
    refresh_scanning_page();
    return;
  }
  // The highlighted scans, and only those. One that already holds this many pages keeps
  // its boxes and edits. The next scans' setting stays what it is.
  std::vector<int> changing;
  for (const int index : picked_scans_) {
    if (project_.scans[static_cast<std::size_t>(index)].page_mode != mode) {
      changing.push_back(index);
    }
  }
  if (changing.empty()) {
    refresh_scanning_page();
    return;
  }
  QApplication::setOverrideCursor(Qt::WaitCursor);
  for (const int index : changing) {
    convert_scan_pages(index, mode);
  }
  QApplication::restoreOverrideCursor();
  thumbnails_.clear();
  save_project_quietly();
  const int count = static_cast<int>(changing.size());
  if (count == 1) {
    status_label_->setText(one_page ? tr("Scan %1 now holds one page.").arg(changing.front() + 1)
                                    : tr("Scan %1 now holds two pages.").arg(changing.front() + 1));
  } else {
    status_label_->setText(one_page ? tr("%n highlighted scan(s) now hold one page each.", nullptr, count)
                                    : tr("%n highlighted scan(s) now hold two pages each.", nullptr, count));
  }
  refresh_scanning_page();
}

void BookScanDialog::convert_scan_pages(int index, BookScanMode mode) {
  auto& scan = project_.scans[static_cast<std::size_t>(index)];
  // The scan holds the other number of pages now: find its pages again, whatever "Detect
  // the pages on each scan" says, since its old boxes do not describe the new pages. Its
  // Use choice and box edits belonged to the old pages, so they go.
  scan.page_mode = mode;
  const PixelBuffer upright = load_upright_scan(project_, scan.file, project_.up_turns + scan.extra_turns);
  scan.layout = detect_scan_layout(mode, upright, scan.dpi, std::nullopt);
  scan.use = BookPageUse::Both;
  scan.user_edited = false;
  // A custom page order keeps everything else where it is.
  if (project_.custom_order) {
    replace_scan_pages_in_order(*project_.custom_order, index, mode, project_.direction);
  }
}

PixelBuffer BookScanDialog::cut_page_from_copy(const BookPageRef& page, const BookPageSize& size, double dpi,
                                               bool view_copy) {
  const auto out_width = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(size.width * dpi)));
  const auto out_height = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(size.height * dpi)));
  PixelBuffer cut;
  if (page.kind == BookPageRef::Kind::Blank) {
    cut = PixelBuffer(out_width, out_height, PixelFormat::gray8());
    cut.clear(255);
    return cut;
  }
  const auto source = book_page_source(project_, page, size);
  if (!source) {
    return {};
  }
  const PixelBuffer* pixels = nullptr;
  double scale = 1.0;
  if (view_copy) {
    if (const ScanView* view = scan_view(source->file, source->dpi)) {
      pixels = &view->pixels;
      scale = view->scale;
    }
  } else if (const SmallScan* small = small_scan(source->file, source->dpi)) {
    pixels = &small->pixels;
    scale = small->scale;
  }
  if (pixels == nullptr || pixels->empty()) {
    return {};
  }
  const PixelBuffer upright = source->turns == 0 ? *pixels : rotated_quarter_turns(*pixels, source->turns);
  cut = extract_book_page_cut(upright, scaled_page_cut(source->cut, scale), out_width, out_height);
  if (!cut.empty() && page.turns % 4 != 0) {
    cut = rotated_quarter_turns(cut, page.turns);
  }
  return cut;
}

QImage BookScanDialog::thumbnail_for(const BookPageRef& page) {
  const BookPageSize size = resolved_page_size(project_);
  const QString key = thumbnail_key(page, size);
  const auto found = thumbnails_.constFind(key);
  if (found != thumbnails_.constEnd()) {
    return found.value();
  }
  const QImage image = book_image_from_pixels(cut_page_from_copy(page, size, kThumbnailDpi, false));
  thumbnails_.insert(key, image);
  return image;
}

void BookScanDialog::remember_scan_copies(const QString& file, double dpi, const QImage& full) {
  if (full.isNull() || dpi <= 0.0 || project_.folder.isEmpty()) {
    return;
  }
  const QDir folder(project_.folder);
  QDir().mkpath(folder.filePath(QStringLiteral("thumbs")));
  // The view copy first; the small copy is made from it, which is far cheaper than from
  // the full scan and just as sharp at its size.
  const int longest = std::max(full.width(), full.height());
  const double view_factor = longest > kViewLongestSide ? static_cast<double>(kViewLongestSide) / longest : 1.0;
  const QImage view = view_factor < 1.0
                          ? full.scaled(std::max(1, static_cast<int>(std::lround(full.width() * view_factor))),
                                        std::max(1, static_cast<int>(std::lround(full.height() * view_factor))),
                                        Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                          : full;
  QImageWriter view_writer(folder.filePath(view_copy_file(file)), "jpg");
  view_writer.setQuality(kViewJpegQuality);
  (void)view_writer.write(view);
  const double small_factor = std::min(1.0, kSmallScanDpi / dpi);
  const QImage small = view.scaled(std::max(1, static_cast<int>(std::lround(full.width() * small_factor))),
                                   std::max(1, static_cast<int>(std::lround(full.height() * small_factor))),
                                   Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  (void)QImageWriter(folder.filePath(QStringLiteral("thumbs/") + QFileInfo(file).fileName()), "png").write(small);

  SmallScan small_entry;
  small_entry.pixels = book_pixels_from_image(small);
  small_entry.scale = static_cast<double>(small.width()) / full.width();
  small_scans_.insert_or_assign(file, std::move(small_entry));
  ScanView view_entry;
  view_entry.pixels = book_pixels_from_image(view);
  view_entry.full_size = full.size();
  view_entry.scale = static_cast<double>(view.width()) / full.width();
  scan_views_.insert_or_assign(file, std::move(view_entry));
  std::erase(scan_view_order_, file);
  scan_view_order_.push_back(file);
  while (scan_view_order_.size() > kViewCacheCapacity) {
    scan_views_.erase(scan_view_order_.front());
    scan_view_order_.erase(scan_view_order_.begin());
  }
}

bool BookScanDialog::decode_scan_copies(const QString& file, double dpi) {
  const QImage full = read_scan_image(QDir(project_.folder).filePath(file));
  if (full.isNull()) {
    return false;
  }
  remember_scan_copies(file, dpi, full);
  return true;
}

const BookScanDialog::SmallScan* BookScanDialog::small_scan(const QString& file, double dpi) {
  const auto found = small_scans_.find(file);
  if (found != small_scans_.end()) {
    return &found->second;
  }
  const QDir folder(project_.folder);
  const QString full_path = folder.filePath(file);
  const QSize full_size = QImageReader(full_path).size();
  if (!full_size.isValid() || dpi <= 0.0) {
    return nullptr;
  }
  const QString thumb_path = folder.filePath(QStringLiteral("thumbs/") + QFileInfo(file).fileName());
  QImage small;
  if (QFileInfo(thumb_path).lastModified() >= QFileInfo(full_path).lastModified()) {
    small = QImageReader(thumb_path).read();
  }
  if (small.isNull()) {
    // Missing or older than its scan: make both copies (the view copy is needed next).
    if (!decode_scan_copies(file, dpi)) {
      return nullptr;
    }
    const auto made = small_scans_.find(file);
    return made != small_scans_.end() ? &made->second : nullptr;
  }
  SmallScan entry;
  entry.pixels = book_pixels_from_image(small);
  entry.scale = static_cast<double>(small.width()) / full_size.width();
  return &small_scans_.emplace(file, std::move(entry)).first->second;
}

const BookScanDialog::ScanView* BookScanDialog::scan_view(const QString& file, double dpi) {
  const auto found = scan_views_.find(file);
  if (found != scan_views_.end()) {
    std::erase(scan_view_order_, file);
    scan_view_order_.push_back(file);
    return &found->second;
  }
  const QDir folder(project_.folder);
  const QString full_path = folder.filePath(file);
  const QSize full_size = QImageReader(full_path).size();
  if (!full_size.isValid() || dpi <= 0.0) {
    return nullptr;
  }
  const QString view_path = folder.filePath(view_copy_file(file));
  QImage view;
  if (QFileInfo(view_path).lastModified() >= QFileInfo(full_path).lastModified()) {
    view = QImageReader(view_path).read();
  }
  if (view.isNull()) {
    if (!decode_scan_copies(file, dpi)) {
      return nullptr;
    }
    const auto made = scan_views_.find(file);
    return made != scan_views_.end() ? &made->second : nullptr;
  }
  ScanView entry;
  entry.pixels = book_pixels_from_image(view);
  entry.full_size = full_size;
  entry.scale = static_cast<double>(view.width()) / full_size.width();
  scan_view_order_.push_back(file);
  while (scan_view_order_.size() > kViewCacheCapacity) {
    scan_views_.erase(scan_view_order_.front());
    scan_view_order_.erase(scan_view_order_.begin());
  }
  return &scan_views_.insert_or_assign(file, std::move(entry)).first->second;
}

void BookScanDialog::forget_scan(const QString& file) {
  small_scans_.erase(file);
  scan_views_.erase(file);
  std::erase(scan_view_order_, file);
  const QDir folder(project_.folder);
  QFile::remove(folder.filePath(QStringLiteral("thumbs/") + QFileInfo(file).fileName()));
  QFile::remove(folder.filePath(view_copy_file(file)));
  thumbnails_.clear();
  preview_key_.clear();
}

const BookScanDialog::UprightView& BookScanDialog::upright_preview(const QString& file, double dpi, int turns) {
  const int normalized = ((turns % 4) + 4) % 4;
  const QString key = file + QLatin1Char('/') + QString::number(normalized);
  if (key != preview_key_) {
    preview_ = {};
    if (const ScanView* view = scan_view(file, dpi)) {
      preview_.image = book_image_from_pixels(normalized == 0 ? view->pixels : rotated_quarter_turns(view->pixels, normalized));
      preview_.full_size = normalized % 2 != 0 ? view->full_size.transposed() : view->full_size;
    }
    preview_key_ = key;
  }
  return preview_;
}

void BookScanDialog::refresh_scanning_page() {
  if (!refreshing_) {
    // A margin still being typed goes to the value its box sets (the pages' or the cover's)
    // before the boxes are filled again for what is shown now.
    apply_typed_margin(binding_margin_spin_);
    apply_typed_margin(scan_cover_margin_spin_);
    // A Tilt still being typed belongs to one scan or cover. Whatever changes what is shown
    // hands it over first (apply_typed_tilt at the start of that action), so here it is
    // finished only while that scan or cover is still the one shown. Otherwise the text is
    // dropped below with the box's new number: it never reaches another scan.
    if (typed_tilt_target_ == std::optional<TiltTarget>(tilt_target())) {
      apply_typed_tilt();
    }
    typed_tilt_target_.reset();
  }
  refreshing_ = true;
  // The next scans' pages per scan: the instruction and the next page numbers follow it,
  // while everything about a scan shown follows that scan's own.
  const bool one_page = project_.mode == BookScanMode::OnePage;
  const int scan_count = static_cast<int>(project_.scans.size());
  const int scanned_pages = [this] {
    int count = 0;
    for (const auto& scan : project_.scans) {
      count += pages_per_scan(scan);
    }
    return count;
  }();
  if (edit_cover_ && !project_.cover) {
    edit_cover_ = false;
  }
  if (!project_.back_cover) {
    back_cover_shown_ = false;
  }
  if (edit_cover_) {
    clear_picked_scans();
  } else if (!picked_scans_.empty()) {
    // Keeps the highlight to scans that exist, with a shown one among them.
    set_picked_scans(picked_scans_, edit_scan_.value_or(-1));
  }
  const bool separate = separate_covers();
  const int selected = selected_scan();
  const bool earlier = editing_picked_scan();
  const int picked_count = static_cast<int>(picked_scans_.size());
  const bool shown_one_page =
      selected >= 0 ? project_.scans[static_cast<std::size_t>(selected)].page_mode == BookScanMode::OnePage : one_page;
  if (edit_cover_ || earlier) {
    QString editing =
        !edit_cover_ ? tr("Editing scan %1 of %2: adjust its boxes and options, or press Rescan This Scan.")
                           .arg(selected + 1)
                           .arg(scan_count)
        : !separate        ? tr("Editing the cover: drag its outline and the two spine lines onto the spine's edges, or "
                                "press Rescan Cover.")
        : back_cover_shown_ ? tr("Editing the back cover: drag its outline, or press Rescan Cover.")
                            : tr("Editing the front cover: drag its outline, or press Rescan Cover.");
    if (!edit_cover_ && picked_count > 1) {
      // Several scans highlighted: say what reaches all of them and what stays with one.
      editing += QLatin1Char(' ') + tr("%n scans are highlighted: Pages, Use and the turns change all of them, "
                                       "and Delete deletes all of them. The boxes, Tilt and Rescan act on scan %1, "
                                       "the one shown.",
                                       nullptr, picked_count)
                                        .arg(selected + 1);
    }
    const QString next = one_page ? tr("Press Back to Next Pages to go on with page %1.").arg(scanned_pages + 1)
                                  : tr("Press Back to Next Pages to go on with pages %1 and %2.")
                                        .arg(scanned_pages + 1)
                                        .arg(scanned_pages + 2);
    instruction_text_ = editing + QStringLiteral("\n\n") + next;
  } else if (project_.scans.empty()) {
    instruction_text_ =
        one_page ? tr("One page per scan: lay the first page face down on the glass, then press Scan (or Space).")
                 : tr("Open the book at the first pages, lay it face down on the glass, then press Scan (or Space).");
  } else if (one_page) {
    instruction_text_ =
        tr("One page per scan: lay page %1 face down on the glass, then press Scan. Press Finished after the last page.")
            .arg(scanned_pages + 1);
  } else {
    instruction_text_ = tr("Turn to pages %1 and %2, lay the book face down, then press Scan. Press Finished "
                           "after the last pages.")
                            .arg(scanned_pages + 1)
                            .arg(scanned_pages + 2);
  }
  // The plain instruction names the Scan button; while editing a highlighted scan it does not.
  instruction_names_scan_ = !(edit_cover_ || earlier);
  show_instruction();
  spread_preview_->set_kind(edit_cover_ && !separate        ? BookScanPreview::Kind::Cover
                            : edit_cover_ || shown_one_page ? BookScanPreview::Kind::Page
                                                            : BookScanPreview::Kind::Spread);
  rescan_button_->setText(edit_cover_ ? tr("Rescan Cover") : earlier ? tr("Rescan This Scan") : tr("Rescan Last"));
  rescan_button_->setEnabled((edit_cover_ || !project_.scans.empty()) && !scan_in_progress());
  update_delete_button();
  back_to_next_button_->setVisible(edit_cover_ || earlier);
  select_all_button_->setEnabled(scan_count > 0);
  // Pages shows what it would change: the highlighted scans' pages per scan (no choice
  // while they differ), or the next scans' with none highlighted. A cover has no such choice.
  int pages_index = one_page ? 1 : 0;
  if (earlier) {
    const BookScanMode first = project_.scans[static_cast<std::size_t>(picked_scans_.front())].page_mode;
    const bool same = std::all_of(picked_scans_.begin(), picked_scans_.end(), [this, first](int index) {
      return project_.scans[static_cast<std::size_t>(index)].page_mode == first;
    });
    pages_index = !same ? -1 : first == BookScanMode::OnePage ? 1 : 0;
  }
  pages_combo_->setCurrentIndex(pages_index);
  pages_combo_->setEnabled(!scan_in_progress());
  scan_form_->setRowVisible(pages_combo_, !edit_cover_);
  update_pages_note();
  // Use shows what it would change: the two-page scans among the highlighted ones (no
  // choice while they differ), or the newest scan with none highlighted. Scans of one page
  // have no sides: with only such scans to change the row is hidden.
  const std::vector<int> changing = scans_to_change();
  std::vector<int> use_scans;
  for (const int index : changing) {
    if (project_.scans[static_cast<std::size_t>(index)].page_mode == BookScanMode::TwoPages) {
      use_scans.push_back(index);
    }
  }
  scan_form_->setRowVisible(use_combo_, !edit_cover_ && (changing.empty() ? !one_page : !use_scans.empty()));
  if (!use_scans.empty()) {
    const BookPageUse first = project_.scans[static_cast<std::size_t>(use_scans.front())].use;
    const bool same = std::all_of(use_scans.begin(), use_scans.end(), [this, first](int index) {
      return project_.scans[static_cast<std::size_t>(index)].use == first;
    });
    use_combo_->setCurrentIndex(!same ? -1 : first == BookPageUse::LeftOnly ? 1 : first == BookPageUse::RightOnly ? 2 : 0);
  }
  scan_up_combo_->setCurrentIndex((4 - project_.up_turns) % 4);
  scan_up_combo_->setEnabled(!scan_in_progress());
  rotate_scan_button_->setVisible(!edit_cover_);
  // The 180 degree turn names what it turns, as Delete does.
  rotate_scan_button_->setText(picked_count > 1 ? tr("Turn %n Scans 180 Degrees", nullptr, picked_count)
                                                : tr("Turn This Scan 180 Degrees"));
  for (QPushButton* button : {turn_left_button_, turn_right_button_}) {
    button->setVisible(!edit_cover_);
    button->setEnabled(selected >= 0 && !scan_in_progress());
  }
  use_combo_->setEnabled(selected >= 0);
  spread_tilt_spin_->setEnabled(edit_cover_ || selected >= 0);
  // The pages' margin lies beside a spread's divider and is one value for the book: shown
  // while any scan holds two pages or the next ones will. With a cover shown the row would
  // only change the pages, so it gives way: to the cover's own margin for a cover scanned in
  // one piece, to nothing for a cover scanned alone (it has no spine lines).
  const double margin_unit = metric_units() ? 25.4 : 1.0;
  scan_form_->setRowVisible(binding_margin_spin_,
                            !edit_cover_ && (!one_page || book_has_two_page_scans(project_)));
  binding_margin_spin_->setValue(project_.binding_margin * margin_unit);
  scan_form_->setRowVisible(scan_cover_margin_spin_, edit_cover_ && !separate);
  scan_cover_margin_spin_->setValue(project_.cover_binding_margin * margin_unit);
  detect_check_->setChecked(project_.detect_each_scan);
  spread_preview_->set_binding_margin(0.0);
  if (edit_cover_) {
    const bool rtl = project_.direction == BookReadingDirection::RightToLeft;
    const BookCover& cover = *shown_cover();
    const UprightView& view = upright_preview(cover.file, cover.dpi, project_.up_turns);
    spread_preview_->set_image(view.image, view.full_size, QDir(project_.folder).filePath(cover.file),
                               project_.up_turns);
    spread_preview_->set_box(cover.layout.outline);
    spread_preview_->set_lines(cover.layout.spine_left, cover.layout.spine_right);
    if (!separate) {
      spread_preview_->set_binding_margin(project_.cover_binding_margin * cover.dpi);
    }
    spread_preview_->set_region_labels(rtl ? tr("Front cover") : tr("Back cover"),
                                       rtl ? tr("Back cover") : tr("Front cover"));
    spread_tilt_spin_->setValue(cover.layout.outline.angle_degrees);
    edge_warning_->setVisible(false);
  } else if (selected < 0) {
    spread_preview_->clear_image();
    edge_warning_->setVisible(false);
  } else {
    const auto& scan = project_.scans[static_cast<std::size_t>(selected)];
    const UprightView& view = upright_preview(scan.file, scan.dpi, project_.up_turns + scan.extra_turns);
    const QSize upright = view.full_size;
    spread_preview_->set_image(view.image, upright, QDir(project_.folder).filePath(scan.file),
                               project_.up_turns + scan.extra_turns);
    spread_preview_->set_box(scan.layout.spread);
    spread_preview_->set_lines(scan.layout.gutter, scan.layout.gutter);
    if (!shown_one_page && scan.layout.spread.width > 0.0) {
      spread_preview_->set_binding_margin(project_.binding_margin * scan.dpi);
    }
    spread_tilt_spin_->setValue(scan.layout.spread.angle_degrees);
    const bool at_edge =
        oriented_box_touches_edge(scan.layout.spread, upright.width(), upright.height(), kEdgeWarningPixels);
    if (at_edge) {
      // What a rescan can gain depends on what this scan took of the glass. A scan that
      // does not know (an older book) is taken as the book's settings would scan it.
      const bool book_area =
          scan.area == BookScanArea::Book ||
          (scan.area == BookScanArea::Unknown && project_.scan_book_area && book_area_offered(scan.page_mode));
      if (book_area) {
        edge_warning_->setText(
            tr("The book may reach past the scanned area. Rescan with Whole glass if a page is cut off."));
      } else if (scan.area == BookScanArea::Unknown && !capabilities_.direct_control) {
        edge_warning_->setText(tr("The page reaches the edge of the scan. If part of it is missing, scan it again "
                                  "with a larger area, or lay it the other way and turn that scan with Turn Left or "
                                  "Turn Right."));
      } else {
        edge_warning_->setText(tr("The page reaches the edge of the glass. If part of it is missing, it is longer "
                                  "than the glass that way: lay it along the other side of the glass, scan it again, "
                                  "then turn that scan with Turn Left or Turn Right."));
      }
    }
    edge_warning_->setVisible(at_edge);
  }
  // Every page so far, the covers included; a click selects its scan for editing.
  std::vector<BookPageRef> strip_pages;
  const auto order = book_page_order(project_);
  const bool covers_listed = std::any_of(order.begin(), order.end(), [](const BookPageRef& page) {
    return page.kind == BookPageRef::Kind::FrontCover || page.kind == BookPageRef::Kind::BackCover;
  });
  if (project_.cover && !covers_listed) {
    // A cover left out of the PDF still sets the book area and the cover page size.
    strip_pages.push_back({BookPageRef::Kind::FrontCover, -1, BookPageSide::Left, 0});
    if (separate && project_.back_cover) {
      strip_pages.push_back({BookPageRef::Kind::BackCover, -1, BookPageSide::Left, 0});
    }
  }
  for (const auto& page : order) {
    if (page.kind != BookPageRef::Kind::Blank) {
      strip_pages.push_back(page);
    }
  }
  int page_number = 0;
  QStringList labels;
  std::vector<QImage> thumbnails;
  QStringList signature;
  for (const auto& page : strip_pages) {
    const bool cover_page = page.kind == BookPageRef::Kind::FrontCover || page.kind == BookPageRef::Kind::BackCover;
    QString label;
    if (!covers_listed && cover_page && !separate) {
      label = tr("Cover");
    } else if (page.kind == BookPageRef::Kind::FrontCover) {
      label = tr("Front cover");
    } else if (page.kind == BookPageRef::Kind::BackCover) {
      label = tr("Back cover");
    } else {
      label = QString::number(++page_number);
    }
    thumbnails.push_back(thumbnail_for(page));
    signature << label + QLatin1Char('|') + thumbnail_key(page, {}) + QLatin1Char('|') +
                     QString::number(page.output ? static_cast<int>(*page.output) : -1) + QLatin1Char('|') +
                     QString::number(thumbnails.back().cacheKey());
    labels << label;
  }
  // A click that only selects another scan keeps the items and moves the selection.
  if (signature != strip_signature_ || strip_->count() != static_cast<int>(strip_pages.size())) {
    strip_->clear();
    for (std::size_t i = 0; i < strip_pages.size(); ++i) {
      auto* item = new QListWidgetItem(QIcon(QPixmap::fromImage(thumbnails[i])), labels[static_cast<qsizetype>(i)], strip_);
      item->setData(Qt::UserRole, page_variant(strip_pages[i]));
    }
    strip_signature_ = signature;
  }
  // The highlight: the cover shown, or every page of the scans the user highlighted (both
  // pages of a spread together). The newest scan gets none by itself, so what is
  // highlighted is exactly what Pages would change.
  QListWidgetItem* shown_item = nullptr;
  for (std::size_t i = 0; i < strip_pages.size(); ++i) {
    const auto& page = strip_pages[i];
    const bool cover_page = page.kind == BookPageRef::Kind::FrontCover || page.kind == BookPageRef::Kind::BackCover;
    // One scan holds both covers; covers scanned one at a time are selected one at a time.
    const bool cover_shown =
        edit_cover_ && (!separate || (page.kind == BookPageRef::Kind::BackCover) == back_cover_shown_);
    const bool selected_page =
        cover_page ? cover_shown
                   : (earlier && std::binary_search(picked_scans_.begin(), picked_scans_.end(), page.scan));
    QListWidgetItem* item = strip_->item(static_cast<int>(i));
    if (item->isSelected() != selected_page) {
      item->setSelected(selected_page);
    }
    if (selected_page && shown_item == nullptr && (cover_page || page.scan == selected)) {
      shown_item = item;
    }
  }
  if ((edit_cover_ || earlier) && shown_item != nullptr) {
    strip_->scrollToItem(shown_item);
  } else {
    strip_->scrollToBottom();
  }
  finished_button_->setText(tr("Finished (%n page(s))", nullptr, scanned_pages));
  refresh_capture_controls();
  update_scanning_tooltips();
  refreshing_ = false;
}

void BookScanDialog::update_scanning_tooltips() {
  // The tooltips of the controls whose target follows the highlight say what they act on
  // right now. Resolution, Mode and Scan area: refresh_capture_controls. Delete:
  // update_delete_button.
  const int shown = selected_scan();
  const bool picked = editing_picked_scan();
  // Pages: the next scans, or the highlighted scans.
  pages_combo_->setToolTip(
      picked ? tr("How many pages the highlighted scans hold. A change finds their pages again and resets their Use "
                  "choice and box edits. The next scans keep their setting.")
             : tr("How many pages each of the next scans holds. The scans made so far keep their own."));
  // Use and the three turns change every highlighted scan, or with none highlighted the
  // newest, which the editor shows. Tilt, like the boxes, stays with the scan shown: each
  // scan lies at its own angle. Never a setting of the scans to come.
  const int several = picked ? static_cast<int>(picked_scans_.size()) : 0;
  const QString scope = shown < 0 ? QString()
                        : picked  ? tr("Changes scan %1, the scan shown.").arg(shown + 1)
                                  : tr("Changes scan %1, the newest scan. It is not a setting for the next scans.")
                                        .arg(shown + 1);
  const auto scan_tip = [&scope](const QString& what) {
    return scope.isEmpty() ? what : what + QLatin1Char(' ') + scope;
  };
  if (several > 1) {
    const QString all = tr("Changes the %n highlighted scans.", nullptr, several);
    use_combo_->setToolTip(
        tr("Leaves out a page of each highlighted scan that holds two pages, such as a blank inside cover or the empty "
           "side of the last spread. Scans that hold one page stay as they are.") +
        QLatin1Char(' ') + all);
    spread_tilt_spin_->setToolTip(
        tr("The angle of the page boxes, for pages that lie at an angle on the glass.") + QLatin1Char(' ') + scope +
        QLatin1Char(' ') + tr("Each scan lies at its own angle, so the other highlighted scans keep theirs."));
    const QString quarter_tip =
        tr("A quarter turn of every highlighted scan, each from the way it lies now, for pages that were laid along "
           "the other side of the glass. Their pages are found again.") +
        QLatin1Char(' ') + all;
    turn_left_button_->setToolTip(quarter_tip);
    turn_right_button_->setToolTip(quarter_tip);
    rotate_scan_button_->setToolTip(
        tr("Turns every highlighted scan upside down, for pages that were laid the other way round.") +
        QLatin1Char(' ') + all);
  } else {
    use_combo_->setToolTip(scan_tip(
        tr("Leaves out a page of this scan, such as a blank inside cover or the empty side of the last spread.")));
    spread_tilt_spin_->setToolTip(
        edit_cover_ ? tr("The angle of the cover's outline, for a cover that lies at an angle on the glass.")
                    : scan_tip(tr("The angle of the page boxes, for pages that lie at an angle on the glass.")));
    const QString quarter_tip = scan_tip(
        tr("A quarter turn, for a page that was laid along the other side of the glass. Its pages are found again."));
    turn_left_button_->setToolTip(quarter_tip);
    turn_right_button_->setToolTip(quarter_tip);
    rotate_scan_button_->setToolTip(
        scan_tip(tr("Turns the scan upside down, for a book that was laid the other way round.")));
  }
  // Rescan, as its text: the cover shown, the highlighted scan shown, or the newest scan.
  // One press scans one scan, also with several highlighted: each needs its own pages on
  // the glass.
  const QString rescan_keeps = tr("It keeps its place in the book, its pages per scan, its Use choice and, on the same "
                                  "scan area, boxes you moved. If the scan fails, the old one stays.");
  QString rescan_tip =
      edit_cover_ ? tr("Scans the cover shown again and replaces it. Its outline is found again. The page scans stay "
                       "as they are.")
      : picked    ? tr("Scans scan %1 again and replaces it.").arg(shown + 1) + QLatin1Char(' ') + rescan_keeps
                  : tr("Scans the newest scan again and replaces it.") + QLatin1Char(' ') + rescan_keeps;
  if (several > 1) {
    rescan_tip += QLatin1Char(' ') + tr("Only the scan shown is scanned again: each scan needs its own pages on the "
                                        "glass.");
  }
  rescan_button_->setToolTip(rescan_tip);
}

void BookScanDialog::update_pages_note() {
  const int picked = static_cast<int>(picked_scans_.size());
  QString note;
  if (edit_cover_ || project_.scans.empty()) {
    // No page scan yet, or the cover shown: nothing to tell apart.
  } else if (!editing_picked_scan()) {
    note = tr("Sets the scans you make next. The scans made so far keep their own.");
  } else if (picked == 1) {
    note = tr("Changes scan %1 only. The next scans keep their setting.").arg(picked_scans_.front() + 1);
  } else {
    note = tr("Changes the %n highlighted scan(s). The next scans keep their setting.", nullptr, picked);
  }
  pages_note_->setText(note);
  scan_form_->setRowVisible(pages_note_, !note.isEmpty());
}

void BookScanDialog::update_delete_button() {
  if (delete_scan_button_ == nullptr) {
    return;
  }
  // Like Rescan, it names what it acts on; unlike Rescan, it takes every highlighted scan.
  const int picked = edit_cover_ ? 0 : static_cast<int>(picked_scans_.size());
  delete_scan_button_->setText(picked > 1    ? tr("Delete %n Scans", nullptr, picked)
                               : picked == 1 ? tr("Delete This Scan")
                                             : tr("Delete Last"));
  // The Delete key acts on highlighted scans only, so the newest scan's tooltip leaves it out.
  delete_scan_button_->setToolTip(
      picked > 1    ? tr("Deletes every highlighted scan from the book and from its folder. It asks first. The Delete "
                         "key does the same.")
      : picked == 1 ? tr("Deletes scan %1 from the book and from its folder. It asks first. The Delete key does the "
                         "same.")
                            .arg(picked_scans_.front() + 1)
                    : tr("Deletes the newest scan from the book and from its folder. It asks first."));
  // Covers are not deleted here: with one shown the button is gone.
  delete_scan_button_->setVisible(!edit_cover_);
  delete_scan_button_->setEnabled(!edit_cover_ && !project_.scans.empty() && !scan_in_progress());
}

QString BookScanDialog::delete_scans_question(const std::vector<int>& scans) const {
  // The page numbers as the strip shows them: a custom order can differ from the order of
  // the scans, and a scan can have no page left in the book.
  QMap<int, QStringList> pages_of;
  int number = 0;
  for (const auto& page : book_page_order(project_)) {
    if (page.kind == BookPageRef::Kind::Scan) {
      pages_of[page.scan] << QString::number(++number);
    }
  }
  const int count = static_cast<int>(scans.size());
  QStringList lines;
  lines << (count == 1 ? tr("Delete scan %1?").arg(scans.front() + 1) : tr("Delete %n scans?", nullptr, count));
  lines << QString();
  constexpr int kNamedScans = 8;
  if (count <= kNamedScans) {
    for (const int scan : scans) {
      const QStringList pages = pages_of.value(scan);
      lines << (pages.isEmpty()     ? tr("Scan %1: no page left in the book").arg(scan + 1)
                : pages.size() == 1 ? tr("Scan %1: page %2").arg(scan + 1).arg(pages.front())
                : pages.size() == 2 ? tr("Scan %1: pages %2 and %3").arg(scan + 1).arg(pages[0], pages[1])
                                    : tr("Scan %1: pages %2").arg(scan + 1).arg(pages.join(QStringLiteral(", "))));
    }
  } else {
    int pages = 0;
    for (const int scan : scans) {
      pages += static_cast<int>(pages_of.value(scan).size());
    }
    lines << tr("Together they hold %n page(s) of the book.", nullptr, pages);
  }
  lines << QString();
  lines << tr("The scan files are deleted from the book's folder. This cannot be undone: to get the pages back, "
              "scan them again.");
  return lines.join(QLatin1Char('\n'));
}

void BookScanDialog::delete_selected_scans() {
  const auto doomed_scans = [this] {
    // The highlighted scans, or with none the newest scan, which the editor shows.
    std::vector<int> scans;
    const int count = static_cast<int>(project_.scans.size());
    for (const int index : picked_scans_) {
      if (index >= 0 && index < count) {
        scans.push_back(index);
      }
    }
    if (scans.empty() && count > 0) {
      scans.push_back(count - 1);
    }
    return scans;
  };
  const auto allowed = [this] {
    return step_ == Step::Scanning && !scan_in_progress() && !edit_cover_ && !project_.scans.empty();
  };
  if (!allowed()) {
    return;
  }
  // A Tilt still being typed goes to the scan shown before any scan gets another number.
  apply_typed_tilt();
  std::vector<int> doomed = doomed_scans();
  if (!quiet_) {
    // No is the default, as in Start Over's question, so a stray Space or Enter deletes
    // nothing. While the question is open a press of the scanner's own button is dropped
    // (scanner_button_pressed).
    const auto answer = show_warning_message(this, tr("Scan a Book to PDF"), delete_scans_question(doomed),
                                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No,
                                             QStringLiteral("bookScanDeleteScansMessageBox"));
    if (answer != QMessageBox::Yes || !allowed() || doomed_scans() != doomed) {
      return;
    }
  }
  const BookProject before = project_;
  const BookPageSize size_before = resolved_page_size(project_);
  const std::vector<BookScanEntry> removed = remove_book_scans(project_, doomed);
  // The book is saved without the scans first. Their files go only once that is written:
  // a book.json that still names a deleted file would have lost pages for good.
  if (!project_.folder.isEmpty()) {
    try {
      save_book_project(project_);
    } catch (const std::exception& error) {
      project_ = before;
      const QString text =
          tr("Nothing was deleted, because the book could not be saved: %1").arg(QString::fromStdString(error.what()));
      status_label_->setText(text);
      show_scan_error(text);
      refresh_scanning_page();
      return;
    }
  }
  // Exactly the files of the scans taken out: each scan, its small copy and its view copy,
  // one by one. A file that anything left in the book still names stays.
  const auto key = [](const QString& file) { return QDir::cleanPath(file).toCaseFolded(); };
  const auto copies = [](const QString& file) {
    return QStringList{file, QStringLiteral("thumbs/") + QFileInfo(file).fileName(), view_copy_file(file)};
  };
  QSet<QString> in_use;
  const auto keep = [&](const QString& file) {
    for (const QString& path : copies(file)) {
      in_use.insert(key(path));
    }
  };
  if (project_.cover) {
    keep(project_.cover->file);
  }
  if (project_.back_cover) {
    keep(project_.back_cover->file);
  }
  for (const auto& scan : project_.scans) {
    keep(scan.file);
  }
  const QDir folder(project_.folder);
  int left_behind = 0;
  // No read for the editor's zoom may hold a file that is deleted now.
  release_scan_details();
  for (const auto& entry : removed) {
    small_scans_.erase(entry.file);
    scan_views_.erase(entry.file);
    std::erase(scan_view_order_, entry.file);
    if (project_.folder.isEmpty()) {
      continue;
    }
    const QStringList paths = copies(entry.file);
    for (qsizetype i = 0; i < paths.size(); ++i) {
      const QString path = folder.filePath(paths[i]);
      if (in_use.contains(key(paths[i])) || !QFile::exists(path)) {
        continue;
      }
      // A scan that cannot be deleted (open in another program) stays in the folder; the
      // book no longer names it, so nothing else changes. The copies can always be made again.
      if (!QFile::remove(path) && i == 0) {
        ++left_behind;
      }
    }
  }
  // Nothing of the old numbering stays: the highlight, the scan a rescan would replace,
  // and every picture kept by a scan's index.
  edit_cover_ = false;
  clear_picked_scans();
  rescan_target_ = -1;
  thumbnails_.clear();
  strip_signature_.clear();
  preview_key_.clear();
  preview_ = {};
  if (pages_list_ != nullptr) {
    // The review step's list names scans by index too; it is filled again when shown.
    const bool was_refreshing = std::exchange(refreshing_, true);
    pages_list_->clear();
    refreshing_ = was_refreshing;
  }
  // The grayscale offer came from the first scan: it goes with that scan, and a book
  // with no scan left offers it again after its next first scan.
  if (std::find(doomed.begin(), doomed.end(), 0) != doomed.end()) {
    grayscale_hint_->setVisible(false);
    grayscale_switch_->setVisible(false);
  }
  if (project_.scans.empty()) {
    grayscale_hint_shown_ = false;
  }
  const int count = static_cast<int>(removed.size());
  QString status = count == 1 ? tr("Scan %1 was deleted.").arg(doomed.front() + 1)
                              : tr("%n scans were deleted.", nullptr, count);
  // The one page size follows the scans that are left, larger or smaller.
  const BookPageSize size_now = resolved_page_size(project_);
  const auto differs = [](double a, double b) {
    return book_length_clearly_larger(a, b) || book_length_clearly_larger(b, a);
  };
  if (!project_.scans.empty() &&
      (differs(size_now.width, size_before.width) || differs(size_now.height, size_before.height))) {
    status += QLatin1Char(' ') + tr("The book's pages are now %1.").arg(size_text(size_now));
  }
  if (left_behind > 0) {
    status += QLatin1Char(' ') +
              tr("%n scan file(s) could not be deleted and stay in the book's folder.", nullptr, left_behind);
  }
  status_label_->setText(status);
  refresh_scanning_page();
  scan_button_->setFocus();
}

void BookScanDialog::finish_scanning() {
  if (scan_in_progress()) {
    return;
  }
  apply_typed_tilt();
  project_.finished_scanning = true;
  save_project_quietly();
  go_to(Step::Review);
}

void BookScanDialog::refresh_review_page() {
  refreshing_ = true;
  const int current = pages_list_->currentRow();
  pages_list_->clear();
  const auto pages = book_page_order(project_);
  for (std::size_t i = 0; i < pages.size(); ++i) {
    const auto& page = pages[i];
    QString label;
    switch (page.kind) {
      case BookPageRef::Kind::FrontCover:
        label = tr("Front cover");
        break;
      case BookPageRef::Kind::BackCover:
        label = tr("Back cover");
        break;
      case BookPageRef::Kind::Blank:
        label = tr("Blank");
        break;
      case BookPageRef::Kind::Scan:
        label = QString::number(static_cast<int>(i) + 1);
        break;
    }
    // A page with its own output says so under its thumbnail.
    if (page.output) {
      const QString mode = *page.output == BookOutputMode::Grayscale       ? tr("Gray", "page output")
                           : *page.output == BookOutputMode::BlackAndWhite ? tr("B/W", "page output")
                                                                           : tr("Color", "page output");
      label = tr("%1 (%2)", "page label and its own output").arg(label, mode);
    }
    auto* item = new QListWidgetItem(QIcon(QPixmap::fromImage(thumbnail_for(page))), label, pages_list_);
    item->setData(Qt::UserRole, page_variant(page));
  }
  if (current >= 0 && current < pages_list_->count()) {
    pages_list_->setCurrentRow(current);
  } else if (pages_list_->count() > 0) {
    pages_list_->setCurrentRow(0);
  }
  bool any_bw = false;
  bool any_encoded = false;
  for (const auto& page : pages) {
    const bool bw = page_output_options(project_, page).mode == BookOutputMode::BlackAndWhite;
    any_bw = any_bw || bw;
    any_encoded = any_encoded || !bw;
  }
  QString size_token = QStringLiteral("median");
  switch (project_.size_policy) {
    case BookPageSizePolicy::Largest:
      size_token = QStringLiteral("largest");
      break;
    case BookPageSizePolicy::Cover:
      size_token = QStringLiteral("cover");
      break;
    case BookPageSizePolicy::Custom:
      size_token = QStringLiteral("custom");
      for (const auto& preset : kSizePresets) {
        if (std::abs(project_.custom_size.width - preset.width) < 1e-6 &&
            std::abs(project_.custom_size.height - preset.height) < 1e-6) {
          size_token = QString::fromLatin1(preset.token);
        }
      }
      break;
    case BookPageSizePolicy::Median:
      break;
  }
  size_combo_->setCurrentIndex(std::max(0, size_combo_->findData(size_token)));
  const int cover_index = size_combo_->findData(QStringLiteral("cover"));
  if (auto* model = qobject_cast<QStandardItemModel*>(size_combo_->model()); model != nullptr && cover_index >= 0) {
    model->item(cover_index)->setEnabled(project_.cover.has_value());
  }
  const BookPageSize size = resolved_page_size(project_);
  const double factor = metric_units() ? 25.4 : 1.0;
  custom_width_->setValue(size.width * factor);
  custom_height_->setValue(size.height * factor);
  custom_width_->setEnabled(project_.size_policy == BookPageSizePolicy::Custom);
  custom_height_->setEnabled(project_.size_policy == BookPageSizePolicy::Custom);
  // The margin applies to the scans that hold two pages; a book of single pages has no divider.
  review_form_->setRowVisible(review_margin_spin_, project_.scans.empty() ? project_.mode != BookScanMode::OnePage
                                                                          : book_has_two_page_scans(project_));
  review_margin_spin_->setValue(project_.binding_margin * factor);
  output_combo_->setCurrentIndex(project_.output.mode == BookOutputMode::Grayscale       ? 1
                                 : project_.output.mode == BookOutputMode::BlackAndWhite ? 2
                                                                                         : 0);
  threshold_slider_->setValue(project_.output.threshold);
  threshold_slider_->setEnabled(any_bw);
  output_dpi_combo_->setCurrentIndex(std::max(0, output_dpi_combo_->findData(project_.output_dpi)));
  quality_combo_->setCurrentIndex(std::max(0, quality_combo_->findData(project_.quality_id)));
  quality_combo_->setEnabled(any_encoded);
  searchable_check_->setChecked(project_.output_searchable);
  ocr_picker_->set_rows_visible(project_.output_searchable);
  review_summary_->setText(tr("%n page(s), each %1.", nullptr, static_cast<int>(pages.size())).arg(size_text(size)));
  // The pages this size cuts, by the numbers under their thumbnails.
  QStringList cut_pages;
  constexpr int kNamedCutPages = 12;
  const std::vector<int> cut_off = book_pages_cut_off(project_, size);
  for (const int index : cut_off) {
    if (cut_pages.size() == kNamedCutPages) {
      cut_pages << QStringLiteral("...");
      break;
    }
    cut_pages << QString::number(index + 1);
  }
  review_cut_note_->setText(cut_pages.isEmpty()
                                ? QString()
                                : tr("Pages cut off by this page size: %1. Largest measured page keeps every page whole.")
                                      .arg(cut_pages.join(QStringLiteral(", "))));
  review_cut_note_->setVisible(!cut_pages.isEmpty());
  refreshing_ = false;
  update_page_output_combo();
  refresh_review_preview();
}

void BookScanDialog::refresh_review_preview() {
  if (refreshing_ || review_preview_ == nullptr) {
    return;
  }
  QListWidgetItem* item = pages_list_->currentItem();
  if (item == nullptr) {
    review_preview_->clear();
    return;
  }
  // Cut from the scan's view copy: a click on a page never reads the full scan.
  const BookPageRef page = page_from_variant(item->data(Qt::UserRole));
  const PixelBuffer cut = cut_page_from_copy(page, resolved_page_size(project_), kReviewPreviewDpi, true);
  const QImage image = cut.empty() ? QImage() : book_image_from_pixels(apply_book_output(cut, page_output_options(project_, page)));
  review_preview_->setPixmap(QPixmap::fromImage(image).scaled(review_preview_->size(), Qt::KeepAspectRatio,
                                                              Qt::SmoothTransformation));
}

std::vector<BookPageRef> BookScanDialog::review_order() const {
  std::vector<BookPageRef> order;
  order.reserve(static_cast<std::size_t>(pages_list_->count()));
  for (int row = 0; row < pages_list_->count(); ++row) {
    order.push_back(page_from_variant(pages_list_->item(row)->data(Qt::UserRole)));
  }
  return order;
}

std::vector<int> BookScanDialog::selected_review_rows() const {
  std::vector<int> rows;
  for (int row = 0; row < pages_list_->count(); ++row) {
    if (pages_list_->item(row)->isSelected()) {
      rows.push_back(row);
    }
  }
  return rows;
}

void BookScanDialog::select_review_rows(const std::vector<int>& rows) {
  if (rows.empty()) {
    return;
  }
  const bool was_refreshing = refreshing_;
  refreshing_ = true;
  pages_list_->clearSelection();
  for (const int row : rows) {
    if (QListWidgetItem* item = pages_list_->item(row)) {
      item->setSelected(true);
    }
  }
  refreshing_ = was_refreshing;
  pages_list_->setCurrentRow(rows.front(), QItemSelectionModel::NoUpdate);
  update_page_output_combo();
}

void BookScanDialog::move_review_pages(const std::vector<int>& rows, int before) {
  if (step_ != Step::Review) {
    return;
  }
  const std::vector<BookPageRef> order = review_order();
  const int count = static_cast<int>(order.size());
  std::vector<int> moving;
  for (const int row : rows) {
    if (row >= 0 && row < count) {
      moving.push_back(row);
    }
  }
  std::sort(moving.begin(), moving.end());
  moving.erase(std::unique(moving.begin(), moving.end()), moving.end());
  if (moving.empty()) {
    return;
  }
  before = std::clamp(before, 0, count);
  std::vector<BookPageRef> moved;
  std::vector<BookPageRef> rest;
  int insert_at = before;
  for (int row = 0; row < count; ++row) {
    if (std::binary_search(moving.begin(), moving.end(), row)) {
      moved.push_back(order[static_cast<std::size_t>(row)]);
      if (row < before) {
        --insert_at;
      }
    } else {
      rest.push_back(order[static_cast<std::size_t>(row)]);
    }
  }
  std::vector<BookPageRef> reordered = rest;
  reordered.insert(reordered.begin() + insert_at, moved.begin(), moved.end());
  std::vector<int> landed;
  for (int i = 0; i < static_cast<int>(moved.size()); ++i) {
    landed.push_back(insert_at + i);
  }
  if (reordered == order) {
    select_review_rows(landed);
    return;
  }
  project_.custom_order = std::move(reordered);
  save_project_quietly();
  refresh_review_page();
  select_review_rows(landed);
  refresh_review_preview();
}

void BookScanDialog::update_page_output_combo() {
  if (page_output_combo_ == nullptr || refreshing_) {
    return;
  }
  QListWidgetItem* lead = pages_list_->currentItem();
  if (lead == nullptr || !lead->isSelected()) {
    const auto selected = pages_list_->selectedItems();
    lead = selected.isEmpty() ? nullptr : selected.front();
  }
  const bool was_refreshing = refreshing_;
  refreshing_ = true;
  page_output_combo_->setEnabled(lead != nullptr);
  const BookPageRef page = lead != nullptr ? page_from_variant(lead->data(Qt::UserRole)) : BookPageRef{};
  page_output_combo_->setCurrentIndex(
      std::max(0, page_output_combo_->findData(page.output ? static_cast<int>(*page.output) : -1)));
  refreshing_ = was_refreshing;
}

void BookScanDialog::page_output_changed() {
  const std::vector<int> selected = selected_review_rows();
  if (selected.empty()) {
    return;
  }
  const int value = page_output_combo_->currentData().toInt();
  const std::optional<BookOutputMode> output =
      value < 0 ? std::nullopt : std::optional<BookOutputMode>(static_cast<BookOutputMode>(value));
  std::vector<BookPageRef> order = review_order();
  bool changed = false;
  for (const int row : selected) {
    auto& page = order[static_cast<std::size_t>(row)];
    if (page.output != output) {
      page.output = output;
      changed = true;
    }
  }
  if (!changed) {
    return;
  }
  const int current = pages_list_->currentRow();
  project_.custom_order = std::move(order);
  save_project_quietly();
  refresh_review_page();
  select_review_rows(selected);
  if (current >= 0) {
    pages_list_->setCurrentRow(current, QItemSelectionModel::NoUpdate);
  }
  refresh_review_preview();
}

void BookScanDialog::delete_selected_pages() {
  std::vector<BookPageRef> order;
  for (int row = 0; row < pages_list_->count(); ++row) {
    if (!pages_list_->item(row)->isSelected()) {
      order.push_back(page_from_variant(pages_list_->item(row)->data(Qt::UserRole)));
    }
  }
  if (order.size() == static_cast<std::size_t>(pages_list_->count())) {
    return;
  }
  project_.custom_order = std::move(order);
  save_project_quietly();
  refresh_review_page();
}

void BookScanDialog::rotate_selected_pages() {
  std::vector<BookPageRef> order;
  bool changed = false;
  for (int row = 0; row < pages_list_->count(); ++row) {
    BookPageRef page = page_from_variant(pages_list_->item(row)->data(Qt::UserRole));
    if (pages_list_->item(row)->isSelected()) {
      page.turns = (page.turns + 2) % 4;
      changed = true;
    }
    order.push_back(page);
  }
  if (!changed) {
    return;
  }
  const std::vector<int> selected = selected_review_rows();
  project_.custom_order = std::move(order);
  save_project_quietly();
  refresh_review_page();
  select_review_rows(selected);
}

void BookScanDialog::insert_blank_page() {
  std::vector<BookPageRef> order;
  const int at = pages_list_->currentRow() < 0 ? pages_list_->count() : pages_list_->currentRow() + 1;
  for (int row = 0; row < pages_list_->count(); ++row) {
    order.push_back(page_from_variant(pages_list_->item(row)->data(Qt::UserRole)));
  }
  order.insert(order.begin() + at, BookPageRef{BookPageRef::Kind::Blank, -1, BookPageSide::Left, 0});
  project_.custom_order = std::move(order);
  save_project_quietly();
  refresh_review_page();
  pages_list_->setCurrentRow(at);
}

bool BookScanDialog::export_pdf(const QString& path, bool ask_keep_folder) {
  if (path.isEmpty()) {
    return false;
  }
  save_project_quietly();
  BookPdfRecognition recognition;
  if (project_.output_searchable) {
    // The engine and language are the picks beside the option; with none that can run the
    // export stops and says so, never a PDF that silently has no text.
    QString error;
    const OcrChoice choice = ocr_picker_->usable()
                                 ? resolve_ocr_choice(ocr_picker_->engine_id(), ocr_picker_->language_tag(), &error)
                                 : OcrChoice{};
    if (choice.engine == nullptr) {
      show_scan_error(tr("The PDF cannot be made searchable: no text recognition engine can run with the engine and "
                         "language chosen. Pick another engine or language, or turn off \"Make the PDF searchable\"."));
      return false;
    }
    ocr_picker_->store();
    recognition.engine = choice.engine;
    recognition.language = choice.language;
  }
  const bool reading = recognition.engine != nullptr;
  const int count = static_cast<int>(book_page_order(project_).size());
  QProgressDialog progress(reading ? tr("Recognizing text and writing the book PDF...") : tr("Writing the book PDF..."),
                           tr("Cancel"), 0, count, this);
  progress.setObjectName(QStringLiteral("bookScanExportProgress"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(400);
  const BookPdfResult result = write_book_pdf(
      project_, path,
      [&progress, reading](int done, int total) {
        // While a page is being read this is called again and again with the same numbers.
        const QString label = reading ? tr("Recognizing text and writing page %1 of %2...").arg(std::min(done + 1, total)).arg(total)
                                      : tr("Writing page %1 of %2...").arg(done).arg(total);
        if (progress.labelText() != label) {
          progress.setLabelText(label);
        }
        if (progress.value() != done) {
          progress.setValue(done);
        }
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
      },
      recognition);
  progress.reset();
  if (result.cancelled) {
    review_summary_->setText(tr("Export cancelled."));
    return false;
  }
  if (!result.ok) {
    show_scan_error(result.error.isEmpty() ? tr("The PDF could not be written.") : result.error);
    return false;
  }
  last_error_.clear();
  const QString wrote = tr("Wrote %n page(s) to %1", nullptr, result.pages).arg(QDir::toNativeSeparators(path));
  review_summary_->setText(wrote);
  if (!ask_keep_folder || quiet_) {
    return true;
  }
  const auto answer = show_warning_message(
      this, tr("Scan a Book to PDF"),
      tr("The PDF is written. Keep the scan project folder (%1) so you can change pages and export again later?")
          .arg(QDir::toNativeSeparators(project_.folder)),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes, QStringLiteral("bookScanKeepFolderMessageBox"));
  if (answer == QMessageBox::No) {
    release_scan_details();
    delete_book_project_files(project_, true);
  }
  // Kept: the book is as save_project_quietly wrote it before the export, and the setup
  // step finds it in its folder. Either way the window stays open for the next book.
  start_next_book(wrote);
  return true;
}

void BookScanDialog::start_next_book(const QString& result_text) {
  const QString folder = project_.folder;
  const QString device = project_.device_id;
  // No folder from here on: nothing can save the reset book over the exported one, which
  // is deleted or stays as it was saved (save_project_quietly, done()).
  project_ = new_book_project();
  // The scanner stays the one this book used; the system-dialog choice is the check box.
  if (!device.isEmpty()) {
    project_.device_id = device;
  }
  folder_book_.reset();
  title_from_folder_book_ = false;
  pending_ = PendingScan::None;
  rescan_target_ = -1;
  scanning_back_cover_ = false;
  cancel_requested_ = false;
  scan_retried_ = false;
  drop_after_scan_ = false;
  last_request_ = {};
  edit_cover_ = false;
  back_cover_shown_ = false;
  clear_picked_scans();
  last_error_.clear();
  grayscale_hint_shown_ = false;
  thumbnails_.clear();
  small_scans_.clear();
  scan_views_.clear();
  scan_view_order_.clear();
  preview_key_.clear();
  preview_ = {};
  preview_image_ = {};
  strip_signature_.clear();
  rescan_dpi_ = 300;
  rescan_mode_ = ScanColorMode::Color;
  instruction_text_.clear();
  instruction_names_scan_ = false;
  // What the other steps still show of the exported book. They are filled again from the
  // next book when it reaches them.
  refreshing_ = true;
  cover_preview_->clear_image();
  spread_preview_->clear_image();
  strip_->clear();
  pages_list_->clear();
  review_preview_->clear();
  review_summary_->clear();
  status_label_->clear();
  capture_note_->clear();
  capture_note_->setVisible(false);
  mode_notice_->clear();
  edge_warning_->setVisible(false);
  grayscale_hint_->setVisible(false);
  grayscale_switch_->setVisible(false);
  progress_bar_->setVisible(false);
  cancel_scan_button_->setVisible(false);
  back_to_next_button_->setVisible(false);
  back_cover_button_->setVisible(false);
  detect_check_->setChecked(project_.detect_each_scan);
  title_edit_->clear();
  author_edit_->clear();
  refreshing_ = false;
  set_cover_style(project_.cover_style);

  go_to(Step::Setup);
  // As a newly opened window does: let go of the scanner and list the scanners again. The
  // next scan opens the one picked then and reads what it can do, so a scanner changed on
  // this step never meets the last one's resolutions or bed.
  capabilities_ = {};
  device_listed_ = true;
  refresh_devices();
  // The same folder, exactly. A kept book is found there (Continue This Book, Start Over);
  // a deleted one leaves the folder free for a new book, made again by its first scan.
  {
    const QSignalBlocker blocker(folder_edit_);
    folder_edit_->setText(QDir::toNativeSeparators(folder));
  }
  refresh_folder_state();
  refresh_disk_label();
  setup_result_label_->setText(result_text);
  setup_result_label_->setVisible(!result_text.isEmpty());
  title_edit_->setFocus();
}


void BookScanDialog::done(int result) {
  if (scan_in_progress() && session_ != nullptr) {
    session_->cancel();
  }
  // The window is going: the scanner's buttons are Windows' again.
  if (session_ != nullptr) {
    session_->set_scan_button_listening(false);
  }
  if (scanner_button_listening_) {
    scanner_button_listening_ = false;
    scanner_log(QStringLiteral("the window closed: stopped listening for the scanner's scan button"));
  }
  if (step_ != Step::Setup) {
    // Numbers still being typed are finished while the wizard is whole, then saved.
    apply_typed_tilt();
    for (QDoubleSpinBox* spin : {binding_margin_spin_, scan_cover_margin_spin_, cover_margin_spin_, review_margin_spin_}) {
      apply_typed_margin(spin);
    }
    save_project_quietly();
  }
  QDialog::done(result);
}

void run_book_scan_dialog(QWidget* parent) {
  BookScanDialog dialog(parent);
  run_non_modal_dialog(dialog);
}

}  // namespace patchy::ui
