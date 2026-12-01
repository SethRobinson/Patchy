#include "ui/book_scan_project.hpp"

#include "core/photo_divide.hpp"
#include "support/atomic_file_write.hpp"
#include "ui/qt_paths.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <stdexcept>

namespace patchy::ui {

namespace {

constexpr const char* kFormatId = "patchy-book-scan";
constexpr int kFormatVersion = 1;
constexpr double kLetterWidth = 8.5;
constexpr double kLetterHeight = 11.0;

// --- enum tokens (permanent) -------------------------------------------------

QString direction_token(BookReadingDirection value) {
  return value == BookReadingDirection::RightToLeft ? QStringLiteral("rtl") : QStringLiteral("ltr");
}
BookReadingDirection direction_from(const QString& token) {
  return token == QLatin1String("rtl") ? BookReadingDirection::RightToLeft : BookReadingDirection::LeftToRight;
}
QString mode_token(BookScanMode value) {
  return value == BookScanMode::OnePage ? QStringLiteral("one-page") : QStringLiteral("two-pages");
}
BookScanMode mode_from(const QString& token) {
  return token == QLatin1String("one-page") ? BookScanMode::OnePage : BookScanMode::TwoPages;
}
QString use_token(BookPageUse value) {
  switch (value) {
    case BookPageUse::LeftOnly:
      return QStringLiteral("left");
    case BookPageUse::RightOnly:
      return QStringLiteral("right");
    case BookPageUse::Both:
      break;
  }
  return QStringLiteral("both");
}
BookPageUse use_from(const QString& token) {
  if (token == QLatin1String("left")) {
    return BookPageUse::LeftOnly;
  }
  if (token == QLatin1String("right")) {
    return BookPageUse::RightOnly;
  }
  return BookPageUse::Both;
}
QString policy_token(BookPageSizePolicy value) {
  switch (value) {
    case BookPageSizePolicy::Largest:
      return QStringLiteral("largest");
    case BookPageSizePolicy::Cover:
      return QStringLiteral("cover");
    case BookPageSizePolicy::Custom:
      return QStringLiteral("custom");
    case BookPageSizePolicy::Median:
      break;
  }
  return QStringLiteral("median");
}
BookPageSizePolicy policy_from(const QString& token) {
  if (token == QLatin1String("largest")) {
    return BookPageSizePolicy::Largest;
  }
  if (token == QLatin1String("cover")) {
    return BookPageSizePolicy::Cover;
  }
  if (token == QLatin1String("custom")) {
    return BookPageSizePolicy::Custom;
  }
  return BookPageSizePolicy::Median;
}
QString output_token(BookOutputMode value) {
  switch (value) {
    case BookOutputMode::Grayscale:
      return QStringLiteral("gray");
    case BookOutputMode::BlackAndWhite:
      return QStringLiteral("bw");
    case BookOutputMode::Color:
      break;
  }
  return QStringLiteral("color");
}
BookOutputMode output_from(const QString& token) {
  if (token == QLatin1String("gray")) {
    return BookOutputMode::Grayscale;
  }
  if (token == QLatin1String("bw")) {
    return BookOutputMode::BlackAndWhite;
  }
  return BookOutputMode::Color;
}
QString kind_token(BookPageRef::Kind value) {
  switch (value) {
    case BookPageRef::Kind::Blank:
      return QStringLiteral("blank");
    case BookPageRef::Kind::FrontCover:
      return QStringLiteral("front-cover");
    case BookPageRef::Kind::BackCover:
      return QStringLiteral("back-cover");
    case BookPageRef::Kind::Scan:
      break;
  }
  return QStringLiteral("scan");
}
BookPageRef::Kind kind_from(const QString& token) {
  if (token == QLatin1String("blank")) {
    return BookPageRef::Kind::Blank;
  }
  if (token == QLatin1String("front-cover")) {
    return BookPageRef::Kind::FrontCover;
  }
  if (token == QLatin1String("back-cover")) {
    return BookPageRef::Kind::BackCover;
  }
  return BookPageRef::Kind::Scan;
}

QJsonObject box_json(const OrientedBox& box) {
  QJsonObject object;
  object[QStringLiteral("cx")] = box.center_x;
  object[QStringLiteral("cy")] = box.center_y;
  object[QStringLiteral("w")] = box.width;
  object[QStringLiteral("h")] = box.height;
  object[QStringLiteral("angle")] = box.angle_degrees;
  return object;
}
OrientedBox box_from(const QJsonObject& object) {
  return {object.value(QStringLiteral("cx")).toDouble(), object.value(QStringLiteral("cy")).toDouble(),
          object.value(QStringLiteral("w")).toDouble(), object.value(QStringLiteral("h")).toDouble(),
          object.value(QStringLiteral("angle")).toDouble()};
}

int normalized_turns(int turns) {
  return ((turns % 4) + 4) % 4;
}

// A relative scan path from book.json stays inside the project folder.
bool safe_relative_file(const QString& file) {
  if (file.isEmpty() || QDir::isAbsolutePath(file) || file.contains(QLatin1Char(':'))) {
    return false;
  }
  const QString clean = QDir::cleanPath(file);
  return !clean.startsWith(QLatin1String("..")) && !clean.startsWith(QLatin1Char('/'));
}

}  // namespace

QByteArray book_project_json(const BookProject& project) {
  QJsonObject root;
  root[QStringLiteral("format")] = QString::fromLatin1(kFormatId);
  root[QStringLiteral("version")] = kFormatVersion;
  root[QStringLiteral("title")] = project.title;
  root[QStringLiteral("author")] = project.author;
  root[QStringLiteral("device")] = project.device_id;
  QJsonObject capture;
  capture[QStringLiteral("dpi")] = project.capture_dpi;
  capture[QStringLiteral("mode")] =
      project.capture_mode == ScanColorMode::Grayscale ? QStringLiteral("gray") : QStringLiteral("color");
  capture[QStringLiteral("bookArea")] = project.scan_book_area;
  if (project.book_area_inches) {
    const QRectF& area = *project.book_area_inches;
    capture[QStringLiteral("areaInches")] = QJsonArray{area.x(), area.y(), area.width(), area.height()};
  }
  root[QStringLiteral("capture")] = capture;
  root[QStringLiteral("upTurns")] = normalized_turns(project.up_turns);
  root[QStringLiteral("direction")] = direction_token(project.direction);
  root[QStringLiteral("mode")] = mode_token(project.mode);
  root[QStringLiteral("includeCovers")] = project.include_covers;
  root[QStringLiteral("finished")] = project.finished_scanning;
  // Both written only when they differ from what a book without them means, so a book
  // that never used them keeps the bytes it always had.
  if (project.binding_margin > 0.0) {
    root[QStringLiteral("bindingMargin")] = project.binding_margin;
  }
  if (project.cover_binding_margin > 0.0) {
    root[QStringLiteral("coverBindingMargin")] = project.cover_binding_margin;
  }
  if (!project.detect_each_scan) {
    root[QStringLiteral("detectEachScan")] = false;
  }
  if (project.cover) {
    QJsonObject cover;
    cover[QStringLiteral("file")] = project.cover->file;
    cover[QStringLiteral("dpi")] = project.cover->dpi;
    cover[QStringLiteral("outline")] = box_json(project.cover->layout.outline);
    cover[QStringLiteral("spineLeft")] = project.cover->layout.spine_left;
    cover[QStringLiteral("spineRight")] = project.cover->layout.spine_right;
    cover[QStringLiteral("edited")] = project.cover->user_edited;
    root[QStringLiteral("cover")] = cover;
  }
  root[QStringLiteral("coverStyle")] =
      project.cover_style == BookCoverStyle::Separate ? QStringLiteral("separate") : QStringLiteral("spread");
  if (project.back_cover) {
    QJsonObject back;
    back[QStringLiteral("file")] = project.back_cover->file;
    back[QStringLiteral("dpi")] = project.back_cover->dpi;
    back[QStringLiteral("outline")] = box_json(project.back_cover->layout.outline);
    back[QStringLiteral("edited")] = project.back_cover->user_edited;
    root[QStringLiteral("backCover")] = back;
  }
  QJsonArray scans;
  for (const auto& scan : project.scans) {
    QJsonObject entry;
    entry[QStringLiteral("file")] = scan.file;
    entry[QStringLiteral("dpi")] = scan.dpi;
    entry[QStringLiteral("mode")] =
        scan.capture_mode == ScanColorMode::Grayscale ? QStringLiteral("gray") : QStringLiteral("color");
    // Written only for a scan that differs from the book's "mode" (the next scans'), so a
    // book whose scans all hold the same number of pages keeps the bytes it always had.
    if (scan.page_mode != project.mode) {
      entry[QStringLiteral("pagesPerScan")] = mode_token(scan.page_mode);
    }
    entry[QStringLiteral("turns")] = normalized_turns(scan.extra_turns);
    // The scan area asked for; a scan that does not know it writes nothing, as before.
    if (scan.area == BookScanArea::Glass) {
      entry[QStringLiteral("area")] = QStringLiteral("glass");
    } else if (scan.area == BookScanArea::Book) {
      entry[QStringLiteral("area")] = QStringLiteral("book");
      const QRectF& area = scan.area_inches;
      entry[QStringLiteral("areaInches")] = QJsonArray{area.x(), area.y(), area.width(), area.height()};
    }
    entry[QStringLiteral("spread")] = box_json(scan.layout.spread);
    entry[QStringLiteral("gutter")] = scan.layout.gutter;
    entry[QStringLiteral("edited")] = scan.user_edited;
    entry[QStringLiteral("use")] = use_token(scan.use);
    scans.append(entry);
  }
  root[QStringLiteral("scans")] = scans;
  if (project.custom_order) {
    QJsonArray pages;
    for (const auto& page : *project.custom_order) {
      QJsonObject entry;
      entry[QStringLiteral("kind")] = kind_token(page.kind);
      if (page.kind == BookPageRef::Kind::Scan) {
        entry[QStringLiteral("scan")] = page.scan;
        entry[QStringLiteral("side")] = page.side == BookPageSide::Right ? QStringLiteral("right") : QStringLiteral("left");
      }
      entry[QStringLiteral("turns")] = normalized_turns(page.turns);
      if (page.output) {
        entry[QStringLiteral("output")] = output_token(*page.output);
      }
      pages.append(entry);
    }
    root[QStringLiteral("pages")] = pages;
  }
  QJsonObject output;
  output[QStringLiteral("sizePolicy")] = policy_token(project.size_policy);
  output[QStringLiteral("customSize")] = QJsonArray{project.custom_size.width, project.custom_size.height};
  output[QStringLiteral("mode")] = output_token(project.output.mode);
  output[QStringLiteral("blackPoint")] = project.output.black_point;
  output[QStringLiteral("whitePoint")] = project.output.white_point;
  output[QStringLiteral("threshold")] = project.output.threshold;
  output[QStringLiteral("dpi")] = project.output_dpi;
  output[QStringLiteral("quality")] = project.quality_id;
  if (project.output_searchable) {
    // Written only when on, so a project that never asked keeps the bytes it always had.
    output[QStringLiteral("searchable")] = true;
  }
  root[QStringLiteral("output")] = output;
  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

std::optional<BookProject> book_project_from_json(const QByteArray& bytes, QString* error) {
  QJsonParseError parse{};
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse);
  const QJsonObject root = document.object();
  if (parse.error != QJsonParseError::NoError || !document.isObject() ||
      root.value(QStringLiteral("format")).toString() != QLatin1String(kFormatId)) {
    if (error != nullptr) {
      *error = QCoreApplication::translate("BookScanProject", "This folder does not hold a Patchy book scan.");
    }
    return std::nullopt;
  }
  if (root.value(QStringLiteral("version")).toInt() > kFormatVersion) {
    if (error != nullptr) {
      *error = QCoreApplication::translate("BookScanProject", "This book scan was saved by a newer version of Patchy.");
    }
    return std::nullopt;
  }
  BookProject project;
  project.title = root.value(QStringLiteral("title")).toString();
  project.author = root.value(QStringLiteral("author")).toString();
  project.device_id = root.value(QStringLiteral("device")).toString();
  const QJsonObject capture = root.value(QStringLiteral("capture")).toObject();
  project.capture_dpi = std::clamp(capture.value(QStringLiteral("dpi")).toInt(300), 50, 2400);
  project.capture_mode = capture.value(QStringLiteral("mode")).toString() == QLatin1String("gray")
                             ? ScanColorMode::Grayscale
                             : ScanColorMode::Color;
  project.scan_book_area = capture.value(QStringLiteral("bookArea")).toBool(true);
  const QJsonArray area = capture.value(QStringLiteral("areaInches")).toArray();
  if (area.size() == 4) {
    project.book_area_inches = QRectF(area[0].toDouble(), area[1].toDouble(), area[2].toDouble(), area[3].toDouble());
  }
  project.up_turns = normalized_turns(root.value(QStringLiteral("upTurns")).toInt());
  project.direction = direction_from(root.value(QStringLiteral("direction")).toString());
  project.mode = mode_from(root.value(QStringLiteral("mode")).toString());
  project.include_covers = root.value(QStringLiteral("includeCovers")).toBool(true);
  project.finished_scanning = root.value(QStringLiteral("finished")).toBool(false);
  // Missing in books saved before these existed: no margin, every scan detected.
  const double margin = root.value(QStringLiteral("bindingMargin")).toDouble(0.0);
  project.binding_margin = std::isfinite(margin) ? std::clamp(margin, 0.0, kBookBindingMarginMax) : 0.0;
  const double cover_margin = root.value(QStringLiteral("coverBindingMargin")).toDouble(0.0);
  project.cover_binding_margin =
      std::isfinite(cover_margin) ? std::clamp(cover_margin, 0.0, kBookBindingMarginMax) : 0.0;
  project.detect_each_scan = root.value(QStringLiteral("detectEachScan")).toBool(true);
  if (root.contains(QStringLiteral("cover"))) {
    const QJsonObject cover = root.value(QStringLiteral("cover")).toObject();
    BookCover entry;
    entry.file = cover.value(QStringLiteral("file")).toString();
    entry.dpi = cover.value(QStringLiteral("dpi")).toDouble(300.0);
    entry.layout.outline = box_from(cover.value(QStringLiteral("outline")).toObject());
    entry.layout.spine_left = cover.value(QStringLiteral("spineLeft")).toDouble(0.49);
    entry.layout.spine_right = cover.value(QStringLiteral("spineRight")).toDouble(0.51);
    entry.user_edited = cover.value(QStringLiteral("edited")).toBool();
    if (safe_relative_file(entry.file) && entry.dpi > 0.0) {
      project.cover = entry;
    }
  }
  // Missing in books saved before covers could be scanned one at a time: one scan.
  project.cover_style = root.value(QStringLiteral("coverStyle")).toString() == QLatin1String("separate")
                            ? BookCoverStyle::Separate
                            : BookCoverStyle::Spread;
  if (project.cover_style == BookCoverStyle::Separate && root.contains(QStringLiteral("backCover"))) {
    const QJsonObject back = root.value(QStringLiteral("backCover")).toObject();
    BookCover entry;
    entry.file = back.value(QStringLiteral("file")).toString();
    entry.dpi = back.value(QStringLiteral("dpi")).toDouble(300.0);
    entry.layout.outline = box_from(back.value(QStringLiteral("outline")).toObject());
    entry.user_edited = back.value(QStringLiteral("edited")).toBool();
    if (safe_relative_file(entry.file) && entry.dpi > 0.0) {
      project.back_cover = entry;
    }
  }
  for (const auto& value : root.value(QStringLiteral("scans")).toArray()) {
    const QJsonObject object = value.toObject();
    BookScanEntry scan;
    scan.file = object.value(QStringLiteral("file")).toString();
    scan.dpi = object.value(QStringLiteral("dpi")).toDouble(300.0);
    // Books saved before scans kept their own mode were captured in the book's.
    const QString scan_mode = object.value(QStringLiteral("mode")).toString();
    scan.capture_mode = scan_mode.isEmpty()                    ? project.capture_mode
                        : scan_mode == QLatin1String("gray") ? ScanColorMode::Grayscale
                                                             : ScanColorMode::Color;
    // Missing (every book saved before a book could mix both, and every scan that agrees
    // with the book): the book's "mode". Kept in the scan from here on, so a later change
    // of the next scans' setting does not reach it.
    scan.page_mode = object.contains(QStringLiteral("pagesPerScan"))
                         ? mode_from(object.value(QStringLiteral("pagesPerScan")).toString())
                         : project.mode;
    scan.extra_turns = normalized_turns(object.value(QStringLiteral("turns")).toInt());
    // Missing in books saved before scans kept their area, and for scans made through the
    // system scan dialog: not known.
    const QString scan_area = object.value(QStringLiteral("area")).toString();
    const QJsonArray scan_rect = object.value(QStringLiteral("areaInches")).toArray();
    if (scan_area == QLatin1String("glass")) {
      scan.area = BookScanArea::Glass;
    } else if (scan_area == QLatin1String("book") && scan_rect.size() == 4) {
      scan.area = BookScanArea::Book;
      scan.area_inches =
          QRectF(scan_rect[0].toDouble(), scan_rect[1].toDouble(), scan_rect[2].toDouble(), scan_rect[3].toDouble());
    }
    scan.layout.spread = box_from(object.value(QStringLiteral("spread")).toObject());
    scan.layout.gutter = std::clamp(object.value(QStringLiteral("gutter")).toDouble(0.5), 0.0, 1.0);
    scan.user_edited = object.value(QStringLiteral("edited")).toBool();
    scan.use = use_from(object.value(QStringLiteral("use")).toString());
    if (!safe_relative_file(scan.file) || scan.dpi <= 0.0) {
      if (error != nullptr) {
        *error = QCoreApplication::translate("BookScanProject", "The book scan's manifest names a scan outside its folder.");
      }
      return std::nullopt;
    }
    project.scans.push_back(scan);
  }
  if (root.contains(QStringLiteral("pages"))) {
    std::vector<BookPageRef> pages;
    for (const auto& value : root.value(QStringLiteral("pages")).toArray()) {
      const QJsonObject object = value.toObject();
      BookPageRef page;
      page.kind = kind_from(object.value(QStringLiteral("kind")).toString());
      page.scan = object.value(QStringLiteral("scan")).toInt(-1);
      page.side = object.value(QStringLiteral("side")).toString() == QLatin1String("right") ? BookPageSide::Right
                                                                                          : BookPageSide::Left;
      page.turns = normalized_turns(object.value(QStringLiteral("turns")).toInt());
      if (object.contains(QStringLiteral("output"))) {
        page.output = output_from(object.value(QStringLiteral("output")).toString());
      }
      if (page.kind == BookPageRef::Kind::Scan &&
          (page.scan < 0 || page.scan >= static_cast<int>(project.scans.size()))) {
        continue;
      }
      pages.push_back(page);
    }
    project.custom_order = std::move(pages);
  }
  const QJsonObject output = root.value(QStringLiteral("output")).toObject();
  project.size_policy = policy_from(output.value(QStringLiteral("sizePolicy")).toString());
  const QJsonArray custom = output.value(QStringLiteral("customSize")).toArray();
  if (custom.size() == 2) {
    project.custom_size = {custom[0].toDouble(), custom[1].toDouble()};
  }
  project.output.mode = output_from(output.value(QStringLiteral("mode")).toString());
  project.output.black_point = std::clamp(output.value(QStringLiteral("blackPoint")).toInt(0), 0, 254);
  project.output.white_point =
      std::clamp(output.value(QStringLiteral("whitePoint")).toInt(255), project.output.black_point + 1, 255);
  project.output.threshold = std::clamp(output.value(QStringLiteral("threshold")).toInt(160), 1, 255);
  project.output_dpi = std::clamp(output.value(QStringLiteral("dpi")).toInt(0), 0, 2400);
  project.quality_id = output.value(QStringLiteral("quality")).toString(QStringLiteral("high"));
  project.output_searchable = output.value(QStringLiteral("searchable")).toBool(false);
  return project;
}

void save_book_project(const BookProject& project) {
  const QByteArray bytes = book_project_json(project);
  const QString path = QDir(project.folder).filePath(QString::fromLatin1(kBookProjectFileName));
  try {
    write_file_bytes_atomically(to_filesystem_path(path),
                                std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                                              static_cast<std::size_t>(bytes.size())),
                                "cannot create the manifest", "cannot write the manifest");
  } catch (const std::exception&) {
    throw std::runtime_error(
        QCoreApplication::translate("BookScanProject", "The book scan's manifest could not be written to %1.").arg(QDir::toNativeSeparators(path)).toStdString());
  }
}

