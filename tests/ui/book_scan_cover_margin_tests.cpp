// Scan a Book to PDF, the binding margin of a cover scanned in one piece
// (docs/book-scan-binding-margin.md): a strip next to each spine line is left out of the front
// cover and of the back cover. It is the cover's own length, set in the cover step and in the
// scanning step while the cover is shown, and never the pages' binding margin. Driven
// offscreen through the test scanner (PATCHY_FAKE_BOOK_SCANNER) with a synthetic cover only:
// a colored band lies next to each side of the spine, inside the strip the margin leaves
// out, and another colored band just past it, which the cover page must keep.
#include "core/book_scan.hpp"
#include "formats/pdf_file.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_pdf_export.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_qss.hpp"
#include "scripting_test_support.hpp"
#include "spin_button_checks.hpp"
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
#include <QFormLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTest>
#include <QtGlobal>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using patchy::test::ui::process_events_until;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::test::ui::show_window;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kDpi = 300;
// The glass: 6 x 4 inches at 300 dpi.
constexpr int kBedW = 1800;
constexpr int kBedH = 1200;
// The open book's outside: 4.4 x 3.0 inches, a spine 0.2 inch wide in its middle.
constexpr double kBookW = 1320.0;
constexpr double kBookH = 900.0;
constexpr double kSpineLeft = 630.0;
constexpr double kSpineRight = 690.0;
// Next to each side of the spine (pixels from that spine edge, outward): a band the margin
// leaves out, and past it a band the cover keeps. The margin of these tests is about 60
// pixels (5 mm, or 0.2 inch), so its outer edge lies between the two.
constexpr double kStripBandFrom = 10.0;
constexpr double kStripBandTo = 48.0;
constexpr double kKeptBandFrom = 70.0;
constexpr double kKeptBandTo = 84.0;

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

QString json_string(const QString& text) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact)).chopped(1).mid(1);
}

void wait_for_scan(patchy::ui::BookScanDialog& dialog) {
  CHECK(process_events_until([&dialog] { return !dialog.scan_in_progress(); }, 10000));
}

