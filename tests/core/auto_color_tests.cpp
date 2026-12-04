#include "core/pixel_buffer.hpp"
#include "filters/auto_levels_math.hpp"
#include "filters/filter_registry.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

// Auto Color against Photoshop 2027 (docs/adjustments-calibration.md, "Auto Color").

namespace {

struct ProbeBand {
  std::array<std::uint8_t, 3> color;
  int share;  // ten-thousandths of the image; the last band takes what is left
  std::array<std::uint8_t, 3> photoshop;
};

struct Probe {
  const char* name;
  std::vector<ProbeBand> bands;
};

constexpr std::int32_t kProbeSize = 200;

// Bands of flat color in row order, as the calibration probes were laid out.
patchy::PixelBuffer make_band_image(const std::vector<ProbeBand>& bands) {
  patchy::PixelBuffer pixels(kProbeSize, kProbeSize, patchy::PixelFormat::rgb8());
  const auto total = kProbeSize * kProbeSize;
  std::int32_t position = 0;
  for (std::size_t index = 0; index < bands.size(); ++index) {
    const auto count = index + 1 == bands.size() ? total - position : bands[index].share * total / 10000;
    for (std::int32_t offset = 0; offset < count; ++offset) {
      const auto at = position + offset;
      auto* px = pixels.pixel(at % kProbeSize, at / kProbeSize);
      std::copy(bands[index].color.begin(), bands[index].color.end(), px);
    }
    position += count;
  }
  return pixels;
}

std::int32_t band_start(const std::vector<ProbeBand>& bands, std::size_t band) {
  std::int32_t position = 0;
  for (std::size_t index = 0; index < band; ++index) {
    position += bands[index].share * (kProbeSize * kProbeSize) / 10000;
  }
  return position;
}

patchy::FilterRegistry make_registry() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  return registry;
}

