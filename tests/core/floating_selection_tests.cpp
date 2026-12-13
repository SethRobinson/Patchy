// Lifting the selected pixels out of a layer and compositing them back (GitHub
// issue 399, Free Transform of a selection; docs/free-transform-targets.md).
#include "core/floating_selection.hpp"
#include "core/pixel_depth.hpp"
#include "test_harness.hpp"
#include "test_groups.hpp"

#include "core/rect_utils.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace {

using patchy::BitDepth;
using patchy::PixelBuffer;
using patchy::PixelFormat;
using patchy::Rect;

// An 8-bit RGBA layer whose pixel (x, y) holds (x * 10, y * 10, 77, 255).
PixelBuffer ramp_pixels(std::int32_t width, std::int32_t height) {
  PixelBuffer pixels(width, height, PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 10);
      px[1] = static_cast<std::uint8_t>(y * 10);
      px[2] = 77;
      px[3] = 255;
    }
  }
  return pixels;
}

PixelBuffer coverage_plane(std::int32_t width, std::int32_t height, std::uint8_t value) {
  PixelBuffer coverage(width, height, PixelFormat::gray8());
  coverage.clear(value);
  return coverage;
}

bool same_pixel(const std::uint8_t* a, const std::uint8_t* b, std::size_t channels) {
  for (std::size_t c = 0; c < channels; ++c) {
    if (a[c] != b[c]) {
      return false;
    }
  }
  return true;
}

// A hard rectangle lifts byte for byte and leaves a transparent hole; landing the
// floating pixels back in place restores the layer exactly.
void floating_selection_lift_and_land_back_is_exact() {
  const Rect bounds{10, 20, 12, 8};
  const auto pixels = ramp_pixels(bounds.width, bounds.height);
  const Rect selection{13, 22, 4, 3};
  const auto lifted =
      patchy::lift_selected_pixels(pixels, bounds, coverage_plane(4, 3, 255), selection, std::nullopt);
  CHECK(lifted.floating_bounds == selection);
  CHECK(lifted.floating.width() == 4 && lifted.floating.height() == 3);
  CHECK(lifted.remainder.format() == PixelFormat::rgba8());
  for (std::int32_t y = 0; y < bounds.height; ++y) {
    for (std::int32_t x = 0; x < bounds.width; ++x) {
      const bool selected = selection.contains(bounds.x + x, bounds.y + y);
      const auto* hole = lifted.remainder.pixel(x, y);
      CHECK(selected ? hole[3] == 0 : same_pixel(hole, pixels.pixel(x, y), 4));
      if (selected) {
        const auto* lifted_px = lifted.floating.pixel(bounds.x + x - selection.x, bounds.y + y - selection.y);
        CHECK(same_pixel(lifted_px, pixels.pixel(x, y), 4));
      }
    }
  }
  const auto landed = patchy::composite_floating_pixels(lifted.remainder, bounds, lifted.floating,
                                                        lifted.floating_bounds, bounds, false);
  CHECK(landed.format() == pixels.format());
  bool identical = true;
  for (std::int32_t y = 0; y < bounds.height; ++y) {
    for (std::int32_t x = 0; x < bounds.width; ++x) {
      identical = identical && same_pixel(landed.pixel(x, y), pixels.pixel(x, y), 4);
    }
  }
  CHECK(identical);
}

// A soft edge splits alpha between the floating and the remaining pixels; a
// moved floating buffer lands over the hole and grows the output bounds.
void floating_selection_soft_edge_and_moved_landing() {
  const Rect bounds{0, 0, 4, 1};
  const auto pixels = ramp_pixels(4, 1);
  auto coverage = coverage_plane(4, 1, 255);
  *coverage.pixel(3, 0) = 51;  // 20% selected
  const auto lifted = patchy::lift_selected_pixels(pixels, bounds, coverage, bounds, std::nullopt);
  CHECK(lifted.floating.pixel(3, 0)[3] == 51);
  CHECK(lifted.remainder.pixel(3, 0)[3] == 204);
  CHECK(lifted.remainder.pixel(0, 0)[3] == 0);

  // The floating row moved 3 px right: it overlaps the soft pixel and reaches past
  // the layer, so the output covers both.
  const Rect moved{3, 0, 4, 1};
  const Rect output{0, 0, 7, 1};
  const auto landed =
      patchy::composite_floating_pixels(lifted.remainder, bounds, lifted.floating, moved, output, false);
  CHECK(landed.width() == 7);
  CHECK(landed.pixel(0, 0)[3] == 0);  // the hole
  CHECK(same_pixel(landed.pixel(4, 0), pixels.pixel(1, 0), 4));
  CHECK(same_pixel(landed.pixel(3, 0), pixels.pixel(0, 0), 4));  // opaque over the soft remainder
  CHECK(landed.pixel(6, 0)[3] == 51);
}