bool close_to(double a, double b, double tolerance) {
  return std::abs(a - b) <= tolerance;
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

// A point of a box given in its own axes (from its center), in upright scan pixels.
QPointF box_point(const patchy::OrientedBox& box, double local_x, double local_y) {
  const double radians = box.angle_degrees * kPi / 180.0;
  const double c = std::cos(radians);
  const double s = std::sin(radians);
  return {box.center_x + local_x * c - local_y * s, box.center_y + local_x * s + local_y * c};
}

// The four bands of the test cover, by the spine edge they lie next to.
enum class Band { LeftStrip, LeftKept, RightStrip, RightKept };

QColor band_color(Band band) {
  switch (band) {
    case Band::LeftStrip:
      return QColor(225, 40, 40);  // red
    case Band::LeftKept:
      return QColor(30, 175, 60);  // green
    case Band::RightStrip:
      return QColor(215, 40, 215);  // magenta
    case Band::RightKept:
      break;
  }
  return QColor(235, 205, 40);  // yellow
}

bool is_band(QRgb pixel, Band band) {
  const int r = qRed(pixel);
  const int g = qGreen(pixel);
  const int b = qBlue(pixel);
  switch (band) {
    case Band::LeftStrip:
      return r > 170 && g < 100 && b < 100;
    case Band::LeftKept:
      return g > 140 && r < 100 && b < 110;
    case Band::RightStrip:
      return r > 170 && b > 170 && g < 100;
    case Band::RightKept:
      break;
  }
  return r > 180 && g > 160 && b < 100;
}

// The outside of an open book on the dark glass: the back cover, the spine and the front
// cover side by side, each its own color, with a title plate on the right cover and a label
// on the left one. The four bands run down the middle three fifths of the height.
void draw_cover(QImage& image, const patchy::OrientedBox& book) {
  const double sx = book.width / kBookW;
  const double sy = book.height / kBookH;
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(book, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      lx /= sx;
      ly /= sy;
      QColor color = lx < kSpineLeft ? QColor(38, 84, 96) : lx < kSpineRight ? QColor(96, 104, 150) : QColor(44, 62, 138);
      // The title plate with three lines of "text", and the label on the other cover.
      if (lx > 860.0 && lx < 1220.0 && ly > 110.0 && ly < 250.0) {
        color = QColor(232, 226, 204);
        if (lx > 900.0 && lx < 1180.0 && static_cast<int>(ly - 130.0) % 36 < 12 && ly > 130.0 && ly < 230.0) {
          color = QColor(50, 50, 60);
        }
      }
      if (lx > 120.0 && lx < 420.0 && ly > 700.0 && ly < 780.0) {
        color = QColor(210, 214, 220);
      }
      if (ly > kBookH * 0.2 && ly < kBookH * 0.8) {
        const double left = kSpineLeft - lx;    // outward from the left spine edge
        const double right = lx - kSpineRight;  // outward from the right spine edge
        if (left >= kStripBandFrom && left < kStripBandTo) {
          color = band_color(Band::LeftStrip);
        } else if (left >= kKeptBandFrom && left < kKeptBandTo) {
          color = band_color(Band::LeftKept);
        } else if (right >= kStripBandFrom && right < kStripBandTo) {
          color = band_color(Band::RightStrip);
        } else if (right >= kKeptBandFrom && right < kKeptBandTo) {
          color = band_color(Band::RightKept);
        }
      }
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
}

QString write_cover(const QString& folder, const QString& name, const patchy::OrientedBox& book) {
  QImage image(kBedW, kBedH, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  draw_cover(image, book);
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// The open book's inside: two pages with a fold shadow and text lines, as large as the cover.
QString write_spread(const QString& folder, const QString& name, int id_value) {
  QImage image(kBedW, kBedH, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  const patchy::OrientedBox book{kBedW / 2.0, kBedH / 2.0, kBookW, kBookH, 0.0};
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
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// How many columns of a picture hold the band's color somewhere in its middle rows.
int band_columns(const QImage& image, Band band) {
  if (image.isNull()) {
    return 0;
  }
  const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
  int columns = 0;
  for (int x = 0; x < rgb.width(); ++x) {
    for (int y = rgb.height() * 35 / 100; y < rgb.height() * 65 / 100; ++y) {
      if (is_band(rgb.pixel(x, y), band)) {
        ++columns;
        break;
      }
    }
  }
  return columns;
}

// How many columns of a rendered page hold something of the scan (not white) in its middle rows.
int ink_columns(const QImage& image) {
  if (image.isNull()) {
    return 0;
  }
  const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
  int columns = 0;
  for (int x = 0; x < rgb.width(); ++x) {
    for (int y = rgb.height() * 45 / 100; y < rgb.height() * 55 / 100; ++y) {
      if (qGray(rgb.pixel(x, y)) < 250) {
        ++columns;
        break;
      }
    }
  }
  return columns;
}

bool all_white(const QImage& image) {
  if (image.isNull()) {
    return false;
  }
  const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
  for (int y = 0; y < rgb.height(); ++y) {
    for (int x = 0; x < rgb.width(); ++x) {
      if (qGray(rgb.pixel(x, y)) < 250) {
        return false;
      }
    }
  }
  return true;
}

// The front or the back cover as the book writes it at `size`, at the scan's resolution.
QImage cover_page(const patchy::ui::BookProject& book, bool front, const patchy::BookPageSize& size, int dpi = 0) {
  const patchy::ui::BookPageRef page{front ? patchy::ui::BookPageRef::Kind::FrontCover : patchy::ui::BookPageRef::Kind::BackCover,
                                     -1, patchy::BookPageSide::Left, 0};
  patchy::ui::BookScanCache cache(book);
  return patchy::ui::book_image_from_pixels(patchy::ui::render_book_page(book, page, size, dpi, cache, false));
}

QImage cover_page(const patchy::ui::BookProject& book, bool front) {
  return cover_page(book, front, patchy::ui::resolved_page_size(book));
}

// No band the margin leaves out is on either cover page, and each page keeps its band just
// past the strip whole. `left_front` says which half the front cover is.
bool strips_left_out(const QImage& front, const QImage& back, bool left_front = false) {
  const QImage& left = left_front ? front : back;
  const QImage& right = left_front ? back : front;
  const int kept = static_cast<int>(kKeptBandTo - kKeptBandFrom);
  return band_columns(left, Band::LeftStrip) == 0 && band_columns(left, Band::RightStrip) == 0 &&
         band_columns(right, Band::LeftStrip) == 0 && band_columns(right, Band::RightStrip) == 0 &&
         band_columns(left, Band::LeftKept) >= kept - 2 && band_columns(right, Band::RightKept) >= kept - 2;
}

// Without a margin each cover page ends at its spine line: the strip band is on it.
bool strips_shown(const QImage& front, const QImage& back, bool left_front = false) {
  const QImage& left = left_front ? front : back;
  const QImage& right = left_front ? back : front;
  const int strip = static_cast<int>(kStripBandTo - kStripBandFrom);
  return band_columns(left, Band::LeftStrip) >= strip - 2 && band_columns(right, Band::RightStrip) >= strip - 2;
}

// The margin's value for a spin box in the locale's unit, and the inches it means.
struct MarginValue {
  double shown;
  double inches;
};
MarginValue margin_value(double millimeters, double inches) {
  const bool metric = QLocale().measurementSystem() == QLocale::MetricSystem;
  return metric ? MarginValue{millimeters, millimeters / 25.4} : MarginValue{inches, inches};
}

// Where a point of the upright scan lies in the box editor.
QPoint editor_point(const QWidget& preview, QPointF scan_point) {
  return (preview.property("bookScanViewOrigin").toPointF() + scan_point * preview.property("bookScanViewScale").toDouble())
      .toPoint();
}

// Where a fraction across the outline's width lies in the box editor, a quarter of the
// height above the middle (clear of the names drawn over the two covers).
QPoint outline_point(const QWidget& preview, const patchy::OrientedBox& outline, double fraction) {
  return editor_point(preview, box_point(outline, (fraction - 0.5) * outline.width, -outline.height / 4.0));
}

// Drags one spine line with the mouse from `from` to `to` (fractions of the outline's width).
void drag_spine_line(QWidget& preview, const patchy::OrientedBox& outline, double from, double to) {
  const QPoint press = outline_point(preview, outline, from);
  const QPoint release = outline_point(preview, outline, to);
  QTest::mousePress(&preview, Qt::LeftButton, Qt::NoModifier, press);
  QTest::mouseMove(&preview, (press + release) / 2);
  QTest::mouseMove(&preview, release);
  QTest::mouseRelease(&preview, Qt::LeftButton, Qt::NoModifier, release);
  QApplication::processEvents();
}

// Drags the two spine lines of the cover shown onto the spine's edges. The lines land within
// a few scan pixels of them (the mouse moves in whole widget pixels).
bool spine_lines_onto_spine(QWidget& preview, const patchy::ui::BookProject& book) {
  if (!book.cover) {
    return false;
  }
  drag_spine_line(preview, book.cover->layout.outline, book.cover->layout.spine_left, kSpineLeft / kBookW);
  drag_spine_line(preview, book.cover->layout.outline, book.cover->layout.spine_right, kSpineRight / kBookW);
  const double width = book.cover->layout.outline.width;
  return close_to(book.cover->layout.spine_left * width, kSpineLeft / kBookW * width, 6.0) &&
         close_to(book.cover->layout.spine_right * width, kSpineRight / kBookW * width, 6.0);
}

// The gray of the box editor's picture at a fraction across the outline's width.
int editor_gray(QWidget& preview, const patchy::OrientedBox& outline, double fraction) {
  return qGray(preview.grab().toImage().pixel(outline_point(preview, outline, fraction)));
}

// The middle of each strip the margin leaves out, as fractions of the outline's width.
struct StripFractions {
  double left;
  double right;
};
StripFractions strip_middles(const patchy::ui::BookCover& cover, double margin_inches) {
  const double half = margin_inches * cover.dpi / cover.layout.outline.width / 2.0;
  return {cover.layout.spine_left - half, cover.layout.spine_right + half};
}

// True when `widget` is shown and lies wholly inside `window`.
bool shown_inside(const QWidget* widget, const QWidget& window) {
  if (widget == nullptr || !widget->isVisible()) {
    return false;
  }
  return window.rect().contains(QRect(widget->mapTo(&window, QPoint(0, 0)), widget->size()));
}

// The label a form shows beside `field`.
QWidget* row_label(const QWidget& window, QWidget* field) {
  for (auto* form : window.findChildren<QFormLayout*>()) {
    if (QWidget* label = form->labelForField(field)) {
      return label;
    }
  }
  return nullptr;
}

// Types a length into a margin box and leaves it there: no Enter, no change of focus.
void type_into(QDoubleSpinBox& spin, double value) {
  auto* edit = spin.findChild<QLineEdit*>();
  CHECK(edit != nullptr);
  if (edit == nullptr) {
    return;
  }
  edit->selectAll();
  QTest::keyClicks(edit, QLocale().toString(value, 'f', spin.decimals()));
  QApplication::processEvents();
}

// A plain mouse click on a page of the scanning step's strip.
void click_strip(QListWidget& strip, int row) {
  strip.scrollToItem(strip.item(row));
  QApplication::processEvents();
  QTest::mouseClick(strip.viewport(), Qt::LeftButton, Qt::NoModifier, strip.visualItemRect(strip.item(row)).center());
  QApplication::processEvents();
}

// Each page's image of a book PDF: the stream as stored, and decoded.
struct PdfPages {
  std::vector<std::vector<std::uint8_t>> streams;
  std::vector<QImage> images;
};
PdfPages pdf_pages(const QString& path) {
  const QByteArray raw = read_bytes(path);
  const std::vector<std::uint8_t> bytes(raw.begin(), raw.end());
  PdfPages read;
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return read;
  }
  for (const auto& page : file->pages()) {
    read.streams.push_back(file->stream_data(file->get(file->get(page.resources, "XObject"), "Im0")).data);
    read.images.push_back(QImage::fromData(QByteArray(reinterpret_cast<const char*>(read.streams.back().data()),
                                                      static_cast<qsizetype>(read.streams.back().size()))));
  }
  return read;
}

// A new book with its cover scanned in one piece (the next test scanner image), at the
// cover step: the book upright, 300 dpi page scans of the whole glass, two pages per scan.
bool start_cover_step(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_cover_style(patchy::ui::BookCoverStyle::Spread);
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Cover Margin"));
  dialog.start_cover_scan();
  wait_for_scan(dialog);
  if (dialog.step() != patchy::ui::BookScanDialog::Step::Cover || !dialog.project().cover) {
    return false;
  }
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  if (auto* direction = dialog.findChild<QComboBox*>(QStringLiteral("bookScanDirectionCombo"))) {
    direction->setCurrentIndex(0);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* area = dialog.findChild<QComboBox*>(QStringLiteral("bookScanAreaCombo"))) {
    area->setCurrentIndex(1);
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
  }
  if (auto* covers = dialog.findChild<QCheckBox*>(QStringLiteral("bookScanCoversCheck"))) {
    covers->setChecked(true);
  }
  QApplication::processEvents();
  return dialog.project().cover.has_value() && close_to(dialog.project().cover->dpi, kDpi, 1e-9);
}

bool scan_next(patchy::ui::BookScanDialog& dialog, std::size_t expected) {
  dialog.start_page_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && dialog.project().scans.size() == expected);
  return dialog.project().scans.size() == expected;
}

const patchy::OrientedBox kStraightBook{kBedW / 2.0, kBedH / 2.0, kBookW, kBookH, 0.0};

// Saves the window in Dark and in Light.
void save_both_themes(patchy::ui::BookScanDialog& dialog, const char* dark_name, const char* light_name) {
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry = manager.preference();
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact(dark_name, dialog);
  manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact(light_name, dialog);
  manager.set_preference(entry, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QApplication::processEvents();
}

// The whole flow: the cover step's Binding margin leaves a strip next to each spine line out
// of both cover pages (the rendered pages, the strip, the review list and preview, the PDF
// and a script's PDF), the previews shade the strips, and the page size measured from the
// cover follows. The outline, the scan area and the bed notice do not change. In the
// scanning step the row is the cover's while the cover is shown and the pages' otherwise; a
// length typed into one and left there goes to its own value when the other is shown. The
// value is kept with the book and is not the next book's.
void ui_book_scan_cover_margin_leaves_the_strips_out() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("cover-margin.pdf"));
  const QString pdf_plain = QDir(inputs).filePath(QStringLiteral("cover-margin-none.pdf"));
  const QString pdf_script = QDir(inputs).filePath(QStringLiteral("cover-margin-script.pdf"));
  const QString cover_file = write_cover(inputs, QStringLiteral("cover.png"), kStraightBook);
  const QStringList files{cover_file, write_spread(inputs, QStringLiteral("a.png"), 60),
                          write_spread(inputs, QStringLiteral("b.png"), 90), cover_file};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  const MarginValue wanted = margin_value(5.0, 0.2);
  const MarginValue pages_wanted = margin_value(2.0, 0.08);
  const MarginValue typed_cover = margin_value(4.0, 0.16);
  const MarginValue typed_pages = margin_value(3.0, 0.12);
  double final_cover_margin = 0.0;
  double final_pages_margin = 0.0;
  QImage front_final;
  QImage back_final;
  patchy::BookPageSize fixed{};
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, project)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* cover_preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
    auto* size_label = dialog.findChild<QLabel*>(QStringLiteral("bookScanPageSizeLabel"));
    auto* notice = dialog.findChild<QLabel*>(QStringLiteral("bookScanModeNotice"));
    auto* pages_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    auto* scan_cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
    auto* scan_preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* pages_combo = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
    const bool found = cover_spin != nullptr && cover_preview != nullptr && size_label != nullptr && notice != nullptr &&
                       pages_spin != nullptr && scan_cover_spin != nullptr && scan_preview != nullptr &&
                       strip != nullptr && pages_combo != nullptr;
    CHECK(found);
    if (!found) {
      return;
    }
    const QString book_json = QDir(project).filePath(QStringLiteral("book.json"));

    // --- The cover step. A new book: the row is there, at 0, and nothing is left out.
    CHECK(shown_inside(cover_spin, dialog) && cover_spin->value() == 0.0 && book.cover_binding_margin == 0.0);
    CHECK(row_label(dialog, cover_spin) != nullptr);
    CHECK(cover_spin->toolTip().contains(QStringLiteral("spine line")) && cover_spin->toolTip() != pages_spin->toolTip());
    CHECK(!pages_spin->toolTip().contains(QStringLiteral("every scan of the book")));
    CHECK(spine_lines_onto_spine(*cover_preview, book));
    CHECK(!read_bytes(book_json).contains("coverBindingMargin"));
    const patchy::OrientedBox outline = book.cover->layout.outline;
    CHECK(close_to(outline.width, kBookW, 8.0) && close_to(outline.height, kBookH, 8.0));
    CHECK(book.book_area_inches.has_value());
    const QRectF area_before = book.book_area_inches.value_or(QRectF());
    const QString notice_before = notice->text();
    const QString label_before = size_label->text();
    const auto size_before = patchy::ui::book_cover_page_size(book);
    CHECK(size_before.has_value());
    if (!size_before) {
      return;
    }
    const QImage front_before = cover_page(book, true);
    const QImage back_before = cover_page(book, false);
    CHECK(strips_shown(front_before, back_before));
    patchy::test::ui::save_image_artifact("ui_book_scan_cover_margin_front_without", front_before);
    patchy::test::ui::save_image_artifact("ui_book_scan_cover_margin_back_without", back_before);
    const StripFractions strips = strip_middles(*book.cover, wanted.inches);
    const int left_gray_before = editor_gray(*cover_preview, outline, strips.left);
    const int right_gray_before = editor_gray(*cover_preview, outline, strips.right);
    const int kept_gray_before = editor_gray(*cover_preview, outline, 0.2);

    // The margin, typed into the row's box as the locale shows it.
    cover_spin->setValue(wanted.shown);
    QApplication::processEvents();
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9));
    // This book's alone: nothing is stored for the next book, and the pages' margin stays.
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("bookScan/coverBindingMargin")));
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("bookScan/bindingMargin")) && book.binding_margin == 0.0);
    CHECK(read_bytes(book_json).contains("\"coverBindingMargin\""));
    const auto saved = patchy::ui::load_book_project(project, nullptr);
    CHECK(saved.has_value() && close_to(saved->cover_binding_margin, wanted.inches, 1e-9) && saved->binding_margin == 0.0);
    // What was measured on the glass stays: the outline, the scan area, the notice about the bed.
    CHECK(book.cover->layout.outline == outline && book.book_area_inches.value_or(QRectF()) == area_before);
    CHECK(notice->text() == notice_before);
    // The page size from the cover leaves the strip out; the lines are where they were dragged.
    const auto size_after = patchy::ui::book_cover_page_size(book);
    CHECK(size_after.has_value() && close_to(size_after->width, size_before->width - wanted.inches, 1e-9));
    CHECK(size_after.has_value() && close_to(size_after->height, size_before->height, 1e-12));
    CHECK(size_label->text() != label_before);
    // The editor shades a strip outward of each spine line, and nothing else.
    CHECK(editor_gray(*cover_preview, outline, strips.left) < left_gray_before - 15);
    CHECK(editor_gray(*cover_preview, outline, strips.right) < right_gray_before - 15);
    CHECK(std::abs(editor_gray(*cover_preview, outline, 0.2) - kept_gray_before) < 4);
    const QImage front_after = cover_page(book, true);
    const QImage back_after = cover_page(book, false);
    CHECK(strips_left_out(front_after, back_after));
    CHECK(front_after.width() < front_before.width() && front_after.height() == front_before.height());
    CHECK(std::abs((front_before.width() - front_after.width()) - wanted.inches * kDpi) <= 1.0);
    patchy::test::ui::save_image_artifact("ui_book_scan_cover_margin_front_with", front_after);
    patchy::test::ui::save_image_artifact("ui_book_scan_cover_margin_back_with", back_after);
    save_both_themes(dialog, "ui_book_scan_cover_margin_cover_step_dark", "ui_book_scan_cover_margin_cover_step_light");
    CHECK(shown_inside(cover_spin, dialog) && shown_inside(size_label, dialog));
    CHECK(shown_inside(dialog.findChild<QWidget*>(QStringLiteral("bookScanStartPagesButton")), dialog));
    fixed = *size_after;

    // --- The scanning step. With the next pages shown the row is the pages'.
    dialog.start_page_scanning();
    QApplication::processEvents();
    if (!scan_next(dialog, 1) || !scan_next(dialog, 2)) {
      return;
    }
    CHECK(!pages_spin->isHidden() && pages_spin->value() == 0.0 && scan_cover_spin->isHidden());
    CHECK(strip->count() == 6);
    if (strip->count() != 6) {
      return;
    }
    const auto strip_icon = [strip](int row) { return strip->item(row)->icon().pixmap(64, 90).toImage(); };
    CHECK(band_columns(strip_icon(0), Band::RightStrip) == 0 && band_columns(strip_icon(5), Band::LeftStrip) == 0);
    // The cover shown: the cover's own box, with the cover's value, whatever Pages is set to.
    pages_combo->setCurrentIndex(1);
    click_strip(*strip, 0);
    CHECK(dialog.cover_selected());
    CHECK(shown_inside(scan_cover_spin, dialog) && pages_spin->isHidden());
    CHECK(close_to(scan_cover_spin->value(), wanted.shown, 1e-6));
    dialog.back_to_next_pages();
    pages_combo->setCurrentIndex(0);
    dialog.select_cover_for_editing();
    QApplication::processEvents();
    CHECK(shown_inside(scan_cover_spin, dialog) && pages_spin->isHidden());
    const QSize window_size = dialog.size();
    // Back to 0 and on again from here: the editor's strips and the strip's cover pages follow.
    scan_cover_spin->setValue(0.0);
    QApplication::processEvents();
    CHECK(book.cover_binding_margin == 0.0 && !read_bytes(book_json).contains("coverBindingMargin"));
    const int scan_left_before = editor_gray(*scan_preview, book.cover->layout.outline, strips.left);
    const int scan_right_before = editor_gray(*scan_preview, book.cover->layout.outline, strips.right);
    CHECK(band_columns(strip_icon(0), Band::RightStrip) > 0 && band_columns(strip_icon(5), Band::LeftStrip) > 0);
    scan_cover_spin->setValue(wanted.shown);
    QApplication::processEvents();
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9) && book.binding_margin == 0.0);
    CHECK(editor_gray(*scan_preview, book.cover->layout.outline, strips.left) < scan_left_before - 15);
    CHECK(editor_gray(*scan_preview, book.cover->layout.outline, strips.right) < scan_right_before - 15);
    CHECK(band_columns(strip_icon(0), Band::RightStrip) == 0 && band_columns(strip_icon(5), Band::LeftStrip) == 0);
    CHECK(dialog.size() == window_size);
    save_both_themes(dialog, "ui_book_scan_cover_margin_scanning_dark", "ui_book_scan_cover_margin_scanning_light");
    CHECK(shown_inside(scan_cover_spin, dialog) && shown_inside(strip, dialog));
    CHECK(shown_inside(dialog.findChild<QWidget*>(QStringLiteral("bookScanScanButton")), dialog));

    // --- The two margins do not reach each other.
    const QImage front_fixed = cover_page(book, true, fixed);
    const QImage back_fixed = cover_page(book, false, fixed);
    CHECK(strips_left_out(front_fixed, back_fixed));
    const auto order = patchy::ui::book_page_order(book);
    CHECK(order.size() == 6);
    if (order.size() != 6) {
      return;
    }
    const auto scan_page = [&book, &order, &fixed](std::size_t index) {
      patchy::ui::BookScanCache cache(book);
      return patchy::ui::book_image_from_pixels(patchy::ui::render_book_page(book, order[index], fixed, 0, cache, false));
    };
    const QImage page_two = scan_page(2);
    dialog.back_to_next_pages();
    CHECK(!pages_spin->isHidden() && scan_cover_spin->isHidden());
    pages_spin->setValue(pages_wanted.shown);
    QApplication::processEvents();
    CHECK(close_to(book.binding_margin, pages_wanted.inches, 1e-9) && close_to(book.cover_binding_margin, wanted.inches, 1e-9));
    CHECK(cover_page(book, true, fixed) == front_fixed && cover_page(book, false, fixed) == back_fixed);
    const QImage page_two_margin = scan_page(2);
    CHECK(page_two_margin != page_two);
    dialog.set_cover_binding_margin(wanted.inches / 2.0);
    CHECK(scan_page(2) == page_two_margin && close_to(book.binding_margin, pages_wanted.inches, 1e-9));
    CHECK(cover_page(book, true, fixed) != front_fixed);
    dialog.set_cover_binding_margin(wanted.inches);
    CHECK(cover_page(book, true, fixed) == front_fixed);

    // --- A length typed and left in the box, then another page clicked in the strip: it
    // goes to the value it was typed for.
    click_strip(*strip, 0);
    CHECK(dialog.cover_selected() && !scan_cover_spin->isHidden());
    type_into(*scan_cover_spin, typed_cover.shown);
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9));  // not applied yet
    click_strip(*strip, 1);
    CHECK(!dialog.cover_selected() && dialog.selected_scan() == 0);
    CHECK(close_to(book.cover_binding_margin, typed_cover.inches, 1e-9));
    CHECK(close_to(book.binding_margin, pages_wanted.inches, 1e-9));
    CHECK(!pages_spin->isHidden() && scan_cover_spin->isHidden());
    CHECK(close_to(pages_spin->value(), pages_wanted.shown, 1e-6));
    type_into(*pages_spin, typed_pages.shown);
    CHECK(close_to(book.binding_margin, pages_wanted.inches, 1e-9));  // not applied yet
    click_strip(*strip, 5);
    CHECK(dialog.cover_selected());
    CHECK(close_to(book.binding_margin, typed_pages.inches, 1e-9));
    CHECK(close_to(book.cover_binding_margin, typed_cover.inches, 1e-9));
    CHECK(!scan_cover_spin->isHidden() && pages_spin->isHidden());
    CHECK(close_to(scan_cover_spin->value(), typed_cover.shown, 1e-6));
    // The same through the cover's box when the next pages are shown again.
    type_into(*scan_cover_spin, wanted.shown);
    dialog.back_to_next_pages();
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9) && close_to(book.binding_margin, typed_pages.inches, 1e-9));
    CHECK(close_to(pages_spin->value(), typed_pages.shown, 1e-6));

    // --- Rescan Cover keeps the length; the new scan's lines start where a cover's always do.
    dialog.select_cover_for_editing();
    dialog.rescan_selected();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && dialog.cover_selected());
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9) && close_to(scan_cover_spin->value(), wanted.shown, 1e-6));
    CHECK(close_to(book.cover->layout.spine_left, 0.49, 1e-9) && close_to(book.cover->layout.spine_right, 0.51, 1e-9));
    CHECK(spine_lines_onto_spine(*scan_preview, book));
    CHECK(strips_left_out(cover_page(book, true, fixed), cover_page(book, false, fixed)));

    // --- The review step: its margin row is the pages'; the cover pages have no strip band.
    dialog.finish_scanning();
    QApplication::processEvents();
    auto* review_margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanReviewBindingMarginSpin"));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPagesList"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("bookScanReviewPreview"));
    auto* edit = dialog.findChild<QPushButton*>(QStringLiteral("bookScanEditPageButton"));
    auto* size_combo = dialog.findChild<QComboBox*>(QStringLiteral("bookScanSizeCombo"));
    const bool review_found = review_margin != nullptr && list != nullptr && preview != nullptr && edit != nullptr &&
                              size_combo != nullptr && list->count() == 6;
    CHECK(review_found);
    if (!review_found) {
      return;
    }
    CHECK(!review_margin->isHidden() && close_to(review_margin->value(), typed_pages.shown, 1e-6));
    const auto list_icon = [list](int row) { return list->item(row)->icon().pixmap(list->iconSize()).toImage(); };
    const auto show_row = [list, preview](int row) {
      list->setCurrentRow(row);
      list->clearSelection();
      list->item(row)->setSelected(true);
      QApplication::processEvents();
      return preview->pixmap().toImage();
    };
    CHECK(band_columns(list_icon(0), Band::RightStrip) == 0 && band_columns(list_icon(5), Band::LeftStrip) == 0);
    CHECK(band_columns(show_row(5), Band::LeftStrip) == 0 && band_columns(show_row(5), Band::LeftKept) > 0);
    CHECK(band_columns(show_row(0), Band::RightStrip) == 0 && band_columns(show_row(0), Band::RightKept) > 0);
    patchy::test::ui::save_widget_artifact("ui_book_scan_cover_margin_review", dialog);
    // From the cover: the page size is the cover without its strips.
    size_combo->setCurrentIndex(size_combo->findData(QStringLiteral("cover")));
    QApplication::processEvents();
    const auto from_cover = patchy::ui::resolved_page_size(book);
    CHECK(close_to(from_cover.width, patchy::ui::book_cover_page_size(book).value_or(patchy::BookPageSize{}).width, 1e-12));
    CHECK(from_cover.width < size_before->width - wanted.inches / 2.0);
    CHECK(strips_left_out(cover_page(book, true), cover_page(book, false)));
    // Edit Scan on a cover page opens the scanning step with the cover's own margin.
    show_row(0);
    edit->click();
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && dialog.cover_selected());
    CHECK(!scan_cover_spin->isHidden() && pages_spin->isHidden());
    CHECK(close_to(scan_cover_spin->value(), wanted.shown, 1e-6));
    dialog.back_to_next_pages();
    dialog.finish_scanning();
    QApplication::processEvents();

    // --- The PDF: both cover pages without their strips, and narrower than without a margin.
    CHECK(dialog.export_pdf(pdf_path, false));
    front_final = cover_page(book, true);
    back_final = cover_page(book, false);
    final_cover_margin = book.cover_binding_margin;
    final_pages_margin = book.binding_margin;
    dialog.set_cover_binding_margin(0.0);
    CHECK(dialog.export_pdf(pdf_plain, false));
    dialog.set_cover_binding_margin(final_cover_margin);
    dialog.reject();
  }
  CHECK(close_to(final_cover_margin, wanted.inches, 1e-9) && close_to(final_pages_margin, typed_pages.inches, 1e-9));
  const PdfPages with = pdf_pages(pdf_path);
  const PdfPages without = pdf_pages(pdf_plain);
  CHECK(with.images.size() == 6 && without.images.size() == 6);
  if (with.images.size() == 6 && without.images.size() == 6) {
    // JPEG pages: the bands' edges are soft, so fewer of their columns are counted.
    CHECK(band_columns(with.images.front(), Band::RightStrip) == 0 && band_columns(with.images.back(), Band::LeftStrip) == 0);
    CHECK(band_columns(with.images.front(), Band::RightKept) > 6 && band_columns(with.images.back(), Band::LeftKept) > 6);
    CHECK(band_columns(without.images.front(), Band::RightStrip) > 20 && band_columns(without.images.back(), Band::LeftStrip) > 20);
    CHECK(with.images.front().size() == front_final.size() && with.images.back().size() == back_final.size());
    CHECK(std::abs((without.images.front().width() - with.images.front().width()) - wanted.inches * kDpi) <= 1.0);
    const QStringList boxes = media_boxes(read_bytes(pdf_path));
    CHECK(boxes.size() == 6 && QSet<QString>(boxes.begin(), boxes.end()).size() == 1);
  }
  // A script's PDF of the saved book is the same.
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(run_script(window, QStringLiteral("var pages = app.buildBookPdf(%1, %2); if (pages !== 6) throw new "
                                            "Error('pages ' + pages); console.log('book-cover-margin-ok');")
                                 .arg(json_string(project), json_string(pdf_script))));
    CHECK(backlog_contains(window, QStringLiteral("book-cover-margin-ok")));
  }
  const PdfPages script = pdf_pages(pdf_script);
  CHECK(script.streams == with.streams && media_boxes(read_bytes(pdf_script)) == media_boxes(read_bytes(pdf_path)));

  // Continue This Book: both lengths come back with the book, and its cover pages are the same.
  {
    const EnvGuard unused("PATCHY_FAKE_BOOK_SCANNER", "unused.png");
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    const auto& book = dialog.project();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review);
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9) && close_to(book.binding_margin, typed_pages.inches, 1e-9));
    CHECK(book.cover.has_value() && cover_page(book, true) == front_final && cover_page(book, false) == back_final);
    dialog.reject();
  }
  // The next book: the pages' margin is the last one used, the cover's starts at 0 again.
  {
    const EnvGuard next_scanner("PATCHY_FAKE_BOOK_SCANNER", cover_file.toUtf8());
    const QString next = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_next")) + QStringLiteral("/book");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, next)) {
      CHECK(false);
      return;
    }
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    CHECK(dialog.project().cover_binding_margin == 0.0 && cover_spin != nullptr && cover_spin->value() == 0.0);
    CHECK(close_to(dialog.project().binding_margin, typed_pages.inches, 1e-9));
    CHECK(!read_bytes(QDir(next).filePath(QStringLiteral("book.json"))).contains("coverBindingMargin"));
    dialog.reject();
  }
}

