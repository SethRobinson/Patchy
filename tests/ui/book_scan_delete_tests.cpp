// Scan a Book to PDF, Delete in the scanning step (docs/book-scan-delete.md): whole scans
// taken out of the book and its folder, the page order, page numbers and page size that
// follow, and the scan file names that are never given out twice. Driven offscreen through
// the test scanner (PATCHY_FAKE_BOOK_SCANNER) with synthetic pages only.
#include "core/book_scan.hpp"
#include "formats/pdf_file.hpp"
#include "ui/app_settings.hpp"
#include "ui/book_pdf_export.hpp"
#include "ui/book_scan_dialog.hpp"
#include "ui/book_scan_project.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/scanner_session.hpp"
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
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTest>
#include <QtGlobal>

#include <cmath>
#include <cstdint>
#include <cstdio>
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
// The glass of these tests: 3 inches wide at 300 dpi. An open book is 2.4 x 1.6 inches,
// two pages of 1.2 x 1.6 inches.
constexpr int kBedW = 900;
constexpr int kBedH = 600;
constexpr double kPageW = 1.2;
constexpr double kPageH = 1.6;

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

bool write_bytes(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

// Every file under `folder` with its bytes, by relative path.
QMap<QString, QByteArray> folder_files(const QString& folder) {
  QMap<QString, QByteArray> files;
  const QDir root(folder);
  QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    files.insert(root.relativeFilePath(path), read_bytes(path));
  }
  return files;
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

// The gray values that tell the pages apart: a block in the top outer corner of each page.
// Spread `k` (1 to 7) has left_id(k) on its left page and right_id(k) on its right page.
constexpr int left_id(int k) {
  return 40 + 20 * k;
}
constexpr int right_id(int k) {
  return 50 + 20 * k;
}
constexpr double kIdBlockW = 57.0;
constexpr double kIdBlockH = 38.0;

QImage empty_bed(int width, int height) {
  QImage image(width, height, QImage::Format_RGB888);
  image.fill(QColor(22, 22, 22));
  return image;
}

// The outside of the open book on the glass: one colored block.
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
  const QString path = QDir(folder).filePath(QStringLiteral("cover.png"));
  image.save(path, "PNG");
  return path;
}

// Spread `k`: two pages with a fold shadow and text lines, the id block of each page in
// its top outer corner. The book lies a few pixels elsewhere on every scan.
QString write_spread(const QString& folder, int k, int bed_height = kBedH) {
  QImage image = empty_bed(kBedW, bed_height);
  const double shift = (k % 2 == 0 ? -1.0 : 1.0) * 4.0 * k;
  const patchy::OrientedBox book{450.0 + shift, bed_height / 2.0 - shift / 2.0, 720.0, 480.0, 0.0};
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
      if (page_x > 0.2 && page_x < 0.85 && ly > book.height * 0.15 && ly < book.height * 0.85 &&
          static_cast<int>(ly) % 16 < 4) {
        value = 40;
      }
      if (ly < kIdBlockH && lx < kIdBlockW) {
        value = left_id(k);
      } else if (ly < kIdBlockH && lx > book.width - kIdBlockW) {
        value = right_id(k);
      }
      row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = static_cast<uchar>(std::min(value, 255));
    }
  }
  const QString path = QDir(folder).filePath(QStringLiteral("spread-%1.png").arg(k));
  image.save(path, "PNG");
  return path;
}

// One page on the glass, `height_in` inches tall, its id block in its top left corner.
QString write_single(const QString& folder, const QString& name, int id, double height_in, int bed_height) {
  QImage image = empty_bed(kBedW, bed_height);
  const patchy::OrientedBox page{450.0, bed_height / 2.0, kPageW * kDpi, height_in * kDpi, 0.0};
  for (int y = 0; y < image.height(); ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      double lx = 0.0;
      double ly = 0.0;
      if (!local_point(page, x + 0.5, y + 0.5, lx, ly)) {
        continue;
      }
      int value = 238;
      if (lx > page.width * 0.2 && lx < page.width * 0.85 && ly > page.height * 0.15 && ly < page.height * 0.85 &&
          static_cast<int>(ly) % 16 < 4) {
        value = 40;
      }
      if (ly < kIdBlockH && lx < kIdBlockW) {
        value = id;
      }
      row[x * 3] = row[x * 3 + 1] = row[x * 3 + 2] = static_cast<uchar>(value);
    }
  }
  const QString path = QDir(folder).filePath(name);
  image.save(path, "PNG");
  return path;
}

// The id block of a page (a rendered page or a PDF page image): the gray value of the
// block near its top left or top right corner, to the nearest ten. The block is looked for
// down both sides, since a page smaller than the book's page size stands in the middle of
// white. 0 when neither side holds a block (a blank page).
int page_id(const QImage& page) {
  if (page.isNull() || page.width() < 80 || page.height() < 80) {
    return 0;
  }
  // Clear of the fold's shadow on the inner side of a spread's page, and of the text.
  constexpr int kInset = 30;
  const auto block = [](int value) { return value > 50 && value < 222; };
  for (const int x : {kInset, page.width() - 1 - kInset}) {
    for (int y = 0; y + 8 < page.height() / 2; ++y) {
      if (block(qGray(page.pixel(x, y)))) {
        // A few rows further in, past the blended rows at the block's edge.
        const int value = qGray(page.pixel(x, y + 8));
        if (block(value)) {
          return (value + 5) / 10 * 10;
        }
        break;
      }
    }
  }
  return 0;
}

constexpr int kBlankPage = -1;
constexpr int kCoverPage = -2;

// What every page of the book shows, in page order: a scanned page's id, kBlankPage or
// kCoverPage. A page turned upside down in the review step is read the right way up.
std::vector<int> book_page_ids(const patchy::ui::BookProject& book) {
  std::vector<int> ids;
  patchy::ui::BookScanCache cache(book);
  const auto size = patchy::ui::resolved_page_size(book);
  for (const auto& page : patchy::ui::book_page_order(book)) {
    if (page.kind == patchy::ui::BookPageRef::Kind::Blank) {
      ids.push_back(kBlankPage);
    } else if (page.kind != patchy::ui::BookPageRef::Kind::Scan) {
      ids.push_back(kCoverPage);
    } else {
      QImage image = patchy::ui::book_image_from_pixels(patchy::ui::render_book_page(book, page, size, 0, cache, false));
      ids.push_back(page_id(page.turns % 4 == 2 ? patchy::test::ui::turned_half(image) : image));
    }
  }
  return ids;
}

// Each page's image as the PDF stores it.
std::vector<QImage> pdf_page_images(const QString& path) {
  std::vector<QImage> images;
  const QByteArray raw = read_bytes(path);
  const std::vector<std::uint8_t> bytes(raw.begin(), raw.end());
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return images;
  }
  for (const auto& page : file->pages()) {
    const auto data = file->stream_data(file->get(file->get(page.resources, "XObject"), "Im0")).data;
    images.push_back(
        QImage::fromData(QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()))));
  }
  return images;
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

QStringList scan_files(const patchy::ui::BookProject& book) {
  QStringList files;
  for (const auto& scan : book.scans) {
    files << scan.file;
  }
  return files;
}

bool same_box(const patchy::OrientedBox& a, const patchy::OrientedBox& b) {
  return std::abs(a.center_x - b.center_x) < 1e-6 && std::abs(a.center_y - b.center_y) < 1e-6 &&
         std::abs(a.width - b.width) < 1e-6 && std::abs(a.height - b.height) < 1e-6 &&
         std::abs(a.angle_degrees - b.angle_degrees) < 1e-9;
}

bool same_layout(const patchy::SpreadLayout& a, const patchy::SpreadLayout& b) {
  return same_box(a.spread, b.spread) && std::abs(a.gutter - b.gutter) < 1e-9;
}

// Everything a scan holds but its file's bytes.
bool same_scan(const patchy::ui::BookScanEntry& a, const patchy::ui::BookScanEntry& b) {
  return a.file == b.file && a.dpi == b.dpi && a.capture_mode == b.capture_mode && a.page_mode == b.page_mode &&
         a.extra_turns == b.extra_turns && a.user_edited == b.user_edited && a.use == b.use &&
         same_layout(a.layout, b.layout);
}

bool same_scans(const patchy::ui::BookProject& a, const patchy::ui::BookProject& b) {
  if (a.scans.size() != b.scans.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.scans.size(); ++i) {
    if (!same_scan(a.scans[i], b.scans[i])) {
      return false;
    }
  }
  return true;
}