std::optional<BookProject> load_book_project(const QString& folder, QString* error) {
  QFile file(QDir(folder).filePath(QString::fromLatin1(kBookProjectFileName)));
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = QCoreApplication::translate("BookScanProject", "This folder does not hold a Patchy book scan.");
    }
    return std::nullopt;
  }
  auto project = book_project_from_json(file.readAll(), error);
  if (project) {
    project->folder = QDir(folder).absolutePath();
  }
  return project;
}

int pages_per_scan(const BookScanEntry& scan) {
  if (scan.page_mode == BookScanMode::OnePage) {
    return 1;
  }
  return scan.use == BookPageUse::Both ? 2 : 1;
}

bool book_has_two_page_scans(const BookProject& project) {
  return std::any_of(project.scans.begin(), project.scans.end(),
                     [](const BookScanEntry& scan) { return scan.page_mode == BookScanMode::TwoPages; });
}

void replace_scan_pages_in_order(std::vector<BookPageRef>& order, int scan, BookScanMode mode,
                                 BookReadingDirection direction) {
  const auto of_scan = [scan](const BookPageRef& page) {
    return page.kind == BookPageRef::Kind::Scan && page.scan == scan;
  };
  const auto first = std::find_if(order.begin(), order.end(), of_scan);
  if (first == order.end()) {
    return;  // every page of this scan was deleted: it stays out
  }
  BookPageRef kept = *first;
  const auto at = first - order.begin();
  order.erase(std::remove_if(first, order.end(), of_scan), order.end());
  if (mode == BookScanMode::OnePage) {
    kept.side = BookPageSide::Left;
    order.insert(order.begin() + at, kept);
    return;
  }
  const bool rtl = direction == BookReadingDirection::RightToLeft;
  BookPageRef second = kept;
  kept.side = rtl ? BookPageSide::Right : BookPageSide::Left;
  second.side = rtl ? BookPageSide::Left : BookPageSide::Right;
  order.insert(order.begin() + at, {kept, second});
}

