#pragma once

#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// Scan a Book to PDF: the still-image geometry behind the book scanning wizard
// (docs/book-scan.md). Qt-free.
//
// A cover scan (the open book lying face down, back cover, spine and front cover on
// the glass) gives the book's outline and an estimate of the page size. Each spread
// scan gives the spread's outer rectangle and the gutter, which splits it into a left
// and a right page. Every page is then cut at ONE uniform size, so the PDF's pages all
// match. The page's inner edge is the gutter line (the divider the user can move), less
// the book's binding margin, and the page runs outward from there: moving the divider
// moves both pages of the spread. A page takes pixels only from its own part of the
// spread's outline; where its box reaches past the outline's outer edge it is white.
//
// All geometry works on an UPRIGHT scan: the caller turns the scan by whole quarter
// turns first (rotated_quarter_turns, the book's top edge pointing up), so a "left
// page" is always the left half of the spread.
//
// Legal boundary (docs/legal-constraints.md, "Book scanning"): detection runs once per
// explicit scan or dialog parameter change on a still image, with fixed deterministic
// geometry and global per-book parameters, and every box stays user-editable. Never
// add page-curvature dewarping, finger removal, automatic capture, ML or content
// classification, per-region parameter adaptation (adaptive thresholds included), or
// automatic selection between algorithms.
namespace patchy {

// A rectangle turned by angle_degrees about its center, in source pixels (pixel-corner
// convention, y down). A positive angle turns the box's x axis clockwise on screen.
struct OrientedBox {
  double center_x{0.0};
  double center_y{0.0};
  double width{0.0};
  double height{0.0};
  double angle_degrees{0.0};
};

bool operator==(const OrientedBox& lhs, const OrientedBox& rhs);

// Corners TL, TR, BR, BL as (x, y) pairs.
[[nodiscard]] std::array<double, 8> oriented_box_corners(const OrientedBox& box);
// The box whose corners are closest to a min-area-rect quad (TL, TR, BR, BL).
[[nodiscard]] OrientedBox oriented_box_from_quad(const std::array<double, 8>& quad);
// The integer axis-aligned bounds of the box's corners (not clipped).
[[nodiscard]] Rect oriented_box_bounds(const OrientedBox& box);
// True when some corner lies within `margin` pixels of the image edge or outside it:
// the book may extend past the scanned area.
[[nodiscard]] bool oriented_box_touches_edge(const OrientedBox& box, std::int32_t image_width,
                                             std::int32_t image_height, double margin);

struct BookDetectOptions {
  int sensitivity{50};     // 0..100, as Divide Scanned Photos
  double source_ppi{0.0};  // 0 = unknown
};

// The largest object on the scanner background (the open book), or nullopt when
// nothing was found. Uses the Divide Scanned Photos detector (core/photo_divide.hpp).
[[nodiscard]] std::optional<OrientedBox> detect_book_outline(const PixelBuffer& source,
                                                             const BookDetectOptions& options,
                                                             const std::function<bool()>& cancelled = {});

enum class BookPageSide : std::uint8_t { Left, Right };

// The outside of the open book: outline split into back cover, spine and front cover.
// The spine edges are fractions of the outline width from its left edge.
struct CoverLayout {
  OrientedBox outline;
  double spine_left{0.49};
  double spine_right{0.51};
};

[[nodiscard]] CoverLayout default_cover_layout(const OrientedBox& outline);
// The part of the outline left of the spine (Left) or right of it (Right), less the cover's
// binding margin: a strip `binding_margin_px` wide next to the half's own spine line is left
// out, so the left half ends that far before the left line and the right half starts that
// far after the right line. The lines themselves stay where they are. A margin wider than
// the half leaves a box of no width at the outline's outer edge (the cover page is then
// white). A length the user typed, in the cover scan's pixels: cropping only.
[[nodiscard]] OrientedBox cover_half_box(const CoverLayout& cover, BookPageSide side,
                                         double binding_margin_px = 0.0);

// One open spread: its outer rectangle and the gutter, a fraction of the spread width
// from its left edge.
struct SpreadLayout {
  OrientedBox spread;
  double gutter{0.5};
};

// Darkest column of a smoothed brightness profile inside the central 30% of the
// straightened spread; 0.5 when the profile shows no clear fold.
[[nodiscard]] double detect_gutter_fraction(const PixelBuffer& source, const OrientedBox& spread);

// A width and height in source pixels.
struct BookBoxSize {
  double width{0.0};
  double height{0.0};
};

// The spread's outline and gutter. When no plausible outline is found (white pages on
// a white lid), `fallback` (normally the previous spread or the cover outline) is kept
// and only the gutter is detected inside it; with neither, the whole image is the spread.
// An outline is plausible when it covers at least half of `fallback` (a tenth of the image
// without one), or when its width and height are each within kKnownSpreadShare of one of
// `known_sizes`: the sizes of spreads this book has already shown (earlier scans, the
// cover), in this scan's pixels. So a book of two spread sizes gets each spread its own
// outline, while a part of a white page found on a white lid, which matches no spread the
// book has shown, still keeps the fallback. Fixed limits; the outline itself is found the
// same way for every scan.
inline constexpr double kKnownSpreadShare = 0.08;
[[nodiscard]] SpreadLayout detect_spread(const PixelBuffer& source, const BookDetectOptions& options,
                                         const std::optional<OrientedBox>& fallback,
                                         const std::function<bool()>& cancelled = {},
                                         const std::vector<BookBoxSize>& known_sizes = {});

// Page rectangles as found in a spread (before uniform sizing).
[[nodiscard]] OrientedBox spread_page_box(const SpreadLayout& layout, BookPageSide side);

// Page size in inches.
struct BookPageSize {
  double width{0.0};
  double height{0.0};
};

// Median width and median height of the measured pages (each axis on its own; an even
// count averages the two middle values). Zero when `sizes` is empty.
[[nodiscard]] BookPageSize median_page_size(std::vector<BookPageSize> sizes);
[[nodiscard]] BookPageSize largest_page_size(const std::vector<BookPageSize>& sizes);
// The estimate from a cover: half the outline minus the spine and the cover's binding
// margin on each side of it (the mean width of the two halves cover_half_box gives), full
// outline height.
[[nodiscard]] BookPageSize cover_page_size(const CoverLayout& cover, double ppi, double binding_margin_px = 0.0);

// How one scan measures for the page size that fits the whole book (inches).
struct BookScanMeasure {
  // What the scan is judged by: a single page's box, or for a spread half its width (less
  // the binding margin on each side of the divider) and its height. A spread is judged as
  // a whole, so a divider off the middle does not make it a larger scan.
  BookPageSize whole;
  // What every used page of the scan needs: its widest used side, and the height.
  BookPageSize needed;
};

// A length counts as clearly larger than `usual` when it is more than this much longer:
// 2% of `usual`, and at least 0.04 inch (about 1 mm). Fixed, so ordinary differences in
// where an outline is found never change a book's page size.
inline constexpr double kBookPageFitShare = 0.02;
inline constexpr double kBookPageFitInches = 0.04;
[[nodiscard]] double book_page_fit_tolerance(double usual);
[[nodiscard]] bool book_length_clearly_larger(double length, double usual);

// The page size that fits the book: `usual` (the median of the measured pages), grown on
// each axis on its own to what a clearly larger scan needs. A scan whose `whole` is within
// the tolerance of `usual` on an axis leaves that axis alone, whatever its sides measure.
[[nodiscard]] BookPageSize fitted_page_size(const BookPageSize& usual, const std::vector<BookScanMeasure>& scans);

// The box a page is cut with: `size_px` exactly, the spread's angle, centered
// vertically on the spread and anchored at the page's inner edge, which is the gutter
// line less `binding_margin_px`: a left page ends there and a right page starts there.
[[nodiscard]] OrientedBox uniform_spread_page_box(const SpreadLayout& layout, BookPageSide side,
                                                  double width_px, double height_px,
                                                  double binding_margin_px);
// A page box of `size_px` centered where `measured` is (single-page scans, covers).
[[nodiscard]] OrientedBox centered_page_box(const OrientedBox& measured, double width_px,
                                            double height_px);

// What a page is cut with: its box, and the part of the box the page may take from the
// scan, as a range along the box's x axis in pixels from the box's left edge and a range
// along its y axis from its top edge. A source pixel whose center lies outside either range
// is left out, and the page is white there, as it is beyond the scan. The default ranges
// are unlimited.
struct BookPageCut {
  OrientedBox box;
  double source_from{-1.0e300};
  double source_to{1.0e300};
  double source_top{-1.0e300};
  double source_bottom{1.0e300};
};

// The cut of one page of a spread: uniform_spread_page_box, limited to the page's own
// part of the outline, from the divider (less `binding_margin_px` left out beside it) to
// the outline's outer edge, and from the outline's top edge to its bottom edge. A page
// larger than that part is white past the outline, so the scanner's lid or glass never
// shows around the book; the other page and the binding never show on it either. Fixed
// geometry only: no tone change anywhere.
[[nodiscard]] BookPageCut uniform_spread_page_cut(const SpreadLayout& layout, BookPageSide side,
                                                  double width_px, double height_px,
                                                  double binding_margin_px);
// The cut of a single page or a cover: centered_page_box, limited to `measured` itself. A
// page smaller than the book's page size is white around its own box, never the lid or
// the glass; a larger one loses what lies past the box, evenly on both sides.
[[nodiscard]] BookPageCut centered_page_cut(const OrientedBox& measured, double width_px, double height_px);
// The width a spread's page measures: its side of the divider, less the binding margin.
[[nodiscard]] double spread_page_width(const SpreadLayout& layout, BookPageSide side,
                                       double binding_margin_px);
// The same cut in a copy of the scan `scale` times its size.
[[nodiscard]] BookPageCut scaled_page_cut(const BookPageCut& cut, double scale);

// Cuts `box` out of an 8-bit gray, RGB or RGBA source into an image of out_width x
// out_height (scaling when they differ from the box's size: area-averaged
// supersampling when shrinking). Everything outside the source is white; alpha is
// composited over white. The result is RGB8, or Gray8 for a gray source. Returns an
// empty buffer for unsupported input.
[[nodiscard]] PixelBuffer extract_book_page(const PixelBuffer& source, const OrientedBox& box,
                                            std::int32_t out_width, std::int32_t out_height);
// The same with the cut's source range: everything outside it is white too.
[[nodiscard]] PixelBuffer extract_book_page_cut(const PixelBuffer& source, const BookPageCut& cut,
                                                std::int32_t out_width, std::int32_t out_height);

enum class BookOutputMode : std::uint8_t { Color, Grayscale, BlackAndWhite };

struct BookOutputOptions {
  BookOutputMode mode{BookOutputMode::Color};
  int black_point{0};    // 0..254
  int white_point{255};  // black_point+1..255
  int threshold{160};    // Black and White: luminance at or above is white
};

// Global levels, then the output mode: Color stays RGB8, Grayscale and Black and White
// become Gray8 (fixed Rec. 601 weights); Black and White holds only 0 and 255.
[[nodiscard]] PixelBuffer apply_book_output(const PixelBuffer& page, const BookOutputOptions& options);

// Share of sampled pixels whose chroma (max - min channel) exceeds a fixed level. Used
// only to OFFER grayscale capture; the user decides.
[[nodiscard]] double book_page_color_fraction(const PixelBuffer& page);
// True when book_page_color_fraction is below the fixed suggestion level.
[[nodiscard]] bool book_page_looks_grayscale(const PixelBuffer& page);

// Whether a book `width` x `height` inches (the open spread) fits on a bed with
// `margin` inches free on every side, in either orientation.
[[nodiscard]] bool book_spread_fits_bed(double width, double height, double bed_width,
                                        double bed_height, double margin);

// A spread laid out in an upright image of image_width x image_height, after that image
// is turned half a turn: the same pages, so edits survive. The box turns about the image
// center (its angle is unchanged) and the gutter fraction mirrors.
[[nodiscard]] SpreadLayout half_turned_spread(const SpreadLayout& layout, std::int32_t image_width,
                                              std::int32_t image_height);
// The same for a cover: the outline turns and the spine lines mirror (and stay ordered).
[[nodiscard]] CoverLayout half_turned_cover(const CoverLayout& cover, std::int32_t image_width,
                                            std::int32_t image_height);

// Maps an axis-aligned rect in an image turned `clockwise_turns` quarter turns (by
// rotated_quarter_turns) back to the unturned image of raw_width x raw_height.
[[nodiscard]] Rect unturned_rect(const Rect& turned, int clockwise_turns, std::int32_t raw_width,
                                 std::int32_t raw_height);

}  // namespace patchy