// A transparency-locked layer without alpha (the Background) fills the hole with the
// background color and keeps its format; landing keeps its alpha and bounds.
void floating_selection_background_fills_hole_and_keeps_alpha() {
  const Rect bounds{0, 0, 3, 2};
  PixelBuffer pixels(3, 2, PixelFormat::rgb8());
  pixels.clear(40);
  pixels.pixel(1, 0)[0] = 90;
  pixels.pixel(1, 1)[0] = 90;
  const std::array<std::uint8_t, 3> fill{250, 240, 230};
  const auto lifted = patchy::lift_selected_pixels(pixels, bounds, coverage_plane(1, 2, 255), Rect{1, 0, 1, 2}, fill);
  CHECK(lifted.remainder.format() == PixelFormat::rgb8());
  CHECK(lifted.remainder.pixel(1, 0)[0] == 250 && lifted.remainder.pixel(1, 1)[2] == 230);
  CHECK(lifted.remainder.pixel(0, 0)[0] == 40);
  CHECK(lifted.floating.pixel(0, 0)[3] == 255 && lifted.floating.pixel(0, 0)[0] == 90);
  const auto landed =
      patchy::composite_floating_pixels(lifted.remainder, bounds, lifted.floating, Rect{2, 0, 1, 2}, bounds, true);
  CHECK(landed.format() == PixelFormat::rgb8());
  CHECK(landed.width() == 3 && landed.height() == 2);
  CHECK(landed.pixel(1, 0)[0] == 250);  // the hole keeps the fill
  CHECK(landed.pixel(2, 1)[0] == 90);   // the moved column landed
  CHECK(landed.pixel(0, 1)[0] == 40);
}

// 16 and 32-bit layers lift at their depth: a hard selection keeps 16-bit samples
// exactly, and the 32-bit remainder keeps its linear values.
void floating_selection_lifts_deep_pixels() {
  for (const auto depth : {BitDepth::UInt16, BitDepth::Float32}) {
    const auto format = patchy::with_bit_depth(PixelFormat::rgba8(), depth);
    PixelBuffer pixels(4, 2, format);
    std::vector<float> row(16U);
    for (std::size_t i = 0; i < 4U; ++i) {
      row[i * 4U] = 10.0F + static_cast<float>(i) * 50.0F;
      row[i * 4U + 1U] = 200.0F;
      row[i * 4U + 2U] = 33.5F;
      row[i * 4U + 3U] = 255.0F;
    }
    const auto domain = patchy::deep_domain_for(depth);
    patchy::store_rgba_row(pixels, 0, 0, 4, domain, row);
    patchy::store_rgba_row(pixels, 1, 0, 4, domain, row);
    const Rect bounds{5, 5, 4, 2};
    const auto lifted =
        patchy::lift_selected_pixels(pixels, bounds, coverage_plane(2, 2, 255), Rect{6, 5, 2, 2}, std::nullopt);
    CHECK(lifted.floating.format() == format);
    CHECK(lifted.remainder.format() == format);
    std::vector<float> floating_row(8U);
    patchy::load_rgba_row(lifted.floating, 1, 0, 2, domain, floating_row);
    std::vector<float> source_row(8U);
    patchy::load_rgba_row(pixels, 1, 1, 2, domain, source_row);
    bool equal = true;
    for (std::size_t i = 0; i < 8U; ++i) {
      equal = equal && std::abs(floating_row[i] - source_row[i]) <= (depth == BitDepth::UInt16 ? 0.0F : 1e-3F);
    }
    CHECK(equal);
    std::vector<float> hole(16U);
    patchy::load_rgba_row(lifted.remainder, 0, 0, 4, domain, hole);
    CHECK(hole[3] == 255.0F && hole[7] == 0.0F && hole[11] == 0.0F && hole[15] == 255.0F);
    const auto landed =
        patchy::composite_floating_pixels(lifted.remainder, bounds, lifted.floating, Rect{6, 5, 2, 2}, bounds, false);
    std::vector<float> back(16U);
    patchy::load_rgba_row(landed, 1, 0, 4, domain, back);
    bool restored = true;
    for (std::size_t i = 0; i < 16U; ++i) {
      restored = restored && std::abs(back[i] - row[i]) <= (depth == BitDepth::UInt16 ? 0.01F : 1e-3F);
    }
    CHECK(restored);
  }
}

