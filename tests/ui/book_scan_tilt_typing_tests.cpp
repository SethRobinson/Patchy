// Scan a Book to PDF, numbers typed into the two Tilt boxes (docs/book-scan-typed-numbers.md):
// a number typed key by key is applied when it is finished and is kept whole, and a number
// left in the box goes to the scan or cover that was shown while it was typed, never to
// another one. Driven offscreen through the test scanner (PATCHY_FAKE_BOOK_SCANNER) with
// real key and mouse events and synthetic pages only.
#include "core/book_scan.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/scanner_session.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_qss.hpp"
#include "spin_button_checks.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QRegion>
#include <QScopeGuard>
#include <QTest>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

using patchy::test::ui::process_events_until;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kDpi = 300;
// The glass of these tests: 3 x 2 inches. An open book is 2.4 x 1.6 inches.
constexpr int kBedW = 900;
constexpr int kBedH = 600;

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

QByteArray saved_book(const QString& project) {
  return read_bytes(QDir(project).filePath(QStringLiteral("book.json")));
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

QImage empty_bed() {
  QImage image(kBedW, kBedH, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  return image;
}

// A cover on the glass: one colored block, `name` its file. `width` 720 is the open book's
// outside, 360 one cover of a book scanned one cover at a time.
QString write_cover(const QString& folder, const QString& name, double width = 720.0, const QColor& color = QColor(40, 70, 150)) {
  QImage image = empty_bed();
  const patchy::OrientedBox book{450.0, 300.0, width, 480.0, 0.0};
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (local_point(book, x + 0.5, y + 0.5, lx, ly)) {
        row[x * 3] = static_cast<uchar>(color.red());
        row[x * 3 + 1] = static_cast<uchar>(color.green());
        row[x * 3 + 2] = static_cast<uchar>(color.blue());
      }
    }
  }
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// Spread `k`: two pages with a fold shadow, text lines and a colored band across the top of
// each page. Each spread lies at its own angle on the glass, so every scan starts with
// another Tilt.
QString write_spread(const QString& folder, int k) {
  QImage image = empty_bed();
  const double tilt = k % 3 == 1 ? 0.0 : k % 3 == 2 ? 4.0 : -3.0;
  const patchy::OrientedBox book{450.0, 300.0, 700.0, 460.0, tilt};
  const QColor band = QColor::fromHsv((k * 47) % 360, 200, 210);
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
      const bool inside = page_x > 0.2 && page_x < 0.85;
      if (inside && ly > book.height * 0.3 && ly < book.height * 0.85 && static_cast<int>(ly) % 16 < 4) {
        value = 40;
      }
      QColor color(value, value, value);
      if (inside && ly > book.height * 0.1 && ly < book.height * 0.2) {
        color = band;
      }
      row[x * 3] = static_cast<uchar>(color.red());
      row[x * 3 + 1] = static_cast<uchar>(color.green());
      row[x * 3 + 2] = static_cast<uchar>(color.blue());
    }
  }
  const QString path = QDir(folder).filePath(QStringLiteral("spread-%1.png").arg(k));
  image.save(path, "PNG");
  return path;
}

bool close_to(double a, double b) {
  return std::abs(a - b) < 1e-6;
}

bool same_box(const patchy::OrientedBox& a, const patchy::OrientedBox& b) {
  return close_to(a.center_x, b.center_x) && close_to(a.center_y, b.center_y) && close_to(a.width, b.width) &&
         close_to(a.height, b.height) && std::abs(a.angle_degrees - b.angle_degrees) < 1e-9;
}

// Everything a scan holds but its file's bytes.
bool same_scan(const patchy::ui::BookScanEntry& a, const patchy::ui::BookScanEntry& b) {
  return a.file == b.file && a.dpi == b.dpi && a.capture_mode == b.capture_mode && a.page_mode == b.page_mode &&
         a.extra_turns == b.extra_turns && a.area == b.area && a.user_edited == b.user_edited && a.use == b.use &&
         same_box(a.layout.spread, b.layout.spread) && std::abs(a.layout.gutter - b.layout.gutter) < 1e-9;
}

bool same_cover(const std::optional<patchy::ui::BookCover>& a, const std::optional<patchy::ui::BookCover>& b) {
  if (!a || !b) {
    return a.has_value() == b.has_value();
  }
  return a->file == b->file && a->user_edited == b->user_edited && same_box(a->layout.outline, b->layout.outline) &&
         close_to(a->layout.spine_left, b->layout.spine_left) && close_to(a->layout.spine_right, b->layout.spine_right);
}

// Every scan but `except` (none: -1) and both covers are as in `before`.
bool others_unchanged(const patchy::ui::BookProject& now, const patchy::ui::BookProject& before, int except,
                      bool covers = true) {
  if (now.scans.size() != before.scans.size()) {
    return false;
  }
  for (std::size_t i = 0; i < now.scans.size(); ++i) {
    if (static_cast<int>(i) != except && !same_scan(now.scans[i], before.scans[i])) {
      return false;
    }
  }
  return !covers || (same_cover(now.cover, before.cover) && same_cover(now.back_cover, before.back_cover));
}

// The cover scanned (the test scanner's first image) and the cover step shown. `separate`:
// covers one at a time, the first image the front cover.
bool start_book(patchy::ui::BookScanDialog& dialog, const QString& project, bool separate = false) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Tilt Typing Test"));
  dialog.set_cover_style(separate ? patchy::ui::BookCoverStyle::Separate : patchy::ui::BookCoverStyle::Spread);
  dialog.start_cover_scan();
  wait_for_scan(dialog);
  if (dialog.step() != patchy::ui::BookScanDialog::Step::Cover) {
    return false;
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  if (auto* color = dialog.findChild<QComboBox*>(QStringLiteral("bookScanColorCombo"))) {
    color->setCurrentIndex(0);
  }
  // The whole glass for every scan: a rescan then lies where the scan before it lay.
  if (auto* area = dialog.findChild<QComboBox*>(QStringLiteral("bookScanAreaCombo"))) {
    area->setCurrentIndex(1);
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
  }
  QApplication::processEvents();
  return true;
}