// A new book with its cover scanned (the test scanner's first image), at the scanning
// step, two pages per scan.
bool start_book_with_cover(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Delete Test"));
  dialog.start_cover_scan();
  wait_for_scan(dialog);
  if (dialog.step() != patchy::ui::BookScanDialog::Step::Cover) {
    return false;
  }
  if (auto* resolution = dialog.findChild<QComboBox*>(QStringLiteral("bookScanResolutionCombo"))) {
    resolution->setCurrentIndex(resolution->findData(kDpi));
  }
  dialog.start_page_scanning();
  QApplication::processEvents();
  return dialog.step() == patchy::ui::BookScanDialog::Step::Scanning;
}

// A new book without a cover scan, at the scanning step, two pages per scan.
bool start_coverless_book(patchy::ui::BookScanDialog& dialog, const QString& project) {
  dialog.set_quiet(true);
  dialog.show();
  dialog.set_project_folder(project);
  dialog.set_title(QStringLiteral("Delete Test"));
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
  CHECK(dialog.project().scans.size() == expected);
  return dialog.project().scans.size() == expected;
}

// Answers the question Delete asks. `inspect` sees the box first; with QMessageBox::NoButton
// as the answer it answers the box itself (with a key, say).
void answer_delete_question(QMessageBox::StandardButton answer, std::function<void(QMessageBox&)> inspect = {}) {
  patchy::test::ui::when_dialog_visible(
      QStringLiteral("bookScanDeleteScansMessageBox"), [answer, inspect = std::move(inspect)](QDialog& dialog) {
        auto* box = qobject_cast<QMessageBox*>(&dialog);
        CHECK(box != nullptr);
        if (box == nullptr) {
          dialog.reject();
          return;
        }
        if (inspect) {
          inspect(*box);
        }
        if (answer == QMessageBox::NoButton) {
          return;
        }
        QAbstractButton* button = box->button(answer);
        CHECK(button != nullptr);
        if (button == nullptr) {
          dialog.reject();
          return;
        }
        button->click();
      });
}

// The helpers Delete rests on, without the wizard: a custom page order that loses scans,
// the book that loses them, and the name of the next scan's file.
void ui_book_scan_delete_order_and_name_helpers() {
  using Ref = patchy::ui::BookPageRef;
  const auto left = patchy::BookPageSide::Left;
  const auto right = patchy::BookPageSide::Right;
  const auto gray = patchy::BookOutputMode::Grayscale;
  // Covers, a blank page, a turned page, a page with its own output, and scan 2's pages
  // far apart, one of them after the back cover.
  const std::vector<Ref> order{{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 0, left, 0},
                               {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                               {Ref::Kind::Scan, 2, right, 2},       {Ref::Kind::Scan, 1, left, 0, gray},
                               {Ref::Kind::Scan, 3, left, 0},        {Ref::Kind::Scan, 3, right, 1},
                               {Ref::Kind::BackCover, -1, left, 0},  {Ref::Kind::Scan, 2, left, 0}};
  const auto without = [&order](const std::vector<int>& removed) {
    std::vector<Ref> changed = order;
    patchy::ui::remove_scans_from_order(changed, removed);
    return changed;
  };
  // A middle scan: its entry goes, the later scans move down, everything else stays.
  CHECK(without({1}) ==
        std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 0, left, 0},
                          {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                          {Ref::Kind::Scan, 1, right, 2},       {Ref::Kind::Scan, 2, left, 0},
                          {Ref::Kind::Scan, 2, right, 1},       {Ref::Kind::BackCover, -1, left, 0},
                          {Ref::Kind::Scan, 1, left, 0}}));
  // The first scan.
  CHECK(without({0}) ==
        std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Blank, -1, left, 0},
                          {Ref::Kind::Scan, 1, right, 2},       {Ref::Kind::Scan, 0, left, 0, gray},
                          {Ref::Kind::Scan, 2, left, 0},        {Ref::Kind::Scan, 2, right, 1},
                          {Ref::Kind::BackCover, -1, left, 0},  {Ref::Kind::Scan, 1, left, 0}}));
  // The last scan: no index changes.
  CHECK(without({3}) ==
        std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 0, left, 0},
                          {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                          {Ref::Kind::Scan, 2, right, 2},       {Ref::Kind::Scan, 1, left, 0, gray},
                          {Ref::Kind::BackCover, -1, left, 0},  {Ref::Kind::Scan, 2, left, 0}}));
  // Several that are not adjacent, given unsorted and twice.
  CHECK(without({2, 0, 2}) ==
        std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Blank, -1, left, 0},
                          {Ref::Kind::Scan, 0, left, 0, gray},  {Ref::Kind::Scan, 1, left, 0},
                          {Ref::Kind::Scan, 1, right, 1},       {Ref::Kind::BackCover, -1, left, 0}}));
  // All of them: the covers and the blank page are left.
  CHECK(without({0, 1, 2, 3}) == std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0},
                                                   {Ref::Kind::Blank, -1, left, 0},
                                                   {Ref::Kind::BackCover, -1, left, 0}}));
  // None.
  CHECK(without({}) == order);
  // A scan with no page left in the order: only the later scans' indices change.
  {
    std::vector<Ref> changed{{Ref::Kind::Scan, 2, left, 0}, {Ref::Kind::Blank, -1, left, 0}, {Ref::Kind::Scan, 0, right, 0}};
    patchy::ui::remove_scans_from_order(changed, {1});
    CHECK(changed == std::vector<Ref>({{Ref::Kind::Scan, 1, left, 0},
                                       {Ref::Kind::Blank, -1, left, 0},
                                       {Ref::Kind::Scan, 0, right, 0}}));
  }

  const auto book_of = [](const QStringList& files) {
    patchy::ui::BookProject book;
    for (const QString& file : files) {
      patchy::ui::BookScanEntry scan;
      scan.file = file;
      book.scans.push_back(scan);
    }
    return book;
  };
  const QStringList four{QStringLiteral("scans/spread-0001.png"), QStringLiteral("scans/spread-0002.png"),
                         QStringLiteral("scans/spread-0003.png"), QStringLiteral("scans/spread-0004.png")};
  {
    // The book: the entries go, a custom order follows, indices out of range are ignored.
    patchy::ui::BookProject book = book_of(four);
    book.custom_order = order;
    book.finished_scanning = true;
    const auto taken = patchy::ui::remove_book_scans(book, {3, 1, 9, 1, -4});
    CHECK(taken.size() == 2 && taken[0].file == four[1] && taken[1].file == four[3]);
    CHECK(scan_files(book) == QStringList({four[0], four[2]}));
    CHECK(book.custom_order.has_value() &&
          *book.custom_order ==
              std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 0, left, 0},
                                {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                                {Ref::Kind::Scan, 1, right, 2},       {Ref::Kind::BackCover, -1, left, 0},
                                {Ref::Kind::Scan, 1, left, 0}}));
    CHECK(book.finished_scanning);
    // Nothing to take out: nothing changes.
    const auto before = *book.custom_order;
    CHECK(patchy::ui::remove_book_scans(book, {5}).empty() && patchy::ui::remove_book_scans(book, {}).empty());
    CHECK(book.scans.size() == 2 && *book.custom_order == before);
    // The last scans: the custom order goes too, and the book is not finished any more.
    CHECK(patchy::ui::remove_book_scans(book, {0, 1}).size() == 2);
    CHECK(book.scans.empty() && !book.custom_order.has_value() && !book.finished_scanning);
  }
  {
    // A book without a custom order gets none.
    patchy::ui::BookProject book = book_of(four);
    CHECK(patchy::ui::remove_book_scans(book, {0}).size() == 1);
    CHECK(book.scans.size() == 3 && !book.custom_order.has_value());
  }

  // The next scan's file name.
  const auto two = patchy::ui::BookScanMode::TwoPages;
  const auto one = patchy::ui::BookScanMode::OnePage;
  const auto next = [&book_of](const QStringList& files, patchy::ui::BookScanMode mode) {
    return patchy::ui::next_scan_base_name(book_of(files), mode);
  };
  // A book that never had a scan deleted keeps the names it always got.
  CHECK(next({}, two) == QStringLiteral("spread-0001") && next({}, one) == QStringLiteral("page-0001"));
  CHECK(next({four[0], four[1], four[2]}, two) == QStringLiteral("spread-0004"));
  CHECK(next({four[0], QStringLiteral("scans/page-0002.png")}, one) == QStringLiteral("page-0003"));
  // The first of three deleted: not "spread-0003", which the book still holds.
  CHECK(next({four[1], four[2]}, two) == QStringLiteral("spread-0004"));
  CHECK(next({four[1], four[2]}, one) == QStringLiteral("page-0004"));
  // The last deleted: its number is free again.
  CHECK(next({four[0], four[1]}, two) == QStringLiteral("spread-0003"));
  // Both kinds of name count, whatever the next scan is.
  CHECK(next({QStringLiteral("scans/page-0005.png")}, two) == QStringLiteral("spread-0006"));
  CHECK(next({QStringLiteral("scans/spread-0005.png")}, one) == QStringLiteral("page-0006"));
  // The name a rescan leaves when its file could not be moved onto the old name.
  CHECK(next({QStringLiteral("scans/spread-0007-new.png")}, two) == QStringLiteral("spread-0008"));
  // Names are compared without regard to case.
  CHECK(next({QStringLiteral("Scans/SPREAD-0009.PNG")}, two) == QStringLiteral("spread-0010"));
  // Files with other names count as scans only.
  CHECK(next({QStringLiteral("scans/a.png"), QStringLiteral("scans/b.png")}, two) == QStringLiteral("spread-0003"));
  CHECK(next({QStringLiteral("scans/spread-999999999999.png")}, two) == QStringLiteral("spread-0002"));
  // A number to stay above: a file of that name lies in the folder and cannot be removed.
  CHECK(patchy::ui::next_scan_base_name(book_of({four[0]}), two, 5) == QStringLiteral("spread-0006"));
  CHECK(patchy::ui::next_scan_base_name(book_of({four[0], four[1], four[2]}), one, 2) == QStringLiteral("page-0004"));
  {
    // A name anything in the book holds is passed over, a cover's too.
    patchy::ui::BookProject book = book_of({QStringLiteral("scans/x.png")});
    patchy::ui::BookCover cover;
    cover.file = QStringLiteral("scans/Spread-0002.png");
    book.cover = cover;
    CHECK(patchy::ui::next_scan_base_name(book, two) == QStringLiteral("spread-0003"));
    CHECK(patchy::ui::next_scan_base_name(book, one) == QStringLiteral("page-0002"));
  }
}