namespace {

// `removed` as a sorted list of distinct indices below `count`.
std::vector<int> valid_scan_indices(const std::vector<int>& removed, int count) {
  std::vector<int> indices;
  for (const int index : removed) {
    if (index >= 0 && index < count) {
      indices.push_back(index);
    }
  }
  std::sort(indices.begin(), indices.end());
  indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
  return indices;
}

}  // namespace

void remove_scans_from_order(std::vector<BookPageRef>& order, const std::vector<int>& removed) {
  std::vector<int> gone = removed;
  std::sort(gone.begin(), gone.end());
  gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
  if (gone.empty()) {
    return;
  }
  std::erase_if(order, [&gone](const BookPageRef& page) {
    return page.kind == BookPageRef::Kind::Scan && std::binary_search(gone.begin(), gone.end(), page.scan);
  });
  for (auto& page : order) {
    if (page.kind == BookPageRef::Kind::Scan) {
      // As many places down as scans before it are gone.
      page.scan -= static_cast<int>(std::lower_bound(gone.begin(), gone.end(), page.scan) - gone.begin());
    }
  }
}

std::vector<BookScanEntry> remove_book_scans(BookProject& project, const std::vector<int>& removed) {
  const std::vector<int> gone = valid_scan_indices(removed, static_cast<int>(project.scans.size()));
  std::vector<BookScanEntry> taken;
  if (gone.empty()) {
    return taken;
  }
  std::vector<BookScanEntry> kept;
  kept.reserve(project.scans.size() - gone.size());
  for (int index = 0; index < static_cast<int>(project.scans.size()); ++index) {
    auto& scan = project.scans[static_cast<std::size_t>(index)];
    (std::binary_search(gone.begin(), gone.end(), index) ? taken : kept).push_back(std::move(scan));
  }
  project.scans = std::move(kept);
  if (project.custom_order) {
    remove_scans_from_order(*project.custom_order, gone);
  }
  if (project.scans.empty()) {
    // No page scan left: the next scan starts the pages as in a new book. A custom order
    // kept here would take that scan's pages at its end, after a back cover, and a book
    // marked finished would open on a review step with nothing to review.
    project.custom_order.reset();
    project.finished_scanning = false;
  }
  return taken;
}

