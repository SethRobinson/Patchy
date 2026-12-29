// The Stroke band and the Smooth bevels on curved, anti-aliased and grainy edges, pinned by
// Photoshop 2027 (docs/layer-effects-render-stroke.md and docs/layer-effects-render.md, "Bevel
// and Emboss").
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/pixel_depth.hpp"
#include "formats/bmp_document_io.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "render/layer_style_mask_ops.hpp"
#include "test_harness.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "composite_corpus_support.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "test_groups.hpp"

namespace {

using patchy::test::solid_rgb;

struct RenderDifference {
  int worst{0};
  std::int64_t over_8{0};
  std::int64_t over_30{0};
};

// Pixels of `area` whose worst channel misses `reference` by more than 8 and by more than 30.
RenderDifference difference_in(const patchy::PixelBuffer& reference, const patchy::PixelBuffer& actual,
                               patchy::Rect area) {
  RenderDifference result;
  for (std::int32_t y = area.y; y < area.y + area.height; ++y) {
    for (std::int32_t x = area.x; x < area.x + area.width; ++x) {
      const auto* a = reference.pixel(x, y);
      const auto* b = actual.pixel(x, y);
      const int delta = std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
      result.worst = std::max(result.worst, delta);
      result.over_8 += delta > 8 ? 1 : 0;
      result.over_30 += delta > 30 ? 1 : 0;
    }
  }
  return result;
}

// Patchy's render of `psd` against Photoshop's flatten of it, which is over white where the
// document is transparent.
RenderDifference compare_with_photoshop(const std::filesystem::path& psd, const std::filesystem::path& bmp,
                                        std::optional<patchy::Rect> area = std::nullopt) {
  const auto reference = patchy::Compositor{}.flatten_rgb8(patchy::bmp::DocumentIo::read_file(bmp));
  std::vector<std::uint8_t> coverage;
  auto actual = patchy::Compositor{}.flatten_rgb8(patchy::psd::DocumentIo::read_file(psd), &coverage);
  CHECK(reference.width() == actual.width() && reference.height() == actual.height());
  for (std::int32_t y = 0; y < actual.height(); ++y) {
    for (std::int32_t x = 0; x < actual.width(); ++x) {
      const int alpha = coverage[static_cast<std::size_t>(y) * static_cast<std::size_t>(actual.width()) +
                                 static_cast<std::size_t>(x)];
      auto* pixel = actual.pixel(x, y);
      for (int channel = 0; channel < 3; ++channel) {
        pixel[channel] = static_cast<std::uint8_t>((pixel[channel] * alpha + 255 * (255 - alpha) + 127) / 255);
      }
    }
  }
  if (reference.width() != actual.width() || reference.height() != actual.height()) {
    return {255, 0, 0};
  }
  return difference_in(reference, actual, area.value_or(patchy::Rect{0, 0, reference.width(), reference.height()}));
}

struct SheetCell {
  const char* name;
  int limit;  // largest difference from Photoshop, in levels of 255
};

// One committed sheet: 72 px cells in rows of four, each the same invented sign (a ring, a slanted stem, a
// crescent and a patch of random alpha) with its own effect. Patchy wrote the PSD, Photoshop
// 2027 rendered the BMP.
void compare_sheet(const char* name, const std::vector<SheetCell>& cells) {
  constexpr std::int32_t kCell = 72;
  const auto psd = patchy::test::committed_psd_fixture_path(std::string(name) + ".psd");
  const auto bmp = psd.parent_path() / (std::string(name) + ".bmp");
  CHECK(std::filesystem::exists(psd));
  CHECK(std::filesystem::exists(bmp));
  const auto reference = patchy::Compositor{}.flatten_rgb8(patchy::bmp::DocumentIo::read_file(bmp));
  const auto actual = patchy::Compositor{}.flatten_rgb8(patchy::psd::DocumentIo::read_file(psd));
  const auto rows = static_cast<std::int32_t>(cells.size() / 4U);
  CHECK(reference.width() == 4 * kCell && reference.height() == rows * kCell);
  CHECK(actual.width() == 4 * kCell && actual.height() == rows * kCell);
  for (std::size_t cell = 0; cell < cells.size(); ++cell) {
    const auto column = static_cast<std::int32_t>(cell % 4U);
    const auto row = static_cast<std::int32_t>(cell / 4U);
    const auto difference =
        difference_in(reference, actual, patchy::Rect{column * kCell, row * kCell, kCell, kCell});
    std::cout << "  " << cells[cell].name << ": worst " << difference.worst << ", " << difference.over_8
              << " pixels off by more than 8\n";
    CHECK(difference.worst <= cells[cell].limit);
  }
}

void stroke_edge_distance_takes_the_nearest_edge_over_all_pixels() {
  constexpr int kSide = 21;
  constexpr int kMiddle = 10;
  const auto at = [](int x, int y) { return static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x); };
  const auto close = [](float a, double b) { return std::abs(static_cast<double>(a) - b) < 1.0e-4; };
  std::vector<float> field(static_cast<std::size_t>(kSide) * kSide, 1.0F);
  field[at(kMiddle, kMiddle)] = 0.0F;
  patchy::render_detail::stroke_edge_distance_in_place(field, kSide, kSide);
  const double diagonal = std::sqrt(2.0);
  const double knight = std::sqrt(5.0);
  // Straight, diagonal and knight's-move directions are exact; in between the steps add up.
  const struct {
    int dx;
    int dy;
    double distance;
  } expected[] = {{0, 0, 0.0},          {1, 0, 1.0},          {8, 0, 8.0},   {1, 1, diagonal},
                  {7, 7, 7 * diagonal}, {2, 1, knight},       {6, 3, 3 * knight},
                  {3, 1, 1.0 + knight}, {3, 2, knight + diagonal}, {8, 3, 2.0 + 3 * knight}};
  for (const auto& probe : expected) {
    for (const int sign_x : {-1, 1}) {
      for (const int sign_y : {-1, 1}) {
        CHECK(close(field[at(kMiddle + sign_x * probe.dx, kMiddle + sign_y * probe.dy)], probe.distance));
        CHECK(close(field[at(kMiddle + sign_x * probe.dy, kMiddle + sign_y * probe.dx)], probe.distance));
      }
    }
  }
  // An edge pixel that sits back counts with its offset, so a solid pixel one step further
  // away can be the nearer edge.
  std::fill(field.begin(), field.end(), 1.0F);
  field[at(9, 10)] = 0.9F;
  field[at(11, 11)] = 0.0F;
  patchy::render_detail::stroke_edge_distance_in_place(field, kSide, kSide);
  CHECK(close(field[at(9, 10)], 0.9));
  CHECK(close(field[at(10, 10)], diagonal));
  CHECK(close(field[at(8, 10)], 1.9));
  // No edge anywhere: nothing comes near.
  std::fill(field.begin(), field.end(), 1.0F);
  patchy::render_detail::stroke_edge_distance_in_place(field, kSide, kSide);
  CHECK(*std::min_element(field.begin(), field.end()) > 1.0e6F);
}

