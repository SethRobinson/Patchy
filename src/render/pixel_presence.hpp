#pragma once

#include "core/layer.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace patchy {

// One bit per pixel (or per block of pixels): whether anything there is not fully
// transparent. Rows are padded to whole 64-bit words; bit x of a row is in word x / 64.
struct PixelPresenceLevel {
  std::int32_t width{0};
  std::int32_t height{0};
  std::size_t words_per_row{0};
  std::vector<std::uint64_t> words;

  [[nodiscard]] std::span<const std::uint64_t> row(std::int32_t y) const noexcept {
    return {words.data() + static_cast<std::size_t>(y) * words_per_row, words_per_row};
  }
  [[nodiscard]] bool test(std::int32_t x, std::int32_t y) const noexcept {
    return x >= 0 && y >= 0 && x < width && y < height &&
           ((row(y)[static_cast<std::size_t>(x) / 64U] >> (static_cast<unsigned>(x) % 64U)) & 1U) != 0;
  }
};

// Where a layer's own pixels are not fully transparent (View > Show > Painted Pixel
// Outline, docs/painted-pixel-outline.md). Level 0 is full resolution; each further
// level halves both sides, rounding up, and a block is set when ANY pixel in it is:
// never an average, so a lone 1/255 pixel survives to the last level (one block).
struct PixelPresence {
  std::vector<PixelPresenceLevel> levels;

  [[nodiscard]] bool empty() const noexcept { return levels.empty(); }
};

// Whether the layer has an alpha channel to look at: a Pixel layer (text, shape and
// Smart Object layers keep their raster the same way) with four channels.
[[nodiscard]] bool layer_has_pixel_presence(const Layer& layer) noexcept;

// Scans `local_rect` of the layer's pixels (layer coordinates, clipped to the buffer) at
// their stored bit depth: any alpha above zero counts, even one that rounds to 0 in 8
// bits. Enabled layer and vector masks remove what they hide completely. Opacity, fill,
// effects and clipping are ignored. Empty when nothing can be scanned or every pixel
// is transparent. Deterministic whatever the worker split.
[[nodiscard]] PixelPresence build_pixel_presence(const Layer& layer, Rect local_rect);

}  // namespace patchy
