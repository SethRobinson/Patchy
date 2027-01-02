// The Clarity adjustment layer (GitHub issue 895): one blur of the picture below it, the same
// result however the picture is cut up, and Photoshop's 'clrd' block read and written.

#include "core/adjustment_layer.hpp"
#include "core/clarity.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/layer_render_utils.hpp"
#include "core/light_adjustment.hpp"
#include "core/pixel_depth.hpp"
#include "formats/document_flatten.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "render/light_render.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

const patchy::psd::ReadOptions kKeepDepth{.keep_bit_depth = true};

// Hills under a sky, with texture everywhere and four colored boxes.
patchy::PixelBuffer clarity_picture(std::int32_t width, std::int32_t height) {
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const auto u = x * 240 / width;
      const auto v = y * 160 / height;
      const auto n = static_cast<int>(
          ((static_cast<std::uint32_t>(x) * 1103515245U + static_cast<std::uint32_t>(y) * 12345U +
            static_cast<std::uint32_t>(x) * static_cast<std::uint32_t>(y) * 7919U) >> 8U) & 31U);
      const auto ridge = 70 + std::abs(u % 90 - 45);
      std::array<int, 3> color{};
      if (v < ridge) {
        color = {130 + v / 2 + n / 2, 165 + v / 3 + n / 2, 215 + n / 4};
      } else {
        color = {50 + v / 3 + n, 72 + v / 3 + n, 40 + v / 4 + n};
      }
      if (v >= 120 && v < 145 && u % 60 >= 20 && u % 60 < 42) {
        constexpr std::array<std::array<int, 3>, 4> kBoxes{{{190, 50, 40}, {40, 70, 170}, {215, 170, 140}, {238, 232, 220}}};
        const auto& box = kBoxes[static_cast<std::size_t>(u / 60)];
        color = {box[0] + n / 4, box[1] + n / 4, box[2] + n / 4};
      }
      auto* pixel = pixels.pixel(x, y);
      for (std::size_t channel = 0; channel < 3U; ++channel) {
        pixel[channel] = static_cast<std::uint8_t>(std::min(color[channel], 255));
      }
      pixel[3] = 255;
    }
  }
  return pixels;
}

patchy::AdjustmentSettings clarity_settings(int clarity) {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Clarity;
  settings.clarity.clarity = clarity;
  return settings;
}

patchy::Layer clarity_layer(patchy::Document& document, int clarity, std::string name = "Clarity") {
  patchy::Layer layer(document.allocate_layer_id(), std::move(name), patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(layer, clarity_settings(clarity));
  return layer;
}

patchy::Document document_of(const patchy::PixelBuffer& pixels) {
  patchy::Document document(pixels.width(), pixels.height(), patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Picture", pixels);
  return document;
}

patchy::Document clarity_document(const patchy::PixelBuffer& pixels, int clarity) {
  auto document = document_of(pixels);
  document.add_layer(clarity_layer(document, clarity));
  return document;
}

// The transfer on the pixels themselves, without any compositor.
patchy::PixelBuffer with_clarity(const patchy::PixelBuffer& pixels, int clarity) {
  auto result = pixels;
  const auto picture = patchy::light_picture_from_pixels(pixels);
  const patchy::ClarityTransfer transfer(patchy::ClarityAdjustment{clarity});
  std::vector<patchy::LightMaskAt> surround(static_cast<std::size_t>(pixels.width()));
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    picture->surround_row(0.5, 1.0, y + 0.5, surround);
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      auto* pixel = result.pixel(x, y);
      const auto out = transfer.apply({pixel[0], pixel[1], pixel[2]}, surround[static_cast<std::size_t>(x)]);
      pixel[0] = out.red;
      pixel[1] = out.green;
      pixel[2] = out.blue;
    }
  }
  return result;
}

int largest_difference(const patchy::PixelBuffer& left, const patchy::PixelBuffer& right) {
  CHECK(left.width() == right.width() && left.height() == right.height());
  int worst = 0;
  for (std::int32_t y = 0; y < left.height(); ++y) {
    for (std::int32_t x = 0; x < left.width(); ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        worst = std::max(worst, std::abs(static_cast<int>(left.pixel(x, y)[channel]) -
                                         static_cast<int>(right.pixel(x, y)[channel])));
      }
    }
  }
  return worst;
}