// Photoshop 2027's Auto Color on 1000 x 1000 probes of flat color bands, captured over COM
// (the Levels event with autoBlackWhite and autoNeutrals). Each band lists its color, its
// share of the image and the color Photoshop gave it. The probes cover the dark and light
// colors (n1 to fd4: neutral ends, colored ends, a uniform cast, a light color that would
// clip a channel) and the neutral-midtone snap (m1 on: members and non-members of the
// neutral region at its lightness and chroma limits, two neutral groups of unequal rank).
const std::vector<Probe>& photoshop_probes() {
  static const std::vector<Probe> probes{
    {"n1", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {102, 102, 102}}, {{200, 200, 200}, 1000, {255, 255, 255}}, {{140, 140, 140}, 4000, {153, 153, 153}}}},
    {"d1", {{{60, 50, 40}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {99, 102, 104}}, {{200, 200, 200}, 1000, {255, 255, 255}}, {{140, 140, 140}, 4000, {153, 153, 153}}}},
    {"c1", {{{50, 42, 32}, 1000, {0, 0, 0}}, {{110, 94, 72}, 4000, {103, 103, 104}}, {{200, 170, 130}, 1000, {255, 255, 255}}, {{140, 119, 91}, 4000, {154, 152, 154}}}},
    {"c3", {{{60, 62, 62}, 1000, {0, 0, 0}}, {{120, 114, 102}, 4000, {103, 103, 104}}, {{210, 190, 160}, 1000, {255, 255, 255}}, {{150, 139, 121}, 4000, {154, 152, 154}}}},
    {"l1", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {102, 102, 102}}, {{200, 170, 130}, 1000, {255, 204, 136}}, {{140, 140, 140}, 4000, {153, 153, 153}}}},
    {"l3", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {110, 109, 110}}, {{200, 190, 180}, 1000, {255, 255, 255}}, {{140, 140, 140}, 4000, {160, 164, 171}}}},
    {"l4", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {120, 120, 120}}, {{200, 200, 150}, 1000, {255, 255, 255}}, {{140, 140, 140}, 4000, {168, 168, 219}}}},
    {"m1", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{120, 110, 100}, 4000, {119, 102, 85}}, {{200, 200, 200}, 1000, {255, 255, 255}}, {{150, 140, 130}, 4000, {170, 153, 136}}}},
    {"m2", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{118, 110, 104}, 4000, {103, 103, 103}}, {{200, 200, 200}, 1000, {255, 255, 255}}, {{148, 140, 134}, 4000, {157, 154, 153}}}},
    {"m5", {{{50, 50, 50}, 1000, {0, 0, 0}}, {{115, 110, 105}, 4000, {102, 102, 103}}, {{200, 200, 200}, 1000, {255, 255, 255}}, {{180, 100, 60}, 4000, {218, 85, 22}}}},
    {"h1", {{{30, 30, 30}, 1000, {0, 0, 0}}, {{160, 110, 60}, 4000, {161, 118, 59}}, {{220, 190, 150}, 1000, {235, 236, 235}}, {{60, 110, 160}, 4000, {37, 118, 255}}}},
    {"h6", {{{30, 30, 30}, 1000, {0, 0, 0}}, {{160, 110, 60}, 4000, {166, 120, 55}}, {{230, 200, 170}, 1000, {255, 255, 255}}, {{60, 110, 160}, 4000, {38, 120, 237}}}},
    {"s2", {{{60, 40, 20}, 1000, {0, 0, 0}}, {{160, 110, 60}, 4000, {159, 99, 51}}, {{220, 220, 220}, 1000, {255, 255, 255}}, {{60, 110, 160}, 4000, {0, 99, 179}}}},
    {"nv80", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{88, 80, 72}, 4000, {88, 80, 72}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"nv90", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {217, 40, 47}}, {{98, 90, 82}, 4000, {90, 90, 90}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {34, 40, 223}}}},
    {"nv128", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {217, 40, 47}}, {{136, 128, 120}, 4000, {128, 128, 128}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {33, 40, 223}}}},
    {"nv166", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {216, 40, 49}}, {{174, 166, 158}, 4000, {166, 166, 166}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {32, 40, 224}}}},
    {"nv176", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{184, 176, 168}, 4000, {184, 176, 168}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"nc30", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {207, 41, 68}}, {{158, 128, 98}, 4000, {129, 129, 129}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {18, 41, 229}}}},
    {"nc32", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{160, 128, 96}, 4000, {160, 128, 96}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"nr30", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {211, 50, 50}}, {{158, 128, 128}, 4000, {138, 139, 139}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {24, 50, 224}}}},
    {"nr40", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{168, 128, 128}, 4000, {168, 128, 128}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"nb30", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {216, 33, 57}}, {{128, 128, 98}, 4000, {119, 119, 118}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {33, 33, 226}}}},
    {"nb40", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{128, 128, 88}, 4000, {128, 128, 88}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"nw1", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {218, 38, 47}}, {{138, 128, 118}, 3000, {134, 125, 126}}, {{118, 138, 128}, 1000, {113, 135, 135}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {36, 38, 223}}}},
    {"fd1", {{{60, 51, 39}, 1000, {0, 0, 0}}, {{110, 110, 110}, 4000, {91, 96, 102}}, {{200, 170, 130}, 1000, {255, 195, 131}}, {{140, 140, 140}, 4000, {146, 145, 146}}}},
    {"fd4", {{{60, 51, 39}, 1000, {0, 0, 0}}, {{110, 94, 72}, 4000, {91, 92, 92}}, {{180, 153, 117}, 980, {219, 219, 219}}, {{200, 120, 60}, 20, {255, 148, 59}}, {{140, 119, 91}, 4000, {146, 146, 146}}}},
    {"i_m1a", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {220, 40, 40}}, {{119, 102, 85}, 4000, {119, 102, 85}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {40, 40, 220}}}},
    {"i_m2b", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {214, 41, 52}}, {{167, 153, 143}, 4000, {155, 155, 155}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {29, 41, 225}}}},
    {"i_d1a", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {224, 40, 33}}, {{91, 102, 112}, 4000, {102, 102, 102}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {49, 40, 216}}}},
    {"i_l4a", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {226, 56, 17}}, {{102, 102, 153}, 4000, {120, 120, 120}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {56, 56, 205}}}},
    {"i_two", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 2000, {215, 41, 50}}, {{116, 102, 92}, 2000, {103, 103, 103}}, {{167, 153, 143}, 2000, {157, 154, 153}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 2000, {30, 41, 224}}}},
    {"x_small", {{{0, 0, 0}, 1000, {0, 0, 0}}, {{220, 40, 40}, 3750, {217, 40, 47}}, {{98, 90, 82}, 500, {90, 90, 90}}, {{255, 255, 255}, 1000, {255, 255, 255}}, {{40, 40, 220}, 3750, {34, 40, 223}}}},
  };
  return probes;
}

