#include "render/grain_render.hpp"

#include "render/raster_view_context.hpp"

#include <algorithm>
#include <cmath>
#include <list>
#include <memory>
#include <mutex>
#include <utility>

namespace patchy::render_detail {
namespace {

thread_local const GrainCanvas* current_canvas = nullptr;

constexpr std::int32_t kRowsAtOnce = 32;

// The canvas a composite on this thread draws for. A render without a scope has no picture
// size to go by and gets the finest grain.
GrainCanvas active_canvas() {
  if (raster_view_context != nullptr && raster_view_context->grain_view.has_value()) {
    const auto& view = *raster_view_context->grain_view;
    GrainCanvas canvas{view.document_width, view.document_height, 0};
    // Below 100% the view shows the picture's own 1/2^level reduction.
    for (double scale = view.scale; scale <= 0.5 && canvas.level < 20; scale *= 2.0) {
      ++canvas.level;
    }
    return canvas;
  }
  return current_canvas != nullptr ? *current_canvas : GrainCanvas{};
}

// A preview pixel averages a whole block of document pixels, and a preview is drawn again at
// every mouse move, so reduced grain is kept in tiles. Full-size grain is made as needed: a
// repaint only asks for its own pixels.
class ReducedGrainCache {
public:
  static constexpr std::int32_t kSide = 128;
  using Tile = std::shared_ptr<const std::vector<float>>;