bool to_scanning(patchy::ui::BookScanDialog& dialog) {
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

// The number as the box writes it, with the locale's decimal point and minus sign.
QString number_text(double value) {
  return QLocale().toString(value, 'f', 1);
}

// What the box shows for `value`.
QString box_text(const QDoubleSpinBox& spin, double value) {
  return number_text(value) + spin.suffix();
}

// The box shows `angle`, to its one decimal.
bool shows(const QDoubleSpinBox& spin, double angle) {
  return std::abs(spin.value() - angle) < 0.0501;
}

// Types `text` over the number a box shows, one key at a time, and leaves it there: no
// Enter, no change of focus. The number alone is selected first, as Tab into the box or
// Ctrl+A selects it.
void type_text(QDoubleSpinBox& spin, const QString& text) {
  auto* edit = spin.findChild<QLineEdit*>();
  CHECK(edit != nullptr);
  if (edit == nullptr) {
    return;
  }
  spin.setFocus();
  spin.selectAll();
  for (const QChar key : text) {
    QTest::keyClicks(edit, QString(key));
    QApplication::processEvents();
  }
}

void type_number(QDoubleSpinBox& spin, double value) {
  type_text(spin, number_text(value));
}

void press_enter(QDoubleSpinBox& spin) {
  QTest::keyClick(&spin, Qt::Key_Return);
  QApplication::processEvents();
}

void click_page(QListWidget& strip, int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  strip.scrollToItem(strip.item(row));
  QApplication::processEvents();
  QTest::mouseClick(strip.viewport(), Qt::LeftButton, modifiers, strip.visualItemRect(strip.item(row)).center());
  QApplication::processEvents();
}

// A click on the strip's empty space. False when there is none to click.
bool click_empty(QListWidget& strip) {
  QRegion empty(strip.viewport()->rect());
  for (int row = 0; row < strip.count(); ++row) {
    empty -= strip.visualItemRect(strip.item(row));
  }
  QRect largest;
  for (const QRect& rect : empty) {
    if (qint64(rect.width()) * rect.height() > qint64(largest.width()) * largest.height()) {
      largest = rect;
    }
  }
  const bool clickable = !largest.isEmpty() && strip.itemAt(largest.center()) == nullptr;
  CHECK(clickable);
  if (!clickable) {
    return false;
  }
  QTest::mouseClick(strip.viewport(), Qt::LeftButton, Qt::NoModifier, largest.center());
  QApplication::processEvents();
  return true;
}

// A decimal typed key by key into each Tilt box is kept whole and applied when the typing
// is finished: by Enter, which does nothing else, and by leaving the box. A negative
// decimal too. The arrows apply at once. A number begun and text that was not changed
// change nothing. The book and book.json hold what the box shows.
void ui_book_scan_tilt_typed_decimal_is_kept() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_tilt_typing_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_tilt_typing_project")) + QStringLiteral("/book");
  const QStringList files{write_cover(inputs, QStringLiteral("cover.png")), write_spread(inputs, 1),
                          write_spread(inputs, 2), write_spread(inputs, 3)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry_preference = manager.preference();
  const auto restore_theme = qScopeGuard([&manager, entry_preference] {
    manager.set_preference(entry_preference, /*persist=*/false);
  });
  patchy::ui::BookScanDialog dialog(nullptr);
  // A failed check may leave a number typed in a box: the window is closed as a user closes it.
  const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
  if (!start_book(dialog, project)) {
    CHECK(false);
    return;
  }
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  dialog.activateWindow();
  const auto& book = dialog.project();
  auto* cover_tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverTiltSpin"));
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* direction = dialog.findChild<QComboBox*>(QStringLiteral("bookScanDirectionCombo"));
  auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  CHECK(cover_tilt != nullptr && tilt != nullptr && direction != nullptr && pages != nullptr && strip != nullptr);
  if (cover_tilt == nullptr || tilt == nullptr || direction == nullptr || pages == nullptr || strip == nullptr) {
    return;
  }
  const auto saved = [&project] { return patchy::ui::load_book_project(project, nullptr); };

  // Step 2, the cover's Tilt.
  const auto cover_angle = [&book] { return book.cover->layout.outline.angle_degrees; };
  CHECK(book.cover.has_value() && !book.cover->user_edited);
  if (!book.cover) {
    return;
  }
  const double cover_start = cover_angle();
  // Text that was not changed changes nothing: into the box, the number selected, out again.
  const QByteArray untouched = saved_book(project);
  cover_tilt->setFocus();
  cover_tilt->selectAll();
  direction->setFocus();
  QApplication::processEvents();
  CHECK(close_to(cover_angle(), cover_start) && !book.cover->user_edited && saved_book(project) == untouched);
  // 1.5, key by key. Nothing is applied while it is typed; Enter applies it and does nothing
  // else: the step stays, no scan starts.
  type_number(*cover_tilt, 1.5);
  std::fprintf(stderr, "  step 2, 1.5 typed key by key, before Enter: cover %.2f (box shows \"%s\")\n", cover_angle(),
               qPrintable(cover_tilt->text()));
  CHECK(close_to(cover_angle(), cover_start) && !book.cover->user_edited);
  press_enter(*cover_tilt);
  std::fprintf(stderr, "  step 2, after Enter: cover %.2f (box shows \"%s\"), step %d, scanning %d\n", cover_angle(),
               qPrintable(cover_tilt->text()), static_cast<int>(dialog.step()), dialog.scan_in_progress() ? 1 : 0);
  CHECK(close_to(cover_angle(), 1.5) && book.cover->user_edited && cover_tilt->text() == box_text(*cover_tilt, 1.5));
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Cover && !dialog.scan_in_progress());
  CHECK(saved().has_value() && close_to(saved()->cover->layout.outline.angle_degrees, 1.5));
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact("ui_book_scan_tilt_typing_cover_step", dialog);
  // A negative decimal, finished by leaving the box.
  type_number(*cover_tilt, -2.5);
  CHECK(close_to(cover_angle(), 1.5));
  direction->setFocus();
  QApplication::processEvents();
  CHECK(close_to(cover_angle(), -2.5) && cover_tilt->text() == box_text(*cover_tilt, -2.5));
  // The arrows apply at once, a number still typed included.
  cover_tilt->setFocus();
  QTest::keyClick(cover_tilt, Qt::Key_Up);
  QApplication::processEvents();
  CHECK(close_to(cover_angle(), -1.5));
  type_number(*cover_tilt, 3.5);
  QTest::keyClick(cover_tilt, Qt::Key_Down);
  QApplication::processEvents();
  CHECK(close_to(cover_angle(), 2.5) && cover_tilt->text() == box_text(*cover_tilt, 2.5));
  // A number begun and not finished changes nothing.
  const QByteArray before_minus = saved_book(project);
  type_text(*cover_tilt, QLocale().negativeSign());
  direction->setFocus();
  QApplication::processEvents();
  CHECK(close_to(cover_angle(), 2.5) && cover_tilt->text() == box_text(*cover_tilt, 2.5) &&
        saved_book(project) == before_minus);

  // Step 3, a scan's Tilt.
  if (!to_scanning(dialog) || !scan_next(dialog, 1) || !scan_next(dialog, 2)) {
    CHECK(false);
    return;
  }
  dialog.activateWindow();
  const auto angle = [&book](std::size_t scan) { return book.scans[scan].layout.spread.angle_degrees; };
  // The two scans lie at different angles, so a number on the wrong scan shows.
  CHECK(std::abs(angle(0) - angle(1)) > 1.0);
  const patchy::ui::BookProject start = book;
  CHECK(!book.scans[1].user_edited && dialog.selected_scan() == 1 && shows(*tilt, angle(1)));
  // Text that was not changed changes nothing.
  const QByteArray scans_untouched = saved_book(project);
  tilt->setFocus();
  tilt->selectAll();
  pages->setFocus();
  QApplication::processEvents();
  CHECK(others_unchanged(book, start, -1) && saved_book(project) == scans_untouched);
  // 1.5, key by key, for the newest scan.
  type_number(*tilt, 1.5);
  std::fprintf(stderr, "  step 3, 1.5 typed key by key, before Enter: scan 2 at %.2f (box shows \"%s\")\n", angle(1),
               qPrintable(tilt->text()));
  CHECK(close_to(angle(1), start.scans[1].layout.spread.angle_degrees) && !book.scans[1].user_edited);
  press_enter(*tilt);
  std::fprintf(stderr, "  step 3, after Enter: scan 2 at %.2f (box shows \"%s\"), scans %d, scanning %d\n", angle(1),
               qPrintable(tilt->text()), static_cast<int>(book.scans.size()), dialog.scan_in_progress() ? 1 : 0);
  CHECK(close_to(angle(1), 1.5) && book.scans[1].user_edited && tilt->text() == box_text(*tilt, 1.5));
  // Enter did not press Scan.
  CHECK(!dialog.scan_in_progress() && book.scans.size() == 2 && dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
  CHECK(others_unchanged(book, start, 1));
  CHECK(saved().has_value() && close_to(saved()->scans[1].layout.spread.angle_degrees, 1.5) &&
        close_to(saved()->scans[0].layout.spread.angle_degrees, angle(0)));
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact("ui_book_scan_tilt_typing_scanning_step", dialog);
  wait_for_scan(dialog);
  // A negative decimal, finished by leaving the box.
  type_number(*tilt, -2.5);
  CHECK(close_to(angle(1), 1.5));
  pages->setFocus();
  QApplication::processEvents();
  CHECK(close_to(angle(1), -2.5) && tilt->text() == box_text(*tilt, -2.5) && others_unchanged(book, start, 1));
  // The arrows apply at once.
  tilt->setFocus();
  QTest::keyClick(tilt, Qt::Key_Up);
  QApplication::processEvents();
  CHECK(close_to(angle(1), -1.5));
  type_number(*tilt, 3.5);
  QTest::keyClick(tilt, Qt::Key_Down);
  QApplication::processEvents();
  CHECK(close_to(angle(1), 2.5) && tilt->text() == box_text(*tilt, 2.5));
  // A number begun and not finished changes nothing.
  const QByteArray before_minus_scan = saved_book(project);
  type_text(*tilt, QLocale().negativeSign());
  pages->setFocus();
  QApplication::processEvents();
  CHECK(close_to(angle(1), 2.5) && tilt->text() == box_text(*tilt, 2.5) && saved_book(project) == before_minus_scan);
  // The same number typed again is no edit: an untouched scan stays untouched.
  click_page(*strip, 1);
  CHECK(dialog.selected_scan() == 0 && !book.scans[0].user_edited);
  type_text(*tilt, number_text(tilt->value()));
  press_enter(*tilt);
  CHECK(!book.scans[0].user_edited && others_unchanged(book, start, 1));
  CHECK(saved().has_value() && close_to(saved()->scans[1].layout.spread.angle_degrees, 2.5) &&
        close_to(saved()->cover->layout.outline.angle_degrees, 2.5));
}

// The angles book.json holds are the book's.
bool saved_matches(const QString& project, const patchy::ui::BookProject& book) {
  const auto saved = patchy::ui::load_book_project(project, nullptr);
  if (!saved || saved->scans.size() != book.scans.size() || saved->cover.has_value() != book.cover.has_value() ||
      saved->back_cover.has_value() != book.back_cover.has_value()) {
    return false;
  }
  for (std::size_t i = 0; i < book.scans.size(); ++i) {
    if (!close_to(saved->scans[i].layout.spread.angle_degrees, book.scans[i].layout.spread.angle_degrees) ||
        saved->scans[i].user_edited != book.scans[i].user_edited) {
      return false;
    }
  }
  return (!book.cover || close_to(saved->cover->layout.outline.angle_degrees, book.cover->layout.outline.angle_degrees)) &&
         (!book.back_cover ||
          close_to(saved->back_cover->layout.outline.angle_degrees, book.back_cover->layout.outline.angle_degrees));
}

// The number typed for scan `scan` reached it, as the user's edit, and nothing else changed
// since `before`, in the book and in book.json.
void expect_scan_tilt(const patchy::ui::BookProject& book, const patchy::ui::BookProject& before, int scan,
                      double number, const QString& project, const char* what) {
  const bool in_range = scan >= 0 && scan < static_cast<int>(book.scans.size());
  const bool ok = in_range && close_to(book.scans[static_cast<std::size_t>(scan)].layout.spread.angle_degrees, number) &&
                  book.scans[static_cast<std::size_t>(scan)].user_edited && others_unchanged(book, before, scan) &&
                  saved_matches(project, book);
  if (!ok) {
    std::fprintf(stderr, "  typed Tilt, %s: scan %d holds %.2f, expected %.2f\n", what, scan + 1,
                 in_range ? book.scans[static_cast<std::size_t>(scan)].layout.spread.angle_degrees : 0.0, number);
    for (std::size_t i = 0; i < book.scans.size() && i < before.scans.size(); ++i) {
      std::fprintf(stderr, "    scan %d: %.2f, was %.2f\n", static_cast<int>(i) + 1,
                   book.scans[i].layout.spread.angle_degrees, before.scans[i].layout.spread.angle_degrees);
    }
  }
  CHECK(ok);
}

// The same for a cover: the front cover (or the one scan of both), or the back cover.
void expect_cover_tilt(const patchy::ui::BookProject& book, const patchy::ui::BookProject& before, bool back,
                       double number, const QString& project, const char* what) {
  const auto& cover = back ? book.back_cover : book.cover;
  const auto& other = back ? book.cover : book.back_cover;
  const auto& other_before = back ? before.cover : before.back_cover;
  const bool ok = cover.has_value() && close_to(cover->layout.outline.angle_degrees, number) && cover->user_edited &&
                  others_unchanged(book, before, -1, false) && same_cover(other, other_before) &&
                  saved_matches(project, book);
  if (!ok) {
    std::fprintf(stderr, "  typed Tilt, %s: the %s cover holds %.2f, expected %.2f\n", what, back ? "back" : "front",
                 cover ? cover->layout.outline.angle_degrees : 0.0, number);
  }
  CHECK(ok);
}

// A number typed into the scanning step's Tilt and left there goes to the scan or cover
// that was shown while it was typed, whatever shows another one next: a click on another
// page, Ctrl and Shift clicks, the empty click, Back to Next Pages, Select All Scans, the
// cover and back, a new scan, a scan that arrives while the number is typed, the review
// step, and closing the window. With several scans highlighted it reaches the scan shown alone.
void ui_book_scan_tilt_typed_goes_to_the_scan_shown() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_tilt_shown_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_tilt_shown_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs, QStringLiteral("cover.png"))};
  for (int k = 1; k <= 5; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  patchy::ui::BookScanDialog dialog(nullptr);
  const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
  if (!start_book(dialog, project) || !to_scanning(dialog)) {
    CHECK(false);
    return;
  }
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanBackToNextButton"));
  auto* review_back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"));
  auto* margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
  CHECK(tilt != nullptr && strip != nullptr && back != nullptr && review_back != nullptr && margin != nullptr);
  if (tilt == nullptr || strip == nullptr || back == nullptr || review_back == nullptr || margin == nullptr) {
    return;
  }
  dialog.activateWindow();
  const auto& book = dialog.project();
  // Front cover, pages 1 to 6, back cover.
  CHECK(strip->count() == 8 && book.cover.has_value());
  if (strip->count() != 8 || !book.cover) {
    return;
  }
  const auto angle = [&book](std::size_t scan) { return book.scans[scan].layout.spread.angle_degrees; };
  const auto picked = [&dialog] { return dialog.highlighted_scans(); };
  // Three scans at three angles.
  CHECK(std::abs(angle(0) - angle(1)) > 1.0 && std::abs(angle(1) - angle(2)) > 1.0 && std::abs(angle(0) - angle(2)) > 1.0);
  patchy::ui::BookProject before = book;
  // Types a number and leaves it: nothing is applied yet.
  const auto type_for = [&](double number) {
    before = book;
    const QByteArray json = saved_book(project);
    type_number(*tilt, number);
    CHECK(others_unchanged(book, before, -1) && saved_book(project) == json);
  };

  // A click on another scan's page.
  click_page(*strip, 1);
  CHECK(picked() == std::vector<int>({0}) && shows(*tilt, angle(0)));
  type_for(1.5);
  click_page(*strip, 3);
  expect_scan_tilt(book, before, 0, 1.5, project, "a click on another scan's page");
  CHECK(picked() == std::vector<int>({1}) && dialog.selected_scan() == 1 && shows(*tilt, angle(1)));
  // Ctrl+click adds a scan, which is then the one shown.
  type_for(-2.5);
  click_page(*strip, 5, Qt::ControlModifier);
  expect_scan_tilt(book, before, 1, -2.5, project, "Ctrl+click adding a scan");
  CHECK(picked() == std::vector<int>({1, 2}) && dialog.selected_scan() == 2 && shows(*tilt, angle(2)));
  // Two scans highlighted: the number is the scan shown's alone. Ctrl+click takes it out.
  type_for(3.5);
  click_page(*strip, 5, Qt::ControlModifier);
  expect_scan_tilt(book, before, 2, 3.5, project, "Ctrl+click taking the scan shown out");
  CHECK(picked() == std::vector<int>({1}) && dialog.selected_scan() == 1 && shows(*tilt, -2.5));
  // Shift+click: every scan from the last one clicked (scan 3) to this one.
  type_for(4.5);
  click_page(*strip, 1, Qt::ShiftModifier);
  expect_scan_tilt(book, before, 1, 4.5, project, "Shift+click");
  CHECK(picked() == std::vector<int>({0, 1, 2}) && dialog.selected_scan() == 0 && shows(*tilt, 1.5));
  // A click on the strip's empty space.
  type_for(-1.5);
  CHECK(click_empty(*strip));
  expect_scan_tilt(book, before, 0, -1.5, project, "a click on empty space");
  CHECK(picked().empty() && dialog.selected_scan() == 2 && shows(*tilt, 3.5));
  // Select All Scans, as Ctrl+A outside a text field: the newest scan stays shown.
  type_for(0.5);
  dialog.select_all_scans();
  expect_scan_tilt(book, before, 2, 0.5, project, "Select All Scans");
  CHECK(picked() == std::vector<int>({0, 1, 2}) && dialog.selected_scan() == 2);
  // Every scan highlighted: still the scan shown alone. Back to Next Pages, by the mouse.
  type_for(5.5);
  QTest::mouseClick(back, Qt::LeftButton, Qt::NoModifier, back->rect().center());
  QApplication::processEvents();
  expect_scan_tilt(book, before, 2, 5.5, project, "Back to Next Pages");
  CHECK(picked().empty());
  // Back to Next Pages without the focus leaving the box.
  click_page(*strip, 1);
  type_for(-3.5);
  dialog.back_to_next_pages();
  expect_scan_tilt(book, before, 0, -3.5, project, "Back to Next Pages, focus kept");
  // Another highlight set from outside the strip (the review step's Edit Scan does this).
  type_for(6.5);
  dialog.highlight_scans({0, 1}, 1);
  expect_scan_tilt(book, before, 2, 6.5, project, "another highlight");
  CHECK(dialog.selected_scan() == 1 && shows(*tilt, 4.5));

  // The cover: a number typed for it stays with it, and one typed for a scan with the scan.
  click_page(*strip, 0);
  CHECK(dialog.cover_selected() && shows(*tilt, book.cover->layout.outline.angle_degrees));
  type_for(1.5);
  click_page(*strip, 3);
  expect_cover_tilt(book, before, false, 1.5, project, "from the cover to a scan");
  CHECK(!dialog.cover_selected() && dialog.selected_scan() == 1);
  type_for(7.5);
  click_page(*strip, 0);
  expect_scan_tilt(book, before, 1, 7.5, project, "from a scan to the cover");
  CHECK(dialog.cover_selected() && shows(*tilt, 1.5));
  type_for(2.5);
  CHECK(click_empty(*strip));
  expect_cover_tilt(book, before, false, 2.5, project, "the cover, a click on empty space");

  // One digit typed over the whole text of a box, the unit included: the box puts the unit
  // back after that key, and the number is still the one handed over. Tilt, then the
  // pages' margin, which is the book's whatever is shown.
  click_page(*strip, 1);
  before = book;
  tilt->setFocus();
  tilt->findChild<QLineEdit*>()->selectAll();
  QTest::keyClicks(tilt->findChild<QLineEdit*>(), QStringLiteral("3"));
  QApplication::processEvents();
  CHECK(others_unchanged(book, before, -1));
  click_page(*strip, 3);
  expect_scan_tilt(book, before, 0, 3.0, project, "one digit over the whole text");
  CHECK(!margin->isHidden() && close_to(book.binding_margin, 0.0));
  margin->setFocus();
  margin->findChild<QLineEdit*>()->selectAll();
  QTest::keyClicks(margin->findChild<QLineEdit*>(), QStringLiteral("1"));
  QApplication::processEvents();
  CHECK(close_to(book.binding_margin, 0.0));
  click_page(*strip, 1);
  CHECK(close_to(book.binding_margin, margin->suffix().contains(QStringLiteral("mm")) ? 1.0 / 25.4 : 1.0) &&
        dialog.selected_scan() == 0);
  margin->setValue(0.0);
  CHECK(close_to(book.binding_margin, 0.0));
  CHECK(click_empty(*strip));

  // A new scan: the number was typed for the newest scan so far, not for the one that arrives.
  CHECK(picked().empty() && dialog.selected_scan() == 2);
  type_for(8.5);
  dialog.start_page_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(book.scans.size() == 4);
  if (book.scans.size() != 4) {
    return;
  }
  CHECK(close_to(angle(2), 8.5) && book.scans[2].user_edited && same_scan(book.scans[0], before.scans[0]) &&
        same_scan(book.scans[1], before.scans[1]));
  CHECK(!book.scans[3].user_edited && std::abs(angle(3) - 8.5) > 1.0 && dialog.selected_scan() == 3 &&
        shows(*tilt, angle(3)) && saved_matches(project, book));
  // A number typed while the next scan runs.
  {
    const EnvGuard delay("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "1500");
    before = book;
    dialog.start_page_scan();
    type_number(*tilt, 9.5);
    CHECK(dialog.scan_in_progress() && same_scan(book.scans[3], before.scans[3]));
    wait_for_scan(dialog);
    QApplication::processEvents();
  }
  CHECK(book.scans.size() == 5);
  if (book.scans.size() != 5) {
    return;
  }
  CHECK(close_to(angle(3), 9.5) && book.scans[3].user_edited && same_scan(book.scans[2], before.scans[2]));
  CHECK(!book.scans[4].user_edited && std::abs(angle(4) - 9.5) > 1.0 && shows(*tilt, angle(4)) &&
        saved_matches(project, book));

  // The review step and back.
  type_for(10.5);
  dialog.finish_scanning();
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review);
  expect_scan_tilt(book, before, 4, 10.5, project, "Finished");
  QTest::mouseClick(review_back, Qt::LeftButton, Qt::NoModifier, review_back->rect().center());
  QApplication::processEvents();
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && shows(*tilt, 10.5));
  // Closing the window saves the number.
  click_page(*strip, 3);
  type_for(11.5);
  dialog.reject();
  expect_scan_tilt(book, before, 1, 11.5, project, "closing the window");
}