QString next_scan_base_name(const BookProject& project, BookScanMode mode, int above) {
  // A scan file's number: the digits after "page-" or "spread-" ("spread-0004-new", the
  // name a rescan leaves when its file could not be moved, counts as 4).
  const auto file_number = [](const QString& file) {
    const QString base = QFileInfo(file).completeBaseName();
    qsizetype at = -1;
    for (const QLatin1String prefix : {QLatin1String("page-"), QLatin1String("spread-")}) {
      if (base.startsWith(prefix, Qt::CaseInsensitive)) {
        at = prefix.size();
      }
    }
    if (at < 0) {
      return 0;
    }
    qsizetype end = at;
    while (end < base.size() && base[end].isDigit()) {
      ++end;
    }
    bool ok = false;
    const int number = base.mid(at, end - at).toInt(&ok);
    return ok && number > 0 && number < 100000000 ? number : 0;
  };
  int number = std::max(static_cast<int>(project.scans.size()), above);
  for (const auto& scan : project.scans) {
    number = std::max(number, file_number(scan.file));
  }
  const auto name = [mode](int value) {
    return (mode == BookScanMode::OnePage ? QStringLiteral("page-%1") : QStringLiteral("spread-%1"))
        .arg(value, 4, 10, QLatin1Char('0'));
  };
  // And never a name anything in the book holds, whatever it is called.
  const auto held = [&project](const QString& base) {
    const auto same = [&base](const QString& file) {
      return QFileInfo(file).completeBaseName().compare(base, Qt::CaseInsensitive) == 0;
    };
    return (project.cover && same(project.cover->file)) || (project.back_cover && same(project.back_cover->file)) ||
           std::any_of(project.scans.begin(), project.scans.end(),
                       [&same](const BookScanEntry& scan) { return same(scan.file); });
  };
  ++number;
  while (held(name(number))) {
    ++number;
  }
  return name(number);
}

