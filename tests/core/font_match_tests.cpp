// Find Matching Font's scorer (GitHub issue 844, core/font_match.hpp, docs/font-matching.md):
// the selection's ink does not depend on the text's color or polarity, a transparent layer's
// ink is its alpha, the same line at another size scores as nearly identical while another
// shape does not, a wider drawing of the same shapes pays the ratio penalty, and a score is
// the same number every time.
#include "core/font_match.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using patchy::FontMatchInk;
using patchy::FontMatchSettings;

// A synthetic "line of text": a row of bars and rings, drawn as coverage at `scale` (1 = the
// pattern's own 40 x 12 units), so the same line can be drawn at several sizes.
FontMatchInk draw_line(int pattern, double scale, double stretch = 1.0) {
  const int width = static_cast<int>(std::ceil(44 * scale * stretch));
  const int height = static_cast<int>(std::ceil(16 * scale));
  FontMatchInk ink;
  ink.width = width;
  ink.height = height;
  ink.values.assign(static_cast<std::size_t>(width) * height, 0.0f);
  // Supersampled coverage of the shapes, in pattern units (origin 2, 2).
  constexpr int kSamples = 4;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      int hits = 0;
      for (int sy = 0; sy < kSamples; ++sy) {
        for (int sx = 0; sx < kSamples; ++sx) {
          const double u = ((x + (sx + 0.5) / kSamples) / scale) / stretch - 2.0;
          const double v = (y + (sy + 0.5) / kSamples) / scale - 2.0;
          if (u < 0 || v < 0 || u >= 40 || v >= 12) {
            continue;
          }
          const int cell = static_cast<int>(u / 8);  // five letters, 8 units each
          const double cu = u - cell * 8;
          bool on = false;
          if (pattern == 0) {
            // bars of alternating height and a ring
            on = (cell % 2 == 0) ? (cu >= 1 && cu < 3) : (std::hypot(cu - 4, v - 6) < 3.5 && std::hypot(cu - 4, v - 6) > 2.0);
          } else {
            // the same cells with thick slanted strokes
            on = std::abs((cu - 2) - (12 - v) * 0.35) < 1.6;
          }
          hits += on ? 1 : 0;
        }
      }
      ink.values[static_cast<std::size_t>(y) * width + x] = static_cast<float>(hits) / (kSamples * kSamples);
    }
  }
  return ink;
}

// The coverage as RGBA pixels: `ink` color over `paper` color.
std::vector<std::uint8_t> to_rgba(const FontMatchInk& ink, const std::uint8_t (&text)[3], const std::uint8_t (&paper)[3],
                                  int margin = 6) {
  const int width = ink.width + 2 * margin;
  const int height = ink.height + 2 * margin;
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const int ix = x - margin;
      const int iy = y - margin;
      const double a = (ix >= 0 && iy >= 0 && ix < ink.width && iy < ink.height) ? ink.at(ix, iy) : 0.0;
      auto* p = &rgba[(static_cast<std::size_t>(y) * width + x) * 4];
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::lround(paper[c] + (text[c] - paper[c]) * a));
      }
      p[3] = 255;
    }
  }
  return rgba;
}

double cost_of(const FontMatchInk& selection, const FontMatchInk& candidate) {
  const FontMatchSettings settings;
  const auto target = patchy::font_match_prepare_target(selection, settings);
  CHECK(target.has_value());
  const auto score = patchy::font_match_score(*target, candidate, settings);
  CHECK(score.has_value());
  return score->cost;
}

void font_match_ink_ignores_text_color_and_polarity() {
  const auto line = draw_line(0, 2.0);
  const int margin = 6;
  const std::uint8_t black[3]{0, 0, 0};
  const std::uint8_t white[3]{255, 255, 255};
  const std::uint8_t navy[3]{20, 30, 90};
  const std::uint8_t yellow[3]{250, 220, 40};
  const int width = line.width + 2 * margin;
  const int height = line.height + 2 * margin;
  const auto dark_on_light = to_rgba(line, black, white, margin);
  const auto light_on_dark = to_rgba(line, white, black, margin);
  const auto yellow_on_navy = to_rgba(line, yellow, navy, margin);
  const auto a = patchy::font_match_ink_from_rgba(dark_on_light.data(), width, height, width * 4u);
  const auto b = patchy::font_match_ink_from_rgba(light_on_dark.data(), width, height, width * 4u);
  const auto c = patchy::font_match_ink_from_rgba(yellow_on_navy.data(), width, height, width * 4u);
  CHECK(a.values.size() == b.values.size() && a.values.size() == c.values.size());
  for (std::size_t i = 0; i < a.values.size(); ++i) {
    CHECK(std::abs(a.values[i] - b.values[i]) < 0.02f);
    CHECK(std::abs(a.values[i] - c.values[i]) < 0.03f);
  }
  // The paper is no ink and the strokes' cores are full ink.
  CHECK(a.at(0, 0) == 0.0f);
  float strongest = 0.0f;
  for (const float v : a.values) {
    strongest = std::max(strongest, v);
  }
  CHECK(strongest == 1.0f);
}