// Where a point of the upright scan lies in the box editor (the editor says how it shows
// the scan: its top left corner and the scale).
QPoint editor_point(const QWidget& preview, QPointF scan_point) {
  const QPointF origin = preview.property("bookScanViewOrigin").toPointF();
  const double scale = preview.property("bookScanViewScale").toDouble();
  return (origin + scan_point * scale).toPoint();
}

// A number left in Tilt when another action uses the scan shown is finished first, as
// Enter would finish it, and the action then treats it as any edit made before: Rescan
// keeps the boxes of a scan the user edited, Delete deletes, half a turn turns the boxes,
// Use and Top of the book keep it, a drag in the box editor moves the box at that angle,
// and a change of Pages finds the pages again. No other scan gets the number.
void ui_book_scan_tilt_typed_before_other_actions() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_tilt_actions_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_tilt_actions_project")) + QStringLiteral("/book");
  const QString cover = write_cover(inputs, QStringLiteral("cover.png"));
  QStringList spreads;
  for (int k = 1; k <= 3; ++k) {
    spreads << write_spread(inputs, k);
  }
  // The cover, three spreads, then the rescans of scan 2 and of scan 1.
  const QStringList files{cover, spreads[0], spreads[1], spreads[2], spreads[1], spreads[0]};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  patchy::ui::BookScanDialog dialog(nullptr);
  const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
  if (!start_book(dialog, project) || !to_scanning(dialog)) {
    CHECK(false);
    return;
  }
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  auto* use = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUseCombo"));
  auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanScanningUpCombo"));
  auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
  auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
  auto* editor = dialog.findChild<QWidget*>(QStringLiteral("bookScanSpreadPreview"));
  CHECK(tilt != nullptr && strip != nullptr && use != nullptr && up != nullptr && pages != nullptr && status != nullptr &&
        editor != nullptr);
  if (tilt == nullptr || strip == nullptr || use == nullptr || up == nullptr || pages == nullptr || status == nullptr ||
      editor == nullptr) {
    return;
  }
  dialog.activateWindow();
  const auto& book = dialog.project();
  CHECK(strip->count() == 8 && book.detect_each_scan);
  if (strip->count() != 8) {
    return;
  }
  const auto angle = [&book](std::size_t scan) { return book.scans[scan].layout.spread.angle_degrees; };
  patchy::ui::BookProject before = book;
  const auto type_for = [&](double number) {
    before = book;
    type_number(*tilt, number);
    CHECK(others_unchanged(book, before, -1));
  };
  const QString kept = QStringLiteral("Its boxes were kept.");

  // Rescan This Scan: the number is an edit of the scan, so its boxes are kept with it.
  click_page(*strip, 3);
  CHECK(dialog.selected_scan() == 1 && !book.scans[1].user_edited);
  type_for(2.5);
  dialog.rescan_selected();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && status->text().contains(kept));
  expect_scan_tilt(book, before, 1, 2.5, project, "Rescan This Scan");
  CHECK(shows(*tilt, 2.5) && dialog.highlighted_scans() == std::vector<int>({1}));
  // The same while the rescan runs.
  click_page(*strip, 1);
  CHECK(dialog.selected_scan() == 0 && !book.scans[0].user_edited);
  {
    const EnvGuard delay("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "1500");
    before = book;
    dialog.rescan_selected();
    type_number(*tilt, 3.5);
    CHECK(dialog.scan_in_progress() && others_unchanged(book, before, -1));
    wait_for_scan(dialog);
    QApplication::processEvents();
  }
  CHECK(dialog.last_error().isEmpty() && status->text().contains(kept));
  expect_scan_tilt(book, before, 0, 3.5, project, "a rescan that was running");

  // Delete: the number goes with the scan it was typed for; the scans that stay keep theirs.
  click_page(*strip, 3);
  type_for(4.5);
  dialog.delete_selected_scans();
  QApplication::processEvents();
  CHECK(book.scans.size() == 2);
  if (book.scans.size() != 2) {
    return;
  }
  CHECK(same_scan(book.scans[0], before.scans[0]) && same_scan(book.scans[1], before.scans[2]) &&
        saved_matches(project, book) && dialog.selected_scan() == 1 && shows(*tilt, angle(1)));

  // Half a turn: the scan is an edited one by then, so its boxes turn with it.
  CHECK(dialog.highlighted_scans().empty() && !book.scans[1].user_edited);
  type_for(5.5);
  dialog.turn_selected_scan(2);
  QApplication::processEvents();
  CHECK(close_to(angle(1), 5.5) && book.scans[1].user_edited && book.scans[1].extra_turns == 2 &&
        close_to(book.scans[1].layout.spread.width, before.scans[1].layout.spread.width) &&
        same_scan(book.scans[0], before.scans[0]) && saved_matches(project, book));

  // Use reaches both highlighted scans, the number the scan shown.
  dialog.highlight_scans({0, 1}, 1);
  type_for(6.5);
  use->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(book.scans[0].use == patchy::ui::BookPageUse::LeftOnly && book.scans[1].use == patchy::ui::BookPageUse::LeftOnly);
  CHECK(close_to(angle(1), 6.5) && close_to(angle(0), before.scans[0].layout.spread.angle_degrees) &&
        saved_matches(project, book));
  use->setCurrentIndex(0);

  // Top of the book, half a turn: every scan keeps its boxes, the number among them.
  type_for(7.5);
  up->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(book.up_turns == 2 && close_to(angle(1), 7.5) &&
        close_to(angle(0), before.scans[0].layout.spread.angle_degrees) && saved_matches(project, book));
  up->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(book.up_turns == 0 && close_to(angle(1), 7.5));

  // A drag in the box editor: the press finishes the number, the drag moves the box at that angle.
  dialog.back_to_next_pages();
  CHECK(dialog.selected_scan() == 1);
  type_for(8.5);
  {
    const patchy::OrientedBox box = book.scans[1].layout.spread;
    // A quarter of the way into the right page, clear of the edges and the divider.
    const QPointF from(box.center_x + box.width * 0.25, box.center_y);
    const QPoint press = editor_point(*editor, from);
    const QPoint to = editor_point(*editor, from + QPointF(40.0, 20.0));
    QTest::mousePress(editor, Qt::LeftButton, Qt::NoModifier, press);
    QTest::mouseMove(editor, (press + to) / 2);
    QTest::mouseMove(editor, to);
    QTest::mouseRelease(editor, Qt::LeftButton, Qt::NoModifier, to);
    QApplication::processEvents();
    const patchy::OrientedBox moved = book.scans[1].layout.spread;
    CHECK(close_to(moved.angle_degrees, 8.5) && std::abs(moved.center_x - box.center_x - 40.0) < 4.0 &&
          std::abs(moved.center_y - box.center_y - 20.0) < 4.0 && close_to(moved.width, box.width));
    CHECK(same_scan(book.scans[0], before.scans[0]) && saved_matches(project, book) && shows(*tilt, 8.5));
  }

  // Pages for a highlighted scan finds its pages again: the number was its edit before that.
  click_page(*strip, 1);
  CHECK(dialog.selected_scan() == 0);
  type_for(9.5);
  pages->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(book.scans[0].page_mode == patchy::ui::BookScanMode::OnePage && !book.scans[0].user_edited &&
        same_scan(book.scans[1], before.scans[1]) && saved_matches(project, book));
}