std::vector<BookPageRef> generated_page_order(const BookProject& project) {
  std::vector<BookPageRef> pages;
  const bool front_cover = project.include_covers && book_cover_part(project, true).has_value();
  const bool back_cover = project.include_covers && book_cover_part(project, false).has_value();
  if (front_cover) {
    pages.push_back({BookPageRef::Kind::FrontCover, -1, BookPageSide::Left, 0});
  }
  const bool rtl = project.direction == BookReadingDirection::RightToLeft;
  for (int index = 0; index < static_cast<int>(project.scans.size()); ++index) {
    const auto& scan = project.scans[static_cast<std::size_t>(index)];
    if (scan.page_mode == BookScanMode::OnePage) {
      pages.push_back({BookPageRef::Kind::Scan, index, BookPageSide::Left, 0});
      continue;
    }
    const BookPageSide first = rtl ? BookPageSide::Right : BookPageSide::Left;
    const BookPageSide second = rtl ? BookPageSide::Left : BookPageSide::Right;
    for (const BookPageSide side : {first, second}) {
      const bool used = scan.use == BookPageUse::Both ||
                        (scan.use == BookPageUse::LeftOnly && side == BookPageSide::Left) ||
                        (scan.use == BookPageUse::RightOnly && side == BookPageSide::Right);
      if (used) {
        pages.push_back({BookPageRef::Kind::Scan, index, side, 0});
      }
    }
  }
  if (back_cover) {
    pages.push_back({BookPageRef::Kind::BackCover, -1, BookPageSide::Left, 0});
  }
  return pages;
}

