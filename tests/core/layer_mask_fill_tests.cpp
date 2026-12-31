// A picture as a layer mask (GitHub issue 893, core/layer_mask_fill.hpp).
#include "core/document_depth.hpp"
#include "core/layer_mask_fill.hpp"
#include "core/pixel_depth.hpp"
#include "test_harness.hpp"
#include "core_test_support.hpp"
#include "test_groups.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace {

using patchy::BitDepth;
using patchy::LayerMask;
using patchy::PixelBuffer;
using patchy::PixelFormat;
using patchy::Rect;
using patchy::test::solid_rgba;

// One row, a pixel per color.
PixelBuffer rgba_row(const std::vector<std::array<std::uint8_t, 4>>& colors) {
  PixelBuffer picture(static_cast<std::int32_t>(colors.size()), 1, PixelFormat::rgba8());
  for (std::size_t x = 0; x < colors.size(); ++x) {
    auto* pixel = picture.pixel(static_cast<std::int32_t>(x), 0);
    for (std::size_t channel = 0; channel < 4U; ++channel) {
      pixel[channel] = colors[x][channel];
    }
  }
  return picture;
}

PixelBuffer gray(std::int32_t width, std::int32_t height, std::uint8_t value) {
  PixelBuffer pixels(width, height, PixelFormat::gray8());
  pixels.clear(value);
  return pixels;
}

LayerMask plain_mask(Rect bounds, std::uint8_t value, std::uint8_t outside) {
  LayerMask mask;
  mask.bounds = bounds;
  mask.pixels = gray(bounds.width, bounds.height, value);
  mask.default_color = outside;
  return mask;
}

// Coverage 0..255 at a document position, the value outside the bounds included.
double mask_at(const LayerMask& mask, std::int32_t x, std::int32_t y) {
  if (!mask.bounds.contains(x, y)) {
    return mask.default_color;
  }
  std::array<float, 1> value{};
  patchy::load_coverage_row(mask.pixels, y - mask.bounds.y, x - mask.bounds.x, 1, value);
  return value[0];
}

void layer_mask_fill_coverage_is_brightness_times_alpha() {
  const auto picture = rgba_row({{255, 255, 255, 255},
                                 {0, 0, 0, 255},
                                 {128, 128, 128, 255},
                                 {255, 255, 255, 0},
                                 {255, 255, 255, 128},
                                 {255, 0, 0, 255},
                                 {0, 255, 0, 255},
                                 {0, 0, 255, 255},
                                 {200, 100, 50, 255}});
  const std::array<int, 9> expected{255, 0, 128, 0, 128, 76, 150, 28, 124};
  const auto coverage = patchy::coverage_from_picture(picture, BitDepth::UInt8);
  CHECK(coverage.format() == PixelFormat::gray8());
  CHECK(coverage.width() == 9 && coverage.height() == 1);
  for (std::int32_t x = 0; x < 9; ++x) {
    CHECK(coverage.pixel(x, 0)[0] == expected[static_cast<std::size_t>(x)]);
  }
  // RGB and gray pictures have no alpha to hide anything.
  PixelBuffer rgb(1, 1, PixelFormat::rgb8());
  rgb.clear(90);
  CHECK(patchy::coverage_from_picture(rgb, BitDepth::UInt8).pixel(0, 0)[0] == 90);
  CHECK(patchy::coverage_from_picture(gray(1, 1, 77), BitDepth::UInt8).pixel(0, 0)[0] == 77);
}

// Every pairing of picture and document depth gives the 8-bit answer, to the rounding of the
// 8-bit brightness, and a deep picture keeps its in-between values.
void layer_mask_fill_coverage_matches_across_depths() {
  const auto picture = rgba_row(
      {{255, 255, 255, 255}, {0, 0, 0, 255}, {128, 128, 128, 255}, {255, 255, 255, 128}, {200, 100, 50, 255}});
  const auto reference = patchy::coverage_from_picture(picture, BitDepth::UInt8);
  for (const auto from : {BitDepth::UInt8, BitDepth::UInt16, BitDepth::Float32}) {
    const auto source = patchy::convert_pixel_buffer_depth(picture, from, patchy::SampleKind::Color);
    for (const auto to : {BitDepth::UInt8, BitDepth::UInt16, BitDepth::Float32}) {
      const auto coverage = patchy::coverage_from_picture(source, to);
      CHECK(coverage.format().bit_depth == to);
      CHECK(coverage.format().channels == 1);
      std::vector<float> values(5);
      patchy::load_coverage_row(coverage, 0, 0, 5, values);
      for (std::int32_t x = 0; x < 5; ++x) {
        CHECK(std::abs(values[static_cast<std::size_t>(x)] - static_cast<float>(reference.pixel(x, 0)[0])) <= 1.01F);
      }
    }
  }
  // Brighter than white cannot reveal more than everything.
  PixelBuffer bright(1, 1, patchy::with_bit_depth(PixelFormat::rgba8(), BitDepth::Float32));
  const std::array<float, 4> over{8.0F, 8.0F, 8.0F, 1.0F};
  auto* sample = reinterpret_cast<float*>(bright.pixel(0, 0));
  std::copy(over.begin(), over.end(), sample);
  CHECK(patchy::coverage_from_picture(bright, BitDepth::UInt8).pixel(0, 0)[0] == 255);
}