patchy::PixelBuffer flat8(const patchy::Document& document) { return patchy::Compositor{}.flatten_rgb8(document); }
patchy::PixelBuffer deep_as_8(const patchy::Document& document) {
  return patchy::convert_pixel_buffer_depth(patchy::Compositor{}.flatten_rgba_deep(document), patchy::BitDepth::UInt8,
                                            patchy::SampleKind::Color);
}

// The form itself, in numbers: a tone against its surround, at both ends and halfway.
void clarity_values_are_pinned() {
  const auto gray = [](int clarity, int tone, float surround) {
    const patchy::ClarityTransfer transfer(patchy::ClarityAdjustment{clarity});
    const auto byte = static_cast<std::uint8_t>(tone);
    const auto out = transfer.apply({byte, byte, byte}, {0.0F, surround / 255.0F});
    CHECK(out.red == out.green && out.green == out.blue);
    return static_cast<int>(out.red);
  };
  // Tones from dark to light, each 20 levels above and below its surround.
  constexpr std::array<int, 6> kTones{24, 64, 100, 144, 200, 240};
  const auto row = [&](int clarity, float away) {
    std::array<int, 6> values{};
    std::transform(kTones.begin(), kTones.end(), values.begin(),
                   [&](int tone) { return gray(clarity, tone, static_cast<float>(tone) - away); });
    return values;
  };
  CHECK((row(100, 20.0F) == std::array<int, 6>{24, 69, 111, 159, 213, 247}));
  CHECK((row(100, -20.0F) == std::array<int, 6>{24, 59, 89, 129, 187, 233}));
  CHECK((row(50, 20.0F) == std::array<int, 6>{24, 67, 105, 152, 207, 243}));
  CHECK((row(-100, 20.0F) == std::array<int, 6>{24, 59, 89, 129, 187, 233}));
  CHECK((row(-50, 20.0F) == std::array<int, 6>{24, 61, 94, 135, 192, 236}));
  // The blur: an edge down the middle, sigma 0.014 of 1024 pixels.
  patchy::PixelBuffer edge(1024, 64, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 64; ++y) {
    for (std::int32_t x = 0; x < 1024; ++x) {
      std::fill_n(edge.pixel(x, y), 3, static_cast<std::uint8_t>(x < 512 ? 96 : 160));
      edge.pixel(x, y)[3] = 255;
    }
  }
  const auto out = with_clarity(edge, -100);
  std::array<int, 9> shown{};
  constexpr std::array<int, 9> kColumns{400, 470, 490, 500, 511, 512, 523, 533, 560};
  std::transform(kColumns.begin(), kColumns.end(), shown.begin(), [&](int x) { return static_cast<int>(out.pixel(x, 32)[0]); });
  // A blur without the grid gives these.
  constexpr std::array<int, 9> kIdeal{96, 96, 99, 105, 115, 140, 152, 158, 160};
  for (std::size_t i = 0; i < shown.size(); ++i) {
    if (std::abs(shown[i] - kIdeal[i]) > 1) {
      std::cerr << "column " << kColumns[i] << " is " << shown[i] << '\n';
    }
    CHECK(std::abs(shown[i] - kIdeal[i]) <= 1);
  }
  CHECK(patchy::clarity_reach(1024, 64) == 52);
  // The same bytes on every toolchain.
  const auto digest = [](const patchy::PixelBuffer& pixels) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const auto byte : pixels.data()) {
      hash = (hash ^ byte) * 1099511628211ULL;
    }
    return hash;
  };
  const auto picture = clarity_picture(700, 460);
  const std::array<std::uint64_t, 3> found{digest(with_clarity(picture, -100)), digest(with_clarity(picture, 35)),
                                           digest(with_clarity(picture, 100))};
  const std::array<std::uint64_t, 3> pinned{15405901562866675426ULL, 12259481292792576193ULL,
                                            4821293216835901535ULL};
  if (found != pinned) {
    std::cerr << "digests " << found[0] << ' ' << found[1] << ' ' << found[2] << '\n';
  }
  CHECK(found == pinned);
}

