#include "core/selection_brush.hpp"

#include "core/pixel_tools.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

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

Rect SelectionBrushStroke::stamp(double from_x, double from_y, double to_x, double to_y) {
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