std::optional<BookCoverPart> book_cover_part(const BookProject& project, bool front) {
  if (project.cover_style == BookCoverStyle::Separate) {
    const std::optional<BookCover>& cover = front ? project.cover : project.back_cover;
    if (!cover) {
      return std::nullopt;
    }
    return BookCoverPart{&*cover, cover->layout.outline};
  }
  if (!project.cover) {
    return std::nullopt;
  }
  // Seen from outside, a left-to-right book has its front cover on the right.
  const bool rtl = project.direction == BookReadingDirection::RightToLeft;
  const BookPageSide half = (front != rtl) ? BookPageSide::Right : BookPageSide::Left;
  // The cover's own binding margin, in this scan's pixels: a rescan at another resolution
  // keeps the length.
  return BookCoverPart{&*project.cover, cover_half_box(project.cover->layout, half,
                                                       project.cover_binding_margin * project.cover->dpi)};
}

std::optional<BookPageSize> book_cover_page_size(const BookProject& project) {
  if (!project.cover || project.cover->dpi <= 0.0) {
    return std::nullopt;
  }
  if (project.cover_style == BookCoverStyle::Separate) {
    const OrientedBox& outline = project.cover->layout.outline;
    return BookPageSize{outline.width / project.cover->dpi, outline.height / project.cover->dpi};
  }
  return cover_page_size(project.cover->layout, project.cover->dpi,
                         project.cover_binding_margin * project.cover->dpi);
}

std::vector<BookPageRef> book_page_order(const BookProject& project) {
  return project.custom_order ? *project.custom_order : generated_page_order(project);
}