// 0 changes nothing, and neither does any setting where the picture is even, black or white.
void clarity_keeps_zero_and_even_pictures() {
  const auto pixels = clarity_picture(300, 200);
  CHECK(largest_difference(flat8(clarity_document(pixels, 0)), pixels) == 0);
  CHECK(patchy::light_picture_state(clarity_document(pixels, 0)) == 0);
  for (const auto& color : {std::array<std::uint8_t, 3>{128, 128, 128}, std::array<std::uint8_t, 3>{200, 40, 90},
                            std::array<std::uint8_t, 3>{7, 11, 2}, std::array<std::uint8_t, 3>{250, 251, 240}}) {
    const auto even = patchy::test::solid_rgba(300, 40, color[0], color[1], color[2], 255);
    for (const int clarity : {-100, 100}) {
      auto document = clarity_document(even, clarity);
      CHECK(largest_difference(flat8(document), even) == 0);
      auto sixteen = document_of(even);
      patchy::convert_document_depth(sixteen, patchy::BitDepth::UInt16);
      const auto plain = patchy::Compositor{}.flatten_rgba_deep(sixteen);
      patchy::convert_document_depth(document, patchy::BitDepth::UInt16);
      const auto deep = patchy::Compositor{}.flatten_rgba_deep(document);
      int worst = 0;
      for (std::size_t i = 0; i + 1U < deep.data().size(); i += 2U) {
        const auto sample = [i](const patchy::PixelBuffer& buffer) {
          std::uint16_t value = 0;
          std::memcpy(&value, buffer.data().data() + i, 2U);
          return static_cast<int>(value);
        };
        worst = std::max(worst, std::abs(sample(deep) - sample(plain)));
      }
      CHECK(worst <= 8);  // of 65535: the blur's own rounding
    }
  }
  // Black and white keep their place beside anything.
  auto ends = pixels;
  for (std::int32_t y = 0; y < 200; ++y) {
    std::fill_n(ends.pixel(150, y), 3, std::uint8_t{0});
    std::fill_n(ends.pixel(151, y), 3, std::uint8_t{255});
  }
  const auto flat = flat8(clarity_document(ends, 100));
  CHECK(flat.pixel(150, 90)[0] == 0 && flat.pixel(151, 90)[0] == 255);
}

void single_threaded(bool on) {
#if defined(_WIN32)
  _putenv_s("PATCHY_RENDER_SINGLE_THREADED", on ? "1" : "");
#else
  if (on) {
    setenv("PATCHY_RENDER_SINGLE_THREADED", "1", 1);
  } else {
    unsetenv("PATCHY_RENDER_SINGLE_THREADED");
  }
#endif
}

// One thread or many, every writer: the same bytes as the transfer on the pixels themselves.
void clarity_layer_renders_alike_everywhere() {
  const auto pixels = clarity_picture(1900, 1300);
  for (const int clarity : {-70, 80}) {
    const auto expected = with_clarity(pixels, clarity);
    const auto document = clarity_document(pixels, clarity);
    const auto flat = flat8(document);
    CHECK(largest_difference(flat, expected) == 0);
    CHECK(largest_difference(patchy::flatten_document_rgba8(document), expected) == 0);
    single_threaded(true);
    const auto alone = flat8(clarity_document(pixels, clarity));
    single_threaded(false);
    CHECK(std::ranges::equal(alone.data(), flat.data()));
    CHECK(largest_difference(flat, pixels) > 15);
  }
}

// Above 0 texture gains contrast, below 0 it loses it, more with every step; grays stay gray
// and each channel moves by the same amount.
void clarity_strengthens_and_softens_detail() {
  const auto pixels = clarity_picture(600, 400);
  const auto spread = [](const patchy::PixelBuffer& buffer) {
    std::int64_t sum = 0;
    for (std::int32_t y = 10; y < 120; ++y) {
      for (std::int32_t x = 1; x < 600; ++x) {
        sum += std::abs(buffer.pixel(x, y)[1] - buffer.pixel(x - 1, y)[1]);
      }
    }
    return sum;
  };
  std::int64_t last = 0;
  for (const int clarity : {-100, -50, 0, 50, 100}) {
    const auto flat = flat8(clarity_document(pixels, clarity));
    const auto now = spread(flat);
    CHECK(now > last);
    last = now;
    bool together = true;
    for (std::int32_t x = 0; x < 600; ++x) {
      const auto* before = pixels.pixel(x, 50);
      const auto* after = flat.pixel(x, 50);
      const auto moved = after[0] - before[0];
      together = together && (after[2] == 255 || (moved == after[1] - before[1] && moved == after[2] - before[2]));
    }
    CHECK(together);
  }
}

