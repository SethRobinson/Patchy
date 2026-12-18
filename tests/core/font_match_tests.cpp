// Find Matching Font's scorer (GitHub issue 844, core/font_match.hpp, docs/font-matching.md):
// the selection's ink does not depend on the text's color or polarity, a transparent layer's
// ink is its alpha, the same line at another size scores as nearly identical while another
// shape does not, a wider drawing of the same shapes pays the ratio penalty, and a score is
// the same number every time.
#include "core/font_match.hpp"
#include "core/font_match_index.hpp"
#include "font_index_writer.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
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

// Letters for an index, from a shape in em units (y down from the baseline): 96 samples an em,
// averaged down to 24 pixels an em, the way the index is made.
template <typename Shape>
patchy::test::IndexStyle index_style(const char* family, const std::string& letters, const Shape& on) {
  patchy::test::IndexStyle style;
  style.family = family;
  style.name = "Regular";
  style.letters[0].advance = 300;  // the space
  for (const char c : letters) {
    auto& letter = style.letters[static_cast<std::size_t>(c - 32)];
    letter.advance = 700;
    letter.left = 0;
    letter.top = -24;
    letter.width = 17;
    letter.height = 24;
    int box[4] = {1000, 1000, -1000, -1000};
    for (int y = 0; y < 24; ++y) {
      for (int x = 0; x < 17; ++x) {
        int hits = 0;
        for (int sy = 0; sy < 4; ++sy) {
          for (int sx = 0; sx < 4; ++sx) {
            const int px = x * 4 + sx;
            const int py = (y - 24) * 4 + sy;
            if (on(c, (px + 0.5) / 96.0, (py + 0.5) / 96.0)) {
              ++hits;
              box[0] = std::min(box[0], px);
              box[1] = std::min(box[1], py);
              box[2] = std::max(box[2], px + 1);
              box[3] = std::max(box[3], py + 1);
            }
          }
        }
        letter.values.push_back(static_cast<std::uint8_t>(hits * 15 / 16));
      }
    }
    for (std::size_t side = 0; side < 4; ++side) {
      letter.ink[side] = static_cast<std::int16_t>(box[side]);
    }
  }
  return style;
}

// Upright stems and rings, and the same letters slanted.
bool upright_letter(char c, double u, double v) {
  if (c == 'l') {
    return u > 0.1 && u < 0.25 && v > -0.9;
  }
  if (c == 'o') {
    const double r = std::hypot(u - 0.35, v + 0.3);
    return r < 0.28 && r > 0.16;
  }
  return (u > 0.08 && u < 0.2 && v > -0.7) || (u > 0.45 && u < 0.57 && v > -0.7) ||
         (u > 0.08 && u < 0.57 && v > -0.42 && v < -0.3);
}
bool slanted_letter(char c, double u, double v) { return upright_letter(c, u + v * 0.3, v); }

// The line as a picture of its own, drawn from the shapes at `em` pixels, `tracking` em apart, each
// letter moved by its nudge.
template <typename Shape>
FontMatchInk shape_line(const std::string& text, double em, double tracking, const Shape& on,
                        const std::vector<double>& nudges = {}) {
  FontMatchInk ink;
  ink.width = static_cast<int>((static_cast<double>(text.size()) * (0.7 + tracking) + 1.0) * em);
  ink.height = static_cast<int>(1.5 * em);
  for (int y = 0; y < ink.height; ++y) {
    for (int x = 0; x < ink.width; ++x) {
      int hits = 0;
      for (int s = 0; s < 16; ++s) {
        const int column = s % 4;
        const int row = s / 4;
        const double v = (y + (row + 0.5) / 4) / em - 1.2;
        double pen = 0.3;
        bool inside = false;
        for (std::size_t i = 0; i < text.size(); ++i) {
          pen += i < nudges.size() ? nudges[i] : 0.0;
          const double u = (x + (column + 0.5) / 4) / em - pen;
          inside = inside || (text[i] != ' ' && v < 0 && u > 0 && u < 0.7 && on(text[i], u, v));
          pen += (text[i] == ' ' ? 0.3 : 0.7) + tracking;
        }
        hits += inside ? 1 : 0;
      }
      ink.values.push_back(static_cast<float>(hits / 16.0));
    }
  }
  return ink;
}

