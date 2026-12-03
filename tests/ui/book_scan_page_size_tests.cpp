// Scan a Book to PDF, pages of different sizes in one book (docs/book-scan-page-sizes.md):
// the one page size that grows to fit a clearly larger page, the box editor that keeps the
// whole box in view, quarter turns of one scan, the scan area chosen while scanning, and
// detection of larger and smaller pages. Driven offscreen through the test scanner
// (PATCHY_FAKE_BOOK_SCANNER) with synthetic pages only.
#include "core/book_scan.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_pdf_export.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_qss.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTest>
#include <QTransform>
#include <QtGlobal>

#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

using patchy::test::ui::process_events_until;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::test::ui::show_window;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kDpi = 300;

struct EnvGuard {
  EnvGuard(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
  ~EnvGuard() { qunsetenv(name_); }
  EnvGuard(const EnvGuard&) = delete;
  EnvGuard& operator=(const EnvGuard&) = delete;

private:
  const char* name_;
};

QString fresh_folder(const QString& name) {
  patchy::test::ui::ensure_artifact_dir();
  const QString folder = QDir::current().filePath(QStringLiteral("test-artifacts/") + name);
  if (QDir(folder).exists()) {
    patchy::test::ui::remove_test_scratch_dir(folder);
  }
  QDir().mkpath(folder);
  return folder;
}

QByteArray read_bytes(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QStringList media_boxes(const QByteArray& pdf) {
  QStringList boxes;
  const QRegularExpression pattern(QStringLiteral(R"(/MediaBox \[([^\]]*)\])"));
  auto it = pattern.globalMatch(QString::fromLatin1(pdf));
  while (it.hasNext()) {
    boxes << it.next().captured(1);
  }
  return boxes;
}

void wait_for_scan(patchy::ui::BookScanDialog& dialog) {
  CHECK(process_events_until([&dialog] { return !dialog.scan_in_progress(); }, 10000));
}

bool local_point(const patchy::OrientedBox& box, double x, double y, double& local_x, double& local_y) {
  const double radians = box.angle_degrees * kPi / 180.0;
  const double c = std::cos(radians);
  const double s = std::sin(radians);
  const double dx = x - box.center_x;
  const double dy = y - box.center_y;
  local_x = dx * c + dy * s + box.width / 2.0;
  local_y = -dx * s + dy * c + box.height / 2.0;
  return local_x >= 0.0 && local_y >= 0.0 && local_x < box.width && local_y < box.height;
}

// The four edge marks of a test page: a solid colored block in the middle of each edge,
// kMarkLong along the edge and kMarkDeep into the page (pixels at 300 dpi).
constexpr double kMarkLong = 90.0;
constexpr double kMarkDeep = 36.0;
enum class Mark { Top, Bottom, Left, Right };
constexpr std::array<Mark, 4> kMarks{Mark::Top, Mark::Bottom, Mark::Left, Mark::Right};

QColor mark_color(Mark mark) {
  switch (mark) {
    case Mark::Top:
      return QColor(225, 40, 40);  // red
    case Mark::Bottom:
      return QColor(40, 70, 225);  // blue
    case Mark::Left:
      return QColor(30, 170, 60);  // green
    case Mark::Right:
      break;
  }
  return QColor(200, 40, 200);  // magenta
}

// Which mark a color is, or -1: its channels in the mark's order.
int mark_of(const QColor& color) {
  const int r = color.red();
  const int g = color.green();
  const int b = color.blue();
  if (r > 170 && g < 110 && b < 110) {
    return static_cast<int>(Mark::Top);
  }
  if (b > 170 && r < 110 && g < 130) {
    return static_cast<int>(Mark::Bottom);
  }
  if (g > 120 && r < 100 && b < 120) {
    return static_cast<int>(Mark::Left);
  }
  if (r > 150 && b > 150 && g < 110) {
    return static_cast<int>(Mark::Right);
  }
  return -1;
}

// The scanner glass with the lid open (dark), or under a white lid.
QImage empty_bed(int width, int height, bool white_lid = false) {
  QImage image(width, height, QImage::Format_RGB888);
  image.fill(white_lid ? QColor(246, 246, 246) : QColor(22, 22, 22));
  return image;
}

// One page on the glass: paper with text lines, a colored mark in the middle of each edge
// (red top, blue bottom, green left, magenta right as the page reads) and a gray block in
// its top left corner whose value tells the pages apart.
void draw_page(QImage& image, const patchy::OrientedBox& page, int id_value) {
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(page, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      QColor color(238, 238, 238);
      const bool text_area = lx > page.width * 0.18 && lx < page.width * 0.82 && ly > page.height * 0.16 &&
                             ly < page.height * 0.84;
      if (text_area && static_cast<int>(ly) % 18 < 5) {
        color = QColor(45, 45, 45);
      }
      if (lx < 70.0 && ly < 70.0) {
        color = QColor(id_value, id_value, id_value);
      }
      const double mid_x = std::abs(lx - page.width / 2.0);
      const double mid_y = std::abs(ly - page.height / 2.0);
      if (mid_x < kMarkLong / 2.0 && ly < kMarkDeep) {
        color = mark_color(Mark::Top);
      } else if (mid_x < kMarkLong / 2.0 && ly > page.height - kMarkDeep) {
        color = mark_color(Mark::Bottom);
      } else if (mid_y < kMarkLong / 2.0 && lx < kMarkDeep) {
        color = mark_color(Mark::Left);
      } else if (mid_y < kMarkLong / 2.0 && lx > page.width - kMarkDeep) {
        color = mark_color(Mark::Right);
      }
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
}

QString save_bed(const QImage& image, const QString& folder, const QString& name) {
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// A whole-glass scan of one page, `width_in` x `height_in` inches, its center at
// (`center_x`, `center_y`) pixels on a glass of bed_width x bed_height pixels.
QString write_page_scan(const QString& folder, const QString& name, int bed_width, int bed_height, double width_in,
                        double height_in, double center_x, double center_y, int id_value, double angle = 0.0) {
  QImage image = empty_bed(bed_width, bed_height);
  draw_page(image, {center_x, center_y, width_in * kDpi, height_in * kDpi, angle}, id_value);
  return save_bed(image, folder, name);
}

// Whether the block of `mark` is in `page` (a rendered page, or a picture of one) where a
// page `page_w` x `page_h` pixels centered in it has it. `scale` is picture / page pixels.
bool has_mark(const QImage& page, Mark mark, double page_w, double page_h, double scale = 1.0) {
  if (page.isNull()) {
    return false;
  }
  const double cx = page.width() / 2.0;
  const double cy = page.height() / 2.0;
  // The middle of the block, half its depth in from the page's edge.
  double x = cx;
  double y = cy;
  const double inset = kMarkDeep / 2.0 * scale;
  switch (mark) {
    case Mark::Top:
      y = cy - page_h * scale / 2.0 + inset;
      break;
    case Mark::Bottom:
      y = cy + page_h * scale / 2.0 - inset;
      break;
    case Mark::Left:
      x = cx - page_w * scale / 2.0 + inset;
      break;
    case Mark::Right:
      x = cx + page_w * scale / 2.0 - inset;
      break;
  }
  const int px = static_cast<int>(std::floor(x));
  const int py = static_cast<int>(std::floor(y));
  if (px < 0 || py < 0 || px >= page.width() || py >= page.height()) {
    return false;
  }
  return mark_of(page.pixelColor(px, py)) == static_cast<int>(mark);
}

int marks_in(const QImage& page, double page_w, double page_h, double scale = 1.0) {
  int count = 0;
  for (const Mark mark : kMarks) {
    count += has_mark(page, mark, page_w, page_h, scale) ? 1 : 0;
  }
  return count;
}

// True when every pixel of the block is white paper (nothing of the scan, lid or glass).
bool block_is_white(const QImage& image, int x0, int y0, int x1, int y1) {
  for (int y = std::max(0, y0); y < std::min(image.height(), y1); ++y) {
    for (int x = std::max(0, x0); x < std::min(image.width(), x1); ++x) {
      if (qGray(image.pixel(x, y)) < 250) {
        return false;
      }
    }
  }
  return true;
}

QImage rendered_page(const patchy::ui::BookProject& book, std::size_t index) {
  const auto order = patchy::ui::book_page_order(book);
  if (index >= order.size()) {
    return {};
  }
  patchy::ui::BookScanCache cache(book);
  return patchy::ui::book_image_from_pixels(
      patchy::ui::render_book_page(book, order[index], patchy::ui::resolved_page_size(book), 0, cache, false));
}

QString json_string(const QString& text) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact)).chopped(1).mid(1);
}

// A new book without a cover scan, its pages lying upright, at the scanning step.
bool start_coverless_book(patchy::ui::BookScanDialog& dialog, const QString& project, bool one_page,
                          int up_index = 0) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Mixed Sizes"));
  dialog.skip_cover();
  // Which way the top of the book points: 0 Up, 1 Right, 2 Down, 3 Left.
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(up_index);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(one_page ? 1 : 0);
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning;
}

bool scan_next(patchy::ui::BookScanDialog& dialog, std::size_t expected) {
  dialog.start_page_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && dialog.project().scans.size() == expected);
  return dialog.project().scans.size() == expected;
}

// Where a point of the upright scan lies in the box editor. The editor says how it shows
// the scan (the scan's top left corner and the scale); an editor from before it could zoom
// out fits the scan alone.
QPoint editor_point(const QWidget& preview, const QSize& scan_size, QPointF scan_point) {
  const QVariant origin = preview.property("bookScanViewOrigin");
  const QVariant scale = preview.property("bookScanViewScale");
  if (origin.isValid() && scale.isValid()) {
    return (origin.toPointF() + scan_point * scale.toDouble()).toPoint();
  }
  const double fit = std::min(preview.width() / static_cast<double>(scan_size.width()),
                              preview.height() / static_cast<double>(scan_size.height()));
  const QPointF fitted((preview.width() - scan_size.width() * fit) / 2.0,
                       (preview.height() - scan_size.height() * fit) / 2.0);
  return (fitted + scan_point * fit).toPoint();
}

