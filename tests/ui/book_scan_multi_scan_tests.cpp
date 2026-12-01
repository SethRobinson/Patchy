// Scan a Book to PDF, the scanning step's buttons with several scans highlighted
// (docs/book-scan-several-scans.md): Turn Left, Turn Right and the 180 degree turn turn every
// highlighted scan, each from the way it lies, Use changes every highlighted scan that
// holds two pages, and the review step's Edit Scan highlights the scans of every selected
// page. Top of the book stays one setting for the whole book. Driven offscreen through the
// test scanner (PATCHY_FAKE_BOOK_SCANNER) with synthetic pages only.
#include "core/book_scan.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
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
#include <QPushButton>
#include <QTest>
#include <QTransform>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using patchy::test::ui::process_events_until;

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

QImage empty_bed(int width, int height) {
  QImage image(width, height, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  return image;
}

QColor band_color(int id) {
  return QColor::fromHsv((id * 47) % 360, 220, 215);
}

// One page as it reads: paper, text lines, and a colored band across its top whose color
// tells the pages apart and whose place tells which way up the page is.
QColor page_color(double page_x, double page_y, int id) {
  if (page_x > 0.12 && page_x < 0.88 && page_y > 0.08 && page_y < 0.2) {
    return band_color(id);
  }
  if (page_x > 0.15 && page_x < 0.85 && page_y > 0.3 && page_y < 0.9 && static_cast<int>(page_y * 400.0) % 16 < 4) {
    return QColor(40, 40, 40);
  }
  return QColor(238, 238, 238);
}

// An open book, upright: two pages with a fold shadow between them.
void draw_spread(QImage& image, const patchy::OrientedBox& book, int id) {
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(book, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      const double fold = std::abs(lx - book.width / 2.0) / book.width;
      const double page_x = std::fmod(lx, book.width / 2.0) / (book.width / 2.0);
      QColor color = page_color(page_x, ly / book.height, id + (lx < book.width / 2.0 ? 0 : 1));
      if (fold < 0.02) {
        const int value = 150 + static_cast<int>(fold * 4000.0);
        color = QColor(value, value, value);
      }
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
}

void draw_page(QImage& image, const patchy::OrientedBox& page, int id) {
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(page, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      const QColor color = page_color(lx / page.width, ly / page.height, id);
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
}

QString save_scan(const QImage& image, const QString& folder, const QString& name) {
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// The glass of the turn test: 4 x 6 inches at 300 dpi, standing upright.
constexpr int kGlassW = 1200;
constexpr int kGlassH = 1800;
// An open book of 3.6 x 2.4 inches and one of its pages.
constexpr double kSpreadW = 1080.0;
constexpr double kSpreadH = 720.0;

// A spread laid on its side, its top to the left of the glass: one Turn Right makes it upright.
QString write_sideways_spread(const QString& folder, const QString& name, int id, double shift = 0.0) {
  // The upright scene is the glass turned on its side.
  QImage upright = empty_bed(kGlassH, kGlassW);
  draw_spread(upright, {kGlassH / 2.0 + shift, kGlassW / 2.0 - shift, kSpreadW, kSpreadH, 0.0}, id);
  return save_scan(upright.transformed(QTransform().rotate(-90.0)), folder, name);
}

// One page lying upright on the glass.
QString write_upright_page(const QString& folder, const QString& name, int id) {
  QImage image = empty_bed(kGlassW, kGlassH);
  draw_page(image, {kGlassW / 2.0, kGlassH / 2.0, kSpreadW / 2.0, kSpreadH, 0.0}, id);
  return save_scan(image, folder, name);
}

bool close_to(double a, double b, double tolerance) {
  return std::abs(a - b) <= tolerance;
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

QSize upright_size(const patchy::ui::BookProject& book, const patchy::ui::BookScanEntry& scan) {
  const QSize raw = QImageReader(QDir(book.folder).filePath(scan.file)).size();
  return (book.up_turns + scan.extra_turns) % 2 != 0 ? raw.transposed() : raw;
}

std::vector<int> turns_of(const patchy::ui::BookProject& book) {
  std::vector<int> turns;
  for (const auto& scan : book.scans) {
    turns.push_back(scan.extra_turns);
  }
  return turns;
}

// The pages a scan gives, rendered as the PDF would hold them: at the book's page size, or
// at `size` (the book's own size follows every scan, also the ones a test turns).
std::vector<QImage> rendered_scan_pages(const patchy::ui::BookProject& book, int scan,
                                        const patchy::BookPageSize* size = nullptr) {
  std::vector<QImage> pages;
  patchy::ui::BookScanCache cache(book);
  const patchy::BookPageSize page_size = size != nullptr ? *size : patchy::ui::resolved_page_size(book);
  for (const auto& page : patchy::ui::book_page_order(book)) {
    if (page.kind == patchy::ui::BookPageRef::Kind::Scan && page.scan == scan) {
      pages.push_back(patchy::ui::book_image_from_pixels(
          patchy::ui::render_book_page(book, page, page_size, 0, cache, false)));
    }
  }
  return pages;
}

// The same place and size; the angle a detection gives a straight box may differ a little.
bool near_box(const patchy::OrientedBox& a, const patchy::OrientedBox& b, double tolerance) {
  return std::abs(a.center_x - b.center_x) <= tolerance && std::abs(a.center_y - b.center_y) <= tolerance &&
         std::abs(a.width - b.width) <= tolerance && std::abs(a.height - b.height) <= tolerance &&
         std::abs(a.angle_degrees - b.angle_degrees) <= 0.5;
}

// True when the page's colored band lies across its top, and nowhere near its bottom.
bool band_on_top(const QImage& page) {
  if (page.isNull()) {
    return false;
  }
  const auto colored = [&page](double fx, double fy) {
    return page.pixelColor(static_cast<int>(page.width() * fx), static_cast<int>(page.height() * fy)).saturation() > 120;
  };
  return colored(0.5, 0.14) && colored(0.3, 0.14) && !colored(0.5, 0.86) && !colored(0.14, 0.5) && !colored(0.86, 0.5);
}

// A new book without a cover scan, the top of the book pointing up, at the scanning step.
bool start_coverless_book(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Several Scans"));
  dialog.skip_cover();
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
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

QJsonArray saved_scans(const QString& project) {
  return QJsonDocument::fromJson(read_bytes(QDir(project).filePath(QStringLiteral("book.json"))))
      .object()
      .value(QStringLiteral("scans"))
      .toArray();
}

std::vector<int> saved_turns(const QString& project) {
  std::vector<int> turns;
  for (const auto& value : saved_scans(project)) {
    turns.push_back(value.toObject().value(QStringLiteral("turns")).toInt());
  }
  return turns;
}

// The scanning step's controls these tests use.
struct Step {
  QPushButton* left{nullptr};
  QPushButton* right{nullptr};
  QPushButton* half{nullptr};
  QPushButton* scan{nullptr};
  QPushButton* rescan{nullptr};
  QPushButton* select_all{nullptr};
  QComboBox* pages{nullptr};
  QComboBox* use{nullptr};
  QComboBox* up{nullptr};
  QDoubleSpinBox* tilt{nullptr};
  QLabel* status{nullptr};
  QLabel* instruction{nullptr};
  QListWidget* strip{nullptr};

  explicit Step(patchy::ui::BookScanDialog& dialog) {
    const auto button = [&dialog](const char* name) { return dialog.findChild<QPushButton*>(QString::fromLatin1(name)); };
    const auto combo = [&dialog](const char* name) { return dialog.findChild<QComboBox*>(QString::fromLatin1(name)); };
    left = button("bookScanTurnLeftButton");
    right = button("bookScanTurnRightButton");
    half = button("bookScanRotateSpreadButton");
    scan = button("bookScanScanButton");
    rescan = button("bookScanRescanButton");
    select_all = button("bookScanSelectAllButton");
    pages = combo("bookScanPagesCombo");
    use = combo("bookScanUseCombo");
    up = combo("bookScanScanningUpCombo");
    tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
    status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    instruction = dialog.findChild<QLabel*>(QStringLiteral("bookScanInstructionLabel"));
    strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  }

  [[nodiscard]] bool found() const {
    return left != nullptr && right != nullptr && half != nullptr && scan != nullptr && rescan != nullptr &&
           select_all != nullptr && pages != nullptr && use != nullptr && up != nullptr && tilt != nullptr &&
           status != nullptr && instruction != nullptr && strip != nullptr;
  }
};

// Turn Left, Turn Right and the 180 degree turn reach every highlighted scan, each from the
// way it lies; scans that are not highlighted keep their boxes, Use, turn and pages. With
// none highlighted they turn the newest scan, as before, and Top of the book still turns
// the whole book.
void ui_book_scan_turns_reach_every_highlighted_scan() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_several_turn_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_several_turn_project")) + QStringLiteral("/book");
  // Spreads laid on their side (scans 1, 2 and 4) and single pages that lie upright (3, 5).
  QStringList files;
  files << write_sideways_spread(inputs, QStringLiteral("spread-1.png"), 1)
        << write_sideways_spread(inputs, QStringLiteral("spread-2.png"), 3, 6.0)
        << write_upright_page(inputs, QStringLiteral("page-3.png"), 5)
        << write_sideways_spread(inputs, QStringLiteral("spread-4.png"), 6, -4.0)
        << write_upright_page(inputs, QStringLiteral("page-5.png"), 8)
        << write_upright_page(inputs, QStringLiteral("page-6.png"), 9);
  const auto one = patchy::ui::BookScanMode::OnePage;
  const auto two = patchy::ui::BookScanMode::TwoPages;
  patchy::ui::BookProject saved;
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "4x6");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_coverless_book(dialog, project)) {
      CHECK(false);
      return;
    }
    const Step step(dialog);
    CHECK(step.found());
    if (!step.found()) {
      return;
    }
    const auto& book = dialog.project();
    // Two spreads, a single page, a spread, a single page.
    bool scanned = scan_next(dialog, 1) && scan_next(dialog, 2);
    step.pages->setCurrentIndex(1);
    scanned = scanned && scan_next(dialog, 3);
    step.pages->setCurrentIndex(0);
    scanned = scanned && scan_next(dialog, 4);
    step.pages->setCurrentIndex(1);
    scanned = scanned && scan_next(dialog, 5);
    if (!scanned) {
      return;
    }
    CHECK(book.scans[0].page_mode == two && book.scans[2].page_mode == one && book.scans[3].page_mode == two &&
          book.scans[4].page_mode == one && book.up_turns == 0);
    CHECK(turns_of(book) == std::vector<int>({0, 0, 0, 0, 0}));
    const QString one_scan_text = QStringLiteral("Turn This Scan 180 Degrees");
    CHECK(step.half->text() == one_scan_text);

    // Nothing highlighted: the newest scan alone, as before.
    {
      const patchy::ui::BookProject before = book;
      step.right->click();
      CHECK(turns_of(book) == std::vector<int>({0, 0, 0, 0, 1}) && dialog.highlighted_scans().empty());
      CHECK(step.status->text() == QStringLiteral("Scan 5 was turned. The other scans were not changed."));
      for (std::size_t i = 0; i < 4; ++i) {
        CHECK(same_scan(book.scans[i], before.scans[i]));
      }
      step.left->click();
      CHECK(turns_of(book) == std::vector<int>({0, 0, 0, 0, 0}));
    }
    // One highlighted: that scan alone.
    dialog.select_scan_for_editing(1);
    CHECK(step.half->text() == one_scan_text);
    step.right->click();
    CHECK(turns_of(book) == std::vector<int>({0, 1, 0, 0, 0}) && dialog.highlighted_scans() == std::vector<int>({1}));
    step.left->click();
    CHECK(turns_of(book) == std::vector<int>({0, 0, 0, 0, 0}));

    // The three spreads highlighted, the last one shown: one press of Turn Right stands all
    // three upright. The single pages between them are not touched.
    dialog.highlight_scans({0, 1, 3}, 3);
    QApplication::processEvents();
    CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1, 3}) && dialog.selected_scan() == 3);
    // The pictures of this press come before the checks: taken on code from before the
    // change they show one scan turned.
    patchy::test::ui::save_widget_artifact("ui_book_scan_several_before_turn", dialog);
    {
      const patchy::ui::BookProject before = book;
      // One page of 1.8 x 2.4 inches, whatever size the book's pages have at the moment.
      const patchy::BookPageSize single{kSpreadW / 2.0 / kDpi, kSpreadH / kDpi};
      const std::vector<QImage> page_three = rendered_scan_pages(book, 2, &single);
      const std::vector<QImage> page_five = rendered_scan_pages(book, 4, &single);
      CHECK(page_three.size() == 1 && page_five.size() == 1 && band_on_top(page_three.front()));
      const auto order = patchy::ui::book_page_order(book);
      dialog.activateWindow();
      step.scan->setFocus();
      QApplication::processEvents();
      step.right->click();
      QApplication::processEvents();
      patchy::test::ui::save_widget_artifact("ui_book_scan_several_after_turn_right", dialog);
      CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}));
      CHECK(saved_turns(project) == std::vector<int>({1, 1, 0, 1, 0}));
      // The highlight, the scan shown and the focus stay; no wait cursor is left behind.
      CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1, 3}) && dialog.selected_scan() == 3);
      CHECK(dialog.focusWidget() == step.scan && QApplication::overrideCursor() == nullptr);
      CHECK(step.status->text() == QStringLiteral("3 highlighted scans were turned, each from the way it lay. The "
                                                  "other scans were not changed."));
      // Each turned scan was found again, in its own two pages, and stands upright.
      for (const int index : {0, 1, 3}) {
        const auto& scan = book.scans[static_cast<std::size_t>(index)];
        CHECK(upright_size(book, scan) == QSize(kGlassH, kGlassW) && !scan.user_edited && scan.page_mode == two);
        CHECK(close_to(scan.layout.spread.width, kSpreadW, 24.0) && close_to(scan.layout.spread.height, kSpreadH, 24.0));
        CHECK(close_to(scan.layout.gutter, 0.5, 0.03));
        const std::vector<QImage> pages = rendered_scan_pages(book, index);
        CHECK(pages.size() == 2 && band_on_top(pages[0]) && band_on_top(pages[1]));
      }
      // The scans outside the highlight: boxes, Use, turn and rendered pages as they were.
      CHECK(same_scan(book.scans[2], before.scans[2]) && same_scan(book.scans[4], before.scans[4]));
      CHECK(rendered_scan_pages(book, 2, &single) == page_three && rendered_scan_pages(book, 4, &single) == page_five);
      CHECK(patchy::ui::book_page_order(book) == order);
    }

    // What the step says with the three highlighted.
    CHECK(step.half->text() == QStringLiteral("Turn 3 Scans 180 Degrees"));
    CHECK(step.right->toolTip().contains(QStringLiteral("every highlighted scan, each from the way it lies now")) &&
          step.right->toolTip().endsWith(QStringLiteral("Changes the 3 highlighted scans.")));
    CHECK(step.left->toolTip() == step.right->toolTip());
    CHECK(step.half->toolTip().startsWith(QStringLiteral("Turns every highlighted scan upside down")) &&
          step.half->toolTip().endsWith(QStringLiteral("Changes the 3 highlighted scans.")));
    // Tilt and Rescan stay with the scan shown, and say so.
    CHECK(step.tilt->toolTip().contains(QStringLiteral("Changes scan 4, the scan shown.")) &&
          step.tilt->toolTip().endsWith(QStringLiteral("so the other highlighted scans keep theirs.")));
    CHECK(step.rescan->toolTip().startsWith(QStringLiteral("Scans scan 4 again and replaces it.")) &&
          step.rescan->toolTip().endsWith(
              QStringLiteral("Only the scan shown is scanned again: each scan needs its own pages on the glass.")));
    CHECK(step.instruction->text().contains(QStringLiteral("Pages, Use and the turns change all of them")) &&
          step.instruction->text().contains(QStringLiteral("act on scan 4, the one shown")));

    // Scans that start with different turns each turn from their own: a spread at one
    // quarter and a single page at none, a two-page and a one-page scan together.
    dialog.highlight_scans({1, 2}, 2);
    CHECK(step.half->text() == QStringLiteral("Turn 2 Scans 180 Degrees"));
    step.half->click();
    CHECK(turns_of(book) == std::vector<int>({1, 3, 2, 1, 0}));
    CHECK(step.status->text().startsWith(QStringLiteral("2 highlighted scans were turned")));
    CHECK(dialog.highlighted_scans() == std::vector<int>({1, 2}) && dialog.selected_scan() == 2);
    step.half->click();
    CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}));
    {
      const std::vector<QImage> pages = rendered_scan_pages(book, 1);
      CHECK(pages.size() == 2 && band_on_top(pages[0]) && band_on_top(pages[1]));
    }

    // Half a turn of boxes the user set turns the boxes; an untouched scan beside it is
    // found again.
    dialog.select_scan_for_editing(0);
    step.tilt->setValue(1.5);
    CHECK(book.scans[0].user_edited && close_to(book.scans[0].layout.spread.angle_degrees, 1.5, 1e-9));
    dialog.highlight_scans({0, 4}, 0);
    {
      const patchy::ui::BookProject before = book;
      step.half->click();
      CHECK(turns_of(book) == std::vector<int>({3, 1, 0, 1, 2}));
      const QSize size = upright_size(book, book.scans[0]);
      CHECK(book.scans[0].user_edited &&
            same_layout(book.scans[0].layout,
                        patchy::half_turned_spread(before.scans[0].layout, size.width(), size.height())));
      CHECK(!book.scans[4].user_edited && near_box(book.scans[4].layout.spread, before.scans[4].layout.spread, 8.0));
      CHECK(same_scan(book.scans[1], before.scans[1]) && same_scan(book.scans[2], before.scans[2]) &&
            same_scan(book.scans[3], before.scans[3]));
      step.half->click();
      CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}));
      CHECK(same_layout(book.scans[0].layout, before.scans[0].layout, 1e-3));
    }

    // Detection off: half a turn turns every highlighted scan's boxes, edited or not, and
    // a quarter turn still finds each scan's pages again.
    dialog.set_detect_each_scan(false);
    dialog.highlight_scans({1, 3}, 3);
    {
      const patchy::ui::BookProject before = book;
      step.half->click();
      CHECK(turns_of(book) == std::vector<int>({1, 3, 0, 3, 0}));
      for (const std::size_t index : {std::size_t{1}, std::size_t{3}}) {
        const QSize size = upright_size(book, book.scans[index]);
        CHECK(same_layout(book.scans[index].layout,
                          patchy::half_turned_spread(before.scans[index].layout, size.width(), size.height())));
        CHECK(book.scans[index].user_edited == before.scans[index].user_edited);
      }
      step.right->click();
      CHECK(turns_of(book) == std::vector<int>({1, 0, 0, 0, 0}));
      for (const std::size_t index : {std::size_t{1}, std::size_t{3}}) {
        // Sideways again: a tall box found on the scan as the glass holds it.
        CHECK(upright_size(book, book.scans[index]) == QSize(kGlassW, kGlassH) && !book.scans[index].user_edited);
        CHECK(close_to(book.scans[index].layout.spread.width, kSpreadH, 24.0) &&
              close_to(book.scans[index].layout.spread.height, kSpreadW, 24.0));
      }
      step.right->click();
      CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}));
      CHECK(same_scan(book.scans[0], before.scans[0]) && same_scan(book.scans[2], before.scans[2]) &&
            same_scan(book.scans[4], before.scans[4]));
    }
    dialog.set_detect_each_scan(true);

    // Use and a custom page order are what a single scan's turn leaves them: unchanged.
    dialog.select_scan_for_editing(3);
    step.use->setCurrentIndex(1);
    CHECK(book.scans[3].use == patchy::ui::BookPageUse::LeftOnly);
    dialog.finish_scanning();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review);
    dialog.move_review_pages({0}, 2);
    CHECK(book.custom_order.has_value());
    if (auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"))) {
      back->click();
    }
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && book.custom_order.has_value());
    if (dialog.step() != patchy::ui::BookScanDialog::Step::Scanning || !book.custom_order) {
      return;
    }
    {
      const auto order = *book.custom_order;
      dialog.highlight_scans({1, 3}, 1);
      step.half->click();
      CHECK(turns_of(book) == std::vector<int>({1, 3, 0, 3, 0}));
      CHECK(*book.custom_order == order && book.scans[3].use == patchy::ui::BookPageUse::LeftOnly);
      step.half->click();
      CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}) && *book.custom_order == order);
    }

    // Every scan highlighted: all five turn, each from its own turn.
    step.select_all->click();
    CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1, 2, 3, 4}));
    CHECK(step.half->text() == QStringLiteral("Turn 5 Scans 180 Degrees"));
    step.left->click();
    CHECK(turns_of(book) == std::vector<int>({0, 0, 3, 0, 3}));
    CHECK(step.status->text().startsWith(QStringLiteral("5 highlighted scans were turned")));
    step.right->click();
    CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0}));
    CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1, 2, 3, 4}));

    // Top of the book is still one setting for the whole book: with one scan highlighted
    // it turns every scan, and no scan's own turn changes.
    dialog.highlight_scans({0});
    {
      const patchy::ui::BookProject before = book;
      step.up->setCurrentIndex(2);  // Down
      CHECK(book.up_turns == 2 && turns_of(book) == turns_of(before));
      CHECK(step.status->text() == QStringLiteral("Every scan of this book was turned."));
      for (std::size_t i = 0; i < book.scans.size(); ++i) {
        const QSize size = upright_size(book, book.scans[i]);
        CHECK(same_layout(book.scans[i].layout,
                          patchy::half_turned_spread(before.scans[i].layout, size.width(), size.height())));
      }
      CHECK(dialog.highlighted_scans() == std::vector<int>({0}));
      step.up->setCurrentIndex(0);  // Up
      CHECK(book.up_turns == 0 && turns_of(book) == turns_of(before));
    }

    // While a scan runs nothing turns; and the cover is no page scan (none here).
    dialog.highlight_scans({0, 1});
    {
      const EnvGuard slow("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "250");
      // A press with the mouse first: the focus is on the button, and Space still scans.
      dialog.activateWindow();
      QTest::mouseClick(step.right, Qt::LeftButton, Qt::NoModifier, step.right->rect().center());
      QApplication::processEvents();
      CHECK(turns_of(book) == std::vector<int>({2, 2, 0, 1, 0}));
      CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1}));
      CHECK(dialog.focusWidget() == step.right);
      QTest::keyClick(step.right, Qt::Key_Space);
      CHECK(process_events_until([&dialog] { return dialog.scan_in_progress(); }, 2000));
      const std::vector<int> running = turns_of(book);
      dialog.turn_selected_scan(1);
      dialog.turn_selected_scan(2);
      CHECK(turns_of(book) == running);
      wait_for_scan(dialog);
      QApplication::processEvents();
    }
    // The key scanned the next page and did not press the turn button again.
    CHECK(dialog.last_error().isEmpty() && book.scans.size() == 6);
    if (book.scans.size() != 6) {
      return;
    }
    CHECK(turns_of(book) == std::vector<int>({2, 2, 0, 1, 0, 0}) && dialog.highlighted_scans().empty());
    dialog.highlight_scans({0, 1});
    step.left->click();
    CHECK(turns_of(book) == std::vector<int>({1, 1, 0, 1, 0, 0}));
    dialog.back_to_next_pages();
    saved = book;
    dialog.reject();
  }
  // Saved and continued: every scan with the turn, boxes and Use it had.
  CHECK(saved_turns(project) == std::vector<int>({1, 1, 0, 1, 0, 0}));
  const auto loaded = patchy::ui::load_book_project(project, nullptr);
  CHECK(loaded.has_value() && loaded->scans.size() == saved.scans.size());
  if (!loaded || loaded->scans.size() != saved.scans.size()) {
    return;
  }
  for (std::size_t i = 0; i < saved.scans.size(); ++i) {
    CHECK(same_scan(loaded->scans[i], saved.scans[i]));
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", "unused.png");
  patchy::ui::BookScanDialog resumed(nullptr);
  resumed.set_quiet(true);
  resumed.show();
  resumed.set_project_folder(project);
  resumed.continue_book();
  QApplication::processEvents();
  CHECK(resumed.project().scans.size() == saved.scans.size());
  for (std::size_t i = 0; i < std::min(saved.scans.size(), resumed.project().scans.size()); ++i) {
    CHECK(same_scan(resumed.project().scans[i], saved.scans[i]));
  }
  resumed.reject();
}

