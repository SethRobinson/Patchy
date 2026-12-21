#include "core/liquify.hpp"

#include "core/worker_budget.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <limits>
#include <stdexcept>
#include <utility>

namespace patchy {

namespace {

constexpr std::int64_t kFieldScale = 256;
constexpr std::int64_t kGridScale = 65536;
constexpr double kPi = 3.14159265358979323846;

std::int32_t clamp_field_value(std::int64_t value) {
  constexpr auto kLimit = static_cast<std::int64_t>(
      std::numeric_limits<std::int32_t>::max() / 2);
  return static_cast<std::int32_t>(std::clamp(value, -kLimit, kLimit));
}

std::int64_t divide_rounded(std::int64_t numerator,
                            std::int64_t denominator) {
  if (denominator <= 0) {
    return 0;
  }
  if (numerator >= 0) {
    return (numerator + denominator / 2) / denominator;
  }
  return -((-numerator + denominator / 2) / denominator);
}

std::int32_t bilinear_field(const std::vector<std::int32_t>& values,
                            int columns, int rows, int output_x,
                            int output_y, int output_width,
                            int output_height) {
  if (values.empty() || columns < 2 || rows < 2) {
    return 0;
  }
  const auto gx = output_width <= 1
                      ? std::int64_t{0}
                      : static_cast<std::int64_t>(output_x) * (columns - 1) *
                            kGridScale / (output_width - 1);
  const auto gy = output_height <= 1
                      ? std::int64_t{0}
                      : static_cast<std::int64_t>(output_y) * (rows - 1) *
                            kGridScale / (output_height - 1);
  const int x0 = std::min(static_cast<int>(gx / kGridScale), columns - 2);
  const int y0 = std::min(static_cast<int>(gy / kGridScale), rows - 2);
  const auto fx = gx - static_cast<std::int64_t>(x0) * kGridScale;
  const auto fy = gy - static_cast<std::int64_t>(y0) * kGridScale;
  const auto index = [columns](int x, int y) {
    return static_cast<std::size_t>(y * columns + x);
  };
  const auto top = static_cast<std::int64_t>(values[index(x0, y0)]) *
                       (kGridScale - fx) +
                   static_cast<std::int64_t>(values[index(x0 + 1, y0)]) * fx;
  const auto bottom =
      static_cast<std::int64_t>(values[index(x0, y0 + 1)]) *
          (kGridScale - fx) +
      static_cast<std::int64_t>(values[index(x0 + 1, y0 + 1)]) * fx;
  const auto blended = divide_rounded(
      divide_rounded(top, kGridScale) * (kGridScale - fy) +
          divide_rounded(bottom, kGridScale) * fy,
      kGridScale);
  return clamp_field_value(blended);
}

std::uint8_t bilinear_mask(const std::vector<std::uint8_t>& values,
                           int columns, int rows, double x, double y,
                           int width, int height) {
  if (values.empty() || columns < 2 || rows < 2 || width <= 0 || height <= 0) {
    return 0;
  }
  const double gx = width <= 1 ? 0.0 :
      std::clamp(x, 0.0, static_cast<double>(width - 1)) * (columns - 1) /
          (width - 1);
  const double gy = height <= 1 ? 0.0 :
      std::clamp(y, 0.0, static_cast<double>(height - 1)) * (rows - 1) /
          (height - 1);
  const int x0 = std::min(static_cast<int>(gx), columns - 2);
  const int y0 = std::min(static_cast<int>(gy), rows - 2);
  const double fx = gx - x0;
  const double fy = gy - y0;
  const auto index = [columns](int xx, int yy) {
    return static_cast<std::size_t>(yy * columns + xx);
  };
  const double top = values[index(x0, y0)] * (1.0 - fx) +
                     values[index(x0 + 1, y0)] * fx;
  const double bottom = values[index(x0, y0 + 1)] * (1.0 - fx) +
                        values[index(x0 + 1, y0 + 1)] * fx;
  return static_cast<std::uint8_t>(
      std::clamp(std::lround(top * (1.0 - fy) + bottom * fy), 0L, 255L));
}

// Outputs at least this large render in parallel strips: the full-resolution Apply, and
// the workspace's larger parts (the visible area of a zoomed view, the part of the proxy
// a large brush changed). A small brush's part stays on the calling thread.
constexpr std::int64_t kParallelPixels = std::int64_t{1} << 16;

// bilinear_field's node and 16.16 fraction for one output coordinate along an axis.
struct GridSpan {
  int node{0};
  std::int64_t fraction{0};
};

// The spans of output coordinates [first, first + count) of an axis `output` long.
std::vector<GridSpan> grid_spans(int nodes, int output, int first, int count) {
  std::vector<GridSpan> spans(static_cast<std::size_t>(count));
  for (int offset = 0; offset < count; ++offset) {
    const int index = first + offset;
    const auto grid = output <= 1 ? std::int64_t{0}
                                  : static_cast<std::int64_t>(index) * (nodes - 1) * kGridScale / (output - 1);
    const int node = std::min(static_cast<int>(grid / kGridScale), nodes - 2);
    spans[static_cast<std::size_t>(offset)] = {node, grid - static_cast<std::int64_t>(node) * kGridScale};
  }
  return spans;
}

struct RenderContext {
  const std::vector<std::int32_t>& field_x;
  const std::vector<std::int32_t>& field_y;
  int columns;
  const std::vector<GridSpan>& spans_x;
  const std::vector<GridSpan>& spans_y;
  int width;
  int height;
  // The part of the source's area that is rendered: columns [first_column, first_column +
  // column_count) and the rows from first_row on. The spans and the output cover only it.
  int first_column;
  int column_count;
  int first_row;
  int channels;
  std::int64_t target_x_denominator;
  std::int64_t target_y_denominator;
  const std::uint8_t* source;
  std::size_t source_stride;
  std::uint8_t* output;
  std::size_t output_stride;
};

// Renders output rows [first_row, end_row). The arithmetic is bilinear_field followed
// by the fixed-point premultiplied bilinear sample, term for term; only the work that
// repeats is hoisted: each field is interpolated along x once per grid row (not per
// pixel), a sample at a whole-pixel position copies that pixel, and four equal alphas
// skip the per-channel division by the alpha sum (it cancels exactly).
void render_rows(const RenderContext& context, int first_row, int end_row) {
  const int width = context.width;
  const int first_column = context.first_column;
  const int column_count = context.column_count;
  const auto count = static_cast<std::size_t>(column_count);
  std::vector<std::int64_t> top_x(count), bottom_x(count), top_y(count), bottom_y(count);
  const auto interpolate_row = [&context, column_count](const std::vector<std::int32_t>& field, int node_row,
                                                        std::vector<std::int64_t>& out) {
    const auto* nodes = field.data() + static_cast<std::size_t>(node_row) * static_cast<std::size_t>(context.columns);
    for (int offset = 0; offset < column_count; ++offset) {
      const auto& span = context.spans_x[static_cast<std::size_t>(offset)];
      out[static_cast<std::size_t>(offset)] =
          divide_rounded(static_cast<std::int64_t>(nodes[span.node]) * (kGridScale - span.fraction) +
                             static_cast<std::int64_t>(nodes[span.node + 1]) * span.fraction,
                         kGridScale);
    }
  };
  const bool same_width = static_cast<std::int64_t>(width) - 1 == context.target_x_denominator;
  const bool same_height = static_cast<std::int64_t>(context.height) - 1 == context.target_y_denominator;
  const auto max_x_256 = static_cast<std::int64_t>(width - 1) * kFieldScale;
  const auto max_y_256 = static_cast<std::int64_t>(context.height - 1) * kFieldScale;
  const int channels = context.channels;
  const auto pixel_bytes = static_cast<std::size_t>(channels);
  int cached_node = -1;
  for (int y = first_row; y < end_row; ++y) {
    const auto& row_span = context.spans_y[static_cast<std::size_t>(y - context.first_row)];
    if (row_span.node != cached_node) {
      if (cached_node >= 0 && row_span.node == cached_node + 1) {
        std::swap(top_x, bottom_x);
        std::swap(top_y, bottom_y);
      } else {
        interpolate_row(context.field_x, row_span.node, top_x);
        interpolate_row(context.field_y, row_span.node, top_y);
      }
      interpolate_row(context.field_x, row_span.node + 1, bottom_x);
      interpolate_row(context.field_y, row_span.node + 1, bottom_y);
      cached_node = row_span.node;
    }
    const auto fy_grid = row_span.fraction;
    auto* destination = context.output + static_cast<std::size_t>(y - context.first_row) * context.output_stride;
    for (int offset = 0; offset < column_count; ++offset, destination += channels) {
      const int x = first_column + offset;
      const auto column = static_cast<std::size_t>(offset);
      const auto mesh_dx = clamp_field_value(
          divide_rounded(top_x[column] * (kGridScale - fy_grid) + bottom_x[column] * fy_grid, kGridScale));
      const auto mesh_dy = clamp_field_value(
          divide_rounded(top_y[column] * (kGridScale - fy_grid) + bottom_y[column] * fy_grid, kGridScale));
      // divide_rounded(d * n, n) is d: a source the size of the mesh needs no rescale.
      const auto dx = same_width ? static_cast<std::int64_t>(mesh_dx)
                                 : divide_rounded(static_cast<std::int64_t>(mesh_dx) * (width - 1),
                                                  context.target_x_denominator);
      const auto dy = same_height ? static_cast<std::int64_t>(mesh_dy)
                                  : divide_rounded(static_cast<std::int64_t>(mesh_dy) * (context.height - 1),
                                                   context.target_y_denominator);
      const auto source_x_256 =
          std::clamp(static_cast<std::int64_t>(x) * kFieldScale + dx, std::int64_t{0}, max_x_256);
      const auto source_y_256 =
          std::clamp(static_cast<std::int64_t>(y) * kFieldScale + dy, std::int64_t{0}, max_y_256);
      const int x0 = static_cast<int>(source_x_256 / kFieldScale);
      const int y0 = static_cast<int>(source_y_256 / kFieldScale);
      const auto fx = source_x_256 - static_cast<std::int64_t>(x0) * kFieldScale;
      const auto fy = source_y_256 - static_cast<std::int64_t>(y0) * kFieldScale;
      const auto* row0 = context.source + static_cast<std::size_t>(y0) * context.source_stride;
      const auto* p00 = row0 + static_cast<std::size_t>(x0) * pixel_bytes;
      if (fx == 0 && fy == 0) {
        // One sample at full weight: the general formula returns it unchanged, except
        // that a fully transparent sample has no color.
        const bool clear = channels == 4 && p00[3] == 0U;
        destination[0] = clear ? std::uint8_t{0} : p00[0];
        destination[1] = clear ? std::uint8_t{0} : p00[1];
        destination[2] = clear ? std::uint8_t{0} : p00[2];
        if (channels == 4) {
          destination[3] = p00[3];
        }
        continue;
      }
      const int x1 = std::min(x0 + 1, width - 1);
      const int y1 = std::min(y0 + 1, context.height - 1);
      const auto* row1 = context.source + static_cast<std::size_t>(y1) * context.source_stride;
      const std::array<const std::uint8_t*, 4> samples{
          p00, row0 + static_cast<std::size_t>(x1) * pixel_bytes, row1 + static_cast<std::size_t>(x0) * pixel_bytes,
          row1 + static_cast<std::size_t>(x1) * pixel_bytes};
      const std::array<std::int64_t, 4> weights{(kFieldScale - fx) * (kFieldScale - fy), fx * (kFieldScale - fy),
                                                (kFieldScale - fx) * fy, fx * fy};
      const auto weighted = [&samples, &weights](int channel) {
        return static_cast<std::int64_t>(samples[0][channel]) * weights[0] +
               static_cast<std::int64_t>(samples[1][channel]) * weights[1] +
               static_cast<std::int64_t>(samples[2][channel]) * weights[2] +
               static_cast<std::int64_t>(samples[3][channel]) * weights[3];
      };
      if (channels == 4) {
        const auto alpha_sum = weighted(3);
        destination[3] = static_cast<std::uint8_t>(
            std::clamp(divide_rounded(alpha_sum, kGridScale), std::int64_t{0}, std::int64_t{255}));
        const auto alpha = samples[0][3];
        if (alpha != 0U && samples[1][3] == alpha && samples[2][3] == alpha && samples[3][3] == alpha) {
          // round(a * sum / (a * 65536)) == round(sum / 65536): the weights add up to
          // 65536, which is even, so the common alpha cancels without a remainder.
          for (int channel = 0; channel < 3; ++channel) {
            destination[channel] = static_cast<std::uint8_t>(
                std::clamp(divide_rounded(weighted(channel), kGridScale), std::int64_t{0}, std::int64_t{255}));
          }
          continue;
        }
        for (int channel = 0; channel < 3; ++channel) {
          std::int64_t premultiplied_sum = 0;
          for (std::size_t sample = 0; sample < samples.size(); ++sample) {
            premultiplied_sum +=
                static_cast<std::int64_t>(samples[sample][channel]) * samples[sample][3] * weights[sample];
          }
          destination[channel] = static_cast<std::uint8_t>(
              alpha_sum == 0
                  ? 0
                  : std::clamp(divide_rounded(premultiplied_sum, alpha_sum), std::int64_t{0}, std::int64_t{255}));
        }
      } else {
        for (int channel = 0; channel < 3; ++channel) {
          destination[channel] = static_cast<std::uint8_t>(
              std::clamp(divide_rounded(weighted(channel), kGridScale), std::int64_t{0}, std::int64_t{255}));
        }
      }
    }
  }
}

// A dab that reaches this many nodes or more is worked in row strips on the fan-out
// workers (the largest brushes on a fine grid). Each node's result depends only on values
// from before the dab, so the strips change nothing.
constexpr std::int64_t kParallelDabNodes = std::int64_t{1} << 16;

template <typename Function>
void for_row_strips(int first, int end, bool parallel, Function&& function) {
  const int workers = parallel ? max_blocking_fanout_workers(std::clamp(hardware_worker_threads(), 1, 16)) : 1;
  if (workers < 2 || end - first < workers * 2) {
    function(first, end);
    return;
  }
  const int strip_rows = (end - first + workers - 1) / workers;
  std::vector<std::future<void>> strips;
  for (int start = first + strip_rows; start < end; start += strip_rows) {
    strips.push_back(std::async(std::launch::async,
                                [&function, start, stop = std::min(end, start + strip_rows)] { function(start, stop); }));
  }
  function(first, std::min(end, first + strip_rows));
  for (auto& strip : strips) {
    strip.get();
  }
}

// The nodes of one axis that can lie within `radius` of `center`: one more on each side
// than the arithmetic needs, since the caller's distance test decides. Empty when
// first > last.
std::pair<int, int> dab_node_range(double center, double radius, int extent, int nodes) {
  if (nodes <= 1 || extent <= 1) {
    return {0, nodes - 1};  // every node of a one-pixel axis sits at 0
  }
  const double step = static_cast<double>(extent - 1) / (nodes - 1);
  const double first = std::floor((center - radius) / step) - 1.0;
  const double last = std::ceil((center + radius) / step) + 1.0;
  // Clamped as doubles: a center far off the mesh must not overflow an int.
  return {static_cast<int>(std::clamp(first, 0.0, static_cast<double>(nodes))),
          static_cast<int>(std::clamp(last, -1.0, static_cast<double>(nodes - 1)))};
}

}  // namespace

std::size_t LiquifyMeshPatch::byte_size() const noexcept {
  return tiles_.size() * sizeof(std::int32_t) + taken_.size() +
         (displacement_x_256_.size() + displacement_y_256_.size()) * sizeof(std::int32_t) + freeze_mask_.size();
}

LiquifyMesh::LiquifyMesh(int width, int height, int maximum_nodes_per_axis, int node_spacing, int smooth_reach)
    : width_(width), height_(height), smooth_reach_(std::max(1, smooth_reach)) {
  if (width <= 0 || height <= 0) {
    throw std::invalid_argument(PATCHY_TRANSLATE_NOOP("QObject", "Liquify mesh dimensions must be positive"));
  }
  const int node_limit = std::clamp(maximum_nodes_per_axis, 2, kNodeLimit);
  const int spacing = std::max(1, node_spacing);
  columns_ = std::clamp((width + spacing - 1) / spacing + 1, 2, node_limit);
  rows_ = std::clamp((height + spacing - 1) / spacing + 1, 2, node_limit);
  const auto count = static_cast<std::size_t>(columns_) * rows_;
  displacement_x_256_.assign(count, 0);
  displacement_y_256_.assign(count, 0);
  freeze_mask_.assign(count, 0);
}

int LiquifyMesh::width() const noexcept { return width_; }
int LiquifyMesh::height() const noexcept { return height_; }
int LiquifyMesh::columns() const noexcept { return columns_; }
int LiquifyMesh::rows() const noexcept { return rows_; }

bool LiquifyMesh::has_frozen_nodes() const noexcept {
  return may_have_frozen_nodes_ &&
         std::any_of(freeze_mask_.begin(), freeze_mask_.end(), [](std::uint8_t value) { return value != 0U; });
}

bool LiquifyMesh::is_identity() const noexcept {
  return std::all_of(displacement_x_256_.begin(), displacement_x_256_.end(),
                     [](std::int32_t value) { return value == 0; }) &&
         std::all_of(displacement_y_256_.begin(), displacement_y_256_.end(),
                     [](std::int32_t value) { return value == 0; });
}

std::size_t LiquifyMesh::node_index(int column, int row) const noexcept {
  return static_cast<std::size_t>(row) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(column);
}

void LiquifyMesh::apply_stroke(LiquifyTool tool, double from_x, double from_y,
                               double to_x, double to_y, double size,
                               double pressure, double density, LiquifyMeshPatch* record) {
  if (columns_ < 2 || rows_ < 2) {
    return;
  }
  const double radius = std::max(0.5, size * 0.5);
  pressure = std::clamp(pressure, 1.0, 100.0) / 100.0;
  density = std::clamp(density, 1.0, 100.0) / 100.0;
  const double dx = to_x - from_x;
  const double dy = to_y - from_y;
  const double distance = std::hypot(dx, dy);
  const int steps = std::max(1, static_cast<int>(std::ceil(
                                    distance / std::max(1.0, radius * 0.2))));
  for (int step = 1; step <= steps; ++step) {
    const double t = static_cast<double>(step) / steps;
    const double previous_t = static_cast<double>(step - 1) / steps;
    const double center_x = from_x + dx * t;
    const double center_y = from_y + dy * t;
    const double step_dx = dx * (t - previous_t);
    const double step_dy = dy * (t - previous_t);
    apply_dab(tool, center_x, center_y, step_dx, step_dy, radius,
              pressure, density, record);
  }
}

void LiquifyMesh::record_tiles(LiquifyMeshPatch& patch, int first_column, int first_row, int last_column,
                               int last_row) const {
  constexpr int tile = LiquifyMeshPatch::kTileNodes;
  const int tiles_x = (columns_ + tile - 1) / tile;
  const int tiles_y = (rows_ + tile - 1) / tile;
  const auto tile_count = static_cast<std::size_t>(tiles_x) * static_cast<std::size_t>(tiles_y);
  if (patch.columns_ != columns_ || patch.rows_ != rows_ || patch.taken_.size() != tile_count) {
    patch = LiquifyMeshPatch{};
    patch.columns_ = columns_;
    patch.rows_ = rows_;
    patch.taken_.assign(tile_count, 0);
  }
  for (int tile_y = first_row / tile; tile_y <= last_row / tile; ++tile_y) {
    for (int tile_x = first_column / tile; tile_x <= last_column / tile; ++tile_x) {
      const auto number = static_cast<std::size_t>(tile_y) * static_cast<std::size_t>(tiles_x) +
                          static_cast<std::size_t>(tile_x);
      if (patch.taken_[number] != 0U) {
        continue;
      }
      patch.taken_[number] = 1;
      patch.tiles_.push_back(static_cast<std::int32_t>(number));
      const auto base = patch.displacement_x_256_.size();
      patch.displacement_x_256_.resize(base + LiquifyMeshPatch::kTileValues);
      patch.displacement_y_256_.resize(base + LiquifyMeshPatch::kTileValues);
      patch.freeze_mask_.resize(base + LiquifyMeshPatch::kTileValues);
      const int column = tile_x * tile;
      const auto node_count = static_cast<std::size_t>(std::min(tile, columns_ - column));
      const int row_count = std::min(tile, rows_ - tile_y * tile);
      for (int row = 0; row < row_count; ++row) {
        const auto source = node_index(column, tile_y * tile + row);
        const auto target = base + static_cast<std::size_t>(row) * tile;
        std::copy_n(displacement_x_256_.data() + source, node_count, patch.displacement_x_256_.data() + target);
        std::copy_n(displacement_y_256_.data() + source, node_count, patch.displacement_y_256_.data() + target);
        std::copy_n(freeze_mask_.data() + source, node_count, patch.freeze_mask_.data() + target);
      }
    }
  }
}

LiquifyMeshPatch LiquifyMesh::whole_patch() const {
  LiquifyMeshPatch patch;
  if (columns_ > 0 && rows_ > 0) {
    record_tiles(patch, 0, 0, columns_ - 1, rows_ - 1);
  }
  return patch;
}

void LiquifyMesh::swap_patch(LiquifyMeshPatch& patch) {
  if (patch.columns_ != columns_ || patch.rows_ != rows_) {
    return;
  }
  constexpr int tile = LiquifyMeshPatch::kTileNodes;
  const int tiles_x = (columns_ + tile - 1) / tile;
  for (std::size_t entry = 0; entry < patch.tiles_.size(); ++entry) {
    const int tile_x = patch.tiles_[entry] % tiles_x;
    const int tile_y = patch.tiles_[entry] / tiles_x;
    const int column = tile_x * tile;
    const auto node_count = static_cast<std::size_t>(std::min(tile, columns_ - column));
    const int row_count = std::min(tile, rows_ - tile_y * tile);
    const auto base = entry * LiquifyMeshPatch::kTileValues;
    for (int row = 0; row < row_count; ++row) {
      const auto mine = node_index(column, tile_y * tile + row);
      const auto saved = base + static_cast<std::size_t>(row) * tile;
      std::swap_ranges(displacement_x_256_.data() + mine, displacement_x_256_.data() + mine + node_count,
                       patch.displacement_x_256_.data() + saved);
      std::swap_ranges(displacement_y_256_.data() + mine, displacement_y_256_.data() + mine + node_count,
                       patch.displacement_y_256_.data() + saved);
      std::swap_ranges(freeze_mask_.data() + mine, freeze_mask_.data() + mine + node_count,
                       patch.freeze_mask_.data() + saved);
    }
  }
  if (!patch.tiles_.empty()) {
    may_have_frozen_nodes_ = true;
    note_changed_nodes(0, 0, columns_ - 1, rows_ - 1);
  }
}

void LiquifyMesh::note_changed_nodes(int first_column, int first_row, int last_column, int last_row) noexcept {
  if (changed_first_column_ > changed_last_column_ || changed_first_row_ > changed_last_row_) {
    changed_first_column_ = first_column;
    changed_first_row_ = first_row;
    changed_last_column_ = last_column;
    changed_last_row_ = last_row;
    return;
  }
  changed_first_column_ = std::min(changed_first_column_, first_column);
  changed_first_row_ = std::min(changed_first_row_, first_row);
  changed_last_column_ = std::max(changed_last_column_, last_column);
  changed_last_row_ = std::max(changed_last_row_, last_row);
}

Rect LiquifyMesh::take_changed_bounds() {
  if (changed_first_column_ > changed_last_column_ || changed_first_row_ > changed_last_row_ || columns_ < 2 ||
      rows_ < 2) {
    return {};
  }
  // One node further out on every side, in mesh pixels, rounded outward.
  const auto low = [](int node, int nodes, int extent) {
    return static_cast<int>(std::floor(static_cast<double>(std::max(0, node - 1)) * (extent - 1) / (nodes - 1)));
  };
  const auto high = [](int node, int nodes, int extent) {
    return static_cast<int>(
        std::ceil(static_cast<double>(std::min(nodes - 1, node + 1)) * (extent - 1) / (nodes - 1)));
  };
  const int left = low(changed_first_column_, columns_, width_);
  const int top = low(changed_first_row_, rows_, height_);
  const int right = high(changed_last_column_, columns_, width_);
  const int bottom = high(changed_last_row_, rows_, height_);
  changed_first_column_ = 1;
  changed_first_row_ = 1;
  changed_last_column_ = 0;
  changed_last_row_ = 0;
  return Rect{left, top, right - left + 1, bottom - top + 1};
}

void LiquifyMesh::apply_dab(LiquifyTool tool, double center_x,
                            double center_y, double delta_x, double delta_y,
                            double radius, double pressure, double density, LiquifyMeshPatch* record) {
  // Only the rows and columns the radius can reach are visited, whatever the grid's size.
  const auto column_range = dab_node_range(center_x, radius, width_, columns_);
  const auto row_range = dab_node_range(center_y, radius, height_, rows_);
  const int first_column = column_range.first;
  const int last_column = column_range.second;
  const int first_row = row_range.first;
  const int last_row = row_range.second;
  if (first_column > last_column || first_row > last_row) {
    return;
  }
  if (record != nullptr) {
    record_tiles(*record, first_column, first_row, last_column, last_row);
  }
  note_changed_nodes(first_column, first_row, last_column, last_row);
  if (tool == LiquifyTool::FreezeMask) {
    may_have_frozen_nodes_ = true;
  }

  // Smooth reads its neighbors as they were before the dab: a copy of the reach around
  // the visited nodes. Every other tool reads only the node it writes.
  const int reach = smooth_reach_;
  const int saved_column = std::max(0, first_column - reach);
  const int saved_row = std::max(0, first_row - reach);
  const int saved_columns = std::min(columns_ - 1, last_column + reach) - saved_column + 1;
  const int saved_rows = std::min(rows_ - 1, last_row + reach) - saved_row + 1;
  std::vector<std::int32_t> saved_x;
  std::vector<std::int32_t> saved_y;
  if (tool == LiquifyTool::Smooth) {
    const auto count = static_cast<std::size_t>(saved_columns) * static_cast<std::size_t>(saved_rows);
    saved_x.resize(count);
    saved_y.resize(count);
    for (int row = 0; row < saved_rows; ++row) {
      const auto source = node_index(saved_column, saved_row + row);
      const auto target = static_cast<std::size_t>(row) * static_cast<std::size_t>(saved_columns);
      std::copy_n(displacement_x_256_.data() + source, static_cast<std::size_t>(saved_columns), saved_x.data() + target);
      std::copy_n(displacement_y_256_.data() + source, static_cast<std::size_t>(saved_columns), saved_y.data() + target);
    }
  }
  const auto saved_index = [saved_column, saved_row, saved_columns](int column, int row) {
    return static_cast<std::size_t>(row - saved_row) * static_cast<std::size_t>(saved_columns) +
           static_cast<std::size_t>(column - saved_column);
  };

  // A node whose squared distance is this or more is outside the radius whatever the
  // rounding of the exact test below, so it is skipped without the hypot.
  const double outside_squared = radius * radius * (1.0 + 1e-9);
  const auto work_rows = [&](int row_begin, int row_end) {
    for (int row = row_begin; row < row_end; ++row) {
      const double node_y = rows_ <= 1
                                ? 0.0
                                : static_cast<double>(row) * (height_ - 1) /
                                      (rows_ - 1);
      const double relative_y = node_y - center_y;
      // The brush's chord on this row, a node wider on each side.
      const double chord_squared = outside_squared - relative_y * relative_y;
      if (chord_squared <= 0.0) {
        continue;
      }
      const auto chord = dab_node_range(center_x, std::sqrt(chord_squared), width_, columns_);
      const int row_first_column = std::max(first_column, chord.first);
      const int row_last_column = std::min(last_column, chord.second);
      for (int column = row_first_column; column <= row_last_column; ++column) {
        const double node_x = columns_ <= 1
                                  ? 0.0
                                  : static_cast<double>(column) * (width_ - 1) /
                                        (columns_ - 1);
        const double relative_x = node_x - center_x;
        if (relative_x * relative_x + relative_y * relative_y >= outside_squared) {
          continue;
        }
        const double distance = std::hypot(relative_x, relative_y);
        if (distance >= radius) {
          continue;
        }
        const auto index = node_index(column, row);
        const double linear = 1.0 - distance / radius;
        const double soft = linear * linear;
        const double falloff = soft + (linear - soft) * density;
        const double protection =
            tool == LiquifyTool::ThawMask
                ? 1.0
                : 1.0 - static_cast<double>(freeze_mask_[index]) / 255.0;
        const double weight = falloff * pressure * protection;
        if (weight <= 0.0) {
          continue;
        }

        if (tool == LiquifyTool::FreezeMask ||
            tool == LiquifyTool::ThawMask) {
          const int change = static_cast<int>(std::lround(falloff * pressure * 255.0));
          const int current = freeze_mask_[index];
          freeze_mask_[index] = static_cast<std::uint8_t>(std::clamp(
              tool == LiquifyTool::FreezeMask ? current + change
                                               : current - change,
              0, 255));
          continue;
        }

        auto add_offset = [&](double x, double y) {
          displacement_x_256_[index] = clamp_field_value(
              static_cast<std::int64_t>(displacement_x_256_[index]) +
              std::llround(x * kFieldScale));
          displacement_y_256_[index] = clamp_field_value(
              static_cast<std::int64_t>(displacement_y_256_[index]) +
              std::llround(y * kFieldScale));
        };

        switch (tool) {
          case LiquifyTool::ForwardWarp:
            // The field is inverse: sampling opposite the pointer movement makes
            // the visible pixels follow the brush.
            add_offset(-delta_x * weight, -delta_y * weight);
            break;
          case LiquifyTool::Reconstruct:
            // The node's own value is still the one from before the dab.
            displacement_x_256_[index] = clamp_field_value(std::llround(
                displacement_x_256_[index] * std::max(0.0, 1.0 - weight)));
            displacement_y_256_[index] = clamp_field_value(std::llround(
                displacement_y_256_[index] * std::max(0.0, 1.0 - weight)));
            break;
          case LiquifyTool::Smooth: {
            const auto own = saved_index(column, row);
            std::int64_t sum_x = saved_x[own];
            std::int64_t sum_y = saved_y[own];
            int count = 1;
            const auto add_neighbors = [&](int step) {
              for (const auto [offset_x, offset_y] :
                   {std::array<int, 2>{-step, 0}, {step, 0}, {0, -step}, {0, step}}) {
                const int neighbor_x = column + offset_x;
                const int neighbor_y = row + offset_y;
                if (neighbor_x >= 0 && neighbor_x < columns_ && neighbor_y >= 0 &&
                    neighbor_y < rows_) {
                  const auto neighbor = saved_index(neighbor_x, neighbor_y);
                  sum_x += saved_x[neighbor];
                  sum_y += saved_y[neighbor];
                  ++count;
                }
              }
            };
            add_neighbors(reach);
            if (reach > 1) {
              // The far four alone would smooth each of reach * reach interleaved grids
              // by itself; the near four tie them together.
              add_neighbors(1);
            }
            const double average_x = static_cast<double>(sum_x) / count;
            const double average_y = static_cast<double>(sum_y) / count;
            displacement_x_256_[index] = clamp_field_value(std::llround(
                saved_x[own] + (average_x - saved_x[own]) * weight));
            displacement_y_256_[index] = clamp_field_value(std::llround(
                saved_y[own] + (average_y - saved_y[own]) * weight));
            break;
          }
          case LiquifyTool::TwirlClockwise:
          case LiquifyTool::TwirlCounterClockwise: {
            const double direction =
                tool == LiquifyTool::TwirlClockwise ? -1.0 : 1.0;
            const double angle = direction * 12.0 * kPi / 180.0 * weight;
            const double cosine = std::cos(angle);
            const double sine = std::sin(angle);
            const double source_x = relative_x * cosine - relative_y * sine;
            const double source_y = relative_x * sine + relative_y * cosine;
            add_offset(source_x - relative_x, source_y - relative_y);
            break;
          }
          case LiquifyTool::Pucker:
            add_offset(relative_x * 0.12 * weight,
                       relative_y * 0.12 * weight);
            break;
          case LiquifyTool::Bloat:
            add_offset(-relative_x * 0.12 * weight,
                       -relative_y * 0.12 * weight);
            break;
          case LiquifyTool::FreezeMask:
          case LiquifyTool::ThawMask:
            break;
        }
      }
    }
  };
  const bool parallel = static_cast<std::int64_t>(last_column - first_column + 1) * (last_row - first_row + 1) >=
                        kParallelDabNodes;
  for_row_strips(first_row, last_row + 1, parallel, work_rows);
}

void LiquifyMesh::reconstruct(double amount_percent) {
  note_changed_nodes(0, 0, columns_ - 1, rows_ - 1);
  const double amount = std::clamp(amount_percent, 0.0, 100.0) / 100.0;
  for (std::size_t index = 0; index < freeze_mask_.size(); ++index) {
    if (displacement_x_256_[index] == 0 && displacement_y_256_[index] == 0) {
      continue;  // nothing to move back
    }
    const double keep = 1.0 - amount * (1.0 - static_cast<double>(freeze_mask_[index]) / 255.0);
    displacement_x_256_[index] = clamp_field_value(std::llround(displacement_x_256_[index] * keep));
    displacement_y_256_[index] = clamp_field_value(std::llround(displacement_y_256_[index] * keep));
  }
}

void LiquifyMesh::reset() {
  std::fill(displacement_x_256_.begin(), displacement_x_256_.end(), 0);
  std::fill(displacement_y_256_.begin(), displacement_y_256_.end(), 0);
  std::fill(freeze_mask_.begin(), freeze_mask_.end(), std::uint8_t{0});
  may_have_frozen_nodes_ = false;
  note_changed_nodes(0, 0, columns_ - 1, rows_ - 1);
}

std::array<double, 2> LiquifyMesh::displacement_at(double x, double y) const {
  if (width_ <= 0 || height_ <= 0) {
    return {0.0, 0.0};
  }
  const int sample_x = std::clamp(static_cast<int>(std::lround(x)), 0, width_ - 1);
  const int sample_y = std::clamp(static_cast<int>(std::lround(y)), 0, height_ - 1);
  return {static_cast<double>(bilinear_field(displacement_x_256_, columns_, rows_,
                                             sample_x, sample_y, width_, height_)) /
              kFieldScale,
          static_cast<double>(bilinear_field(displacement_y_256_, columns_, rows_,
                                             sample_x, sample_y, width_, height_)) /
              kFieldScale};
}

double LiquifyMesh::freeze_strength_at(double x, double y) const {
  return bilinear_mask(freeze_mask_, columns_, rows_, x, y, width_, height_) /
         255.0;
}

void LiquifyMesh::freeze_mask_region(int target_width, int target_height, Rect region, std::uint8_t* out,
                                     std::size_t stride) const {
  if (out == nullptr || region.width <= 0 || region.height <= 0) {
    return;
  }
  const auto row_bytes = static_cast<std::size_t>(region.width);
  if (!may_have_frozen_nodes_ || columns_ < 2 || rows_ < 2 || target_width <= 0 || target_height <= 0) {
    for (int row = 0; row < region.height; ++row) {
      std::fill_n(out + static_cast<std::size_t>(row) * stride, row_bytes, std::uint8_t{0});
    }
    return;
  }
  // bilinear_mask's node and fraction for each coordinate, worked out once an axis.
  struct Span {
    int node{0};
    double fraction{0.0};
  };
  const auto spans = [](int nodes, int target, int first, int count) {
    std::vector<Span> result(static_cast<std::size_t>(count));
    for (int offset = 0; offset < count; ++offset) {
      const double position = static_cast<double>(std::clamp(first + offset, 0, target - 1));
      const double grid = target <= 1 ? 0.0 : position * (nodes - 1) / (target - 1);
      const int node = std::min(static_cast<int>(grid), nodes - 2);
      result[static_cast<std::size_t>(offset)] = {node, grid - node};
    }
    return result;
  };
  const auto spans_x = spans(columns_, target_width, region.x, region.width);
  const auto spans_y = spans(rows_, target_height, region.y, region.height);
  for (int row = 0; row < region.height; ++row) {
    const auto& span_y = spans_y[static_cast<std::size_t>(row)];
    const auto* top = freeze_mask_.data() + node_index(0, span_y.node);
    const auto* bottom = top + columns_;
    auto* target = out + static_cast<std::size_t>(row) * stride;
    for (int column = 0; column < region.width; ++column) {
      const auto& span_x = spans_x[static_cast<std::size_t>(column)];
      const auto top_left = top[span_x.node];
      const auto top_right = top[span_x.node + 1];
      const auto bottom_left = bottom[span_x.node];
      const auto bottom_right = bottom[span_x.node + 1];
      if ((top_left | top_right | bottom_left | bottom_right) == 0U) {
        target[column] = 0;
        continue;
      }
      const double upper = top_left * (1.0 - span_x.fraction) + top_right * span_x.fraction;
      const double lower = bottom_left * (1.0 - span_x.fraction) + bottom_right * span_x.fraction;
      target[column] = static_cast<std::uint8_t>(
          std::clamp(std::lround(upper * (1.0 - span_y.fraction) + lower * span_y.fraction), 0L, 255L));
    }
  }
}

std::optional<PixelBuffer> LiquifyMesh::render(
    const PixelBuffer& source, ProgressCallback progress) const {
  return render_region(source, Rect{0, 0, source.width(), source.height()}, std::move(progress));
}

std::optional<PixelBuffer> LiquifyMesh::render_region(
    const PixelBuffer& source, Rect region, ProgressCallback progress) const {
  if (source.empty() || source.format().bit_depth != BitDepth::UInt8 ||
      (source.format().channels != 3 && source.format().channels != 4) ||
      width_ <= 0 || height_ <= 0) {
    throw std::invalid_argument(PATCHY_TRANSLATE_NOOP("QObject", "Liquify requires RGB or RGBA UInt8 pixels"));
  }
  const int width = source.width();
  const int height = source.height();
  const int first_column = std::clamp(region.x, 0, width);
  const int first_row = std::clamp(region.y, 0, height);
  const int column_count =
      static_cast<int>(std::clamp<std::int64_t>(static_cast<std::int64_t>(region.x) + region.width, first_column,
                                                width)) -
      first_column;
  const int row_count =
      static_cast<int>(std::clamp<std::int64_t>(static_cast<std::int64_t>(region.y) + region.height, first_row,
                                                height)) -
      first_row;
  if (column_count <= 0 || row_count <= 0) {
    return PixelBuffer{};
  }
  const int end_row = first_row + row_count;
  PixelBuffer output(column_count, row_count, source.format());
  const auto spans_x = grid_spans(columns_, width, first_column, column_count);
  const auto spans_y = grid_spans(rows_, height, first_row, row_count);
  RenderContext context{displacement_x_256_,
                        displacement_y_256_,
                        columns_,
                        spans_x,
                        spans_y,
                        width,
                        height,
                        first_column,
                        column_count,
                        first_row,
                        source.format().channels,
                        std::max(1, width_ - 1),
                        std::max(1, height_ - 1),
                        source.data().data(),
                        source.stride_bytes(),
                        // Detach on this thread: workers write through the raw pointer.
                        output.data().data(),
                        output.stride_bytes()};

  // Rows render in independent strips; progress and cancellation are checked on this
  // thread between bands, so a cancelled render stops within one band.
  const int workers = max_blocking_fanout_workers(std::clamp(hardware_worker_threads(), 1, 16));
  const bool parallel = workers >= 2 && static_cast<std::int64_t>(column_count) * row_count >= kParallelPixels;
  // With a progress callback the rows go in bands, so a cancel stops within one; without
  // one (the workspace's own renders) a parallel render is a single fan-out.
  const int band_rows = !parallel ? 64 : progress ? std::max(workers * 4, (row_count + 15) / 16) : row_count;
  for (int band = first_row; band < end_row; band += band_rows) {
    if (progress && !progress(band - first_row, row_count)) {
      return std::nullopt;
    }
    const int band_end = std::min(end_row, band + band_rows);
    if (!parallel) {
      render_rows(context, band, band_end);
      continue;
    }
    const int strip_rows = (band_end - band + workers - 1) / workers;
    std::vector<std::future<void>> strips;
    for (int start = band + strip_rows; start < band_end; start += strip_rows) {
      strips.push_back(std::async(std::launch::async, render_rows, std::cref(context), start,
                                  std::min(band_end, start + strip_rows)));
    }
    render_rows(context, band, std::min(band_end, band + strip_rows));
    for (auto& strip : strips) {
      strip.get();
    }
  }
  if (progress && !progress(row_count, row_count)) {
    return std::nullopt;
  }
  return output;
}

}  // namespace patchy