// A new scan never takes the file name of a scan the book still holds. Three scans, the
// first deleted, a fourth scanned: by the count of scans it would have been written over
// the third. The surviving scans keep their bytes and pages through new scans, a rescan,
// Delete Last and Continue This Book, and a book without a custom page order stays
// without one.
void ui_book_scan_delete_never_reuses_a_scan_file_name() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_names_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_names_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("names.pdf"));
  QStringList spreads;
  for (int k = 1; k <= 7; ++k) {
    spreads << write_spread(inputs, k);
  }
  const QString cover = write_cover(inputs);
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  const QDir folder(project);
  const auto file = [&folder](const char* name) { return folder.filePath(QString::fromLatin1(name)); };
  QByteArray saved_json;
  QStringList saved_files;
  QMap<QString, QByteArray> saved_folder;
  {
    const QStringList files{cover, spreads[0], spreads[1], spreads[2], spreads[3], spreads[4], spreads[5]};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project)) {
      CHECK(false);
      return;
    }
    for (std::size_t i = 1; i <= 3; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    const auto& book = dialog.project();
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    auto* del = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeleteScanButton"));
    CHECK(strip != nullptr && status != nullptr && del != nullptr);
    if (strip == nullptr || status == nullptr || del == nullptr) {
      return;
    }
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0001.png"), QStringLiteral("scans/spread-0002.png"),
                                           QStringLiteral("scans/spread-0003.png")}));
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(1), right_id(1), left_id(2), right_id(2),
                                                   left_id(3), right_id(3), kCoverPage}));
    const QByteArray second = read_bytes(file("scans/spread-0002.png"));
    const QByteArray third = read_bytes(file("scans/spread-0003.png"));
    CHECK(!second.isEmpty() && !third.isEmpty() && second != third);
    for (const char* copy : {"scans/spread-0001.png", "thumbs/spread-0001.png", "thumbs/spread-0001-view.jpg"}) {
      CHECK(QFile::exists(file(copy)));
    }

    // The first scan highlighted and deleted: its file and both copies go, and nothing else.
    dialog.select_scan_for_editing(0);
    CHECK(del->text() == QStringLiteral("Delete This Scan"));
    del->click();
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0002.png"), QStringLiteral("scans/spread-0003.png")}));
    for (const char* copy : {"scans/spread-0001.png", "thumbs/spread-0001.png", "thumbs/spread-0001-view.jpg"}) {
      CHECK(!QFile::exists(file(copy)));
    }
    CHECK(read_bytes(file("scans/spread-0002.png")) == second && read_bytes(file("scans/spread-0003.png")) == third);
    CHECK(QFile::exists(file("scans/cover.png")) && QFile::exists(file("thumbs/spread-0002.png")) &&
          QFile::exists(file("thumbs/spread-0003-view.jpg")));
    CHECK(!read_bytes(file("book.json")).contains("spread-0001"));
    CHECK(status->text() == QStringLiteral("Scan 1 was deleted."));
    // No highlight, and the newest scan left is in the editor.
    CHECK(dialog.highlighted_scans().empty() && dialog.selected_scan() == 1 && selected_rows(*strip).empty());
    CHECK(strip->count() == 6 && strip->item(1)->text() == QStringLiteral("1") &&
          strip->item(4)->text() == QStringLiteral("4"));
    CHECK(book_page_ids(book) ==
          std::vector<int>({kCoverPage, left_id(2), right_id(2), left_id(3), right_id(3), kCoverPage}));
    CHECK(!book.custom_order.has_value());

    // The next scan is the fourth file, not a new "spread-0003".
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(book.scans[2].file == QStringLiteral("scans/spread-0004.png"));
    CHECK(read_bytes(file("scans/spread-0002.png")) == second && read_bytes(file("scans/spread-0003.png")) == third);
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(2), right_id(2), left_id(3), right_id(3),
                                                   left_id(4), right_id(4), kCoverPage}));

    // A rescan keeps its scan's file name, and the other files their bytes.
    const QByteArray fourth = read_bytes(file("scans/spread-0004.png"));
    dialog.select_scan_for_editing(0);
    dialog.rescan_selected();
    wait_for_scan(dialog);
    QApplication::processEvents();
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0002.png"), QStringLiteral("scans/spread-0003.png"),
                                           QStringLiteral("scans/spread-0004.png")}));
    CHECK(!QFile::exists(file("scans/spread-0002-new.png")));
    CHECK(read_bytes(file("scans/spread-0002.png")) != second);
    CHECK(read_bytes(file("scans/spread-0003.png")) == third && read_bytes(file("scans/spread-0004.png")) == fourth);
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(5), right_id(5), left_id(3), right_id(3),
                                                   left_id(4), right_id(4), kCoverPage}));
    dialog.back_to_next_pages();

    // Delete Last, with nothing highlighted: the newest scan. Its number is free again.
    CHECK(del->text() == QStringLiteral("Delete Last") && dialog.highlighted_scans().empty());
    del->click();
    CHECK(book.scans.size() == 2 && !QFile::exists(file("scans/spread-0004.png")));
    CHECK(status->text() == QStringLiteral("Scan 3 was deleted."));
    CHECK(dialog.selected_scan() == 1);
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(book.scans[2].file == QStringLiteral("scans/spread-0004.png"));
    CHECK(read_bytes(file("scans/spread-0003.png")) == third);
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(5), right_id(5), left_id(3), right_id(3),
                                                   left_id(6), right_id(6), kCoverPage}));
    // Covers at both ends and no custom order: the next pages always land before the back cover.
    CHECK(!book.custom_order.has_value());
    CHECK(strip->count() == 8 && strip->item(0)->text() == QStringLiteral("Front cover") &&
          strip->item(7)->text() == QStringLiteral("Back cover"));
    saved_json = patchy::ui::book_project_json(book);
    saved_files = scan_files(book);
    dialog.reject();
    saved_folder = folder_files(project);
  }
  // Continue This Book: the same scans and files, and the next scan gets a new number.
  {
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", spreads[6].toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    const auto& book = dialog.project();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
    CHECK(scan_files(book) == saved_files && patchy::ui::book_project_json(book) == saved_json);
    if (!scan_next(dialog, 4)) {
      return;
    }
    CHECK(book.scans[3].file == QStringLiteral("scans/spread-0005.png"));
    for (const QString& kept : saved_files) {
      CHECK(read_bytes(folder.filePath(kept)) == saved_folder.value(kept));
    }
    // The middle one of the scans goes; the PDF holds the pages that are left, in order.
    dialog.select_scan_for_editing(1);
    dialog.delete_selected_scans();
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0002.png"), QStringLiteral("scans/spread-0004.png"),
                                           QStringLiteral("scans/spread-0005.png")}));
    CHECK(!QFile::exists(file("scans/spread-0003.png")));
    dialog.finish_scanning();
    CHECK(dialog.export_pdf(pdf_path, false));
    dialog.reject();
  }
  const std::vector<QImage> pages = pdf_page_images(pdf_path);
  CHECK(pages.size() == 8);
  if (pages.size() == 8) {
    const int expected[] = {left_id(5), right_id(5), left_id(6), right_id(6), left_id(7), right_id(7)};
    for (std::size_t i = 0; i < 6; ++i) {
      CHECK(page_id(pages[i + 1]) == expected[i]);
    }
  }
}