// The same margin with the book laid and read other ways: a tilted cover, right to left,
// half and quarter turns of Top of the book, lines dragged past each other, every page size,
// a rescan at another resolution, and a margin wider than a cover.
void ui_book_scan_cover_margin_tilt_turns_and_page_sizes() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_cases_inputs"));
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  const MarginValue wanted = margin_value(5.0, 0.2);
  {
    // Tilted on the glass by four degrees: the strips run along the tilted spine.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_tilt_project")) + QStringLiteral("/book");
    const EnvGuard scanner(
        "PATCHY_FAKE_BOOK_SCANNER",
        write_cover(inputs, QStringLiteral("tilted.png"), {kBedW / 2.0, kBedH / 2.0, kBookW, kBookH, 4.0}).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, project)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverTiltSpin"));
    auto* preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
    CHECK(spin != nullptr && tilt != nullptr && preview != nullptr);
    if (spin == nullptr || tilt == nullptr || preview == nullptr) {
      return;
    }
    CHECK(close_to(book.cover->layout.outline.angle_degrees, 4.0, 0.5));
    CHECK(spine_lines_onto_spine(*preview, book));
    CHECK(strips_shown(cover_page(book, true), cover_page(book, false)));
    spin->setValue(wanted.shown);
    QApplication::processEvents();
    const QImage front = cover_page(book, true);
    const QImage back = cover_page(book, false);
    CHECK(strips_left_out(front, back));
    patchy::test::ui::save_widget_artifact("ui_book_scan_cover_margin_tilted", dialog);
    // Tilt changes the box, not the length: the kept width is the same.
    const double kept = patchy::ui::book_cover_part(book, true)->box.width;
    tilt->setValue(tilt->value() + 1.0);
    CHECK(close_to(patchy::ui::book_cover_part(book, true)->box.width, kept, 1e-9));
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9));
    dialog.reject();
  }
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_cases_project")) + QStringLiteral("/book");
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER",
                         write_cover(inputs, QStringLiteral("cover.png"), kStraightBook).toUtf8());
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_cover_step(dialog, project)) {
    CHECK(false);
    return;
  }
  const auto& book = dialog.project();
  auto* spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
  auto* preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
  auto* direction = dialog.findChild<QComboBox*>(QStringLiteral("bookScanDirectionCombo"));
  auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"));
  const bool found = spin != nullptr && preview != nullptr && direction != nullptr && up != nullptr;
  CHECK(found);
  if (!found) {
    return;
  }
  CHECK(spine_lines_onto_spine(*preview, book));
  spin->setValue(wanted.shown);
  QApplication::processEvents();
  const double margin_px = wanted.inches * kDpi;
  const double width = book.cover->layout.outline.width;
  const auto part_width = [&book](bool front) { return patchy::ui::book_cover_part(book, front)->box.width; };
  // Left to right: the front cover is the right half. Each half ends at its line less the margin.
  CHECK(strips_left_out(cover_page(book, true), cover_page(book, false)));
  CHECK(close_to(part_width(false), book.cover->layout.spine_left * width - margin_px, 1e-6));
  CHECK(close_to(part_width(true), (1.0 - book.cover->layout.spine_right) * width - margin_px, 1e-6));

  // Right to left: the front cover is the left half, and the same strips are left out.
  direction->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(book.direction == patchy::ui::BookReadingDirection::RightToLeft);
  CHECK(strips_left_out(cover_page(book, true), cover_page(book, false), /*left_front=*/true));
  CHECK(patchy::ui::book_cover_part(book, true)->box.center_x < book.cover->layout.outline.center_x);
  CHECK(close_to(part_width(true), book.cover->layout.spine_left * width - margin_px, 1e-6));
  direction->setCurrentIndex(0);
  QApplication::processEvents();

  // Every page size: nothing of a strip comes back, on a page smaller or larger than the cover.
  {
    patchy::ui::BookProject sized = book;
    const auto check = [&sized](const char* name) {
      const QImage front = cover_page(sized, true);
      const QImage back = cover_page(sized, false);
      const bool clean = band_columns(front, Band::LeftStrip) == 0 && band_columns(front, Band::RightStrip) == 0 &&
                         band_columns(back, Band::LeftStrip) == 0 && band_columns(back, Band::RightStrip) == 0;
      if (!clean) {
        std::fprintf(stderr, "  a strip band on a cover page at the %s size\n", name);
      }
      return clean;
    };
    sized.size_policy = patchy::ui::BookPageSizePolicy::Median;
    CHECK(check("measured"));
    sized.size_policy = patchy::ui::BookPageSizePolicy::Largest;
    CHECK(check("largest"));
    sized.size_policy = patchy::ui::BookPageSizePolicy::Cover;
    CHECK(check("cover"));
    sized.size_policy = patchy::ui::BookPageSizePolicy::Custom;
    sized.custom_size = {1.0, 1.5};
    CHECK(check("small custom"));
    sized.custom_size = {8.5, 11.0};
    CHECK(check("US Letter"));
    // A page wider than the cover: the cover is centered on white, exactly its kept width.
    sized.custom_size = {3.0, 3.5};
    const QImage with = cover_page(sized, false);
    CHECK(strips_left_out(cover_page(sized, true), with));
    CHECK(std::abs(ink_columns(with) - part_width(false)) <= 1.5);
    const int first_ink = [&with] {
      for (int x = 0; x < with.width(); ++x) {
        if (qGray(with.pixel(x, with.height() / 2)) < 250) {
          return x;
        }
      }
      return -1;
    }();
    CHECK(std::abs(first_ink - (with.width() - part_width(false)) / 2.0) <= 1.5);
    sized.cover_binding_margin = 0.0;
    const QImage without = cover_page(sized, false);
    CHECK(std::abs((ink_columns(without) - ink_columns(with)) - margin_px) <= 1.5);
    // 0 is the cut a cover always had.
    CHECK(patchy::ui::book_cover_part(sized, false)->box ==
          patchy::cover_half_box(sized.cover->layout, patchy::BookPageSide::Left));
  }

  // A cover scanned again at another resolution: the same length in inches.
  {
    patchy::ui::BookProject fine = book;
    QImage scan(QDir(book.folder).filePath(book.cover->file));
    CHECK(!scan.isNull());
    const QImage doubled = scan.scaled(scan.width() * 2, scan.height() * 2, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    CHECK(doubled.save(QDir(book.folder).filePath(QStringLiteral("scans/cover-600.png")), "PNG"));
    fine.cover->file = QStringLiteral("scans/cover-600.png");
    fine.cover->dpi = 600.0;
    fine.cover->layout.outline.center_x *= 2.0;
    fine.cover->layout.outline.center_y *= 2.0;
    fine.cover->layout.outline.width *= 2.0;
    fine.cover->layout.outline.height *= 2.0;
    CHECK(close_to(patchy::ui::book_cover_part(fine, true)->box.width / 600.0, part_width(true) / kDpi, 1e-9));
    const auto fine_size = patchy::ui::book_cover_page_size(fine);
    const auto size = patchy::ui::book_cover_page_size(book);
    CHECK(fine_size && size && close_to(fine_size->width, size->width, 1e-9) && close_to(fine_size->height, size->height, 1e-9));
    const QImage front = cover_page(fine, true, *fine_size, kDpi);
    const QImage back = cover_page(fine, false, *fine_size, kDpi);
    CHECK(strips_left_out(front, back) && front.size() == cover_page(book, true).size());
    QFile::remove(QDir(book.folder).filePath(QStringLiteral("scans/cover-600.png")));
  }

  // Half a turn of Top of the book: the outline and the lines turn with the scan, and the
  // strips stay beside them. What was the left cover in the scan is now the right one.
  const patchy::CoverLayout upright_layout = book.cover->layout;
  up->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(book.up_turns == 2 && close_to(book.cover_binding_margin, wanted.inches, 1e-9));
  CHECK(close_to(book.cover->layout.spine_left, 1.0 - upright_layout.spine_right, 1e-9));
  {
    const QImage front = cover_page(book, true);
    const QImage back = cover_page(book, false);
    CHECK(band_columns(front, Band::LeftStrip) == 0 && band_columns(front, Band::RightStrip) == 0);
    CHECK(band_columns(back, Band::LeftStrip) == 0 && band_columns(back, Band::RightStrip) == 0);
    CHECK(band_columns(front, Band::LeftKept) >= 12 && band_columns(back, Band::RightKept) >= 12);
    CHECK(close_to(part_width(true), upright_layout.spine_left * width - margin_px, 1e-6));
  }
  up->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(book.up_turns == 0 && close_to(book.cover->layout.spine_left, upright_layout.spine_left, 1e-9));
  CHECK(strips_left_out(cover_page(book, true), cover_page(book, false)));

  // The left line dragged past the right one: on release they are in order again, and each
  // cover still ends the margin before its own line.
  drag_spine_line(*preview, book.cover->layout.outline, book.cover->layout.spine_left, 0.62);
  CHECK(book.cover->layout.spine_left < book.cover->layout.spine_right);
  CHECK(close_to(book.cover->layout.spine_right, 0.62, 0.01));
  CHECK(close_to(part_width(false), book.cover->layout.spine_left * width - margin_px, 1e-6));
  CHECK(close_to(part_width(true), (1.0 - book.cover->layout.spine_right) * width - margin_px, 1e-6));
  // Lines that are crossed in the file (never by the editor): the halves meet at one place.
  {
    patchy::ui::BookProject crossed = book;
    crossed.cover->layout.spine_left = 0.6;
    crossed.cover->layout.spine_right = 0.4;
    CHECK(close_to(patchy::ui::book_cover_part(crossed, false)->box.width, 0.6 * width - margin_px, 1e-6));
    CHECK(close_to(patchy::ui::book_cover_part(crossed, true)->box.width, 0.4 * width - margin_px, 1e-6));
  }

  // A margin wider than a cover: that cover has no width left and its page is white. The
  // other one, the editor, the page size and the page list go on working.
  drag_spine_line(*preview, book.cover->layout.outline, book.cover->layout.spine_left, 0.1);
  drag_spine_line(*preview, book.cover->layout.outline, book.cover->layout.spine_right, 0.5);
  CHECK(close_to(book.cover->layout.spine_left, 0.1, 0.01) && close_to(book.cover->layout.spine_right, 0.5, 0.01));
  spin->setValue(spin->maximum());
  QApplication::processEvents();
  CHECK(close_to(book.cover_binding_margin, patchy::ui::kBookBindingMarginMax, 1e-9));
  CHECK(part_width(false) == 0.0 && part_width(true) > 0.0);
  {
    const auto size = patchy::ui::resolved_page_size(book);
    CHECK(size.width > 0.0 && close_to(size.width, part_width(true) / 2.0 / kDpi, 1e-9));
    const QImage back = cover_page(book, false);
    const QImage front = cover_page(book, true);
    CHECK(!back.isNull() && all_white(back) && !front.isNull() && !all_white(front));
    patchy::test::ui::save_widget_artifact("ui_book_scan_cover_margin_too_wide", dialog);
    // Both covers used up: no size from the cover, so the book falls back on US Letter.
    patchy::ui::BookProject none = book;
    none.cover->layout.spine_left = 0.3;
    none.cover->layout.spine_right = 0.7;
    CHECK(patchy::ui::book_cover_part(none, true)->box.width == 0.0 && patchy::ui::book_cover_part(none, false)->box.width == 0.0);
    const auto letter = patchy::ui::resolved_page_size(none);
    CHECK(close_to(letter.width, 8.5, 1e-9) && close_to(letter.height, 11.0, 1e-9));
    CHECK(all_white(cover_page(none, true, {2.0, 3.0})) && all_white(cover_page(none, false, {2.0, 3.0})));
  }
  spin->setValue(wanted.shown);
  QApplication::processEvents();

  // A quarter turn finds the outline again in the turned scan; the length stays the book's.
  up->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(book.up_turns == 3 && close_to(book.cover_binding_margin, wanted.inches, 1e-9));
  CHECK(close_to(spin->value(), wanted.shown, 1e-6));
  const double turned_width = book.cover->layout.outline.width;
  CHECK(close_to(turned_width, kBookH, 8.0));
  CHECK(close_to(part_width(false), book.cover->layout.spine_left * turned_width - margin_px, 1e-6));
  CHECK(!cover_page(book, true).isNull() && !cover_page(book, false).isNull());
  dialog.reject();
}