// The glass of the Use test: 3 x 2 inches. An open book is 2.4 x 1.6 inches.
constexpr int kBedW = 900;
constexpr int kBedH = 600;

QString write_cover(const QString& folder) {
  QImage image = empty_bed(kBedW, kBedH);
  const patchy::OrientedBox book{450.0, 300.0, 720.0, 480.0, 0.0};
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
  return save_scan(image, folder, QStringLiteral("cover.png"));
}

QString write_spread(const QString& folder, int k) {
  QImage image = empty_bed(kBedW, kBedH);
  const double shift = (k % 2 == 0 ? -1.0 : 1.0) * 3.0 * (k % 5);
  draw_spread(image, {450.0 + shift, 300.0 - shift / 2.0, 720.0, 480.0, 0.0}, k * 2);
  return save_scan(image, folder, QStringLiteral("spread-%1.png").arg(k));
}

// A new book with its cover scanned, at the scanning step, two pages per scan.
bool start_book_with_cover(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Several Scans"));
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
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning;
}

std::vector<patchy::ui::BookPageUse> uses_of(const patchy::ui::BookProject& book) {
  std::vector<patchy::ui::BookPageUse> uses;
  for (const auto& scan : book.scans) {
    uses.push_back(scan.use);
  }
  return uses;
}

