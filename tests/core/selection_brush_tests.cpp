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
#include <iterator>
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

// The row-run stamp against the pixel-by-pixel reference (GitHub issue 823): the same plane,
// byte for byte, after every segment of random strokes, and changed spans that name exactly
// the first and the last pixel each row raised.
void selection_brush_stamp_matches_reference() {
  std::uint64_t state = 0x823ULL;
  const auto next = [&state]() {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  const auto pick = [&next](int low, int high) {
    return low + static_cast<int>(next() % static_cast<std::uint64_t>(high - low + 1));
  };
  constexpr int kWidth = 300;
  constexpr int kHeight = 220;
  const int diameters[] = {1, 2, 3, 7, 21, 64, 121, 240};
  const int hardnesses[] = {0, 25, 50, 88, 100};
  const int opacities[] = {100, 75, 37, 1, 0};
  int strokes = 0;
  int changed_rows = 0;
  for (const int diameter : diameters) {
    for (const int hardness : hardnesses) {
      const int opacity = opacities[static_cast<std::size_t>(strokes) % std::size(opacities)];
      const bool whole_pixels = strokes % 3 != 2;  // the canvas sends whole pixels; fractions must hold too
      ++strokes;
      SelectionBrushStroke fast(kWidth, kHeight, diameter, hardness, opacity);
      SelectionBrushStroke reference(kWidth, kHeight, diameter, hardness, opacity);
      const auto coordinate = [&](int low, int high) {
        const auto whole = static_cast<double>(pick(low, high));
        return whole_pixels ? whole : whole + static_cast<double>(pick(0, 7)) / 8.0;
      };
      auto x = coordinate(-40, kWidth + 40);
      auto y = coordinate(-40, kHeight + 40);
      for (int segment = 0; segment < 14; ++segment) {
        auto to_x = x;
        auto to_y = y;
        switch (pick(0, 5)) {
          case 0:  // a dab
            break;
          case 1:  // level
            to_x = coordinate(-40, kWidth + 40);
            break;
          case 2:  // upright
            to_y = coordinate(-40, kHeight + 40);
            break;
          case 3:  // a short step, mostly over what the stroke has
            to_x = x + static_cast<double>(pick(-6, 6));
            to_y = y + static_cast<double>(pick(-6, 6));
            break;
          default:
            to_x = coordinate(-40, kWidth + 40);
            to_y = coordinate(-40, kHeight + 40);
            break;
        }
        std::vector<std::uint8_t> before(static_cast<std::size_t>(kWidth) * kHeight);
        for (int row = 0; row < kHeight; ++row) {
          for (int column = 0; column < kWidth; ++column) {
            before[static_cast<std::size_t>(row) * kWidth + static_cast<std::size_t>(column)] =
                fast.coverage_at(column, row);
          }
        }
        const auto fast_box = fast.stamp(x, y, to_x, to_y);
        const auto reference_box = reference.stamp_reference(x, y, to_x, to_y);
        CHECK((fast_box == reference_box));
        CHECK((fast.painted_rect() == reference.painted_rect()));
        CHECK((fast.plane_rect() == reference.plane_rect()));
        bool same = true;
        std::size_t span_index = 0;
        const auto spans = fast.changed_spans();
        Rect changed{};
        for (int row = 0; row < kHeight; ++row) {
          int first = -1;
          int last = -1;
          for (int column = 0; column < kWidth; ++column) {
            const auto value = fast.coverage_at(column, row);
            same = same && value == reference.coverage_at(column, row);
            if (value != before[static_cast<std::size_t>(row) * kWidth + static_cast<std::size_t>(column)]) {
              first = first < 0 ? column : first;
              last = column;
            }
          }
          if (first < 0) {
            continue;
          }
          ++changed_rows;
          const bool listed = span_index < spans.size() && spans[span_index].y == row &&
                              spans[span_index].left == first && spans[span_index].right == last + 1;
          CHECK(listed);
          ++span_index;
          changed = patchy::unite_rect(changed, Rect{first, row, last - first + 1, 1});
        }
        CHECK(same);
        CHECK(span_index == spans.size());
        CHECK((fast.changed_rect() == changed));
        x = to_x;
        y = to_y;
      }
    }
  }
  CHECK(strokes == 40);
  CHECK(changed_rows > 2000);

  // Long segments (past the length a continued segment may skip behind its start) between
  // short ones, back and forth over the same ground.
  SelectionBrushStroke fast(2600, 160, 64, 70);
  SelectionBrushStroke reference(2600, 160, 64, 70);
  const double path[][2] = {{40, 80},   {1400, 90}, {1410, 60}, {2500, 70}, {2500, 70}, {1300, 100},
                            {1290, 100}, {100, 40},  {100, 41},  {1200, 41}, {1180, 60}, {1180, 60}};
  for (std::size_t index = 1; index < std::size(path); ++index) {
    (void)fast.stamp(path[index - 1][0], path[index - 1][1], path[index][0], path[index][1]);
    (void)reference.stamp_reference(path[index - 1][0], path[index - 1][1], path[index][0], path[index][1]);
    bool same = fast.plane_rect() == reference.plane_rect();
    for (int row = 0; same && row < 160; ++row) {
      for (int column = 0; column < 2600; ++column) {
        same = same && fast.coverage_at(column, row) == reference.coverage_at(column, row);
      }
    }
    CHECK(same);
  }
}

// Large soft tips on whole pixels (local-082: Hardness 25% lagged): the pixels nearest an end
// of a segment read the tip's value from a table of whole squared distances. Strokes of the
// sizes a user paints with, with short steps, long ones, dabs and turns back over painted
// ground, at several opacities, must leave the reference's plane byte for byte after every
// segment, also where a segment runs off the canvas.
void selection_brush_large_soft_tips_match_reference() {
  std::uint64_t state = 0x82ULL;
  const auto next = [&state]() {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  const auto pick = [&next](int low, int high) {
    return low + static_cast<int>(next() % static_cast<std::uint64_t>(high - low + 1));
  };
  constexpr int kWidth = 1500;
  constexpr int kHeight = 1100;
  struct Tip {
    int diameter;
    int hardness;
    int opacity;
  };
  const Tip tips[] = {{763, 25, 100}, {400, 25, 100}, {400, 0, 60}, {1024, 25, 100},
                      {299, 50, 100}, {763, 88, 33},  {400, 100, 100}};
  std::size_t compared = 0;
  for (const auto& tip : tips) {
    SelectionBrushStroke fast(kWidth, kHeight, tip.diameter, tip.hardness, tip.opacity);
    SelectionBrushStroke reference(kWidth, kHeight, tip.diameter, tip.hardness, tip.opacity);
    auto x = static_cast<double>(pick(200, kWidth - 200));
    auto y = static_cast<double>(pick(200, kHeight - 200));
    for (int segment = 0; segment < 9; ++segment) {
      auto to_x = x;
      auto to_y = y;
      switch (segment == 0 ? 0 : pick(1, 6)) {
        case 0:  // the press: a dab
          break;
        case 1:  // a slow drag's step
          to_x = x + static_cast<double>(pick(-9, 9));
          to_y = y + static_cast<double>(pick(-9, 9));
          break;
        case 2:  // level and upright steps
          to_x = x + static_cast<double>(pick(-160, 160));
          break;
        case 3:
          to_y = y + static_cast<double>(pick(-160, 160));
          break;
        case 4:  // a jump across the canvas and past its edge
          to_x = static_cast<double>(pick(-300, kWidth + 300));
          to_y = static_cast<double>(pick(-300, kHeight + 300));
          break;
        default:  // a fast drag's step
          to_x = x + static_cast<double>(pick(-150, 150));
          to_y = y + static_cast<double>(pick(-150, 150));
          break;
      }
      const auto fast_box = fast.stamp(x, y, to_x, to_y);
      const auto reference_box = reference.stamp_reference(x, y, to_x, to_y);
      CHECK((fast_box == reference_box));
      CHECK((fast.plane_rect() == reference.plane_rect()));
      CHECK((fast.painted_rect() == reference.painted_rect()));
      bool same = fast.plane_rect() == reference.plane_rect();
      const auto plane = fast.plane_rect();
      for (int row = plane.y; same && row < plane.y + plane.height; ++row) {
        const auto fast_row = fast.plane_row(row);
        const auto reference_row = reference.plane_row(row);
        same = std::equal(fast_row.begin(), fast_row.end(), reference_row.begin(), reference_row.end());
        compared += fast_row.size();
      }
      CHECK(same);
      // Everything the stamp raised lies in the rect it reports.
      const auto changed = fast.changed_rect();
      for (const auto& span : fast.changed_spans()) {
        CHECK(span.left < span.right);
        CHECK(span.y >= changed.y && span.y < changed.y + changed.height);
        CHECK(span.left >= changed.x && span.right <= changed.x + changed.width);
      }
      x = to_x;
      y = to_y;
    }
  }
  CHECK(compared > 10'000'000U);

  // Far off the canvas the whole-pixel form is not used; the capsule that reaches back in
  // still matches.
  SelectionBrushStroke fast(600, 400, 300, 25);
  SelectionBrushStroke reference(600, 400, 300, 25);
  const double path[][2] = {{300, 200}, {40'000'000, 200}, {40'000'000, 260}, {280, 250}, {281, 251}};
  for (std::size_t index = 1; index < std::size(path); ++index) {
    (void)fast.stamp(path[index - 1][0], path[index - 1][1], path[index][0], path[index][1]);
    (void)reference.stamp_reference(path[index - 1][0], path[index - 1][1], path[index][0], path[index][1]);
    bool same = fast.plane_rect() == reference.plane_rect();
    const auto plane = fast.plane_rect();
    for (int row = plane.y; same && row < plane.y + plane.height; ++row) {
      const auto fast_row = fast.plane_row(row);
      const auto reference_row = reference.plane_row(row);
      same = std::equal(fast_row.begin(), fast_row.end(), reference_row.begin(), reference_row.end());
    }
    CHECK(same);
  }
}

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
      {"selection_brush_stamp_matches_reference", selection_brush_stamp_matches_reference},
      {"selection_brush_large_soft_tips_match_reference", selection_brush_large_soft_tips_match_reference},
  };
}
