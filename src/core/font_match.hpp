#pragma once

// Find Matching Font's scorer (GitHub issue 844, docs/font-matching.md): how closely one
// rendering of the user's typed text matches the line of raster text the user selected.
//
// Both sides become ink coverage (0 background, 1 full ink). Each is cropped to its ink box and
// resampled onto the same grid (the selection's ink box at a fixed height), both grids get one
// fixed Gaussian blur, and the cost is one minus their normalized correlation plus a penalty on
// the difference of the two ink boxes' width-to-height ratios. The UI side renders the
// candidates (src/ui/font_matcher.cpp) and keeps each face's best cost over a few fixed
// letter-spacing values.
//
// Binding rules (docs/legal-constraints-scanning.md, "Font matching"): the reference is only the
// selected pixels; one whole line on identical grids; no per-glyph segmentation, 1-bit XOR,
// feature vectors, learned model or embedding of any kind. Everything here is plain arithmetic
// in a fixed order, so a result depends only on its inputs.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace patchy {

// True for a family that is never a candidate because it draws no letters (docs/font-matching.md,
// "Fonts left out"): placeholder faces that draw every character as a bar or a scribble, bar and
// wave faces for barcodes and charts, and symbol sets. Decided by the family's name alone (UTF-8,
// ASCII case ignored): the name itself, or the name followed by a space and more ("Wingdings 2",
// "Redacted Script", a style a system lists as a family of its own). Nothing is measured: the
// comparison stays one of whole lines.
[[nodiscard]] bool font_match_family_draws_no_letters(std::string_view family);

// Ink coverage, row-major, each value 0..1.
struct FontMatchInk {
  int width = 0;
  int height = 0;
  std::vector<float> values;

  [[nodiscard]] float at(int x, int y) const { return values[static_cast<std::size_t>(y) * width + x]; }
};

// A half-open pixel box: [x0, x1) by [y0, y1).
struct FontMatchBox {
  int x0 = 0;
  int y0 = 0;
  int x1 = 0;
  int y1 = 0;

  [[nodiscard]] int width() const { return x1 - x0; }
  [[nodiscard]] int height() const { return y1 - y0; }
};

struct FontMatchSettings {
  // Height of the comparison grid; a selection whose ink is lower is compared at its own height.
  int compare_height = 32;
  // The fixed blur applied to both grids, in grid pixels.
  double blur_sigma = 1.0;
  // Weight of ln(candidate ratio / selection ratio)^2, the ink boxes' width-to-height ratios.
  double aspect_weight = 2.0;
  // Coverage at which a row or column belongs to the ink box.
  float ink_threshold = 0.5f;
};

// The selection's ink: each pixel's color distance from the background color, which is the
// per-channel median of the image's border pixels, divided by the distance that only one
// percent of the pixels exceed. Light text on dark and dark text on light give the same ink.
// When a quarter of the border is transparent (a layer read on its own), the ink is the alpha.
// `rgba` holds straight-alpha RGBA8 rows `stride` bytes apart.
[[nodiscard]] FontMatchInk font_match_ink_from_rgba(const std::uint8_t* rgba, int width, int height,
                                                    std::size_t stride);

// The smallest box holding every row and column whose largest value reaches `threshold`.
[[nodiscard]] std::optional<FontMatchBox> font_match_ink_box(const FontMatchInk& ink, float threshold);

// The selection prepared once per query.
struct FontMatchTarget {
  FontMatchBox box;          // the ink box in the selection's pixels
  int grid_width = 0;        // the comparison grid, without the blur margin
  int grid_height = 0;
  int margin = 0;            // blank border around the grid so the blur is not cut off
  std::vector<double> grid;  // blurred, mean removed, unit length
  double ratio = 1.0;        // the ink box's width / height
};

// Empty when the selection holds no ink (an empty box, or ink only one pixel high or wide).
[[nodiscard]] std::optional<FontMatchTarget> font_match_prepare_target(const FontMatchInk& selection,
                                                                       const FontMatchSettings& settings);

struct FontMatchScore {
  double cost = 0.0;      // lower is closer; 0 for an identical line
  FontMatchBox box;       // the candidate's ink box in its own pixels
};

// Scores one candidate rendering (its ink at any size) against the prepared selection. Empty
// when the rendering has no ink.
[[nodiscard]] std::optional<FontMatchScore> font_match_score(const FontMatchTarget& target,
                                                             const FontMatchInk& candidate,
                                                             const FontMatchSettings& settings);

// The cost of a candidate line already laid out on the target's grid (grid_width x grid_height
// values, without the margin), whose ink box has this width / height: the same blur, correlation
// and ratio penalty as font_match_score. Empty when the line has no ink.
[[nodiscard]] std::optional<double> font_match_grid_cost(const FontMatchTarget& target, const std::vector<double>& inner,
                                                         double ratio, const FontMatchSettings& settings);

// Area resampling of the box `box` of `ink` to `out_width` x `out_height` (exposed for tests).
[[nodiscard]] std::vector<double> font_match_resample(const FontMatchInk& ink, const FontMatchBox& box,
                                                      int out_width, int out_height);

}  // namespace patchy
