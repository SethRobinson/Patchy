// Photoshop Dynamic Text in a PSD (docs/txt2-dynamic-text.md): what Patchy reads from a Block layer, and
// what it writes back when the layer is left alone, moved or edited (GitHub issue 896).
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_area.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_dynamic_text.hpp"
#include "psd/psd_text_engine_block.hpp"
#include "psd/psd_text_runs.hpp"
#include "psd_dynamic_text_fixture.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::Document;
using patchy::Layer;
using patchy::psd::DynamicTextLine;
using patchy::psd::PsdTextParagraphRun;
using patchy::psd::PsdTextStyleRun;
using patchy::test::dynamic_text_fixture_lines;
using patchy::test::dynamic_text_fixture_psd;

bool near(double a, double b, double tolerance = 0.001) { return std::abs(a - b) <= tolerance; }

PsdTextStyleRun style_run(int start, int length, double size) {
  PsdTextStyleRun run;
  run.start = start;
  run.length = length;
  run.size = size;
  return run;
}

PsdTextParagraphRun paragraph_run(int start, int length, int justification = 0) {
  PsdTextParagraphRun run;
  run.start = start;
  run.length = length;
  run.justification = justification;
  return run;
}

std::array<double, 6> text_transform(const Layer& layer) {
  return patchy::parse_layer_affine_transform(layer.metadata().at(patchy::kLayerMetadataTextTransform)).value();
}

std::vector<std::uint8_t> type_record(const Layer& layer) {
  const auto& blocks = layer.unknown_psd_blocks();
  const auto found = std::find_if(blocks.begin(), blocks.end(), [](const auto& block) { return block.key == "TySh"; });
  return found != blocks.end() ? found->payload : std::vector<std::uint8_t>{};
}

std::optional<patchy::psd::TextEngineBlock> text_engine(const Document& document) {
  const auto& blocks = document.metadata().unknown_psd_resources;
  const auto found = std::find_if(blocks.begin(), blocks.end(), [](const auto& block) { return block.key == "Txt2"; });
  return found != blocks.end() ? patchy::psd::TextEngineBlock::parse(found->payload) : std::nullopt;
}

// The text of each run of a layer with its size.
std::vector<std::pair<std::string, double>> sized_runs(const Layer& layer) {
  std::vector<std::pair<std::string, double>> result;
  const auto& text = layer.metadata().at(patchy::kLayerMetadataText);
  for (const auto& run : patchy::psd::text_style_runs_from_layer(layer)) {
    result.emplace_back(text.substr(static_cast<std::size_t>(run.start), static_cast<std::size_t>(run.length)), run.size);
  }
  return result;
}

void psd_dynamic_text_lines_become_sized_paragraphs() {
  const auto lines = dynamic_text_fixture_lines();
  const auto converted = patchy::psd::dynamic_block_as_point_text(
      "SUMMER\nbig sale this week", {style_run(0, 25, 40.0)}, {paragraph_run(0, 7), paragraph_run(7, 18)}, lines, 1.0);
  CHECK(converted.has_value());
  if (!converted) return;
  // The space Photoshop broke the second paragraph at becomes the line break.
  CHECK(converted->text == "SUMMER\nbig sale\nthis week");
  CHECK(converted->runs.size() == 3U && converted->paragraphs.size() == 3U);
  if (converted->runs.size() != 3U || converted->paragraphs.size() != 3U) return;
  CHECK(near(converted->runs[0].size, 100.0) && near(converted->runs[1].size, 120.0) && near(converted->runs[2].size, 80.0));
  CHECK(converted->runs[0].auto_leading);
  CHECK(near(converted->runs[1].leading.value_or(0.0), 116.0) && near(converted->runs[2].leading.value_or(0.0), 101.0));
  CHECK(converted->paragraphs[1].start == 7 && converted->paragraphs[1].length == 9);
  // The anchor is the leftmost line's start on the first baseline; the other lines are indented to their own.
  CHECK(near(converted->anchor[0], -8.0) && near(converted->anchor[1], 73.0));
  CHECK(near(converted->paragraphs[0].start_indent, 4.0) && near(converted->paragraphs[1].start_indent, 0.0) &&
        near(converted->paragraphs[2].start_indent, 6.0));
}

