#include "core/floating_selection.hpp"

#include "core/pixel_depth.hpp"
#include "core/rect_utils.hpp"
#include "core/worker_budget.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <future>
#include <vector>

namespace patchy {

namespace {

PixelFormat rgba_at_depth(BitDepth depth) noexcept {
  return with_bit_depth(PixelFormat::rgba8(), depth);
}

// Runs rows(begin, end) over [row_begin, row_end): on worker strips when the walk is large,
// the first strip on the calling thread. Each row's result depends on that row alone, so the
// strips write what one walk writes. The caller detaches every buffer the rows write before
// the call (docs/performance.md, "Parallel strip rendering").
template <typename Rows>
void run_rows_in_strips(std::int32_t row_begin, std::int32_t row_end, std::int64_t row_pixels, Rows&& rows) {
  constexpr std::int64_t kParallelPixels = 64 * 1024;
  constexpr std::int32_t kMinRowsPerStrip = 16;
  const auto count = row_end - row_begin;
  if (count <= 0) {
    return;
  }
  int workers = 1;
  if (count >= 2 * kMinRowsPerStrip && static_cast<std::int64_t>(count) * row_pixels >= kParallelPixels) {
    workers = max_blocking_fanout_workers(std::clamp(std::min(count / kMinRowsPerStrip, hardware_worker_threads()), 1, 16));
  }
  if (workers < 2) {
    rows(row_begin, row_end);
    return;
  }
  const auto strip_rows = (count + workers - 1) / workers;
  std::vector<std::future<void>> strips;
  strips.reserve(static_cast<std::size_t>(workers) - 1U);
  for (auto start = row_begin + strip_rows; start < row_end; start += strip_rows) {
    const auto end = std::min(row_end, start + strip_rows);
    strips.push_back(std::async(std::launch::async, [&rows, start, end] { rows(start, end); }));
  }
  rows(row_begin, std::min(row_end, row_begin + strip_rows));
  for (auto& strip : strips) {
    strip.get();
  }
}

// Whether loading a row of this buffer as floats and storing it again returns its bytes: an
// 8-bit sample is a whole float, and a 16-bit one comes back within a hundredth of itself
// before the rounding. A 32-bit sample is scaled both ways and may not.
[[nodiscard]] bool row_round_trip_is_exact(const PixelBuffer& buffer) noexcept {
  const auto depth = buffer.format().bit_depth;
  return (depth == BitDepth::UInt8 || depth == BitDepth::UInt16) && deep_domain_for(depth) == DeepDomain::Encoded;
}

}  // namespace

LiftedSelection lift_selected_pixels(const PixelBuffer& pixels, Rect bounds, const PixelBuffer& coverage,
                                     Rect coverage_bounds,
                                     const std::optional<std::array<std::uint8_t, 3>>& fill) {
  LiftedSelection result;
  if (pixels.empty() || pixels.format().channels < 3) {
    return result;
  }
  const auto depth = pixels.format().bit_depth;
  const auto domain = deep_domain_for(depth);
  // A hole turns transparent, so a layer without alpha gains it; a filled hole
  // keeps the layer's own format.
  result.remainder = fill.has_value() || pixels.format().channels >= 4
                         ? pixels
                         : PixelBuffer(pixels.width(), pixels.height(), rgba_at_depth(depth));
  // Every buffer the strips write is detached here, on the calling thread.
  (void)result.remainder.data();
  if (!fill.has_value() && pixels.format().channels < 4) {
    run_rows_in_strips(0, pixels.height(), pixels.width(), [&](std::int32_t row_begin, std::int32_t row_end) {
      std::vector<float> row(static_cast<std::size_t>(pixels.width()) * 4U);
      for (auto y = row_begin; y < row_end; ++y) {
        load_rgba_row(pixels, y, 0, pixels.width(), domain, row);
        store_rgba_row(result.remainder, y, 0, pixels.width(), domain, row);
      }
    });
  }
  const bool coverage_usable = !coverage.empty() && coverage.format() == PixelFormat::gray8() &&
                               coverage.width() == coverage_bounds.width &&
                               coverage.height() == coverage_bounds.height;
  const auto rect = coverage_usable ? intersect_rect(intersect_rect(coverage_bounds, bounds),
                                                     Rect{bounds.x, bounds.y, pixels.width(), pixels.height()})
                                    : Rect{};
  if (rect.empty()) {
    return result;
  }
  result.floating_bounds = rect;
  result.floating = PixelBuffer(rect.width, rect.height, rgba_at_depth(depth));

  std::array<float, 3> fill_value{};
  if (fill.has_value()) {
    for (std::size_t c = 0; c < 3U; ++c) {
      const auto byte = static_cast<float>((*fill)[c]);
      fill_value[c] = domain == DeepDomain::Linear
                          ? static_cast<float>(srgb_decode(static_cast<double>(byte) / 255.0) * 255.0)
                          : byte;
    }
  }
  (void)result.floating.data();
  const PixelBuffer& remainder_before = result.remainder;
  run_rows_in_strips(rect.y, rect.y + rect.height, rect.width, [&](std::int32_t row_begin, std::int32_t row_end) {
    std::vector<float> row(static_cast<std::size_t>(rect.width) * 4U);
    std::vector<float> lifted(row.size());
    for (auto y = row_begin; y < row_end; ++y) {
      load_rgba_row(remainder_before, y - bounds.y, rect.x - bounds.x, rect.width, domain, row);
      const auto selected = coverage.row(y - coverage_bounds.y);
      for (std::int32_t x = 0; x < rect.width; ++x) {
        const auto i = static_cast<std::size_t>(x) * 4U;
        const auto amount =
            static_cast<float>(selected[static_cast<std::size_t>(rect.x - coverage_bounds.x + x)]) / 255.0F;
        lifted[i] = row[i];
        lifted[i + 1U] = row[i + 1U];
        lifted[i + 2U] = row[i + 2U];
        lifted[i + 3U] = row[i + 3U] * amount;
        if (amount <= 0.0F) {
          continue;
        }
        if (fill.has_value()) {
          for (std::size_t c = 0; c < 3U; ++c) {
            row[i + c] = fill_value[c] * amount + row[i + c] * (1.0F - amount);
          }
        } else {
          row[i + 3U] *= 1.0F - amount;
        }
      }
      store_rgba_row(result.floating, y - rect.y, 0, rect.width, domain, lifted);
      store_rgba_row(result.remainder, y - bounds.y, rect.x - bounds.x, rect.width, domain, row);
    }
  });
  return result;
}

PixelBuffer composite_floating_pixels(const PixelBuffer& base, Rect base_bounds, const PixelBuffer& floating,
                                      Rect floating_bounds, Rect output_bounds, bool preserve_alpha) {
  if (base.empty() || output_bounds.empty()) {
    return {};
  }
  const auto depth = base.format().bit_depth;
  const auto domain = deep_domain_for(depth);
  PixelBuffer output(output_bounds.width, output_bounds.height, base.format());
  output.clear(0);
  base_bounds.width = std::min(base_bounds.width, base.width());
  base_bounds.height = std::min(base_bounds.height, base.height());
  const bool floating_usable = !floating.empty() && floating.format().channels >= 3 &&
                               floating.format().bit_depth == depth;
  if (floating_usable) {
    floating_bounds.width = std::min(floating_bounds.width, floating.width());
    floating_bounds.height = std::min(floating_bounds.height, floating.height());
  }
  const auto base_part = intersect_rect(base_bounds, output_bounds);
  const auto floating_part = floating_usable ? intersect_rect(floating_bounds, output_bounds) : Rect{};
  // Where the floating pixels do not reach, a pixel is the base's: loaded and stored again by
  // the reference, which returns its bytes at these depths, so those are copied. The floating
  // pixels' own columns keep the reference's row math. A commit composites over the whole
  // layer for a selection that covers part of it.
  const bool copy_base = base.format().channels >= 3 && row_round_trip_is_exact(base);
  const auto pixel_bytes = bytes_per_pixel(base.format());
  // The part of a row the float math covers: the floating columns, or the whole row.
  const auto walk_x = copy_base ? floating_part.x : output_bounds.x;
  const auto walk_width = copy_base ? floating_part.width : output_bounds.width;
  const auto base_in_walk = intersect_rect(base_part, Rect{walk_x, output_bounds.y, walk_width, output_bounds.height});

  (void)output.data();  // detached here, on the calling thread, before the strips write
  run_rows_in_strips(output_bounds.y, output_bounds.y + output_bounds.height, output_bounds.width,
                     [&](std::int32_t row_begin, std::int32_t row_end) {
    std::vector<float> row(static_cast<std::size_t>(std::max(0, walk_width)) * 4U);
    std::vector<float> top(static_cast<std::size_t>(std::max(0, floating_part.width)) * 4U);
    for (auto y = row_begin; y < row_end; ++y) {
      const bool has_base = !base_part.empty() && y >= base_part.y && y < base_part.y + base_part.height;
      const bool has_floating =
          !floating_part.empty() && y >= floating_part.y && y < floating_part.y + floating_part.height;
      if (copy_base) {
        if (has_base) {
          std::memcpy(output.row(y - output_bounds.y).data() +
                          static_cast<std::size_t>(base_part.x - output_bounds.x) * pixel_bytes,
                      base.row(y - base_bounds.y).data() +
                          static_cast<std::size_t>(base_part.x - base_bounds.x) * pixel_bytes,
                      static_cast<std::size_t>(base_part.width) * pixel_bytes);
        }
        if (!has_floating) {
          continue;
        }
      }
      std::fill(row.begin(), row.end(), 0.0F);
      if (has_base && !base_in_walk.empty()) {
        load_rgba_row(base, y - base_bounds.y, base_in_walk.x - base_bounds.x, base_in_walk.width, domain,
                      std::span<float>(row).subspan(static_cast<std::size_t>(base_in_walk.x - walk_x) * 4U,
                                                    static_cast<std::size_t>(base_in_walk.width) * 4U));
      }
      if (has_floating) {
        load_rgba_row(floating, y - floating_bounds.y, floating_part.x - floating_bounds.x, floating_part.width,
                      domain, top);
        for (std::int32_t x = 0; x < floating_part.width; ++x) {
          const auto* source = top.data() + static_cast<std::size_t>(x) * 4U;
          auto* destination = row.data() + static_cast<std::size_t>(floating_part.x - walk_x + x) * 4U;
          const auto source_alpha = std::clamp(source[3] / kDeepScale, 0.0F, 1.0F);
          if (source_alpha <= 0.0F) {
            continue;
          }
          if (preserve_alpha) {
            for (std::size_t c = 0; c < 3U; ++c) {
              destination[c] = source[c] * source_alpha + destination[c] * (1.0F - source_alpha);
            }
            continue;
          }
          const auto destination_alpha = std::clamp(destination[3] / kDeepScale, 0.0F, 1.0F);
          const auto below = destination_alpha * (1.0F - source_alpha);
          const auto alpha = source_alpha + below;
          for (std::size_t c = 0; c < 3U; ++c) {
            destination[c] = (source[c] * source_alpha + destination[c] * below) / alpha;
          }
          destination[3] = alpha * kDeepScale;
        }
      }
      if (walk_width > 0) {
        store_rgba_row(output, y - output_bounds.y, walk_x - output_bounds.x, walk_width, domain, row);
      }
    }
  });
  return output;
}

// The walks above before the strips and the copied rows: one thread, every pixel through the
// float rows. The tests compare the two byte for byte.
LiftedSelection lift_selected_pixels_reference(const PixelBuffer& pixels, Rect bounds, const PixelBuffer& coverage,
                                               Rect coverage_bounds,
                                               const std::optional<std::array<std::uint8_t, 3>>& fill) {
  LiftedSelection result;
  if (pixels.empty() || pixels.format().channels < 3) {
    return result;
  }
  const auto depth = pixels.format().bit_depth;
  const auto domain = deep_domain_for(depth);
  // A hole turns transparent, so a layer without alpha gains it; a filled hole
  // keeps the layer's own format.
  result.remainder = fill.has_value() || pixels.format().channels >= 4
                         ? pixels
                         : PixelBuffer(pixels.width(), pixels.height(), rgba_at_depth(depth));
  if (!fill.has_value() && pixels.format().channels < 4) {
    std::vector<float> row(static_cast<std::size_t>(pixels.width()) * 4U);
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      load_rgba_row(pixels, y, 0, pixels.width(), domain, row);
      store_rgba_row(result.remainder, y, 0, pixels.width(), domain, row);
    }
  }
  const bool coverage_usable = !coverage.empty() && coverage.format() == PixelFormat::gray8() &&
                               coverage.width() == coverage_bounds.width &&
                               coverage.height() == coverage_bounds.height;
  const auto rect = coverage_usable ? intersect_rect(intersect_rect(coverage_bounds, bounds),
                                                     Rect{bounds.x, bounds.y, pixels.width(), pixels.height()})
                                    : Rect{};
  if (rect.empty()) {
    return result;
  }
  result.floating_bounds = rect;
  result.floating = PixelBuffer(rect.width, rect.height, rgba_at_depth(depth));

