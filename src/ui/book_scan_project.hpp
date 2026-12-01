#pragma once

#include "core/book_scan.hpp"
#include "core/pixel_buffer.hpp"
#include "ui/scanner_session.hpp"

#include <QImage>
#include <QRectF>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

// A Scan a Book to PDF project (docs/book-scan.md): the folder that holds the raw scans
// and book.json, the manifest that lets a long session resume after a crash or on
// another day. Every token written to book.json is permanent (the persisted-identifier
// rule): the format id "patchy-book-scan", its version, and every key and enum token.
namespace patchy::ui {

enum class BookReadingDirection { LeftToRight, RightToLeft };
enum class BookScanMode { TwoPages, OnePage };
enum class BookPageUse { Both, LeftOnly, RightOnly };
// Median ("median" in book.json): the usual size of the measured pages, grown to fit a
// clearly larger page (resolved_page_size).
enum class BookPageSizePolicy { Median, Largest, Cover, Custom };
// The part of the glass a scan was asked for: the whole glass, or the book area (the
// rectangle kept with the scan). Unknown for a scan made through the system scan dialog
// and for every scan of a book saved before scans kept it.
enum class BookScanArea { Unknown, Glass, Book };
// How the covers are scanned: the open book's outside in one scan (back cover, spine and
// front cover side by side), or each cover on its own, for a book too large to lie open
// on the glass.
enum class BookCoverStyle { Spread, Separate };

// One scan of the book's pages: a spread, or one page.
struct BookScanEntry {
  QString file;     // relative to the project folder ("scans/spread-0001.png")
  double dpi{300.0};
  // The mode this scan was captured in (a book may scan a few pages in color).
  ScanColorMode capture_mode{ScanColorMode::Color};
  // How many pages this scan holds. The user's choice for this scan (the Pages setting when
  // it was made, or changed for it later), never read from the image; a book may mix both.
  BookScanMode page_mode{BookScanMode::TwoPages};
  // Clockwise quarter turns on top of the book's up direction, 0 to 3: the user's own turn
  // of this scan (Turn Left, Turn Right, Turn This Scan 180 Degrees), never read from the image.
  int extra_turns{0};
  // What the scanner was asked for (docs/book-scan-page-sizes.md): boxes are only taken
  // over between scans of the same area, and the edge warning says what a rescan can gain.
  BookScanArea area{BookScanArea::Unknown};
  QRectF area_inches;  // BookScanArea::Book: scanner coordinates, inches
  SpreadLayout layout;  // in the upright image; for a one-page scan `spread` is the page
  bool user_edited{false};
  BookPageUse use{BookPageUse::Both};
};

struct BookPageRef {
  enum class Kind { Scan, Blank, FrontCover, BackCover };
  Kind kind{Kind::Scan};
  int scan{-1};  // index into BookProject::scans for Kind::Scan
  BookPageSide side{BookPageSide::Left};
  int turns{0};  // extra clockwise quarter turns the user gave this page
  // This page's own output mode; nullopt follows the book's.
  std::optional<BookOutputMode> output{};