// A point of a box given in its own axes (from its center), in upright scan pixels.
QPointF box_point(const patchy::OrientedBox& box, double local_x, double local_y) {
  const double radians = box.angle_degrees * kPi / 180.0;
  const double c = std::cos(radians);
  const double s = std::sin(radians);
  return {box.center_x + local_x * c - local_y * s, box.center_y + local_x * s + local_y * c};
}

// A point on a box's edge, `along` of the way along it (0.5: its middle), in upright scan pixels.
QPointF edge_point(const patchy::OrientedBox& box, Mark edge, double along = 0.5) {
  const double across_x = (along - 0.5) * box.width;
  const double across_y = (along - 0.5) * box.height;
  switch (edge) {
    case Mark::Top:
      return box_point(box, across_x, -box.height / 2.0);
    case Mark::Bottom:
      return box_point(box, across_x, box.height / 2.0);
    case Mark::Left:
      return box_point(box, -box.width / 2.0, across_y);
    case Mark::Right:
      break;
  }
  return box_point(box, box.width / 2.0, across_y);
}

// Drags from a point of the upright scan by (dx, dy) scan pixels with the mouse: press,
// two moves, release.
void drag_from(QWidget& preview, const QSize& scan_size, QPointF from, QPointF by) {
  const QPoint press = editor_point(preview, scan_size, from);
  // The widget points of the whole drag come from the view at the press: the editor keeps
  // its view until the release.
  const QPoint half = editor_point(preview, scan_size, from + by / 2.0);
  const QPoint to = editor_point(preview, scan_size, from + by);
  QTest::mousePress(&preview, Qt::LeftButton, Qt::NoModifier, press);
  QTest::mouseMove(&preview, half);
  QTest::mouseMove(&preview, to);
  QTest::mouseRelease(&preview, Qt::LeftButton, Qt::NoModifier, to);
  QApplication::processEvents();
}

// Drags one edge of the shown box. `along` picks the place on the edge that is pressed: a
// spread's or a cover's lines cross the middle of its top and bottom edges.
void drag_edge(QWidget& preview, const QSize& scan_size, const patchy::OrientedBox& box, Mark edge, QPointF by,
               double along = 0.5) {
  drag_from(preview, scan_size, edge_point(box, edge, along), by);
}

// Drags a spread's divider from where it is to `to` (a fraction of the spread's width).
void drag_divider(QWidget& preview, const QSize& scan_size, const patchy::SpreadLayout& layout, double to) {
  const double width = layout.spread.width;
  const QPointF from = box_point(layout.spread, (layout.gutter - 0.5) * width, 0.0);
  const QPointF target = box_point(layout.spread, (to - 0.5) * width, 0.0);
  drag_from(preview, scan_size, from, target - from);
}

bool same_box(const patchy::OrientedBox& a, const patchy::OrientedBox& b, double tolerance = 1e-6) {
  return std::abs(a.center_x - b.center_x) <= tolerance && std::abs(a.center_y - b.center_y) <= tolerance &&
         std::abs(a.width - b.width) <= tolerance && std::abs(a.height - b.height) <= tolerance &&
         std::abs(a.angle_degrees - b.angle_degrees) <= 1e-9;
}

bool same_layout(const patchy::SpreadLayout& a, const patchy::SpreadLayout& b, double tolerance = 1e-6) {
  return same_box(a.spread, b.spread, tolerance) && std::abs(a.gutter - b.gutter) < 1e-9;
}

// Everything a scan holds but its file's bytes.
bool same_scan(const patchy::ui::BookScanEntry& a, const patchy::ui::BookScanEntry& b) {
  return a.file == b.file && a.dpi == b.dpi && a.capture_mode == b.capture_mode && a.page_mode == b.page_mode &&
         a.extra_turns == b.extra_turns && a.user_edited == b.user_edited && a.use == b.use && a.area == b.area &&
         same_layout(a.layout, b.layout);
}

QSize scan_file_size(const patchy::ui::BookProject& book, const patchy::ui::BookScanEntry& scan) {
  return QImageReader(QDir(book.folder).filePath(scan.file)).size();
}

// An open book on the glass: two pages with a fold shadow and text lines, and a gray block
// in each top outer corner whose value tells the spreads apart.
void draw_spread(QImage& image, const patchy::OrientedBox& book, int id_value) {
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(book, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      const double fold = std::abs(lx - book.width / 2.0) / book.width;
      int value = fold < 0.02 ? 150 + static_cast<int>(fold * 4000.0) : 238;
      const double page_x = std::fmod(lx, book.width / 2.0) / (book.width / 2.0);
      if (page_x > 0.15 && page_x < 0.85 && ly > book.height * 0.15 && ly < book.height * 0.85 &&
          static_cast<int>(ly) % 16 < 4) {
        value = 40;
      }
      if (ly < book.height * 0.08 && (lx < book.width * 0.08 || lx > book.width * 0.92)) {
        value = id_value;
      }
      row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = static_cast<uchar>(std::min(value, 255));
    }
  }
}

QString write_spread_scan(const QString& folder, const QString& name, int bed_width, int bed_height,
                          const patchy::OrientedBox& book, int id_value) {
  QImage image = empty_bed(bed_width, bed_height);
  draw_spread(image, book, id_value);
  return save_bed(image, folder, name);
}

// The outside of the open book: one colored block.
QString write_cover_scan(const QString& folder, const QString& name, int bed_width, int bed_height,
                         const patchy::OrientedBox& book) {
  QImage image = empty_bed(bed_width, bed_height);
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (local_point(book, x + 0.5, y + 0.5, lx, ly)) {
        row[x * 3] = 40;
        row[x * 3 + 1] = 70;
        row[x * 3 + 2] = 150;
      }
    }
  }
  return save_bed(image, folder, name);
}

// A new book with its cover scanned (the next test scanner image), at the scanning step,
// two pages per scan, the pages upright.
bool start_book_with_cover(patchy::ui::BookScanDialog& dialog, const QString& project, bool book_area) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Mixed Spreads"));
  dialog.start_cover_scan();
  wait_for_scan(dialog);
  if (dialog.step() != patchy::ui::BookScanDialog::Step::Cover) {
    return false;
  }
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* area = dialog.findChild<QComboBox*>(QStringLiteral("bookScanAreaCombo"))) {
    area->setCurrentIndex(book_area ? 0 : 1);
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning;
}

bool close_to(double a, double b, double tolerance) {
  return std::abs(a - b) <= tolerance;
}

QSize upright_size(const patchy::ui::BookProject& book, const patchy::ui::BookScanEntry& scan) {
  const QSize raw = QImageReader(QDir(book.folder).filePath(scan.file)).size();
  return (book.up_turns + scan.extra_turns) % 2 != 0 ? raw.transposed() : raw;
}

// The small page of these tests: 2 x 3 inches. The glass is 4 x 6 inches at 300 dpi.
constexpr int kBedW = 1200;
constexpr int kBedH = 1800;
constexpr double kSmallW = 2.0;
constexpr double kSmallH = 3.0;