// Paint below the layer changes the picture as far as the blur reaches and not a pixel further.
void clarity_reaches_as_far_as_its_blur() {
  constexpr std::int32_t kWide = 1400;
  constexpr std::int32_t kHigh = 900;
  const auto reach = patchy::clarity_reach(kWide, kHigh);
  CHECK(reach > 40 && reach < 120);
  auto document = clarity_document(clarity_picture(kWide, kHigh), 100);
  const auto before = flat8(document);
  const auto state = patchy::light_picture_state(document);
  const patchy::Rect spot{700, 420, 60, 60};
  auto& paint = document.layers().front().pixels();
  for (std::int32_t y = spot.y; y < spot.y + spot.height; ++y) {
    for (std::int32_t x = spot.x; x < spot.x + spot.width; ++x) {
      std::fill_n(paint.pixel(x, y), 3, std::uint8_t{255});
    }
  }
  CHECK(patchy::light_picture_state(document) != state);
  const auto after = flat8(document);
  patchy::Rect changed{};
  for (std::int32_t y = 0; y < kHigh; ++y) {
    for (std::int32_t x = 0; x < kWide; ++x) {
      if (!std::equal(after.pixel(x, y), after.pixel(x, y) + 3, before.pixel(x, y))) {
        changed = changed.empty() ? patchy::Rect{x, y, 1, 1} : patchy::unite_rect(changed, patchy::Rect{x, y, 1, 1});
      }
    }
  }
  CHECK(changed.x >= spot.x - reach && changed.y >= spot.y - reach);
  CHECK(changed.x + changed.width <= spot.x + spot.width + reach);
  CHECK(changed.y + changed.height <= spot.y + spot.height + reach);
  // And it does reach: about two standard deviations show.
  CHECK(changed.x < spot.x - reach / 3 && changed.y < spot.y - reach / 3);
}

void clarity_layer_reads_what_lies_below_it() {
  const auto pixels = clarity_picture(240, 160);
  const auto reference = flat8(clarity_document(pixels, 90));
  // A hidden layer below, a group around it and a layer above change nothing.
  {
    auto document = document_of(pixels);
    patchy::Layer hidden(document.allocate_layer_id(), "Hidden", patchy::test::solid_rgba(240, 160, 255, 0, 0, 255));
    hidden.set_visible(false);
    document.add_layer(std::move(hidden));
    patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
    group.set_blend_mode(patchy::BlendMode::PassThrough);
    group.add_child(clarity_layer(document, 90));
    document.add_layer(std::move(group));
    patchy::Layer above(document.allocate_layer_id(), "Above", patchy::test::solid_rgba(20, 20, 0, 255, 0, 255));
    above.set_bounds(patchy::Rect::from_size(20, 20));
    document.add_layer(std::move(above));
    const auto flat = flat8(document);
    bool same = true;
    for (std::int32_t y = 20; y < 160; ++y) {
      same = same && std::equal(flat.pixel(0, y), flat.pixel(0, y) + 240 * 3, reference.pixel(0, y));
    }
    CHECK(same);
    CHECK(flat.pixel(5, 5)[1] == 255 && flat.pixel(5, 5)[0] == 0);
  }
  // Opacity and a layer mask hold it back; the picture it reads stays whole.
  {
    auto document = clarity_document(pixels, 90);
    auto& layer = document.layers().back();
    layer.set_opacity(0.5F);
    patchy::PixelBuffer mask(120, 160, patchy::PixelFormat::gray8());
    mask.clear(255);
    layer.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 120, 160}, std::move(mask), 0, false});
    const auto flat = flat8(document);
    int worst = 0;
    for (std::int32_t y = 0; y < 160; ++y) {
      for (std::int32_t x = 0; x < 240; ++x) {
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          const int plain = pixels.pixel(x, y)[channel];
          const auto wanted = x < 120 ? (plain + reference.pixel(x, y)[channel]) / 2 : plain;
          worst = std::max(worst, std::abs(wanted - static_cast<int>(flat.pixel(x, y)[channel])));
        }
      }
    }
    CHECK(worst <= 1);
  }
  // Two of them: the upper one reads the picture the lower one made.
  {
    auto document = clarity_document(pixels, 90);
    document.add_layer(clarity_layer(document, -60, "Second"));
    CHECK(largest_difference(flat8(document), with_clarity(with_clarity(pixels, 90), -60)) <= 1);
  }
  // Clipped to a box it changes the box alone.
  {
    auto document = document_of(pixels);
    auto texture = clarity_picture(60, 50);
    patchy::Layer box(document.allocate_layer_id(), "Box", texture);
    box.set_bounds(patchy::Rect{30, 20, 60, 50});
    document.add_layer(std::move(box));
    const auto plain = flat8(document);
    auto clipped = clarity_layer(document, 100);
    clipped.set_clipped(true);
    document.add_layer(std::move(clipped));
    const auto flat = flat8(document);
    int inside = 0;
    int outside = 0;
    for (std::int32_t y = 0; y < 160; ++y) {
      for (std::int32_t x = 0; x < 240; ++x) {
        const bool moved = !std::equal(flat.pixel(x, y), flat.pixel(x, y) + 3, plain.pixel(x, y));
        (patchy::Rect{30, 20, 60, 50}.contains(x, y) ? inside : outside) += moved ? 1 : 0;
      }
    }
    CHECK(inside > 1000 && outside == 0);
  }
  // Nothing beyond a transparent edge counts: an even shape stays even up to its rim.
  {
    patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
    patchy::Layer shape(document.allocate_layer_id(), "Shape", patchy::test::solid_rgba(80, 60, 150, 120, 90, 255));
    shape.set_bounds(patchy::Rect{100, 70, 80, 60});
    document.add_layer(std::move(shape));
    document.add_layer(clarity_layer(document, 100));
    const auto flat = patchy::flatten_document_rgba8(document);
    bool even = true;
    for (std::int32_t y = 70; y < 130; ++y) {
      for (std::int32_t x = 100; x < 180; ++x) {
        const auto* pixel = flat.pixel(x, y);
        even = even && pixel[0] == 150 && pixel[1] == 120 && pixel[2] == 90;
      }
    }
    CHECK(even);
  }
}