// Where the row is offered: only for a cover scanned in one piece. Covers scanned one at a
// time and a book without a cover scan have none, and with one of those covers shown in the
// scanning step no margin row is there at all (the pages' row would only change the pages).
// With the covers left out of the PDF the cover is still shown and its margin still set. The
// box follows the locale's unit.
void ui_book_scan_cover_margin_row_follows_the_cover() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_row_inputs"));
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  const QString cover_file = write_cover(inputs, QStringLiteral("cover.png"), kStraightBook);
  const QString spread_file = write_spread(inputs, QStringLiteral("a.png"), 60);
  const MarginValue wanted = margin_value(5.0, 0.2);
  {
    // Covers one at a time: each cover is one closed book, 2.1 x 3 inches.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_separate")) + QStringLiteral("/book");
    const patchy::OrientedBox closed{kBedW / 2.0, kBedH / 2.0, kSpineLeft, kBookH, 0.0};
    const QStringList files{write_cover(inputs, QStringLiteral("front.png"), closed),
                            write_cover(inputs, QStringLiteral("back.png"), closed), spread_file};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_cover_style(patchy::ui::BookCoverStyle::Separate);
    dialog.set_project_folder(project);
    dialog.start_cover_scan();
    wait_for_scan(dialog);
    const auto& book = dialog.project();
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* pages_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    auto* scan_cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
    const bool found = cover_spin != nullptr && pages_spin != nullptr && scan_cover_spin != nullptr && book.cover.has_value();
    CHECK(found && dialog.step() == patchy::ui::BookScanDialog::Step::Cover);
    if (!found) {
      return;
    }
    CHECK(cover_spin->isHidden());
    dialog.start_back_cover_scan();
    wait_for_scan(dialog);
    CHECK(book.back_cover.has_value() && cover_spin->isHidden());
    // Nothing to set: these covers have no spine lines.
    const patchy::OrientedBox front_box = patchy::ui::book_cover_part(book, true)->box;
    dialog.set_cover_binding_margin(0.3);
    CHECK(book.cover_binding_margin == 0.0 && patchy::ui::book_cover_part(book, true)->box == front_box);
    CHECK(!read_bytes(QDir(project).filePath(QStringLiteral("book.json"))).contains("coverBindingMargin"));
    if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
      resolution->setCurrentIndex(resolution->findData(kDpi));
    }
    dialog.start_page_scanning();
    if (!scan_next(dialog, 1)) {
      return;
    }
    CHECK(!pages_spin->isHidden() && scan_cover_spin->isHidden());
    for (const bool back : {false, true}) {
      dialog.show_back_cover(back);
      QApplication::processEvents();
      CHECK(dialog.cover_selected() && dialog.back_cover_shown() == back);
      CHECK(pages_spin->isHidden() && scan_cover_spin->isHidden());
    }
    patchy::test::ui::save_widget_artifact("ui_book_scan_cover_margin_separate_cover_shown", dialog);
    dialog.back_to_next_pages();
    CHECK(!pages_spin->isHidden() && scan_cover_spin->isHidden());
    // A value that reaches such a book through its file is not used.
    patchy::ui::BookProject loaded = book;
    loaded.cover_binding_margin = 0.5;
    CHECK(patchy::ui::book_cover_part(loaded, true)->box == front_box);
    CHECK(close_to(patchy::ui::book_cover_page_size(loaded)->width, front_box.width / book.cover->dpi, 1e-12));
    dialog.reject();
  }
  {
    // Skip Cover: no cover, so no cover margin anywhere; the pages' row is as it always was.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_skipped")) + QStringLiteral("/book");
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", spread_file.toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_cover_style(patchy::ui::BookCoverStyle::Spread);
    dialog.set_project_folder(project);
    dialog.skip_cover();
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* pages_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    auto* scan_cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
    auto* pages_combo = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
    const bool found = cover_spin != nullptr && pages_spin != nullptr && scan_cover_spin != nullptr && pages_combo != nullptr;
    CHECK(found && dialog.step() == patchy::ui::BookScanDialog::Step::Cover);
    if (!found) {
      return;
    }
    CHECK(cover_spin->isHidden());
    if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
      mode->setCurrentIndex(0);
    }
    dialog.start_page_scanning();
    QApplication::processEvents();
    CHECK(!pages_spin->isHidden() && scan_cover_spin->isHidden());
    pages_combo->setCurrentIndex(1);
    CHECK(pages_spin->isHidden() && scan_cover_spin->isHidden());
    pages_combo->setCurrentIndex(0);
    if (!scan_next(dialog, 1)) {
      return;
    }
    dialog.select_cover_for_editing();  // there is none
    CHECK(!dialog.cover_selected() && !pages_spin->isHidden() && scan_cover_spin->isHidden());
    dialog.reject();
  }
  {
    // The covers left out of the PDF: the cover is still in the strip, with its margin, and
    // the page size from the cover follows it.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_no_covers")) + QStringLiteral("/book");
    const QString pdf_path = QDir(inputs).filePath(QStringLiteral("no-covers.pdf"));
    const QStringList files{cover_file, spread_file};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, project)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* covers = dialog.findChild<QCheckBox*>(QStringLiteral("bookScanCoversCheck"));
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* cover_preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
    auto* scan_cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
    auto* pages_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    const bool found = covers != nullptr && cover_spin != nullptr && cover_preview != nullptr &&
                       scan_cover_spin != nullptr && pages_spin != nullptr && strip != nullptr;
    CHECK(found);
    if (!found) {
      return;
    }
    CHECK(spine_lines_onto_spine(*cover_preview, book));
    covers->setChecked(false);
    CHECK(!book.include_covers && !cover_spin->isHidden());
    dialog.start_page_scanning();
    if (!scan_next(dialog, 1)) {
      return;
    }
    CHECK(patchy::ui::book_page_order(book).size() == 2 && strip->count() == 3);
    if (strip->count() != 3) {
      return;
    }
    CHECK(strip->item(0)->text() == QStringLiteral("Cover"));
    const patchy::BookPageSize pages_size = patchy::ui::resolved_page_size(book);
    click_strip(*strip, 0);
    CHECK(dialog.cover_selected() && !scan_cover_spin->isHidden() && pages_spin->isHidden());
    const QImage icon_before = strip->item(0)->icon().pixmap(64, 90).toImage();
    scan_cover_spin->setValue(wanted.shown);
    QApplication::processEvents();
    CHECK(close_to(book.cover_binding_margin, wanted.inches, 1e-9));
    CHECK(strip->count() == 3 && strip->item(0)->icon().pixmap(64, 90).toImage() != icon_before);
    // The pages are measured from the scans: their size and their cut do not change.
    CHECK(close_to(patchy::ui::resolved_page_size(book).width, pages_size.width, 1e-12));
    patchy::ui::BookProject sized = book;
    sized.size_policy = patchy::ui::BookPageSizePolicy::Cover;
    CHECK(close_to(patchy::ui::resolved_page_size(sized).width, patchy::ui::book_cover_page_size(book)->width, 1e-12));
    CHECK(strips_left_out(cover_page(book, true), cover_page(book, false)));
    dialog.back_to_next_pages();
    dialog.finish_scanning();
    CHECK(dialog.export_pdf(pdf_path, false) && media_boxes(read_bytes(pdf_path)).size() == 2);
    dialog.reject();
  }
  {
    // Rescan Cover at another resolution (the scanner offers 600 dpi alone, then 300 dpi
    // alone): the same length in inches is left out of the new scan.
    const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_rescan")) + QStringLiteral("/book");
    const QString half_size = QDir(inputs).filePath(QStringLiteral("cover-half.png"));
    CHECK(QImage(cover_file).scaled(kBedW / 2, kBedH / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).save(half_size, "PNG"));
    const QStringList files{cover_file, half_size};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard small_bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
    qputenv("PATCHY_FAKE_BOOK_SCANNER_DPIS", "600");
    const auto restore_dpis = qScopeGuard([] { qunsetenv("PATCHY_FAKE_BOOK_SCANNER_DPIS"); });
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_cover_style(patchy::ui::BookCoverStyle::Spread);
    dialog.set_project_folder(project);
    dialog.start_cover_scan();
    wait_for_scan(dialog);
    const auto& book = dialog.project();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Cover && book.cover.has_value());
    if (!book.cover) {
      return;
    }
    CHECK(close_to(book.cover->dpi, 600.0, 1e-9));
    dialog.set_cover_binding_margin(0.1);
    const double kept_before = patchy::ui::book_cover_part(book, true)->box.width / book.cover->dpi;
    const double whole_before = patchy::cover_half_box(book.cover->layout, patchy::BookPageSide::Right).width / book.cover->dpi;
    CHECK(close_to(whole_before - kept_before, 0.1, 1e-9));
    qputenv("PATCHY_FAKE_BOOK_SCANNER_DPIS", "300");
    patchy::ui::notify_test_scanner_devices_changed();
    QApplication::processEvents();
    dialog.start_cover_scan();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(dialog.last_error().isEmpty() && book.cover.has_value() && close_to(book.cover->dpi, 300.0, 1e-9));
    CHECK(close_to(book.cover_binding_margin, 0.1, 1e-9));
    const double kept_after = patchy::ui::book_cover_part(book, true)->box.width / book.cover->dpi;
    const double whole_after = patchy::cover_half_box(book.cover->layout, patchy::BookPageSide::Right).width / book.cover->dpi;
    CHECK(close_to(whole_after - kept_after, 0.1, 1e-9) && close_to(kept_after, kept_before, 0.02));
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    CHECK(cover_spin != nullptr && !cover_spin->isHidden() && cover_spin->value() > 0.0);
    dialog.reject();
  }
  // Millimeters or inches by the locale, in both steps' boxes.
  const QLocale entry_locale;
  const auto restore_locale = qScopeGuard([entry_locale] { QLocale::setDefault(entry_locale); });
  for (const bool metric : {true, false}) {
    QLocale::setDefault(metric ? QLocale(QLocale::German, QLocale::Germany) : QLocale(QLocale::English, QLocale::UnitedStates));
    const QString project =
        fresh_folder(metric ? QStringLiteral("ui_book_scan_cover_margin_metric") : QStringLiteral("ui_book_scan_cover_margin_inches")) +
        QStringLiteral("/book");
    const QStringList files{cover_file, spread_file};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, project)) {
      CHECK(false);
      return;
    }
    const auto& book = dialog.project();
    auto* cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
    auto* scan_cover_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
    CHECK(cover_spin != nullptr && scan_cover_spin != nullptr);
    if (cover_spin == nullptr || scan_cover_spin == nullptr) {
      return;
    }
    CHECK(cover_spin->suffix() == (metric ? QStringLiteral(" mm") : QStringLiteral(" in")));
    CHECK(close_to(cover_spin->maximum(), metric ? 2.0 * 25.4 : 2.0, 1e-9));
    cover_spin->setValue(metric ? 6.0 : 0.25);
    CHECK(close_to(book.cover_binding_margin, metric ? 6.0 / 25.4 : 0.25, 1e-9));
    dialog.start_page_scanning();
    dialog.select_cover_for_editing();
    QApplication::processEvents();
    CHECK(scan_cover_spin->suffix() == cover_spin->suffix() && close_to(scan_cover_spin->value(), metric ? 6.0 : 0.25, 1e-6));
    type_into(*scan_cover_spin, metric ? 2.5 : 0.1);
    dialog.back_to_next_pages();
    CHECK(close_to(book.cover_binding_margin, metric ? 2.5 / 25.4 : 0.1, 1e-9));
    dialog.reject();
  }
}