// Three small pages and then a taller one, all whole on the glass, one page per scan: the
// book's page size grows so the tall page keeps all four of its edge marks, in the strip,
// the review step, the PDF and a script's export, and the small pages keep their size with
// white around them. Making the tall page's box smaller shrinks the book again.
void ui_book_scan_larger_page_grows_the_book() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_grow_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_grow_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("grow.pdf"));
  const QString pdf_final = QDir(inputs).filePath(QStringLiteral("grow-final.pdf"));
  const QString script_pdf = QDir(inputs).filePath(QStringLiteral("grow-script.pdf"));
  constexpr double kTallH = 4.6;
  QStringList files;
  for (int i = 0; i < 3; ++i) {
    files << write_page_scan(inputs, QStringLiteral("small-%1.png").arg(i + 1), kBedW, kBedH, kSmallW, kSmallH,
                             560.0 + 20.0 * i, 700.0 - 15.0 * i, 90 + 30 * i);
  }
  files << write_page_scan(inputs, QStringLiteral("tall.png"), kBedW, kBedH, kSmallW, kTallH, 600.0, 900.0, 200);
  QImage tall_page;
  QImage small_page;
  QImage tall_strip;
  QImage tall_review;
  QImage tall_preview;
  QString summary;
  patchy::BookPageSize grown{};
  patchy::BookPageSize shrunk{};
  QImage past_scan_page;
  double past_scan_rows = 0.0;
  bool exported = false;
  bool exported_final = false;
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project, true)) {
      CHECK(false);
      return;
    }
    for (std::size_t i = 1; i <= 4; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    const auto& book = dialog.project();
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* pages = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPagesList"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("bookScanReviewPreview"));
    auto* review_summary = dialog.findChild<QLabel*>(QStringLiteral("bookScanReviewSummary"));
    auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"));
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    const bool found = strip != nullptr && pages != nullptr && preview != nullptr && review_summary != nullptr &&
                       back != nullptr && editor != nullptr;
    CHECK(found && strip->count() == 4);
    if (!found || strip->count() != 4) {
      return;
    }
    // The tall page's box is the page: detection found it whole.
    CHECK(std::abs(book.scans[3].layout.spread.height / kDpi - kTallH) < 0.05);
    CHECK(std::abs(book.scans[3].layout.spread.width / kDpi - kSmallW) < 0.05);
    grown = patchy::ui::resolved_page_size(book);
    tall_page = rendered_page(book, 3);
    small_page = rendered_page(book, 0);
    tall_strip = strip->item(3)->icon().pixmap(64, 90).toImage();
    patchy::test::ui::save_widget_artifact("ui_book_scan_grow_scanning", dialog);
    patchy::test::ui::save_image_artifact("ui_book_scan_grow_tall_page", tall_page);
    patchy::test::ui::save_image_artifact("ui_book_scan_grow_small_page", small_page);
    dialog.finish_scanning();
    if (pages->count() == 4) {
      pages->setCurrentRow(3);
      pages->clearSelection();
      pages->item(3)->setSelected(true);
      QApplication::processEvents();
      patchy::test::ui::save_widget_artifact("ui_book_scan_grow_review", dialog);
      tall_review = pages->item(3)->icon().pixmap(pages->iconSize()).toImage();
      tall_preview = preview->pixmap().toImage();
      summary = review_summary->text();
    }
    exported = dialog.export_pdf(pdf_path, false);
    back->click();
    QApplication::processEvents();

    // The tall page's box dragged down to the small pages' height: the book shrinks again.
    dialog.select_scan_for_editing(3);
    QApplication::processEvents();
    const QSize scan_size = upright_size(book, book.scans[3]);
    drag_edge(*editor, scan_size, book.scans[3].layout.spread, Mark::Bottom, {0.0, -(kTallH - kSmallH) * kDpi});
    CHECK(book.scans[3].user_edited && std::abs(book.scans[3].layout.spread.height / kDpi - kSmallH) < 0.05);
    shrunk = patchy::ui::resolved_page_size(book);
    // And dragged back out: grown again, at once.
    drag_edge(*editor, scan_size, book.scans[3].layout.spread, Mark::Bottom, {0.0, (kTallH - kSmallH) * kDpi});
    CHECK(std::abs(patchy::ui::resolved_page_size(book).height - kTallH) < 0.06);
    // Dragged on past the bottom of the scan: the editor still shows the whole box, and the
    // page is white where the scan holds nothing.
    drag_edge(*editor, scan_size, book.scans[3].layout.spread, Mark::Bottom, {0.0, 500.0});
    patchy::test::ui::save_widget_artifact("ui_book_scan_grow_editor_past_scan", dialog);
    past_scan_page = rendered_page(book, 3);
    past_scan_rows = book.scans[3].layout.spread.center_y + book.scans[3].layout.spread.height / 2.0 - scan_size.height();
    // The book as it is saved now is what a script exports below.
    dialog.finish_scanning();
    exported_final = dialog.export_pdf(pdf_final, false);
    dialog.reject();
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(run_script(window, QStringLiteral("var pages = app.buildBookPdf(%1, %2); if (pages !== 4) throw new "
                                            "Error('pages ' + pages); console.log('book-grow-ok');")
                                 .arg(json_string(project), json_string(script_pdf))));
    CHECK(backlog_contains(window, QStringLiteral("book-grow-ok")));
  }

  // One page size for the whole book: the tall page's height, the small pages' width.
  CHECK(std::abs(grown.width - kSmallW) < 0.05);
  CHECK(std::abs(grown.height - kTallH) < 0.05);
  CHECK(std::abs(shrunk.height - kSmallH) < 0.06 && std::abs(shrunk.width - kSmallW) < 0.05);
  // The tall page whole: all four marks, in the page, the strip, the review list and preview.
  const double tall_w = kSmallW * kDpi;
  const double tall_h = kTallH * kDpi;
  CHECK(!tall_page.isNull() && marks_in(tall_page, tall_w, tall_h) == 4);
  CHECK(std::abs(tall_page.height() - tall_h) < 12.0 && std::abs(tall_page.width() - tall_w) < 12.0);
  CHECK(!tall_strip.isNull() && marks_in(tall_strip, tall_w, tall_h, tall_strip.height() / tall_h) == 4);
  CHECK(!tall_review.isNull() && marks_in(tall_review, tall_w, tall_h, tall_review.height() / tall_h) == 4);
  CHECK(!tall_preview.isNull() && marks_in(tall_preview, tall_w, tall_h, tall_preview.height() / tall_h) == 4);
  // A small page at its real size in the middle of the larger page, white above and below.
  const double small_w = kSmallW * kDpi;
  const double small_h = kSmallH * kDpi;
  CHECK(!small_page.isNull() && small_page.size() == tall_page.size());
  CHECK(marks_in(small_page, small_w, small_h) == 4);
  const int band = static_cast<int>((tall_h - small_h) / 2.0) - 12;
  CHECK(band > 100 && block_is_white(small_page, 0, 0, small_page.width(), band));
  CHECK(block_is_white(small_page, 0, small_page.height() - band, small_page.width(), small_page.height()));
  // The review step names the size.
  CHECK(!summary.isEmpty() && summary.startsWith(QStringLiteral("4 ")));
  // The PDF and the script's PDF: four pages of that one size, the same pages.
  CHECK(exported);
  const QStringList boxes = media_boxes(read_bytes(pdf_path));
  CHECK(boxes.size() == 4 && QSet<QString>(boxes.begin(), boxes.end()).size() == 1);
  if (!boxes.isEmpty()) {
    const QStringList numbers = boxes.front().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    CHECK(numbers.size() == 4 && std::abs(numbers[3].toDouble() - kTallH * 72.0) < 4.0 &&
          std::abs(numbers[2].toDouble() - kSmallW * 72.0) < 4.0);
  }
  // The box that reaches past the scan: its last rows are white, nothing invented.
  CHECK(past_scan_rows > 200.0 && !past_scan_page.isNull());
  if (!past_scan_page.isNull()) {
    const int rows = static_cast<int>(past_scan_rows) - 8;
    CHECK(block_is_white(past_scan_page, 0, past_scan_page.height() - rows, past_scan_page.width(), past_scan_page.height()));
  }
  // A script exports the saved book as the wizard does: the same pages of one size.
  CHECK(exported_final);
  const QStringList final_boxes = media_boxes(read_bytes(pdf_final));
  CHECK(final_boxes.size() == 4 && QSet<QString>(final_boxes.begin(), final_boxes.end()).size() == 1);
  CHECK(media_boxes(read_bytes(script_pdf)) == final_boxes);
}

// A wider page first and a taller page last: the page size grows on each axis on its own,
// small measuring differences leave it alone, and every explicit size keeps its meaning,
// with the review step naming the pages it cuts off.
void ui_book_scan_page_size_policies_name_cut_pages() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_policy_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_policy_project")) + QStringLiteral("/book");
  constexpr double kWideW = 3.2;
  constexpr double kTallH = 4.6;
  const QStringList files{
      write_page_scan(inputs, QStringLiteral("wide.png"), kBedW, kBedH, kWideW, kSmallH, 600.0, 800.0, 80),
      write_page_scan(inputs, QStringLiteral("small-1.png"), kBedW, kBedH, kSmallW, kSmallH, 580.0, 700.0, 110),
      // A little larger, as two scans of one page size measure: inside the tolerance.
      write_page_scan(inputs, QStringLiteral("small-2.png"), kBedW, kBedH, kSmallW + 0.03, kSmallH + 0.04, 600.0, 720.0, 140),
      write_page_scan(inputs, QStringLiteral("small-3.png"), kBedW, kBedH, kSmallW, kSmallH, 620.0, 690.0, 170),
      write_page_scan(inputs, QStringLiteral("tall.png"), kBedW, kBedH, kSmallW, kTallH, 600.0, 900.0, 200)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_coverless_book(dialog, project, true)) {
    CHECK(false);
    return;
  }
  const auto& book = dialog.project();
  auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
  auto* size = dialog.findChild<QComboBox*>(QStringLiteral("bookScanSizeCombo"));
  auto* note = dialog.findChild<QLabel*>(QStringLiteral("bookScanReviewCutNote"));
  auto* custom_width = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCustomWidth"));
  auto* custom_height = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCustomHeight"));
  const bool found = status != nullptr && size != nullptr && note != nullptr && custom_width != nullptr &&
                     custom_height != nullptr;
  CHECK(found);
  if (!found) {
    return;
  }
  // The wider page first: the next, smaller pages do not shrink the book.
  for (std::size_t i = 1; i <= 4; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
    CHECK(status->text() == QStringLiteral("Scan %1 done.").arg(i));
  }
  const patchy::BookPageSize four = patchy::ui::resolved_page_size(book);
  CHECK(close_to(four.width, kWideW, 0.03));
  // The slightly larger third page did not grow the height: the usual 3 inches.
  CHECK(close_to(four.height, kSmallH, 0.02));
  // The taller page last: it grows the height, and the status line says so.
  if (!scan_next(dialog, 5)) {
    return;
  }
  CHECK(status->text().startsWith(QStringLiteral("Scan 5 done. The book's pages are now ")));
  const patchy::BookPageSize fitted = patchy::ui::resolved_page_size(book);
  CHECK(close_to(fitted.width, kWideW, 0.03) && close_to(fitted.height, kTallH, 0.03));
  CHECK(patchy::ui::book_pages_cut_off(book, fitted).empty());
  // Both larger pages whole, each with its four marks.
  CHECK(marks_in(rendered_page(book, 0), kWideW * kDpi, kSmallH * kDpi) == 4);
  CHECK(marks_in(rendered_page(book, 4), kSmallW * kDpi, kTallH * kDpi) == 4);

  dialog.finish_scanning();
  QApplication::processEvents();
  CHECK(size->itemText(size->findData(QStringLiteral("median"))) == QStringLiteral("Measured (fits larger pages)"));
  CHECK(size->currentData().toString() == QStringLiteral("median") && note->isHidden());
  // Largest measured page: the same size here, nothing cut.
  size->setCurrentIndex(size->findData(QStringLiteral("largest")));
  CHECK(book.size_policy == patchy::ui::BookPageSizePolicy::Largest && note->isHidden());
  const patchy::BookPageSize largest = patchy::ui::resolved_page_size(book);
  CHECK(close_to(largest.width, kWideW, 0.03) && close_to(largest.height, kTallH, 0.03));
  // A preset larger than every page: that size, nothing cut.
  size->setCurrentIndex(size->findData(QStringLiteral("6x9")));
  CHECK(close_to(patchy::ui::resolved_page_size(book).width, 6.0, 1e-6) && note->isHidden());
  // A custom size the small pages fit on: the wide and the tall page are cut, and named.
  size->setCurrentIndex(size->findData(QStringLiteral("custom")));
  const double unit = QLocale().measurementSystem() == QLocale::MetricSystem ? 25.4 : 1.0;
  custom_width->setValue(kSmallW * unit);
  custom_height->setValue(kSmallH * unit);
  Q_EMIT custom_height->editingFinished();
  QApplication::processEvents();
  const patchy::BookPageSize custom = patchy::ui::resolved_page_size(book);
  CHECK(book.size_policy == patchy::ui::BookPageSizePolicy::Custom && close_to(custom.width, kSmallW, 0.03) &&
        close_to(custom.height, kSmallH, 0.03));
  CHECK(patchy::ui::book_pages_cut_off(book, custom) == std::vector<int>({0, 4}));
  CHECK(!note->isHidden());
  CHECK(note->text() ==
        QStringLiteral("Pages cut off by this page size: 1, 5. Largest measured page keeps every page whole."));
  patchy::test::ui::save_widget_artifact("ui_book_scan_policy_cut_note", dialog);
  // The wide page lost its left and right ends; its top and bottom marks are still there.
  CHECK(marks_in(rendered_page(book, 0), kWideW * kDpi, kSmallH * kDpi) == 2);
  // Back to Measured: grown to fit again, the note gone, the token the same as ever.
  size->setCurrentIndex(size->findData(QStringLiteral("median")));
  CHECK(book.size_policy == patchy::ui::BookPageSizePolicy::Median && note->isHidden());
  CHECK(close_to(patchy::ui::resolved_page_size(book).height, kTallH, 0.03));
  CHECK(read_bytes(QDir(project).filePath(QStringLiteral("book.json"))).contains("\"sizePolicy\": \"median\""));
  dialog.reject();
}