// 16 and 32-bit copies of a document look like the 8-bit one.
void clarity_works_at_every_depth() {
  const auto pixels = clarity_picture(360, 240);
  for (const int clarity : {-100, 75}) {
    const auto document = clarity_document(pixels, clarity);
    const auto flat = flat8(document);
    for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
      auto deep = document;
      patchy::convert_document_depth(deep, depth);
      CHECK(patchy::light_picture_state(deep) != 0);
      CHECK(largest_difference(deep_as_8(deep), flat) <= 1);
    }
  }
  // Brighter than white stays where it is in a 32-bit document.
  const patchy::ClarityTransfer transfer(patchy::ClarityAdjustment{100});
  const auto bright = transfer.apply_deep({900.0F, 900.0F, 900.0F}, {0.0F, 0.4F}, patchy::DeepDomain::Linear);
  CHECK(bright[0] == 900.0F && bright[1] == 900.0F && bright[2] == 900.0F);
}

// A reduced preview holds the full picture and looks like the full render made smaller.
void clarity_previews_look_like_the_picture() {
  const auto document = clarity_document(clarity_picture(1600, 1000), 100);
  auto scaled = patchy::build_preview_scaled_document(document, 2, nullptr);
  scaled.hold_light_pictures(patchy::light_pictures(document));
  const auto small = flat8(scaled);
  const auto full = flat8(document);
  std::int64_t apart = 0;
  for (std::int32_t y = 0; y < small.height(); ++y) {
    for (std::int32_t x = 0; x < small.width(); ++x) {
      int sum = 0;
      for (int dy = 0; dy < 4; ++dy) {
        for (int dx = 0; dx < 4; ++dx) {
          sum += full.pixel(std::min(x * 4 + dx, 1599), std::min(y * 4 + dy, 999))[1];
        }
      }
      apart += std::abs(sum / 16 - small.pixel(x, y)[1]);
    }
  }
  CHECK(apart < static_cast<std::int64_t>(small.width()) * small.height());  // under a level on average
}