std::vector<BookPageSize> measured_page_sizes(const BookProject& project) {
  std::vector<BookPageSize> sizes;
  for (const auto& scan : project.scans) {
    if (scan.dpi <= 0.0) {
      continue;
    }
    if (scan.page_mode == BookScanMode::OnePage) {
      sizes.push_back({scan.layout.spread.width / scan.dpi, scan.layout.spread.height / scan.dpi});
      continue;
    }
    for (const BookPageSide side : {BookPageSide::Left, BookPageSide::Right}) {
      const bool used = scan.use == BookPageUse::Both ||
                        (scan.use == BookPageUse::LeftOnly && side == BookPageSide::Left) ||
                        (scan.use == BookPageUse::RightOnly && side == BookPageSide::Right);
      if (used) {
        sizes.push_back({spread_page_width(scan.layout, side, project.binding_margin * scan.dpi) / scan.dpi,
                         scan.layout.spread.height / scan.dpi});
      }
    }
  }
  return sizes;
}

namespace {

bool side_used(const BookScanEntry& scan, BookPageSide side) {
  return scan.use == BookPageUse::Both || (scan.use == BookPageUse::LeftOnly && side == BookPageSide::Left) ||
         (scan.use == BookPageUse::RightOnly && side == BookPageSide::Right);
}

}  // namespace

std::vector<BookScanMeasure> book_scan_measures(const BookProject& project) {
  std::vector<BookScanMeasure> measures;
  for (const auto& scan : project.scans) {
    if (scan.dpi <= 0.0) {
      continue;
    }
    const double height = scan.layout.spread.height / scan.dpi;
    if (scan.page_mode == BookScanMode::OnePage) {
      const BookPageSize page{scan.layout.spread.width / scan.dpi, height};
      measures.push_back({page, page});
      continue;
    }
    const double margin_px = project.binding_margin * scan.dpi;
    BookScanMeasure measure;
    // Half of what both sides hold together, wherever the divider stands.
    measure.whole = {std::max(0.0, scan.layout.spread.width - 2.0 * std::max(0.0, margin_px)) / 2.0 / scan.dpi, height};
    measure.needed.height = height;
    for (const BookPageSide side : {BookPageSide::Left, BookPageSide::Right}) {
      if (side_used(scan, side)) {
        measure.needed.width =
            std::max(measure.needed.width, spread_page_width(scan.layout, side, margin_px) / scan.dpi);
      }
    }
    measures.push_back(measure);
  }
  return measures;
}

std::optional<BookPageSize> measured_page_size(const BookProject& project, const BookPageRef& page) {
  if (page.kind != BookPageRef::Kind::Scan || page.scan < 0 || page.scan >= static_cast<int>(project.scans.size())) {
    return std::nullopt;
  }
  const auto& scan = project.scans[static_cast<std::size_t>(page.scan)];
  if (scan.dpi <= 0.0) {
    return std::nullopt;
  }
  BookPageSize size{scan.layout.spread.width / scan.dpi, scan.layout.spread.height / scan.dpi};
  if (scan.page_mode != BookScanMode::OnePage) {
    size.width = spread_page_width(scan.layout, page.side, project.binding_margin * scan.dpi) / scan.dpi;
  }
  return size;
}

std::vector<int> book_pages_cut_off(const BookProject& project, const BookPageSize& size) {
  std::vector<int> cut;
  const auto order = book_page_order(project);
  for (int index = 0; index < static_cast<int>(order.size()); ++index) {
    const auto measured = measured_page_size(project, order[static_cast<std::size_t>(index)]);
    if (measured && (book_length_clearly_larger(measured->width, size.width) ||
                     book_length_clearly_larger(measured->height, size.height))) {
      cut.push_back(index);
    }
  }
  return cut;
}

BookPageSize resolved_page_size(const BookProject& project) {
  BookPageSize size;
  const auto measured = measured_page_sizes(project);
  switch (project.size_policy) {
    case BookPageSizePolicy::Median:
      // The usual page, grown to keep every clearly larger page whole.
      size = fitted_page_size(median_page_size(measured), book_scan_measures(project));
      break;
    case BookPageSizePolicy::Largest:
      size = largest_page_size(measured);
      break;
    case BookPageSizePolicy::Cover:
      size = book_cover_page_size(project).value_or(BookPageSize{});
      break;
    case BookPageSizePolicy::Custom:
      size = project.custom_size;
      break;
  }
  if (size.width <= 0.0 || size.height <= 0.0) {
    size = book_cover_page_size(project).value_or(BookPageSize{});
  }
  if (size.width <= 0.0 || size.height <= 0.0) {
    size = {kLetterWidth, kLetterHeight};
  }
  return size;
}

BookOutputOptions page_output_options(const BookProject& project, const BookPageRef& page) {
  BookOutputOptions options = project.output;
  if (page.output) {
    options.mode = *page.output;
  }
  return options;
}

PixelBuffer book_pixels_from_image(const QImage& image) {
  if (image.isNull()) {
    return {};
  }
  const bool gray = image.isGrayscale();
  const QImage converted = image.convertToFormat(gray ? QImage::Format_Grayscale8 : QImage::Format_RGB888);
  PixelBuffer pixels(converted.width(), converted.height(), gray ? PixelFormat::gray8() : PixelFormat::rgb8());
  const auto row_bytes = static_cast<std::size_t>(converted.width()) * (gray ? 1U : 3U);
  for (int y = 0; y < converted.height(); ++y) {
    std::memcpy(pixels.row(y).data(), converted.constScanLine(y), row_bytes);
  }
  return pixels;
}