// Step 2 with covers scanned one at a time: a number left in the cover step's Tilt goes to
// the cover that was shown while it was typed, whatever shows the other one or leaves the
// step: Scan Back Cover, Show, Rescan Cover, Top of the book, Start Scanning Pages. The
// same in the scanning step's box with a cover shown there.
void ui_book_scan_cover_tilt_typed_goes_to_the_cover_shown() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_cover_tilt_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_cover_tilt_project")) + QStringLiteral("/book");
  const QString front = write_cover(inputs, QStringLiteral("front.png"), 360.0);
  const QString back_file = write_cover(inputs, QStringLiteral("back.png"), 360.0, QColor(150, 60, 40));
  // The front cover, the back cover, the back cover again, the front cover again, a spread.
  const QStringList files{front, back_file, back_file, front, write_spread(inputs, 1)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  patchy::ui::BookScanDialog dialog(nullptr);
  const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
  if (!start_book(dialog, project, true)) {
    CHECK(false);
    return;
  }
  auto* cover_tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverTiltSpin"));
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* side = dialog.findChild<QComboBox*>(QStringLiteral("bookScanCoverSideCombo"));
  auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"));
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  CHECK(cover_tilt != nullptr && tilt != nullptr && side != nullptr && up != nullptr && strip != nullptr);
  if (cover_tilt == nullptr || tilt == nullptr || side == nullptr || up == nullptr || strip == nullptr) {
    return;
  }
  dialog.activateWindow();
  const auto& book = dialog.project();
  CHECK(book.cover.has_value() && !book.back_cover.has_value() &&
        book.cover_style == patchy::ui::BookCoverStyle::Separate);
  if (!book.cover) {
    return;
  }
  const auto front_angle = [&book] { return book.cover->layout.outline.angle_degrees; };
  const auto back_angle = [&book] { return book.back_cover->layout.outline.angle_degrees; };
  patchy::ui::BookProject before = book;
  const auto type_into = [&](QDoubleSpinBox& box, double number) {
    before = book;
    type_number(box, number);
    CHECK(same_cover(book.cover, before.cover) && same_cover(book.back_cover, before.back_cover));
  };

  // Scan Back Cover: the number was typed for the front cover, and the back cover arrives.
  type_into(*cover_tilt, 1.5);
  dialog.start_back_cover_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(book.back_cover.has_value() && dialog.back_cover_shown());
  if (!book.back_cover) {
    return;
  }
  CHECK(close_to(front_angle(), 1.5) && book.cover->user_edited && !book.back_cover->user_edited &&
        std::abs(back_angle() - 1.5) > 1.0 && shows(*cover_tilt, back_angle()) && saved_matches(project, book));
  // Show: Front cover.
  type_into(*cover_tilt, -2.5);
  side->setCurrentIndex(0);
  QApplication::processEvents();
  expect_cover_tilt(book, before, true, -2.5, project, "Show: Front cover");
  CHECK(!dialog.back_cover_shown() && shows(*cover_tilt, 1.5));
  // And the other way.
  type_into(*cover_tilt, 3.5);
  dialog.show_back_cover(true);
  QApplication::processEvents();
  expect_cover_tilt(book, before, false, 3.5, project, "Show: Back cover");
  CHECK(dialog.back_cover_shown() && shows(*cover_tilt, -2.5));
  // Rescan Cover finds the cover's outline again: the number went to the scan it replaced
  // and reaches nothing else.
  type_into(*cover_tilt, 4.5);
  dialog.start_back_cover_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && dialog.back_cover_shown() && !book.back_cover->user_edited &&
        std::abs(back_angle() - 4.5) > 1.0 && same_cover(book.cover, before.cover) &&
        shows(*cover_tilt, back_angle()) && saved_matches(project, book));
  // Top of the book, half a turn: the number stays with the outline.
  type_into(*cover_tilt, 5.5);
  up->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(book.up_turns == 2 && close_to(back_angle(), 5.5) && book.back_cover->user_edited &&
        close_to(front_angle(), 3.5) && shows(*cover_tilt, 5.5) && saved_matches(project, book));
  up->setCurrentIndex(0);
  QApplication::processEvents();
  // Start Scanning Pages.
  type_into(*cover_tilt, 6.5);
  if (!to_scanning(dialog)) {
    CHECK(false);
    return;
  }
  expect_cover_tilt(book, before, true, 6.5, project, "Start Scanning Pages");

  // The scanning step: the front and the back cover in the strip, no scan yet.
  dialog.activateWindow();
  CHECK(strip->count() == 2);
  if (strip->count() != 2) {
    return;
  }
  click_page(*strip, 0);
  CHECK(dialog.cover_selected() && !dialog.back_cover_shown() && shows(*tilt, 3.5));
  type_into(*tilt, 7.5);
  dialog.show_back_cover(true);
  QApplication::processEvents();
  expect_cover_tilt(book, before, false, 7.5, project, "the scanning step, the other cover");
  CHECK(dialog.cover_selected() && dialog.back_cover_shown() && shows(*tilt, 6.5));
  type_into(*tilt, 8.5);
  click_page(*strip, 0);
  expect_cover_tilt(book, before, true, 8.5, project, "the scanning step, a click on the front cover");
  CHECK(!dialog.back_cover_shown() && shows(*tilt, 7.5));
  // Rescan Cover there.
  type_into(*tilt, 9.5);
  dialog.rescan_selected();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(dialog.last_error().isEmpty() && dialog.cover_selected() && !book.cover->user_edited &&
        std::abs(front_angle() - 9.5) > 1.0 && same_cover(book.back_cover, before.back_cover) &&
        shows(*tilt, front_angle()) && saved_matches(project, book));
  // A page scan arrives while a number for the cover is in the box.
  type_into(*tilt, 1.5);
  dialog.start_page_scan();
  wait_for_scan(dialog);
  QApplication::processEvents();
  CHECK(book.scans.size() == 1);
  if (book.scans.size() != 1) {
    return;
  }
  CHECK(close_to(front_angle(), 1.5) && book.cover->user_edited && same_cover(book.back_cover, before.back_cover) &&
        !book.scans[0].user_edited && std::abs(book.scans[0].layout.spread.angle_degrees - 1.5) > 1.0 &&
        !dialog.cover_selected() && saved_matches(project, book));
}