void auto_color_matches_photoshop_probe_captures() {
  const auto registry = make_registry();
  int worst = 0;
  for (const auto& probe : photoshop_probes()) {
    auto pixels = make_band_image(probe.bands);
    registry.apply("patchy.filters.auto_color", pixels);
    for (std::size_t band = 0; band < probe.bands.size(); ++band) {
      const auto at = band_start(probe.bands, band);
      const auto* px = pixels.pixel(at % kProbeSize, at / kProbeSize);
      for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto error = std::abs(static_cast<int>(px[channel]) - static_cast<int>(probe.bands[band].photoshop[channel]));
        worst = std::max(worst, error);
        if (error > 2) {
          std::cout << "auto color probe " << probe.name << " band " << band << " channel " << channel << ": "
                    << static_cast<int>(px[channel]) << " vs Photoshop "
                    << static_cast<int>(probe.bands[band].photoshop[channel]) << '\n';
        }
        CHECK(error <= 2);
      }
    }
  }
  std::cout << "auto color: worst difference from Photoshop over " << photoshop_probes().size() << " probes: " << worst
            << '\n';
}

void auto_color_engine_path_matches_registry_path_on_probes() {
  const auto registry = make_registry();
  for (const auto& probe : photoshop_probes()) {
    auto legacy = make_band_image(probe.bands);
    auto engine = legacy;
    registry.apply("patchy.filters.auto_color", legacy);
    registry.apply(registry.default_invocation("patchy.filters.auto_color"), engine);
    bool same = true;
    for (std::int32_t y = 0; y < kProbeSize && same; ++y) {
      for (std::int32_t x = 0; x < kProbeSize && same; ++x) {
        same = std::equal(legacy.pixel(x, y), legacy.pixel(x, y) + 3, engine.pixel(x, y));
      }
    }
    CHECK(same);
  }
}

// A neutral image has no cast to remove: Auto Color is then Auto Tone's stretch, with no
// brightness push. (Before the Photoshop calibration it drove every channel's mean to 128.)
void auto_color_leaves_a_neutral_image_to_the_stretch() {
  const auto registry = make_registry();
  patchy::PixelBuffer tone(64, 64, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 64; ++y) {
    for (std::int32_t x = 0; x < 64; ++x) {
      // A dark scene: three quarters of the pixels under 60, the rest up to 172.
      const auto index = y * 64 + x;
      const auto value = static_cast<std::uint8_t>(index % 4 != 0 ? 8 + (index * 7) % 52 : 60 + (index * 13) % 113);
      auto* px = tone.pixel(x, y);
      px[0] = px[1] = px[2] = value;
    }
  }
  auto color = tone;
  registry.apply("patchy.filters.auto_tone", tone);
  registry.apply("patchy.filters.auto_color", color);
  double mean = 0.0;
  for (std::int32_t y = 0; y < 64; ++y) {
    for (std::int32_t x = 0; x < 64; ++x) {
      const auto* stretched = tone.pixel(x, y);
      const auto* px = color.pixel(x, y);
      CHECK(px[0] == px[1]);
      CHECK(px[1] == px[2]);
      CHECK(std::abs(static_cast<int>(px[0]) - static_cast<int>(stretched[0])) <= 2);
      mean += px[0];
    }
  }
  mean /= 64.0 * 64.0;
  CHECK(mean < 100.0);  // the dark scene stays dark
}

// A uniform warm cast over a scene with neutral content comes out neutral from end to end.
void auto_color_removes_a_uniform_cast() {
  const auto registry = make_registry();
  patchy::PixelBuffer pixels(100, 100, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 100; ++y) {
    for (std::int32_t x = 0; x < 100; ++x) {
      const auto gray = 20.0 + 2.0 * static_cast<double>((x + y * 37) % 100);
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(std::lround(gray * 1.00 + 12.0));
      px[1] = static_cast<std::uint8_t>(std::lround(gray * 0.85 + 6.0));
      px[2] = static_cast<std::uint8_t>(std::lround(gray * 0.65));
    }
  }
  registry.apply("patchy.filters.auto_color", pixels);
  int worst = 0;
  for (std::int32_t y = 0; y < 100; ++y) {
    for (std::int32_t x = 0; x < 100; ++x) {
      const auto* px = pixels.pixel(x, y);
      worst = std::max({worst, std::abs(px[0] - px[1]), std::abs(px[1] - px[2])});
    }
  }
  CHECK(worst <= 4);
}

