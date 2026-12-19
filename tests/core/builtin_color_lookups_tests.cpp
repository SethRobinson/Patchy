// The built-in Color Lookup looks (docs/builtin-luts.md): persisted ids, the shipped .cube
// files against their formulas, and the embed a built-in look makes in a PSD.

#include "core/adjustment_layer.hpp"
#include "core/builtin_color_lookups.hpp"
#include "core/document.hpp"
#include "core/splitmix64.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::filesystem::path builtin_luts_folder() {
  return patchy::test::source_root_path() / "packaging" / "luts";
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> to_bytes(const std::string& text) {
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

// The ids are persisted (file names, and the LUT3DFileName a document embeds): this list is
// append-only. A new look goes at the end of both this list and the table.
void builtin_color_lookup_ids_are_permanent_and_unique() {
  const std::vector<std::string_view> expected{
      "patchy-warm",          "patchy-cool",
      "patchy-warm-fade",     "patchy-cool-fade",
      "patchy-matte",         "patchy-split-tone-warm-cool",
      "patchy-split-tone-gold-teal", "patchy-soft-contrast",
      "patchy-strong-contrast", "patchy-muted",
      "patchy-vivid",         "patchy-bw-neutral",
      "patchy-bw-red-filter", "patchy-bw-green-filter",
      "patchy-sepia",         "patchy-blue-tone",
      "patchy-cross-process", "patchy-day-for-night",
  };
  const auto looks = patchy::builtin_color_lookups();
  CHECK(looks.size() == expected.size());
  std::set<std::string> ids;
  std::set<std::string> names;
  for (std::size_t i = 0; i < looks.size(); ++i) {
    const std::string id = looks[i].id;
    const std::string name = looks[i].name;
    CHECK(i < expected.size() && id == expected[i]);
    CHECK(ids.insert(id).second);
    CHECK(!name.empty() && names.insert(name).second);
    CHECK(name.find('"') == std::string::npos);
    CHECK(std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }));
    CHECK(patchy::builtin_color_lookup_file_name(looks[i]) == id + ".cube");
    CHECK(patchy::find_builtin_color_lookup(id) == &looks[i]);
  }
  CHECK(patchy::find_builtin_color_lookup("patchy-none") == nullptr);
}

// packaging/luts holds exactly one file per look, byte for byte what the formula gives (so a
// toolchain whose arithmetic differs fails here), and generating twice gives the same bytes.
void builtin_color_lookup_files_match_their_formulas() {
  const auto folder = builtin_luts_folder();
  std::set<std::string> on_disk;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() == ".cube") {
      on_disk.insert(entry.path().filename().string());
    }
  }
  std::size_t total = 0;
  for (const auto& look : patchy::builtin_color_lookups()) {
    const auto name = patchy::builtin_color_lookup_file_name(look);
    const auto text = patchy::builtin_color_lookup_cube_text(look);
    CHECK(text == patchy::builtin_color_lookup_cube_text(look));
    const auto file = read_bytes(folder / name);
    const bool same = file == to_bytes(text);
    if (!same) {
      std::printf("  %s differs from its formula: run scripts/dev/generate-builtin-luts.ps1\n", name.c_str());
    }
    CHECK(same);
    CHECK(on_disk.erase(name) == 1U);
    total += file.size();
  }
  CHECK(on_disk.empty());
  std::printf("  %zu tables, %zu bytes\n", patchy::builtin_color_lookups().size(), total);
}

// Each shipped file parses as a 17-point .cube that keeps its bytes, and Patchy's
// tetrahedral render of it stays near the formula it was sampled from: within 1.25
// levels, except Vivid, whose clipped saturation bends sharply at the gamut edge (4.5).
void builtin_color_lookup_tables_follow_their_formulas() {
  for (const auto& look : patchy::builtin_color_lookups()) {
    const auto text = patchy::builtin_color_lookup_cube_text(look);
    const auto bytes = to_bytes(text);
    const auto parsed = patchy::parse_color_lookup_file(bytes, "cube");
    CHECK(parsed.table != nullptr);
    if (parsed.table == nullptr) {
      continue;
    }
    CHECK(parsed.table->size == patchy::kBuiltinColorLookupGridSize);
    CHECK(parsed.table->source_format == "cube");
    CHECK(parsed.table->source == bytes);
    double worst = 0.0;
    std::uint64_t state = 0x6C75747321ULL;
    for (int sample = 0; sample < 20000; ++sample) {
      int rgb[3];
      if (sample < 256) {
        rgb[0] = rgb[1] = rgb[2] = sample;
      } else {
        for (auto& channel : rgb) {
          state = patchy::splitmix64(state);
          channel = static_cast<int>(state >> 56U);
        }
      }
      const auto rendered = parsed.table->apply(rgb[0], rgb[1], rgb[2]);
      const auto exact = patchy::builtin_color_lookup_color(look, rgb[0] / 255.0, rgb[1] / 255.0, rgb[2] / 255.0);
      for (int c = 0; c < 3; ++c) {
        worst = std::max(worst, std::abs(rendered[static_cast<std::size_t>(c)] - exact[static_cast<std::size_t>(c)] * 255.0));
      }
    }
    const double tolerance = std::string_view(look.id) == "patchy-vivid" ? 4.5 : 1.25;
    std::printf("  %-28s max %.2f levels\n", look.id, worst);
    CHECK(worst <= tolerance);
  }
}

