// The Selection Brush's coverage (GitHub issue 801; core/selection_brush.hpp,
// docs/selection-brush.md): a stroke is round-tip capsules laid into one gray8 plane by
// maximum. The coverage depends only on the stroke's geometry, Size and Hardness; nothing
// reads image pixels (docs/legal-constraints-selection.md, "Selection Brush").
#include "core/selection_brush.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using patchy::Rect;
using patchy::SelectionBrushStroke;

void selection_brush_hard_tip_covers_exactly_its_disc() {
  SelectionBrushStroke stroke(200, 160, 21, 100);
  CHECK(stroke.empty());
  const auto dirty = stroke.stamp(60.0, 50.0, 60.0, 50.0);
  CHECK(!stroke.empty());
  // A 21 px tip has a 10 px radius: 21 pixels across, centered on the dab.
  CHECK((dirty == Rect{50, 40, 21, 21}));
  CHECK((stroke.painted_rect() == Rect{50, 40, 21, 21}));
  for (int y = 30; y < 72; ++y) {
    for (int x = 40; x < 82; ++x) {
      const auto dx = x - 60;
      const auto dy = y - 50;
      const auto inside = dx * dx + dy * dy <= 100;
      CHECK(stroke.coverage_at(x, y) == (inside ? 255 : 0));
    }
  }
  // Nothing outside the canvas, and nothing where the stroke never went.
  CHECK(stroke.coverage_at(-1, -1) == 0);
  CHECK(stroke.coverage_at(199, 159) == 0);
}

void selection_brush_hardness_fades_the_edge() {
  // Hardness 0: full at the center, falling all the way to the rim, never rising.
  SelectionBrushStroke soft(300, 300, 81, 0);
  (void)soft.stamp(150.0, 150.0, 150.0, 150.0);
  CHECK(soft.coverage_at(150, 150) == 255);
  int previous = 255;
  bool saw_partial = false;
  for (int offset = 0; offset <= 40; ++offset) {
    const int value = soft.coverage_at(150 + offset, 150);
    CHECK(value <= previous);
    saw_partial = saw_partial || (value > 0 && value < 255);
    previous = value;
  }
  CHECK(saw_partial);
  CHECK(soft.coverage_at(150 + 40, 150) == 0);
  CHECK(soft.coverage_at(150 + 41, 150) == 0);
  // Halfway out a fully soft tip is half selected, give or take rounding.
  CHECK(std::abs(static_cast<int>(soft.coverage_at(150 + 20, 150)) - 128) <= 2);

  // Hardness 50: the inner half is fully selected, the outer half fades.
  SelectionBrushStroke half(300, 300, 81, 50);
  (void)half.stamp(150.0, 150.0, 150.0, 150.0);
  for (int offset = 0; offset <= 20; ++offset) {
    CHECK(half.coverage_at(150 + offset, 150) == 255);
    CHECK(half.coverage_at(150, 150 - offset) == 255);
  }
  CHECK(half.coverage_at(150 + 30, 150) > 0);
  CHECK(half.coverage_at(150 + 30, 150) < 255);
  CHECK(half.coverage_at(150 + 41, 150) == 0);

  // Hardness 100 has no partly selected pixel at all.
  SelectionBrushStroke hard(300, 300, 81, 100);
  (void)hard.stamp(150.0, 150.0, 150.0, 150.0);
  for (const auto value : hard.painted_coverage()) {
    CHECK(value == 0 || value == 255);
  }
  // The same radius whatever the hardness: softness fades inward, it never grows the tip.
  CHECK(hard.coverage_at(150 + 40, 150) == 255);
  CHECK((hard.painted_rect() == soft.painted_rect()));
  CHECK(patchy::selection_brush_coverage(0.0, 81, 0) == 1.0F);
  CHECK(patchy::selection_brush_coverage(41.0 * 41.0, 81, 0) == 0.0F);
}