// A window that holds everything within the band's reach gives the band the same distances, bit
// for bit: a render strip draws what the whole layer draws.
void stroke_edge_distance_does_not_depend_on_the_window() {
  constexpr int kWidth = 160;
  constexpr int kHeight = 120;
  constexpr int kReach = 12;
  std::vector<float> whole(static_cast<std::size_t>(kWidth) * kHeight, 1.0F);
  std::uint32_t state = 4711U;
  for (auto& value : whole) {
    state = state * 1664525U + 1013904223U;
    if ((state >> 20U) % 60U == 0U) {
      value = static_cast<float>((state >> 8U) % 256U) / 255.0F;
    }
  }
  const auto seeds = whole;
  patchy::render_detail::stroke_edge_distance_in_place(whole, kWidth, kHeight);
  int compared = 0;
  int differing = 0;
  for (const auto& inner : {patchy::Rect{40, 30, 50, 20}, patchy::Rect{12, 41, 130, 7}, patchy::Rect{77, 12, 9, 90}}) {
    const patchy::Rect window{inner.x - kReach, inner.y - kReach, inner.width + 2 * kReach, inner.height + 2 * kReach};
    std::vector<float> part(static_cast<std::size_t>(window.width) * static_cast<std::size_t>(window.height));
    for (std::int32_t y = 0; y < window.height; ++y) {
      for (std::int32_t x = 0; x < window.width; ++x) {
        part[static_cast<std::size_t>(y) * window.width + x] =
            seeds[static_cast<std::size_t>(window.y + y) * kWidth + (window.x + x)];
      }
    }
    patchy::render_detail::stroke_edge_distance_in_place(part, window.width, window.height);
    for (std::int32_t y = kReach; y < kReach + inner.height; ++y) {
      for (std::int32_t x = kReach; x < kReach + inner.width; ++x) {
        const auto expected = whole[static_cast<std::size_t>(window.y + y) * kWidth + (window.x + x)];
        const auto actual = part[static_cast<std::size_t>(y) * window.width + x];
        if (std::min(expected, actual) < static_cast<float>(kReach)) {
          ++compared;
          differing += expected != actual ? 1 : 0;
        }
      }
    }
  }
  CHECK(compared > 2000);
  CHECK(differing == 0);
}