// Scans 1, 2, 3 and 5 hold two pages, scan 4 one page.
bool scan_use_book(patchy::ui::BookScanDialog& dialog, const Step& step) {
  bool scanned = scan_next(dialog, 1) && scan_next(dialog, 2) && scan_next(dialog, 3);
  step.pages->setCurrentIndex(1);
  scanned = scanned && scan_next(dialog, 4);
  step.pages->setCurrentIndex(0);
  return scanned && scan_next(dialog, 5);
}

// Use reaches every highlighted scan that holds two pages and leaves one-page scans alone;
// it shows Mixed while the two-page ones differ, and with none highlighted it changes the
// newest scan, as before.
void ui_book_scan_use_reaches_highlighted_two_page_scans() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_several_use_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_several_use_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 6; ++k) {
    files << write_spread(inputs, k);
  }
  const auto both = patchy::ui::BookPageUse::Both;
  const auto left = patchy::ui::BookPageUse::LeftOnly;
  const auto right = patchy::ui::BookPageUse::RightOnly;
  using Uses = std::vector<patchy::ui::BookPageUse>;
  patchy::ui::BookProject saved;
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project)) {
      CHECK(false);
      return;
    }
    const Step step(dialog);
    CHECK(step.found());
    if (!step.found() || !scan_use_book(dialog, step)) {
      return;
    }
    const auto& book = dialog.project();
    CHECK(book.scans[3].page_mode == patchy::ui::BookScanMode::OnePage && uses_of(book) == Uses(5, both));
    // Front cover, 2 + 2 + 2 + 1 + 2 pages, back cover.
    CHECK(step.strip->count() == 11);

    // Nothing highlighted: the newest scan alone.
    CHECK(!step.use->isHidden() && step.use->currentIndex() == 0);
    step.use->setCurrentIndex(1);
    CHECK(uses_of(book) == Uses({both, both, both, both, left}) && step.strip->count() == 10);
    step.use->setCurrentIndex(0);
    CHECK(uses_of(book) == Uses(5, both));

    // Two spreads highlighted: both change, with one save.
    dialog.highlight_scans({0, 1}, 1);
    CHECK(!step.use->isHidden() && step.use->currentIndex() == 0);
    CHECK(step.use->toolTip().contains(QStringLiteral("each highlighted scan that holds two pages")) &&
          step.use->toolTip().endsWith(QStringLiteral("Changes the 2 highlighted scans.")));
    {
      const patchy::ui::BookProject before = book;
      step.use->setCurrentIndex(1);
      CHECK(uses_of(book) == Uses({left, left, both, both, both}));
      CHECK(step.status->text() == QStringLiteral("Left page only is now set for 2 of the highlighted scans."));
      CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1}) && dialog.selected_scan() == 1);
      CHECK(step.use->currentIndex() == 1 && step.strip->count() == 9);
      // Nothing else of a scan changes with its Use choice.
      for (std::size_t i = 0; i < book.scans.size(); ++i) {
        CHECK(same_layout(book.scans[i].layout, before.scans[i].layout) &&
              book.scans[i].user_edited == before.scans[i].user_edited &&
              book.scans[i].extra_turns == before.scans[i].extra_turns);
      }
      const QJsonArray entries = saved_scans(project);
      CHECK(entries.size() == 5 && entries[0].toObject().value(QStringLiteral("use")).toString() == QStringLiteral("left") &&
            entries[1].toObject().value(QStringLiteral("use")).toString() == QStringLiteral("left") &&
            entries[2].toObject().value(QStringLiteral("use")).toString() == QStringLiteral("both"));
    }

    // A spread with Left only, the single page (shown) and a spread with both pages: the
    // row is there for the two spreads, shows Mixed, and any choice applies to them. The
    // single page is left alone.
    dialog.highlight_scans({0, 3, 4}, 3);
    CHECK(dialog.selected_scan() == 3);
    CHECK(!step.use->isHidden());
    CHECK(step.use->currentIndex() == -1 && step.use->currentText().isEmpty() &&
          step.use->placeholderText() == QStringLiteral("Mixed"));
    {
      const patchy::ui::BookScanEntry single = book.scans[3];
      step.use->setCurrentIndex(2);
      CHECK(uses_of(book) == Uses({right, left, both, both, right}));
      CHECK(same_scan(book.scans[3], single));
      CHECK(step.status->text() == QStringLiteral("Right page only is now set for 2 of the highlighted scans."));
      CHECK(step.use->currentIndex() == 2 && dialog.highlighted_scans() == std::vector<int>({0, 3, 4}));
    }
    // Only a single page highlighted: it has no sides, so there is no Use row.
    dialog.select_scan_for_editing(3);
    CHECK(step.use->isHidden());
    // Mixed to Both pages, three spreads at once.
    dialog.highlight_scans({0, 1, 2}, 2);
    CHECK(step.use->currentIndex() == -1);
    step.use->setCurrentIndex(0);
    CHECK(uses_of(book) == Uses({both, both, both, both, right}));
    CHECK(step.status->text() == QStringLiteral("Both pages is now set for 3 of the highlighted scans."));
    // One highlighted: that scan, and the tooltip names it.
    dialog.select_scan_for_editing(1);
    CHECK(step.use->toolTip().endsWith(QStringLiteral("Changes scan 2, the scan shown.")));
    step.use->setCurrentIndex(2);
    CHECK(uses_of(book) == Uses({both, right, both, both, right}));

    // A custom page order is not touched by Use.
    dialog.finish_scanning();
    dialog.move_review_pages({1}, 3);
    if (auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"))) {
      back->click();
    }
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && book.custom_order.has_value());
    if (dialog.step() != patchy::ui::BookScanDialog::Step::Scanning || !book.custom_order) {
      return;
    }
    {
      const auto order = *book.custom_order;
      dialog.highlight_scans({0, 2}, 2);
      step.use->setCurrentIndex(1);
      CHECK(uses_of(book) == Uses({left, right, left, both, right}) && *book.custom_order == order);
    }

    // The cover shown: no Use, no turns, and neither does anything.
    dialog.select_cover_for_editing();
    CHECK(dialog.cover_selected() && step.use->isHidden() && step.left->isHidden() && step.half->isHidden());
    {
      const patchy::ui::BookProject before = book;
      dialog.turn_selected_scan(1);
      dialog.turn_selected_scan(2);
      CHECK(turns_of(book) == turns_of(before) && uses_of(book) == uses_of(before));
      for (std::size_t i = 0; i < book.scans.size(); ++i) {
        CHECK(same_scan(book.scans[i], before.scans[i]));
      }
    }
    dialog.back_to_next_pages();
    saved = book;
    dialog.reject();
  }
  const auto loaded = patchy::ui::load_book_project(project, nullptr);
  CHECK(loaded.has_value() && loaded->scans.size() == 5);
  if (loaded && loaded->scans.size() == 5) {
    CHECK(uses_of(*loaded) == Uses({left, right, left, both, right}));
    CHECK(loaded->custom_order == saved.custom_order);
  }
}