// Two pages per scan: a spread is judged as a whole, so a divider off the middle does not
// grow a normal book (its wider side is cut, and the review step says so), while a larger
// spread grows the book until each of its used sides fits. Use, the binding margin, a
// single page in the same book and the cover's size all follow.
void ui_book_scan_spreads_grow_as_a_whole() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_spreads_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_spreads_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("spreads.pdf"));
  const QString script_pdf = QDir(inputs).filePath(QStringLiteral("spreads-script.pdf"));
  // A 6 x 4 inch glass; the open book is 2.4 x 1.6 inches, the larger spread 3.2 x 2.2.
  const QStringList files{
      write_cover_scan(inputs, QStringLiteral("cover.png"), 1800, 1200, {900.0, 600.0, 720.0, 480.0, 0.0}),
      write_spread_scan(inputs, QStringLiteral("a.png"), 1800, 1200, {900.0, 600.0, 720.0, 480.0, 0.0}, 60),
      write_spread_scan(inputs, QStringLiteral("b.png"), 1800, 1200, {912.0, 594.0, 720.0, 480.0, 0.0}, 90),
      write_spread_scan(inputs, QStringLiteral("c.png"), 1800, 1200, {900.0, 600.0, 960.0, 660.0, 0.0}, 120)};
  patchy::BookPageSize normal{};
  patchy::BookPageSize larger{};
  patchy::BookPageSize off_center{};
  patchy::BookPageSize left_only{};
  patchy::BookPageSize with_margin{};
  patchy::BookPageSize mixed{};
  patchy::BookPageSize from_cover{};
  std::vector<int> cut_normal;
  std::vector<int> cut_cover;
  QString note_normal;
  QString note_cover;
  QString status_larger;
  bool note_normal_shown = false;
  bool note_largest_shown = true;
  bool exported = false;
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project, false)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    auto* use = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUseCombo"));
    auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
    auto* size = dialog.findChild<QComboBox*>(QStringLiteral("bookScanSizeCombo"));
    auto* note = dialog.findChild<QLabel*>(QStringLiteral("bookScanReviewCutNote"));
    auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"));
    const bool found = editor != nullptr && status != nullptr && use != nullptr && pages != nullptr &&
                       size != nullptr && note != nullptr && back != nullptr;
    CHECK(found);
    if (!found || !scan_next(dialog, 1) || !scan_next(dialog, 2)) {
      return;
    }
    // The second spread's divider well left of the fold.
    drag_divider(*editor, upright_size(book, book.scans[1]), book.scans[1].layout, 0.42);
    CHECK(close_to(book.scans[1].layout.gutter, 0.42, 0.01));
    normal = patchy::ui::resolved_page_size(book);
    cut_normal = patchy::ui::book_pages_cut_off(book, normal);
    dialog.finish_scanning();
    QApplication::processEvents();
    note_normal_shown = !note->isHidden();
    note_normal = note->text();
    back->click();
    QApplication::processEvents();

    // A larger spread: the book grows to hold both of its pages.
    if (!scan_next(dialog, 3)) {
      return;
    }
    status_larger = status->text();
    larger = patchy::ui::resolved_page_size(book);
    // Its divider off the middle: every used side still fits.
    drag_divider(*editor, upright_size(book, book.scans[2]), book.scans[2].layout, 0.44);
    CHECK(close_to(book.scans[2].layout.gutter, 0.44, 0.01));
    off_center = patchy::ui::resolved_page_size(book);
    // Use: Left page only. The book needs no more than that side.
    dialog.select_scan_for_editing(2);
    use->setCurrentIndex(1);
    left_only = patchy::ui::resolved_page_size(book);
    use->setCurrentIndex(0);
    // A binding margin is left out of every side.
    dialog.set_binding_margin(0.1);
    with_margin = patchy::ui::resolved_page_size(book);
    dialog.set_binding_margin(0.0);
    // The first scan holds one page now (the whole open book as one sheet): wider still.
    dialog.select_scan_for_editing(0);
    pages->setCurrentIndex(1);
    dialog.back_to_next_pages();
    CHECK(book.scans[0].page_mode == patchy::ui::BookScanMode::OnePage);
    mixed = patchy::ui::resolved_page_size(book);
    dialog.finish_scanning();
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("ui_book_scan_spreads_review", dialog);
    exported = dialog.export_pdf(pdf_path, false);
    // From the cover: that size, and the pages it cuts are named.
    size->setCurrentIndex(size->findData(QStringLiteral("cover")));
    from_cover = patchy::ui::resolved_page_size(book);
    cut_cover = patchy::ui::book_pages_cut_off(book, from_cover);
    note_cover = note->isHidden() ? QString() : note->text();
    size->setCurrentIndex(size->findData(QStringLiteral("largest")));
    note_largest_shown = !note->isHidden();
    size->setCurrentIndex(size->findData(QStringLiteral("median")));
    dialog.reject();
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(run_script(window, QStringLiteral("var pages = app.buildBookPdf(%1, %2); if (pages !== 7) throw new "
                                            "Error('pages ' + pages); console.log('book-spreads-ok');")
                                 .arg(json_string(project), json_string(script_pdf))));
    CHECK(backlog_contains(window, QStringLiteral("book-spreads-ok")));
  }
  // Two normal spreads, one with its divider at 0.42: still half a spread wide. The wider
  // side (page 5: cover, two pages, then the second spread's right page) is cut and named.
  CHECK(close_to(normal.width, 1.2, 0.03) && close_to(normal.height, 1.6, 0.03));
  CHECK(cut_normal == std::vector<int>({4}));
  CHECK(note_normal_shown &&
        note_normal == QStringLiteral("Pages cut off by this page size: 5. Largest measured page keeps every page whole."));
  // The larger spread: half of it wide, its height.
  CHECK(status_larger.startsWith(QStringLiteral("Scan 3 done. The book's pages are now ")));
  CHECK(close_to(larger.width, 1.6, 0.03) && close_to(larger.height, 2.2, 0.03));
  // Its divider at 0.44: the wider side, 0.56 of 3.2 inches.
  CHECK(close_to(off_center.width, 0.56 * 3.2, 0.04) && close_to(off_center.height, 2.2, 0.03));
  CHECK(close_to(left_only.width, 0.44 * 3.2, 0.04));
  CHECK(close_to(with_margin.width, 0.56 * 3.2 - 0.1, 0.04));
  // The single sheet is the whole open book, 2.4 inches wide.
  CHECK(close_to(mixed.width, 2.4, 0.04) && close_to(mixed.height, 2.2, 0.03));
  // From the cover: one cover's size; the larger and wider pages are named, Largest cuts none.
  CHECK(close_to(from_cover.width, 1.2, 0.06) && close_to(from_cover.height, 1.6, 0.04));
  CHECK(!cut_cover.empty() && note_cover.startsWith(QStringLiteral("Pages cut off by this page size: ")));
  CHECK(!note_largest_shown);
  // The PDF: front cover, one sheet, two pages, two pages, back cover, all of one size.
  CHECK(exported);
  const QStringList boxes = media_boxes(read_bytes(pdf_path));
  CHECK(boxes.size() == 7 && QSet<QString>(boxes.begin(), boxes.end()).size() == 1);
  CHECK(media_boxes(read_bytes(script_pdf)) == boxes);
}

// The mean gray of a small block of a picture around a point.
int mean_gray(const QImage& image, QPoint center, int radius = 3) {
  int sum = 0;
  int count = 0;
  for (int y = center.y() - radius; y <= center.y() + radius; ++y) {
    for (int x = center.x() - radius; x <= center.x() + radius; ++x) {
      if (x >= 0 && y >= 0 && x < image.width() && y < image.height()) {
        sum += qGray(image.pixel(x, y));
        ++count;
      }
    }
  }
  return count > 0 ? sum / count : -1;
}

double fit_scale(const QWidget& preview, const QSize& scan_size) {
  return std::min(preview.width() / static_cast<double>(scan_size.width()),
                  preview.height() / static_cast<double>(scan_size.height()));
}

// How far a point lies past the scan's border on the side `edge` names (negative: inside).
double past_scan(const QSize& scan_size, QPointF point, Mark edge) {
  switch (edge) {
    case Mark::Top:
      return -point.y();
    case Mark::Bottom:
      return point.y() - scan_size.height();
    case Mark::Left:
      return -point.x();
    case Mark::Right:
      break;
  }
  return point.x() - scan_size.width();
}