// True once a scan is the user's own edit or the book has a binding margin.
bool book_has_edit(const patchy::ui::BookProject& book) {
  return book.binding_margin > 0.0 ||
         std::any_of(book.scans.begin(), book.scans.end(), [](const auto& scan) { return scan.user_edited; });
}

// Numbers left in the boxes when the window goes. Closing it finishes and saves them, in
// the cover step and in the scanning step. A window destroyed while shown (not something
// the wizard's own buttons do) changes nothing, and does not crash on a book that is gone.
void ui_book_scan_typed_numbers_when_the_window_goes() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_tilt_closing_inputs"));
  const QString root = fresh_folder(QStringLiteral("ui_book_scan_tilt_closing_project"));
  const QStringList files{write_cover(inputs, QStringLiteral("cover.png")), write_spread(inputs, 1)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  const auto margin_setting = [] { return patchy::ui::app_settings().value(QStringLiteral("bookScan/bindingMargin")); };

  // Closed in the cover step.
  {
    const QString project = root + QStringLiteral("/cover-step");
    patchy::ui::BookScanDialog dialog(nullptr);
    const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
    auto* cover_tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanCoverTiltSpin"));
    if (!start_book(dialog, project) || cover_tilt == nullptr) {
      CHECK(false);
      return;
    }
    dialog.activateWindow();
    type_number(*cover_tilt, 1.5);
    dialog.reject();
    const auto saved = patchy::ui::load_book_project(project, nullptr);
    CHECK(saved.has_value() && saved->cover.has_value() && close_to(saved->cover->layout.outline.angle_degrees, 1.5) &&
          saved->cover->user_edited);
  }
  // Closed in the scanning step, with a Tilt and a margin typed.
  {
    const QString project = root + QStringLiteral("/scanning-step");
    patchy::ui::BookScanDialog dialog(nullptr);
    const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
    auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
    auto* margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    if (!start_book(dialog, project) || !to_scanning(dialog) || !scan_next(dialog, 1) || tilt == nullptr ||
        margin == nullptr) {
      CHECK(false);
      return;
    }
    dialog.activateWindow();
    const double unit = margin->suffix().contains(QStringLiteral("mm")) ? 25.4 : 1.0;
    const double length = unit > 1.0 ? 3.0 : 0.1;
    // The Tilt has the focus; the margin is typed without taking it, so both are unfinished.
    type_number(*tilt, 2.5);
    margin->selectAll();
    QTest::keyClicks(margin->findChild<QLineEdit*>(), QLocale().toString(length, 'f', margin->decimals()));
    QApplication::processEvents();
    CHECK(!book_has_edit(dialog.project()));
    dialog.reject();
    const auto saved = patchy::ui::load_book_project(project, nullptr);
    CHECK(saved.has_value() && saved->scans.size() == 1 &&
          close_to(saved->scans[0].layout.spread.angle_degrees, 2.5) && saved->scans[0].user_edited &&
          close_to(saved->binding_margin, length / unit));
  }
  // Destroyed while shown, with a Tilt and a margin typed: the book and the settings stay
  // as they were saved, and nothing runs on the wizard once it is going.
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString project = root + QStringLiteral("/destroyed");
  QByteArray json;
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
    auto* margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
    if (!start_book(dialog, project) || !to_scanning(dialog) || !scan_next(dialog, 1) || tilt == nullptr ||
        margin == nullptr) {
      CHECK(false);
      dialog.reject();
      return;
    }
    dialog.activateWindow();
    json = saved_book(project);
    CHECK(!json.isEmpty());
    type_number(*tilt, 3.5);
    margin->selectAll();
    QTest::keyClicks(margin->findChild<QLineEdit*>(), QStringLiteral("1"));
    QApplication::processEvents();
    CHECK(dialog.isVisible() && saved_book(project) == json && !book_has_edit(dialog.project()));
  }
  QApplication::processEvents();
  CHECK(saved_book(project) == json && !margin_setting().isValid());
}