  std::array<float, 3> fill_value{};
  if (fill.has_value()) {
    for (std::size_t c = 0; c < 3U; ++c) {
      const auto byte = static_cast<float>((*fill)[c]);
      fill_value[c] = domain == DeepDomain::Linear
                          ? static_cast<float>(srgb_decode(static_cast<double>(byte) / 255.0) * 255.0)
                          : byte;
    }
  }
  std::vector<float> row(static_cast<std::size_t>(rect.width) * 4U);
  std::vector<float> lifted(row.size());
  for (std::int32_t y = rect.y; y < rect.y + rect.height; ++y) {
    load_rgba_row(result.remainder, y - bounds.y, rect.x - bounds.x, rect.width, domain, row);
    const auto selected = coverage.row(y - coverage_bounds.y);
    for (std::int32_t x = 0; x < rect.width; ++x) {
      const auto i = static_cast<std::size_t>(x) * 4U;
      const auto amount =
          static_cast<float>(selected[static_cast<std::size_t>(rect.x - coverage_bounds.x + x)]) / 255.0F;
      lifted[i] = row[i];
      lifted[i + 1U] = row[i + 1U];
      lifted[i + 2U] = row[i + 2U];
      lifted[i + 3U] = row[i + 3U] * amount;
      if (amount <= 0.0F) {
        continue;
      }
      if (fill.has_value()) {
        for (std::size_t c = 0; c < 3U; ++c) {
          row[i + c] = fill_value[c] * amount + row[i + c] * (1.0F - amount);
        }
      } else {
        row[i + 3U] *= 1.0F - amount;
      }
    }
    store_rgba_row(result.floating, y - rect.y, 0, rect.width, domain, lifted);
    store_rgba_row(result.remainder, y - bounds.y, rect.x - bounds.x, rect.width, domain, row);
  }
  return result;
}