// The light dots in the outline of an anti-aliased title: a clear pixel that touches a faint
// pixel on one side and a solid one on the other belongs to the outline. Reading only the faint
// neighbor left it nearly bare.
void layer_stroke_has_no_holes_beside_faint_edge_pixels() {
  constexpr std::int32_t kSide = 24;
  const auto render = [](int left_alpha, int right_alpha, int below_right_alpha) {
    patchy::Document document(kSide, kSide, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Paper", solid_rgb(kSide, kSide, 255, 255, 255));
    patchy::PixelBuffer pixels(kSide, kSide, patchy::PixelFormat::rgba8());
    pixels.clear(0);
    pixels.pixel(11, 12)[3] = static_cast<std::uint8_t>(left_alpha);
    pixels.pixel(13, 12)[3] = static_cast<std::uint8_t>(right_alpha);
    pixels.pixel(13, 13)[3] = static_cast<std::uint8_t>(below_right_alpha);
    auto& layer = document.add_layer(patchy::Layer(document.allocate_layer_id(), "Edge", std::move(pixels)));
    patchy::LayerStroke stroke;
    stroke.enabled = true;
    stroke.position = patchy::LayerStrokePosition::Outside;
    stroke.size = 1.0F;
    stroke.opacity = 1.0F;
    stroke.color = patchy::RgbColor{0, 0, 0};
    layer.layer_style().strokes.push_back(stroke);
    return static_cast<int>(patchy::Compositor{}.flatten_rgb8(document).pixel(12, 12)[0]);
  };
  // Solid neighbor straight beside it: fully covered, whatever the other side holds.
  for (const int faint : {0, 1, 26, 128}) {
    CHECK(render(faint, 255, 0) == 0);
    CHECK(render(255, faint, 0) == 0);
  }
  // Solid neighbor at the diagonal: 1 + 1 - sqrt(2) of the pixel.
  const int diagonal_only = render(0, 0, 255);
  CHECK(std::abs(diagonal_only - static_cast<int>(std::lround(255.0 * (std::sqrt(2.0) - 1.0)))) <= 1);
  CHECK(render(26, 0, 255) == diagonal_only);
  // Only the faint neighbor: its own tenth of a pixel.
  CHECK(std::abs(render(26, 0, 0) - 229) <= 1);
}

void psd_photoshop_stroke_curves_fixture_matches_render() {
  compare_sheet("photoshop-stroke-curves",
                {{"Outside 1", 3},
                 {"Outside 2", 3},
                 {"Outside 3", 3},
                 {"Outside 8", 3},
                 {"Inside 1", 3},
                 {"Inside 2", 3},
                 {"Center 1", 3},
                 {"Center 3", 3}});
}

// The sheet's layers tiled over a canvas large enough to render in strips, stepped down column
// by column so that every strip boundary cuts through a stroke and a bevel.
void check_sheet_in_strips(const char* name) {
  constexpr std::int32_t kWidth = 2400;
  constexpr std::int32_t kHeight = 1800;
  const auto sheet =
      patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path(std::string(name) + ".psd"));
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgb8());
  document.metadata().patterns = sheet.metadata().patterns;
  document.add_pixel_layer("Paper", solid_rgb(kWidth, kHeight, 214, 200, 171));
  std::vector<const patchy::Layer*> cells;
  for (const auto& layer : sheet.layers()) {
    if (!layer.layer_style().strokes.empty() || !layer.layer_style().bevels.empty()) {
      cells.push_back(&layer);
    }
  }
  CHECK(cells.size() == 8 || cells.size() == 12);
  for (std::size_t column = 0; column < cells.size(); ++column) {
    for (std::int32_t y = -20 + static_cast<std::int32_t>(column) * 9; y < kHeight; y += 88) {
      const auto& cell = *cells[column];
      patchy::Layer copy(document.allocate_layer_id(), cell.name(), cell.pixels());
      copy.set_bounds(patchy::Rect{40 + static_cast<std::int32_t>(column) * 100, y, cell.pixels().width(),
                                   cell.pixels().height()});
      copy.set_opacity(cell.opacity());
      copy.set_blend_mode(cell.blend_mode());
      copy.layer_style() = cell.layer_style();
      document.add_layer(std::move(copy));
    }
  }
  const auto strips = patchy::Compositor{}.flatten_rgb8(document);
  const patchy::test::corpus::ScopedSingleThreadedRender single_threaded;
  const auto one_pass = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(strips.data().size() == one_pass.data().size());
  CHECK(std::equal(strips.data().begin(), strips.data().end(), one_pass.data().begin()));
}