// A selection that misses the layer lifts nothing.
void floating_selection_outside_layer_lifts_nothing() {
  const auto pixels = ramp_pixels(4, 4);
  const auto lifted = patchy::lift_selected_pixels(pixels, Rect{0, 0, 4, 4}, coverage_plane(2, 2, 255),
                                                   Rect{10, 10, 2, 2}, std::nullopt);
  CHECK(lifted.floating.empty());
  CHECK(lifted.floating_bounds.empty());
}

}  // namespace

// The lift and the composite run their rows on worker strips, and a composite copies the
// base's bytes outside the floating pixels (local-082: a Move drag of a large selection
// waited seconds at the press and the release). Both must write what the one-thread walk
// through the float rows writes, byte for byte: 8, 16 and 32-bit layers, with and without an
// alpha channel, a hole and a filled hole, a selection with hard runs and soft edges that
// reaches past the layer, landings in place, moved and partly outside, and every sample
// value of a 16-bit layer through the copied rows.
void floating_selection_fast_paths_match_reference() {
  std::uint64_t state = 0x82ULL;
  const auto next = [&state]() {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  const auto same_buffer = [](const PixelBuffer& a, const PixelBuffer& b) {
    if (a.width() != b.width() || a.height() != b.height() || !(a.format() == b.format())) {
      return false;
    }
    const auto left = a.data();
    const auto right = b.data();
    return std::equal(left.begin(), left.end(), right.begin(), right.end());
  };
  struct Size {
    std::int32_t width;
    std::int32_t height;
  };
  int cases = 0;
  // A layer large enough for strips, and one that stays on the calling thread.
  for (const auto size : {Size{480, 280}, Size{37, 21}}) {
    for (const auto depth : {BitDepth::UInt8, BitDepth::UInt16, BitDepth::Float32}) {
      for (const bool has_alpha : {true, false}) {
        const auto format = patchy::with_bit_depth(has_alpha ? PixelFormat::rgba8() : PixelFormat::rgb8(), depth);
        PixelBuffer pixels(size.width, size.height, format);
        {
          auto bytes = pixels.data();
          if (depth == BitDepth::Float32) {
            // Finite samples around 0..1, a few above 1 as a 32-bit layer may hold.
            for (std::size_t index = 0; index + 4U <= bytes.size(); index += 4U) {
              const float value = static_cast<float>(next() % 1400U) / 1000.0F - 0.1F;
              std::memcpy(bytes.data() + index, &value, sizeof(value));
            }
          } else {
            for (auto& byte : bytes) {
              byte = static_cast<std::uint8_t>(next());
            }
          }
          if (has_alpha) {
            // Runs of full, empty and partial alpha.
            const auto domain = patchy::deep_domain_for(depth);
            std::vector<float> row(static_cast<std::size_t>(size.width) * 4U);
            for (std::int32_t y = 0; y < size.height; ++y) {
              patchy::load_rgba_row(std::as_const(pixels), y, 0, size.width, domain, row);
              for (std::int32_t x = 0; x < size.width; ++x) {
                const auto band = ((x / 9) + (y / 7)) % 4;
                if (band == 0) {
                  row[static_cast<std::size_t>(x) * 4U + 3U] = 255.0F;
                } else if (band == 1) {
                  row[static_cast<std::size_t>(x) * 4U + 3U] = 0.0F;
                }
              }
              patchy::store_rgba_row(pixels, y, 0, size.width, domain, row);
            }
          }
        }
        const Rect bounds{40, -30, size.width, size.height};
        // The selection: a soft blob with a fully selected middle and an unselected rim,
        // over a rect that reaches past the layer's right and bottom edges.
        const Rect coverage_bounds{bounds.x + size.width / 5, bounds.y + size.height / 6, size.width,
                                   size.height};
        PixelBuffer coverage(coverage_bounds.width, coverage_bounds.height, PixelFormat::gray8());
        for (std::int32_t y = 0; y < coverage_bounds.height; ++y) {
          auto row = coverage.row(y);
          for (std::int32_t x = 0; x < coverage_bounds.width; ++x) {
            const auto dx = static_cast<double>(x) / coverage_bounds.width - 0.4;
            const auto dy = static_cast<double>(y) / coverage_bounds.height - 0.4;
            const auto distance = std::sqrt(dx * dx + dy * dy);
            const auto value = distance < 0.15 ? 255.0 : distance > 0.38 ? 0.0 : 255.0 * (0.38 - distance) / 0.23;
            row[static_cast<std::size_t>(x)] =
                (next() % 97U) == 0U ? static_cast<std::uint8_t>(next()) : static_cast<std::uint8_t>(value);
          }
        }
        for (const bool filled : {false, true}) {
          const std::optional<std::array<std::uint8_t, 3>> fill =
              filled ? std::optional<std::array<std::uint8_t, 3>>({{12, 200, 97}}) : std::nullopt;
          const auto fast = patchy::lift_selected_pixels(pixels, bounds, coverage, coverage_bounds, fill);
          const auto reference =
              patchy::lift_selected_pixels_reference(pixels, bounds, coverage, coverage_bounds, fill);
          CHECK((fast.floating_bounds == reference.floating_bounds));
          CHECK(same_buffer(fast.floating, reference.floating));
          CHECK(same_buffer(fast.remainder, reference.remainder));
          CHECK(!fast.floating.empty());
          // Landing: in place, moved inside the layer, and moved partly past it, over the
          // layer's own bounds and over the bounds grown to hold the moved pixels.
          const Rect remainder_bounds = bounds;
          for (const auto offset : {Size{0, 0}, Size{-size.width / 7, size.height / 9},
                                    Size{size.width / 2, -size.height / 3}}) {
            const Rect landed{fast.floating_bounds.x + offset.width, fast.floating_bounds.y + offset.height,
                              fast.floating_bounds.width, fast.floating_bounds.height};
            for (const bool preserve_alpha : {false, true}) {
              for (const bool grown : {false, true}) {
                const auto output_bounds = grown ? patchy::unite_rect(remainder_bounds, landed) : remainder_bounds;
                const auto composite = patchy::composite_floating_pixels(fast.remainder, remainder_bounds,
                                                                         fast.floating, landed, output_bounds,
                                                                         preserve_alpha);
                const auto composite_reference = patchy::composite_floating_pixels_reference(
                    reference.remainder, remainder_bounds, reference.floating, landed, output_bounds,
                    preserve_alpha);
                CHECK(same_buffer(composite, composite_reference));
                ++cases;
              }
            }
            // A preview's crop: an output rect inside the layer that cuts the floating pixels.
            const Rect crop{bounds.x + size.width / 4, bounds.y + size.height / 4, size.width / 2, size.height / 2};
            CHECK(same_buffer(patchy::composite_floating_pixels(fast.remainder, remainder_bounds, fast.floating,
                                                                landed, crop, filled),
                              patchy::composite_floating_pixels_reference(reference.remainder, remainder_bounds,
                                                                          reference.floating, landed, crop,
                                                                          filled)));
          }
        }
      }
    }
  }
  CHECK(cases == 2 * 3 * 2 * 2 * 3 * 4);

  // Every 16-bit sample value comes back as itself from the rows a composite copies, and
  // from the ones it walks.
  const auto format16 = patchy::with_bit_depth(PixelFormat::rgba8(), BitDepth::UInt16);
  PixelBuffer every(256, 256, format16);
  {
    auto bytes = every.data();
    for (std::size_t value = 0; value < 65536U; ++value) {
      for (std::size_t channel = 0; channel < 4U; ++channel) {
        const auto sample = static_cast<std::uint16_t>(channel == 3U ? 65535U : value);
        std::memcpy(bytes.data() + (value * 4U + channel) * 2U, &sample, sizeof(sample));
      }
    }
  }
  const Rect every_bounds{0, 0, 256, 256};
  // Transparent floating pixels: the base shows everywhere. Past the layer they leave every
  // row to the copy; over the whole layer every pixel goes through the float rows.
  const PixelBuffer nothing(256, 256, format16);
  const auto copied = patchy::composite_floating_pixels(every, every_bounds, nothing, Rect{300, 300, 256, 256},
                                                        every_bounds, false);
  const auto walked =
      patchy::composite_floating_pixels(every, every_bounds, nothing, every_bounds, every_bounds, false);
  CHECK(same_buffer(copied, every));
  CHECK(same_buffer(walked, every));
  CHECK(same_buffer(walked, patchy::composite_floating_pixels_reference(every, every_bounds, nothing, every_bounds,
                                                                        every_bounds, false)));
}

std::vector<patchy::test::TestCase> floating_selection_tests() {
  return {
      {"floating_selection_lift_and_land_back_is_exact", floating_selection_lift_and_land_back_is_exact},
      {"floating_selection_soft_edge_and_moved_landing", floating_selection_soft_edge_and_moved_landing},
      {"floating_selection_background_fills_hole_and_keeps_alpha",
       floating_selection_background_fills_hole_and_keeps_alpha},
      {"floating_selection_lifts_deep_pixels", floating_selection_lifts_deep_pixels},
      {"floating_selection_outside_layer_lifts_nothing", floating_selection_outside_layer_lifts_nothing},
      {"floating_selection_fast_paths_match_reference", floating_selection_fast_paths_match_reference},
  };
}