// True when all four corners of the box, and the scan, are shown inside the editor.
bool whole_box_in_view(const QWidget& preview, const QSize& scan_size, const patchy::OrientedBox& box) {
  const QRect inside = preview.rect().adjusted(2, 2, -2, -2);
  for (const double sx : {-0.5, 0.5}) {
    for (const double sy : {-0.5, 0.5}) {
      if (!inside.contains(editor_point(preview, scan_size, box_point(box, sx * box.width, sy * box.height)))) {
        return false;
      }
    }
  }
  return preview.rect().contains(editor_point(preview, scan_size, QPointF(1.0, 1.0))) &&
         preview.rect().contains(editor_point(preview, scan_size, QPointF(scan_size.width() - 1.0, scan_size.height() - 1.0)));
}

// One edge of the shown box dragged `beyond` scan pixels past the scan's border with the
// mouse, then grabbed again where the editor shows it now and dragged back. `box` reads
// the box the editor edits. The view holds still during the drag and zooms out on release,
// so the whole box is in view and the part past the scan is drawn as hatched white.
void drag_edge_out_and_back(QWidget& editor, const QSize& scan_size, const std::function<patchy::OrientedBox()>& box,
                            Mark edge, QPointF outward, double along, const std::string& capture, QWidget& window) {
  const patchy::OrientedBox before = box();
  const QPointF from = edge_point(before, edge, along);
  constexpr double kBeyond = 240.0;
  // Along `outward` to the scan's border, and kBeyond more.
  double to_border = 0.0;
  for (double step = 0.0; step < 6000.0; step += 4.0) {
    if (past_scan(scan_size, from + outward * step, edge) >= 0.0) {
      to_border = step;
      break;
    }
  }
  const QPointF by = outward * (to_border + kBeyond);
  const double scale_before = editor.property("bookScanViewScale").toDouble();
  const QPoint press = editor_point(editor, scan_size, from);
  const QPoint target = editor_point(editor, scan_size, from + by);
  QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, press);
  QTest::mouseMove(&editor, (press + target) / 2);
  QTest::mouseMove(&editor, target);
  // Mid-drag: the box follows, the view does not move.
  const double scale_mid = editor.property("bookScanViewScale").toDouble();
  QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, target);
  QApplication::processEvents();
  const patchy::OrientedBox out = box();
  const QPointF edge_now = edge_point(out, edge, along);
  const double scale_out = editor.property("bookScanViewScale").toDouble();
  const QImage shown = editor.grab().toImage();
  if (!capture.empty()) {
    patchy::test::ui::save_widget_artifact(capture, window);
  }
  CHECK(scale_mid == scale_before);
  CHECK(close_to(past_scan(scan_size, edge_now, edge), kBeyond, 10.0));
  // Zoomed out, with the whole box and the scan in view.
  CHECK(scale_out < fit_scale(editor, scan_size) - 1e-6);
  CHECK(whole_box_in_view(editor, scan_size, out));
  // Past the scan the box is hatched white; inside the scan it shows the scan.
  CHECK(mean_gray(shown, editor_point(editor, scan_size, edge_now - outward * (kBeyond / 2.0))) > 170);
  // The edge is grabbed where it is shown now and dragged back to where it was.
  drag_from(editor, scan_size, edge_now, -by);
  CHECK(same_box(box(), before, 10.0));
  CHECK(close_to(editor.property("bookScanViewScale").toDouble(), fit_scale(editor, scan_size), 1e-9));
}

// The box editor keeps the whole box in view: an edge dragged past any border of the scan
// stays visible and can be grabbed again, for an upright box, a tilted one and the cover's
// outline, in the cover step and in the scanning step.
void ui_book_scan_box_editor_shows_the_whole_box() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_editor_inputs"));
  {
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_editor_project")) + QStringLiteral("/book");
    const QStringList files{
        write_page_scan(inputs, QStringLiteral("page.png"), kBedW, kBedH, kSmallW, kSmallH, 600.0, 900.0, 120)};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project, true) || !scan_next(dialog, 1)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
    CHECK(editor != nullptr && tilt != nullptr);
    if (editor == nullptr || tilt == nullptr) {
      return;
    }
    const QSize scan_size = upright_size(book, book.scans[0]);
    const auto box = [&book] { return book.scans[0].layout.spread; };
    // A box inside the scan: the scan fitted, as it always was.
    CHECK(editor->property("bookScanViewScale").isValid());
    CHECK(close_to(editor->property("bookScanViewScale").toDouble(), fit_scale(*editor, scan_size), 1e-9));
    drag_edge_out_and_back(*editor, scan_size, box, Mark::Bottom, {0.0, 1.0}, 0.5, "ui_book_scan_editor_past_bottom", dialog);
    drag_edge_out_and_back(*editor, scan_size, box, Mark::Right, {1.0, 0.0}, 0.5, "ui_book_scan_editor_past_right", dialog);
    drag_edge_out_and_back(*editor, scan_size, box, Mark::Top, {0.0, -1.0}, 0.5, {}, dialog);
    drag_edge_out_and_back(*editor, scan_size, box, Mark::Left, {-1.0, 0.0}, 0.5, {}, dialog);
    CHECK(book.scans[0].user_edited);
    // A tilted box: its right edge dragged out along the box's own axis.
    tilt->setValue(12.0);
    QApplication::processEvents();
    CHECK(close_to(book.scans[0].layout.spread.angle_degrees, 12.0, 1e-9));
    const double radians = 12.0 * kPi / 180.0;
    drag_edge_out_and_back(*editor, scan_size, box, Mark::Right, {std::cos(radians), std::sin(radians)}, 0.5,
                           "ui_book_scan_editor_tilted", dialog);
    dialog.reject();
  }
  {
    // The cover's outline, in the cover step and in the scanning step's cover editor.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_editor_cover_project")) + QStringLiteral("/book");
    const QStringList files{
        write_cover_scan(inputs, QStringLiteral("cover.png"), 1800, 1200, {900.0, 600.0, 720.0, 480.0, 0.0}),
        write_spread_scan(inputs, QStringLiteral("spread.png"), 1800, 1200, {900.0, 600.0, 720.0, 480.0, 0.0}, 60)};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.start_cover_scan();
    wait_for_scan(dialog);
    const auto& book = dialog.project();
    auto* cover_editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    CHECK(cover_editor != nullptr && editor != nullptr && book.cover.has_value() &&
          dialog.step() == patchy::ui::BookScanDialog::Step::Cover);
    if (cover_editor == nullptr || editor == nullptr || !book.cover) {
      return;
    }
    if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
      up->setCurrentIndex(0);
    }
    if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
      resolution->setCurrentIndex(resolution->findData(kDpi));
    }
    QApplication::processEvents();
    const QSize scan_size(1800, 1200);
    const auto outline = [&book] { return book.cover->layout.outline; };
    // A quarter of the way along the edge: the spine lines cross its middle.
    drag_edge_out_and_back(*cover_editor, scan_size, outline, Mark::Bottom, {0.0, 1.0}, 0.25,
                           "ui_book_scan_editor_cover_step", dialog);
    dialog.start_page_scanning();
    if (!scan_next(dialog, 1)) {
      return;
    }
    dialog.select_cover_for_editing();
    QApplication::processEvents();
    CHECK(dialog.cover_selected());
    drag_edge_out_and_back(*editor, scan_size, outline, Mark::Right, {1.0, 0.0}, 0.25, {}, dialog);
    drag_edge_out_and_back(*editor, scan_size, outline, Mark::Top, {0.0, -1.0}, 0.25, {}, dialog);
    dialog.reject();
  }
}

// The upright scene as the glass holds it when the top of the book points right.
QString save_turned_right(const QImage& upright, const QString& folder, const QString& name) {
  return save_bed(upright.transformed(QTransform().rotate(90.0)), folder, name);
}

