// The Painted Pixel Outline's presence bits (docs/painted-pixel-outline.md): any alpha
// above zero at the stored bit depth, enabled masks, and a pyramid that keeps the maximum.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "render/pixel_presence.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace {

using patchy::BitDepth;
using patchy::ColorMode;
using patchy::Layer;
using patchy::PixelBuffer;
using patchy::PixelFormat;
using patchy::Rect;

PixelBuffer transparent(std::int32_t width, std::int32_t height, PixelFormat format = PixelFormat::rgba8()) {
  PixelBuffer pixels(width, height, format);
  pixels.clear(0);
  return pixels;
}

template <typename Sample>
void set_alpha(PixelBuffer& pixels, std::int32_t x, std::int32_t y, Sample value) {
  std::memcpy(pixels.pixel(x, y) + 3U * sizeof(Sample), &value, sizeof(Sample));
}

Layer layer_with(PixelBuffer pixels) {
  return Layer(1, "Element", std::move(pixels));
}

std::int64_t set_count(const patchy::PixelPresenceLevel& level) {
  std::int64_t count = 0;
  for (std::int32_t y = 0; y < level.height; ++y) {
    for (std::int32_t x = 0; x < level.width; ++x) {
      count += level.test(x, y) ? 1 : 0;
    }
  }
  return count;
}

void pixel_presence_finds_the_smallest_alpha_at_every_bit_depth() {
  auto eight = transparent(70, 9);
  set_alpha<std::uint8_t>(eight, 65, 4, 1);
  auto sixteen = transparent(70, 9, PixelFormat{ColorMode::RGB, BitDepth::UInt16, 4});
  set_alpha<std::uint16_t>(sixteen, 65, 4, 1);  // 1/65535: 0 once rounded to 8 bits
  auto deep = transparent(70, 9, PixelFormat{ColorMode::RGB, BitDepth::Float32, 4});
  set_alpha<float>(deep, 65, 4, 1.0e-6F);
  set_alpha<float>(deep, 3, 3, -0.5F);
  set_alpha<float>(deep, 4, 3, std::numeric_limits<float>::quiet_NaN());
  for (auto* pixels : {&eight, &sixteen, &deep}) {
    const auto layer = layer_with(*pixels);
    const auto presence = patchy::build_pixel_presence(layer, Rect::from_size(70, 9));
    CHECK(!presence.empty());
    if (presence.empty()) {
      continue;
    }
    CHECK(presence.levels.front().width == 70 && presence.levels.front().height == 9);
    CHECK(presence.levels.front().test(65, 4));
    CHECK(set_count(presence.levels.front()) == 1);
  }
}

void pixel_presence_pyramid_keeps_every_lone_pixel() {
  // Odd sizes, so the last block of most levels is a partial one.
  constexpr std::int32_t kWidth = 1031;
  constexpr std::int32_t kHeight = 517;
  const std::vector<std::pair<std::int32_t, std::int32_t>> points{
      {0, 0}, {kWidth - 1, 0}, {0, kHeight - 1}, {kWidth - 1, kHeight - 1}, {63, 64}, {64, 63}, {127, 300}, {640, 255}};
  for (const auto& [x, y] : points) {
    auto pixels = transparent(kWidth, kHeight);
    set_alpha<std::uint8_t>(pixels, x, y, 1);
    const auto presence = patchy::build_pixel_presence(layer_with(std::move(pixels)), Rect::from_size(kWidth, kHeight));
    CHECK(presence.levels.size() == 12U);
    for (std::size_t level = 0; level < presence.levels.size(); ++level) {
      const auto shift = static_cast<int>(level);
      CHECK(presence.levels[level].test(x >> shift, y >> shift));
      CHECK(set_count(presence.levels[level]) == 1);
    }
    CHECK(presence.levels.back().width == 1 && presence.levels.back().height == 1);
  }
}