// book.json: the cover's margin has its own key, written only above 0. A book without it has
// none, and a value no book can have is brought into range as the pages' margin is.
void ui_book_scan_cover_margin_manifest_key() {
  patchy::ui::BookProject book;
  book.cover = patchy::ui::BookCover{QStringLiteral("scans/cover.png"), 300.0, {{900.0, 600.0, 1320.0, 900.0, 0.0}, 0.48, 0.52}, true};
  CHECK(!patchy::ui::book_project_json(book).contains("coverBindingMargin"));
  book.cover_binding_margin = 0.25;
  book.binding_margin = 0.1;
  const QByteArray json = patchy::ui::book_project_json(book);
  CHECK(json.contains("\"coverBindingMargin\": 0.25") && json.contains("\"bindingMargin\": 0.1"));
  const auto loaded = patchy::ui::book_project_from_json(json, nullptr);
  CHECK(loaded.has_value() && loaded->cover_binding_margin == 0.25 && loaded->binding_margin == 0.1);
  CHECK(loaded.has_value() && patchy::ui::book_project_json(*loaded) == json);
  const auto with_value = [&json](const QJsonValue& value, bool remove = false) {
    QJsonObject root = QJsonDocument::fromJson(json).object();
    if (remove) {
      root.remove(QStringLiteral("coverBindingMargin"));
    } else {
      root[QStringLiteral("coverBindingMargin")] = value;
    }
    const auto read = patchy::ui::book_project_from_json(QJsonDocument(root).toJson(), nullptr);
    CHECK(read.has_value());
    return read.value_or(patchy::ui::BookProject{});
  };
  // A book saved before the key existed: no margin, and the cut a cover always had.
  const patchy::ui::BookProject older = with_value({}, true);
  CHECK(older.cover_binding_margin == 0.0 && older.binding_margin == 0.1 && older.cover.has_value());
  if (older.cover) {
    CHECK(patchy::ui::book_cover_part(older, true)->box == patchy::cover_half_box(older.cover->layout, patchy::BookPageSide::Right));
    CHECK(patchy::ui::book_cover_part(older, false)->box == patchy::cover_half_box(older.cover->layout, patchy::BookPageSide::Left));
    CHECK(close_to(patchy::ui::book_cover_page_size(older)->width, 0.48 * 1320.0 / 300.0, 1e-9));
    CHECK(!patchy::ui::book_project_json(older).contains("coverBindingMargin"));
  }
  CHECK(with_value(-1.0).cover_binding_margin == 0.0);
  CHECK(with_value(99.0).cover_binding_margin == patchy::ui::kBookBindingMarginMax);
  CHECK(with_value(QStringLiteral("wide")).cover_binding_margin == 0.0);
  CHECK(with_value(true).cover_binding_margin == 0.0);
  CHECK(with_value(1.0e308).binding_margin == 0.1);
  // The loaded margin cuts as the one set in the wizard: the length times the cover's resolution.
  if (loaded && loaded->cover) {
    CHECK(close_to(patchy::ui::book_cover_part(*loaded, false)->box.width, 0.48 * 1320.0 - 75.0, 1e-9));
    CHECK(close_to(patchy::ui::book_cover_page_size(*loaded)->width, (0.48 * 1320.0 - 75.0) / 300.0, 1e-9));
  }
}