  Tile get(const GrainAdjustment& settings, const GrainCanvas& canvas, const GrainField& field, std::int32_t column,
           std::int32_t row) {
    const Key key{settings, canvas, column, row};
    {
      const std::lock_guard lock(mutex_);
      const auto found = std::find_if(tiles_.begin(), tiles_.end(), [&key](const auto& entry) { return entry.first == key; });
      if (found != tiles_.end()) {
        tiles_.splice(tiles_.begin(), tiles_, found);
        return found->second;
      }
    }
    auto values = std::make_shared<std::vector<float>>(static_cast<std::size_t>(kSide) * kSide);
    field.fill(Rect{column * kSide, row * kSide, kSide, kSide}, *values);
    const std::lock_guard lock(mutex_);
    tiles_.emplace_front(key, values);
    if (tiles_.size() > kMaxTiles) {
      tiles_.pop_back();
    }
    return values;
  }

private:
  struct Key {
    GrainAdjustment settings;
    GrainCanvas canvas;
    std::int32_t column;
    std::int32_t row;
    friend bool operator==(const Key&, const Key&) = default;
  };
  static constexpr std::size_t kMaxTiles = 512;  // 32 MB: a 4K view and one more layer
  std::mutex mutex_;
  std::list<std::pair<Key, Tile>> tiles_;
};

ReducedGrainCache& reduced_grain_cache() {
  static ReducedGrainCache cache;
  return cache;
}

std::int32_t floor_divide(std::int32_t value, std::int32_t divisor) {
  const auto quotient = value / divisor;
  return value % divisor < 0 ? quotient - 1 : quotient;
}

void fill_grain(const GrainAdjustment& settings, const GrainCanvas& canvas, const GrainField& field, Rect rect,
                std::span<float> out) {
  if (canvas.level <= 0) {
    field.fill(rect, out);
    return;
  }
  constexpr auto kSide = ReducedGrainCache::kSide;
  for (auto row = floor_divide(rect.y, kSide); row * kSide < rect.y + rect.height; ++row) {
    for (auto column = floor_divide(rect.x, kSide); column * kSide < rect.x + rect.width; ++column) {
      const auto tile = reduced_grain_cache().get(settings, canvas, field, column, row);
      const auto left = std::max(rect.x, column * kSide);
      const auto right = std::min(rect.x + rect.width, (column + 1) * kSide);
      for (auto y = std::max(rect.y, row * kSide); y < std::min(rect.y + rect.height, (row + 1) * kSide); ++y) {
        const auto* source = tile->data() + static_cast<std::size_t>(y - row * kSide) * kSide + (left - column * kSide);
        std::copy_n(source, right - left,
                    out.data() + static_cast<std::size_t>(y - rect.y) * static_cast<std::size_t>(rect.width) +
                        (left - rect.x));
      }
    }
  }
}

}  // namespace

GrainCanvas grain_canvas_for(const Document& document) noexcept {
  if (const auto& reduction = document.preview_reduction(); reduction.has_value()) {
    return GrainCanvas{reduction->width, reduction->height, reduction->level};
  }
  return GrainCanvas{document.width(), document.height(), 0};
}

ScopedGrainCanvas::ScopedGrainCanvas(const Document& document) noexcept
    : previous_(current_canvas), canvas_(grain_canvas_for(document)) {
  current_canvas = &canvas_;
}

ScopedGrainCanvas::~ScopedGrainCanvas() { current_canvas = previous_; }

GrainRows::GrainRows(const GrainAdjustment& settings, Rect rect)
    : rect_(rect), canvas_(active_canvas()), field_(settings, canvas_), settings_(settings), first_row_(rect.y) {}

std::span<const float> GrainRows::row(std::int32_t y) {
  const auto width = static_cast<std::size_t>(rect_.width);
  if (y < first_row_ || y >= first_row_ + row_count_) {
    first_row_ = y;
    row_count_ = std::min(kRowsAtOnce, rect_.y + rect_.height - y);
    values_.resize(width * static_cast<std::size_t>(row_count_));
    const Rect rows{rect_.x, y, rect_.width, row_count_};
    if (raster_view_context != nullptr && raster_view_context->grain_view.has_value()) {
      fill_view(rows);
    } else {
      fill_grain(settings_, canvas_, field_, rows, values_);
    }
  }
  return std::span<const float>(values_).subspan(static_cast<std::size_t>(y - first_row_) * width, width);
}

// The sharp vector view: each view pixel reads the document pixel its center lies in, or,
// where the view smooths its pixels, the four around it.
void GrainRows::fill_view(Rect rows) {
  const auto& view = *raster_view_context->grain_view;
  const double scale = view.scale * static_cast<double>(std::int32_t{1} << canvas_.level);
  const double shift = view.smooth ? 0.5 : 0.0;
  const auto position = [scale, shift](std::int32_t pixel, double offset) { return (pixel + 0.5 - offset) / scale - shift; };
  const auto left = static_cast<std::int32_t>(std::floor(position(rows.x, view.offset_x)));
  const auto top = static_cast<std::int32_t>(std::floor(position(rows.y, view.offset_y)));
  const auto right = static_cast<std::int32_t>(std::floor(position(rows.x + rows.width - 1, view.offset_x))) + 2;
  const auto bottom = static_cast<std::int32_t>(std::floor(position(rows.y + rows.height - 1, view.offset_y))) + 2;
  const Rect source{left, top, right - left, bottom - top};
  const auto stride = static_cast<std::size_t>(source.width);
  view_source_.resize(stride * static_cast<std::size_t>(source.height));
  fill_grain(settings_, canvas_, field_, source, view_source_);
  for (std::int32_t y = 0; y < rows.height; ++y) {
    const double at_y = position(rows.y + y, view.offset_y);
    const double floor_y = std::floor(at_y);
    const auto* line = view_source_.data() + static_cast<std::size_t>(static_cast<std::int32_t>(floor_y) - top) * stride;
    auto* out = values_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rows.width);
    for (std::int32_t x = 0; x < rows.width; ++x) {
      const double at_x = position(rows.x + x, view.offset_x);
      const double floor_x = std::floor(at_x);
      const auto* value = line + (static_cast<std::int32_t>(floor_x) - left);
      if (!view.smooth) {
        out[x] = *value;
        continue;
      }
      const auto share_x = static_cast<float>(at_x - floor_x);
      const auto share_y = static_cast<float>(at_y - floor_y);
      const float upper = value[0] + share_x * (value[1] - value[0]);
      const float lower = value[stride] + share_x * (value[stride + 1U] - value[stride]);
      out[x] = upper + share_y * (lower - upper);
    }
  }
}

}  // namespace patchy::render_detail