// A long page among smaller ones on a glass too short for it the way the book lies: scanned
// that way it runs off the glass and the step says how to scan it. Laid along the long side
// and turned a quarter turn by the user, that one scan gives the whole upright page; the
// other scans, the book's Top of the book and the page order stay as they were, and the
// turn survives rescans, 180 degree turns, a change of Pages, the book's own turn,
// reopening and export.
void ui_book_scan_quarter_turn_one_scan() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_turn_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_turn_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("turn.pdf"));
  const QString script_pdf = QDir(inputs).filePath(QStringLiteral("turn-script.pdf"));
  constexpr double kLongH = 5.0;
  // The glass is 4 x 6 inches and the top of the book points right, so the pages stand
  // 4 inches high at most: the upright scene is 1800 x 1200 pixels.
  const auto small_scene = [&](const QString& name, double cx, double cy, int id) {
    QImage scene = empty_bed(kBedH, kBedW);
    draw_page(scene, {cx, cy, kSmallW * kDpi, kSmallH * kDpi, 0.0}, id);
    return save_turned_right(scene, inputs, name);
  };
  // The long page laid along the long side of the glass, its top to the top of the glass.
  const auto long_scan = [&](const QString& name, double cx, double cy) {
    return write_page_scan(inputs, name, kBedW, kBedH, kSmallW, kLongH, cx, cy, 200);
  };
  QStringList files;
  files << small_scene(QStringLiteral("small-1.png"), 700.0, 600.0, 90)
        << small_scene(QStringLiteral("small-2.png"), 720.0, 590.0, 120);
  {
    // The long page laid the way the book lies: it runs off the glass at both ends.
    QImage scene = empty_bed(kBedH, kBedW);
    draw_page(scene, {900.0, 600.0, kSmallW * kDpi, kLongH * kDpi, 0.0}, 200);
    files << save_turned_right(scene, inputs, QStringLiteral("long-off-the-glass.png"));
  }
  files << long_scan(QStringLiteral("long.png"), 600.0, 900.0) << long_scan(QStringLiteral("long-2.png"), 620.0, 880.0)
        << small_scene(QStringLiteral("small-3.png"), 740.0, 610.0, 150)
        // Where long-2 lies: with detection off its boxes are kept for this one.
        << long_scan(QStringLiteral("long-3.png"), 620.0, 880.0);
  const double long_w = kSmallW * kDpi;
  const double long_h = kLongH * kDpi;
  QByteArray saved_json;
  patchy::ui::BookScanEntry turned_scan;
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project, true, 1)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* left = dialog.findChild<QPushButton*>(QStringLiteral("bookScanTurnLeftButton"));
    auto* right = dialog.findChild<QPushButton*>(QStringLiteral("bookScanTurnRightButton"));
    auto* half = dialog.findChild<QPushButton*>(QStringLiteral("bookScanRotateSpreadButton"));
    auto* warning = dialog.findChild<QLabel*>(QStringLiteral("bookScanEdgeWarning"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
    auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanScanningUpCombo"));
    const bool found = left != nullptr && right != nullptr && half != nullptr && warning != nullptr &&
                       status != nullptr && strip != nullptr && pages != nullptr && up != nullptr;
    CHECK(found && book.up_turns == 3);
    if (!found) {
      return;
    }
    CHECK(!left->isEnabled() && !right->isEnabled());  // nothing scanned yet
    if (!scan_next(dialog, 1) || !scan_next(dialog, 2)) {
      return;
    }
    CHECK(left->isVisible() && right->isVisible() && left->isEnabled() && right->isEnabled());
    CHECK(warning->isHidden());
    CHECK(close_to(book.scans[1].layout.spread.height / kDpi, kSmallH, 0.05));

    // The long page laid as the book lies: it reaches both edges of the glass, and the
    // step says the page may be longer than the glass and how to scan it.
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(!warning->isHidden());
    CHECK(warning->text().startsWith(QStringLiteral("The page reaches the edge of the glass.")));
    CHECK(warning->text().contains(QStringLiteral("lay it along the other side of the glass")));
    CHECK(!warning->text().contains(QStringLiteral("Whole glass")));
    patchy::test::ui::save_widget_artifact("ui_book_scan_turn_off_the_glass", dialog);
    // No page of that scan holds the page's ends: they are not in the scan.
    CHECK(marks_in(rendered_page(book, 2), long_w, long_h) <= 2);

    // Scanned again along the long side of the glass: whole, but lying on its side.
    dialog.rescan_last();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 3 && book.scans[2].extra_turns == 0);
    CHECK(warning->isHidden());
    CHECK(close_to(book.scans[2].layout.spread.width / kDpi, kLongH, 0.05) &&
          close_to(book.scans[2].layout.spread.height / kDpi, kSmallW, 0.05));
    patchy::test::ui::save_widget_artifact("ui_book_scan_turn_sideways", dialog);
    const patchy::ui::BookScanEntry first = book.scans[0];
    const patchy::ui::BookScanEntry second = book.scans[1];
    const auto order = patchy::ui::book_page_order(book);

    // Turn Right: that scan alone, upright and whole.
    right->click();
    QApplication::processEvents();
    CHECK(book.scans[2].extra_turns == 1 && !book.scans[2].user_edited && book.up_turns == 3);
    CHECK(status->text() == QStringLiteral("Scan 3 was turned. The other scans were not changed."));
    CHECK(same_scan(book.scans[0], first) && same_scan(book.scans[1], second));
    CHECK(patchy::ui::book_page_order(book) == order);
    CHECK(upright_size(book, book.scans[2]) == QSize(kBedW, kBedH));
    CHECK(close_to(book.scans[2].layout.spread.width / kDpi, kSmallW, 0.05) &&
          close_to(book.scans[2].layout.spread.height / kDpi, kLongH, 0.05));
    const QImage long_page = rendered_page(book, 2);
    patchy::test::ui::save_widget_artifact("ui_book_scan_turn_upright", dialog);
    patchy::test::ui::save_image_artifact("ui_book_scan_turn_long_page", long_page);
    CHECK(marks_in(long_page, long_w, long_h) == 4);
    // The book grew to the long page; a small page keeps its size, white around it.
    const patchy::BookPageSize size = patchy::ui::resolved_page_size(book);
    CHECK(close_to(size.width, kSmallW, 0.05) && close_to(size.height, kLongH, 0.05));
    const QImage small_page = rendered_page(book, 0);
    CHECK(small_page.size() == long_page.size() && marks_in(small_page, kSmallW * kDpi, kSmallH * kDpi) == 4);
    CHECK(strip->count() == 3);
    const QImage strip_icon = strip->item(2)->icon().pixmap(64, 90).toImage();
    CHECK(marks_in(strip_icon, long_w, long_h, strip_icon.height() / long_h) == 4);

    // Turn Left takes it back; twice more and it stands on its head; Turn Right restores it.
    left->click();
    CHECK(book.scans[2].extra_turns == 0 && close_to(book.scans[2].layout.spread.width / kDpi, kLongH, 0.05));
    left->click();
    left->click();
    CHECK(book.scans[2].extra_turns == 2);
    right->click();
    right->click();
    right->click();
    CHECK(book.scans[2].extra_turns == 1 && marks_in(rendered_page(book, 2), long_w, long_h) == 4);
    // Turn This Scan 180 Degrees on top of the quarter turn: upside down, and back.
    half->click();
    CHECK(book.scans[2].extra_turns == 3);
    const QImage upside_down = rendered_page(book, 2);
    CHECK(marks_in(upside_down, long_w, long_h) == 0);  // every mark is on the opposite side
    CHECK(marks_in(patchy::test::ui::turned_half(upside_down), long_w, long_h) == 4);
    half->click();
    CHECK(book.scans[2].extra_turns == 1 && marks_in(rendered_page(book, 2), long_w, long_h) == 4);
    CHECK(same_scan(book.scans[0], first) && same_scan(book.scans[1], second));

    // Pages changed for that scan and back: its turn stays.
    dialog.select_scan_for_editing(2);
    pages->setCurrentIndex(0);
    CHECK(book.scans[2].page_mode == patchy::ui::BookScanMode::TwoPages && book.scans[2].extra_turns == 1);
    pages->setCurrentIndex(1);
    CHECK(book.scans[2].page_mode == patchy::ui::BookScanMode::OnePage && book.scans[2].extra_turns == 1);
    CHECK(close_to(book.scans[2].layout.spread.height / kDpi, kLongH, 0.05));
    dialog.back_to_next_pages();

    // The book's own turn. Half a turn keeps every box, the turned scan's too; back again
    // gives the same boxes.
    const patchy::SpreadLayout before_turn = book.scans[2].layout;
    up->setCurrentIndex(3);  // Left
    CHECK(book.up_turns == 1 && book.scans[2].extra_turns == 1);
    CHECK(close_to(book.scans[2].layout.spread.center_x, kBedW - before_turn.spread.center_x, 1e-6) &&
          close_to(book.scans[2].layout.spread.center_y, kBedH - before_turn.spread.center_y, 1e-6));
    up->setCurrentIndex(1);  // Right
    CHECK(book.up_turns == 3 && same_layout(book.scans[2].layout, before_turn));
    // A quarter turn of the book finds every scan again; the scan keeps its own turn.
    up->setCurrentIndex(0);  // Up
    CHECK(book.up_turns == 0 && book.scans[2].extra_turns == 1);
    CHECK(close_to(book.scans[2].layout.spread.width / kDpi, kLongH, 0.05));
    up->setCurrentIndex(1);  // Right
    CHECK(book.up_turns == 3 && book.scans[2].extra_turns == 1);
    CHECK(close_to(book.scans[2].layout.spread.height / kDpi, kLongH, 0.05));
    CHECK(marks_in(rendered_page(book, 2), long_w, long_h) == 4);

    // Rescan This Scan: the page lies along the long side again, so the turn is kept.
    dialog.select_scan_for_editing(2);
    dialog.rescan_selected();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 3 && book.scans[2].extra_turns == 1);
    CHECK(close_to(book.scans[2].layout.spread.center_x, 620.0, 6.0) && close_to(book.scans[2].layout.spread.center_y, 880.0, 6.0));
    CHECK(close_to(book.scans[2].layout.spread.height / kDpi, kLongH, 0.05));
    CHECK(marks_in(rendered_page(book, 2), long_w, long_h) == 4);
    dialog.back_to_next_pages();

    // Detection off: the next small page takes the box of the small page before it, not
    // the turned scan's, which lies the other way.
    dialog.set_detect_each_scan(false);
    if (!scan_next(dialog, 4)) {
      return;
    }
    CHECK(book.scans[3].extra_turns == 0 && !book.scans[3].user_edited);
    CHECK(same_layout(book.scans[3].layout, book.scans[1].layout));
    // And the turned scan, scanned again, keeps its own boxes and its turn.
    const patchy::SpreadLayout own = book.scans[2].layout;
    dialog.select_scan_for_editing(2);
    dialog.rescan_selected();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans[2].extra_turns == 1 && same_layout(book.scans[2].layout, own));
    CHECK(status->text() == QStringLiteral("Scan 3 was scanned again. Its boxes were kept."));
    dialog.back_to_next_pages();
    turned_scan = book.scans[2];
    saved_json = read_bytes(QDir(project).filePath(QStringLiteral("book.json")));
    dialog.reject();
  }
  // book.json holds the turn in the key it always had.
  CHECK(saved_json.contains("\"turns\": 1"));
  {
    // The book continued on another day: the turn and the box are as they were, and the
    // PDF holds the long page whole on pages of one size.
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", "unused.png");
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    const auto& book = dialog.project();
    CHECK(book.scans.size() == 4 && dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
    if (book.scans.size() != 4) {
      return;
    }
    CHECK(same_scan(book.scans[2], turned_scan) && book.up_turns == 3);
    CHECK(marks_in(rendered_page(book, 2), long_w, long_h) == 4);
    dialog.finish_scanning();
    CHECK(dialog.export_pdf(pdf_path, false));
    dialog.reject();
  }
  const QStringList boxes = media_boxes(read_bytes(pdf_path));
  CHECK(boxes.size() == 4 && QSet<QString>(boxes.begin(), boxes.end()).size() == 1);
  if (!boxes.isEmpty()) {
    const QStringList numbers = boxes.front().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    CHECK(numbers.size() == 4 && close_to(numbers[3].toDouble(), kLongH * 72.0, 4.0) &&
          close_to(numbers[2].toDouble(), kSmallW * 72.0, 4.0));
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(run_script(window, QStringLiteral("var pages = app.buildBookPdf(%1, %2); if (pages !== 4) throw new "
                                            "Error('pages ' + pages); console.log('book-turn-ok');")
                                 .arg(json_string(project), json_string(script_pdf))));
    CHECK(backlog_contains(window, QStringLiteral("book-turn-ok")));
  }
  CHECK(media_boxes(read_bytes(script_pdf)) == boxes);
}