// The Delete button and what it asks: its text and state with nothing, one scan and several
// highlighted, with the cover shown and while a scan runs; the question that names the
// scans and their pages, with No as its default; No keeping everything; the
// scanner's own button dropped while the question is open; the Delete key in and out of a
// number box; every scan deleted and the book scanned again.
void ui_book_scan_delete_button_question_and_keys() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_button_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_button_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  QStringList spreads;
  for (int k = 1; k <= 7; ++k) {
    spreads << write_spread(inputs, k);
  }
  for (int i = 0; i < 16; ++i) {
    files << spreads[i % 7];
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
  if (!start_book_with_cover(dialog, project)) {
    CHECK(false);
    return;
  }
  auto* del = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeleteScanButton"));
  auto* rescan = dialog.findChild<QPushButton*>(QStringLiteral("bookScanRescanButton"));
  auto* back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanBackToNextButton"));
  auto* select_all = dialog.findChild<QPushButton*>(QStringLiteral("bookScanSelectAllButton"));
  auto* finished = dialog.findChild<QPushButton*>(QStringLiteral("bookScanFinishedButton"));
  auto* scan = dialog.findChild<QPushButton*>(QStringLiteral("bookScanScanButton"));
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
  auto* instruction = dialog.findChild<QLabel*>(QStringLiteral("bookScanInstructionLabel"));
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* hint = dialog.findChild<QLabel*>(QStringLiteral("bookScanGrayscaleHint"));
  const bool found = del != nullptr && rescan != nullptr && back != nullptr && select_all != nullptr &&
                     finished != nullptr && scan != nullptr && strip != nullptr && status != nullptr &&
                     instruction != nullptr && tilt != nullptr && hint != nullptr;
  CHECK(found);
  if (!found) {
    return;
  }
  const auto& book = dialog.project();
  const auto picked = [&dialog] { return dialog.highlighted_scans(); };
  const auto themed_capture = [&](const std::string& name) {
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact(name + "_dark", dialog);
    manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
    patchy::ui::rebuild_themed_styles_in(dialog);
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact(name + "_light", dialog);
    manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
    patchy::ui::rebuild_themed_styles_in(dialog);
    QApplication::processEvents();
  };
  manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  patchy::ui::rebuild_themed_styles_in(dialog);

  // No scan yet: the button is there beside Rescan, off, and never the default button.
  CHECK(!del->isHidden() && !del->isEnabled() && del->text() == QStringLiteral("Delete Last"));
  CHECK(!del->autoDefault() && !del->isDefault() && scan->isDefault());
  dialog.delete_selected_scans();
  CHECK(book.scans.empty());
  for (std::size_t i = 1; i <= 3; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  // Gray pages in a color capture: the first scan brought the grayscale offer.
  CHECK(!hint->isHidden());

  // Nothing highlighted: Delete Last, the newest scan.
  CHECK(del->isEnabled() && del->text() == QStringLiteral("Delete Last") && picked().empty());
  CHECK(del->x() > rescan->x() && del->x() < select_all->x());
  themed_capture("ui_book_scan_delete_nothing_highlighted");
  // One scan highlighted.
  dialog.select_scan_for_editing(1);
  CHECK(del->isEnabled() && del->text() == QStringLiteral("Delete This Scan"));
  CHECK(rescan->text() == QStringLiteral("Rescan This Scan"));
  themed_capture("ui_book_scan_delete_one_highlighted");
  // Several: the button counts them, and the instruction says Delete takes them all.
  dialog.highlight_scans({0, 2});
  CHECK(del->isEnabled() && del->text() == QStringLiteral("Delete 2 Scans"));
  CHECK(instruction->text().contains(QStringLiteral("act on scan 3")) &&
        instruction->text().contains(QStringLiteral("Delete deletes all of them")));
  themed_capture("ui_book_scan_delete_several_highlighted");
  // The cover shown: no Delete, and the action does nothing. Covers are not deleted here.
  dialog.select_cover_for_editing();
  CHECK(dialog.cover_selected() && del->isHidden());
  dialog.delete_selected_scans();
  CHECK(book.scans.size() == 3 && book.cover.has_value());
  dialog.back_to_next_pages();
  CHECK(!del->isHidden() && del->isEnabled() && del->text() == QStringLiteral("Delete Last"));

  // While a scan runs the button is off, and neither the action nor the key deletes.
  dialog.highlight_scans({0});
  {
    const EnvGuard slow("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "300");
    dialog.start_page_scan();
    CHECK(dialog.scan_in_progress() && !del->isEnabled() && !rescan->isEnabled() && !finished->isEnabled());
    dialog.delete_selected_scans();
    dialog.activateWindow();
    scan->setFocus();
    QTest::keyClick(scan, Qt::Key_Delete);
    QApplication::processEvents();
    CHECK(dialog.scan_in_progress() && book.scans.size() == 3);
    wait_for_scan(dialog);
  }
  QApplication::processEvents();
  CHECK(book.scans.size() == 4 && del->isEnabled() && del->text() == QStringLiteral("Delete Last") && picked().empty());

  // The question. No is its default button and keeps everything, the files included.
  // A press of the scanner's own button while it is open starts no scan.
  const auto dropped_presses = [] {
    return patchy::ui::scanner_log_lines().join(QLatin1Char('\n')).count(QStringLiteral("a dialog is open"));
  };
  dialog.set_quiet(false);
  dialog.select_scan_for_editing(1);
  const patchy::ui::BookProject before = book;
  const QMap<QString, QByteArray> files_before = folder_files(project);
  const QString status_before = status->text();
  bool asked = false;
  CHECK(dialog.scanner_button_listening());
  answer_delete_question(QMessageBox::NoButton, [&](QMessageBox& box) {
    asked = true;
    CHECK(box.text().contains(QStringLiteral("Delete scan 2?")));
    CHECK(box.text().contains(QStringLiteral("Scan 2: pages 3 and 4")));
    CHECK(box.text().contains(QStringLiteral("The scan files are deleted from the book's folder.")));
    // No is the default button and holds the focus, so Enter and Space both answer No.
    auto* no = qobject_cast<QPushButton*>(box.button(QMessageBox::No));
    auto* yes = qobject_cast<QPushButton*>(box.button(QMessageBox::Yes));
    CHECK(no != nullptr && yes != nullptr);
    if (no == nullptr || yes == nullptr) {
      box.reject();
      return;
    }
    CHECK(box.defaultButton() == no && no->isDefault() && !yes->isDefault() && box.focusWidget() == no);
    const auto drops = dropped_presses();
    patchy::ui::press_test_scanner_button();
    CHECK(!dialog.scan_in_progress() && dropped_presses() == drops + 1);
    // A stray Enter: the box closes and nothing is deleted.
    QTest::keyClick(&box, Qt::Key_Return);
    CHECK(!box.isVisible());
  });
  const auto check_nothing_deleted = [&] {
    QApplication::processEvents();
    CHECK(asked && !dialog.scan_in_progress());
    CHECK(same_scans(book, before) && book.custom_order == before.custom_order);
    CHECK(folder_files(project) == files_before);
    CHECK(picked() == std::vector<int>({1}) && status->text() == status_before && strip->count() == 10);
  };
  del->click();
  check_nothing_deleted();
  // A picture of the question. The box is given the theme's sheet here (in the app it has
  // it from its owner); that restyle lays its buttons out again and moves the focus, so the
  // focus is put back on the default button, where the checks above found it.
  const auto capture_question = [](QMessageBox& box, const std::string& name) {
    patchy::test::ui::ensure_capture_themed(box);
    QApplication::processEvents();
    if (QAbstractButton* no = box.button(QMessageBox::No)) {
      no->setFocus();
    }
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact(name, box);
  };
  // Asked again and answered with a click on No.
  asked = false;
  answer_delete_question(QMessageBox::No, [&](QMessageBox& box) {
    asked = true;
    capture_question(box, "ui_book_scan_delete_question_dark");
  });
  del->click();
  check_nothing_deleted();

  // Yes, with two scans highlighted that are not adjacent: both named with their pages.
  dialog.highlight_scans({0, 2});
  asked = false;
  answer_delete_question(QMessageBox::Yes, [&](QMessageBox& box) {
    asked = true;
    CHECK(box.text().contains(QStringLiteral("Delete 2 scans?")));
    CHECK(box.text().contains(QStringLiteral("Scan 1: pages 1 and 2")));
    CHECK(box.text().contains(QStringLiteral("Scan 3: pages 5 and 6")));
    CHECK(!box.text().contains(QStringLiteral("Scan 2:")));
    manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
    capture_question(box, "ui_book_scan_delete_question_light");
    manager.set_preference(patchy::ui::ColorSchemePreference::Dark, /*persist=*/false);
  });
  del->click();
  QApplication::processEvents();
  CHECK(asked && book.scans.size() == 2);
  CHECK(scan_files(book) == QStringList({before.scans[1].file, before.scans[3].file}));
  CHECK(status->text() == QStringLiteral("2 scans were deleted."));
  // Afterwards: no highlight, the newest scan left in the editor, the next pages follow.
  CHECK(picked().empty() && dialog.selected_scan() == 1 && selected_rows(*strip).empty());
  CHECK(back->isHidden() && del->text() == QStringLiteral("Delete Last") && rescan->text() == QStringLiteral("Rescan Last"));
  CHECK(strip->count() == 6 && strip->item(4)->text() == QStringLiteral("4"));
  CHECK(finished->text().contains(QStringLiteral("4")));
  CHECK(instruction->text().contains(QStringLiteral("Turn to pages 5 and 6")));
  // The first scan went, and the grayscale offer it had brought with it.
  CHECK(hint->isHidden());
  CHECK(!book.custom_order.has_value());
  themed_capture("ui_book_scan_delete_after");

  // The Delete key: the highlighted scans only, and not while a number box has the focus.
  dialog.set_quiet(true);
  dialog.activateWindow();
  scan->setFocus();
  QTest::keyClick(scan, Qt::Key_Delete);
  QApplication::processEvents();
  CHECK(book.scans.size() == 2);  // nothing highlighted: nothing deleted
  dialog.select_scan_for_editing(0);
  tilt->setFocus();
  QTest::keyClick(tilt, Qt::Key_Delete);
  QApplication::processEvents();
  CHECK(book.scans.size() == 2 && picked() == std::vector<int>({0}));
  scan->setFocus();
  QTest::keyClick(scan, Qt::Key_Delete);
  CHECK(process_events_until([&book] { return book.scans.size() == 1; }, 2000));
  CHECK(status->text() == QStringLiteral("Scan 1 was deleted.") && picked().empty());
  // Space is still Scan.
  QTest::keyClick(scan, Qt::Key_Space);
  CHECK(process_events_until([&] { return book.scans.size() == 2 && !dialog.scan_in_progress(); }, 5000));

  // A long list: the question counts the scans and their pages.
  for (std::size_t i = 3; i <= 9; ++i) {
    if (!scan_next(dialog, i)) {
      return;
    }
  }
  dialog.set_quiet(false);
  select_all->click();
  CHECK(picked().size() == 9 && del->text() == QStringLiteral("Delete 9 Scans"));
  asked = false;
  answer_delete_question(QMessageBox::Yes, [&](QMessageBox& box) {
    asked = true;
    CHECK(box.text().contains(QStringLiteral("Delete 9 scans?")));
    CHECK(box.text().contains(QStringLiteral("Together they hold 18 page(s) of the book.")));
    CHECK(!box.text().contains(QStringLiteral("Scan 1:")));
  });
  del->click();
  QApplication::processEvents();
  dialog.set_quiet(true);
  // Every scan deleted: a usable scanning step, as before the first scan.
  CHECK(asked && book.scans.empty() && status->text() == QStringLiteral("9 scans were deleted."));
  CHECK(!del->isHidden() && !del->isEnabled() && del->text() == QStringLiteral("Delete Last"));
  CHECK(!rescan->isEnabled() && !select_all->isEnabled() && scan->isEnabled() && finished->isEnabled());
  CHECK(picked().empty() && dialog.selected_scan() == -1 && back->isHidden());
  CHECK(strip->count() == 2 && strip->item(0)->text() == QStringLiteral("Front cover"));
  CHECK(instruction->text().contains(QStringLiteral("Open the book at the first pages")));
  CHECK(!book.finished_scanning && !book.custom_order.has_value());
  {
    const QMap<QString, QByteArray> left = folder_files(project);
    const QStringList kept{QStringLiteral("book.json"), QStringLiteral("scans/cover.png"),
                           QStringLiteral("thumbs/cover-view.jpg"), QStringLiteral("thumbs/cover.png")};
    if (left.keys() != kept) {
      std::fprintf(stderr, "  files left: %s\n", qPrintable(left.keys().join(QStringLiteral(", "))));
    }
    CHECK(left.keys() == kept);
    const QJsonObject root = QJsonDocument::fromJson(left.value(QStringLiteral("book.json"))).object();
    CHECK(root.value(QStringLiteral("scans")).toArray().isEmpty() && !root.contains(QStringLiteral("pages")));
  }
  themed_capture("ui_book_scan_delete_all_deleted");
  // The next scan starts the pages again, with the first file name and the grayscale offer.
  if (!scan_next(dialog, 1)) {
    return;
  }
  CHECK(book.scans[0].file == QStringLiteral("scans/spread-0001.png"));
  CHECK(strip->count() == 4 && del->isEnabled() && !hint->isHidden());
  CHECK(instruction->text().contains(QStringLiteral("Turn to pages 3 and 4")));
  dialog.reject();
}

// The button row holds Rescan, Delete, Cancel Scan, Back to Next Pages, Select All Scans,
// Finished and Scan at once while a scan runs with scans highlighted. In every language it
// fits the window as wide as that language's wizard is anyway: no button narrower than its
// text, none outside the window or over another, and the window not made wider. Where the
// labels are too long for one line (Spanish) the buttons that act on scans wrap onto a
// second one.
void ui_book_scan_delete_button_row_fits_in_every_language() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_row_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_row_project")) + QStringLiteral("/book");
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  const QString cover = write_cover(inputs);
  QStringList spreads;
  for (int k = 1; k <= 3; ++k) {
    spreads << write_spread(inputs, k);
  }
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  {
    const QStringList files{cover, spreads[0], spreads[1], spreads[2]};
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project)) {
      CHECK(false);
      return;
    }
    for (std::size_t i = 1; i <= 3; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    dialog.reject();
  }
  int checked = 0;
  for (const auto& language : languages.languages()) {
    CHECK(languages.set_language(language.code, false));
    const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", spreads[0].toUtf8());
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
    if (dialog.step() != patchy::ui::BookScanDialog::Step::Scanning) {
      dialog.reject();
      continue;
    }
    const int scans = static_cast<int>(dialog.project().scans.size());
    // The window's width with the fewest buttons in the row (no highlight, no scan running).
    const int width_before = dialog.width();
    // Every scan highlighted: the longest Delete text, with its count.
    dialog.select_all_scans();
    QList<QPushButton*> row;
    for (const char* name : {"bookScanRescanButton", "bookScanDeleteScanButton", "bookScanCancelButton",
                             "bookScanBackToNextButton", "bookScanSelectAllButton", "bookScanFinishedButton",
                             "bookScanScanButton"}) {
      if (auto* button = dialog.findChild<QPushButton*>(QString::fromLatin1(name))) {
        row << button;
      }
    }
    CHECK(row.size() == 7);
    {
      const EnvGuard slow("PATCHY_FAKE_BOOK_SCANNER_DELAY_MS", "250");
      dialog.start_page_scan();
      QApplication::processEvents();
      CHECK(dialog.scan_in_progress());
      bool fits = dialog.width() == width_before;
      QList<QRect> places;
      for (QPushButton* button : row) {
        const QRect place(button->mapTo(&dialog, QPoint(0, 0)), button->size());
        fits = fits && button->isVisible() && button->width() >= button->sizeHint().width() &&
               button->height() >= button->sizeHint().height() && dialog.rect().contains(place);
        for (const QRect& other : places) {
          fits = fits && !other.intersects(place);
        }
        places << place;
      }
      if (!fits) {
        std::fprintf(stderr, "  %s: window %d wide, %d before\n", qPrintable(language.code), dialog.width(), width_before);
        for (QPushButton* button : row) {
          const QPoint at = button->mapTo(&dialog, QPoint(0, 0));
          std::fprintf(stderr, "    %s: visible %d, at %d,%d, %d x %d, needs %d x %d\n", qPrintable(button->objectName()),
                       button->isVisible() ? 1 : 0, at.x(), at.y(), button->width(), button->height(),
                       button->sizeHint().width(), button->sizeHint().height());
        }
      }
      CHECK(fits);
      if (language.code == QLatin1String("de") || language.code == QLatin1String("es")) {
        patchy::test::ui::save_widget_artifact("ui_book_scan_delete_row_" + language.code.toStdString(), dialog);
      }
      wait_for_scan(dialog);
    }
    QApplication::processEvents();
    // Delete Last: the scan this language's run added goes again, so the book stays three scans.
    CHECK(static_cast<int>(dialog.project().scans.size()) == scans + 1);
    dialog.delete_selected_scans();
    CHECK(static_cast<int>(dialog.project().scans.size()) == scans);
    dialog.reject();
    ++checked;
  }
  CHECK(checked >= 12);
}