// The - and + of every number box, clicked for real in Windows 11's style: Tilt and Binding
// margin in the cover step, both in the scanning step, the custom page size and Binding margin
// in the review. In Dark and Light, captured (spin_buttons_book_scan_<step>_<scheme>.png).
void ui_book_scan_spin_buttons_work() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const patchy::test::ui::WindowsStyleScope style;
  patchy::test::ui::ColorSchemeRestorer restore_scheme;
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_spin_buttons_inputs"));
  const QStringList files{write_cover(inputs, QStringLiteral("cover.png")), write_spread(inputs, 1)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  QStringList problems;
  for (const auto preference : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    patchy::test::ui::ColorSchemeRestorer::apply(preference);
    const std::string scheme = preference == patchy::ui::ColorSchemePreference::Light ? "light" : "dark";
    const auto parent = patchy::test::ui::make_themed_dialog_parent();
    patchy::ui::BookScanDialog dialog(parent.get());
    const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
    const auto check_step = [&](const std::string& step, const std::vector<const char*>& fields) {
      QApplication::processEvents();
      patchy::test::ui::save_widget_artifact("spin_buttons_book_scan_" + step + "_" + scheme, dialog);
      for (const char* name : fields) {
        const QString object_name = QString::fromLatin1(name);
        // An angle measured on the scan has more decimals than its box shows.
        problems += patchy::test::ui::spin_button_click_problems(
            dialog, dialog.findChild<QDoubleSpinBox*>(object_name),
            QString::fromStdString(scheme) + QStringLiteral(" / ") + object_name, 0.0501);
      }
    };
    const QString project =
        fresh_folder(QStringLiteral("ui_book_scan_spin_buttons_") + QString::fromStdString(scheme)) + QStringLiteral("/book");
    CHECK(start_book(dialog, project));
    check_step("cover", {"bookScanCoverTiltSpin", "bookScanCoverBindingMarginSpin"});
    CHECK(to_scanning(dialog) && scan_next(dialog, 1));
    check_step("scanning", {"bookScanSpreadTiltSpin", "bookScanBindingMarginSpin"});
    dialog.finish_scanning();
    QApplication::processEvents();
    auto* size = dialog.findChild<QComboBox*>(QStringLiteral("bookScanSizeCombo"));
    CHECK(size != nullptr);
    size->setCurrentIndex(size->findData(QStringLiteral("custom")));
    check_step("review", {"bookScanCustomWidth", "bookScanCustomHeight", "bookScanReviewBindingMarginSpin"});
  }
  patchy::test::ui::print_spin_button_problems(problems);
  CHECK(problems.isEmpty());
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_tilt_typing_ui_tests() {
  return {
      {"ui_book_scan_tilt_typed_decimal_is_kept", ui_book_scan_tilt_typed_decimal_is_kept},
      {"ui_book_scan_tilt_typed_goes_to_the_scan_shown", ui_book_scan_tilt_typed_goes_to_the_scan_shown},
      {"ui_book_scan_tilt_typed_before_other_actions", ui_book_scan_tilt_typed_before_other_actions},
      {"ui_book_scan_cover_tilt_typed_goes_to_the_cover_shown", ui_book_scan_cover_tilt_typed_goes_to_the_cover_shown},
      {"ui_book_scan_typed_numbers_when_the_window_goes", ui_book_scan_typed_numbers_when_the_window_goes},
      {"ui_book_scan_spin_buttons_work", ui_book_scan_spin_buttons_work},
  };
}