void psd_dynamic_text_conversion_covers_breaks_gaps_and_sides() {
  // A break with no space to give up (Chinese, Japanese) gets a line break of its own, and the styles of the
  // letters after it move along.
  const auto split = patchy::psd::dynamic_block_as_point_text(
      "\xE5\xA4\xA7\xE5\xAE\x89\xE5\x80\x89\xE5\xBA\xAB", {style_run(0, 3, 20.0), style_run(3, 1, 30.0)},
      {paragraph_run(0, 4)}, {{0, 2, 0.0, 100.0, 50.0, 2.0}, {2, 2, 0.0, 100.0, 110.0, 1.5}}, 1.0);
  CHECK(split.has_value() && split->text == "\xE5\xA4\xA7\xE5\xAE\x89\n\xE5\x80\x89\xE5\xBA\xAB");
  CHECK(split.has_value() && split->runs.size() == 3U && split->runs[0].length == 3 && near(split->runs[0].size, 40.0) &&
        split->runs[2].start == 4 && near(split->runs[2].size, 45.0));

  // A word gap scales the spaces between the words.
  const auto gap = patchy::psd::dynamic_block_as_point_text("a b", {style_run(0, 3, 10.0)}, {paragraph_run(0, 3)},
                                                            {{0, 4, 0.0, 30.0, 10.0, 1.0}}, 3.0);
  CHECK(gap.has_value() && gap->runs.size() == 3U);
  CHECK(gap.has_value() && near(gap->runs[1].horizontal_scale, 3.0) && near(gap->runs[2].horizontal_scale, 1.0));
  const auto closed = patchy::psd::dynamic_block_as_point_text("a b", {style_run(0, 3, 10.0)}, {paragraph_run(0, 3)},
                                                               {{0, 4, 0.0, 30.0, 10.0, 1.0}}, -1.0);
  CHECK(closed.has_value() && closed->runs.size() == 3U && near(closed->runs[1].horizontal_scale, 0.02));

  // An empty line has its size and leading in the line break before it, where Patchy's text looks for them.
  const auto blank = patchy::psd::dynamic_block_as_point_text(
      "a\n\nb", {style_run(0, 4, 10.0)}, {paragraph_run(0, 2), paragraph_run(2, 1), paragraph_run(3, 1)},
      {{0, 2, 0.0, 30.0, 20.0, 3.0}, {2, 1, 0.0, 0.0, 45.0, 2.0}, {3, 2, 0.0, 30.0, 75.0, 2.5}}, 1.0);
  CHECK(blank.has_value() && blank->text == "a\n\nb" && blank->paragraphs.size() == 3U && blank->runs.size() == 4U);
  CHECK(blank.has_value() && near(blank->runs[0].size, 30.0) && blank->runs[1].start == 1 &&
        near(blank->runs[1].size, 20.0) && near(blank->runs[1].leading.value_or(0.0), 25.0));
  CHECK(blank.has_value() && near(blank->runs[2].size, 20.0) && near(blank->runs[3].leading.value_or(0.0), 30.0));

  // Photoshop draws no list markers in a Block. An item's own line break is a line like any other.
  auto item = paragraph_run(0, 3);
  item.list = {patchy::TextListStyle::Number, 0};
  const auto listed = patchy::psd::dynamic_block_as_point_text("a\xE2\x80\xA8" "b", {style_run(0, 3, 10.0)}, {item},
                                                               {{0, 2, 0.0, 9.0, 9.0, 1.0}, {2, 1, 0.0, 9.0, 20.0, 1.0}}, 1.0);
  CHECK(listed.has_value() && listed->text == "a\nb" && listed->paragraphs.size() == 2U);
  CHECK(listed.has_value() && std::all_of(listed->paragraphs.begin(), listed->paragraphs.end(),
                                          [](const auto& paragraph) { return paragraph.list.none(); }));

  // Centered and right-aligned text keeps its side, with the anchor there.
  const std::vector<DynamicTextLine> two{{0, 2, 0.0, 100.0, 50.0, 1.0}, {2, 1, 4.0, 108.0, 90.0, 1.0}};
  const auto centered = patchy::psd::dynamic_block_as_point_text("a\nb", {style_run(0, 3, 10.0)},
                                                                 {paragraph_run(0, 2, 2), paragraph_run(2, 1, 2)}, two, 1.0);
  // Photoshop gives centered point text no indents: the anchor goes midway between the lines' middles.
  CHECK(centered.has_value() && near(centered->anchor[0], 53.0) && centered->paragraphs[1].justification == 2 &&
        near(centered->paragraphs[1].start_indent, 0.0));
  const auto right = patchy::psd::dynamic_block_as_point_text("a\nb", {style_run(0, 3, 10.0)},
                                                              {paragraph_run(0, 2, 1), paragraph_run(2, 1, 1)}, two, 1.0);
  CHECK(right.has_value() && near(right->anchor[0], 108.0) && near(right->paragraphs[0].end_indent, 8.0));

  // Lines that leave text out, overlap or go backwards are not a layout to draw from.
  const std::vector<PsdTextStyleRun> runs{style_run(0, 3, 10.0)};
  const std::vector<PsdTextParagraphRun> paragraphs{paragraph_run(0, 3)};
  CHECK(!patchy::psd::dynamic_block_as_point_text("a b", runs, paragraphs, {}, 1.0).has_value());
  CHECK(!patchy::psd::dynamic_block_as_point_text("a b", runs, paragraphs, {{0, 2, 0.0, 9.0, 9.0, 1.0}}, 1.0).has_value());
  CHECK(!patchy::psd::dynamic_block_as_point_text("a b", runs, paragraphs,
                                                  {{0, 2, 0.0, 9.0, 9.0, 1.0}, {1, 2, 0.0, 9.0, 19.0, 1.0}}, 1.0)
             .has_value());
  CHECK(!patchy::psd::dynamic_block_as_point_text("a b", runs, paragraphs,
                                                  {{0, 2, 0.0, 9.0, 19.0, 1.0}, {2, 2, 0.0, 9.0, 9.0, 1.0}}, 1.0)
             .has_value());
  CHECK(!patchy::psd::dynamic_block_as_point_text("a b", runs, paragraphs, {{0, 4, 0.0, 9.0, 9.0, 0.0}}, 1.0).has_value());
}