void pixel_presence_scans_only_the_given_part_and_needs_alpha() {
  auto pixels = transparent(40, 30);
  set_alpha<std::uint8_t>(pixels, 5, 5, 200);
  set_alpha<std::uint8_t>(pixels, 20, 10, 1);
  const auto layer = layer_with(pixels);
  const auto part = patchy::build_pixel_presence(layer, Rect{10, 8, 100, 100});  // clipped to the buffer
  CHECK(!part.empty());
  if (!part.empty()) {
    CHECK(part.levels.front().width == 30 && part.levels.front().height == 22);
    CHECK(part.levels.front().test(10, 2));
    CHECK(set_count(part.levels.front()) == 1);
  }
  CHECK(patchy::build_pixel_presence(layer, Rect{25, 15, 10, 10}).empty());
  CHECK(patchy::build_pixel_presence(layer, Rect{40, 0, 5, 5}).empty());
  CHECK(patchy::build_pixel_presence(layer, Rect{}).empty());

  const auto background = layer_with(transparent(16, 16, PixelFormat::rgb8()));
  CHECK(!patchy::layer_has_pixel_presence(background));
  CHECK(patchy::build_pixel_presence(background, Rect::from_size(16, 16)).empty());
}

void pixel_presence_applies_enabled_masks_at_the_layer_place() {
  auto pixels = transparent(100, 80);
  set_alpha<std::uint8_t>(pixels, 10, 10, 255);
  set_alpha<std::uint8_t>(pixels, 60, 50, 1);
  auto layer = layer_with(std::move(pixels));
  layer.set_bounds(Rect{200, 300, 100, 80});
  PixelBuffer mask(100, 80, PixelFormat::gray8());
  mask.clear(0);
  *mask.pixel(60, 50) = 1;  // barely shown is still shown
  layer.set_mask(patchy::LayerMask{layer.bounds(), mask, 255, false});
  auto presence = patchy::build_pixel_presence(layer, Rect::from_size(100, 80));
  CHECK(!presence.empty());
  if (!presence.empty()) {
    CHECK(!presence.levels.front().test(10, 10));
    CHECK(presence.levels.front().test(60, 50));
  }
  layer.set_mask(patchy::LayerMask{layer.bounds(), mask, 255, true});  // disabled
  presence = patchy::build_pixel_presence(layer, Rect::from_size(100, 80));
  CHECK(!presence.empty() && set_count(presence.levels.front()) == 2);
}

void pixel_presence_parallel_scan_matches_a_per_pixel_check() {
  constexpr std::int32_t kWidth = 1500;
  constexpr std::int32_t kHeight = 900;  // large enough for workers
  auto pixels = transparent(kWidth, kHeight);
  std::uint32_t state = 12345;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      state = state * 1664525U + 1013904223U;
      if ((state >> 24U) < 8U) {
        set_alpha<std::uint8_t>(pixels, x, y, static_cast<std::uint8_t>(1U + (state >> 16U) % 3U));
      }
    }
  }
  const auto layer = layer_with(pixels);
  const auto presence = patchy::build_pixel_presence(layer, Rect::from_size(kWidth, kHeight));
  CHECK(!presence.empty());
  if (presence.empty()) {
    return;
  }
  bool same = true;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      same = same && presence.levels.front().test(x, y) == (std::as_const(pixels).pixel(x, y)[3] != 0);
    }
  }
  CHECK(same);
  for (std::size_t level = 1; level < presence.levels.size(); ++level) {
    const auto& finer = presence.levels[level - 1];
    const auto& coarser = presence.levels[level];
    bool maximum = true;
    for (std::int32_t y = 0; y < coarser.height; ++y) {
      for (std::int32_t x = 0; x < coarser.width; ++x) {
        const bool any = finer.test(2 * x, 2 * y) || finer.test(2 * x + 1, 2 * y) || finer.test(2 * x, 2 * y + 1) ||
                         finer.test(2 * x + 1, 2 * y + 1);
        maximum = maximum && coarser.test(x, y) == any;
      }
    }
    CHECK(maximum);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> pixel_presence_tests() {
  return {
      {"pixel_presence_finds_the_smallest_alpha_at_every_bit_depth",
       pixel_presence_finds_the_smallest_alpha_at_every_bit_depth},
      {"pixel_presence_pyramid_keeps_every_lone_pixel", pixel_presence_pyramid_keeps_every_lone_pixel},
      {"pixel_presence_scans_only_the_given_part_and_needs_alpha",
       pixel_presence_scans_only_the_given_part_and_needs_alpha},
      {"pixel_presence_applies_enabled_masks_at_the_layer_place",
       pixel_presence_applies_enabled_masks_at_the_layer_place},
      {"pixel_presence_parallel_scan_matches_a_per_pixel_check",
       pixel_presence_parallel_scan_matches_a_per_pixel_check},
  };
}
