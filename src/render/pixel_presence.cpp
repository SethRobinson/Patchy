#include "render/pixel_presence.hpp"

#include "core/layer_render_utils.hpp"
#include "core/worker_budget.hpp"
#include "render/layer_render_facade.hpp"

#include <algorithm>
#include <cstring>
#include <future>
#include <optional>
#include <utility>

namespace patchy {
namespace {

// Rows per mask coverage plane (one float per pixel), so a masked scan of a large layer
// never holds a plane of the whole layer.
constexpr std::int32_t kMaskBandRows = 32;

template <typename Sample>
void scan_alpha_row(const std::uint8_t* row, std::int32_t first, std::int32_t count, std::size_t channels,
                    std::uint64_t* out) {
  const auto step = channels * sizeof(Sample);
  const auto* alpha = row + static_cast<std::size_t>(first) * step + 3U * sizeof(Sample);
  for (std::int32_t x = 0; x < count;) {
    const auto bits = std::min<std::int32_t>(64, count - x);
    std::uint64_t word = 0;
    for (std::int32_t bit = 0; bit < bits; ++bit, alpha += step) {
      Sample value{};
      std::memcpy(&value, alpha, sizeof(Sample));
      word |= static_cast<std::uint64_t>(value > Sample{}) << static_cast<unsigned>(bit);
    }
    *out++ = word;
    x += bits;
  }
}

// Bits 0, 2, 4, ... of `value`, packed into the low 32 bits.
std::uint64_t pack_even_bits(std::uint64_t value) noexcept {
  value &= 0x5555555555555555ULL;
  value = (value | (value >> 1U)) & 0x3333333333333333ULL;
  value = (value | (value >> 2U)) & 0x0f0f0f0f0f0f0f0fULL;
  value = (value | (value >> 4U)) & 0x00ff00ff00ff00ffULL;
  value = (value | (value >> 8U)) & 0x0000ffff0000ffffULL;
  value = (value | (value >> 16U)) & 0x00000000ffffffffULL;
  return value;
}

PixelPresenceLevel make_level(std::int32_t width, std::int32_t height) {
  PixelPresenceLevel level;
  level.width = width;
  level.height = height;
  level.words_per_row = (static_cast<std::size_t>(width) + 63U) / 64U;
  level.words.assign(level.words_per_row * static_cast<std::size_t>(height), 0);
  return level;
}

PixelPresenceLevel halved_level(const PixelPresenceLevel& source) {
  auto level = make_level((source.width + 1) / 2, (source.height + 1) / 2);
  for (std::int32_t y = 0; y < source.height; ++y) {
    const auto in = source.row(y);
    auto* out = level.words.data() + static_cast<std::size_t>(y / 2) * level.words_per_row;
    for (std::size_t word = 0; word < in.size(); ++word) {
      // Each pair of bits folds onto its even bit; the padding bits are zero.
      out[word / 2U] |= pack_even_bits(in[word] | (in[word] >> 1U)) << (word % 2U == 0 ? 0U : 32U);
    }
  }
  return level;
}

}  // namespace

bool layer_has_pixel_presence(const Layer& layer) noexcept {
  return layer.kind() == LayerKind::Pixel && !layer.pixels().empty() && layer.pixels().format().channels >= 4;
}

PixelPresence build_pixel_presence(const Layer& layer, Rect local_rect) {
  if (!layer_has_pixel_presence(layer)) {
    return {};
  }
  const auto& pixels = layer.pixels();
  const auto left = std::max(local_rect.x, 0);
  const auto top = std::max(local_rect.y, 0);
  const auto right = std::min(local_rect.x + local_rect.width, pixels.width());
  const auto bottom = std::min(local_rect.y + local_rect.height, pixels.height());
  if (left >= right || top >= bottom) {
    return {};
  }
  const auto width = right - left;
  const auto height = bottom - top;
  const auto format = pixels.format();
  const auto channels = static_cast<std::size_t>(format.channels);
  const bool masked =
      (layer.mask().has_value() && !layer.mask()->disabled) || layer_has_enabled_vector_mask(layer);
  const auto bounds = layer.bounds();

  auto base = make_level(width, height);
  const auto scan_rows = [&](std::int32_t begin, std::int32_t end) {
    for (auto y = begin; y < end; ++y) {
      const auto* row = pixels.row(top + y).data();
      auto* out = base.words.data() + static_cast<std::size_t>(y) * base.words_per_row;
      switch (format.bit_depth) {
        case BitDepth::UInt8:
          scan_alpha_row<std::uint8_t>(row, left, width, channels, out);
          break;
        case BitDepth::UInt16:
          scan_alpha_row<std::uint16_t>(row, left, width, channels, out);
          break;
        case BitDepth::Float32:
          scan_alpha_row<float>(row, left, width, channels, out);  // NaN compares false
          break;
      }
    }
    if (!masked) {
      return;
    }
    for (auto band = begin; band < end; band += kMaskBandRows) {
      const auto rows = std::min(kMaskBandRows, end - band);
      const auto plane = render_detail::build_mask_coverage_plane(
          layer, Rect{bounds.x + left, bounds.y + top + band, width, rows}, std::nullopt);
      const auto* coverage = plane.data();
      for (auto y = band; y < band + rows; ++y, coverage += width) {
        auto* out = base.words.data() + static_cast<std::size_t>(y) * base.words_per_row;
        for (std::int32_t x = 0; x < width; ++x) {
          if (!(coverage[x] > 0.0F)) {
            out[static_cast<std::size_t>(x) / 64U] &= ~(std::uint64_t{1} << (static_cast<unsigned>(x) % 64U));
          }
        }
      }
    }
  };

  // Workers write only their own rows, so the split never changes the result.
  constexpr std::int32_t kMinRowsPerWorker = 64;
  constexpr std::int64_t kMinParallelPixels = 512 * 1024;
  const int wanted = std::clamp(std::min(hardware_worker_threads(), height / kMinRowsPerWorker), 1, 16);
  const int workers =
      static_cast<std::int64_t>(width) * height < kMinParallelPixels ? 1 : max_blocking_fanout_workers(wanted);
  if (workers < 2) {
    scan_rows(0, height);
  } else {
    const auto rows_per_worker = (height + workers - 1) / workers;
    std::vector<std::future<void>> jobs;
    jobs.reserve(static_cast<std::size_t>(workers));
    for (std::int32_t begin = 0; begin < height; begin += rows_per_worker) {
      const auto end = std::min(height, begin + rows_per_worker);
      jobs.push_back(std::async(std::launch::async, [&scan_rows, begin, end] { scan_rows(begin, end); }));
    }
    for (auto& job : jobs) {
      job.get();
    }
  }
  if (std::all_of(base.words.begin(), base.words.end(), [](std::uint64_t word) { return word == 0; })) {
    return {};
  }

  PixelPresence presence;
  presence.levels.push_back(std::move(base));
  while (presence.levels.back().width > 1 || presence.levels.back().height > 1) {
    auto next = halved_level(presence.levels.back());
    presence.levels.push_back(std::move(next));
  }
  return presence;
}

}  // namespace patchy