std::vector<std::uint8_t> clarity_block(std::initializer_list<std::pair<std::string_view, std::int32_t>> longs) {
  std::vector<std::uint8_t> bytes{0, 0, 0, 16, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 'n', 'u', 'l', 'l'};
  const auto put_u32 = [&bytes](std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
      bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  };
  put_u32(static_cast<std::uint32_t>(longs.size()));
  for (const auto& [key, value] : longs) {
    put_u32(static_cast<std::uint32_t>(key.size()));
    bytes.insert(bytes.end(), key.begin(), key.end());
    bytes.insert(bytes.end(), {'l', 'o', 'n', 'g'});
    put_u32(static_cast<std::uint32_t>(value));
  }
  while (bytes.size() % 4U != 0U) {
    bytes.push_back(0);
  }
  return bytes;
}

// A document with one adjustment layer that holds `payload` as its 'clrd' block.
std::vector<std::uint8_t> clarity_block_psd(const std::vector<std::uint8_t>& payload) {
  auto document = document_of(patchy::test::solid_rgba(4, 4, 90, 120, 150, 255));
  patchy::Layer layer(document.allocate_layer_id(), "From Photoshop", patchy::LayerKind::Pixel);
  layer.metadata()[patchy::kLayerMetadataAdjustmentPlaceholderKind] = "clarity_dehaze";
  layer.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"clrd", payload});
  document.add_layer(std::move(layer));
  return patchy::psd::DocumentIo::write_layered_rgb8(document);
}

// Photoshop's Clarity and Dehaze block with Dehaze at 0 opens as an editable Clarity layer and
// goes back as it came; an edited one holds Photoshop's keys without those at 0. Dehaze itself
// and unknown keys keep the layer a placeholder
// (psd_clarity_dehaze_and_unknown_grain_open_as_named_placeholders).
void psd_clarity_reads_edits_and_writes_photoshops_block() {
  struct Case {
    std::vector<std::uint8_t> payload;
    int clarity;
  };
  for (const auto& entry : {Case{clarity_block({}), 0}, Case{clarity_block({{"clarity", 40}}), 40},
                            Case{clarity_block({{"clarity", -70}, {"dehaze", 0}}), -70},
                            Case{clarity_block({{"clarity", 200}}), 100}}) {
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    auto document = patchy::psd::DocumentIo::read(
        clarity_block_psd(entry.payload), options);
    CHECK(notices.empty());
    auto& layer = document.layers().back();
    const auto settings = patchy::adjustment_settings_from_layer(std::as_const(layer));
    CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Clarity);
    CHECK(settings->clarity.clarity == entry.clarity);
    CHECK(patchy::adjustment_placeholder_kind(layer).empty());
    const auto block = [](const patchy::Document& saved) {
      return patchy::test::psd_layer_block_payload(
          patchy::test::psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(saved), 1), "clrd");
    };
    layer.set_name("Renamed");
    CHECK(block(document) == entry.payload);
    patchy::configure_adjustment_layer(layer, clarity_settings(-25));
    CHECK(block(document) == clarity_block({{"clarity", -25}}));
    patchy::configure_adjustment_layer(layer, clarity_settings(0));
    CHECK(block(document) == (entry.clarity == 0 ? entry.payload : clarity_block({})));
  }
}

// Layers made in Patchy reopen with their setting and render the same at every depth. The
// files are left for a check in Photoshop.
void clarity_layer_reopens_from_psd() {
  std::filesystem::create_directories("test-artifacts");
  for (const auto& [depth, name] : {std::pair{patchy::BitDepth::UInt8, "clarity-895.psd"},
                                    std::pair{patchy::BitDepth::UInt16, "clarity-895-16.psd"},
                                    std::pair{patchy::BitDepth::Float32, "clarity-895-32.psd"}}) {
    auto document = clarity_document(clarity_picture(360, 240), 65);
    document.layers().back().set_name("Patchy Clarity 65");
    if (depth != patchy::BitDepth::UInt8) {
      patchy::convert_document_depth(document, depth);
    }
    const auto path = std::filesystem::path("test-artifacts") / name;
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, path);
    const auto reopened = patchy::psd::DocumentIo::read_file(path, kKeepDepth);
    CHECK(reopened.color_state().bit_depth == depth);
    const auto settings = patchy::adjustment_settings_from_layer(reopened.layers().back());
    CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Clarity && settings->clarity.clarity == 65);
    CHECK(largest_difference(flat8(reopened), flat8(document)) == 0);
  }
}