void font_match_ink_of_a_transparent_layer_is_its_alpha() {
  const auto line = draw_line(0, 2.0);
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(line.width) * line.height * 4, 0);
  for (std::size_t i = 0; i < line.values.size(); ++i) {
    rgba[i * 4 + 0] = 200;  // the color of a layer's text does not matter
    rgba[i * 4 + 1] = 10;
    rgba[i * 4 + 2] = 10;
    rgba[i * 4 + 3] = static_cast<std::uint8_t>(std::lround(line.values[i] * 255.0f));
  }
  const auto ink = patchy::font_match_ink_from_rgba(rgba.data(), line.width, line.height, line.width * 4u);
  for (std::size_t i = 0; i < line.values.size(); ++i) {
    CHECK(std::abs(ink.values[i] - line.values[i]) < 0.01f);
  }
}

void font_match_same_line_at_another_size_scores_closest() {
  const auto selection = draw_line(0, 2.0);
  const double same_big = cost_of(selection, draw_line(0, 5.0));
  const double same_small = cost_of(selection, draw_line(0, 1.5));
  const double other = cost_of(selection, draw_line(1, 5.0));
  CHECK(cost_of(selection, selection) < 1e-9);
  CHECK(same_big < 0.05);
  CHECK(same_small < 0.08);
  CHECK(other > same_big + 0.2);
  CHECK(other > same_small + 0.2);
}

void font_match_a_wider_drawing_pays_the_ratio_penalty() {
  const auto selection = draw_line(0, 3.0);
  FontMatchSettings settings;
  const auto target = patchy::font_match_prepare_target(selection, settings);
  CHECK(target.has_value());
  const auto wide = patchy::font_match_score(*target, draw_line(0, 3.0, 1.3), settings);
  CHECK(wide.has_value());
  settings.aspect_weight = 0.0;
  const auto unpenalized = patchy::font_match_score(*target, draw_line(0, 3.0, 1.3), settings);
  CHECK(unpenalized.has_value());
  const double stretch = std::log(1.3);
  // The ink boxes differ by about the stretch (edge pixels round), weighted by the default 2.
  CHECK(std::abs((wide->cost - unpenalized->cost) - 2.0 * stretch * stretch) < 0.02);
}

void font_match_scores_are_deterministic_and_need_ink() {
  const auto selection = draw_line(0, 2.5);
  const auto candidate = draw_line(1, 4.0);
  const double first = cost_of(selection, candidate);
  for (int i = 0; i < 3; ++i) {
    const double again = cost_of(selection, candidate);
    CHECK(std::memcmp(&first, &again, sizeof(double)) == 0);
  }
  FontMatchInk blank;
  blank.width = 30;
  blank.height = 10;
  blank.values.assign(300, 0.0f);
  CHECK(!patchy::font_match_prepare_target(blank, FontMatchSettings{}).has_value());
  const auto target = patchy::font_match_prepare_target(selection, FontMatchSettings{});
  CHECK(target.has_value());
  CHECK(!patchy::font_match_score(*target, blank, FontMatchSettings{}).has_value());
  // A plain paper selection (no color far from the border's) holds no ink either.
  std::vector<std::uint8_t> paper(static_cast<std::size_t>(20) * 10 * 4, 230);
  const auto none = patchy::font_match_ink_from_rgba(paper.data(), 20, 10, 80);
  CHECK(!patchy::font_match_prepare_target(none, FontMatchSettings{}).has_value());
}

void font_match_resample_keeps_the_mean() {
  const auto line = draw_line(1, 3.0);
  const patchy::FontMatchBox box{0, 0, line.width, line.height};
  double mean = 0.0;
  for (const float v : line.values) {
    mean += v;
  }
  mean /= static_cast<double>(line.values.size());
  for (const auto& size : {std::pair{line.width / 3, line.height / 3}, std::pair{line.width * 2, line.height * 2}}) {
    const auto out = patchy::font_match_resample(line, box, size.first, size.second);
    double out_mean = 0.0;
    for (const double v : out) {
      out_mean += v;
    }
    out_mean /= static_cast<double>(out.size());
    CHECK(std::abs(out_mean - mean) < 0.01);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> font_match_tests() {
  return {
      {"font_match_ink_ignores_text_color_and_polarity", font_match_ink_ignores_text_color_and_polarity},
      {"font_match_ink_of_a_transparent_layer_is_its_alpha", font_match_ink_of_a_transparent_layer_is_its_alpha},
      {"font_match_same_line_at_another_size_scores_closest", font_match_same_line_at_another_size_scores_closest},
      {"font_match_a_wider_drawing_pays_the_ratio_penalty", font_match_a_wider_drawing_pays_the_ratio_penalty},
      {"font_match_scores_are_deterministic_and_need_ink", font_match_scores_are_deterministic_and_need_ink},
      {"font_match_resample_keeps_the_mean", font_match_resample_keeps_the_mean},
  };
}