QImage book_image_from_pixels(const PixelBuffer& pixels) {
  if (pixels.empty()) {
    return {};
  }
  const bool gray = pixels.format().channels == 1;
  QImage image(pixels.width(), pixels.height(), gray ? QImage::Format_Grayscale8 : QImage::Format_RGB888);
  const auto row_bytes = static_cast<std::size_t>(pixels.width()) * (gray ? 1U : 3U);
  for (int y = 0; y < pixels.height(); ++y) {
    std::memcpy(image.scanLine(y), pixels.row(y).data(), row_bytes);
  }
  return image;
}

PixelBuffer load_upright_scan(const BookProject& project, const QString& relative_file, int turns) {
  if (!safe_relative_file(relative_file)) {
    return {};
  }
  QImageReader reader(QDir(project.folder).filePath(relative_file));
  reader.setAutoTransform(false);
  const PixelBuffer pixels = book_pixels_from_image(reader.read());
  if (pixels.empty()) {
    return {};
  }
  const int normalized = normalized_turns(turns);
  return normalized == 0 ? pixels : rotated_quarter_turns(pixels, normalized);
}

void BookScanCache::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  entries_.clear();
}

std::shared_ptr<const PixelBuffer> BookScanCache::get(const QString& file, int turns) {
  const int normalized = normalized_turns(turns);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
      if (it->file == file && it->turns == normalized) {
        Entry hit = *it;
        entries_.erase(it);
        entries_.push_back(hit);
        return hit.pixels;
      }
    }
  }
  auto pixels = std::make_shared<const PixelBuffer>(load_upright_scan(project_, file, normalized));
  std::lock_guard<std::mutex> lock(mutex_);
  entries_.push_back({file, normalized, pixels});
  while (entries_.size() > kCapacity) {
    entries_.erase(entries_.begin());
  }
  return pixels;
}

std::optional<BookPageSource> book_page_source(const BookProject& project, const BookPageRef& page,
                                               const BookPageSize& size) {
  switch (page.kind) {
    case BookPageRef::Kind::Scan: {
      if (page.scan < 0 || page.scan >= static_cast<int>(project.scans.size())) {
        return std::nullopt;
      }
      const auto& scan = project.scans[static_cast<std::size_t>(page.scan)];
      const double width_px = size.width * scan.dpi;
      const double height_px = size.height * scan.dpi;
      BookPageSource source;
      source.file = scan.file;
      source.dpi = scan.dpi;
      source.turns = normalized_turns(project.up_turns + scan.extra_turns);
      if (scan.page_mode == BookScanMode::OnePage) {
        source.cut = centered_page_cut(scan.layout.spread, width_px, height_px);
      } else {
        source.cut = uniform_spread_page_cut(scan.layout, page.side, width_px, height_px,
                                             project.binding_margin * scan.dpi);
      }
      return source;
    }
    case BookPageRef::Kind::FrontCover:
    case BookPageRef::Kind::BackCover: {
      const auto part = book_cover_part(project, page.kind == BookPageRef::Kind::FrontCover);
      if (!part) {
        return std::nullopt;
      }
      BookPageSource source;
      source.file = part->cover->file;
      source.dpi = part->cover->dpi;
      source.turns = normalized_turns(project.up_turns);
      source.cut = centered_page_cut(part->box, size.width * source.dpi, size.height * source.dpi);
      return source;
    }
    case BookPageRef::Kind::Blank:
      break;
  }
  return std::nullopt;
}

PixelBuffer render_book_page(const BookProject& project, const BookPageRef& page, const BookPageSize& size, int dpi,
                             BookScanCache& cache, bool apply_output) {
  PixelBuffer cut;
  const auto output_size = [&](double source_dpi) {
    const double out_dpi = dpi > 0 ? dpi : source_dpi;
    return std::pair<std::int32_t, std::int32_t>{
        std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(size.width * out_dpi))),
        std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(size.height * out_dpi)))};
  };
  if (page.kind == BookPageRef::Kind::Blank) {
    const auto [out_width, out_height] = output_size(project.capture_dpi);
    const bool gray =
        project.capture_mode == ScanColorMode::Grayscale || page_output_options(project, page).mode != BookOutputMode::Color;
    cut = PixelBuffer(out_width, out_height, gray ? PixelFormat::gray8() : PixelFormat::rgb8());
    cut.clear(255);
  } else {
    const auto source = book_page_source(project, page, size);
    if (!source) {
      return {};
    }
    const auto pixels = cache.get(source->file, source->turns);
    if (!pixels || pixels->empty()) {
      return {};
    }
    const auto [out_width, out_height] = output_size(source->dpi);
    cut = extract_book_page_cut(*pixels, source->cut, out_width, out_height);
  }
  if (cut.empty()) {
    return {};
  }
  if (normalized_turns(page.turns) != 0) {
    cut = rotated_quarter_turns(cut, page.turns);
  }
  return apply_output ? apply_book_output(cut, page_output_options(project, page)) : cut;
}

}  // namespace patchy::ui