// Photoshop answers a 32-bit file holding one of these blocks with its unknown-data prompt and
// drops the layer's settings, so the record goes without it and Patchy's own image resource
// brings it back. 8 and 16-bit files keep the block, and take it back from a 32-bit one.
void psd_32_bit_files_keep_adjustments_photoshop_refuses() {
  const auto settings_of = [](patchy::AdjustmentKind kind) {
    patchy::AdjustmentSettings settings;
    settings.kind = kind;
    return settings;
  };
  auto posterize = settings_of(patchy::AdjustmentKind::Posterize);
  posterize.posterize.levels = 7;
  auto threshold = settings_of(patchy::AdjustmentKind::Threshold);
  threshold.threshold.level = 99;
  auto vibrance = settings_of(patchy::AdjustmentKind::Vibrance);
  vibrance.vibrance.vibrance = 35;
  auto grain = settings_of(patchy::AdjustmentKind::Grain);
  grain.grain.amount = 44;
  const std::vector<std::pair<std::string, patchy::AdjustmentSettings>> kinds{
      {"nvrt", settings_of(patchy::AdjustmentKind::Invert)}, {"post", posterize}, {"thrs", threshold},
      {"vibA", vibrance}, {"grdm", settings_of(patchy::AdjustmentKind::GradientMap)}, {"grnA", grain},
      {"clrd", clarity_settings(65)}};
  auto document = document_of(clarity_picture(48, 32));
  for (const auto& [key, settings] : kinds) {
    patchy::Layer layer(document.allocate_layer_id(), key, patchy::LayerKind::Adjustment);
    patchy::configure_adjustment_layer(layer, settings);
    // Two share a native id: the writer gives one of them its own.
    patchy::set_photoshop_layer_id(layer, key == "post" || key == "thrs" ? 7 : 20 + static_cast<std::uint32_t>(layer.id()));
    document.add_layer(std::move(layer));
  }
  patchy::Layer placeholder(document.allocate_layer_id(), "Dehaze", patchy::LayerKind::Pixel);
  placeholder.metadata()[patchy::kLayerMetadataAdjustmentPlaceholderKind] = "clarity_dehaze";
  const auto dehaze = clarity_block({{"clarity", 25}, {"dehaze", 30}});
  placeholder.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"clrd", dehaze});
  document.add_layer(std::move(placeholder));

  const auto holds = [](const std::vector<std::uint8_t>& bytes, const std::string& key) {
    const auto tag = "8BIM" + key;
    return std::search(bytes.begin(), bytes.end(), tag.begin(), tag.end()) != bytes.end();
  };
  const auto check_layers = [&](const patchy::Document& reopened) {
    CHECK(reopened.layers().size() == kinds.size() + 2U);
    for (std::size_t index = 0; index < kinds.size(); ++index) {
      const auto& layer = reopened.layers()[index + 1];
      const auto settings = patchy::adjustment_settings_from_layer(layer);
      const auto wanted = patchy::adjustment_settings_from_layer(std::as_const(document).layers()[index + 1]);
      CHECK(layer.name() == kinds[index].first && settings.has_value() && wanted.has_value());
      CHECK(settings->kind == wanted->kind && settings->posterize.levels == wanted->posterize.levels &&
            settings->threshold.level == wanted->threshold.level &&
            settings->vibrance.vibrance == wanted->vibrance.vibrance && settings->grain.amount == wanted->grain.amount &&
            settings->clarity.clarity == wanted->clarity.clarity);
    }
    const auto& last = reopened.layers().back();
    CHECK(patchy::adjustment_placeholder_kind(last) == "clarity_dehaze");
    CHECK(std::any_of(last.unknown_psd_blocks().begin(), last.unknown_psd_blocks().end(),
                      [&](const auto& block) { return block.key == "clrd" && block.payload == dehaze; }));
  };

  const auto bytes8 = patchy::psd::DocumentIo::write_layered_rgb8(document);
  auto deep = document;
  patchy::convert_document_depth(deep, patchy::BitDepth::Float32);
  for (const bool large : {false, true}) {
    const auto bytes32 = patchy::psd::DocumentIo::write_layered_rgb8(deep, patchy::psd::WriteOptions{large});
    for (const auto& [key, settings] : kinds) {
      CHECK(holds(bytes8, key));
      CHECK(!holds(bytes32, key));
    }
    auto reopened = patchy::psd::DocumentIo::read(bytes32, kKeepDepth);
    CHECK(reopened.color_state().bit_depth == patchy::BitDepth::Float32);
    check_layers(reopened);
    CHECK(largest_difference(flat8(reopened), flat8(deep)) == 0);
    // An unedited resave, and the same document back at 8 bits with no trace of the resource.
    check_layers(patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(reopened), kKeepDepth));
    patchy::convert_document_depth(reopened, patchy::BitDepth::UInt8);
    const auto back = patchy::psd::DocumentIo::write_layered_rgb8(reopened);
    const std::string magic = "PtcA";
    CHECK(std::search(back.begin(), back.end(), magic.begin(), magic.end()) == back.end());
    for (const auto& [key, settings] : kinds) {
      CHECK(holds(back, key));
    }
    check_layers(patchy::psd::DocumentIo::read(back, kKeepDepth));
  }
  std::filesystem::create_directories("test-artifacts");
  patchy::psd::DocumentIo::write_layered_rgb8_file(deep, "test-artifacts/clarity-895-32-all-kinds.psd");
}