// The row in every shipped language: the cover step and the scanning step with the cover
// shown keep their columns (the window is not made wider, the box and its label are whole).
void ui_book_scan_cover_margin_row_fits_in_every_language() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_lang_inputs"));
  const QString scanned = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_lang_scanned")) + QStringLiteral("/book");
  const QString fresh = fresh_folder(QStringLiteral("ui_book_scan_cover_margin_lang_fresh")) + QStringLiteral("/book");
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  const QString cover_file = write_cover(inputs, QStringLiteral("cover.png"), kStraightBook);
  const QString spread_file = write_spread(inputs, QStringLiteral("a.png"), 60);
  // Two saved books with a cover margin: one with a page scan (it continues at the scanning
  // step), one with the cover alone (it continues at the cover step).
  for (const bool with_scan : {true, false}) {
    const QStringList files{cover_file, spread_file};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_cover_step(dialog, with_scan ? scanned : fresh)) {
      CHECK(false);
      return;
    }
    dialog.set_cover_binding_margin(0.2);
    if (with_scan) {
      dialog.start_page_scanning();
      if (!scan_next(dialog, 1)) {
        return;
      }
    }
    dialog.reject();
  }
  const auto row_fits = [](const patchy::ui::BookScanDialog& dialog, QDoubleSpinBox* spin) {
    QWidget* label = spin != nullptr ? row_label(dialog, spin) : nullptr;
    if (!shown_inside(spin, dialog) || !shown_inside(label, dialog)) {
      return false;
    }
    // As wide as its numbers need: Qt 6.11.3's size hint asks 119 px for a box that holds them at 108.
    const auto cut = patchy::test::ui::spin_number_fit_problems(*spin);
    patchy::test::ui::print_spin_button_problems(cut);
    return cut.isEmpty() && label->width() >= label->sizeHint().width();
  };
  int checked = 0;
  for (const auto& language : languages.languages()) {
    CHECK(languages.set_language(language.code, false));
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", spread_file.toUtf8());
    bool fits = false;
    int width_before = 0;
    int width_after = 0;
    {
      patchy::ui::BookScanDialog dialog(nullptr);
      dialog.set_quiet(true);
      dialog.show();
      dialog.set_project_folder(scanned);
      dialog.continue_book();
      QApplication::processEvents();
      if (dialog.step() == patchy::ui::BookScanDialog::Step::Scanning) {
        width_before = dialog.width();
        dialog.select_cover_for_editing();
        QApplication::processEvents();
        width_after = dialog.width();
        auto* spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanScanningCoverBindingMarginSpin"));
        fits = dialog.cover_selected() && width_after == width_before && row_fits(dialog, spin) &&
               shown_inside(dialog.findChild<QWidget*>(QStringLiteral("bookScanPageStrip")), dialog) &&
               shown_inside(dialog.findChild<QWidget*>(QStringLiteral("bookScanScanButton")), dialog);
      }
      dialog.reject();
    }
    bool cover_fits = false;
    {
      patchy::ui::BookScanDialog dialog(nullptr);
      dialog.set_quiet(true);
      dialog.show();
      dialog.set_project_folder(fresh);
      dialog.continue_book();
      QApplication::processEvents();
      if (dialog.step() == patchy::ui::BookScanDialog::Step::Cover) {
        auto* spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverBindingMarginSpin"));
        auto* preview = dialog.findChild<QWidget*>(QStringLiteral("bookScanCoverPreview"));
        cover_fits = row_fits(dialog, spin) && preview != nullptr && preview->width() >= 360 &&
                     shown_inside(dialog.findChild<QWidget*>(QStringLiteral("bookScanStartPagesButton")), dialog) &&
                     spin->value() > 0.0;
      }
      dialog.reject();
    }
    if (!fits || !cover_fits) {
      std::fprintf(stderr, "  %s: scanning step %s (window %d wide, %d before), cover step %s\n", qPrintable(language.code),
                   fits ? "fits" : "does not fit", width_after, width_before, cover_fits ? "fits" : "does not fit");
    }
    CHECK(fits);
    CHECK(cover_fits);
    ++checked;
  }
  CHECK(checked >= 2);
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_cover_margin_ui_tests() {
  return {
      {"ui_book_scan_cover_margin_leaves_the_strips_out", ui_book_scan_cover_margin_leaves_the_strips_out},
      {"ui_book_scan_cover_margin_tilt_turns_and_page_sizes", ui_book_scan_cover_margin_tilt_turns_and_page_sizes},
      {"ui_book_scan_cover_margin_row_follows_the_cover", ui_book_scan_cover_margin_row_follows_the_cover},
      {"ui_book_scan_cover_margin_manifest_key", ui_book_scan_cover_margin_manifest_key},
      {"ui_book_scan_cover_margin_row_fits_in_every_language", ui_book_scan_cover_margin_row_fits_in_every_language},
  };
}