// A custom page order follows a deletion: the deleted scans' pages go, the later scans keep
// their pages, and blank pages, covers, a page's turn and its own output stay where they
// are. The question names the pages as the strip numbers them, and a scan with no page
// left in the book. The PDF and a script's export hold the pages that are left. A book
// that loses its last scan loses its custom order too and is not finished any more.
void ui_book_scan_delete_follows_a_custom_order() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_order_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_order_project")) + QStringLiteral("/book");
  const QString pdf_path = QDir(inputs).filePath(QStringLiteral("order.pdf"));
  const QString script_pdf = QDir(inputs).filePath(QStringLiteral("order-script.pdf"));
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 5; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  using Ref = patchy::ui::BookPageRef;
  const auto left = patchy::BookPageSide::Left;
  const auto right = patchy::BookPageSide::Right;
  const auto color = patchy::BookOutputMode::Color;
  std::vector<Ref> final_order;
  std::vector<int> final_ids;
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project)) {
      CHECK(false);
      return;
    }
    for (std::size_t i = 1; i <= 4; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    auto* del = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeleteScanButton"));
    auto* use = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUseCombo"));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPagesList"));
    auto* page_output = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPageOutputCombo"));
    auto* blank = dialog.findChild<QPushButton*>(QStringLiteral("bookScanBlankPageButton"));
    auto* turn = dialog.findChild<QPushButton*>(QStringLiteral("bookScanRotatePagesButton"));
    auto* remove = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeletePagesButton"));
    auto* edit = dialog.findChild<QPushButton*>(QStringLiteral("bookScanEditPageButton"));
    auto* review_back = dialog.findChild<QPushButton*>(QStringLiteral("bookScanReviewBackButton"));
    const bool found = strip != nullptr && status != nullptr && del != nullptr && use != nullptr && list != nullptr &&
                       page_output != nullptr && blank != nullptr && turn != nullptr && remove != nullptr &&
                       edit != nullptr && review_back != nullptr;
    CHECK(found);
    if (!found) {
      return;
    }
    const auto& book = dialog.project();
    // The review step: scan 2's left page gets its own output and a blank page after it,
    // scan 1's left page is turned, both pages of scan 3 are deleted there (the scan stays
    // in the book with no page), and scan 4's pages move to the front.
    dialog.finish_scanning();
    CHECK(list->count() == 10);
    list->clearSelection();
    list->setCurrentRow(3);
    page_output->setCurrentIndex(page_output->findData(static_cast<int>(color)));
    list->clearSelection();
    list->setCurrentRow(3);
    blank->click();
    list->clearSelection();
    list->setCurrentRow(1);
    turn->click();
    list->clearSelection();
    list->item(6)->setSelected(true);
    list->item(7)->setSelected(true);
    remove->click();
    CHECK(list->count() == 9);
    dialog.move_review_pages({6, 7}, 1);
    review_back->click();
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning);
    const std::vector<Ref> order{{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 3, left, 0},
                                 {Ref::Kind::Scan, 3, right, 0},       {Ref::Kind::Scan, 0, left, 2},
                                 {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Scan, 1, left, 0, color},
                                 {Ref::Kind::Blank, -1, left, 0},      {Ref::Kind::Scan, 1, right, 0},
                                 {Ref::Kind::BackCover, -1, left, 0}};
    CHECK(book.custom_order.has_value() && *book.custom_order == order);
    if (!book.custom_order.has_value() || *book.custom_order != order) {
      return;
    }
    CHECK(book.scans.size() == 4);
    // The strip numbers the pages in this order: scan 4 holds pages 1 and 2.
    CHECK(strip->count() == 8 && strip->item(1)->text() == QStringLiteral("1") &&
          strip->item(6)->text() == QStringLiteral("6"));

    // The question names pages as the strip shows them, and a scan with none left.
    dialog.set_quiet(false);
    dialog.highlight_scans({0, 2, 3});
    bool asked = false;
    answer_delete_question(QMessageBox::No, [&](QMessageBox& box) {
      asked = true;
      CHECK(box.text().contains(QStringLiteral("Delete 3 scans?")));
      CHECK(box.text().contains(QStringLiteral("Scan 1: pages 3 and 4")));
      CHECK(box.text().contains(QStringLiteral("Scan 3: no page left in the book")));
      CHECK(box.text().contains(QStringLiteral("Scan 4: pages 1 and 2")));
    });
    del->click();
    QApplication::processEvents();
    CHECK(asked && book.scans.size() == 4 && *book.custom_order == order);
    dialog.set_quiet(true);

    // A middle scan with pages in the order: its two entries go, with the output choice
    // one of them had; scans 3 and 4 become scans 2 and 3.
    dialog.select_scan_for_editing(1);
    del->click();
    CHECK(book.scans.size() == 3 && status->text() == QStringLiteral("Scan 2 was deleted."));
    CHECK(book.custom_order.has_value() &&
          *book.custom_order ==
              std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 2, left, 0},
                                {Ref::Kind::Scan, 2, right, 0},       {Ref::Kind::Scan, 0, left, 2},
                                {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                                {Ref::Kind::BackCover, -1, left, 0}}));
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0001.png"), QStringLiteral("scans/spread-0003.png"),
                                           QStringLiteral("scans/spread-0004.png")}));
    CHECK(book_page_ids(book) ==
          std::vector<int>({kCoverPage, left_id(4), right_id(4), left_id(1), right_id(1), kBlankPage, kCoverPage}));
    CHECK(strip->count() == 6);  // the covers and four pages; the blank page is not in the strip

    // The scan with no page left: the order only loses an index.
    dialog.select_scan_for_editing(1);
    del->click();
    CHECK(book.scans.size() == 2 && status->text() == QStringLiteral("Scan 2 was deleted."));
    CHECK(!QFile::exists(QDir(project).filePath(QStringLiteral("scans/spread-0003.png"))));
    CHECK(*book.custom_order ==
          std::vector<Ref>({{Ref::Kind::FrontCover, -1, left, 0}, {Ref::Kind::Scan, 1, left, 0},
                            {Ref::Kind::Scan, 1, right, 0},       {Ref::Kind::Scan, 0, left, 2},
                            {Ref::Kind::Scan, 0, right, 0},       {Ref::Kind::Blank, -1, left, 0},
                            {Ref::Kind::BackCover, -1, left, 0}}));
    CHECK(book_page_ids(book) ==
          std::vector<int>({kCoverPage, left_id(4), right_id(4), left_id(1), right_id(1), kBlankPage, kCoverPage}));

    // A new scan goes to the end of the custom order, as it did before, under a new name.
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(book.scans[2].file == QStringLiteral("scans/spread-0005.png"));
    final_order = *book.custom_order;
    CHECK(final_order.size() == 9 && final_order[7] == Ref({Ref::Kind::Scan, 2, left, 0}) &&
          final_order[8] == Ref({Ref::Kind::Scan, 2, right, 0}));
    final_ids = book_page_ids(book);
    CHECK(final_ids == std::vector<int>({kCoverPage, left_id(4), right_id(4), left_id(1), right_id(1), kBlankPage,
                                         kCoverPage, left_id(5), right_id(5)}));
    dialog.finish_scanning();
    CHECK(list->count() == 9);
    CHECK(dialog.export_pdf(pdf_path, false));
    dialog.reject();
  }
  // The PDF: nine pages of one size, the scanned ones in the order's places.
  const auto check_pdf = [&final_ids](const QString& path) {
    const std::vector<QImage> pages = pdf_page_images(path);
    CHECK(pages.size() == final_ids.size());
    if (pages.size() != final_ids.size()) {
      return;
    }
    for (std::size_t i = 0; i < pages.size(); ++i) {
      if (final_ids[i] == kCoverPage) {
        continue;
      }
      // Scan 1's left page was turned upside down in the review step.
      const QImage page = i == 3 ? patchy::test::ui::turned_half(pages[i]) : pages[i];
      CHECK(page_id(page) == (final_ids[i] == kBlankPage ? 0 : final_ids[i]));
    }
  };
  check_pdf(pdf_path);
  const QStringList boxes = media_boxes(read_bytes(pdf_path));
  CHECK(boxes.size() == 9 && QSet<QString>(boxes.begin(), boxes.end()).size() == 1);
  {
    patchy::ui::MainWindow window;
    show_window(window);
    CHECK(run_script(window, QStringLiteral("var pages = app.buildBookPdf(%1, %2); if (pages !== 9) throw new "
                                            "Error('pages ' + pages); console.log('book-delete-ok');")
                                 .arg(json_string(project), json_string(script_pdf))));
    CHECK(backlog_contains(window, QStringLiteral("book-delete-ok")));
  }
  check_pdf(script_pdf);
  CHECK(media_boxes(read_bytes(script_pdf)) == boxes);

  // Continued: finished, so the review step, with the same order. Edit Scan shows a scan
  // in the scanning step while the book still counts as finished.
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    const auto& book = dialog.project();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPagesList"));
    auto* edit = dialog.findChild<QPushButton*>(QStringLiteral("bookScanEditPageButton"));
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    CHECK(list != nullptr && edit != nullptr && strip != nullptr);
    if (list == nullptr || edit == nullptr || strip == nullptr) {
      return;
    }
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Review && list->count() == 9);
    CHECK(book.custom_order.has_value() && *book.custom_order == final_order && book.finished_scanning);
    list->clearSelection();
    list->setCurrentRow(1);
    edit->click();
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && book.finished_scanning);
    CHECK(dialog.highlighted_scans() == std::vector<int>({1}));
    // Every scan deleted: no custom order and not finished, so the covers alone are left
    // and the next scan's pages come before the back cover.
    dialog.select_all_scans();
    dialog.delete_selected_scans();
    CHECK(book.scans.empty() && !book.custom_order.has_value() && !book.finished_scanning);
    CHECK(strip->count() == 2 && list->count() == 0);
    dialog.reject();
  }
  {
    const auto loaded = patchy::ui::load_book_project(project, nullptr);
    CHECK(loaded.has_value());
    if (loaded) {
      CHECK(loaded->scans.empty() && !loaded->custom_order.has_value() && !loaded->finished_scanning);
      CHECK(loaded->cover.has_value());
    }
    // Continue This Book does not open an empty review step: it goes on from the cover step.
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Cover);
    dialog.reject();
  }
}

