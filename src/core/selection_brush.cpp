#include "core/selection_brush.hpp"

#include "core/pixel_tools.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace patchy {

namespace {

// The plane grows in steps of this many pixels a side at least, so a long stroke reallocates
// a handful of times instead of once per segment.
constexpr std::int32_t kMinPlaneGrowth = 256;

[[nodiscard]] int tip_radius(int diameter) noexcept {
  return std::clamp(diameter, kMinSelectionBrushSize, kMaxSelectionBrushSize) / 2;
}

}  // namespace

float selection_brush_coverage(double distance_squared, int diameter, int hardness) noexcept {
  const auto radius = tip_radius(diameter);
  if (radius <= 0) {
    // A 1 px tip: the pixels within half a pixel of the line, so a diagonal stays connected.
    return distance_squared <= 0.25 ? 1.0F : 0.0F;
  }
  return brush_coverage(distance_squared, radius, 100 - std::clamp(hardness, 0, 100));
}

SelectionBrushStroke::SelectionBrushStroke(std::int32_t canvas_width, std::int32_t canvas_height, int diameter,
                                           int hardness, int opacity)
    : canvas_width_(std::max(0, canvas_width)),
      canvas_height_(std::max(0, canvas_height)),
      diameter_(std::clamp(diameter, kMinSelectionBrushSize, kMaxSelectionBrushSize)),
      hardness_(std::clamp(hardness, 0, 100)),
      opacity_(std::clamp(opacity, 0, 100)) {}

void SelectionBrushStroke::grow_plane(const Rect& needed) {
  if (!plane_.empty() && needed.x >= plane_.x && needed.y >= plane_.y &&
      needed.x + needed.width <= plane_.x + plane_.width && needed.y + needed.height <= plane_.y + plane_.height) {
    return;
  }
  // Room past what is needed, on every side the plane grows toward, so the next segments
  // of the same stroke usually fit.
  auto target = unite_rect(plane_, needed);
  const auto margin_x = std::max(kMinPlaneGrowth, target.width / 2);
  const auto margin_y = std::max(kMinPlaneGrowth, target.height / 2);
  Rect padded = target;
  if (plane_.empty() || needed.x < plane_.x) {
    padded.x -= margin_x;
    padded.width += margin_x;
  }
  if (plane_.empty() || needed.x + needed.width > plane_.x + plane_.width) {
    padded.width += margin_x;
  }
  if (plane_.empty() || needed.y < plane_.y) {
    padded.y -= margin_y;
    padded.height += margin_y;
  }
  if (plane_.empty() || needed.y + needed.height > plane_.y + plane_.height) {
    padded.height += margin_y;
  }
  target = intersect_rect(padded, Rect{0, 0, canvas_width_, canvas_height_});

  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(target.width) * static_cast<std::size_t>(target.height), 0);
  if (!plane_.empty()) {
    for (std::int32_t row = 0; row < plane_.height; ++row) {
      std::memcpy(bytes.data() +
                      static_cast<std::size_t>(plane_.y - target.y + row) * static_cast<std::size_t>(target.width) +
                      static_cast<std::size_t>(plane_.x - target.x),
                  bytes_.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(plane_.width),
                  static_cast<std::size_t>(plane_.width));
    }
  }
  bytes_ = std::move(bytes);
  plane_ = target;
}

namespace {

// The first and the last index in [0, count) whose byte is below `level`, or count when
// every byte has reached it. Whole words at once where the level is 255.
[[nodiscard]] std::size_t first_below(const std::uint8_t* bytes, std::size_t count, std::uint8_t level) noexcept {
  std::size_t index = 0;
  if (level == 255) {
    for (; index + 8 <= count; index += 8) {
      std::uint64_t word = 0;
      std::memcpy(&word, bytes + index, sizeof(word));
      if (word != ~std::uint64_t{0}) {
        break;
      }
    }
  }
  for (; index < count; ++index) {
    if (bytes[index] < level) {
      return index;
    }
  }
  return count;
}

[[nodiscard]] std::size_t last_below(const std::uint8_t* bytes, std::size_t count, std::uint8_t level) noexcept {
  std::size_t index = count;
  if (level == 255) {
    for (; index >= 8; index -= 8) {
      std::uint64_t word = 0;
      std::memcpy(&word, bytes + index - 8, sizeof(word));
      if (word != ~std::uint64_t{0}) {
        break;
      }
    }
  }
  for (; index > 0; --index) {
    if (bytes[index - 1] < level) {
      return index - 1;
    }
  }
  return count;
}

}  // namespace

