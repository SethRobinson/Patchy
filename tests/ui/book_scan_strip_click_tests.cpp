// Scan a Book to PDF, the scanning step's page strip and tooltips
// (docs/book-scan-pages-per-scan.md): a click on the strip's empty space clears the
// highlight as Back to Next Pages does, the settings that then belong to the next scans
// leave every scan made so far as it is, and every control of the step has a tooltip that
// says what it acts on at that moment. Driven offscreen through the test scanner
// (PATCHY_FAKE_BOOK_SCANNER) with real mouse events on the strip and synthetic pages only.
#include "core/book_scan.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/modifier_names.hpp"
#include "ui/scanner_session.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_qss.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontMetrics>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMap>
#include <QPainter>
#include <QPushButton>
#include <QRegion>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTest>
#include <QToolTip>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

// Every file under `folder` but book.json with its bytes, by relative path: the scans and
// their copies.
QMap<QString, QByteArray> scan_folder_files(const QString& folder) {
  QMap<QString, QByteArray> files;
  const QDir root(folder);
  QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    const QString relative = root.relativeFilePath(path);
    if (relative != QLatin1String("book.json")) {
      files.insert(relative, read_bytes(path));
    }
  }
  return files;
}

// The entries of book.json's scans. `pagesPerScan` is written only for a scan that differs
// from the book's `mode`, so it is filled in here for every scan: what the entry means.
QJsonArray saved_scan_entries(const QString& folder) {
  const QJsonObject root = QJsonDocument::fromJson(read_bytes(QDir(folder).filePath(QStringLiteral("book.json")))).object();
  QJsonArray entries;
  for (const auto& value : root.value(QStringLiteral("scans")).toArray()) {
    QJsonObject entry = value.toObject();
    if (!entry.contains(QStringLiteral("pagesPerScan"))) {
      entry[QStringLiteral("pagesPerScan")] = root.value(QStringLiteral("mode"));
    }
    entries.append(entry);
  }
  return entries;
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

// The outside of the open book on the glass: one colored block.
QString write_cover(const QString& folder) {
  QImage image = empty_bed();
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
  const QString path = QDir(folder).filePath(QStringLiteral("cover.png"));
  image.save(path, "PNG");
  return path;
}

// Spread `k`: two pages with a fold shadow, text lines and a colored band across the top of
// each page whose color tells the spreads apart. The book lies a few pixels elsewhere on
// every scan.
QString write_spread(const QString& folder, int k) {
  QImage image = empty_bed();
  const double shift = (k % 2 == 0 ? -1.0 : 1.0) * 3.0 * (k % 5);
  const patchy::OrientedBox book{450.0 + shift, 300.0 - shift / 2.0, 720.0, 480.0, 0.0};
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

std::vector<int> selected_rows(const QListWidget& list) {
  std::vector<int> rows;
  for (int row = 0; row < list.count(); ++row) {
    if (list.item(row)->isSelected()) {
      rows.push_back(row);
    }
  }
  return rows;
}

bool same_box(const patchy::OrientedBox& a, const patchy::OrientedBox& b) {
  return std::abs(a.center_x - b.center_x) < 1e-6 && std::abs(a.center_y - b.center_y) < 1e-6 &&
         std::abs(a.width - b.width) < 1e-6 && std::abs(a.height - b.height) < 1e-6 &&
         std::abs(a.angle_degrees - b.angle_degrees) < 1e-9;
}

// Everything a scan holds but its file's bytes.
bool same_scan(const patchy::ui::BookScanEntry& a, const patchy::ui::BookScanEntry& b) {
  return a.file == b.file && a.dpi == b.dpi && a.capture_mode == b.capture_mode && a.page_mode == b.page_mode &&
         a.extra_turns == b.extra_turns && a.area == b.area && a.area_inches == b.area_inches &&
         a.user_edited == b.user_edited && a.use == b.use && same_box(a.layout.spread, b.layout.spread) &&
         std::abs(a.layout.gutter - b.layout.gutter) < 1e-9;
}

// The first `count` scans of both books are the same.
bool same_first_scans(const patchy::ui::BookProject& a, const patchy::ui::BookProject& b, std::size_t count) {
  if (a.scans.size() < count || b.scans.size() < count) {
    return false;
  }
  for (std::size_t i = 0; i < count; ++i) {
    if (!same_scan(a.scans[i], b.scans[i])) {
      return false;
    }
  }
  return true;
}

// A new book with its cover scanned (the test scanner's first image), at the scanning
// step, two pages per scan, 300 dpi, color, book area.
bool start_book_with_cover(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Strip Click Test"));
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
  if (auto* area = dialog.findChild<QComboBox*>(QStringLiteral("bookScanAreaCombo"))) {
    area->setCurrentIndex(0);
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

// The scanning step's controls these tests use.
struct ScanningStep {
  QListWidget* strip{nullptr};
  QPushButton* scan{nullptr};
  QPushButton* back{nullptr};
  QPushButton* rescan{nullptr};
  QPushButton* del{nullptr};
  QPushButton* finished{nullptr};
  QPushButton* cancel{nullptr};
  QPushButton* turn_left{nullptr};
  QPushButton* turn_right{nullptr};
  QPushButton* rotate{nullptr};
  QPushButton* close{nullptr};
  QComboBox* pages{nullptr};
  QComboBox* use{nullptr};
  QComboBox* resolution{nullptr};
  QComboBox* color{nullptr};
  QComboBox* area{nullptr};
  QDoubleSpinBox* tilt{nullptr};
  QDoubleSpinBox* margin{nullptr};
  QDoubleSpinBox* cover_margin{nullptr};
  QLabel* status{nullptr};
  QLabel* instruction{nullptr};
  QLabel* note{nullptr};
  QWidget* page{nullptr};

  explicit ScanningStep(patchy::ui::BookScanDialog& dialog) {
    const auto button = [&dialog](const char* name) { return dialog.findChild<QPushButton*>(QString::fromLatin1(name)); };
    const auto combo = [&dialog](const char* name) { return dialog.findChild<QComboBox*>(QString::fromLatin1(name)); };
    const auto spin = [&dialog](const char* name) { return dialog.findChild<QDoubleSpinBox*>(QString::fromLatin1(name)); };
    const auto label = [&dialog](const char* name) { return dialog.findChild<QLabel*>(QString::fromLatin1(name)); };
    strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    scan = button("bookScanScanButton");
    back = button("bookScanBackToNextButton");
    rescan = button("bookScanRescanButton");
    del = button("bookScanDeleteScanButton");
    finished = button("bookScanFinishedButton");
    cancel = button("bookScanCancelButton");
    turn_left = button("bookScanTurnLeftButton");
    turn_right = button("bookScanTurnRightButton");
    rotate = button("bookScanRotateSpreadButton");
    close = button("bookScanCloseButton");
    pages = combo("bookScanPagesCombo");
    use = combo("bookScanUseCombo");
    resolution = combo("bookScanScanningResolutionCombo");
    color = combo("bookScanScanningColorCombo");
    area = combo("bookScanScanningAreaCombo");
    tilt = spin("bookScanSpreadTiltSpin");
    margin = spin("bookScanBindingMarginSpin");
    cover_margin = spin("bookScanScanningCoverBindingMarginSpin");
    status = label("bookScanStatusLabel");
    instruction = label("bookScanInstructionLabel");
    note = label("bookScanPagesNote");
    page = dialog.findChild<QWidget*>(QStringLiteral("bookScanScanningPage"));
  }

  [[nodiscard]] bool found() const {
    return strip != nullptr && scan != nullptr && back != nullptr && rescan != nullptr && del != nullptr &&
           finished != nullptr && cancel != nullptr && turn_left != nullptr && turn_right != nullptr &&
           rotate != nullptr && close != nullptr && pages != nullptr && use != nullptr && resolution != nullptr &&
           color != nullptr && area != nullptr && tilt != nullptr && margin != nullptr && cover_margin != nullptr &&
           status != nullptr && instruction != nullptr && note != nullptr && page != nullptr;
  }
};

// The largest rectangle of the strip's viewport that no page covers: where a click lands on
// empty space. Null when the pages cover everything.
QRect empty_strip_area(const QListWidget& strip) {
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
  return largest;
}

void click_page(QListWidget& strip, int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  strip.scrollToItem(strip.item(row));
  QApplication::processEvents();
  QTest::mouseClick(strip.viewport(), Qt::LeftButton, modifiers, strip.visualItemRect(strip.item(row)).center());
  QApplication::processEvents();
}

// A click on the strip's empty space. False when there is none to click.
bool click_empty(QListWidget& strip, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                 Qt::MouseButton button = Qt::LeftButton) {
  const QRect area = empty_strip_area(strip);
  const bool clickable = !area.isEmpty() && strip.itemAt(area.center()) == nullptr;
  CHECK(clickable);
  if (!clickable) {
    return false;
  }
  QTest::mouseClick(strip.viewport(), button, modifiers, area.center());
  QApplication::processEvents();
  return true;
}

// Types a number into a box and leaves it there: no Enter, no change of focus.
void type_into(QDoubleSpinBox& spin, double value) {
  auto* edit = spin.findChild<QLineEdit*>();
  CHECK(edit != nullptr);
  if (edit == nullptr) {
    return;
  }
  spin.setFocus();
  edit->selectAll();
  QTest::keyClicks(edit, QLocale().toString(value, 'f', spin.decimals()));
  QApplication::processEvents();
}

// One digit typed over what a box shows and left there: no Enter, no change of focus.
void type_digit(QDoubleSpinBox& spin, int digit) {
  auto* edit = spin.findChild<QLineEdit*>();
  CHECK(edit != nullptr && digit >= 0 && digit <= 9);
  if (edit == nullptr) {
    return;
  }
  spin.setFocus();
  edit->selectAll();
  QTest::keyClicks(edit, QString::number(digit));
  QApplication::processEvents();
}

// A click on a button as the mouse makes it: the focus goes to the button first.
void mouse_click(QAbstractButton& button) {
  QTest::mouseClick(&button, Qt::LeftButton, Qt::NoModifier, button.rect().center());
  QApplication::processEvents();
}

// The two ways of clearing the highlight.
enum class Clear { EmptyClick, BackButton };
void clear_highlight(const ScanningStep& step, Clear how) {
  if (how == Clear::EmptyClick) {
    click_empty(*step.strip);
  } else {
    mouse_click(*step.back);
  }
}

// A click on the page strip's empty space, with a left press and release that both land
// there, does what Back to Next Pages does: for one highlighted scan, for several and for
// the cover. Nothing else does: no press, another button, a press and release on different
// things, Ctrl or Shift held, the scroll bar. With nothing highlighted the click changes
// nothing at all. A scan or rescan that is running goes on as it was started.
void ui_book_scan_empty_strip_click_clears_the_highlight() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_empty_click_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_empty_click_project")) + QStringLiteral("/book");
  const QString cover = write_cover(inputs);
  QStringList spreads;
  for (int k = 1; k <= 5; ++k) {
    spreads << write_spread(inputs, k);
  }
  // In the order the scans below take them: the cover, three spreads, a rescan, a new scan,
  // the cover again.
  const QStringList files{cover, spreads[0], spreads[1], spreads[2], spreads[3], spreads[4], cover};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry_preference = manager.preference();
  const auto restore_theme = qScopeGuard([&manager, entry_preference] {
    manager.set_preference(entry_preference, /*persist=*/false);
  });
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  const ScanningStep step(dialog);
  CHECK(step.found());
  if (!step.found()) {
    return;
  }
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QListWidget& strip = *step.strip;
  const auto& book = dialog.project();
  const auto picked = [&dialog] { return dialog.highlighted_scans(); };
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  // Front cover, pages 1 to 6, back cover; the strip takes no focus.
  CHECK(strip.count() == 8 && strip.focusPolicy() == Qt::NoFocus);
  if (strip.count() != 8) {
    return;
  }
  dialog.activateWindow();
  const QString next_pages = QStringLiteral("Turn to pages 7 and 8");
  // What the step shows with no highlight: the newest scan in the editor, the next pages.
  const auto at_next_pages = [&](int newest) {
    return picked().empty() && !dialog.cover_selected() && dialog.selected_scan() == newest &&
           selected_rows(strip).empty() && step.back->isHidden() &&
           step.rescan->text() == QStringLiteral("Rescan Last") && step.del->text() == QStringLiteral("Delete Last") &&
           step.note->text() == QStringLiteral("Sets the scans you make next. The scans made so far keep their own.");
  };

  // Nothing highlighted: the click changes nothing. The focus stays where it was (Back to
  // Next Pages would move it to Scan) and so does the status line.
  CHECK(at_next_pages(2));
  step.pages->setFocus();
  const QString status_before = step.status->text();
  CHECK(click_empty(strip));
  CHECK(at_next_pages(2) && dialog.focusWidget() == step.pages);
  CHECK(step.status->text() == status_before);

  // One scan highlighted.
  click_page(strip, 3);
  CHECK(picked() == std::vector<int>({1}) && dialog.selected_scan() == 1 && !step.back->isHidden());
  CHECK(selected_rows(strip) == std::vector<int>({3, 4}));
  CHECK(step.instruction->text().contains(QStringLiteral("Editing scan 2 of 3")));
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact("ui_book_scan_empty_click_before", dialog);
  CHECK(click_empty(strip));
  CHECK(at_next_pages(2) && step.instruction->text().contains(next_pages));
  // As after Back to Next Pages: the focus is on Scan, and Space scans.
  CHECK(dialog.focusWidget() == step.scan && strip.focusPolicy() == Qt::NoFocus);
  QApplication::processEvents();
  patchy::test::ui::save_widget_artifact("ui_book_scan_empty_click_after", dialog);

  // Several scans highlighted.
  click_page(strip, 1);
  click_page(strip, 5, Qt::ControlModifier);
  CHECK(picked() == std::vector<int>({0, 2}) && step.del->text() == QStringLiteral("Delete 2 Scans"));
  // Ctrl or Shift held: a click that missed its page. The highlight stays.
  CHECK(click_empty(strip, Qt::ControlModifier));
  CHECK(picked() == std::vector<int>({0, 2}) && dialog.selected_scan() == 2);
  CHECK(click_empty(strip, Qt::ShiftModifier));
  CHECK(click_empty(strip, Qt::ControlModifier | Qt::ShiftModifier));
  CHECK(picked() == std::vector<int>({0, 2}) && selected_rows(strip) == std::vector<int>({1, 2, 5, 6}));
  // Another button: nothing.
  CHECK(click_empty(strip, Qt::NoModifier, Qt::RightButton));
  CHECK(click_empty(strip, Qt::NoModifier, Qt::MiddleButton));
  CHECK(picked() == std::vector<int>({0, 2}));
  {
    const QPoint empty = empty_strip_area(strip).center();
    const QPoint on_page = strip.visualItemRect(strip.item(3)).center();
    QWidget* viewport = strip.viewport();
    // A release with no press before it.
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(picked() == std::vector<int>({0, 2}));
    // Pressed on a page, released on empty space: neither a click on the page nor on the space.
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, on_page);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(picked() == std::vector<int>({0, 2}));
    // Pressed on empty space, released on a page.
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, on_page);
    QApplication::processEvents();
    CHECK(picked() == std::vector<int>({0, 2}));
    // The right button pressed while the left one is held ends the click.
    QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QTest::mousePress(viewport, Qt::RightButton, Qt::NoModifier, empty);
    QTest::mouseRelease(viewport, Qt::RightButton, Qt::NoModifier, empty);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(picked() == std::vector<int>({0, 2}) && dialog.selected_scan() == 2);
    // The plain click clears all of them. A double click is that click and a second one on
    // nothing: press, release, the double click's press, release.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(at_next_pages(2) && dialog.focusWidget() == step.scan);
    QTest::mouseDClick(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(at_next_pages(2) && dialog.focusWidget() == step.scan);
    // And a double click with scans highlighted clears them with its first click.
    click_page(strip, 1);
    click_page(strip, 5, Qt::ControlModifier);
    CHECK(picked() == std::vector<int>({0, 2}));
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QTest::mouseDClick(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, empty);
    QApplication::processEvents();
    CHECK(at_next_pages(2) && dialog.focusWidget() == step.scan);
  }

  // The cover shown.
  click_page(strip, 0);
  CHECK(dialog.cover_selected() && picked().empty() && step.rescan->text() == QStringLiteral("Rescan Cover"));
  CHECK(step.del->isHidden() && !step.back->isHidden());
  CHECK(click_empty(strip, Qt::ShiftModifier));
  CHECK(dialog.cover_selected());
  CHECK(click_empty(strip));
  CHECK(at_next_pages(2) && !step.del->isHidden() && step.instruction->text().contains(next_pages));

  // Space still scans the next pages, and that scan is not highlighted.
  const patchy::ui::BookProject three = book;
  {
    const EnvGuard slow("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "600");
    // A rescan of scan 1 is running when the highlight is cleared: it stays the rescan of
    // scan 1, and the buttons a running scan turns off stay off.
    click_page(strip, 1);
    CHECK(picked() == std::vector<int>({0}));
    mouse_click(*step.rescan);
    CHECK(dialog.scan_in_progress());
    CHECK(click_empty(strip));
    CHECK(dialog.scan_in_progress() && picked().empty() && dialog.selected_scan() == 2);
    CHECK(!step.scan->isEnabled() && !step.rescan->isEnabled() && !step.del->isEnabled() &&
          !step.finished->isEnabled());
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(book.scans.size() == 3 && step.status->text() == QStringLiteral("Scan 1 was scanned again."));
    CHECK(book.scans[0].file == three.scans[0].file && same_scan(book.scans[1], three.scans[1]) &&
          same_scan(book.scans[2], three.scans[2]));
    CHECK(at_next_pages(2));

    // A new scan is running with scans highlighted: it is still added as the next pages.
    click_page(strip, 3);
    click_page(strip, 5, Qt::ControlModifier);
    CHECK(picked() == std::vector<int>({1, 2}));
    dialog.activateWindow();
    step.scan->setFocus();
    QTest::keyClick(step.scan, Qt::Key_Space);
    CHECK(process_events_until([&dialog] { return dialog.scan_in_progress(); }, 2000));
    CHECK(click_empty(strip));
    CHECK(dialog.scan_in_progress() && picked().empty());
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(book.scans.size() == 4 && step.status->text() == QStringLiteral("Scan 4 done."));
    CHECK(same_scan(book.scans[1], three.scans[1]) && same_scan(book.scans[2], three.scans[2]));
    CHECK(at_next_pages(3));

    // The cover is being scanned again when the click leaves it: the cover scan is still
    // the cover's, no page scan changes, and the finished rescan shows its cover, as always.
    const patchy::ui::BookProject four = book;
    click_page(strip, 0);
    CHECK(dialog.cover_selected());
    mouse_click(*step.rescan);
    CHECK(dialog.scan_in_progress());
    CHECK(click_empty(strip));
    CHECK(dialog.scan_in_progress() && !dialog.cover_selected() && picked().empty());
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(step.status->text() == QStringLiteral("The cover was scanned again."));
    CHECK(book.scans.size() == 4 && same_first_scans(book, four, 4) && book.cover.has_value() &&
          book.cover->file == four.cover->file);
    CHECK(dialog.cover_selected());
    CHECK(click_empty(strip));
    CHECK(at_next_pages(3));
  }

  dialog.reject();
}

// A strip too long for the window scrolls, and still has empty space to click: a band
// under the pages, across its whole width, wherever it is scrolled to. The pages here are
// as large as a real book's, so their thumbnails are as large as the strip makes them.
// With nothing highlighted the click does not move the strip, and the scroll bar keeps its
// own clicks.
void ui_book_scan_empty_strip_click_in_a_full_strip() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_full_strip_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_full_strip_project")) + QStringLiteral("/book");
  QStringList files;
  for (int k = 1; k <= 9; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  // The same images at 150 dpi: a glass of 6 x 4 inches and pages of 2.4 x 3.2 inches.
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "6x4");
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry_preference = manager.preference();
  const auto restore_theme = qScopeGuard([&manager, entry_preference] {
    manager.set_preference(entry_preference, /*persist=*/false);
  });
  patchy::ui::BookScanDialog dialog(nullptr);
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Full Strip Test"));
  dialog.skip_cover();
  if (auto* up = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUpCombo"))) {
    up->setCurrentIndex(0);
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(150));
  }
  if (auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("bookScanModeCombo"))) {
    mode->setCurrentIndex(0);
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  const ScanningStep step(dialog);
  CHECK(step.found() && dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
  if (!step.found() || dialog.step() != patchy::ui::BookScanDialog::Step::Scanning) {
    return;
  }
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QListWidget& strip = *step.strip;
  const auto picked = [&dialog] { return dialog.highlighted_scans(); };
  for (std::size_t i = 1; i <= 9; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  QApplication::processEvents();
  dialog.activateWindow();
  QScrollBar* bar = strip.horizontalScrollBar();
  CHECK(strip.count() == 18 && bar->maximum() > 0 && bar->isVisible());
  if (strip.count() != 18) {
    return;
  }
  // The thumbnails are as wide as the strip's icons are.
  CHECK(strip.visualItemRect(strip.item(0)).width() >= 64 && strip.visualItemRect(strip.item(0)).height() >= 90);
  const auto at_next_pages = [&] {
    return picked().empty() && dialog.selected_scan() == 8 && selected_rows(strip).empty() && step.back->isHidden();
  };
  for (const int value : {0, bar->maximum() / 2, bar->maximum()}) {
    bar->setValue(value);
    QApplication::processEvents();
    const QRect area = empty_strip_area(strip);
    std::fprintf(stderr, "  strip scrolled to %d of %d: largest empty area %d x %d in a viewport of %d x %d, a page %d x %d\n",
                 value, bar->maximum(), area.width(), area.height(), strip.viewport()->width(),
                 strip.viewport()->height(), strip.visualItemRect(strip.item(0)).width(),
                 strip.visualItemRect(strip.item(0)).height());
    // Room for the pointer: the whole width of the strip and well over a few pixels high.
    CHECK(area.width() == strip.viewport()->width() && area.height() >= 16);
    click_page(strip, value == 0 ? 2 : strip.count() - 3);
    CHECK(picked().size() == 1 && !step.back->isHidden());
    bar->setValue(value);
    QApplication::processEvents();
    if (value == bar->maximum() / 2) {
      patchy::test::ui::save_widget_artifact("ui_book_scan_empty_click_full_strip_before", dialog);
    }
    CHECK(click_empty(strip));
    CHECK(at_next_pages());
    if (value == bar->maximum() / 2) {
      patchy::test::ui::save_widget_artifact("ui_book_scan_empty_click_full_strip_after", dialog);
    }
  }
  // Nothing highlighted: the click does not move the strip, and the focus stays.
  bar->setValue(bar->maximum() / 2);
  QApplication::processEvents();
  const int scrolled = bar->value();
  step.pages->setFocus();
  CHECK(click_empty(strip));
  CHECK(bar->value() == scrolled && dialog.focusWidget() == step.pages && at_next_pages());
  // The scroll bar keeps its own clicks: the highlight stays.
  click_page(strip, strip.count() - 3);
  CHECK(picked() == std::vector<int>({7}));
  QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, QPoint(bar->width() - 6, bar->height() / 2));
  QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, QPoint(bar->width() / 2, bar->height() / 2));
  QApplication::processEvents();
  CHECK(picked() == std::vector<int>({7}) && !step.back->isHidden());
  CHECK(click_empty(strip));
  CHECK(at_next_pages());
  dialog.reject();
}

// A number typed into a box and not finished yet, when the highlight is cleared by a click
// on empty space or by Back to Next Pages: it goes to what it was typed for, and to nothing
// else. The pages' margin box sets the pages' margin, the cover's box the cover's, and Tilt
// the scan or cover that was shown while it was typed, never the newest scan shown after.
void ui_book_scan_empty_strip_click_keeps_typed_values() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  patchy::ui::app_settings().remove(QStringLiteral("bookScan/bindingMargin"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_typed_values_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_typed_values_project")) + QStringLiteral("/book");
  const QStringList files{write_cover(inputs), write_spread(inputs, 1), write_spread(inputs, 2), write_spread(inputs, 3)};
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  // A failed check leaves this test with a length still being typed. The window is closed
  // first then, as a user closes it, so the box hands its text over while the wizard is
  // whole and not from the destructor.
  const auto close_window = qScopeGuard([&dialog] { dialog.reject(); });
  const ScanningStep step(dialog);
  CHECK(step.found());
  if (!step.found()) {
    return;
  }
  QListWidget& strip = *step.strip;
  const auto& book = dialog.project();
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  dialog.activateWindow();
  // The boxes show millimeters or inches by the locale.
  const double unit = step.margin->suffix().contains(QStringLiteral("mm")) ? 25.4 : 1.0;
  const auto close_to = [](double a, double b) { return std::abs(a - b) < 1e-6; };
  const auto angle = [&book](std::size_t scan) { return book.scans[scan].layout.spread.angle_degrees; };
  double typed = unit > 1.0 ? 2.0 : 0.1;
  int round = 0;
  for (const Clear how : {Clear::EmptyClick, Clear::BackButton}) {
    ++round;
    // The pages' margin, typed with a scan highlighted.
    click_page(strip, 1);
    CHECK(dialog.highlighted_scans() == std::vector<int>({0}) && !step.margin->isHidden());
    const double margin_before = book.binding_margin;
    const double cover_margin_before = book.cover_binding_margin;
    const patchy::ui::BookProject before = book;
    typed += unit > 1.0 ? 1.0 : 0.05;
    type_into(*step.margin, typed);
    // Not applied while it is being typed.
    CHECK(close_to(book.binding_margin, margin_before));
    clear_highlight(step, how);
    CHECK(dialog.highlighted_scans().empty() && dialog.selected_scan() == 2);
    CHECK(close_to(book.binding_margin, typed / unit) && close_to(step.margin->value(), typed));
    CHECK(close_to(book.cover_binding_margin, cover_margin_before) && same_first_scans(book, before, 3));
    CHECK(dialog.focusWidget() == step.scan);

    // The cover's margin, typed with the cover shown: the cover's alone.
    click_page(strip, 0);
    CHECK(dialog.cover_selected() && !step.cover_margin->isHidden() && step.margin->isHidden());
    const double pages_margin = book.binding_margin;
    typed += unit > 1.0 ? 1.0 : 0.05;
    type_into(*step.cover_margin, typed);
    CHECK(close_to(book.cover_binding_margin, cover_margin_before));
    clear_highlight(step, how);
    CHECK(!dialog.cover_selected() && dialog.selected_scan() == 2);
    CHECK(close_to(book.cover_binding_margin, typed / unit) && close_to(book.binding_margin, pages_margin));
    CHECK(close_to(step.margin->value(), pages_margin * unit) && same_first_scans(book, before, 3));

    // Tilt, typed with scan 1 highlighted and left in the box: scan 1's, once the highlight
    // is cleared. Afterwards the box shows the newest scan's angle, and leaving it changes
    // no scan.
    click_page(strip, 1);
    const double newest_angle = angle(2);
    const double tilt = 2.0 * round;
    const double first_angle = angle(0);
    type_digit(*step.tilt, 2 * round);
    // Not applied while it is being typed.
    CHECK(close_to(angle(0), first_angle) && close_to(angle(2), newest_angle));
    clear_highlight(step, how);
    CHECK(dialog.highlighted_scans().empty() && dialog.selected_scan() == 2);
    CHECK(close_to(angle(0), tilt) && close_to(angle(1), before.scans[1].layout.spread.angle_degrees) &&
          close_to(angle(2), newest_angle) && close_to(step.tilt->value(), newest_angle));
    // A number begun and not finished ("-") changes nothing, before or after.
    click_page(strip, 3);
    CHECK(dialog.highlighted_scans() == std::vector<int>({1}));
    const double second_angle = angle(1);
    step.tilt->setFocus();
    step.tilt->findChild<QLineEdit*>()->selectAll();
    QTest::keyClicks(step.tilt->findChild<QLineEdit*>(), QStringLiteral("-"));
    clear_highlight(step, how);
    step.pages->setFocus();
    QApplication::processEvents();
    CHECK(close_to(angle(0), tilt) && close_to(angle(1), second_angle) && close_to(angle(2), newest_angle));
    CHECK(close_to(step.tilt->value(), newest_angle));

    // Tilt, typed with the cover shown: the cover's outline.
    click_page(strip, 0);
    const double cover_tilt = 2.0 * round + 1.0;
    const double cover_angle = book.cover->layout.outline.angle_degrees;
    type_digit(*step.tilt, 2 * round + 1);
    CHECK(close_to(book.cover->layout.outline.angle_degrees, cover_angle));
    clear_highlight(step, how);
    step.pages->setFocus();
    QApplication::processEvents();
    CHECK(close_to(book.cover->layout.outline.angle_degrees, cover_tilt) && close_to(angle(0), tilt) &&
          close_to(angle(1), second_angle) && close_to(angle(2), newest_angle));
  }

  // Nothing highlighted: the empty click does nothing, so a margin still being typed stays
  // in its box, with the focus, until it is finished there.
  const double margin_before = book.binding_margin;
  const double unfinished = typed + (unit > 1.0 ? 1.0 : 0.05);
  type_into(*step.margin, unfinished);
  CHECK(click_empty(strip));
  CHECK(close_to(book.binding_margin, margin_before) && dialog.focusWidget() == step.margin);
  QTest::keyClick(step.margin, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(close_to(book.binding_margin, unfinished / unit));
  const auto saved = patchy::ui::load_book_project(project, nullptr);
  CHECK(saved.has_value() && close_to(saved->binding_margin, book.binding_margin) &&
        close_to(saved->cover_binding_margin, book.cover_binding_margin));
  // A decimal typed key by key into Tilt is kept whole (ui_book_scan_tilt_typed_decimal_is_kept
  // and the tests beside it cover the Tilt boxes).
  click_page(strip, 1);
  step.tilt->setFocus();
  step.tilt->findChild<QLineEdit*>()->selectAll();
  QTest::keyClicks(step.tilt->findChild<QLineEdit*>(), QLocale().toString(1.5, 'f', 1));
  QApplication::processEvents();
  click_page(strip, 3);
  CHECK(close_to(angle(0), 1.5) && dialog.selected_scan() == 1);
  dialog.reject();
}

// With the highlight cleared, Pages, Resolution, Mode and Scan area are the next scans'
// settings: changing each leaves every scan made so far as it was, in the book, in
// book.json and in its files, and the next scan is made with it. Use, Tilt and the turn
// buttons still belong to the newest scan, which the editor shows.
void ui_book_scan_next_scan_settings_leave_scans_alone() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_next_settings_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_next_settings_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 6; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  const auto one = patchy::ui::BookScanMode::OnePage;
  const auto two = patchy::ui::BookScanMode::TwoPages;
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  const ScanningStep step(dialog);
  CHECK(step.found());
  if (!step.found()) {
    return;
  }
  QListWidget& strip = *step.strip;
  const auto& book = dialog.project();
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  CHECK(book.mode == two && book.capture_dpi == kDpi && book.capture_mode == patchy::ui::ScanColorMode::Color &&
        book.scan_book_area && !step.area->isHidden());
  CHECK(book.scans[2].area == patchy::ui::BookScanArea::Book);

  // A scan highlighted, with another resolution picked for its rescan, then the empty click.
  click_page(strip, 3);
  CHECK(dialog.highlighted_scans() == std::vector<int>({1}));
  step.resolution->setCurrentIndex(step.resolution->findData(600));
  CHECK(book.capture_dpi == kDpi);  // the rescan's setting, not the next scans'
  CHECK(click_empty(strip));
  CHECK(dialog.highlighted_scans().empty() && dialog.selected_scan() == 2);
  // The four show the next scans' settings again.
  CHECK(step.pages->currentIndex() == 0 && step.resolution->currentData().toInt() == kDpi &&
        step.color->currentIndex() == 0 && step.area->currentIndex() == 0);

  const patchy::ui::BookProject before = book;
  const QMap<QString, QByteArray> files_before = scan_folder_files(project);
  const QJsonArray entries_before = saved_scan_entries(project);
  CHECK(entries_before.size() == 3);
  const auto earlier_scans_unchanged = [&] {
    QApplication::processEvents();
    const auto saved = patchy::ui::load_book_project(project, nullptr);
    const QJsonArray entries = saved_scan_entries(project);
    bool same = saved.has_value() && same_first_scans(book, before, 3) && same_first_scans(*saved, before, 3) &&
                entries.size() >= 3 && book.custom_order == before.custom_order;
    for (int i = 0; same && i < 3; ++i) {
      same = entries[i] == entries_before[i];
    }
    const QMap<QString, QByteArray> files_now = scan_folder_files(project);
    for (auto it = files_before.constBegin(); same && it != files_before.constEnd(); ++it) {
      same = files_now.value(it.key()) == it.value();
    }
    return same;
  };
  CHECK(earlier_scans_unchanged());

  // Scan area: Whole glass for the next scans.
  step.area->setCurrentIndex(1);
  CHECK(!book.scan_book_area && earlier_scans_unchanged());
  // Resolution.
  step.resolution->setCurrentIndex(step.resolution->findData(150));
  CHECK(book.capture_dpi == 150 && earlier_scans_unchanged());
  // Mode.
  step.color->setCurrentIndex(1);
  CHECK(book.capture_mode == patchy::ui::ScanColorMode::Grayscale && earlier_scans_unchanged());
  // The next scan is made with all three and holds two pages.
  if (!scan_next(dialog, 4)) {
    return;
  }
  CHECK(book.scans[3].page_mode == two && book.scans[3].dpi == 150.0 &&
        book.scans[3].capture_mode == patchy::ui::ScanColorMode::Grayscale &&
        book.scans[3].area == patchy::ui::BookScanArea::Glass);
  {
    const QImage scanned(QDir(project).filePath(book.scans[3].file));
    // The whole glass, not cut to the book area (the test scanner hands out its image as it is).
    CHECK(scanned.size() == QSize(kBedW, kBedH) && scanned.isGrayscale());
  }
  CHECK(earlier_scans_unchanged() && dialog.highlighted_scans().empty());
  // Pages: one page for the next scans.
  step.pages->setCurrentIndex(1);
  CHECK(book.mode == one && earlier_scans_unchanged());
  CHECK(step.status->text() == QStringLiteral("The next scans hold one page each. Earlier scans were not changed."));
  if (!scan_next(dialog, 5)) {
    return;
  }
  CHECK(book.scans[4].page_mode == one && book.scans[3].page_mode == two && earlier_scans_unchanged());

  // Use, Tilt and the turns are not settings of the next scans: with nothing highlighted
  // they change the newest scan, which the editor shows, and their tooltips say so.
  step.pages->setCurrentIndex(0);
  if (!scan_next(dialog, 6)) {
    return;
  }
  CHECK(book.scans[5].page_mode == two && dialog.highlighted_scans().empty() && dialog.selected_scan() == 5);
  const QString newest = QStringLiteral("Changes scan 6, the newest scan. It is not a setting for the next scans.");
  CHECK(step.use->toolTip().contains(newest) && step.tilt->toolTip().contains(newest) &&
        step.rotate->toolTip().contains(newest) && step.turn_left->toolTip().contains(newest));
  const patchy::ui::BookProject six = book;
  step.use->setCurrentIndex(1);
  step.tilt->setValue(1.0);
  CHECK(book.scans[5].use == patchy::ui::BookPageUse::LeftOnly &&
        std::abs(book.scans[5].layout.spread.angle_degrees - 1.0) < 1e-9);
  CHECK(same_first_scans(book, six, 5) && earlier_scans_unchanged());
  dialog.reject();
}

// True for a widget inside a combo box, a spin box or a list: their own parts, not controls
// of the step.
bool internal_part(const QWidget* widget, const QWidget* page) {
  for (const QWidget* parent = widget->parentWidget(); parent != nullptr && parent != page;
       parent = parent->parentWidget()) {
    if (qobject_cast<const QComboBox*>(parent) != nullptr || qobject_cast<const QAbstractSpinBox*>(parent) != nullptr ||
        qobject_cast<const QAbstractScrollArea*>(parent) != nullptr) {
      return true;
    }
  }
  return false;
}

// Every button, check box, combo box and number box of the scanning step.
QList<QWidget*> step_controls(QWidget* page) {
  QList<QWidget*> controls;
  const auto add = [&controls, page](QWidget* widget) {
    if (!internal_part(widget, page)) {
      controls << widget;
    }
  };
  for (auto* widget : page->findChildren<QAbstractButton*>()) {
    add(widget);
  }
  for (auto* widget : page->findChildren<QComboBox*>()) {
    add(widget);
  }
  for (auto* widget : page->findChildren<QAbstractSpinBox*>()) {
    add(widget);
  }
  return controls;
}

// Every button and setting of the scanning step has a tooltip that says more than its
// label, in every state of the step, and so does the window's Close on every step. The
// tooltips of the controls whose target follows the highlight name that target: the next
// scans, the newest scan, the highlighted scan shown, the cover.
void ui_book_scan_scanning_step_tooltips() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_tooltips_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_tooltips_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 4; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  const EnvGuard button("PATCHY_FAKE_BOOK_SCANNER_BUTTON", "1");
  auto& manager = patchy::ui::ThemeManager::instance();
  const patchy::ui::ColorSchemePreference entry_preference = manager.preference();
  const auto restore_theme = qScopeGuard([&manager, entry_preference] {
    manager.set_preference(entry_preference, /*persist=*/false);
  });
  patchy::ui::BookScanDialog dialog(nullptr);
  dialog.set_quiet(true);
  dialog.show();
  auto* close = dialog.findChild<QPushButton*>(QStringLiteral("bookScanCloseButton"));
  CHECK(close != nullptr);
  if (close == nullptr) {
    return;
  }
  // Close says the same on every step, and what it says holds on each of them.
  const QString close_tip = close->toolTip();
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Setup);
  CHECK(close_tip.contains(QStringLiteral("Everything scanned so far stays in the book's folder")) &&
        close_tip.contains(QStringLiteral("Continue This Book")) && close_tip.contains(QStringLiteral("cancelled")));
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  const ScanningStep step(dialog);
  CHECK(step.found());
  if (!step.found()) {
    return;
  }
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);
  QListWidget& strip = *step.strip;
  QStringList listing;
  int widest = 0;
  QString widest_name;
  const QFontMetrics tip_metrics(QToolTip::font());
  // Every control, shown or not: one hidden now is shown in another state.
  const auto check_all = [&](const QString& state) {
    QList<QWidget*> controls = step_controls(step.page);
    controls << step.close;
    CHECK(controls.size() >= 24);
    listing << QString() << QStringLiteral("== ") + state;
    for (QWidget* control : controls) {
      const QString tip = control->toolTip().trimmed();
      QString label;
      if (const auto* labelled = qobject_cast<const QAbstractButton*>(control)) {
        label = labelled->text();
      }
      // More than the label again: a sentence about what it does.
      const bool says_something = tip.size() >= 30 && tip != label && tip.endsWith(QLatin1Char('.'));
      if (!says_something) {
        std::fprintf(stderr, "  %s: %s has no useful tooltip: \"%s\"\n", qPrintable(state),
                     qPrintable(control->objectName()), qPrintable(tip));
      }
      CHECK(says_something);
      CHECK(!control->objectName().isEmpty());
      // Modifier keys are named through resolve_modifier_names, never left as a token, and no
      // em dash.
      CHECK(!tip.contains(QLatin1Char('%')) && !tip.contains(QChar(0x2014)));
      listing << QStringLiteral("%1%2: %3")
                     .arg(control->objectName(), control->isHidden() ? QStringLiteral(" (hidden)") : QString(), tip);
      const int width = tip_metrics.horizontalAdvance(tip);
      if (width > widest) {
        widest = width;
        widest_name = control->objectName();
      }
    }
  };
  const QString next_setting = QStringLiteral("the next scans keep their setting.");
  const QString rescan_keeps = QStringLiteral("It keeps its place in the book");

  // No scan yet.
  CHECK(dialog.project().scans.empty());
  check_all(QStringLiteral("no scan yet"));
  CHECK(step.pages->toolTip() ==
        QStringLiteral("How many pages each of the next scans holds. The scans made so far keep their own."));
  // No scan in the editor: Use and Tilt name none.
  CHECK(!step.use->toolTip().contains(QStringLiteral("Changes scan")) &&
        !step.tilt->toolTip().contains(QStringLiteral("Changes scan")));
  CHECK(step.rescan->toolTip().startsWith(QStringLiteral("Scans the newest scan again")) && !step.rescan->isEnabled());
  CHECK(step.del->toolTip() == QStringLiteral("Deletes the newest scan from the book and from its folder. It asks first."));
  CHECK(step.scan->toolTip().contains(QStringLiteral("Space")) && step.close->toolTip() == close_tip);
  // The strip's tooltip names its keys for this platform and the empty click.
  CHECK(strip.toolTip().contains(patchy::ui::resolve_modifier_names(QStringLiteral("%CTRL%+click or Shift+click"))));
  CHECK(strip.toolTip().contains(QStringLiteral("A click on empty space in the strip clears the highlight.")));
  CHECK(step.back->toolTip().contains(QStringLiteral("A click on empty space in the page strip does the same.")));

  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  // Nothing highlighted: the four capture and page settings are the next scans', and what
  // belongs to one scan names the newest, which the editor shows.
  check_all(QStringLiteral("nothing highlighted"));
  const QString newest = QStringLiteral("Changes scan 3, the newest scan. It is not a setting for the next scans.");
  CHECK(step.pages->toolTip().contains(QStringLiteral("each of the next scans")));
  CHECK(step.resolution->toolTip() == QStringLiteral("The resolution of the next scans. Earlier scans keep their own."));
  CHECK(step.color->toolTip() ==
        QStringLiteral("Scan the next pages in color or grayscale. Earlier scans keep their own."));
  CHECK(step.area->toolTip().startsWith(QStringLiteral("How much of the glass the next scans take.")));
  CHECK(step.use->toolTip().endsWith(newest) && step.tilt->toolTip().endsWith(newest) &&
        step.turn_left->toolTip().endsWith(newest) && step.turn_right->toolTip().endsWith(newest) &&
        step.rotate->toolTip().endsWith(newest));
  CHECK(step.rescan->toolTip().startsWith(QStringLiteral("Scans the newest scan again and replaces it.")) &&
        step.rescan->toolTip().contains(rescan_keeps));
  CHECK(step.del->toolTip().startsWith(QStringLiteral("Deletes the newest scan")) &&
        !step.del->toolTip().contains(QStringLiteral("Delete key")));

  // One scan highlighted: everything names scan 2, and the capture settings say that they
  // only set its rescan.
  click_page(strip, 3);
  CHECK(dialog.highlighted_scans() == std::vector<int>({1}));
  check_all(QStringLiteral("scan 2 highlighted"));
  const QString shown_two = QStringLiteral("Changes scan 2, the scan shown.");
  CHECK(step.pages->toolTip().startsWith(QStringLiteral("How many pages the highlighted scans hold.")) &&
        step.pages->toolTip().endsWith(QStringLiteral("The next scans keep their setting.")));
  CHECK(step.resolution->toolTip().startsWith(QStringLiteral("The resolution Rescan This Scan uses for scan 2.")) &&
        step.resolution->toolTip().endsWith(next_setting));
  CHECK(step.color->toolTip().startsWith(QStringLiteral("Color or grayscale for Rescan This Scan on scan 2.")) &&
        step.color->toolTip().endsWith(next_setting));
  CHECK(step.area->toolTip().startsWith(QStringLiteral("How much of the glass Rescan This Scan takes for scan 2.")) &&
        step.area->toolTip().endsWith(next_setting));
  CHECK(step.use->toolTip().endsWith(shown_two) && step.tilt->toolTip().endsWith(shown_two) &&
        step.turn_left->toolTip().endsWith(shown_two) && step.rotate->toolTip().endsWith(shown_two));
  CHECK(step.rescan->text() == QStringLiteral("Rescan This Scan") &&
        step.rescan->toolTip().startsWith(QStringLiteral("Scans scan 2 again and replaces it.")) &&
        step.rescan->toolTip().contains(rescan_keeps));
  CHECK(step.del->toolTip().startsWith(QStringLiteral("Deletes scan 2 from the book")) &&
        step.del->toolTip().contains(QStringLiteral("The Delete key does the same.")));
  // A picture of one tooltip, as Qt shows it, under its button.
  {
    QApplication::processEvents();
    QImage window = patchy::test::ui::capture_widget_artifact("ui_book_scan_tooltips_one_highlighted", dialog);
    const QImage tip = patchy::test::ui::render_widget_tooltip(*step.del);
    CHECK(!tip.isNull() && !window.isNull());
    if (!tip.isNull() && !window.isNull()) {
      const QPoint anchor = step.del->mapTo(&dialog, QPoint(step.del->width() / 2, 0));
      const QPoint at(std::clamp(anchor.x(), 4, std::max(4, window.width() - tip.width() - 4)),
                      std::max(4, anchor.y() - tip.height() - 6));
      QPainter painter(&window);
      painter.drawImage(at, tip);
      painter.end();
      patchy::test::ui::save_image_artifact("ui_book_scan_tooltip_delete_this_scan", window);
      patchy::test::ui::save_image_artifact("ui_book_scan_tooltip_delete_this_scan_alone", tip);
    }
    QToolTip::hideText();
  }

  // Several highlighted: Use and the turns name all of them, Tilt and Rescan the scan shown
  // (with the reason the others are left), Delete all.
  click_page(strip, 5, Qt::ControlModifier);
  CHECK(dialog.highlighted_scans() == std::vector<int>({1, 2}) && dialog.selected_scan() == 2);
  check_all(QStringLiteral("scans 2 and 3 highlighted, scan 3 shown"));
  CHECK(step.rescan->toolTip().startsWith(QStringLiteral("Scans scan 3 again and replaces it.")) &&
        step.rescan->toolTip().endsWith(QStringLiteral("each scan needs its own pages on the glass.")));
  const QString both_scans = QStringLiteral("Changes the 2 highlighted scans.");
  CHECK(step.use->toolTip().endsWith(both_scans) && step.turn_left->toolTip().endsWith(both_scans) &&
        step.turn_right->toolTip().endsWith(both_scans) && step.rotate->toolTip().endsWith(both_scans));
  CHECK(step.rotate->text() == QStringLiteral("Turn 2 Scans 180 Degrees"));
  CHECK(step.tilt->toolTip().contains(QStringLiteral("Changes scan 3, the scan shown.")) &&
        step.tilt->toolTip().endsWith(QStringLiteral("so the other highlighted scans keep theirs.")));
  CHECK(step.resolution->toolTip().contains(QStringLiteral("for scan 3.")));
  CHECK(step.del->toolTip().startsWith(QStringLiteral("Deletes every highlighted scan")) &&
        step.del->toolTip().contains(QStringLiteral("The Delete key does the same.")));

  // The cover shown.
  click_page(strip, 0);
  CHECK(dialog.cover_selected());
  check_all(QStringLiteral("cover shown"));
  CHECK(step.rescan->text() == QStringLiteral("Rescan Cover") &&
        step.rescan->toolTip().startsWith(QStringLiteral("Scans the cover shown again and replaces it.")));
  CHECK(step.tilt->toolTip().startsWith(QStringLiteral("The angle of the cover's outline")) &&
        !step.tilt->toolTip().contains(QStringLiteral("Changes scan")));
  CHECK(step.cover_margin->toolTip().contains(QStringLiteral("spine line")) && !step.cover_margin->isHidden());

  // The empty click: the tooltips are the next scans' again.
  CHECK(click_empty(strip));
  CHECK(step.resolution->toolTip() == QStringLiteral("The resolution of the next scans. Earlier scans keep their own."));
  CHECK(step.rescan->toolTip().startsWith(QStringLiteral("Scans the newest scan again")) &&
        step.use->toolTip().endsWith(newest));

  // While a scan runs: Cancel Scan is shown with its tooltip, and the buttons that are off
  // keep theirs.
  {
    const EnvGuard slow("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "250");
    dialog.start_page_scan();
    QApplication::processEvents();
    CHECK(dialog.scan_in_progress() && !step.cancel->isHidden());
    check_all(QStringLiteral("a scan is running"));
    CHECK(step.cancel->toolTip().contains(QStringLiteral("the book stays as it was before this scan")));
    CHECK(!step.rescan->isEnabled() && !step.rescan->toolTip().isEmpty() && !step.finished->toolTip().isEmpty());
    wait_for_scan(dialog);
  }
  QApplication::processEvents();
  CHECK(dialog.project().scans.size() == 4);
  check_all(QStringLiteral("after the scan"));
  CHECK(step.use->toolTip().contains(QStringLiteral("Changes scan 4, the newest scan.")));

  // The review step: Close still says the same.
  dialog.finish_scanning();
  CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review && step.close->toolTip() == close_tip);

  // The texts, for reading: test-artifacts/ui_book_scan_tooltips.txt.
  std::fprintf(stderr, "  widest tooltip: %d px on one line (%s)\n", widest, qPrintable(widest_name));
  QFile out(QDir::current().filePath(QStringLiteral("test-artifacts/ui_book_scan_tooltips.txt")));
  if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    out.write(listing.join(QLatin1Char('\n')).toUtf8());
  }
  dialog.reject();
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_strip_click_ui_tests() {
  return {
      {"ui_book_scan_empty_strip_click_clears_the_highlight", ui_book_scan_empty_strip_click_clears_the_highlight},
      {"ui_book_scan_empty_strip_click_in_a_full_strip", ui_book_scan_empty_strip_click_in_a_full_strip},
      {"ui_book_scan_empty_strip_click_keeps_typed_values", ui_book_scan_empty_strip_click_keeps_typed_values},
      {"ui_book_scan_next_scan_settings_leave_scans_alone", ui_book_scan_next_scan_settings_leave_scans_alone},
      {"ui_book_scan_scanning_step_tooltips", ui_book_scan_scanning_step_tooltips},
  };
}