void auto_color_passes_degenerate_images_through() {
  const auto registry = make_registry();
  // A flat image and a single pixel have no range to work with.
  patchy::PixelBuffer flat(8, 8, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      auto* px = flat.pixel(x, y);
      px[0] = 90;
      px[1] = 120;
      px[2] = 40;
    }
  }
  const auto flat_before = flat;
  registry.apply("patchy.filters.auto_color", flat);
  CHECK(std::equal(flat.pixel(0, 0), flat.pixel(0, 0) + 3, flat_before.pixel(0, 0)));
  CHECK(std::equal(flat.pixel(7, 7), flat.pixel(7, 7) + 3, flat_before.pixel(7, 7)));

  patchy::PixelBuffer single(1, 1, patchy::PixelFormat::rgb8());
  single.pixel(0, 0)[0] = 10;
  single.pixel(0, 0)[1] = 200;
  single.pixel(0, 0)[2] = 77;
  registry.apply("patchy.filters.auto_color", single);
  CHECK(single.pixel(0, 0)[0] == 10);
  CHECK(single.pixel(0, 0)[1] == 200);
  CHECK(single.pixel(0, 0)[2] == 77);

  // A constant channel stays as it is while the other two stretch.
  patchy::PixelBuffer constant_blue(32, 32, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 32; ++y) {
    for (std::int32_t x = 0; x < 32; ++x) {
      auto* px = constant_blue.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(40 + x * 4);
      px[1] = static_cast<std::uint8_t>(40 + x * 4);
      px[2] = 77;
    }
  }
  registry.apply("patchy.filters.auto_color", constant_blue);
  CHECK(constant_blue.pixel(0, 0)[2] == 77);
  CHECK(constant_blue.pixel(31, 31)[2] == 77);
  CHECK(constant_blue.pixel(0, 5)[0] == 0);
  CHECK(constant_blue.pixel(31, 5)[0] == 255);
}

// The neutral snap moves color, not brightness: the three gammas multiply to 1.
void auto_color_snap_gammas_multiply_to_one() {
  patchy::AutoColorAnalysis analysis;
  const std::array<std::array<std::uint8_t, 3>, 3> colors{{{0, 0, 0}, {255, 255, 255}, {150, 128, 104}}};
  const std::array<int, 3> counts{100, 100, 800};
  for (int pass = 0; pass < 2; ++pass) {
    for (std::size_t index = 0; index < colors.size(); ++index) {
      for (int repeat = 0; repeat < counts[index]; ++repeat) {
        if (pass == 0) {
          analysis.add_extreme_sample(colors[index].data());
        } else {
          analysis.add_midtone_sample(colors[index].data());
        }
      }
    }
    if (pass == 0) {
      CHECK(analysis.resolve_points());
    }
  }
  const auto curves = analysis.curves();
  CHECK(curves[0].gamma_percent < 100);
  CHECK(curves[2].gamma_percent > 100);
  const auto product = curves[0].gamma_percent / 100.0 * (curves[1].gamma_percent / 100.0) *
                       (curves[2].gamma_percent / 100.0);
  CHECK(std::abs(product - 1.0) < 0.02);
  for (const auto& curve : curves) {
    CHECK(curve.active);
    CHECK(std::abs(curve.black) < 1e-9);
    CHECK(std::abs(curve.white - 255.0) < 1e-9);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> auto_color_tests() {
  return {
      {"auto_color_matches_photoshop_probe_captures", auto_color_matches_photoshop_probe_captures},
      {"auto_color_engine_path_matches_registry_path_on_probes",
       auto_color_engine_path_matches_registry_path_on_probes},
      {"auto_color_leaves_a_neutral_image_to_the_stretch", auto_color_leaves_a_neutral_image_to_the_stretch},
      {"auto_color_removes_a_uniform_cast", auto_color_removes_a_uniform_cast},
      {"auto_color_passes_degenerate_images_through", auto_color_passes_degenerate_images_through},
      {"auto_color_snap_gammas_multiply_to_one", auto_color_snap_gammas_multiply_to_one},
  };
}