// Placeholder, barcode and symbol faces are no candidates, by family name alone.
void font_match_leaves_out_families_that_draw_no_letters() {
  for (const auto* family :
       {"Redacted", "Redacted Script", "redacted script", " Redacted Script Bold ", "Flow Block", "Flow Circular",
        "Flow Rounded", "Adobe Blank", "Adobe Blank 2", "Adobe NotDef", "BLOKK", "BLOKK Neue", "Linefont", "Wavefont",
        "Libre Barcode 39", "Libre Barcode EAN13 Text", "Webdings", "Wingdings", "Wingdings 3", "Marlett",
        "MS Reference Specialty", "Yarndings 12 Charted"}) {
    if (!patchy::font_match_family_draws_no_letters(family)) {
      throw std::runtime_error(std::string("still a candidate: ") + family);
    }
  }
  // A listed name is a whole name or a whole first part: never the start of another word.
  for (const auto* family : {"", "Flow", "Flower Power", "Flow Blocks", "Redactedly", "Wingdings2", "Arial", "Jost",
                             "Alien Block", "Porter Sans Block", "Futura XBlkIt BT", "Symbol", "Barcode"}) {
    if (patchy::font_match_family_draws_no_letters(family)) {
      throw std::runtime_error(std::string("left out: ") + family);
    }
  }
}

void font_index_finds_the_style_a_line_is_drawn_in() {
  const std::string letters = "loH";
  const auto raw = patchy::test::font_index_block(
      {index_style("Slanted", letters, slanted_letter), index_style("Upright", letters, upright_letter)});
  const auto styles = patchy::read_font_index_block(raw);
  CHECK(styles.size() == 2U);
  CHECK(styles[0].family == "Slanted" && styles[1].family == "Upright" && styles[1].name == "Regular");
  const std::vector<double> trackings{0.0, -0.03, 0.05, 0.12, 0.25};
  const FontMatchSettings settings;
  for (const double em : {20.0, 37.0, 110.0}) {
    for (const double tracking : {0.0, 0.12}) {
      const auto target = patchy::font_match_prepare_target(shape_line("Hol loH", em, tracking, upright_letter), settings);
      CHECK(target.has_value());
      const auto same = patchy::score_font_index_style(styles[1], 24, "Hol loH", *target, settings, trackings);
      const auto other = patchy::score_font_index_style(styles[0], 24, "Hol loH", *target, settings, trackings);
      CHECK(same.has_value() && other.has_value());
      CHECK(same->cost < 0.04 && other->cost > same->cost * 3.0);
      // At 20 pixels the ink box's whole pixels are wider than the smallest spacing step.
      CHECK(std::abs(same->tracking - tracking) <= (em < 30.0 ? 0.05 : 0.0));
      CHECK(std::abs(same->em_pixels - em) <= std::max(1.5, em * 0.04));
      const auto again = patchy::score_font_index_style(styles[1], 24, "Hol loH", *target, settings, trackings);
      CHECK(again->cost == same->cost);
    }
  }
  // Only whole printable ASCII lines whose every letter the style has.
  const auto target = patchy::font_match_prepare_target(shape_line("Hol", 40, 0.0, upright_letter), settings);
  CHECK(!patchy::score_font_index_style(styles[1], 24, "Hole", *target, settings, trackings).has_value());
  CHECK(!patchy::score_font_index_style(styles[1], 24, "H\xc3\xb6l", *target, settings, trackings).has_value());
  CHECK(!patchy::score_font_index_style(styles[1], 24, "   ", *target, settings, trackings).has_value());
  CHECK(!patchy::font_index_can_compose("") && !patchy::font_index_can_compose("caf\xc3\xa9") &&
        patchy::font_index_can_compose("Hol ~"));
  const auto drawn = patchy::draw_font_index_line(styles[1], 24, "Hol", 0.0, 80);
  CHECK(drawn.has_value() && drawn->height == 80 && drawn->width > 80 &&
        drawn->values.size() == static_cast<std::size_t>(drawn->width) * 80U);
}