namespace {

// What a tip holds fixed: the math of brush_coverage and of the reference's rounding with the
// per-stroke terms taken out of the loop.
struct TipShape {
  int tip{0};  // radius in whole pixels; 0 is the 1 px tip
  int softness{0};
  double radius_squared{0.0};
  double edge_width{1.0};
  double inner_radius{0.0};

  TipShape(int diameter, int hardness)
      : tip(tip_radius(diameter)),
        softness(100 - hardness),
        radius_squared(static_cast<double>(tip) * static_cast<double>(tip)),
        edge_width(std::max(1.0, static_cast<double>(tip) * static_cast<double>(softness) / 100.0)),
        inner_radius(std::max(0.0, static_cast<double>(tip) - edge_width)) {}

  // The tip's coverage 0..255 (before the stroke's opacity) at a squared distance. Rounding:
  // coverage * 255 is a float in [0, 255], and adding one half to it is exact in a double, so
  // the truncated sum is lround's result. A 1 px tip has its own rule.
  [[nodiscard]] std::uint8_t value(double distance_squared) const noexcept {
    if (tip <= 0) {
      return distance_squared <= 0.25 ? std::uint8_t{255} : std::uint8_t{0};
    }
    if (distance_squared > radius_squared) {
      return 0;
    }
    if (softness <= 0) {
      return 255;
    }
    const auto distance = std::sqrt(distance_squared);
    if (distance <= inner_radius) {
      return 255;
    }
    const auto t = std::clamp((distance - inner_radius) / edge_width, 0.0, 1.0);
    const auto smooth = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    const auto coverage = static_cast<float>(1.0 - smooth);
    if (coverage <= 0.0F) {
      return 0;
    }
    return static_cast<std::uint8_t>(
        std::clamp(static_cast<long>(static_cast<double>(coverage * 255.0F) + 0.5), 0L, 255L));
  }
};

// TipShape::value for every whole squared distance 0..tip * tip: entry k is value(k), computed
// by that function, so a lookup is its result and not an approximation of it. The last table
// is kept: the next stroke usually has the same tip.
[[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> tip_value_table(const TipShape& shape) {
  struct Cached {
    int tip{-1};
    int softness{-1};
    std::shared_ptr<const std::vector<std::uint8_t>> values;
  };
  static std::mutex mutex;
  static Cached cached;
  const std::lock_guard<std::mutex> lock(mutex);
  if (cached.tip != shape.tip || cached.softness != shape.softness || cached.values == nullptr) {
    const auto count = static_cast<std::size_t>(shape.tip) * static_cast<std::size_t>(shape.tip) + 1U;
    auto values = std::make_shared<std::vector<std::uint8_t>>(count);
    for (std::size_t index = 0; index < count; ++index) {
      (*values)[index] = shape.value(static_cast<double>(index));
    }
    cached = Cached{shape.tip, shape.softness, std::move(values)};
  }
  return cached.values;
}

}  // namespace

// The capsule, row by row. A pixel's coverage falls with its distance to the segment, and
// along a row that distance grows on both sides of the column nearest the segment (the
// distance to a convex shape is convex). So each row has one run of full coverage with a
// fading band on either side, and four binary searches over the same per-pixel coverage
// stamp_reference() computes find where the runs end: the full run is filled, only the bands
// are computed pixel by pixel, and pixels the stroke already covered that far are skipped.
//
// A segment that starts where the last one ended also skips the pixels behind its start (the
// ones nearest the start point itself): the last stamp laid the whole tip there. For such a
// pixel that stamp measured the same distance when its own nearest point was that end (whole
// coordinates make the two sums the same doubles), and a distance shorter by at least
// 1 / length squared when it was not, far more than the rounding of a segment within
// kMaxSkipLength; a shorter distance never has less coverage. So the plane already holds at
// least what this stamp would write there.
//
// On whole pixels (what the canvas sends) the pixels nearest an end of the segment are a whole
// squared distance from it, and the reference computes exactly that number: its `along` is 0
// or 1 there, so its two differences are whole and their squares add without rounding. Those
// pixels read the tip's value from a table of every whole squared distance (tip_value_table),
// which holds what the same function returns for the same number. A soft tip's fading band is
// mostly such pixels: the half ring ahead of the segment's end. Only the pixels beside the
// segment itself (0 < along < 1) keep the per-pixel square root.
//
// The result is the reference's, byte for byte.
Rect SelectionBrushStroke::stamp(double from_x, double from_y, double to_x, double to_y) {
  changed_spans_.clear();
  changed_ = {};
  constexpr double kMaxSkipLength = 1024.0;
  const auto whole = [](double value) { return value == std::floor(value); };
  const auto whole_pixels = whole(from_x) && whole(from_y) && whole(to_x) && whole(to_y);
  const auto skip_behind_start = tip_laid_ && whole_pixels && from_x == tip_x_ && from_y == tip_y_;
  // Whatever this call does to the plane, the next segment may rely on the tip at `to` only
  // when this one is short and on whole pixels (set before the early return: a stamp that
  // misses the canvas lays nothing a later one could need there either).
  tip_laid_ = whole_pixels && std::abs(to_x - from_x) <= kMaxSkipLength && std::abs(to_y - from_y) <= kMaxSkipLength;
  tip_x_ = to_x;
  tip_y_ = to_y;
  const auto radius = static_cast<double>(tip_radius(diameter_));
  // A 1 px tip reaches half a pixel; every other tip reaches its radius.
  const auto reach = radius > 0.0 ? radius : 0.5;
  const auto left = static_cast<std::int32_t>(std::floor(std::min(from_x, to_x) - reach));
  const auto top = static_cast<std::int32_t>(std::floor(std::min(from_y, to_y) - reach));
  const auto right = static_cast<std::int32_t>(std::ceil(std::max(from_x, to_x) + reach)) + 1;
  const auto bottom = static_cast<std::int32_t>(std::ceil(std::max(from_y, to_y) + reach)) + 1;
  const auto box = intersect_rect(Rect{left, top, right - left, bottom - top}, Rect{0, 0, canvas_width_, canvas_height_});
  if (box.empty()) {
    return {};
  }
  grow_plane(box);

  const auto dx = to_x - from_x;
  const auto dy = to_y - from_y;
  const auto length_squared = dx * dx + dy * dy;
  const auto is_dab = length_squared <= std::numeric_limits<double>::epsilon();
  const auto sloped = !is_dab && std::abs(dy) > std::numeric_limits<double>::epsilon();
  const TipShape shape(diameter_, hardness_);
  // The whole-pixel form of the segment, for the pixels nearest one of its ends (see above).
  // The limit keeps every product below far inside 64 bits and every sum exact in a double.
  constexpr double kMaxTableCoordinate = 16'777'216.0;
  const auto use_table = whole_pixels && shape.tip > 0 && std::abs(from_x) <= kMaxTableCoordinate &&
                         std::abs(from_y) <= kMaxTableCoordinate && std::abs(to_x) <= kMaxTableCoordinate &&
                         std::abs(to_y) <= kMaxTableCoordinate;
  const auto tip_values = use_table ? tip_value_table(shape) : nullptr;
  const auto* const table = use_table ? tip_values->data() : nullptr;
  const auto table_limit = static_cast<std::int64_t>(shape.tip) * static_cast<std::int64_t>(shape.tip);
  const auto from_xi = use_table ? static_cast<std::int64_t>(from_x) : 0;
  const auto from_yi = use_table ? static_cast<std::int64_t>(from_y) : 0;
  const auto to_xi = use_table ? static_cast<std::int64_t>(to_x) : 0;
  const auto to_yi = use_table ? static_cast<std::int64_t>(to_y) : 0;
  const auto dxi = to_xi - from_xi;
  const auto dyi = to_yi - from_yi;
  const auto length_squared_i = dxi * dxi + dyi * dyi;
  const auto table_value = [table, table_limit](std::int64_t distance_squared) -> std::uint8_t {
    return distance_squared <= table_limit ? table[distance_squared] : std::uint8_t{0};
  };
  // Beside the segment itself, and everywhere without the table: the reference's own math.
  const auto value_beside = [&](std::int32_t x, std::int32_t y) -> std::uint8_t {
    const auto along =
        is_dab ? 0.0
               : std::clamp(((static_cast<double>(x) - from_x) * dx + (static_cast<double>(y) - from_y) * dy) /
                                length_squared,
                            0.0, 1.0);
    const auto distance_x = static_cast<double>(x) - (from_x + dx * along);
    const auto distance_y = static_cast<double>(y) - (from_y + dy * along);
    return shape.value(distance_x * distance_x + distance_y * distance_y);
  };
  const auto value_at = [&](std::int32_t x, std::int32_t y) -> std::uint8_t {
    if (use_table) {
      const auto start_x = static_cast<std::int64_t>(x) - from_xi;
      const auto start_y = static_cast<std::int64_t>(y) - from_yi;
      const auto along = start_x * dxi + start_y * dyi;  // the reference's quotient times length squared
      if (along <= 0) {
        return table_value(start_x * start_x + start_y * start_y);
      }
      if (along >= length_squared_i) {
        const auto end_x = static_cast<std::int64_t>(x) - to_xi;
        const auto end_y = static_cast<std::int64_t>(y) - to_yi;
        return table_value(end_x * end_x + end_y * end_y);
      }
    }
    return value_beside(x, y);
  };
  // Behind the start: the pixels whose nearest point of the segment is its start (the
  // quotient the coverage clamps to 0 has this numerator's sign).
  const auto behind_start = [&](std::int32_t x, std::int32_t y) {
    return (static_cast<double>(x) - from_x) * dx + (static_cast<double>(y) - from_y) * dy <= 0.0;
  };
  const auto strength_of = [this](std::uint8_t value) {
    return static_cast<std::uint8_t>((value * opacity_ + 50) / 100);
  };
  const auto full_strength = strength_of(255);
  std::uint8_t strengths[256];
  for (int value = 0; value < 256; ++value) {
    strengths[value] = strength_of(static_cast<std::uint8_t>(value));
  }
  std::int32_t changed_left = std::numeric_limits<std::int32_t>::max();
  std::int32_t changed_right = std::numeric_limits<std::int32_t>::min();
  std::int32_t changed_top = std::numeric_limits<std::int32_t>::max();
  std::int32_t changed_bottom = std::numeric_limits<std::int32_t>::min();
  for (std::int32_t y = box.y; y < box.y + box.height; ++y) {
    // The columns the capsule can reach on this row: the part of the segment within `reach`
    // rows of it, widened by `reach`.
    auto row_left = box.x;
    auto row_right = box.x + box.width;  // exclusive
    if (sloped) {
      auto t0 = (static_cast<double>(y) - reach - from_y) / dy;
      auto t1 = (static_cast<double>(y) + reach - from_y) / dy;
      if (t0 > t1) {
        std::swap(t0, t1);
      }
      t0 = std::clamp(t0, 0.0, 1.0);
      t1 = std::clamp(t1, 0.0, 1.0);
      const auto x0 = from_x + dx * t0;
      const auto x1 = from_x + dx * t1;
      row_left = std::max(row_left, static_cast<std::int32_t>(std::floor(std::min(x0, x1) - reach)));
      row_right = std::min(row_right, static_cast<std::int32_t>(std::ceil(std::max(x0, x1) + reach)) + 1);
    }
    if (row_left >= row_right) {
      continue;
    }
    // The column nearest the segment: under the point of the segment whose row is nearest
    // this one (any column over a level segment). Of the two whole columns around it, the
    // one with more coverage.
    const auto nearest_x =
        is_dab ? from_x
               : sloped ? from_x + dx * std::clamp((static_cast<double>(y) - from_y) / dy, 0.0, 1.0)
                        : (from_x + to_x) / 2.0;
    const auto clamp_column = [&](double x) {
      return static_cast<std::int32_t>(
          std::clamp(x, static_cast<double>(row_left), static_cast<double>(row_right - 1)));
    };
    auto peak_x = clamp_column(std::floor(nearest_x));
    auto peak = value_at(peak_x, y);
    if (const auto other_x = clamp_column(std::ceil(nearest_x)); other_x != peak_x) {
      if (const auto other = value_at(other_x, y); other > peak) {
        peak_x = other_x;
        peak = other;
      }
    }
    if (strength_of(peak) == 0) {
      continue;
    }
    // The first and the last column of the run around peak_x whose coverage reaches `level`.
    const auto run_start = [&](std::int32_t low, std::uint8_t level) {
      auto high = peak_x;
      while (low < high) {
        const auto middle = low + (high - low) / 2;
        if (value_at(middle, y) >= level) {
          high = middle;
        } else {
          low = middle + 1;
        }
      }
      return low;
    };
    const auto run_end = [&](std::int32_t high, std::uint8_t level) {
      auto low = peak_x;
      while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (value_at(middle, y) >= level) {
          low = middle;
        } else {
          high = middle - 1;
        }
      }
      return low;
    };
    const auto covered_left = run_start(row_left, 1);
    const auto covered_right = run_end(row_right - 1, 1);
    // Columns of full coverage: [full_left, full_right], or none (full_left past full_right).
    auto full_left = covered_right + 1;
    auto full_right = covered_right;
    if (peak == 255) {
      full_left = run_start(covered_left, 255);
      full_right = run_end(covered_right, 255);
    }
    // Indexed by canvas column.
    auto* const row = bytes_.data() + static_cast<std::size_t>(y - plane_.y) * static_cast<std::size_t>(plane_.width) -
                      static_cast<std::ptrdiff_t>(plane_.x);
    auto span_left = std::numeric_limits<std::int32_t>::max();
    auto span_right = std::numeric_limits<std::int32_t>::min();
    const auto band = [&](std::int32_t first, std::int32_t last) {
      if (use_table) {
        // Along the row the pixels nearest the start, beside the segment and nearest the end
        // each form one run (`along` is linear in x), so the branches below hold for long.
        const auto start_y = static_cast<std::int64_t>(y) - from_yi;
        const auto end_y = static_cast<std::int64_t>(y) - to_yi;
        const auto start_y_squared = start_y * start_y;
        const auto end_y_squared = end_y * end_y;
        auto along = (static_cast<std::int64_t>(first) - from_xi) * dxi + start_y * dyi;
        for (std::int32_t x = first; x <= last; ++x, along += dxi) {
          if (row[x] >= full_strength) {
            continue;  // already as covered as this stroke can make it: a maximum cannot change it
          }
          std::uint8_t value = 0;
          if (along <= 0) {
            if (skip_behind_start) {
              continue;  // the last stamp laid the tip here
            }
            const auto start_x = static_cast<std::int64_t>(x) - from_xi;
            value = table_value(start_x * start_x + start_y_squared);
          } else if (along >= length_squared_i) {
            const auto end_x = static_cast<std::int64_t>(x) - to_xi;
            value = table_value(end_x * end_x + end_y_squared);
          } else {
            value = value_beside(x, y);
          }
          const auto strength = strengths[value];
          if (strength > row[x]) {
            row[x] = strength;
            span_left = std::min(span_left, x);
            span_right = std::max(span_right, x);
          }
        }
        return;
      }
      for (std::int32_t x = first; x <= last; ++x) {
        if (row[x] >= full_strength) {
          continue;  // already as covered as this stroke can make it: a maximum cannot change it
        }
        if (skip_behind_start && (is_dab || behind_start(x, y))) {
          continue;  // the last stamp laid the tip here
        }
        const auto strength = strength_of(value_at(x, y));
        if (strength > row[x]) {
          row[x] = strength;
          span_left = std::min(span_left, x);
          span_right = std::max(span_right, x);
        }
      }
    };
    band(covered_left, std::min(full_left - 1, covered_right));
    if (full_left <= full_right) {
      const auto count = static_cast<std::size_t>(full_right - full_left + 1);
      if (const auto first = first_below(row + full_left, count, full_strength); first < count) {
        const auto last = last_below(row + full_left, count, full_strength);
        if (full_strength == 255) {
          std::memset(row + full_left + first, 255, last - first + 1);
        } else {
          for (auto index = first; index <= last; ++index) {
            row[full_left + index] = std::max(row[full_left + index], full_strength);
          }
        }
        span_left = std::min(span_left, full_left + static_cast<std::int32_t>(first));
        span_right = std::max(span_right, full_left + static_cast<std::int32_t>(last));
      }
      band(full_right + 1, covered_right);
    }
    if (span_left <= span_right) {
      changed_spans_.push_back(SelectionBrushSpan{y, span_left, span_right + 1});
      changed_left = std::min(changed_left, span_left);
      changed_right = std::max(changed_right, span_right);
      changed_top = std::min(changed_top, y);
      changed_bottom = y;
    }
  }
  if (!changed_spans_.empty()) {
    changed_ = Rect{changed_left, changed_top, changed_right - changed_left + 1, changed_bottom - changed_top + 1};
  }
  painted_ = unite_rect(painted_, box);
  return box;
}

Rect SelectionBrushStroke::stamp_reference(double from_x, double from_y, double to_x, double to_y) {
  tip_laid_ = false;
  changed_spans_.clear();
  changed_ = {};
  const auto radius = static_cast<double>(tip_radius(diameter_));
  // A 1 px tip reaches half a pixel; every other tip reaches its radius.
  const auto reach = radius > 0.0 ? radius : 0.5;
  const auto left = static_cast<std::int32_t>(std::floor(std::min(from_x, to_x) - reach));
  const auto top = static_cast<std::int32_t>(std::floor(std::min(from_y, to_y) - reach));
  const auto right = static_cast<std::int32_t>(std::ceil(std::max(from_x, to_x) + reach)) + 1;
  const auto bottom = static_cast<std::int32_t>(std::ceil(std::max(from_y, to_y) + reach)) + 1;
  const auto box = intersect_rect(Rect{left, top, right - left, bottom - top}, Rect{0, 0, canvas_width_, canvas_height_});
  if (box.empty()) {
    return {};
  }
  grow_plane(box);

  const auto dx = to_x - from_x;
  const auto dy = to_y - from_y;
  const auto length_squared = dx * dx + dy * dy;
  const auto is_dab = length_squared <= std::numeric_limits<double>::epsilon();
  for (std::int32_t y = box.y; y < box.y + box.height; ++y) {
    // The columns the capsule can reach on this row: the part of the segment within `reach`
    // rows of it, widened by `reach`.
    auto row_left = box.x;
    auto row_right = box.x + box.width;  // exclusive
    if (!is_dab && std::abs(dy) > std::numeric_limits<double>::epsilon()) {
      auto t0 = (static_cast<double>(y) - reach - from_y) / dy;
      auto t1 = (static_cast<double>(y) + reach - from_y) / dy;
      if (t0 > t1) {
        std::swap(t0, t1);
      }
      t0 = std::clamp(t0, 0.0, 1.0);
      t1 = std::clamp(t1, 0.0, 1.0);
      const auto x0 = from_x + dx * t0;
      const auto x1 = from_x + dx * t1;
      row_left = std::max(row_left, static_cast<std::int32_t>(std::floor(std::min(x0, x1) - reach)));
      row_right = std::min(row_right, static_cast<std::int32_t>(std::ceil(std::max(x0, x1) + reach)) + 1);
    }
    if (row_left >= row_right) {
      continue;
    }
    auto* row = bytes_.data() + static_cast<std::size_t>(y - plane_.y) * static_cast<std::size_t>(plane_.width) +
                static_cast<std::size_t>(row_left - plane_.x);
    for (std::int32_t x = row_left; x < row_right; ++x, ++row) {
      if (*row == 255) {
        continue;  // already fully covered: a maximum cannot change it
      }
      const auto along =
          is_dab ? 0.0
                 : std::clamp(((static_cast<double>(x) - from_x) * dx + (static_cast<double>(y) - from_y) * dy) /
                                  length_squared,
                              0.0, 1.0);
      const auto distance_x = static_cast<double>(x) - (from_x + dx * along);
      const auto distance_y = static_cast<double>(y) - (from_y + dy * along);
      const auto coverage =
          selection_brush_coverage(distance_x * distance_x + distance_y * distance_y, diameter_, hardness_);
      if (coverage <= 0.0F) {
        continue;
      }
      const auto value = static_cast<std::uint8_t>(std::clamp(std::lround(coverage * 255.0F), 0L, 255L));
      const auto strength = static_cast<std::uint8_t>((value * opacity_ + 50) / 100);
      *row = std::max(*row, strength);
    }
  }
  painted_ = unite_rect(painted_, box);
  return box;
}

std::uint8_t SelectionBrushStroke::coverage_at(std::int32_t x, std::int32_t y) const noexcept {
  if (!plane_.contains(x, y)) {
    return 0;
  }
  return bytes_[static_cast<std::size_t>(y - plane_.y) * static_cast<std::size_t>(plane_.width) +
                static_cast<std::size_t>(x - plane_.x)];
}

std::span<const std::uint8_t> SelectionBrushStroke::plane_row(std::int32_t y) const noexcept {
  if (plane_.empty() || y < plane_.y || y >= plane_.y + plane_.height) {
    return {};
  }
  return std::span<const std::uint8_t>(
      bytes_.data() + static_cast<std::size_t>(y - plane_.y) * static_cast<std::size_t>(plane_.width),
      static_cast<std::size_t>(plane_.width));
}

std::vector<std::uint8_t> SelectionBrushStroke::painted_coverage() const {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(std::max(0, painted_.width)) *
                                static_cast<std::size_t>(std::max(0, painted_.height)));
  for (std::int32_t row = 0; row < painted_.height; ++row) {
    const auto source = plane_row(painted_.y + row);
    std::memcpy(out.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(painted_.width),
                source.data() + static_cast<std::size_t>(painted_.x - plane_.x),
                static_cast<std::size_t>(painted_.width));
  }
  return out;
}

}  // namespace patchy
