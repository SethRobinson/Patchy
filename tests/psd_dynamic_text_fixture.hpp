#pragma once

// A PSD with one Photoshop Dynamic Text layer, built from Patchy's own writer: the Txt2 object and frame get
// the keys Photoshop 2027 writes for a Block and its cached line layout (docs/txt2-dynamic-text.md).

#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "psd/engine_data.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_dynamic_text.hpp"
#include "psd/psd_text_engine_block.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace patchy::test {

inline psd::EngineNode dynamic_text_glyph_group(double left, double right, double scale, bool words) {
  using namespace psd;
  auto measures = engine_dict_of({{"1", engine_number(scale)}, {"2", engine_number(scale)}});
  if (words) {
    measures.set("7", engine_number(28.6));
  }
  auto glyphs = engine_dict_of(
      {{"21", engine_dict_of({{"1", engine_list_of({engine_number(0.0), engine_number(right - left)})}})}});
  return engine_dict_of({{"99", engine_name("GG")},
                         {"0", engine_dict_of({{"0", engine_list_of({engine_number(left), engine_number(0.0)})}})},
                         {"6", engine_list_of({std::move(glyphs)})},
                         {"11", std::move(measures)}});
}

inline psd::EngineNode dynamic_text_cached_line(const psd::DynamicTextLine& line) {
  using namespace psd;
  auto segment = engine_dict_of({{"99", engine_name("S")},
                                 {"15", engine_dict_of({{"0", engine_integer(line.length)}})},
                                 {"16", engine_integer(line.start)}});
  // The space or paragraph end that closes the line has a group of its own, past the words.
  segment.set("6", engine_list_of({dynamic_text_glyph_group(line.left, line.right, line.scale, true),
                                   dynamic_text_glyph_group(line.right, line.right + 10.0, line.scale, false)}));
  return engine_dict_of({{"99", engine_name("L")},
                         {"6", engine_list_of({std::move(segment)})},
                         {"10", engine_number(line.baseline)}});
}

// Turns text object `index` of a parsed block into a Dynamic Block with the given cached lines.
inline void make_text_object_dynamic(psd::TextEngineBlock& block, std::size_t index,
                                     const std::vector<psd::DynamicTextLine>& lines, double word_gap) {
  using namespace psd;
  const auto frame_index = block.object_frame_index(index).value();
  auto* settings = block.root().at_path({"0", "8", "0", std::to_string(frame_index), "0", "2"});
  settings->set("15", engine_bool(true));
  settings->set("16", engine_integer(1));
  settings->set("18", engine_dict_of({{"0", engine_number(0.25)}, {"1", engine_number(word_gap)}}));
  auto list = engine_list();
  for (const auto& line : lines) {
    list.list.push_back(dynamic_text_cached_line(line));
  }
  auto* view = block.root().at_path({"1", "1", std::to_string(index), "1"});
  view->set("2", engine_list_of({engine_dict_of({{"99", engine_name("PC")}, {"6", std::move(list)}})}));
}

// "SUMMER", then "big sale this week" in two lines Photoshop broke at a space: 40 px Arial in the file's
// runs, sized 2.5, 3 and 2 times by the cached layout. The Block's corner is at 50, 60.
inline std::vector<psd::DynamicTextLine> dynamic_text_fixture_lines() {
  return {{0, 7, -4.0, 496.0, 73.0, 2.5}, {7, 9, -8.0, 499.0, 189.0, 3.0}, {16, 9, -2.0, 497.0, 290.0, 2.0}};
}

// A TySh record with the `TxMg` key Photoshop 2025 and later write in the text descriptor.
inline std::vector<std::uint8_t> type_record_naming_shape(const std::vector<std::uint8_t>& payload,
                                                          std::string_view shape) {
  constexpr std::size_t kDescriptorOffset = 2U + 6U * 8U + 2U + 4U;  // version, transform, text and descriptor versions
  psd::BigEndianReader reader(payload);
  (void)reader.read_bytes(kDescriptorOffset);
  auto descriptor = psd::read_descriptor(reader);
  psd::DescriptorValue value;
  value.type = psd::DescriptorValue::Type::Enum;
  value.enum_type = "TxMg";
  value.enum_value = shape;
  descriptor.values["TxMg"] = std::move(value);
  const auto rest = reader.read_bytes(reader.remaining());
  psd::BigEndianWriter writer;
  writer.write_bytes(std::span<const std::uint8_t>(payload).first(kDescriptorOffset));
  psd::write_descriptor(writer, descriptor);
  writer.write_bytes(rest);
  return writer.bytes();
}

// The layer with these words as a Dynamic Block with the given cached lines; with no lines, as ordinary
// point text. `shape` is the one the type record names, none when empty.
inline std::vector<std::uint8_t> dynamic_text_fixture_psd(const std::vector<psd::DynamicTextLine>& lines,
                                                          double word_gap = 1.0, std::string_view shape = {}) {
  Document document(640, 420, PixelFormat::rgba8());
  PixelBuffer pixels(500, 300, PixelFormat::rgba8());
  for (int y = 0; y < pixels.height(); ++y) {
    auto row = pixels.row(y);
    for (std::size_t x = 0; x + 3U < row.size(); x += 4U) {
      row[x] = 32;
      row[x + 1U] = 32;
      row[x + 2U] = 32;
      row[x + 3U] = 255;
    }
  }
  Layer text(document.allocate_layer_id(), "Dynamic", std::move(pixels));
  text.set_bounds(Rect{50, 60, 500, 300});
  text.metadata()[kLayerMetadataText] = "SUMMER\nbig sale this week";
  text.metadata()[kLayerMetadataTextFont] = "Arial";
  text.metadata()[kLayerMetadataTextSize] = "40";
  text.metadata()[kLayerMetadataTextColor] = "#202020";
  text.metadata()[kLayerMetadataTextRasterStatus] = "patchy_raster";
  text.metadata()[kLayerMetadataTextTransform] = "1 0 0 1 50 60";
  document.add_layer(std::move(text));
  // The type records come from the first save; the second keeps them and the dynamic object as a Photoshop
  // file's own.
  auto saved = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(document));
  auto& layer = saved.layers().back();
  auto& blocks = saved.metadata().unknown_psd_resources;
  const auto engine = std::find_if(blocks.begin(), blocks.end(), [](const auto& block) { return block.key == "Txt2"; });
  if (!lines.empty()) {
    auto block = psd::TextEngineBlock::parse(engine->payload).value();
    make_text_object_dynamic(block, 0, lines, word_gap);
    engine->payload = block.serialize();
  }
  if (!shape.empty()) {
    auto& records = layer.unknown_psd_blocks();
    const auto record = std::find_if(records.begin(), records.end(), [](const auto& item) { return item.key == "TySh"; });
    record->payload = type_record_naming_shape(record->payload, shape);
  }
  layer.metadata()[kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  // Marked Dynamic, so that its record goes out as it is.
  psd::mark_layer_dynamic_text(layer, psd::kDynamicTextBlockShape, false, {0.0, 0.0}, {1.0, 0.25});
  return psd::DocumentIo::write_layered_rgb8(saved);
}

}  // namespace patchy::test