void selection_brush_segment_is_a_capsule_and_overlaps_do_not_compound() {
  SelectionBrushStroke stroke(400, 300, 31, 100);
  (void)stroke.stamp(40.0, 60.0, 300.0, 180.0);
  // Every pixel on the center line is covered, with no gap between the ends.
  for (int step = 0; step <= 260; ++step) {
    const auto x = 40 + step;
    const auto y = static_cast<int>(std::lround(60.0 + 120.0 * step / 260.0));
    CHECK(stroke.coverage_at(x, y) == 255);
  }
  // Round caps past both ends, nothing beyond the radius.
  CHECK(stroke.coverage_at(40 - 15, 60) == 255);
  CHECK(stroke.coverage_at(40 - 17, 60) == 0);
  CHECK(stroke.coverage_at(300 + 13, 180 + 6) == 255);
  CHECK(stroke.coverage_at(300 + 17, 180) == 0);
  // The far corners of the segment's bounding box are outside the capsule.
  CHECK(stroke.coverage_at(290, 62) == 0);
  CHECK(stroke.coverage_at(45, 190) == 0);

  // A soft stroke painted over itself is the same stroke: the plane takes the maximum.
  SelectionBrushStroke once(400, 300, 61, 20);
  (void)once.stamp(80.0, 80.0, 250.0, 200.0);
  SelectionBrushStroke twice(400, 300, 61, 20);
  (void)twice.stamp(80.0, 80.0, 250.0, 200.0);
  (void)twice.stamp(80.0, 80.0, 250.0, 200.0);
  (void)twice.stamp(250.0, 200.0, 80.0, 80.0);
  CHECK((once.painted_rect() == twice.painted_rect()));
  CHECK(once.painted_coverage() == twice.painted_coverage());

  // Two segments that meet join without a seam: the shared end is covered by both caps.
  SelectionBrushStroke joined(400, 300, 21, 100);
  (void)joined.stamp(50.0, 50.0, 150.0, 50.0);
  (void)joined.stamp(150.0, 50.0, 150.0, 150.0);
  for (int offset = -10; offset <= 10; ++offset) {
    CHECK(joined.coverage_at(150 + offset, 50) == 255);
    CHECK(joined.coverage_at(150, 50 + offset) == 255);
  }
}

void selection_brush_one_pixel_tip_draws_a_connected_line() {
  SelectionBrushStroke stroke(64, 64, 1, 100);
  (void)stroke.stamp(5.0, 5.0, 25.0, 13.0);
  int covered = 0;
  for (int x = 5; x <= 25; ++x) {
    int in_column = 0;
    for (int y = 0; y < 64; ++y) {
      in_column += stroke.coverage_at(x, y) == 255 ? 1 : 0;
    }
    CHECK(in_column >= 1);
    covered += in_column;
  }
  CHECK(covered <= 32);  // a thin line, not a band
  CHECK(stroke.coverage_at(5, 5) == 255);
  CHECK(stroke.coverage_at(25, 13) == 255);
  // A single click of a 1 px tip is one pixel.
  SelectionBrushStroke dot(64, 64, 1, 100);
  CHECK((dot.stamp(9.0, 9.0, 9.0, 9.0).empty() == false));
  const auto bytes = dot.painted_coverage();
  CHECK(std::count(bytes.begin(), bytes.end(), std::uint8_t{255}) == 1);
  CHECK(dot.coverage_at(9, 9) == 255);
}