void layer_mask_fill_replace_hides_outside_and_keeps_parameters() {
  auto mask = plain_mask(Rect{0, 0, 20, 10}, 255, 255);
  mask.disabled = true;
  mask.density = 180;
  mask.feather = 3.5;
  const Rect canvas = Rect::from_size(20, 10);
  // Half of the picture hangs off the left edge.
  const auto filled = patchy::mask_replaced_by_coverage(mask, gray(8, 4, 200), -4, 3, canvas);
  CHECK((filled.bounds == Rect{0, 3, 4, 4}));
  CHECK(filled.pixels.width() == 4 && filled.pixels.height() == 4);
  CHECK(filled.default_color == 0);
  CHECK(filled.disabled);
  CHECK(filled.density == 180);
  CHECK(filled.feather == 3.5);
  CHECK(mask_at(filled, 3, 3) == 200);
  CHECK(mask_at(filled, 4, 3) == 0);
  CHECK(mask_at(filled, 3, 2) == 0);
  CHECK(mask_at(filled, 19, 9) == 0);
}

void layer_mask_fill_blend_changes_only_the_selected_part() {
  // A small mask that shows everything outside itself.
  const auto mask = plain_mask(Rect{2, 2, 4, 4}, 40, 255);
  PixelBuffer selection = gray(6, 2, 255);
  selection.pixel(0, 0)[0] = 0;
  selection.pixel(1, 0)[0] = 128;
  // The picture covers only part of the selected area: the rest of it hides.
  const auto filled = patchy::mask_blended_with_coverage(mask, gray(4, 2, 200), 4, 4, selection, Rect{4, 4, 6, 2});
  CHECK((filled.bounds == Rect{2, 2, 8, 4}));
  CHECK(filled.default_color == 255);
  CHECK(mask_at(filled, 2, 2) == 40);
  CHECK(mask_at(filled, 5, 3) == 40);
  CHECK(mask_at(filled, 7, 3) == 255);
  CHECK(mask_at(filled, 4, 4) == 40);
  CHECK(std::abs(mask_at(filled, 5, 4) - 120.3) <= 1.0);
  CHECK(mask_at(filled, 7, 4) == 200);
  CHECK(mask_at(filled, 9, 5) == 0);
  CHECK(mask_at(filled, 10, 5) == 255);
  CHECK(mask_at(filled, 0, 0) == 255);
}

void layer_mask_fill_visibility_ignores_transparent_pictures() {
  auto picture = solid_rgba(4, 4, 255, 255, 255, 0);
  CHECK(!patchy::picture_is_visible_within(picture, Rect{0, 0, 4, 4}));
  picture.pixel(3, 3)[3] = 1;
  CHECK(patchy::picture_is_visible_within(picture, Rect{-2, -2, 20, 20}));
  CHECK(!patchy::picture_is_visible_within(picture, Rect{0, 0, 3, 4}));
  CHECK(!patchy::picture_is_visible_within(picture, Rect{4, 4, 4, 4}));
  CHECK(!patchy::picture_is_visible_within(PixelBuffer{}, Rect{0, 0, 4, 4}));
}

}  // namespace

std::vector<patchy::test::TestCase> layer_mask_fill_tests() {
  return {
      {"layer_mask_fill_coverage_is_brightness_times_alpha", layer_mask_fill_coverage_is_brightness_times_alpha},
      {"layer_mask_fill_coverage_matches_across_depths", layer_mask_fill_coverage_matches_across_depths},
      {"layer_mask_fill_replace_hides_outside_and_keeps_parameters",
       layer_mask_fill_replace_hides_outside_and_keeps_parameters},
      {"layer_mask_fill_blend_changes_only_the_selected_part", layer_mask_fill_blend_changes_only_the_selected_part},
      {"layer_mask_fill_visibility_ignores_transparent_pictures",
       layer_mask_fill_visibility_ignores_transparent_pictures},
  };
}