// True when `widget` is shown and lies wholly inside `window`.
bool shown_inside(const QWidget* widget, const QWidget& window) {
  if (widget == nullptr || !widget->isVisible()) {
    return false;
  }
  return window.rect().contains(QRect(widget->mapTo(&window, QPoint(0, 0)), widget->size()));
}

// Two pages per scan with a cover scan: Scan area can be changed in the scanning step, for
// the next scans and for a rescan, and the scans already made keep theirs. Each scan keeps
// the area it was asked with (book.json), boxes are only taken over between scans of the
// same area, and the edge warning says what a rescan can gain: Whole glass after a book
// area scan, the other way of laying the page after a whole glass scan.
void ui_book_scan_scan_area_while_scanning() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_area_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_area_project")) + QStringLiteral("/book");
  const patchy::OrientedBox book_box{900.0, 600.0, 720.0, 480.0, 0.0};
  const QString normal = write_spread_scan(inputs, QStringLiteral("normal.png"), 1800, 1200, book_box, 60);
  // 4 x 2.53 inches: wider than the book area the cover gave.
  const QString wide = write_spread_scan(inputs, QStringLiteral("wide.png"), 1800, 1200, {900.0, 600.0, 1200.0, 760.0, 0.0}, 90);
  // A spread that runs off the bottom of the glass.
  const QString off_glass =
      write_spread_scan(inputs, QStringLiteral("off-glass.png"), 1800, 1200, {900.0, 1000.0, 1080.0, 720.0, 0.0}, 120);
  const QStringList files{write_cover_scan(inputs, QStringLiteral("cover.png"), 1800, 1200, book_box),
                          normal,  // A: the book area
                          wide,    // B: the book area cuts it
                          wide,    // B again, as the whole glass
                          write_spread_scan(inputs, QStringLiteral("c.png"), 1800, 1200, {880.0, 610.0, 720.0, 480.0, 0.0}, 150),
                          off_glass,  // D: the whole glass, and still cut
                          normal,     // E: the book area, detection off
                          normal,     // F: the whole glass, detection off
                          normal};    // G: the book area after the cover's outline moved
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry_preference = manager.preference();
  QByteArray saved_json;
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project, true)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* area = dialog.findChild<QComboBox*>(QStringLiteral("bookScanScanningAreaCombo"));
    auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
    auto* warning = dialog.findChild<QLabel*>(QStringLiteral("bookScanEdgeWarning"));
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    const bool found = area != nullptr && pages != nullptr && warning != nullptr && editor != nullptr && strip != nullptr;
    CHECK(found && book.scan_book_area && book.book_area_inches.has_value());
    if (!found || !book.book_area_inches) {
      return;
    }
    const QRectF book_area = *book.book_area_inches;
    const QSize area_size(static_cast<int>(std::lround(book_area.width() * kDpi)),
                          static_cast<int>(std::lround(book_area.height() * kDpi)));
    CHECK(area_size.width() < 1800 && area_size.height() < 1200);
    // Offered for two pages per scan, and it starts as the cover step left it.
    CHECK(!area->isHidden() && area->currentIndex() == 0);
    // One page per scan is always the whole glass: no choice.
    pages->setCurrentIndex(1);
    CHECK(area->isHidden());
    pages->setCurrentIndex(0);
    CHECK(!area->isHidden() && area->currentIndex() == 0);

    // A, as the book area.
    if (!scan_next(dialog, 1)) {
      return;
    }
    CHECK(scan_file_size(book, book.scans[0]) == area_size && book.scans[0].area == patchy::ui::BookScanArea::Book);
    CHECK(close_to(book.scans[0].area_inches.x(), book_area.x(), 1e-9) && warning->isHidden());
    // B is wider than the book area: cut at capture, and the step offers Whole glass.
    if (!scan_next(dialog, 2)) {
      return;
    }
    CHECK(scan_file_size(book, book.scans[1]) == area_size && !warning->isHidden());
    CHECK(warning->text() ==
          QStringLiteral("The book may reach past the scanned area. Rescan with Whole glass if a page is cut off."));
    const patchy::ui::BookScanEntry first = book.scans[0];

    // Rescan This Scan as the whole glass. Scan area shows that scan's own area first.
    dialog.select_scan_for_editing(1);
    QApplication::processEvents();
    CHECK(!area->isHidden() && area->currentIndex() == 0);
    area->setCurrentIndex(1);
    CHECK(book.scan_book_area);  // the next scans' setting is not this one
    // The added rows leave the box editor its room. On macOS the window takes the taller
    // size they need one event loop turn later, so wait for it.
    const auto editor_has_room = [&] { return editor->width() >= 360 && editor->height() >= 260 && strip->height() == 150; };
    if (!patchy::test::ui::process_events_until(editor_has_room)) {
      patchy::test::report_failure("box editor " + std::to_string(editor->width()) + "x" + std::to_string(editor->height()) +
                                   ", page strip height " + std::to_string(strip->height()) + ", window " +
                                   std::to_string(dialog.width()) + "x" + std::to_string(dialog.height()));
    }
    patchy::test::ui::save_widget_artifact("ui_book_scan_area_dark", dialog);
    CHECK(shown_inside(area, dialog) && shown_inside(warning, dialog) && shown_inside(strip, dialog));
    for (const char* name : {"bookScanTurnLeftButton", "bookScanTurnRightButton", "bookScanRotateSpreadButton",
                             "bookScanDetectCheck", "bookScanBeepCheck", "bookScanBindingMarginSpin", "bookScanUseCombo",
                             "bookScanRescanButton", "bookScanScanButton"}) {
      CHECK(shown_inside(dialog.findChild<QWidget*>(QString::fromLatin1(name)), dialog));
    }
    manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
    patchy::ui::rebuild_themed_styles_in(dialog);
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("ui_book_scan_area_light", dialog);
    manager.set_preference(entry_preference, /*persist=*/false);
    patchy::ui::rebuild_themed_styles_in(dialog);
    QApplication::processEvents();
    dialog.rescan_selected();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 2);
    CHECK(scan_file_size(book, book.scans[1]) == QSize(1800, 1200) && book.scans[1].area == patchy::ui::BookScanArea::Glass);
    CHECK(close_to(book.scans[1].layout.spread.width / kDpi, 4.0, 0.06) && warning->isHidden());
    CHECK(same_scan(book.scans[0], first) && scan_file_size(book, book.scans[0]) == area_size);
    // Highlighted again, it shows its own area now: the whole glass.
    CHECK(area->currentIndex() == 1);
    dialog.back_to_next_pages();
    CHECK(area->currentIndex() == 0 && book.scan_book_area);

    // The whole glass for the next scans.
    area->setCurrentIndex(1);
    CHECK(!book.scan_book_area);
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(scan_file_size(book, book.scans[2]) == QSize(1800, 1200) && book.scans[2].area == patchy::ui::BookScanArea::Glass);
    CHECK(warning->isHidden() && same_scan(book.scans[0], first));
    // D runs off the glass: the whole glass was scanned, so Whole glass is not the advice.
    if (!scan_next(dialog, 4)) {
      return;
    }
    CHECK(!warning->isHidden());
    CHECK(warning->text().startsWith(QStringLiteral("The page reaches the edge of the glass.")));
    CHECK(!warning->text().contains(QStringLiteral("Whole glass")));

    // Detection off: a scan takes boxes only from a scan of its own area.
    dialog.set_detect_each_scan(false);
    area->setCurrentIndex(0);
    if (!scan_next(dialog, 5)) {
      return;
    }
    CHECK(book.scans[4].area == patchy::ui::BookScanArea::Book && scan_file_size(book, book.scans[4]) == area_size);
    CHECK(same_layout(book.scans[4].layout, book.scans[0].layout) && !book.scans[4].user_edited);
    area->setCurrentIndex(1);
    if (!scan_next(dialog, 6)) {
      return;
    }
    CHECK(book.scans[5].area == patchy::ui::BookScanArea::Glass);
    CHECK(same_layout(book.scans[5].layout, book.scans[3].layout));
    // The cover's outline moved: the book area has another origin, so a book area scan
    // made now takes no box from the book area scans before it and is detected.
    dialog.select_cover_for_editing();
    QApplication::processEvents();
    const patchy::OrientedBox outline = book.cover->layout.outline;
    drag_from(*editor, QSize(1800, 1200), box_point(outline, -outline.width / 4.0, 0.0), {60.0, 0.0});
    CHECK(close_to(book.cover->layout.outline.center_x, outline.center_x + 60.0, 8.0));
    CHECK(book.book_area_inches.has_value() && book.book_area_inches->x() > book_area.x() + 0.1);
    dialog.back_to_next_pages();
    area->setCurrentIndex(0);
    if (!scan_next(dialog, 7)) {
      return;
    }
    CHECK(book.scans[6].area == patchy::ui::BookScanArea::Book &&
          close_to(book.scans[6].area_inches.x(), book.book_area_inches->x(), 1e-9));
    CHECK(!same_layout(book.scans[6].layout, book.scans[4].layout) && !book.scans[6].user_edited);
    // Found where the book lies in that scan: 60 pixels further left than in scan 1.
    CHECK(close_to(book.scans[6].layout.spread.center_x, book.scans[0].layout.spread.center_x - 60.0, 10.0));
    CHECK(close_to(book.scans[6].layout.gutter, 0.5, 0.02));
    saved_json = read_bytes(QDir(project).filePath(QStringLiteral("book.json")));
    dialog.reject();
  }
  // book.json: each scan with its area, the book area scans with their rectangle.
  CHECK(saved_json.count("\"area\": \"book\"") == 3 && saved_json.count("\"area\": \"glass\"") == 4);
  CHECK(saved_json.count("\"areaInches\"") == 4);  // three scans and the book's own capture area
  const auto saved = patchy::ui::book_project_from_json(saved_json, nullptr);
  CHECK(saved.has_value() && saved->scans.size() == 7);
  if (saved && saved->scans.size() == 7) {
    CHECK(saved->scans[0].area == patchy::ui::BookScanArea::Book && saved->scans[1].area == patchy::ui::BookScanArea::Glass);
    CHECK(saved->scans[0].area_inches.width() > 3.0 && saved->scans[6].area_inches.x() > saved->scans[0].area_inches.x());
  }
  // A book saved before scans kept their area: it opens, its scans do not know theirs, and
  // saving it again adds nothing.
  QJsonObject root = QJsonDocument::fromJson(saved_json).object();
  QJsonArray scans = root.value(QStringLiteral("scans")).toArray();
  for (qsizetype i = 0; i < scans.size(); ++i) {
    QJsonObject scan = scans[i].toObject();
    scan.remove(QStringLiteral("area"));
    scan.remove(QStringLiteral("areaInches"));
    scans[i] = scan;
  }
  root[QStringLiteral("scans")] = scans;
  const auto older = patchy::ui::book_project_from_json(QJsonDocument(root).toJson(), nullptr);
  CHECK(older.has_value() && older->scans.size() == 7);
  if (older && saved && older->scans.size() == 7) {
    for (std::size_t i = 0; i < 7; ++i) {
      CHECK(older->scans[i].area == patchy::ui::BookScanArea::Unknown);
      CHECK(same_layout(older->scans[i].layout, saved->scans[i].layout));
    }
    CHECK(!patchy::ui::book_project_json(*older).contains("\"area\":"));
    const auto size = patchy::ui::resolved_page_size(*older);
    CHECK(close_to(size.width, patchy::ui::resolved_page_size(*saved).width, 1e-9) && size.height > 0.0);
  }
}