// What follows a deletion besides the pages: the one page size (it shrinks when the larger
// page goes), the scan whose boxes the next scan takes with detection off, the binding
// margin row, and the grayscale offer. A book of spreads and single pages, no cover.
void ui_book_scan_delete_page_size_margin_and_detection() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_size_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_size_project")) + QStringLiteral("/book");
  // A glass of 3 x 2.4 inches, so a page 1.9 inches tall lies whole on it.
  constexpr int kTallBed = 720;
  constexpr double kTallH = 1.9;
  QStringList files;
  for (int k = 1; k <= 4; ++k) {
    files << write_spread(inputs, k, kTallBed);
  }
  files << write_single(inputs, QStringLiteral("page-normal.png"), 150, kPageH, kTallBed);
  files << write_single(inputs, QStringLiteral("page-tall.png"), 170, kTallH, kTallBed);
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2.4");
  patchy::ui::BookScanDialog dialog(nullptr);
  if (!start_coverless_book(dialog, project)) {
    CHECK(false);
    return;
  }
  auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
  auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
  auto* instruction = dialog.findChild<QLabel*>(QStringLiteral("bookScanInstructionLabel"));
  auto* del = dialog.findChild<QPushButton*>(QStringLiteral("bookScanDeleteScanButton"));
  auto* finished = dialog.findChild<QPushButton*>(QStringLiteral("bookScanFinishedButton"));
  auto* pages = dialog.findChild<QComboBox*>(QStringLiteral("bookScanPagesCombo"));
  auto* use = dialog.findChild<QComboBox*>(QStringLiteral("bookScanUseCombo"));
  auto* tilt = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanSpreadTiltSpin"));
  auto* margin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("bookScanBindingMarginSpin"));
  auto* detect = dialog.findChild<QCheckBox*>(QStringLiteral("bookScanDetectCheck"));
  auto* hint = dialog.findChild<QLabel*>(QStringLiteral("bookScanGrayscaleHint"));
  const bool found = strip != nullptr && status != nullptr && instruction != nullptr && del != nullptr &&
                     finished != nullptr && pages != nullptr && use != nullptr && tilt != nullptr &&
                     margin != nullptr && detect != nullptr && hint != nullptr;
  CHECK(found);
  if (!found) {
    return;
  }
  const auto& book = dialog.project();
  if (!scan_next(dialog, 1) || !scan_next(dialog, 2)) {
    return;
  }
  CHECK(!hint->isHidden());
  // Detection off, and the second scan's box set by hand: the third scan takes that box.
  detect->setChecked(false);
  CHECK(!book.detect_each_scan);
  dialog.select_scan_for_editing(1);
  tilt->setValue(2.0);
  dialog.back_to_next_pages();
  CHECK(book.scans[1].user_edited);
  if (!scan_next(dialog, 3)) {
    return;
  }
  CHECK(std::abs(book.scans[2].layout.spread.angle_degrees - 2.0) < 1e-9);
  // With the second and third scan deleted, the next scan takes the first scan's boxes:
  // the nearest scan before it that the book still holds.
  dialog.highlight_scans({1, 2});
  del->click();
  CHECK(book.scans.size() == 1 && status->text() == QStringLiteral("2 scans were deleted."));
  if (!scan_next(dialog, 2)) {
    return;
  }
  // Scans 2 and 3 are gone with their files, so the number 2 is free again.
  CHECK(book.scans[1].file == QStringLiteral("scans/spread-0002.png"));
  CHECK(same_layout(book.scans[1].layout, book.scans[0].layout) && !book.scans[1].user_edited);
  CHECK(std::abs(book.scans[1].layout.spread.angle_degrees) < 1e-9);

  // One page per scan from here, detected again: a normal page, then a taller one, which
  // makes every page of the book taller.
  detect->setChecked(true);
  pages->setCurrentIndex(1);
  CHECK(book.mode == patchy::ui::BookScanMode::OnePage);
  if (!scan_next(dialog, 3)) {
    return;
  }
  const patchy::BookPageSize normal = patchy::ui::resolved_page_size(book);
  CHECK(std::abs(normal.width - kPageW) < 0.06 && std::abs(normal.height - kPageH) < 0.06);
  if (!scan_next(dialog, 4)) {
    return;
  }
  CHECK(std::abs(patchy::ui::resolved_page_size(book).height - kTallH) < 0.06);
  CHECK(status->text().contains(QStringLiteral("The book's pages are now")));
  CHECK(!margin->isHidden() && strip->count() == 6 && finished->text().contains(QStringLiteral("6")));
  CHECK(book_page_ids(book) == std::vector<int>({left_id(1), right_id(1), left_id(4), right_id(4), 150, 170}));

  // The tall page deleted (Delete Last): the page size is the normal one again, and the
  // status line says so.
  CHECK(del->text() == QStringLiteral("Delete Last"));
  del->click();
  const patchy::BookPageSize shrunk = patchy::ui::resolved_page_size(book);
  CHECK(book.scans.size() == 3 && std::abs(shrunk.height - normal.height) < 1e-9 &&
        std::abs(shrunk.width - normal.width) < 1e-9);
  CHECK(status->text().startsWith(QStringLiteral("Scan 4 was deleted. The book's pages are now ")));
  CHECK(strip->count() == 5 && finished->text().contains(QStringLiteral("5")));
  CHECK(instruction->text().contains(QStringLiteral("One page per scan: lay page 6")));
  // The page whose scan is shown is the single one: no Use row.
  CHECK(dialog.selected_scan() == 2 && use->isHidden());
  CHECK(book_page_ids(book) == std::vector<int>({left_id(1), right_id(1), left_id(4), right_id(4), 150}));

  // Both spreads deleted: no scan holds two pages and the next ones hold one, so the
  // binding margin has nothing to act on. The first scan took the grayscale offer along.
  dialog.highlight_scans({0, 1});
  CHECK(!margin->isHidden());
  del->click();
  CHECK(book.scans.size() == 1 && book.scans[0].page_mode == patchy::ui::BookScanMode::OnePage);
  CHECK(margin->isHidden() && hint->isHidden() && pages->currentIndex() == 1);
  CHECK(strip->count() == 1 && strip->item(0)->text() == QStringLiteral("1"));
  CHECK(instruction->text().contains(QStringLiteral("One page per scan: lay page 2")));
  CHECK(book_page_ids(book) == std::vector<int>({150}));
  CHECK(!book.custom_order.has_value());
  dialog.reject();
}