// The review step with several pages selected: Delete, Turn 180 Degrees and the pages' own
// output reach every selected page, and Edit Scan shows the scanning step with the scans of
// all of them highlighted.
void ui_book_scan_review_buttons_reach_selected_pages() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_several_review_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_several_review_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 5; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  const Step step(dialog);
  CHECK(step.found());
  if (!step.found() || !scan_use_book(dialog, step)) {
    return;
  }
  const auto& book = dialog.project();
  dialog.finish_scanning();
  auto* list = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPagesList"));
  auto* edit = dialog.findChild<QPushButton*>(QStringLiteral("bookScanEditPageButton"));
  auto* rotate = dialog.findChild<QPushButton*>(QStringLiteral("bookScanRotatePagesButton"));
  auto* remove = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeletePagesButton"));
  auto* output = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPageOutputCombo"));
  const bool found = list != nullptr && edit != nullptr && rotate != nullptr && remove != nullptr && output != nullptr;
  CHECK(found && dialog.step() == patchy::ui::BookScanDialog::Step::Review);
  if (!found) {
    return;
  }
  // Front cover, pages 1 to 9 (scans 1 to 5: 2, 2, 2, 1 and 2 pages), back cover.
  CHECK(list->count() == 11);
  const auto select = [list](const std::vector<int>& rows, int current) {
    list->clearSelection();
    for (const int row : rows) {
      list->item(row)->setSelected(true);
    }
    list->setCurrentRow(current, QItemSelectionModel::NoUpdate);
    QApplication::processEvents();
  };
  const auto back_to_review = [&dialog] {
    dialog.back_to_next_pages();
    dialog.finish_scanning();
    QApplication::processEvents();
  };

  // Edit Scan with one page selected: its scan alone, as before.
  select({3}, 3);
  edit->click();
  CHECK(process_events_until([&dialog] { return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning; }, 2000));
  CHECK(dialog.highlighted_scans() == std::vector<int>({1}) && dialog.selected_scan() == 1);
  back_to_review();

  // Pages of scans 1 and 4 and both pages of scan 3 selected, the page of scan 4 current:
  // those three scans are highlighted and scan 4 is in the editor.
  select({1, 5, 6, 7}, 7);
  edit->click();
  CHECK(process_events_until([&dialog] { return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning; }, 2000));
  CHECK(dialog.highlighted_scans() == std::vector<int>({0, 2, 3}) && dialog.selected_scan() == 3);
  CHECK(step.half->text() == QStringLiteral("Turn 3 Scans 180 Degrees"));
  // A cover among the selected pages is no scan and stays out; a cover as the current page
  // is shown alone.
  back_to_review();
  select({0, 1, 3}, 3);
  edit->click();
  CHECK(process_events_until([&dialog] { return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning; }, 2000));
  CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1}) && dialog.selected_scan() == 1 && !dialog.cover_selected());
  back_to_review();
  select({0, 1, 3}, 0);
  edit->click();
  CHECK(process_events_until([&dialog] { return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning; }, 2000));
  CHECK(dialog.cover_selected() && dialog.highlighted_scans().empty());
  back_to_review();

  // Turn 180 Degrees, the pages' own output and Delete reach every selected page.
  select({2, 4}, 4);
  rotate->click();
  QApplication::processEvents();
  CHECK(book.custom_order.has_value());
  if (!book.custom_order) {
    return;
  }
  CHECK((*book.custom_order)[2].turns == 2 && (*book.custom_order)[4].turns == 2 && (*book.custom_order)[3].turns == 0);
  select({2, 4}, 4);
  output->setCurrentIndex(output->findData(static_cast<int>(patchy::BookOutputMode::Grayscale)));
  QApplication::processEvents();
  CHECK((*book.custom_order)[2].output == patchy::BookOutputMode::Grayscale &&
        (*book.custom_order)[4].output == patchy::BookOutputMode::Grayscale && !(*book.custom_order)[3].output);
  select({2, 4}, 4);
  remove->click();
  QApplication::processEvents();
  CHECK(book.custom_order->size() == 9 && list->count() == 9);
  dialog.reject();
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_multi_scan_ui_tests() {
  return {
      {"ui_book_scan_turns_reach_every_highlighted_scan", ui_book_scan_turns_reach_every_highlighted_scan},
      {"ui_book_scan_use_reaches_highlighted_two_page_scans", ui_book_scan_use_reaches_highlighted_two_page_scans},
      {"ui_book_scan_review_buttons_reach_selected_pages", ui_book_scan_review_buttons_reach_selected_pages},
  };
}