// With "Detect the pages on each scan" on, a clearly larger and a much smaller page each
// get their own box. Two pages per scan keep the rule that guards white pages on a white
// lid: a spread under half of the one before it keeps the earlier box, unless the book
// has shown a spread of that size (so going back to the normal size after a larger spread
// works), and the box stays editable.
void ui_book_scan_detects_larger_and_smaller_pages() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_detect_sizes_inputs"));
  {
    // One page per scan: normal, larger, much smaller, normal.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_detect_pages_project")) + QStringLiteral("/book");
    const QStringList files{
        write_page_scan(inputs, QStringLiteral("p-normal.png"), kBedW, kBedH, kSmallW, kSmallH, 600.0, 800.0, 90),
        write_page_scan(inputs, QStringLiteral("p-larger.png"), kBedW, kBedH, 3.0, 4.4, 620.0, 900.0, 120),
        write_page_scan(inputs, QStringLiteral("p-smaller.png"), kBedW, kBedH, 1.0, 1.5, 500.0, 700.0, 150),
        write_page_scan(inputs, QStringLiteral("p-normal-2.png"), kBedW, kBedH, kSmallW, kSmallH, 640.0, 820.0, 180)};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project, true)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    for (std::size_t i = 1; i <= 4; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    const double widths[] = {kSmallW, 3.0, 1.0, kSmallW};
    const double heights[] = {kSmallH, 4.4, 1.5, kSmallH};
    const double centers[] = {600.0, 620.0, 500.0, 640.0};
    for (std::size_t i = 0; i < 4; ++i) {
      const auto& box = book.scans[i].layout.spread;
      CHECK(close_to(box.width / kDpi, widths[i], 0.05) && close_to(box.height / kDpi, heights[i], 0.05));
      CHECK(close_to(box.center_x, centers[i], 6.0) && !book.scans[i].user_edited);
    }
    // The book's page is the larger page; the smallest keeps its size in the middle of it.
    const auto size = patchy::ui::resolved_page_size(book);
    CHECK(close_to(size.width, 3.0, 0.05) && close_to(size.height, 4.4, 0.05));
    CHECK(marks_in(rendered_page(book, 1), 3.0 * kDpi, 4.4 * kDpi) == 4);
    CHECK(marks_in(rendered_page(book, 2), 1.0 * kDpi, 1.5 * kDpi) == 4);
    dialog.reject();
  }
  {
    // Two pages per scan, the whole glass each time.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_detect_spreads_project")) + QStringLiteral("/book");
    const patchy::OrientedBox normal{900.0, 600.0, 720.0, 480.0, 0.0};
    const patchy::OrientedBox larger{900.0, 600.0, 1080.0, 720.0, 0.0};
    const patchy::OrientedBox tiny{860.0, 580.0, 360.0, 240.0, 0.0};
    const QStringList files{write_cover_scan(inputs, QStringLiteral("s-cover.png"), 1800, 1200, normal),
                            write_spread_scan(inputs, QStringLiteral("s-normal.png"), 1800, 1200, normal, 60),
                            write_spread_scan(inputs, QStringLiteral("s-larger.png"), 1800, 1200, larger, 90),
                            write_spread_scan(inputs, QStringLiteral("s-normal-2.png"), 1800, 1200,
                                              {880.0, 610.0, 720.0, 480.0, 0.0}, 120),
                            write_spread_scan(inputs, QStringLiteral("s-tiny.png"), 1800, 1200, tiny, 150),
                            write_spread_scan(inputs, QStringLiteral("s-tiny-2.png"), 1800, 1200,
                                              {900.0, 620.0, 360.0, 240.0, 0.0}, 180)};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project, false)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    CHECK(editor != nullptr);
    if (editor == nullptr || !scan_next(dialog, 1) || !scan_next(dialog, 2) || !scan_next(dialog, 3)) {
      return;
    }
    // The larger spread has its own box.
    CHECK(close_to(book.scans[1].layout.spread.width, 1080.0, 8.0) && close_to(book.scans[1].layout.spread.height, 720.0, 8.0));
    // Back to the normal size: under half of the larger spread, but a size the book has
    // shown, so it has its own box too, where it lies.
    CHECK(close_to(book.scans[2].layout.spread.width, 720.0, 8.0) && close_to(book.scans[2].layout.spread.height, 480.0, 8.0));
    CHECK(close_to(book.scans[2].layout.spread.center_x, 880.0, 6.0) && close_to(book.scans[2].layout.gutter, 0.5, 0.02));
    // A spread of a size the book has not shown, a quarter of the one before: it could be
    // a part of a white page, so the earlier box is kept. It is this scan's box to edit.
    if (!scan_next(dialog, 4)) {
      return;
    }
    CHECK(same_box(book.scans[3].layout.spread, book.scans[2].layout.spread) && !book.scans[3].user_edited);
    const QSize scan_size = upright_size(book, book.scans[3]);
    const patchy::OrientedBox kept = book.scans[3].layout.spread;
    // The user drags the box onto the small spread: its four edges, one after the other.
    const auto edge_to = [&](Mark edge, double target) {
      const patchy::OrientedBox now = book.scans[3].layout.spread;
      const QPointF from = edge_point(now, edge, 0.25);
      const bool horizontal = edge == Mark::Left || edge == Mark::Right;
      drag_from(*editor, scan_size, from, horizontal ? QPointF(target - from.x(), 0.0) : QPointF(0.0, target - from.y()));
    };
    edge_to(Mark::Left, tiny.center_x - tiny.width / 2.0);
    edge_to(Mark::Right, tiny.center_x + tiny.width / 2.0);
    edge_to(Mark::Top, tiny.center_y - tiny.height / 2.0);
    edge_to(Mark::Bottom, tiny.center_y + tiny.height / 2.0);
    CHECK(book.scans[3].user_edited && !same_box(book.scans[3].layout.spread, kept));
    CHECK(close_to(book.scans[3].layout.spread.width, 360.0, 10.0) && close_to(book.scans[3].layout.spread.height, 240.0, 10.0));
    // The next spread of that size is one the book has shown now: its own box.
    if (!scan_next(dialog, 5)) {
      return;
    }
    CHECK(close_to(book.scans[4].layout.spread.width, 360.0, 8.0) && close_to(book.scans[4].layout.spread.height, 240.0, 8.0));
    CHECK(close_to(book.scans[4].layout.spread.center_x, 900.0, 6.0) && close_to(book.scans[4].layout.spread.center_y, 620.0, 6.0));
    CHECK(!book.scans[4].user_edited);
    dialog.reject();
  }
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_page_size_ui_tests() {
  return {
      {"ui_book_scan_larger_page_grows_the_book", ui_book_scan_larger_page_grows_the_book},
      {"ui_book_scan_page_size_policies_name_cut_pages", ui_book_scan_page_size_policies_name_cut_pages},
      {"ui_book_scan_spreads_grow_as_a_whole", ui_book_scan_spreads_grow_as_a_whole},
      {"ui_book_scan_box_editor_shows_the_whole_box", ui_book_scan_box_editor_shows_the_whole_box},
      {"ui_book_scan_quarter_turn_one_scan", ui_book_scan_quarter_turn_one_scan},
      {"ui_book_scan_scan_area_while_scanning", ui_book_scan_scan_area_while_scanning},
      {"ui_book_scan_detects_larger_and_smaller_pages", ui_book_scan_detects_larger_and_smaller_pages},
  };
}