void psd_dynamic_text_block_opens_with_its_line_sizes() {
  const auto document = patchy::psd::DocumentIo::read(dynamic_text_fixture_psd(dynamic_text_fixture_lines()));
  const auto& layer = document.layers().back();
  CHECK(patchy::layer_is_photoshop_dynamic_text(layer));
  CHECK(!patchy::layer_dynamic_text_lines_unread(layer));
  CHECK(layer.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale\nthis week");
  CHECK(layer.metadata().at(patchy::kLayerMetadataTextFlow) == "point");
  CHECK(layer.metadata().at(patchy::kLayerMetadataTextSize) == "100");
  const auto runs = sized_runs(layer);
  CHECK(runs.size() == 3U);
  if (runs.size() == 3U) {
    CHECK(near(runs[0].second, 100.0) && near(runs[1].second, 120.0) && near(runs[2].second, 80.0));
  }
  CHECK(layer.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview" ||
        layer.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
}

void psd_dynamic_text_is_kept_when_untouched_or_moved() {
  const auto source = dynamic_text_fixture_psd(dynamic_text_fixture_lines());
  auto document = patchy::psd::DocumentIo::read(source);
  const auto original = type_record(document.layers().back());
  const auto engine = text_engine(document);
  CHECK(!original.empty() && engine.has_value());
  if (original.empty() || !engine) return;

  const auto untouched = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(type_record(untouched.layers().back()) == original);
  const auto untouched_engine = text_engine(untouched);
  CHECK(untouched_engine.has_value() && untouched_engine->serialize() == engine->serialize());

  // Move by 30, 20 and scale by a half, the way the canvas stores both.
  auto& layer = document.layers().back();
  const auto before = text_transform(layer);
  auto after = before;
  after[0] *= 0.5;
  after[3] *= 0.5;
  after[4] += 30.0;
  after[5] += 20.0;
  layer.metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(after);
  layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  const auto moved = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  const auto record = type_record(moved.layers().back());
  // Only the six transform numbers differ: after the version, 48 bytes.
  CHECK(record.size() == original.size() && record != original);
  CHECK(record.size() == original.size() && std::equal(record.begin() + 50, record.end(), original.begin() + 50));
  const auto moved_engine = text_engine(moved);
  CHECK(moved_engine.has_value() && moved_engine->serialize() == engine->serialize());
  // It reads back as the same lines at the new place.
  const auto& read_back = moved.layers().back();
  CHECK(patchy::layer_is_photoshop_dynamic_text(read_back) && !patchy::layer_dynamic_text_lines_unread(read_back));
  CHECK(read_back.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale\nthis week");
  const auto stored = text_transform(read_back);
  for (std::size_t i = 0; i < stored.size(); ++i) {
    CHECK(near(stored[i], after[i], 0.0001));
  }
}

void psd_dynamic_text_edit_saves_ordinary_text_with_its_line_sizes() {
  const auto source = dynamic_text_fixture_psd(dynamic_text_fixture_lines());
  auto document = patchy::psd::DocumentIo::read(source);
  // A copy of the layer stays as it came, so the two share the file's text object until one is edited.
  auto copy = document.layers().back();
  auto& edited = document.layers().back();
  edited.metadata()[patchy::kLayerMetadataText] = "SUMMER\nbig deal\nthis week";
  edited.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  CHECK(!patchy::psd::layer_keeps_dynamic_text(edited));
  CHECK(patchy::psd::layer_keeps_dynamic_text(copy));
  document.add_layer(std::move(copy));
  const auto saved = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  const auto engine = text_engine(saved);
  CHECK(engine.has_value() && engine->object_count() == 2U);
  CHECK(saved.layers().size() >= 2U);
  if (!engine || saved.layers().size() < 2U) return;
  const auto& plain = saved.layers()[saved.layers().size() - 2U];
  const auto& kept = saved.layers().back();
  CHECK(!patchy::layer_is_photoshop_dynamic_text(plain));
  CHECK(patchy::layer_is_photoshop_dynamic_text(kept));
  CHECK(plain.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig deal\nthis week");
  CHECK(kept.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale\nthis week");
  const auto runs = sized_runs(plain);
  CHECK(runs.size() == 3U);
  if (runs.size() == 3U) {
    CHECK(near(runs[0].second, 100.0) && near(runs[1].second, 120.0) && near(runs[2].second, 80.0));
  }
  CHECK(plain.metadata().at(patchy::kLayerMetadataPsdTextIndex) != kept.metadata().at(patchy::kLayerMetadataPsdTextIndex));
}

void psd_dynamic_text_without_a_readable_layout_keeps_its_records() {
  // The cached lines leave the last words out: the layer opens with its words at their nominal size.
  auto lines = dynamic_text_fixture_lines();
  lines.pop_back();
  auto document = patchy::psd::DocumentIo::read(dynamic_text_fixture_psd(lines));
  auto& layer = document.layers().back();
  CHECK(patchy::layer_is_photoshop_dynamic_text(layer));
  CHECK(patchy::layer_dynamic_text_lines_unread(layer));
  CHECK(layer.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale this week");
  const auto original = type_record(layer);
  auto transform = text_transform(layer);
  transform[4] += 12.0;
  transform[5] -= 8.0;
  layer.metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(transform);
  layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  const auto moved = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  const auto record = type_record(moved.layers().back());
  CHECK(record.size() == original.size() && std::equal(record.begin() + 50, record.end(), original.begin() + 50));
  CHECK(patchy::layer_is_photoshop_dynamic_text(moved.layers().back()));
}

// Photoshop 2025 writes the shape `TxNM` (none) on every text layer that is not Dynamic Text.
void psd_dynamic_text_no_shape_mark_is_ordinary_text() {
  const auto named = [](std::string_view value) {
    patchy::psd::DescriptorObject descriptor;
    descriptor.values["TxMg"].type = patchy::psd::DescriptorValue::Type::Enum;
    descriptor.values["TxMg"].enum_value = value;
    return patchy::psd::dynamic_text_descriptor_shape(descriptor);
  };
  for (const std::string_view shape : {"TxBT", "TxCR", "TxSU", "TxSD"}) {
    CHECK(named(shape) == shape);
  }
  CHECK(named("TxNM").empty() && named("TxZZ").empty() && named("").empty());

  const auto names = [](const Layer& layer, std::string_view shape) {
    const auto record = type_record(layer);
    return std::search(record.begin(), record.end(), shape.begin(), shape.end()) != record.end();
  };
  auto document = patchy::psd::DocumentIo::read(dynamic_text_fixture_psd({}, 1.0, "TxNM"));
  auto& point = document.layers().back();
  CHECK(names(point, "TxNM"));
  CHECK(!patchy::layer_is_photoshop_dynamic_text(point) && !patchy::psd::layer_keeps_dynamic_text(point));
  CHECK(point.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale this week");
  for (const auto& [letters, size] : sized_runs(point)) {
    CHECK(near(size, 40.0));
  }
  auto transform = text_transform(point);
  transform[4] += 12.0;
  point.metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(transform);
  point.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  const auto moved = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(!patchy::layer_is_photoshop_dynamic_text(moved.layers().back()));
  CHECK(moved.layers().back().metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale this week");
  CHECK(near(text_transform(moved.layers().back())[4], transform[4]));

  // A frame that is laid out as a Block is one, whatever the record names, and a curve has no such frame.
  for (const std::string_view shape : {"TxNM", "TxBT", ""}) {
    const auto block = patchy::psd::DocumentIo::read(dynamic_text_fixture_psd(dynamic_text_fixture_lines(), 1.0, shape));
    CHECK(patchy::layer_is_photoshop_dynamic_text(block.layers().back()));
    CHECK(!patchy::layer_dynamic_text_lines_unread(block.layers().back()));
  }
  const auto curve = patchy::psd::DocumentIo::read(dynamic_text_fixture_psd({}, 1.0, "TxCR"));
  CHECK(patchy::layer_is_photoshop_dynamic_text(curve.layers().back()));

  // Text on a path, as Photoshop 2025 saved it.
  for (const auto* file : {"flip-arc", "flip-center", "flip-cal", "flip-ellipse", "skew"}) {
    const auto path_document = patchy::psd::DocumentIo::read_file(
        patchy::test::committed_psd_fixture_path(std::string("photoshop-path-2025-") + file + ".psd"));
    int texts = 0;
    for (const auto& layer : path_document.layers()) {
      if (!patchy::layer_is_text(layer)) continue;
      ++texts;
      CHECK(names(layer, "TxNM"));
      CHECK(!patchy::layer_is_photoshop_dynamic_text(layer));
      // Skew is an effect of its own, which Patchy does not draw: that text stays as the file has it.
      CHECK(patchy::text_geometry_is_protected(layer) == (std::string_view(file) == "skew"));
    }
    CHECK(texts > 0);
  }
}

// The files Photoshop 2027 wrote (local-test-fixtures/psd/dynamic-text): the lines and sizes of each.
void psd_dynamic_text_reads_photoshop_files_if_available() {
  struct Expected {
    const char* file;
    std::vector<std::pair<std::string, double>> lines;
  };
  const std::vector<Expected> expected = {
      {"block-3-lines.psd",
       {{"SUMMER", 102.365}, {"big sale", 134.408}, {"this week", 108.202}, {"up to half off", 82.270}}},
      {"block-one-paragraph.psd",
       {{"SUMMER", 102.365}, {"big sale", 134.408}, {"this week", 108.202}, {"up to half off", 82.270}}},
      {"block-blank-line.psd", {{"SUMMER", 114.025}, {"", 91.640}, {"up to half off", 91.640}}},
  };
  for (const auto& entry : expected) {
    const auto path = patchy::test::local_psd_fixture_path(std::string("dynamic-text/") + entry.file);
    if (!std::filesystem::exists(path)) {
      patchy::test::skip("local-test-fixtures/psd/dynamic-text is not here");
    }
    const auto document = patchy::psd::DocumentIo::read_file(path);
    const auto& layer = document.layers().back();
    CHECK(patchy::layer_is_photoshop_dynamic_text(layer) && !patchy::layer_dynamic_text_lines_unread(layer));
    const auto runs = patchy::psd::text_style_runs_from_layer(layer);
    const auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(layer);
    const auto& text = layer.metadata().at(patchy::kLayerMetadataText);
    CHECK(paragraphs.size() == entry.lines.size());
    for (std::size_t i = 0; i < std::min(paragraphs.size(), entry.lines.size()); ++i) {
      auto line = text.substr(static_cast<std::size_t>(paragraphs[i].start), static_cast<std::size_t>(paragraphs[i].length));
      if (!line.empty() && line.back() == '\n') line.pop_back();
      CHECK(line == entry.lines[i].first);
      const auto run = std::find_if(runs.begin(), runs.end(), [&](const auto& candidate) {
        return paragraphs[i].start >= candidate.start && paragraphs[i].start < candidate.start + candidate.length;
      });
      CHECK(run != runs.end() && near(run->size, entry.lines[i].second, 0.01));
    }
  }
}

// Circle, arch and bow are text on a path with options Patchy does not read: the letters cannot be edited, and a
// move must not turn them into straight text at the nominal size.
void psd_dynamic_text_on_a_curve_survives_a_move_if_available() {
  for (const auto* file : {"circle.psd", "arch.psd", "bow.psd"}) {
    const auto path = patchy::test::local_psd_fixture_path(std::string("dynamic-text/") + file);
    if (!std::filesystem::exists(path)) {
      patchy::test::skip("local-test-fixtures/psd/dynamic-text is not here");
    }
    auto document = patchy::psd::DocumentIo::read_file(path);
    auto& layer = document.layers().back();
    CHECK(patchy::layer_is_photoshop_dynamic_text(layer) && patchy::text_geometry_is_protected(layer));
    const auto original = type_record(layer);
    auto after = text_transform(layer);
    after[4] += 30.0;
    after[5] += 20.0;
    layer.metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(after);
    const auto moved = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
    const auto& read_back = moved.layers().back();
    const auto record = type_record(read_back);
    CHECK(!original.empty() && record.size() == original.size() &&
          std::equal(record.begin() + 50, record.end(), original.begin() + 50));
    CHECK(patchy::layer_is_photoshop_dynamic_text(read_back) && patchy::text_geometry_is_protected(read_back));
    const auto stored = text_transform(read_back);
    CHECK(near(stored[4], after[4], 0.0001) && near(stored[5], after[5], 0.0001));
  }
}

}  // namespace

std::vector<patchy::test::TestCase> psd_dynamic_text_tests() {
  return {
      {"psd_dynamic_text_lines_become_sized_paragraphs", psd_dynamic_text_lines_become_sized_paragraphs},
      {"psd_dynamic_text_conversion_covers_breaks_gaps_and_sides",
       psd_dynamic_text_conversion_covers_breaks_gaps_and_sides},
      {"psd_dynamic_text_block_opens_with_its_line_sizes", psd_dynamic_text_block_opens_with_its_line_sizes},
      {"psd_dynamic_text_is_kept_when_untouched_or_moved", psd_dynamic_text_is_kept_when_untouched_or_moved},
      {"psd_dynamic_text_edit_saves_ordinary_text_with_its_line_sizes",
       psd_dynamic_text_edit_saves_ordinary_text_with_its_line_sizes},
      {"psd_dynamic_text_without_a_readable_layout_keeps_its_records",
       psd_dynamic_text_without_a_readable_layout_keeps_its_records},
      {"psd_dynamic_text_no_shape_mark_is_ordinary_text", psd_dynamic_text_no_shape_mark_is_ordinary_text},
      {"psd_dynamic_text_reads_photoshop_files_if_available", psd_dynamic_text_reads_photoshop_files_if_available},
      {"psd_dynamic_text_on_a_curve_survives_a_move_if_available",
       psd_dynamic_text_on_a_curve_survives_a_move_if_available},
  };
}