// Files saved by Photoshop 2027 (local-test-fixtures/clarity-psd): each comes back untouched,
// edited and with the layer made here, for the check in Photoshop (docs/photoshop-com.md).
// Files whose name holds "dehaze" use Dehaze and stay placeholders.
void clarity_photoshop_files_resave_if_available() {
  const auto folder = patchy::test::local_format_fixture_path("clarity-psd", "");
  patchy::test::skip_unless_exists(folder);
  const auto out = std::filesystem::path("test-artifacts") / "clarity-psd";
  std::filesystem::create_directories(out);
  int files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() != ".psd") {
      continue;
    }
    ++files;
    const auto stem = entry.path().stem().string();
    auto document = patchy::psd::DocumentIo::read_file(entry.path(), kKeepDepth);
    const auto id = document.layers().back().id();
    const auto settings = patchy::adjustment_settings_from_layer(std::as_const(document).layers().back());
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, out / (stem + "-untouched.psd"));
    if (stem.find("dehaze") != std::string::npos) {
      CHECK(!settings.has_value());
      CHECK(patchy::adjustment_placeholder_kind(std::as_const(document).layers().back()) == "clarity_dehaze");
      continue;
    }
    CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Clarity);
    auto made = document;
    made.remove_layer(id);
    made.add_layer(clarity_layer(made, settings->clarity.clarity, "Clarity made in Patchy"));
    patchy::psd::DocumentIo::write_layered_rgb8_file(made, out / (stem + "-made.psd"));
    CHECK(largest_difference(flat8(made), flat8(document)) == 0);
    patchy::configure_adjustment_layer(*document.find_layer(id), clarity_settings(-45));
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, out / (stem + "-edited.psd"));
  }
  CHECK(files > 0);
}

}  // namespace

std::vector<patchy::test::TestCase> clarity_adjustment_tests() {
  return {
      {"clarity_values_are_pinned", clarity_values_are_pinned},
      {"clarity_keeps_zero_and_even_pictures", clarity_keeps_zero_and_even_pictures},
      {"clarity_layer_renders_alike_everywhere", clarity_layer_renders_alike_everywhere},
      {"clarity_strengthens_and_softens_detail", clarity_strengthens_and_softens_detail},
      {"clarity_reaches_as_far_as_its_blur", clarity_reaches_as_far_as_its_blur},
      {"clarity_layer_reads_what_lies_below_it", clarity_layer_reads_what_lies_below_it},
      {"clarity_works_at_every_depth", clarity_works_at_every_depth},
      {"clarity_previews_look_like_the_picture", clarity_previews_look_like_the_picture},
      {"psd_clarity_reads_edits_and_writes_photoshops_block", psd_clarity_reads_edits_and_writes_photoshops_block},
      {"clarity_layer_reopens_from_psd", clarity_layer_reopens_from_psd},
      {"psd_32_bit_files_keep_adjustments_photoshop_refuses", psd_32_bit_files_keep_adjustments_photoshop_refuses},
      {"clarity_photoshop_files_resave_if_available", clarity_photoshop_files_resave_if_available},
  };
}