void layer_stroke_curves_render_alike_in_strips() { check_sheet_in_strips("photoshop-stroke-curves"); }

// Photoshop's captures of the title the light dots were reported on, its Stroke alone at every
// position and size, and the Smooth bevel sheets (local-test-fixtures/stroke-light-dots,
// README.txt there). The title has five more effects and a painted map under it, so it keeps a
// wider margin than the single-effect probes.
void photoshop_title_stroke_probes_match_if_available() {
  const auto root = patchy::test::local_fixtures_root() / "stroke-light-dots";
  patchy::test::skip_unless_exists(root / "title-strokes");
  int compared = 0;
  for (const auto& entry : std::filesystem::directory_iterator(root / "title-strokes")) {
    if (entry.path().extension() != ".psd") {
      continue;
    }
    auto bmp = entry.path();
    bmp.replace_extension(".bmp");
    const auto difference = compare_with_photoshop(entry.path(), bmp, patchy::Rect{100, 10, 500, 240});
    std::cout << "  " << entry.path().stem().string() << ": worst " << difference.worst << "\n";
    CHECK(difference.over_30 == 0);
    CHECK(difference.worst <= 20);
    ++compared;
  }
  CHECK(compared == 15);
}

void psd_photoshop_bevel_curves_fixture_matches_render() {
  // An Outer Bevel still shades the layer's share of a half-transparent pixel, where Photoshop
  // shades the backdrop's alone; everywhere else those two cells are as close as the others.
  compare_sheet("photoshop-bevel-curves",
                {{"Size 1", 3},
                 {"Size 2", 3},
                 {"Size 5 Depth 10", 3},
                 {"Size 6", 3},
                 {"Size 1 texture", 3},
                 {"Size 4 texture", 3},
                 {"Size 1 with outside stroke", 3},
                 {"Opacity 50 Multiply", 3},
                 {"Outer Bevel 5 texture", 30},
                 {"Emboss 6 texture", 3},
                 {"Emboss 8 Depth 10", 4},
                 {"Outer Bevel 3", 30}});
}

void layer_bevel_curves_render_alike_in_strips() { check_sheet_in_strips("photoshop-bevel-curves"); }

