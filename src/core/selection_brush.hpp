#pragma once

// The Selection Brush (GitHub issue 801; docs/selection-brush.md): a brush that paints
// selection coverage. A stroke is a row of round-tip capsules (core brush_coverage: the
// Brush's procedural round tip) laid into one gray8 plane by maximum, so overlapping segments
// never compound. The owner then adds the plane to the selection or subtracts it.
//
// Legal boundary (docs/legal-constraints-selection.md, "Selection Brush"): the coverage is a
// function of the pointer path, Size and Hardness, scaled by the stroke opacity. Nothing
// here reads image pixels, and it must stay that way: no color or edge test, no region
// growing, no segmentation or classification, no snapping. The tool shows no icon, pin or
// other clickable marker for a painted selection, and keeps no per-stroke mask after the
// stroke is committed.

#include "core/rect_utils.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace patchy {

inline constexpr int kMinSelectionBrushSize = 1;
inline constexpr int kMaxSelectionBrushSize = 1024;
inline constexpr int kDefaultSelectionBrushSize = 40;
inline constexpr int kDefaultSelectionBrushHardness = 100;  // percent; 100 is a hard edge

// Coverage (0..1) of a pixel `distance_squared` from the stroke's center line, for a round tip
// `diameter` pixels wide at `hardness` percent. The tip's radius is diameter / 2 in whole
// pixels, as the Brush's is; a 1 px tip covers the pixels within half a pixel of the line.
[[nodiscard]] float selection_brush_coverage(double distance_squared, int diameter, int hardness) noexcept;

// One stroke's coverage on a canvas of the given size. The plane covers only a rect around
// what was painted and grows with the stroke, so its memory follows the stroke, not the canvas.
class SelectionBrushStroke {
 public:
  SelectionBrushStroke(std::int32_t canvas_width, std::int32_t canvas_height, int diameter, int hardness,
                       int opacity = 100);

  // Paints the capsule around the segment from..to (canvas pixel coordinates; the same point
  // twice is one dab). Returns the canvas rect whose coverage may have changed (empty when the
  // capsule misses the canvas).
  Rect stamp(double from_x, double from_y, double to_x, double to_y);

  // The rect the plane covers now (empty before the first stamp that touches the canvas), and
  // the smallest rect that holds every stamp so far.
  [[nodiscard]] const Rect& plane_rect() const noexcept { return plane_; }
  [[nodiscard]] const Rect& painted_rect() const noexcept { return painted_; }
  [[nodiscard]] bool empty() const noexcept { return painted_.width <= 0 || painted_.height <= 0; }

  // Coverage 0..255 at a canvas pixel; 0 outside the plane.
  [[nodiscard]] std::uint8_t coverage_at(std::int32_t x, std::int32_t y) const noexcept;
  // One row of the plane: plane_rect().width bytes for canvas row `y` inside plane_rect().
  [[nodiscard]] std::span<const std::uint8_t> plane_row(std::int32_t y) const noexcept;
  // Row-major gray8 over painted_rect().
  [[nodiscard]] std::vector<std::uint8_t> painted_coverage() const;

  [[nodiscard]] int diameter() const noexcept { return diameter_; }
  [[nodiscard]] int hardness() const noexcept { return hardness_; }

 private:
  void grow_plane(const Rect& needed);

  std::int32_t canvas_width_{0};
  std::int32_t canvas_height_{0};
  int diameter_{kDefaultSelectionBrushSize};
  int hardness_{kDefaultSelectionBrushHardness};
  int opacity_{100};
  Rect plane_{};
  Rect painted_{};
  std::vector<std::uint8_t> bytes_;
};

}  // namespace patchy