void font_index_applies_kerning() {
  auto plain = index_style("Plain", "lo", upright_letter);
  auto kerned = plain;
  kerned.family = "Kerned";
  kerned.kerning = {{'l', 'o', -250}, {'o', 'l', 120}};
  const auto raw = patchy::test::font_index_block({plain, kerned});
  const auto styles = patchy::read_font_index_block(raw);
  CHECK(styles.size() == 2U);
  const FontMatchSettings settings;
  const std::vector<double> none{0.0};
  const auto target = patchy::font_match_prepare_target(
      shape_line("lolo", 60, 0.0, upright_letter, {0.0, -0.25, 0.12, -0.25}), settings);
  CHECK(target.has_value());
  const auto with = patchy::score_font_index_style(styles[1], 24, "lolo", *target, settings, none);
  const auto without = patchy::score_font_index_style(styles[0], 24, "lolo", *target, settings, none);
  CHECK(with.has_value() && without.has_value() && with->cost < 0.04 && without->cost > with->cost * 3.0);
}

// The index is a download: a short or altered file is refused and never read out of bounds.
void font_index_refuses_damaged_files() {
  auto style = index_style("Upright", "loH", upright_letter);
  style.kerning = {{'l', 'o', -50}};
  const auto raw = patchy::test::font_index_block({style});
  const auto file = patchy::test::font_index_file({raw, raw}, 2);
  const auto header = patchy::read_font_index_header(file);
  CHECK(header.has_value() && header->pixels_per_em == 24 && header->styles == 2 && header->blocks.size() == 2U);
  CHECK(header->commit == std::string(40, 'c') && header->blocks[1].raw_size == raw.size());
  CHECK(header->blocks[1].offset + header->blocks[1].packed_size == file.size());
  for (std::size_t size = 0; size < file.size(); ++size) {
    CHECK(!patchy::read_font_index_header(std::span<const std::uint8_t>(file).first(size)).has_value());
  }
  auto longer = file;
  longer.push_back(0);
  CHECK(!patchy::read_font_index_header(longer).has_value());
  auto later = file;
  later[4] = 2;  // another version
  CHECK(!patchy::read_font_index_header(later).has_value());
  for (std::size_t size = 0; size < raw.size(); ++size) {
    CHECK(patchy::read_font_index_block(std::span<const std::uint8_t>(raw).first(size)).empty());
  }
  // Any one byte changed: either refused or still safe to compose from.
  const FontMatchSettings settings;
  const std::vector<double> none{0.0};
  const auto target = patchy::font_match_prepare_target(shape_line("lo", 40, 0.0, upright_letter), settings);
  CHECK(target.has_value());
  for (std::size_t at = 0; at < raw.size(); ++at) {
    auto bad = raw;
    bad[at] = static_cast<std::uint8_t>(bad[at] ^ 0xffU);
    for (const auto& read : patchy::read_font_index_block(bad)) {
      (void)patchy::score_font_index_style(read, 24, "lo", *target, settings, none);
    }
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
      {"font_match_leaves_out_families_that_draw_no_letters", font_match_leaves_out_families_that_draw_no_letters},
      {"font_index_finds_the_style_a_line_is_drawn_in", font_index_finds_the_style_a_line_is_drawn_in},
      {"font_index_applies_kerning", font_index_applies_kerning},
      {"font_index_refuses_damaged_files", font_index_refuses_damaged_files},
  };
}