void selection_brush_plane_follows_the_stroke_and_clips_to_the_canvas() {
  constexpr std::int32_t kWidth = 6000;
  constexpr std::int32_t kHeight = 4000;
  SelectionBrushStroke stroke(kWidth, kHeight, 41, 100);
  // A stamp that misses the canvas changes nothing and allocates nothing.
  CHECK(stroke.stamp(-500.0, -500.0, -400.0, -450.0).empty());
  CHECK(stroke.empty());
  CHECK(stroke.plane_rect().empty());

  (void)stroke.stamp(100.0, 100.0, 180.0, 120.0);
  const auto first_plane = stroke.plane_rect();
  const auto plane_area = static_cast<std::int64_t>(first_plane.width) * first_plane.height;
  // The plane holds the stroke and some room to grow, never the canvas.
  CHECK(plane_area < static_cast<std::int64_t>(kWidth) * kHeight / 20);
  CHECK(first_plane.x >= 0 && first_plane.y >= 0);
  CHECK(first_plane.x + first_plane.width <= kWidth && first_plane.y + first_plane.height <= kHeight);

  // Growing keeps what was painted, wherever the stroke goes next.
  (void)stroke.stamp(180.0, 120.0, 3000.0, 2500.0);
  (void)stroke.stamp(3000.0, 2500.0, 40.0, 3900.0);
  CHECK(stroke.coverage_at(100, 100) == 255);
  CHECK(stroke.coverage_at(180, 120) == 255);
  CHECK(stroke.coverage_at(3000, 2500) == 255);
  CHECK(stroke.coverage_at(40, 3900) == 255);
  CHECK(stroke.coverage_at(5000, 200) == 0);
  const auto painted = stroke.painted_rect();
  CHECK(painted.x >= stroke.plane_rect().x && painted.y >= stroke.plane_rect().y);
  CHECK(painted.x + painted.width <= stroke.plane_rect().x + stroke.plane_rect().width);
  CHECK(painted.y + painted.height <= stroke.plane_rect().y + stroke.plane_rect().height);
  CHECK(stroke.painted_coverage().size() == static_cast<std::size_t>(painted.width) * static_cast<std::size_t>(painted.height));
  CHECK(stroke.plane_row(painted.y).size() == static_cast<std::size_t>(stroke.plane_rect().width));
  CHECK(stroke.plane_row(-1).empty());

  // A dab over the canvas corner is clipped to the canvas.
  SelectionBrushStroke corner(300, 200, 41, 100);
  const auto dirty = corner.stamp(295.0, 195.0, 295.0, 195.0);
  CHECK((dirty == Rect{275, 175, 25, 25}));
  CHECK(corner.coverage_at(299, 199) == 255);
  CHECK(corner.coverage_at(300, 199) == 0);
}

void selection_brush_size_and_hardness_are_clamped() {
  SelectionBrushStroke tiny(100, 100, -5, 250);
  CHECK(tiny.diameter() == patchy::kMinSelectionBrushSize);
  CHECK(tiny.hardness() == 100);
  SelectionBrushStroke huge(100, 100, 100000, -3);
  CHECK(huge.diameter() == patchy::kMaxSelectionBrushSize);
  CHECK(huge.hardness() == 0);
  // The largest tip over a small canvas covers all of it and nothing else is touched.
  (void)huge.stamp(50.0, 50.0, 50.0, 50.0);
  CHECK((huge.painted_rect() == Rect{0, 0, 100, 100}));
  CHECK((huge.plane_rect() == Rect{0, 0, 100, 100}));
}

}  // namespace

std::vector<patchy::test::TestCase> selection_brush_tests() {
  return {
      {"selection_brush_hard_tip_covers_exactly_its_disc", selection_brush_hard_tip_covers_exactly_its_disc},
      {"selection_brush_hardness_fades_the_edge", selection_brush_hardness_fades_the_edge},
      {"selection_brush_segment_is_a_capsule_and_overlaps_do_not_compound",
       selection_brush_segment_is_a_capsule_and_overlaps_do_not_compound},
      {"selection_brush_one_pixel_tip_draws_a_connected_line", selection_brush_one_pixel_tip_draws_a_connected_line},
      {"selection_brush_plane_follows_the_stroke_and_clips_to_the_canvas",
       selection_brush_plane_follows_the_stroke_and_clips_to_the_canvas},
      {"selection_brush_size_and_hardness_are_clamped", selection_brush_size_and_hardness_are_clamped},
  };
}