  friend bool operator==(const BookPageRef&, const BookPageRef&) = default;
};

struct BookCover {
  QString file;
  double dpi{300.0};
  // In the upright image. A cover scanned on its own uses only the outline.
  CoverLayout layout;
  bool user_edited{false};
};

struct BookProject {
  QString folder;  // absolute; not stored in book.json
  QString title;
  QString author;
  QString device_id;
  // Capture.
  int capture_dpi{300};
  ScanColorMode capture_mode{ScanColorMode::Color};
  bool scan_book_area{true};
  std::optional<QRectF> book_area_inches;  // scanner coordinates, from the cover
  int up_turns{0};                         // clockwise quarter turns that make a scan upright
  BookReadingDirection direction{BookReadingDirection::LeftToRight};
  // How many pages the next scans hold. Every scan made keeps its own (BookScanEntry::page_mode).
  BookScanMode mode{BookScanMode::TwoPages};
  bool include_covers{true};
  bool finished_scanning{false};
  // A strip this wide (inches) is left out on each side of every spread's divider, so the
  // dark area by the binding stays off the pages. Geometry only; no tone changes.
  double binding_margin{0.0};
  // A cover scanned in one piece (BookCoverStyle::Spread) has its own: a strip this wide
  // (inches) next to each spine line is left out of the front cover and of the back cover.
  // A length the user types, never measured from the image; cropping only. Not remembered
  // for the next book, and not used for covers scanned one at a time.
  double cover_binding_margin{0.0};
  // Find the pages on every new scan. Off: a new scan takes the previous scan's boxes as
  // they are, and a rescan keeps its own (the user set them up once for the book).
  bool detect_each_scan{true};
  BookCoverStyle cover_style{BookCoverStyle::Spread};
  // Spread: the open book's outside. Separate: the front cover.
  std::optional<BookCover> cover;
  // Separate only: the back cover, once scanned.
  std::optional<BookCover> back_cover;
  std::vector<BookScanEntry> scans;
  // Set once the user reorders, deletes, inserts or turns pages in the review step.
  std::optional<std::vector<BookPageRef>> custom_order;
  // Output.
  BookPageSizePolicy size_policy{BookPageSizePolicy::Median};
  BookPageSize custom_size{};
  BookOutputOptions output{};
  int output_dpi{0};  // 0 = as scanned
  QString quality_id{QStringLiteral("high")};
  // "Make the PDF searchable": the text on every page is recognized when the PDF is
  // exported and written invisibly over the page (docs/book-scan.md). Only the choice is
  // kept in book.json, as output.searchable; no recognized text is ever stored in the project.
  bool output_searchable{false};
};

inline constexpr const char* kBookProjectFileName = "book.json";
// The widest binding margin a book takes, in inches (the pages' and the cover's).
inline constexpr double kBookBindingMarginMax = 2.0;

// book.json in `project.folder`, written atomically. Throws std::runtime_error with a
// translated message on failure.
void save_book_project(const BookProject& project);
// Reads `folder`/book.json. nullopt with `error` filled when it is missing or invalid.
[[nodiscard]] std::optional<BookProject> load_book_project(const QString& folder, QString* error);
// The manifest bytes (for tests: deterministic, keys sorted).
[[nodiscard]] QByteArray book_project_json(const BookProject& project);
[[nodiscard]] std::optional<BookProject> book_project_from_json(const QByteArray& bytes, QString* error);

// The pages in reading order: the custom order when set, else covers and every scan's
// pages by the reading direction and each scan's Use choice.
[[nodiscard]] std::vector<BookPageRef> generated_page_order(const BookProject& project);
[[nodiscard]] std::vector<BookPageRef> book_page_order(const BookProject& project);
// The measured size of every page the scans hold, in inches. A spread's page is its side
// of the divider, less the binding margin.
[[nodiscard]] std::vector<BookPageSize> measured_page_sizes(const BookProject& project);
// How every scan measures for the page size that fits the book (fitted_page_size): a
// spread is judged as a whole, and needs room for each side in use.
[[nodiscard]] std::vector<BookScanMeasure> book_scan_measures(const BookProject& project);
// The one size every PDF page gets, by the project's policy; falls back to the cover
// estimate, then to US Letter, when nothing is measured. The "median" policy is the median
// of the measured pages grown to fit every clearly larger page (fitted_page_size), so one
// larger page in a book is kept whole and the smaller pages get white around them.
[[nodiscard]] BookPageSize resolved_page_size(const BookProject& project);
// The measured size of one page of the page order (a scan's page), or nullopt for a blank
// page, a cover or a missing scan.
[[nodiscard]] std::optional<BookPageSize> measured_page_size(const BookProject& project, const BookPageRef& page);
// The places in book_page_order(project) of the scanned pages that `size` cuts: pages
// clearly larger than it on an axis (book_length_clearly_larger). The default size policy
// leaves none but the wider side of a divider off the middle; a size the user chose can
// cut any. Covers are cut to the page size as they always were and are not listed.
[[nodiscard]] std::vector<int> book_pages_cut_off(const BookProject& project, const BookPageSize& size);
// The page size the cover scan measures (one cover's width and height, in inches; a cover
// scanned in one piece less its binding margin), or nullopt without a cover scan.
[[nodiscard]] std::optional<BookPageSize> book_cover_page_size(const BookProject& project);
// The scan and box of the front or back cover, by the cover style and reading direction.
// For a cover scanned in one piece the box is its half of the outline less the cover's
// binding margin beside its spine line. nullopt when that cover was not scanned.
struct BookCoverPart {
  const BookCover* cover{nullptr};
  OrientedBox box;
};
[[nodiscard]] std::optional<BookCoverPart> book_cover_part(const BookProject& project, bool front);
// Pages a scan contributes: 1 for a one-page scan, by Use for a two-page scan.
[[nodiscard]] int pages_per_scan(const BookScanEntry& scan);
// True when any scan holds two pages (the binding margin applies to those).
[[nodiscard]] bool book_has_two_page_scans(const BookProject& project);
// Gives scan `scan` the other number of pages in a custom page order: only that scan's
// entries are replaced, where they stand. Two pages to one: one entry stays at the first
// place the scan had, with that entry's turn and output. One page to two: the second page
// stands right after the first, in reading order, both with the entry's turn and output.
// A scan with no entry left (its pages were deleted) gets none. Blank pages, covers and
// the other scans' pages are not touched.
void replace_scan_pages_in_order(std::vector<BookPageRef>& order, int scan, BookScanMode mode,
                                 BookReadingDirection direction);
// Takes the scans at `removed` (indices into the scans `order` was written for) out of a
// custom page order: their entries go, and the entries of every later scan get the index
// that scan has once those are gone. Blank pages, covers, and the other entries' place,
// turn and output stay.
void remove_scans_from_order(std::vector<BookPageRef>& order, const std::vector<int>& removed);
// Deletes the scans at `removed` from the book (docs/book-scan-delete.md): the entries,
// and their pages in a custom page order. A book without a custom order gets none here,
// and the last scan gone drops the custom order and `finished_scanning`, so the next scan
// starts the pages as in a new book. Returns the entries taken out, in their old order;
// their files are the caller's to delete, after the book is saved without them.
std::vector<BookScanEntry> remove_book_scans(BookProject& project, const std::vector<int>& removed);
// The file base name (no folder, no suffix) of the next scan of `mode` pages:
// "spread-NNNN" or "page-NNNN", with a number above the count of scans and above every
// number a scan file of the book carries, so a book that had scans deleted never gives a
// new scan the name of one it still holds. Names are compared without regard to case.
// `above` asks for a number above that one too (a file of an earlier candidate's name lies
// in the folder and cannot be removed).
[[nodiscard]] QString next_scan_base_name(const BookProject& project, BookScanMode mode, int above = 0);

// The output options one page is written with: the book's, with the page's own mode.
[[nodiscard]] BookOutputOptions page_output_options(const BookProject& project, const BookPageRef& page);

// Gray8/RGB8 PixelBuffer <-> QImage (Format_Grayscale8 / Format_RGB888).
[[nodiscard]] PixelBuffer book_pixels_from_image(const QImage& image);
[[nodiscard]] QImage book_image_from_pixels(const PixelBuffer& pixels);

// Loads a scan, turned upright. Empty on failure.
[[nodiscard]] PixelBuffer load_upright_scan(const BookProject& project, const QString& relative_file, int turns);

// The last few upright scans loaded, so consecutive pages of one spread read it once.
// Thread-safe; holds at most kCapacity scans (a 600 dpi color spread is ~200 MB).
class BookScanCache {
public:
  static constexpr std::size_t kCapacity = 4;
  explicit BookScanCache(const BookProject& project) : project_(project) {}
  [[nodiscard]] std::shared_ptr<const PixelBuffer> get(const QString& file, int turns);
  // Forgets every scan (after a rescan replaced a file under the same name).
  void clear();

private:
  struct Entry {
    QString file;
    int turns{0};
    std::shared_ptr<const PixelBuffer> pixels;
  };
  const BookProject& project_;
  std::mutex mutex_;
  std::vector<Entry> entries_;  // most recently used last
};

// Where a scanned or cover page comes from: the scan file, its resolution, the quarter
// turns that make it upright, and the page's cut in that upright scan at `size` (its box
// and, for a spread's page, the limit at the divider). nullopt for blank pages and missing
// scans.
struct BookPageSource {
  QString file;
  double dpi{300.0};
  int turns{0};
  BookPageCut cut;
};
[[nodiscard]] std::optional<BookPageSource> book_page_source(const BookProject& project, const BookPageRef& page,
                                                             const BookPageSize& size);

// One finished page: cut at `size`, at `dpi` (0 = the scan's own), with the output
// options applied. Blank pages are white. Empty when its scan cannot be read.
[[nodiscard]] PixelBuffer render_book_page(const BookProject& project, const BookPageRef& page,
                                           const BookPageSize& size, int dpi, BookScanCache& cache,
                                           bool apply_output = true);

}  // namespace patchy::ui