PixelBuffer composite_floating_pixels_reference(const PixelBuffer& base, Rect base_bounds, const PixelBuffer& floating,
                                                Rect floating_bounds, Rect output_bounds,
                                                bool preserve_alpha) {
  if (base.empty() || output_bounds.empty()) {
    return {};
  }
  const auto depth = base.format().bit_depth;
  const auto domain = deep_domain_for(depth);
  PixelBuffer output(output_bounds.width, output_bounds.height, base.format());
  output.clear(0);
  base_bounds.width = std::min(base_bounds.width, base.width());
  base_bounds.height = std::min(base_bounds.height, base.height());
  const bool floating_usable = !floating.empty() && floating.format().channels >= 3 &&
                               floating.format().bit_depth == depth;
  if (floating_usable) {
    floating_bounds.width = std::min(floating_bounds.width, floating.width());
    floating_bounds.height = std::min(floating_bounds.height, floating.height());
  }
  const auto base_part = intersect_rect(base_bounds, output_bounds);
  const auto floating_part = floating_usable ? intersect_rect(floating_bounds, output_bounds) : Rect{};

  std::vector<float> row(static_cast<std::size_t>(output_bounds.width) * 4U);
  std::vector<float> top(static_cast<std::size_t>(std::max(0, floating_part.width)) * 4U);
  for (std::int32_t y = output_bounds.y; y < output_bounds.y + output_bounds.height; ++y) {
    std::fill(row.begin(), row.end(), 0.0F);
    if (!base_part.empty() && y >= base_part.y && y < base_part.y + base_part.height) {
      load_rgba_row(base, y - base_bounds.y, base_part.x - base_bounds.x, base_part.width, domain,
                    std::span<float>(row).subspan(static_cast<std::size_t>(base_part.x - output_bounds.x) * 4U,
                                                  static_cast<std::size_t>(base_part.width) * 4U));
    }
    if (!floating_part.empty() && y >= floating_part.y && y < floating_part.y + floating_part.height) {
      load_rgba_row(floating, y - floating_bounds.y, floating_part.x - floating_bounds.x, floating_part.width,
                    domain, top);
      for (std::int32_t x = 0; x < floating_part.width; ++x) {
        const auto* source = top.data() + static_cast<std::size_t>(x) * 4U;
        auto* destination = row.data() + static_cast<std::size_t>(floating_part.x - output_bounds.x + x) * 4U;
        const auto source_alpha = std::clamp(source[3] / kDeepScale, 0.0F, 1.0F);
        if (source_alpha <= 0.0F) {
          continue;
        }
        if (preserve_alpha) {
          for (std::size_t c = 0; c < 3U; ++c) {
            destination[c] = source[c] * source_alpha + destination[c] * (1.0F - source_alpha);
          }
          continue;
        }
        const auto destination_alpha = std::clamp(destination[3] / kDeepScale, 0.0F, 1.0F);
        const auto below = destination_alpha * (1.0F - source_alpha);
        const auto alpha = source_alpha + below;
        for (std::size_t c = 0; c < 3U; ++c) {
          destination[c] = (source[c] * source_alpha + destination[c] * below) / alpha;
        }
        destination[3] = alpha * kDeepScale;
      }
    }
    store_rgba_row(output, y - output_bounds.y, 0, output_bounds.width, domain, row);
  }
  return output;
}

}  // namespace patchy