patchy::Layer color_lookup_layer(patchy::Document& document, const patchy::BuiltinColorLookup& look, int width,
                                 int height) {
  const auto text = patchy::builtin_color_lookup_cube_text(look);
  const auto parsed = patchy::parse_color_lookup_file(to_bytes(text), "cube");
  patchy::register_color_lookup_table(parsed.table);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::ColorLookup;
  settings.color_lookup.table = parsed.table;
  settings.color_lookup.name = patchy::builtin_color_lookup_file_name(look);
  patchy::Layer layer(document.allocate_layer_id(), "Color Lookup", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(width, height));
  patchy::configure_adjustment_layer(layer, settings);
  return layer;
}

// A built-in look embeds as a loaded file does: LUT3DFileName is the file name and
// LUT3DFileData the file's bytes, and it reads back as the same table and name. The two-look
// document is the Photoshop open and render check's input (docs/builtin-luts.md, "Tests").
void builtin_color_lookup_embeds_like_a_loaded_file() {
  const auto* warm_fade = patchy::find_builtin_color_lookup("patchy-warm-fade");
  const auto* gold_teal = patchy::find_builtin_color_lookup("patchy-split-tone-gold-teal");
  CHECK(warm_fade != nullptr && gold_teal != nullptr);
  if (warm_fade == nullptr || gold_teal == nullptr) {
    return;
  }
  const auto text = patchy::builtin_color_lookup_cube_text(*warm_fade);
  const auto parsed = patchy::parse_color_lookup_file(to_bytes(text), "cube");
  CHECK(parsed.table != nullptr);
  if (parsed.table == nullptr) {
    return;
  }
  patchy::ColorLookupAdjustment adjustment;
  adjustment.table = parsed.table;
  adjustment.name = "patchy-warm-fade.cube";
  const auto payload = patchy::psd::photoshop_color_lookup_payload(adjustment, nullptr);
  patchy::psd::BigEndianReader reader(payload);
  CHECK(reader.read_u16() == 1U);
  CHECK(reader.read_u32() == 16U);
  const auto descriptor = patchy::psd::read_descriptor(reader);
  const auto* data = patchy::psd::descriptor_value(descriptor, "LUT3DFileData");
  CHECK(data != nullptr && data->raw_value == to_bytes(text));
  const auto* name = patchy::psd::descriptor_value(descriptor, "LUT3DFileName");
  CHECK(name != nullptr && name->string_value == "patchy-warm-fade.cube");

  // A hue and gray chart under Warm Fade and Gold/Teal, saved and read back.
  constexpr int width = 96;
  constexpr int height = 64;
  patchy::PixelBuffer chart(width, height, patchy::PixelFormat::rgba8());
  std::uint64_t state = 0x636861727421ULL;
  for (int y = 0; y < height; ++y) {
    auto row = chart.row(y);
    for (int x = 0; x < width; ++x) {
      std::uint8_t rgb[3];
      if (y < 8) {
        rgb[0] = rgb[1] = rgb[2] = static_cast<std::uint8_t>(x * 255 / (width - 1));
      } else {
        for (auto& channel : rgb) {
          state = patchy::splitmix64(state);
          channel = static_cast<std::uint8_t>(state >> 56U);
        }
      }
      row[static_cast<std::size_t>(x) * 4U] = rgb[0];
      row[static_cast<std::size_t>(x) * 4U + 1U] = rgb[1];
      row[static_cast<std::size_t>(x) * 4U + 2U] = rgb[2];
      row[static_cast<std::size_t>(x) * 4U + 3U] = 255;
    }
  }
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Chart", std::move(chart));
  document.add_layer(color_lookup_layer(document, *warm_fade, width, height));
  document.add_layer(color_lookup_layer(document, *gold_teal, width, height));
  const auto psd = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(psd);
  std::vector<std::string> names;
  for (const auto& layer : reread.layers()) {
    const auto settings = patchy::adjustment_settings_from_layer(layer);
    if (settings.has_value() && settings->kind == patchy::AdjustmentKind::ColorLookup) {
      CHECK(settings->color_lookup.table != nullptr);
      names.push_back(settings->color_lookup.name);
    }
  }
  CHECK((names == std::vector<std::string>{"patchy-warm-fade.cube", "patchy-split-tone-gold-teal.cube"}));
  std::filesystem::create_directories("test-artifacts");
  std::ofstream artifact("test-artifacts/builtin-color-lookups-two-looks.psd", std::ios::binary);
  artifact.write(reinterpret_cast<const char*>(psd.data()), static_cast<std::streamsize>(psd.size()));
}

}  // namespace

std::vector<patchy::test::TestCase> builtin_color_lookups_tests() {
  return {
      {"builtin_color_lookup_ids_are_permanent_and_unique", builtin_color_lookup_ids_are_permanent_and_unique},
      {"builtin_color_lookup_files_match_their_formulas", builtin_color_lookup_files_match_their_formulas},
      {"builtin_color_lookup_tables_follow_their_formulas", builtin_color_lookup_tables_follow_their_formulas},
      {"builtin_color_lookup_embeds_like_a_loaded_file", builtin_color_lookup_embeds_like_a_loaded_file},
  };
}