patchy::Document beveled_document(patchy::LayerBevelEmboss bevel, patchy::RgbColor paper) {
  constexpr std::int32_t kSide = 48;
  patchy::Document document(kSide, kSide, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Paper", solid_rgb(kSide, kSide, paper.red, paper.green, paper.blue));
  // An anti-aliased disc beside a block at a third of full coverage.
  patchy::PixelBuffer pixels(kSide, kSide, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < kSide; ++y) {
    for (std::int32_t x = 0; x < kSide; ++x) {
      auto* pixel = pixels.pixel(x, y);
      const double inside = 14.3 - std::hypot(x - 18.2, y - 22.6) + 0.5;
      pixel[0] = 226;
      pixel[1] = 138;
      pixel[2] = 34;
      pixel[3] = static_cast<std::uint8_t>(std::lround(255.0 * std::clamp(inside, 0.0, 1.0)));
      if (x >= 36 && x < 45 && y >= 8 && y < 40) {
        pixel[3] = 85;
      }
    }
  }
  auto& layer = document.add_layer(patchy::Layer(document.allocate_layer_id(), "Shape", std::move(pixels)));
  bevel.enabled = true;
  bevel.angle_degrees = 120.0F;
  bevel.altitude_degrees = 30.0F;
  bevel.highlight_opacity = 1.0F;
  bevel.shadow_opacity = 1.0F;
  layer.layer_style().bevels.push_back(bevel);
  return document;
}

// A Smooth surface is never shallower than one pixel in Photoshop: Size 1 shades like Size 2, and
// below a Depth that depends on the size nothing gets flatter.
void compositor_smooth_bevel_size_and_depth_have_a_floor() {
  const auto render = [](patchy::BevelEmbossStyleKind style, float size, float depth) {
    patchy::LayerBevelEmboss bevel;
    bevel.style = style;
    bevel.size = size;
    bevel.depth = depth;
    return patchy::Compositor{}.flatten_rgb8(beveled_document(bevel, patchy::RgbColor{214, 200, 171}));
  };
  const auto same = [](const patchy::PixelBuffer& a, const patchy::PixelBuffer& b) {
    return std::equal(a.data().begin(), a.data().end(), b.data().begin(), b.data().end());
  };
  using Style = patchy::BevelEmbossStyleKind;
  for (const auto style : {Style::InnerBevel, Style::OuterBevel, Style::Emboss, Style::PillowEmboss}) {
    CHECK(same(render(style, 1.0F, 1.0F), render(style, 2.0F, 1.0F)));
    CHECK(same(render(style, 1.0F, 0.01F), render(style, 1.0F, 0.5F)));
    CHECK(!same(render(style, 1.0F, 0.5F), render(style, 1.0F, 0.75F)));
  }
  // Depth times the blur's reach is that depth in pixels (Emboss blurs by half its Size).
  CHECK(same(render(Style::InnerBevel, 5.0F, 0.01F), render(Style::InnerBevel, 5.0F, 0.2F)));
  CHECK(!same(render(Style::InnerBevel, 5.0F, 0.2F), render(Style::InnerBevel, 5.0F, 0.3F)));
  CHECK(same(render(Style::Emboss, 8.0F, 0.01F), render(Style::Emboss, 8.0F, 0.25F)));
  CHECK(!same(render(Style::Emboss, 8.0F, 0.25F), render(Style::Emboss, 8.0F, 0.4F)));
}

// An Inner Bevel shades the layer's own color, and that color meets the backdrop once: whatever
// the shading, white and black paper show through a soft pixel by exactly its missing coverage.
void compositor_inner_bevel_leaves_the_backdrop_share_alone() {
  for (const float opacity : {1.0F, 0.5F}) {
    const auto render = [opacity](std::uint8_t paper, bool shaded) {
      patchy::LayerBevelEmboss bevel;
      bevel.style = patchy::BevelEmbossStyleKind::InnerBevel;
      bevel.size = 4.0F;
      bevel.depth = shaded ? 2.0F : 1.0F;
      auto document = beveled_document(bevel, patchy::RgbColor{paper, paper, paper});
      auto& layer = document.layers().back();
      layer.set_opacity(opacity);
      layer.layer_style().bevels.front().enabled = shaded;
      return patchy::Compositor{}.flatten_rgb8(document);
    };
    const auto on_white = render(255, true);
    const auto on_black = render(0, true);
    const auto plain_white = render(255, false);
    const auto plain_black = render(0, false);
    int worst = 0;
    int shaded_soft_pixels = 0;
    for (std::int32_t y = 0; y < on_white.height(); ++y) {
      for (std::int32_t x = 0; x < on_white.width(); ++x) {
        for (int channel = 0; channel < 3; ++channel) {
          const int share = on_white.pixel(x, y)[channel] - on_black.pixel(x, y)[channel];
          const int plain_share = plain_white.pixel(x, y)[channel] - plain_black.pixel(x, y)[channel];
          worst = std::max(worst, std::abs(share - plain_share));
          if (plain_share > 20 && plain_share < 235 &&
              std::abs(on_white.pixel(x, y)[channel] - plain_white.pixel(x, y)[channel]) > 10) {
            ++shaded_soft_pixels;
          }
        }
      }
    }
    CHECK(worst <= 1);
    CHECK(shaded_soft_pixels > 50);
  }
}

void deep_compositor_bevel_curves_match_8_bit() {
  auto document = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-bevel-curves.psd"));
  const auto flat8 = patchy::Compositor{}.flatten_rgb8(document);
  patchy::convert_document_depth(document, patchy::BitDepth::UInt16);
  const auto narrowed = patchy::convert_pixel_buffer_depth(patchy::Compositor{}.flatten_rgba_deep(document),
                                                           patchy::BitDepth::UInt8, patchy::SampleKind::Color);
  const auto difference = difference_in(flat8, narrowed, patchy::Rect{0, 0, flat8.width(), flat8.height()});
  std::cout << "  16-bit against 8-bit: worst " << difference.worst << "\n";
  CHECK(difference.worst <= 2);
}

void photoshop_smooth_bevel_probes_match_if_available() {
  const auto root = patchy::test::local_fixtures_root() / "stroke-light-dots";
  patchy::test::skip_unless_exists(root / "smooth-bevels");
  int compared = 0;
  int worst = 0;
  for (const auto& entry : std::filesystem::directory_iterator(root / "smooth-bevels")) {
    if (entry.path().extension() != ".psd") {
      continue;
    }
    auto bmp = entry.path();
    bmp.replace_extension(".bmp");
    const auto difference = compare_with_photoshop(entry.path(), bmp);
    if (difference.worst > 3) {
      std::cout << "  " << entry.path().stem().string() << ": worst " << difference.worst << "\n";
    }
    CHECK(difference.worst <= 3);
    worst = std::max(worst, difference.worst);
    ++compared;
  }
  std::cout << "  " << compared << " sheets, worst " << worst << "\n";
  CHECK(compared > 80);
}

// The whole title, all six effects on, over its painted map. Before the Stroke and bevel rules
// 423 of its pixels were more than 60 levels lighter than Photoshop's: the light dots.
void photoshop_dungeon_title_matches_if_available() {
  const auto title = patchy::test::local_fixtures_root() / "stroke-light-dots" / "title" / "dungeon-scroll-title.psd";
  patchy::test::skip_unless_exists(title);
  auto bmp = title;
  bmp.replace_extension(".bmp");
  const auto difference = compare_with_photoshop(title, bmp, patchy::Rect{100, 10, 500, 240});
  std::cout << "  title: worst " << difference.worst << ", " << difference.over_8 << " off by more than 8, "
            << difference.over_30 << " off by more than 30\n";
  CHECK(difference.over_30 == 0);
  CHECK(difference.over_8 <= 3000);
}

}  // namespace