// The book is saved without the scans before any file goes. A save that fails deletes
// nothing and changes nothing. A scan file that cannot be deleted stays in the folder
// without harm to the book, and a file something else in the book still names is kept.
void ui_book_scan_delete_failed_save_and_kept_files() {
  const patchy::test::ui::SettingsGroupRestorer book_settings(QStringLiteral("bookScan"));
  const QString inputs = fresh_folder(QStringLiteral("ui_book_scan_delete_save_inputs"));
  const QString project = fresh_folder(QStringLiteral("ui_book_scan_delete_save_project")) + QStringLiteral("/book");
  QStringList files{write_cover(inputs)};
  for (int k = 1; k <= 5; ++k) {
    files << write_spread(inputs, k);
  }
  const EnvGuard scanner("PATCHY_FAKE_BOOK_SCANNER", files.join(QDir::listSeparator()).toUtf8());
  const EnvGuard bed("PATCHY_FAKE_BOOK_SCANNER_BED", "3x2");
  const QDir folder(project);
  const QString json_path = folder.filePath(QStringLiteral("book.json"));
  {
    patchy::ui::BookScanDialog dialog(nullptr);
    if (!start_book_with_cover(dialog, project)) {
      CHECK(false);
      return;
    }
    for (std::size_t i = 1; i <= 3; ++i) {
      if (!scan_next(dialog, i)) {
        return;
      }
    }
    auto* strip = dialog.findChild<QListWidget*>(QStringLiteral("bookScanPageStrip"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("bookScanStatusLabel"));
    CHECK(strip != nullptr && status != nullptr);
    if (strip == nullptr || status == nullptr) {
      return;
    }
    const auto& book = dialog.project();
    CHECK(dialog.last_error().isEmpty());

    // book.json cannot be written: a folder that holds a file stands in its place.
    const QByteArray json = read_bytes(json_path);
    CHECK(!json.isEmpty() && QFile::remove(json_path) && QDir().mkpath(json_path));
    CHECK(write_bytes(QDir(json_path).filePath(QStringLiteral("inside.txt")), "kept"));
    const patchy::ui::BookProject before = book;
    const QMap<QString, QByteArray> files_before = folder_files(project);
    dialog.highlight_scans({0, 1});
    dialog.delete_selected_scans();
    CHECK(!dialog.last_error().isEmpty());
    CHECK(status->text().startsWith(QStringLiteral("Nothing was deleted, because the book could not be saved:")));
    CHECK(same_scans(book, before) && book.custom_order == before.custom_order);
    CHECK(book.finished_scanning == before.finished_scanning);
    CHECK(folder_files(project) == files_before);
    CHECK(dialog.highlighted_scans() == std::vector<int>({0, 1}) && strip->count() == 8);
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(1), right_id(1), left_id(2), right_id(2),
                                                   left_id(3), right_id(3), kCoverPage}));
    // The same with every scan highlighted: the book keeps all of them.
    dialog.select_all_scans();
    dialog.delete_selected_scans();
    CHECK(same_scans(book, before) && folder_files(project) == files_before);
    // book.json is a file again.
    CHECK(QFile::remove(QDir(json_path).filePath(QStringLiteral("inside.txt"))) &&
          folder.rmdir(QStringLiteral("book.json")) && write_bytes(json_path, json));

    // The second scan's file cannot be deleted (a folder that holds a file stands in its
    // place): the scan leaves the book all the same, and the status line says what stayed.
    const QString stuck = folder.filePath(QStringLiteral("scans/spread-0002.png"));
    CHECK(QFile::remove(stuck) && QDir().mkpath(stuck));
    CHECK(write_bytes(QDir(stuck).filePath(QStringLiteral("inside.txt")), "kept"));
    dialog.highlight_scans({1});
    dialog.delete_selected_scans();
    CHECK(scan_files(book) == QStringList({QStringLiteral("scans/spread-0001.png"), QStringLiteral("scans/spread-0003.png")}));
    CHECK(status->text().startsWith(QStringLiteral("Scan 2 was deleted.")) &&
          status->text().contains(QStringLiteral("1 scan file(s) could not be deleted")));
    CHECK(QFileInfo(stuck).isDir() && QFile::exists(QDir(stuck).filePath(QStringLiteral("inside.txt"))));
    CHECK(!QFile::exists(folder.filePath(QStringLiteral("thumbs/spread-0002.png"))) &&
          !QFile::exists(folder.filePath(QStringLiteral("thumbs/spread-0002-view.jpg"))));
    CHECK(!read_bytes(json_path).contains("spread-0002"));
    CHECK(book_page_ids(book) ==
          std::vector<int>({kCoverPage, left_id(1), right_id(1), left_id(3), right_id(3), kCoverPage}));
    // The next scan gets a number no scan of the book has.
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(book.scans[2].file == QStringLiteral("scans/spread-0004.png"));
    // The newest scan's file cannot be deleted either. Its number would be the next scan's:
    // the next scan takes the number after it and is saved, with the stuck file left alone.
    const QString stuck_last = folder.filePath(QStringLiteral("scans/spread-0004.png"));
    CHECK(QFile::remove(stuck_last) && QDir().mkpath(stuck_last));
    CHECK(write_bytes(QDir(stuck_last).filePath(QStringLiteral("inside.txt")), "kept"));
    CHECK(dialog.highlighted_scans().empty());
    dialog.delete_selected_scans();
    CHECK(book.scans.size() == 2 && status->text().startsWith(QStringLiteral("Scan 3 was deleted.")) &&
          status->text().contains(QStringLiteral("1 scan file(s) could not be deleted")));
    const QString error_before = dialog.last_error();
    if (!scan_next(dialog, 3)) {
      return;
    }
    CHECK(dialog.last_error() == error_before);
    CHECK(book.scans[2].file == QStringLiteral("scans/spread-0005.png"));
    CHECK(QFileInfo(stuck_last).isDir() && QFile::exists(QDir(stuck_last).filePath(QStringLiteral("inside.txt"))));
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(1), right_id(1), left_id(3), right_id(3),
                                                   left_id(5), right_id(5), kCoverPage}));
    dialog.reject();
  }
  // A manifest in which two scans name one file (written by hand): deleting one of them
  // keeps the file, and its copies, for the other.
  {
    QJsonObject root = QJsonDocument::fromJson(read_bytes(json_path)).object();
    QJsonArray scans = root.value(QStringLiteral("scans")).toArray();
    CHECK(scans.size() == 3);
    scans.append(scans.at(0));
    root[QStringLiteral("scans")] = scans;
    CHECK(write_bytes(json_path, QJsonDocument(root).toJson(QJsonDocument::Indented)));
    patchy::ui::BookScanDialog dialog(nullptr);
    dialog.set_quiet(true);
    dialog.show();
    dialog.set_project_folder(project);
    dialog.continue_book();
    QApplication::processEvents();
    const auto& book = dialog.project();
    CHECK(dialog.step() == patchy::ui::BookScanDialog::Step::Scanning && book.scans.size() == 4);
    if (book.scans.size() != 4) {
      return;
    }
    const QByteArray first = read_bytes(folder.filePath(QStringLiteral("scans/spread-0001.png")));
    dialog.highlight_scans({3});
    dialog.delete_selected_scans();
    CHECK(book.scans.size() == 3 && book.scans[0].file == QStringLiteral("scans/spread-0001.png"));
    CHECK(!first.isEmpty() && read_bytes(folder.filePath(QStringLiteral("scans/spread-0001.png"))) == first);
    CHECK(QFile::exists(folder.filePath(QStringLiteral("thumbs/spread-0001.png"))) &&
          QFile::exists(folder.filePath(QStringLiteral("thumbs/spread-0001-view.jpg"))));
    CHECK(book_page_ids(book) == std::vector<int>({kCoverPage, left_id(1), right_id(1), left_id(3), right_id(3),
                                                   left_id(5), right_id(5), kCoverPage}));
    dialog.reject();
  }
}

}  // namespace

std::vector<patchy::test::TestCase> book_scan_delete_ui_tests() {
  return {
      {"ui_book_scan_delete_order_and_name_helpers", ui_book_scan_delete_order_and_name_helpers},
      {"ui_book_scan_delete_never_reuses_a_scan_file_name", ui_book_scan_delete_never_reuses_a_scan_file_name},
      {"ui_book_scan_delete_button_question_and_keys", ui_book_scan_delete_button_question_and_keys},
      {"ui_book_scan_delete_button_row_fits_in_every_language", ui_book_scan_delete_button_row_fits_in_every_language},
      {"ui_book_scan_delete_follows_a_custom_order", ui_book_scan_delete_follows_a_custom_order},
      {"ui_book_scan_delete_page_size_margin_and_detection", ui_book_scan_delete_page_size_margin_and_detection},
      {"ui_book_scan_delete_failed_save_and_kept_files", ui_book_scan_delete_failed_save_and_kept_files},
  };
}