std::vector<patchy::test::TestCase> stroke_bevel_curves_tests() {
  return {
      {"stroke_edge_distance_takes_the_nearest_edge_over_all_pixels",
       stroke_edge_distance_takes_the_nearest_edge_over_all_pixels},
      {"stroke_edge_distance_does_not_depend_on_the_window", stroke_edge_distance_does_not_depend_on_the_window},
      {"layer_stroke_has_no_holes_beside_faint_edge_pixels", layer_stroke_has_no_holes_beside_faint_edge_pixels},
      {"psd_photoshop_stroke_curves_fixture_matches_render", psd_photoshop_stroke_curves_fixture_matches_render},
      {"layer_stroke_curves_render_alike_in_strips", layer_stroke_curves_render_alike_in_strips},
      {"photoshop_title_stroke_probes_match_if_available", photoshop_title_stroke_probes_match_if_available},
      {"psd_photoshop_bevel_curves_fixture_matches_render", psd_photoshop_bevel_curves_fixture_matches_render},
      {"layer_bevel_curves_render_alike_in_strips", layer_bevel_curves_render_alike_in_strips},
      {"compositor_smooth_bevel_size_and_depth_have_a_floor", compositor_smooth_bevel_size_and_depth_have_a_floor},
      {"compositor_inner_bevel_leaves_the_backdrop_share_alone",
       compositor_inner_bevel_leaves_the_backdrop_share_alone},
      {"deep_compositor_bevel_curves_match_8_bit", deep_compositor_bevel_curves_match_8_bit},
      {"photoshop_smooth_bevel_probes_match_if_available", photoshop_smooth_bevel_probes_match_if_available},
      {"photoshop_dungeon_title_matches_if_available", photoshop_dungeon_title_matches_if_available},
  };
}
