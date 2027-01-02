#include <string_view>
#include "core/adjustment_layer.hpp"
#include "color/color_management.hpp"
#include "core/blend_math.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/ilbm_document_io.hpp"
#include "formats/pcx_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <exception>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>
#include "core_test_support.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"

namespace {

using patchy::test::find_layer_named;
using patchy::test::layer_has_psd_block;
using patchy::test::psd_first_layer_extra_data;
using patchy::test::psd_raw_layer_record_names;
using patchy::test::read_pascal_padded;
using patchy::test::read_u32_be_at;
using patchy::test::rgb_diff_metrics;
using patchy::test::solid_rgb;
using patchy::test::solid_rgba;
using patchy::test::test_blend_if_identity_payload;
using patchy::test::write_ascii4;
using patchy::test::write_pascal_padded;
using patchy::test::write_test_layer_block;

std::vector<std::uint8_t> test_blend_if_payload(std::uint8_t seed) {
  auto payload = test_blend_if_identity_payload();
  for (std::size_t channel = 0; channel < 4U; ++channel) {
    const auto black = static_cast<std::uint8_t>(seed + static_cast<std::uint8_t>(channel * 4U));
    const auto offset = channel * 8U;
    const std::array<std::uint8_t, 8> ranges{
        black,
        static_cast<std::uint8_t>(black + 1U),
        static_cast<std::uint8_t>(180U + channel),
        static_cast<std::uint8_t>(220U + channel),
        static_cast<std::uint8_t>(black + 2U),
        static_cast<std::uint8_t>(black + 3U),
        static_cast<std::uint8_t>(190U + channel),
        static_cast<std::uint8_t>(230U + channel),
    };
    std::copy(ranges.begin(), ranges.end(), payload.begin() + static_cast<std::ptrdiff_t>(offset));
  }
  return payload;
}

struct PsdRawLayerRecord {
  std::string name;
  std::uint32_t section_divider_type{0};
  std::vector<std::uint8_t> blending_ranges;

  bool operator==(const PsdRawLayerRecord&) const = default;
};

std::vector<PsdRawLayerRecord> psd_raw_layer_records(std::span<const std::uint8_t> bytes) {
  patchy::psd::BigEndianReader reader(bytes);
  const auto header = patchy::psd::read_header(reader);

  const auto color_mode_length = reader.read_u32();
  reader.skip(color_mode_length);
  const auto image_resource_length = reader.read_u32();
  reader.skip(image_resource_length);

  const auto layer_mask_length =
      header.large_document ? reader.read_u64()
                            : static_cast<std::uint64_t>(reader.read_u32());
  if (layer_mask_length == 0U) {
    return {};
  }
  CHECK(layer_mask_length <= reader.remaining());
  const auto layer_info_length =
      header.large_document ? reader.read_u64()
                            : static_cast<std::uint64_t>(reader.read_u32());
  if (layer_info_length == 0U) {
    return {};
  }
  CHECK(layer_info_length <= reader.remaining());

  const auto layer_count_raw = static_cast<std::int16_t>(reader.read_u16());
  const auto layer_count = layer_count_raw < 0
                               ? -static_cast<int>(layer_count_raw)
                               : static_cast<int>(layer_count_raw);
  std::vector<PsdRawLayerRecord> records;
  records.reserve(static_cast<std::size_t>(layer_count));
  for (int index = 0; index < layer_count; ++index) {
    reader.skip(16);  // bounds
    const auto channel_count = reader.read_u16();
    for (std::uint16_t channel = 0; channel < channel_count; ++channel) {
      reader.skip(2);  // channel id
      reader.skip(header.large_document ? 8U : 4U);  // channel byte length
    }
    reader.skip(12);  // blend signature/key, opacity, clipping, flags, filler

    const auto extra_length = reader.read_u32();
    auto extra_bytes = reader.read_bytes(extra_length);
    patchy::psd::BigEndianReader extra(extra_bytes);
    const auto mask_length = extra.read_u32();
    CHECK(mask_length <= extra.remaining());
    extra.skip(mask_length);
    const auto blending_ranges_length = extra.read_u32();
    CHECK(blending_ranges_length <= extra.remaining());

    PsdRawLayerRecord record;
    record.blending_ranges = extra.read_bytes(blending_ranges_length);
    record.name = read_pascal_padded(extra, 4);
    while (extra.remaining() >= 12U) {
      const auto signature = extra.read_bytes(4);
      if (signature != std::vector<std::uint8_t>{'8', 'B', 'I', 'M'} &&
          signature != std::vector<std::uint8_t>{'8', 'B', '6', '4'}) {
        break;
      }
      const auto key = extra.read_bytes(4);
      const auto payload_length = extra.read_u32();
      CHECK(payload_length <= extra.remaining());
      const auto payload = extra.read_bytes(payload_length);
      if (key == std::vector<std::uint8_t>{'l', 's', 'c', 't'} &&
          payload.size() >= 4U) {
        patchy::psd::BigEndianReader section(payload);
        record.section_divider_type = section.read_u32();
      }
      if ((payload_length % 2U) != 0U) {
        CHECK(extra.remaining() >= 1U);
        extra.skip(1);
      }
    }
    records.push_back(std::move(record));
  }
  return records;
}

std::vector<std::uint8_t> section_divider_payload(std::uint32_t type, const char (&blend_mode)[5]) {
  patchy::psd::BigEndianWriter payload;
  payload.write_u32(type);
  write_ascii4(payload, "8BIM");
  write_ascii4(payload, blend_mode);
  return payload.bytes();
}

std::vector<std::uint8_t> section_divider_payload(std::uint32_t type) {
  patchy::psd::BigEndianWriter payload;
  payload.write_u32(type);
  return payload.bytes();
}

void psd_reader_tolerates_legacy_patchy_top_to_bottom_background_files() {
  patchy::Document legacy_file_order(3, 2, patchy::PixelFormat::rgb8());
  legacy_file_order.add_pixel_layer("Top", solid_rgba(3, 2, 220, 20, 60, 192));
  legacy_file_order.add_pixel_layer("Background", solid_rgb(3, 2, 255, 255, 255));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(legacy_file_order);
  const auto names = psd_raw_layer_record_names(bytes);
  CHECK(names.size() == 2);
  CHECK(names[0] == "Top");
  CHECK(names[1] == "Background");

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 2);
  CHECK(read.layers()[0].name() == "Background");
  CHECK(read.layers()[1].name() == "Top");
}

void psd_reader_preserves_layer_group_hierarchy() {
  auto write_empty_section_record = [](patchy::psd::BigEndianWriter& layer_info, const std::string& name,
                                       std::uint32_t section_type, const char (&blend_mode)[5]) {
    patchy::psd::BigEndianWriter extra;
    extra.write_u32(0);
    extra.write_u32(0);
    write_pascal_padded(extra, name, 4);
    const auto payload =
        section_type == 3U ? section_divider_payload(section_type) : section_divider_payload(section_type, blend_mode);
    write_test_layer_block(extra, "lsct", payload);

    layer_info.write_u32(0);
    layer_info.write_u32(0);
    layer_info.write_u32(0);
    layer_info.write_u32(0);
    layer_info.write_u16(0);
    write_ascii4(layer_info, "8BIM");
    write_ascii4(layer_info, blend_mode);
    layer_info.write_u8(255);
    layer_info.write_u8(0);
    layer_info.write_u8(0);
    layer_info.write_u8(0);
    layer_info.write_u32(static_cast<std::uint32_t>(extra.bytes().size()));
    layer_info.write_bytes(extra.bytes());
  };

  auto write_pixel_record = [](patchy::psd::BigEndianWriter& layer_info, const std::string& name) {
    patchy::psd::BigEndianWriter extra;
    extra.write_u32(0);
    extra.write_u32(0);
    write_pascal_padded(extra, name, 4);

    layer_info.write_u32(0);
    layer_info.write_u32(0);
    layer_info.write_u32(1);
    layer_info.write_u32(1);
    layer_info.write_u16(3);
    for (std::uint16_t channel = 0; channel < 3; ++channel) {
      layer_info.write_u16(channel);
      layer_info.write_u32(3);
    }
    write_ascii4(layer_info, "8BIM");
    write_ascii4(layer_info, "norm");
    layer_info.write_u8(255);
    layer_info.write_u8(0);
    layer_info.write_u8(0);
    layer_info.write_u8(0);
    layer_info.write_u32(static_cast<std::uint32_t>(extra.bytes().size()));
    layer_info.write_bytes(extra.bytes());
  };

  auto write_pixel_channels = [](patchy::psd::BigEndianWriter& layer_info, std::uint8_t red, std::uint8_t green,
                                 std::uint8_t blue) {
    layer_info.write_u16(0);
    layer_info.write_u8(red);
    layer_info.write_u16(0);
    layer_info.write_u8(green);
    layer_info.write_u16(0);
    layer_info.write_u8(blue);
  };

  patchy::psd::BigEndianWriter layer_info;
  layer_info.write_u16(4);
  write_empty_section_record(layer_info, "</Layer group>", 3, "norm");
  write_pixel_record(layer_info, "Bottom Child");
  write_pixel_record(layer_info, "Top Child");
  write_empty_section_record(layer_info, "Folder", 2, "pass");
  write_pixel_channels(layer_info, 180, 20, 20);
  write_pixel_channels(layer_info, 20, 40, 220);
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  patchy::psd::BigEndianWriter layer_mask;
  layer_mask.write_u32(static_cast<std::uint32_t>(layer_info.bytes().size()));
  layer_mask.write_bytes(layer_info.bytes());
  layer_mask.write_u32(0);

  patchy::psd::BigEndianWriter writer;
  patchy::psd::write_header(writer, patchy::psd::Header{false, 3, 1, 1, 8, 3});
  writer.write_u32(0);
  writer.write_u32(0);
  writer.write_u32(static_cast<std::uint32_t>(layer_mask.bytes().size()));
  writer.write_bytes(layer_mask.bytes());
  writer.write_u16(0);
  writer.write_u8(20);
  writer.write_u8(40);
  writer.write_u8(220);

  const auto read = patchy::psd::DocumentIo::read(writer.bytes());
  CHECK(read.layers().size() == 1);
  const auto& folder = read.layers().front();
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(folder.name() == "Folder");
  CHECK(folder.blend_mode() == patchy::BlendMode::PassThrough);
  CHECK(folder.metadata().at(patchy::kLayerMetadataGroupExpanded) == "false");
  CHECK(folder.children().size() == 2);
  CHECK(folder.children()[0].name() == "Bottom Child");
  CHECK(folder.children()[1].name() == "Top Child");
  CHECK(read.find_layer(folder.children()[0].id()) == &folder.children()[0]);

  const auto flattened = patchy::Compositor{}.flatten_rgb8(read);
  const auto* px = flattened.pixel(0, 0);
  CHECK(px[0] == 20);
  CHECK(px[1] == 40);
  CHECK(px[2] == 220);
}

// One layer record as the file holds it (GitHub issue 871).
struct PsdRawRecord {
  std::string name;
  std::array<std::uint32_t, 4> rect{};
  std::vector<std::int16_t> channel_ids;
  std::vector<std::uint64_t> channel_lengths;
  std::vector<std::uint16_t> compressions;
  std::string blend_key;
  std::uint8_t opacity{0};
  std::uint8_t clipping{0};
  std::uint8_t flags{0};
  bool has_mask{false};
  std::vector<std::uint8_t> mask_data;
  // Every block in file order.
  std::vector<std::pair<std::string, std::vector<std::uint8_t>>> blocks;
  // Every lsct and lspf block, so a duplicate shows.
  std::vector<std::uint32_t> section_types;
  std::string section_blend_key;
  std::vector<std::uint32_t> protections;
};

std::vector<PsdRawRecord> psd_raw_records(std::span<const std::uint8_t> bytes) {
  patchy::psd::BigEndianReader file(bytes);
  const auto header = patchy::psd::read_header(file);
  const bool large = header.large_document;
  const auto key_of = [](patchy::psd::BigEndianReader& reader) {
    const auto key = reader.read_bytes(4);
    return std::string(key.begin(), key.end());
  };
  const auto read_length = [large](patchy::psd::BigEndianReader& reader) {
    return large ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32());
  };
  file.skip(file.read_u32());
  file.skip(file.read_u32());
  const auto section = file.read_bytes(static_cast<std::size_t>(read_length(file)));
  patchy::psd::BigEndianReader layer_mask(section);
  auto layer_info = layer_mask.read_bytes(static_cast<std::size_t>(read_length(layer_mask)));
  if (layer_info.empty()) {
    // 16 and 32-bit files hold their records in the Lr16 or Lr32 block.
    layer_mask.skip(layer_mask.read_u32());
    while (layer_info.empty() && layer_mask.remaining() >= 12U) {
      const auto signature = key_of(layer_mask);
      CHECK(signature == "8BIM" || signature == "8B64");
      const auto key = key_of(layer_mask);
      const bool records = key == "Lr16" || key == "Lr32";
      const bool wide = large && (records || key == "LMsk" || key == "Layr" || key == "Mt16" || key == "Mt32" ||
                                  key == "Mtrn" || key == "Alph" || key == "FMsk" || key == "lnk2" ||
                                  key == "FEid" || key == "FXid" || key == "PxSD");
      const auto length = static_cast<std::size_t>(wide ? layer_mask.read_u64()
                                                        : static_cast<std::uint64_t>(layer_mask.read_u32()));
      auto payload = layer_mask.read_bytes(length);
      layer_mask.skip(std::min<std::size_t>((4U - length % 4U) % 4U, layer_mask.remaining()));
      if (records) {
        layer_info = std::move(payload);
      }
    }
  }
  CHECK(!layer_info.empty());

  patchy::psd::BigEndianReader reader(layer_info);
  const auto count = std::abs(static_cast<int>(static_cast<std::int16_t>(reader.read_u16())));
  std::vector<PsdRawRecord> records;
  for (int index = 0; index < count; ++index) {
    PsdRawRecord record;
    for (auto& edge : record.rect) {
      edge = reader.read_u32();
    }
    const auto channels = reader.read_u16();
    for (std::uint16_t channel = 0; channel < channels; ++channel) {
      record.channel_ids.push_back(static_cast<std::int16_t>(reader.read_u16()));
      record.channel_lengths.push_back(read_length(reader));
    }
    reader.skip(4);
    record.blend_key = key_of(reader);
    record.opacity = reader.read_u8();
    record.clipping = reader.read_u8();
    record.flags = reader.read_u8();
    reader.skip(1);
    const auto extra_bytes = reader.read_bytes(reader.read_u32());
    patchy::psd::BigEndianReader extra(extra_bytes);
    const auto mask_length = extra.read_u32();
    record.has_mask = mask_length != 0U;
    record.mask_data = extra.read_bytes(mask_length);
    extra.skip(extra.read_u32());
    record.name = read_pascal_padded(extra, 4);
    while (extra.remaining() >= 12U) {
      extra.skip(4);
      const auto key = key_of(extra);
      const auto payload = extra.read_bytes(extra.read_u32());
      record.blocks.emplace_back(key, payload);
      patchy::psd::BigEndianReader block(payload);
      if (key == "lsct") {
        record.section_types.push_back(block.read_u32());
        if (block.remaining() >= 8U) {
          block.skip(4);
          record.section_blend_key = key_of(block);
        }
      } else if (key == "lspf") {
        record.protections.push_back(block.read_u32());
      }
    }
    records.push_back(std::move(record));
  }
  // The channel data follows the records in the same order: reading every declared length
  // has to end exactly at the section's end (or its one pad byte).
  for (auto& record : records) {
    for (const auto length : record.channel_lengths) {
      CHECK(length >= 2U);
      record.compressions.push_back(reader.read_u16());
      reader.skip(static_cast<std::size_t>(length) - 2U);
    }
  }
  CHECK(reader.remaining() <= 3U);
  return records;
}

// The folder and closing records only.
std::vector<PsdRawRecord> psd_section_records(std::span<const std::uint8_t> bytes) {
  auto records = psd_raw_records(bytes);
  std::erase_if(records, [](const PsdRawRecord& record) { return record.section_types.empty(); });
  return records;
}

// What every folder and closing record holds whatever the folder is: an empty rect, transparency
// first and then each color channel as a bare compression marker, a mask last, the "pixel data
// irrelevant" flag, one lsct and one lspf.
void check_section_record_shape(const PsdRawRecord& record, std::int16_t color_channels) {
  CHECK((record.rect == std::array<std::uint32_t, 4>{}));
  std::vector<std::int16_t> ids{-1};
  for (std::int16_t channel = 0; channel < color_channels; ++channel) {
    ids.push_back(channel);
  }
  if (record.has_mask) {
    ids.push_back(-2);
  }
  CHECK(record.channel_ids == ids);
  for (std::size_t index = 0; index < record.channel_ids.size(); ++index) {
    if (record.channel_ids[index] == -2) {
      CHECK(record.channel_lengths[index] > 2U);
    } else {
      CHECK(record.channel_lengths[index] == 2U);
      CHECK(record.compressions[index] == 0U);
    }
  }
  CHECK((record.flags & 0x18U) == 0x18U);
  CHECK(record.clipping == 0U);
  CHECK(record.section_types.size() == 1U);
  CHECK(record.protections.size() == 1U);
  if (record.section_types.front() == 3U) {
    CHECK(record.name == "</Layer group>");
    CHECK(record.blend_key == "norm");
    CHECK(record.opacity == 255U);
    CHECK(record.flags == 0x18U);
    CHECK(!record.has_mask);
    CHECK(record.protections.front() == 0U);
  } else {
    // Pass Through stands in lsct only; every other mode in both places.
    CHECK(record.blend_key == (record.section_blend_key == "pass" ? "norm" : record.section_blend_key));
  }
}

// GitHub issue 871: Patchy's folder records are the ones Photoshop writes. The fixtures are one
// scene (plain, Lock All, hidden, Multiply at 50%, Normal, masked, nested and closed folders)
// saved by Photoshop 2027 in each color mode and depth; CS2 files hold the same records.
void psd_group_records_match_photoshop_fixtures() {
  struct Case {
    const char* file;
    std::int16_t color_channels;
  };
  for (const auto& test : {Case{"group-records/rgb.psd", 3}, Case{"group-records/rgb.psb", 3},
                           Case{"group-records/cmyk.psd", 4}, Case{"group-records/gray.psd", 1},
                           Case{"group-records/lab.psd", 3}, Case{"group-records/rgb16.psd", 3},
                           Case{"group-records/rgb32.psd", 3}}) {
    const auto path = patchy::test::committed_psd_fixture_path(test.file);
    std::ifstream stream(path, std::ios::binary);
    const std::vector<std::uint8_t> original((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    CHECK(original.size() > 26U);
    const auto expected = psd_section_records(original);
    CHECK(expected.size() == 20U);

    patchy::psd::ReadOptions read;
    read.keep_bit_depth = true;
    const auto document = patchy::psd::DocumentIo::read(original, read);
    patchy::psd::WriteOptions write;
    write.large_document = original[5] == 2U;
    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document, write);
    // The same color mode and depth, so the channel lists compare like with like.
    CHECK(std::equal(resaved.begin() + 22, resaved.begin() + 26, original.begin() + 22));
    const auto written = psd_section_records(resaved);
    CHECK(written.size() == expected.size());
    for (std::size_t index = 0; index < std::min(written.size(), expected.size()); ++index) {
      const auto& ours = written[index];
      const auto& theirs = expected[index];
      check_section_record_shape(theirs, test.color_channels);
      check_section_record_shape(ours, test.color_channels);
      CHECK(ours.name == theirs.name);
      CHECK(ours.blend_key == theirs.blend_key);
      CHECK(ours.section_blend_key == theirs.section_blend_key);
      CHECK(ours.section_types == theirs.section_types);
      CHECK(ours.protections == theirs.protections);
      CHECK(ours.opacity == theirs.opacity);
      CHECK(ours.flags == theirs.flags);
      CHECK(ours.has_mask == theirs.has_mask);
    }
  }
}

// Folders made in Patchy, one per state a folder record carries.
patchy::Document section_record_document(bool cmyk_safe) {
  patchy::Document document(24, 16, patchy::PixelFormat::rgb8());
  // With the locks a Background gets on open (adopt_photoshop_background).
  patchy::set_layer_lock_flags(document.add_pixel_layer("Background", solid_rgb(24, 16, 240, 240, 240)),
                               patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels);
  const auto add_child = [&document](patchy::Layer& group, std::int32_t x) {
    patchy::Layer child(document.allocate_layer_id(), group.name() + " px", solid_rgba(4, 6, 200, 40, 40, 255));
    child.set_bounds(patchy::Rect{x, 3, 4, 6});
    group.add_child(std::move(child));
  };
  const auto make = [&](const char* name, std::int32_t x, patchy::BlendMode mode) {
    patchy::Layer group(document.allocate_layer_id(), name, patchy::LayerKind::Group);
    group.set_blend_mode(cmyk_safe ? patchy::BlendMode::PassThrough : mode);
    add_child(group, x);
    return group;
  };
  document.add_layer(make("Plain", 0, patchy::BlendMode::PassThrough));
  auto locked = make("Locked", 2, patchy::BlendMode::PassThrough);
  patchy::set_layer_locks_all(locked, true);
  document.add_layer(std::move(locked));
  auto position = make("Position", 4, patchy::BlendMode::PassThrough);
  patchy::set_layer_lock_flags(position, patchy::kLayerLockPosition);
  document.add_layer(std::move(position));
  auto hidden = make("Hidden", 6, patchy::BlendMode::PassThrough);
  hidden.set_visible(false);
  patchy::set_layer_group_expanded(hidden, false);
  document.add_layer(std::move(hidden));
  auto multiply = make("Multiply", 8, patchy::BlendMode::Multiply);
  multiply.set_opacity(0.5F);
  multiply.set_color_label(patchy::kLayerColorGreen);
  document.add_layer(std::move(multiply));
  document.add_layer(make("Normal", 10, patchy::BlendMode::Normal));
  auto masked = make("Masked", 12, patchy::BlendMode::PassThrough);
  patchy::PixelBuffer mask(5, 7, patchy::PixelFormat::gray8());
  mask.clear(255);
  mask.pixel(1, 1)[0] = 90;
  masked.set_mask(patchy::LayerMask{patchy::Rect{12, 3, 5, 7}, std::move(mask), 0, false});
  document.add_layer(std::move(masked));
  auto outer = make("Outer", 14, patchy::BlendMode::PassThrough);
  outer.add_child(make("Inner", 16, patchy::BlendMode::Screen));
  // A folder the model gave bounds (the writer's own stroke groups have them).
  outer.set_bounds(patchy::Rect{3, 4, 9, 8});
  document.add_layer(std::move(outer));
  if (!cmyk_safe) {
    auto board = make("Board", 18, patchy::BlendMode::Normal);
    patchy::LayerArtboard artboard;
    artboard.rect = patchy::Rect{16, 0, 8, 16};
    board.set_artboard(std::move(artboard));
    document.add_layer(std::move(board));
  }
  return document;
}

void check_same_groups(const std::vector<patchy::Layer>& before, const std::vector<patchy::Layer>& after) {
  CHECK(before.size() == after.size());
  for (std::size_t index = 0; index < std::min(before.size(), after.size()); ++index) {
    const auto& a = before[index];
    const auto& b = after[index];
    CHECK(a.name() == b.name());
    CHECK(a.kind() == b.kind());
    CHECK(a.blend_mode() == b.blend_mode());
    CHECK(std::abs(a.opacity() - b.opacity()) <= 1.0F / 255.0F);
    CHECK(a.visible() == b.visible());
    CHECK(a.color_label() == b.color_label());
    CHECK(patchy::layer_lock_flags(a) == patchy::layer_lock_flags(b));
    CHECK(a.artboard().has_value() == b.artboard().has_value());
    CHECK(a.mask().has_value() == b.mask().has_value());
    if (a.mask().has_value() && b.mask().has_value()) {
      CHECK(a.mask()->bounds == b.mask()->bounds);
      CHECK(a.mask()->default_color == b.mask()->default_color);
    }
    if (a.kind() == patchy::LayerKind::Group) {
      CHECK(patchy::layer_group_expanded(a) == patchy::layer_group_expanded(b));
      CHECK(b.bounds().empty());
    }
    check_same_groups(a.children(), b.children());
  }
}

void psd_group_records_written_like_photoshop() {
  std::ifstream icc(patchy::test::source_root_path() / "third_party/icc/basiccolor/ISOcoated_v2_bas.ICC",
                    std::ios::binary);
  const std::vector<std::uint8_t> profile((std::istreambuf_iterator<char>(icc)), std::istreambuf_iterator<char>());
  const auto space = patchy::CmykWorkingSpace::from_icc_profile(
      profile, patchy::RenderingIntent::RelativeColorimetric, true);
  CHECK(space != nullptr);
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    for (const bool large : {false, true}) {
      for (const bool cmyk : {false, true}) {
        if (cmyk && depth == patchy::BitDepth::Float32) {
          continue;  // 32-bit documents save in RGB
        }
        auto document = section_record_document(cmyk);
        if (depth != patchy::BitDepth::UInt8) {
          patchy::convert_document_depth(document, depth);
        }
        patchy::psd::WriteOptions write;
        write.large_document = large;
        if (cmyk) {
          write.cmyk_proof = space;
        }
        const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, write);
        CHECK(bytes[25] == (cmyk ? 4U : 3U));
        std::map<std::string, PsdRawRecord> folders;
        std::size_t closing = 0;
        for (const auto& record : psd_section_records(bytes)) {
          check_section_record_shape(record, cmyk ? 4 : 3);
          if (record.section_types.front() == 3U) {
            ++closing;
          } else {
            folders[record.name] = record;
          }
        }
        CHECK(closing == folders.size());
        CHECK(folders.size() == (cmyk ? 9U : 10U));
        const bool deep32 = depth == patchy::BitDepth::Float32;
        CHECK(folders["Plain"].section_blend_key == "pass");
        CHECK(folders["Plain"].flags == 0x18U);
        CHECK(folders["Plain"].protections.front() == 0U);
        // Lock All is Photoshop's own bit, with the record's transparency-protected flag.
        CHECK(folders["Locked"].protections.front() == 0x80000000U);
        CHECK(folders["Locked"].flags == 0x19U);
        CHECK(folders["Position"].protections.front() == 4U);
        CHECK(folders["Position"].flags == 0x18U);
        CHECK(folders["Hidden"].flags == 0x1AU);
        CHECK(folders["Hidden"].section_types.front() == 2U);
        CHECK(folders["Masked"].has_mask);
        CHECK(folders["Multiply"].opacity == 128U);
        CHECK(folders["Outer"].section_blend_key == "pass");
        if (!cmyk) {
          CHECK(folders["Multiply"].blend_key == "mul ");
          CHECK(folders["Normal"].blend_key == "norm");
          CHECK(folders["Normal"].section_blend_key == "norm");
          // Photoshop has no Screen at 32 bits (writable_layer_blend_mode).
          CHECK(folders["Inner"].blend_key == (deep32 ? "norm" : "scrn"));
          CHECK(folders["Board"].section_blend_key == "norm");
        }

        // And back: nothing a folder carries changes, twice over.
        patchy::psd::ReadOptions read;
        read.keep_bit_depth = true;
        auto expected = document;
        if (deep32) {
          expected.layers()[8].children()[1].set_blend_mode(patchy::BlendMode::Normal);
        }
        const auto reopened = patchy::psd::DocumentIo::read(bytes, read);
        check_same_groups(std::as_const(expected).layers(), reopened.layers());
        const auto again =
            patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(reopened, write), read);
        check_same_groups(std::as_const(expected).layers(), again.layers());
      }
    }
  }

  // Unlocking a folder that a file had locked leaves an unlocked record, and locking it a locked one.
  auto document = section_record_document(false);
  auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  patchy::set_layer_locks_all(reopened.layers()[2], false);
  patchy::set_layer_locks_all(reopened.layers()[1], true);
  for (const auto& record : psd_section_records(patchy::psd::DocumentIo::write_layered_rgb8(reopened))) {
    CHECK(record.protections.size() == 1U);
    if (record.name == "Locked") {
      CHECK(record.protections.front() == 0U);
      CHECK(record.flags == 0x18U);
    } else if (record.name == "Plain") {
      CHECK(record.protections.front() == 0x80000000U);
      CHECK(record.flags == 0x19U);
    }
  }
}

// Files Patchy saved before issue 871 have folder records with no color or transparency channels,
// no lspf unless locked and Pass Through in the record itself. They read as they did.
void psd_group_records_from_older_patchy_files_still_read() {
  const auto path = patchy::test::committed_psd_fixture_path("group-records/patchy-before-871.psd");
  std::ifstream stream(path, std::ios::binary);
  const std::vector<std::uint8_t> original((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  const auto old_records = psd_section_records(original);
  CHECK(old_records.size() == 16U);
  CHECK(old_records.front().channel_ids.empty());
  CHECK(old_records.front().protections.empty());

  const auto document = patchy::psd::DocumentIo::read(original);
  CHECK(document.layers().size() == 8U);
  const auto find = [&document](const char* name) {
    const auto* layer = find_layer_named(document.layers(), name);
    CHECK(layer != nullptr);
    CHECK(layer->kind() == patchy::LayerKind::Group);
    return layer;
  };
  CHECK(find("Plain")->blend_mode() == patchy::BlendMode::PassThrough);
  CHECK(patchy::layer_lock_flags(*find("Plain")) == patchy::kLayerLockNone);
  CHECK(patchy::layer_locks_all(*find("Locked")));
  CHECK(!find("Hidden")->visible());
  CHECK(find("Multiply")->blend_mode() == patchy::BlendMode::Multiply);
  CHECK(std::lround(find("Multiply")->opacity() * 100.0F) == 50);
  CHECK(find("Multiply")->color_label() == patchy::kLayerColorGreen);
  CHECK(find("Normal")->blend_mode() == patchy::BlendMode::Normal);
  CHECK(find("Masked")->mask().has_value());
  CHECK(find("Outer")->children().size() == 2U);
  CHECK(find("Outer")->children()[1].blend_mode() == patchy::BlendMode::Screen);

  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  for (const auto& record : psd_section_records(resaved)) {
    check_section_record_shape(record, 3);
  }
  check_same_groups(document.layers(), patchy::psd::DocumentIo::read(resaved).layers());
  const auto before = patchy::Compositor{}.flatten_rgb8(document);
  const auto after = patchy::Compositor{}.flatten_rgb8(patchy::psd::DocumentIo::read(resaved));
  CHECK(std::ranges::equal(before.data(), after.data()));
}

// The adjustment records of a file, by layer name.
bool is_adjustment_block(std::string_view key) {
  static const std::set<std::string_view> keys{"levl", "curv", "hue2", "blnc", "nvrt", "post", "thrs", "brit", "expA",
                                               "mixr", "phfl", "grdm", "blwh", "clrL", "selc", "vibA", "clrd", "grnA"};
  return keys.contains(key);
}

std::map<std::string, PsdRawRecord> psd_adjustment_records(std::span<const std::uint8_t> bytes) {
  std::map<std::string, PsdRawRecord> records;
  for (auto& record : psd_raw_records(bytes)) {
    if (std::ranges::any_of(record.blocks, [](const auto& block) { return is_adjustment_block(block.first); })) {
      CHECK(!records.contains(record.name));
      records.emplace(record.name, record);
    }
  }
  return records;
}

struct PsdRawMask {
  std::array<std::uint32_t, 4> rect{};
  std::uint8_t default_color{0};
  std::uint8_t flags{0};
};

PsdRawMask psd_raw_mask(const PsdRawRecord& record) {
  CHECK(record.mask_data.size() >= 20U);
  patchy::psd::BigEndianReader reader(record.mask_data);
  PsdRawMask mask;
  for (auto& edge : mask.rect) {
    edge = reader.read_u32();
  }
  mask.default_color = reader.read_u8();
  mask.flags = reader.read_u8();
  return mask;
}

// What every adjustment record holds whatever its kind and state: a folder record's zero rect,
// empty channels, flags and lspf, and always a mask channel.
void check_adjustment_record_shape(const PsdRawRecord& record, std::int16_t color_channels) {
  CHECK((record.rect == std::array<std::uint32_t, 4>{}));
  std::vector<std::int16_t> ids{-1};
  for (std::int16_t channel = 0; channel < color_channels; ++channel) {
    ids.push_back(channel);
  }
  ids.push_back(-2);
  auto written = record.channel_ids;
  if (!written.empty() && written.back() == -3) {
    written.pop_back();  // Photoshop's painted mask beside the one it renders with a vector mask
  }
  if (written != ids) {
    std::cout << "  " << record.name << " channels:";
    for (const auto id : record.channel_ids) {
      std::cout << ' ' << id;
    }
    std::cout << " of " << color_channels << " colors\n";
  }
  CHECK(written == ids);
  for (std::size_t index = 0; index < record.channel_ids.size(); ++index) {
    if (record.channel_ids[index] >= -1) {
      CHECK(record.channel_lengths[index] == 2U);
      CHECK(record.compressions[index] == 0U);
    }
  }
  CHECK(record.has_mask);
  CHECK((record.flags & 0x18U) == 0x18U);
  CHECK(record.section_types.empty());
  CHECK(record.protections.size() == 1U);
  // Transparency, pixels and Lock All go with the record's transparency-protected bit.
  CHECK(((record.flags & 0x01U) != 0U) == ((record.protections.front() & 0x80000003U) != 0U));
  std::set<std::string> keys;
  for (const auto& [key, payload] : record.blocks) {
    CHECK(keys.insert(key).second);
  }
}

// The merged image a file ends with.
std::vector<std::uint8_t> psd_merged_image_bytes(std::span<const std::uint8_t> bytes) {
  patchy::psd::BigEndianReader file(bytes);
  const bool large = patchy::psd::read_header(file).large_document;
  file.skip(file.read_u32());
  file.skip(file.read_u32());
  file.skip(static_cast<std::size_t>(large ? file.read_u64() : static_cast<std::uint64_t>(file.read_u32())));
  return file.read_bytes(file.remaining());
}

std::map<std::string, std::string> adjustment_metadata(const patchy::Layer& layer) {
  std::map<std::string, std::string> values;
  for (const auto& [key, value] : layer.metadata()) {
    if (key.starts_with("patchy.adjustment.")) {
      values.emplace(key, value);
    }
  }
  return values;
}

// Everything an adjustment layer carries, both ways through the file.
void check_same_adjustment_layers(const std::vector<patchy::Layer>& before, const std::vector<patchy::Layer>& after) {
  CHECK(before.size() == after.size());
  for (std::size_t index = 0; index < std::min(before.size(), after.size()); ++index) {
    const auto& a = before[index];
    const auto& b = after[index];
    CHECK(a.name() == b.name());
    CHECK(a.kind() == b.kind());
    CHECK(a.bounds() == b.bounds());
    const auto settings_a = adjustment_metadata(a);
    const auto settings_b = adjustment_metadata(b);
    if (settings_a != settings_b) {
      for (const auto& [key, value] : settings_a) {
        const auto found = settings_b.find(key);
        if (found == settings_b.end() || found->second != value) {
          std::cout << "  " << a.name() << ' ' << key << ": " << value.substr(0, 60) << " -> "
                    << (found == settings_b.end() ? std::string("(none)") : found->second.substr(0, 60)) << '\n';
        }
      }
      for (const auto& [key, value] : settings_b) {
        if (!settings_a.contains(key)) {
          std::cout << "  " << a.name() << ' ' << key << ": (none) -> " << value.substr(0, 60) << '\n';
        }
      }
    }
    CHECK(settings_a == settings_b);
    CHECK(a.blend_mode() == b.blend_mode());
    CHECK(std::abs(a.opacity() - b.opacity()) <= 1.0F / 255.0F);
    CHECK(std::abs(a.fill_opacity() - b.fill_opacity()) <= 1.0F / 255.0F);
    CHECK(a.visible() == b.visible());
    CHECK(a.clipped() == b.clipped());
    CHECK(a.color_label() == b.color_label());
    CHECK(patchy::layer_lock_flags(a) == patchy::layer_lock_flags(b));
    CHECK(patchy::layer_mask_linked(a) == patchy::layer_mask_linked(b));
    CHECK(a.mask().has_value() == b.mask().has_value());
    if (a.mask().has_value() && b.mask().has_value()) {
      CHECK(a.mask()->bounds == b.mask()->bounds);
      CHECK(a.mask()->default_color == b.mask()->default_color);
      CHECK(a.mask()->disabled == b.mask()->disabled);
      CHECK(a.mask()->density == b.mask()->density);
      CHECK(a.mask()->feather == b.mask()->feather);
      // A mask without pixels has no samples whose depth could matter.
      CHECK(a.mask()->pixels.empty() == b.mask()->pixels.empty());
      if (!a.mask()->pixels.empty()) {
        CHECK(a.mask()->pixels.format() == b.mask()->pixels.format());
        CHECK(std::ranges::equal(a.mask()->pixels.data(), b.mask()->pixels.data()));
      }
    }
    const auto* vector_a = a.vector_mask();
    const auto* vector_b = b.vector_mask();
    CHECK((vector_a == nullptr) == (vector_b == nullptr));
    if (vector_a != nullptr && vector_b != nullptr) {
      CHECK(vector_a->disabled == vector_b->disabled);
      CHECK(vector_a->inverted == vector_b->inverted);
      CHECK(vector_a->density == vector_b->density);
      CHECK(vector_a->feather == vector_b->feather);
      CHECK(vector_a->path.subpaths.size() == vector_b->path.subpaths.size());
    }
    check_same_adjustment_layers(a.children(), b.children());
  }
}

std::vector<std::uint8_t> committed_fixture_bytes(std::string_view name) {
  std::ifstream stream(patchy::test::committed_psd_fixture_path(name), std::ios::binary);
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  CHECK(bytes.size() > 26U);
  return bytes;
}

// GitHub issue 871: Patchy's adjustment records are the ones Photoshop writes. The fixtures are one
// scene (every adjustment kind the mode offers, masks of each sort, clipped, hidden, locked)
// saved by Photoshop 2027 in each color mode and depth.
void psd_adjustment_records_match_photoshop_fixtures() {
  struct Case {
    const char* file;
    std::int16_t color_channels;
  };
  for (const auto& test : {Case{"adjustment-records/rgb.psd", 3}, Case{"adjustment-records/rgb.psb", 3},
                           Case{"adjustment-records/cmyk.psd", 4}, Case{"adjustment-records/gray.psd", 1},
                           Case{"adjustment-records/lab.psd", 3}, Case{"adjustment-records/rgb16.psd", 3},
                           Case{"adjustment-records/rgb32.psd", 3}}) {
    const auto original = committed_fixture_bytes(test.file);
    const auto expected = psd_adjustment_records(original);
    CHECK(expected.size() >= 20U);
    const bool eight_bit = original[23] == 8U;

    patchy::psd::ReadOptions read;
    read.keep_bit_depth = true;
    auto document = patchy::psd::DocumentIo::read(original, read);
    if (test.color_channels == 4 || original[25] == 9U) {
      // Kinds the native-color save does not keep would turn the whole file into RGB.
      std::erase_if(document.layers(), [](const patchy::Layer& layer) {
        return layer.name() == "photo filter" || layer.name() == "selective" || layer.name() == "lookup";
      });
    }
    const auto layer_named = [&document](const char* name) {
      const auto* layer = find_layer_named(std::as_const(document).layers(), name);
      CHECK(layer != nullptr);
      return layer;
    };
    // A mask Photoshop only rendered is not one the user painted.
    CHECK(layer_named("levels")->mask().has_value());
    CHECK(!layer_named("levels no mask")->mask().has_value());
    CHECK(!layer_named("levels vector")->mask().has_value());
    CHECK(!layer_named("levels vector off")->mask().has_value());
    CHECK(!layer_named("levels vector soft")->mask().has_value());
    CHECK(layer_named("levels both masks")->mask().has_value());
    CHECK(layer_named("levels vector")->vector_mask() != nullptr);
    CHECK(layer_named("levels masked")->bounds() == patchy::Rect::from_size(40, 40));

    patchy::psd::WriteOptions write;
    write.large_document = original[5] == 2U;
    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document, write);
    // The same color mode and depth, so the channel lists compare like with like.
    CHECK(std::equal(resaved.begin() + 22, resaved.begin() + 26, original.begin() + 22));
    const auto written = psd_adjustment_records(resaved);
    std::size_t compared = 0;
    for (const auto& [name, theirs] : expected) {
      check_adjustment_record_shape(theirs, test.color_channels);
      if (find_layer_named(std::as_const(document).layers(), name) == nullptr) {
        continue;
      }
      CHECK(written.contains(name));
      if (!written.contains(name)) {
        continue;
      }
      ++compared;
      const auto& ours = written.at(name);
      check_adjustment_record_shape(ours, test.color_channels);
      CHECK(ours.blend_key == theirs.blend_key);
      CHECK(ours.opacity == theirs.opacity);
      CHECK(ours.clipping == theirs.clipping);
      CHECK(ours.flags == theirs.flags);
      CHECK(ours.protections == theirs.protections);
      // The settings go back byte for byte, but for Levels: Patchy regenerates Photoshop's
      // 29 records and leaves out the extension after them.
      for (const auto& [key, payload] : theirs.blocks) {
        if (is_adjustment_block(key) || key == "CgEd" || key == "vmsk") {
          const auto block = std::ranges::find_if(ours.blocks, [&key](const auto& entry) { return entry.first == key; });
          CHECK(block != ours.blocks.end());
          if (key == "levl") {
            CHECK(block->second.size() >= 292U && block->second.size() <= payload.size());
            CHECK(std::equal(block->second.begin(), block->second.end(), payload.begin()));
          } else {
            CHECK(block->second == payload);
          }
        }
      }
      if (name == "levels both masks" || name == "levels both plain") {
        // Photoshop adds its render of both masks; Patchy writes the painted one alone.
        CHECK((psd_raw_mask(ours).flags & 0x08U) == 0U);
        continue;
      }
      const auto our_mask = psd_raw_mask(ours);
      const auto their_mask = psd_raw_mask(theirs);
      CHECK(our_mask.default_color == their_mask.default_color);
      CHECK(our_mask.flags == their_mask.flags);
      CHECK(ours.mask_data.size() == theirs.mask_data.size());
      if (name != "levels vector" && name != "levels vector soft") {
        CHECK(ours.mask_data == theirs.mask_data);
      } else if (name == "levels vector") {
        // The rendered plane is there for 8 bits only; Photoshop's has a pixel of slack.
        CHECK((our_mask.rect == std::array<std::uint32_t, 4>{}) == !eight_bit);
        CHECK((their_mask.rect == std::array<std::uint32_t, 4>{}) == !eight_bit);
      }
    }
    CHECK(compared >= 20U);

    // And back: the same layers and picture, and a second save changes nothing.
    const auto reopened = patchy::psd::DocumentIo::read(resaved, read);
    check_same_adjustment_layers(std::as_const(document).layers(), reopened.layers());
    const auto again = patchy::psd::DocumentIo::write_layered_rgb8(reopened, write);
    CHECK(psd_merged_image_bytes(again) == psd_merged_image_bytes(resaved));
    check_same_adjustment_layers(reopened.layers(), patchy::psd::DocumentIo::read(again, read).layers());
  }
}

patchy::VectorPath rectangle_path(double left, double top, double right, double bottom) {
  patchy::PathSubpath subpath;
  subpath.closed = true;
  for (const auto& [x, y] : {std::pair{left, top}, std::pair{right, top}, std::pair{right, bottom},
                             std::pair{left, bottom}}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    subpath.anchors.push_back(anchor);
  }
  patchy::VectorPath path;
  path.subpaths.push_back(std::move(subpath));
  return path;
}

// Adjustment layers made in Patchy: each kind, then one per state a record carries.
patchy::Document adjustment_record_document() {
  patchy::Document document(32, 24, patchy::PixelFormat::rgb8());
  // With the locks a Background gets on open (adopt_photoshop_background).
  patchy::set_layer_lock_flags(document.add_pixel_layer("Background", solid_rgb(32, 24, 240, 236, 228)),
                               patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels);
  patchy::PixelBuffer paint(32, 24, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 24; ++y) {
    for (int x = 0; x < 32; ++x) {
      auto* pixel = paint.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(x * 8);
      pixel[1] = static_cast<std::uint8_t>(y * 10);
      pixel[2] = static_cast<std::uint8_t>(255 - x * 5);
      pixel[3] = x < 28 ? 255U : 0U;
    }
  }
  document.add_pixel_layer("Paint", std::move(paint));
  const auto make = [&document](const std::string& name, patchy::AdjustmentKind kind) {
    patchy::AdjustmentSettings settings;
    settings.kind = kind;
    if (kind == patchy::AdjustmentKind::Levels) {
      settings.levels.black_input = 12;
      settings.levels.gamma_percent = 130;
    } else if (kind == patchy::AdjustmentKind::HueSaturation) {
      settings.hue_saturation.hue_shift = 20;
    } else if (kind == patchy::AdjustmentKind::Posterize) {
      settings.posterize.levels = 9;
    } else if (kind == patchy::AdjustmentKind::BrightnessContrast) {
      settings.brightness_contrast.brightness = 6;
    } else if (kind == patchy::AdjustmentKind::Grain) {
      settings.grain = {30, 25, 50, 802};
    } else if (kind == patchy::AdjustmentKind::Clarity) {
      settings.clarity.clarity = 35;
    }
    patchy::Layer layer(document.allocate_layer_id(), name, patchy::LayerKind::Adjustment);
    patchy::configure_adjustment_layer(layer, settings);
    layer.set_bounds(patchy::Rect::from_size(32, 24));
    return layer;
  };
  int number = 0;
  for (const auto kind :
       {patchy::AdjustmentKind::Levels, patchy::AdjustmentKind::Curves, patchy::AdjustmentKind::HueSaturation,
        patchy::AdjustmentKind::ColorBalance, patchy::AdjustmentKind::Invert, patchy::AdjustmentKind::Posterize,
        patchy::AdjustmentKind::Threshold, patchy::AdjustmentKind::BrightnessContrast,
        patchy::AdjustmentKind::Exposure, patchy::AdjustmentKind::ChannelMixer, patchy::AdjustmentKind::PhotoFilter,
        patchy::AdjustmentKind::GradientMap, patchy::AdjustmentKind::BlackWhite,
        patchy::AdjustmentKind::SelectiveColor, patchy::AdjustmentKind::Vibrance, patchy::AdjustmentKind::Grain,
        patchy::AdjustmentKind::Clarity}) {
    auto layer = make("Kind " + std::to_string(++number), kind);
    // The later ones would leave little of the picture for the states below.
    layer.set_visible(kind != patchy::AdjustmentKind::Threshold && kind != patchy::AdjustmentKind::GradientMap &&
                      kind != patchy::AdjustmentKind::BlackWhite);
    document.add_layer(std::move(layer));
  }
  const auto state = [&](const char* name, const std::function<void(patchy::Layer&)>& change) {
    auto layer = make(name, patchy::AdjustmentKind::Levels);
    change(layer);
    document.add_layer(std::move(layer));
  };
  const auto painted_mask = [](bool disabled) {
    patchy::PixelBuffer pixels(9, 7, patchy::PixelFormat::gray8());
    pixels.clear(255);
    pixels.pixel(2, 3)[0] = 90;
    return patchy::LayerMask{patchy::Rect{4, 5, 9, 7}, std::move(pixels), 0, disabled};
  };
  const auto vector_mask = [](patchy::Layer& layer, bool disabled, std::uint8_t density, double feather) {
    patchy::LayerVectorMask mask;
    mask.path = rectangle_path(6, 4, 22, 18);
    mask.disabled = disabled;
    mask.density = density;
    mask.feather = feather;
    layer.set_vector_mask(std::move(mask));
    patchy::update_vector_mask_raster(layer, patchy::Rect::from_size(32, 24));
  };
  state("Plain", [](patchy::Layer&) {});
  state("Masked", [&](patchy::Layer& layer) { layer.set_mask(painted_mask(false)); });
  state("Mask off", [&](patchy::Layer& layer) {
    layer.set_mask(painted_mask(true));
    patchy::set_layer_mask_linked(layer, false);
  });
  // A reveal-all mask nobody painted on yet is still the user's mask.
  state("Empty mask", [](patchy::Layer& layer) {
    layer.set_mask(patchy::LayerMask{patchy::Rect{}, patchy::PixelBuffer(0, 0, patchy::PixelFormat::gray8()), 255, false});
  });
  state("Vector", [&](patchy::Layer& layer) { vector_mask(layer, false, 255, 0.0); });
  state("Vector off", [&](patchy::Layer& layer) { vector_mask(layer, true, 255, 0.0); });
  state("Vector soft", [&](patchy::Layer& layer) { vector_mask(layer, false, 153, 1.5); });
  state("Both", [&](patchy::Layer& layer) {
    layer.set_mask(painted_mask(false));
    vector_mask(layer, false, 255, 0.0);
  });
  state("Clipped", [](patchy::Layer& layer) { layer.set_clipped(true); });
  state("Hidden", [](patchy::Layer& layer) { layer.set_visible(false); });
  state("Multiply", [](patchy::Layer& layer) {
    layer.set_blend_mode(patchy::BlendMode::Multiply);
    // Values a file can store: 16-bit pixels would show the rounding of any other.
    layer.set_opacity(128.0F / 255.0F);
    layer.set_fill_opacity(153.0F / 255.0F);
    layer.set_color_label(patchy::kLayerColorGreen);
  });
  state("Lock transparency",
        [](patchy::Layer& layer) { patchy::set_layer_lock_flags(layer, patchy::kLayerLockTransparentPixels); });
  state("Lock pixels", [](patchy::Layer& layer) { patchy::set_layer_lock_flags(layer, patchy::kLayerLockImagePixels); });
  state("Lock position", [](patchy::Layer& layer) { patchy::set_layer_lock_flags(layer, patchy::kLayerLockPosition); });
  state("Lock all", [](patchy::Layer& layer) { patchy::set_layer_locks_all(layer, true); });
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.set_blend_mode(patchy::BlendMode::PassThrough);
  group.add_child(make("In folder", patchy::AdjustmentKind::Levels));
  document.add_layer(std::move(group));
  return document;
}

void psd_adjustment_records_written_like_photoshop() {
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    for (const bool large : {false, true}) {
      auto document = adjustment_record_document();
      if (depth != patchy::BitDepth::UInt8) {
        patchy::convert_document_depth(document, depth);
      }
      patchy::psd::WriteOptions write;
      write.large_document = large;
      const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, write);
      auto records = psd_adjustment_records(bytes);
      // Seven kinds have no 32-bit form in Photoshop: their records go without a block there
      // (psd_32_bit_files_keep_adjustments_photoshop_refuses).
      CHECK(records.size() == (depth == patchy::BitDepth::Float32 ? 26U : 33U));
      for (const auto& [name, record] : records) {
        check_adjustment_record_shape(record, 3);
      }
      const auto expect = [&records](const char* name, std::uint8_t flags, std::uint32_t protection) {
        CHECK(records.contains(name));
        CHECK(records[name].flags == flags);
        CHECK(records[name].protections.front() == protection);
      };
      expect("Plain", 0x18U, 0U);
      expect("Hidden", 0x1AU, 0U);
      expect("Lock transparency", 0x19U, 1U);
      expect("Lock pixels", 0x19U, 2U);
      expect("Lock position", 0x18U, 4U);
      expect("Lock all", 0x19U, 0x80000000U);
      CHECK(records["Clipped"].clipping == 1U);
      CHECK(records["Multiply"].blend_key == "mul ");
      CHECK(records["Multiply"].opacity == 128U);

      // The mask: painted ones as they are, the rest marked as rendered.
      const auto mask = [&records](const char* name) { return psd_raw_mask(records[name]); };
      const auto plane_length = [&records](const char* name) { return records[name].channel_lengths.back(); };
      const std::array<std::uint32_t, 4> nothing{};
      for (const char* name : {"Plain", "Vector off", "In folder"}) {
        CHECK(mask(name).rect == nothing);
        CHECK(mask(name).default_color == 255U);
        CHECK(mask(name).flags == 0x08U);
        CHECK(plane_length(name) == 2U);
      }
      CHECK((mask("Masked").rect == std::array<std::uint32_t, 4>{5U, 4U, 12U, 13U}));
      CHECK(mask("Masked").flags == 0U);
      CHECK(plane_length("Masked") > 2U);
      CHECK(mask("Mask off").flags == 0x03U);
      CHECK(mask("Empty mask").rect == nothing);
      CHECK(mask("Empty mask").default_color == 255U);
      CHECK(mask("Empty mask").flags == 0U);
      CHECK(mask("Both").flags == 0U);
      CHECK(mask("Vector soft").flags == 0x18U);
      CHECK(plane_length("Vector soft") > 2U);
      CHECK(mask("Vector").flags == 0x08U);
      CHECK((mask("Vector").rect == nothing) == (depth != patchy::BitDepth::UInt8));
      CHECK((plane_length("Vector") == 2U) == (depth != patchy::BitDepth::UInt8));

      // Read back twice over: the same layers and the same picture.
      patchy::psd::ReadOptions read;
      read.keep_bit_depth = true;
      const auto reopened = patchy::psd::DocumentIo::read(bytes, read);
      check_same_adjustment_layers(std::as_const(document).layers(), reopened.layers());
      const auto again = patchy::psd::DocumentIo::write_layered_rgb8(reopened, write);
      CHECK(psd_merged_image_bytes(again) == psd_merged_image_bytes(bytes));
      check_same_adjustment_layers(std::as_const(document).layers(),
                                   patchy::psd::DocumentIo::read(again, read).layers());
    }
  }

  // Unlocking a layer a file had locked leaves an unlocked record, and locking it a locked one.
  auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(adjustment_record_document()));
  for (auto& layer : reopened.layers()) {
    if (layer.name() == "Lock all" || layer.name() == "Plain") {
      patchy::set_layer_locks_all(layer, layer.name() == "Plain");
    }
  }
  const auto records = psd_adjustment_records(patchy::psd::DocumentIo::write_layered_rgb8(reopened));
  CHECK(records.at("Lock all").protections == std::vector<std::uint32_t>{0U});
  CHECK(records.at("Lock all").flags == 0x18U);
  CHECK(records.at("Plain").protections == std::vector<std::uint32_t>{0x80000000U});
  CHECK(records.at("Plain").flags == 0x19U);
}

// Files Patchy saved before this have canvas-sized adjustment records with no channels but the mask,
// no lspf unless locked and no rendered masks. They read, and render, as they did.
void psd_adjustment_records_from_older_patchy_files_still_read() {
  const auto original = committed_fixture_bytes("adjustment-records/patchy-before-871.psd");
  const auto old_records = psd_adjustment_records(original);
  CHECK(old_records.size() >= 30U);
  CHECK((old_records.at("levels").rect == std::array<std::uint32_t, 4>{0U, 0U, 40U, 40U}));
  CHECK(old_records.at("levels").channel_ids == std::vector<std::int16_t>{-2});
  CHECK(old_records.at("levels").protections.empty());
  CHECK(old_records.at("levels vector").channel_ids.empty());

  const auto document = patchy::psd::DocumentIo::read(original);
  const auto find = [&document](const char* name) {
    const auto* layer = find_layer_named(document.layers(), name);
    CHECK(layer != nullptr);
    CHECK(layer->kind() == patchy::LayerKind::Adjustment);
    CHECK(layer->bounds() == patchy::Rect::from_size(40, 40));
    return layer;
  };
  CHECK(find("levels masked")->mask()->bounds == (patchy::Rect{8, 4, 22, 22}));
  CHECK(find("levels mask off")->mask()->disabled);
  CHECK(!find("levels vector")->mask().has_value());
  CHECK(find("levels vector")->vector_mask() != nullptr);
  CHECK(find("levels vector soft")->vector_mask()->density == 153U);
  CHECK(find("levels clipped")->clipped());
  CHECK(find("levels multiply")->blend_mode() == patchy::BlendMode::Multiply);
  CHECK(std::lround(find("levels multiply")->opacity() * 100.0F) == 50);
  CHECK(find("levels multiply")->color_label() == patchy::kLayerColorGreen);
  CHECK(!find("levels hidden")->visible());
  CHECK(patchy::layer_lock_flags(*find("levels")) == patchy::kLayerLockNone);
  CHECK(patchy::layer_lock_flags(*find("lock position")) == patchy::kLayerLockPosition);
  CHECK(patchy::layer_locks_all(*find("lock all")));

  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto records = psd_adjustment_records(resaved);
  CHECK(records.size() == old_records.size());
  for (const auto& [name, record] : records) {
    check_adjustment_record_shape(record, 3);
  }
  CHECK(psd_merged_image_bytes(resaved) == psd_merged_image_bytes(original));
  check_same_adjustment_layers(document.layers(), patchy::psd::DocumentIo::read(resaved).layers());
}

// Issue 179: a save writes the Layers panel's open/closed folders (the session's collapsed
// set) through apply_layer_group_disclosure. Only groups whose state changed are touched, and
// none gets a content revision bump: expand state never renders.
void psd_writer_saves_applied_layer_group_disclosure() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(4, 4, 10, 20, 30));
  patchy::Layer outer(document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  patchy::set_layer_group_expanded(inner, false);
  inner.add_child(patchy::Layer(document.allocate_layer_id(), "Leaf", solid_rgba(2, 2, 40, 50, 60, 255)));
  outer.add_child(std::move(inner));
  const auto outer_id = outer.id();
  document.add_layer(std::move(outer));
  patchy::Layer steady(document.allocate_layer_id(), "Steady", patchy::LayerKind::Group);
  steady.add_child(patchy::Layer(document.allocate_layer_id(), "Steady Leaf", solid_rgba(2, 2, 70, 80, 90, 255)));
  document.add_layer(std::move(steady));

  const auto& layers = std::as_const(document).layers();
  const auto& outer_before = layers[1];
  const auto& inner_before = outer_before.children()[0];
  const auto& steady_before = layers[2];
  const auto outer_content = outer_before.content_revision();
  const auto inner_content = inner_before.content_revision();
  const auto steady_content = steady_before.content_revision();
  const auto steady_render = steady_before.render_revision();

  // The panel shows Outer closed and Inner open.
  patchy::apply_layer_group_disclosure(document.layers(), std::set<patchy::LayerId>{outer_id});
  const auto& outer_after = std::as_const(document).layers()[1];
  const auto& inner_after = outer_after.children()[0];
  const auto& steady_after = std::as_const(document).layers()[2];
  CHECK(!patchy::layer_group_expanded(outer_after));
  CHECK(patchy::layer_group_expanded(inner_after));
  CHECK(patchy::layer_group_expanded(steady_after));
  CHECK(!steady_after.metadata().contains(patchy::kLayerMetadataGroupExpanded));
  CHECK(outer_after.content_revision() == outer_content);
  CHECK(inner_after.content_revision() == inner_content);
  CHECK(steady_after.content_revision() == steady_content);
  CHECK(steady_after.render_revision() == steady_render);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::map<std::string, std::uint32_t> divider_types;
  for (const auto& record : psd_raw_layer_records(bytes)) {
    divider_types[record.name] = record.section_divider_type;
  }
  CHECK(divider_types["Outer"] == 2U);
  CHECK(divider_types["Inner"] == 1U);
  CHECK(divider_types["Steady"] == 1U);

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 3U);
  CHECK(!patchy::layer_group_expanded(read.layers()[1]));
  CHECK(patchy::layer_group_expanded(read.layers()[1].children()[0]));
  CHECK(patchy::layer_group_expanded(read.layers()[2]));
}

void psd_writer_round_trips_layer_groups() {
  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(2, 2, 255, 255, 255));

  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.set_blend_mode(patchy::BlendMode::PassThrough);
  group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Bottom Child",
                                   solid_rgba(2, 2, 180, 20, 20, 255)));
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Top Child",
                                   solid_rgba(2, 2, 20, 40, 220, 192)));
  document.add_layer(std::move(group));
  document.add_pixel_layer("Foreground", solid_rgba(2, 2, 10, 200, 40, 128));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto names = psd_raw_layer_record_names(bytes);
  CHECK(names.size() == 6);
  CHECK(names[0] == "Background");
  CHECK(names[1] == "</Layer group>");
  CHECK(names[2] == "Bottom Child");
  CHECK(names[3] == "Top Child");
  CHECK(names[4] == "Folder");
  CHECK(names[5] == "Foreground");

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 3);
  CHECK(read.layers()[0].name() == "Background");
  CHECK(read.layers()[1].kind() == patchy::LayerKind::Group);
  CHECK(read.layers()[1].name() == "Folder");
  CHECK(read.layers()[1].blend_mode() == patchy::BlendMode::PassThrough);
  CHECK(read.layers()[1].metadata().at(patchy::kLayerMetadataGroupExpanded) == "false");
  CHECK(read.layers()[1].children().size() == 2);
  CHECK(read.layers()[1].children()[0].name() == "Bottom Child");
  CHECK(read.layers()[1].children()[1].name() == "Top Child");
  CHECK(read.layers()[2].name() == "Foreground");

  const auto read_again = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(read));
  CHECK(read_again.layers().size() == 3);
  CHECK(read_again.layers()[1].kind() == patchy::LayerKind::Group);
  CHECK(read_again.layers()[1].children().size() == 2);
  CHECK(read_again.layers()[1].children()[1].name() == "Top Child");
}

void psd_blending_ranges_round_trip_for_layers_and_group_records() {
  const auto pixel_ranges = test_blend_if_payload(1);
  const auto adjustment_ranges = test_blend_if_payload(9);
  const auto outer_group_ranges = test_blend_if_payload(17);
  const auto outer_boundary_ranges = test_blend_if_payload(25);
  const auto inner_group_ranges = test_blend_if_payload(33);
  const auto inner_boundary_ranges = test_blend_if_payload(41);
  const auto nested_child_ranges = test_blend_if_payload(49);

  for (const bool large_document : {false, true}) {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());

    patchy::Layer pixel(document.allocate_layer_id(), "Native Pixel",
                        solid_rgba(2, 2, 10, 20, 30, 255));
    pixel.raw_psd_blending_ranges() = pixel_ranges;
    document.add_layer(std::move(pixel));

    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Levels;
    settings.levels.black_input = 12;
    patchy::Layer adjustment(document.allocate_layer_id(), "Native Levels",
                             patchy::LayerKind::Adjustment);
    adjustment.set_bounds(
        patchy::Rect::from_size(document.width(), document.height()));
    patchy::configure_adjustment_layer(adjustment, settings);
    adjustment.raw_psd_blending_ranges() = adjustment_ranges;
    document.add_layer(std::move(adjustment));

    patchy::Layer outer_group(document.allocate_layer_id(), "Outer Folder",
                              patchy::LayerKind::Group);
    patchy::set_layer_group_expanded(outer_group, true);
    outer_group.raw_psd_blending_ranges() = outer_group_ranges;
    outer_group.raw_psd_group_boundary_blending_ranges() =
        outer_boundary_ranges;
    patchy::Layer inner_group(document.allocate_layer_id(), "Inner Folder",
                              patchy::LayerKind::Group);
    patchy::set_layer_group_expanded(inner_group, true);
    inner_group.raw_psd_blending_ranges() = inner_group_ranges;
    inner_group.raw_psd_group_boundary_blending_ranges() =
        inner_boundary_ranges;
    patchy::Layer nested_child(document.allocate_layer_id(), "Nested Child",
                               solid_rgba(2, 2, 40, 50, 60, 255));
    nested_child.raw_psd_blending_ranges() = nested_child_ranges;
    inner_group.add_child(std::move(nested_child));
    outer_group.add_child(std::move(inner_group));
    document.add_layer(std::move(outer_group));

    document.add_pixel_layer("Fresh Pixel Identity",
                             solid_rgba(2, 2, 70, 80, 90, 255));
    patchy::Layer fresh_adjustment(document.allocate_layer_id(),
                                   "Fresh Levels Identity",
                                   patchy::LayerKind::Adjustment);
    fresh_adjustment.set_bounds(
        patchy::Rect::from_size(document.width(), document.height()));
    patchy::configure_adjustment_layer(fresh_adjustment, settings);
    document.add_layer(std::move(fresh_adjustment));
    patchy::Layer fresh_group(document.allocate_layer_id(),
                              "Fresh Folder Identity",
                              patchy::LayerKind::Group);
    patchy::set_layer_group_expanded(fresh_group, true);
    fresh_group.add_child(patchy::Layer(document.allocate_layer_id(),
                                        "Fresh Child Identity",
                                        solid_rgba(2, 2, 100, 110, 120, 255)));
    document.add_layer(std::move(fresh_group));

    const std::vector<PsdRawLayerRecord> expected_records{
        {"Native Pixel", 0, pixel_ranges},
        {"Native Levels", 0, adjustment_ranges},
        {"</Layer group>", 3, outer_boundary_ranges},
        {"</Layer group>", 3, inner_boundary_ranges},
        {"Nested Child", 0, nested_child_ranges},
        {"Inner Folder", 1, inner_group_ranges},
        {"Outer Folder", 1, outer_group_ranges},
        {"Fresh Pixel Identity", 0, {}},
        {"Fresh Levels Identity", 0, {}},
        {"</Layer group>", 3, {}},
        {"Fresh Child Identity", 0, {}},
        {"Fresh Folder Identity", 1, {}},
    };

    const auto assert_raw_records = [&](std::span<const std::uint8_t> bytes) {
      const auto records = psd_raw_layer_records(bytes);
      CHECK(records.size() == expected_records.size());
      for (std::size_t index = 0; index < expected_records.size(); ++index) {
        CHECK(records[index].name == expected_records[index].name);
        CHECK(records[index].section_divider_type ==
              expected_records[index].section_divider_type);
        CHECK(records[index].blending_ranges ==
              expected_records[index].blending_ranges);
      }
    };

    const auto assert_preserved = [&](const patchy::Document& read) {
      CHECK(read.layers().size() == 6);
      CHECK(read.layers()[0].name() == "Native Pixel");
      CHECK(read.layers()[0].raw_psd_blending_ranges() == pixel_ranges);
      CHECK(read.layers()[0].blend_if_payload_status() ==
            patchy::BlendIfPayloadStatus::Supported);
      CHECK(read.layers()[1].name() == "Native Levels");
      CHECK(read.layers()[1].kind() == patchy::LayerKind::Adjustment);
      CHECK(read.layers()[1].raw_psd_blending_ranges() == adjustment_ranges);
      CHECK(read.layers()[1].blend_if_payload_status() ==
            patchy::BlendIfPayloadStatus::Supported);

      const auto& read_outer = read.layers()[2];
      CHECK(read_outer.name() == "Outer Folder");
      CHECK(read_outer.kind() == patchy::LayerKind::Group);
      CHECK(read_outer.raw_psd_blending_ranges() == outer_group_ranges);
      CHECK(read_outer.raw_psd_group_boundary_blending_ranges() ==
            outer_boundary_ranges);
      CHECK(read_outer.children().size() == 1);
      const auto& read_inner = read_outer.children().front();
      CHECK(read_inner.name() == "Inner Folder");
      CHECK(read_inner.kind() == patchy::LayerKind::Group);
      CHECK(read_inner.raw_psd_blending_ranges() == inner_group_ranges);
      CHECK(read_inner.raw_psd_group_boundary_blending_ranges() ==
            inner_boundary_ranges);
      CHECK(read_inner.children().size() == 1);
      CHECK(read_inner.children().front().name() == "Nested Child");
      CHECK(read_inner.children().front().raw_psd_blending_ranges() ==
            nested_child_ranges);

      CHECK(read.layers()[3].name() == "Fresh Pixel Identity");
      CHECK(read.layers()[3].raw_psd_blending_ranges().empty());
      CHECK(read.layers()[3].blend_if_payload_status() ==
            patchy::BlendIfPayloadStatus::Empty);
      CHECK(read.layers()[4].name() == "Fresh Levels Identity");
      CHECK(read.layers()[4].kind() == patchy::LayerKind::Adjustment);
      CHECK(read.layers()[4].raw_psd_blending_ranges().empty());
      CHECK(read.layers()[4].blend_if_payload_status() ==
            patchy::BlendIfPayloadStatus::Empty);
      const auto& read_fresh_group = read.layers()[5];
      CHECK(read_fresh_group.name() == "Fresh Folder Identity");
      CHECK(read_fresh_group.kind() == patchy::LayerKind::Group);
      CHECK(read_fresh_group.raw_psd_blending_ranges().empty());
      CHECK(read_fresh_group.raw_psd_group_boundary_blending_ranges().empty());
      CHECK(read_fresh_group.blend_if_payload_status() ==
            patchy::BlendIfPayloadStatus::Empty);
      CHECK(read_fresh_group.children().size() == 1);
      CHECK(read_fresh_group.children().front().name() ==
            "Fresh Child Identity");
      CHECK(read_fresh_group.children()
                .front()
                .raw_psd_blending_ranges()
                .empty());
    };

    const patchy::psd::WriteOptions options{large_document};
    const auto first_bytes =
        patchy::psd::DocumentIo::write_layered_rgb8(document, options);
    assert_raw_records(first_bytes);
    const auto first_read = patchy::psd::DocumentIo::read(first_bytes);
    assert_preserved(first_read);

    const auto second_bytes =
        patchy::psd::DocumentIo::write_layered_rgb8(first_read, options);
    assert_raw_records(second_bytes);
    const auto second_read = patchy::psd::DocumentIo::read(second_bytes);
    assert_preserved(second_read);
  }
}

void psd_photoshop_blend_if_4b_fixture_round_trips_and_matches_render() {
  const auto identity = test_blend_if_identity_payload();
  const std::vector<std::uint8_t> group_ranges{
      0x07, 0x1b, 0xd5, 0xf3, 0x0f, 0x2d, 0xc3, 0xe7,  // Gray
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Red
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Green
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Blue
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // identity tail
  };
  const std::vector<std::uint8_t> levels_ranges{
      0x09, 0x1d, 0xd3, 0xf1, 0x11, 0x2f, 0xc1, 0xe5,  // Gray
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Red
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Green
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // Blue
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // identity tail
  };
  const std::vector<std::uint8_t> normal_ranges{
      0x0b, 0x25, 0xc9, 0xef, 0x13, 0x35, 0xbb, 0xe3,  // Gray
      0x03, 0x21, 0xcb, 0xe9, 0x0d, 0x2b, 0xc1, 0xdf,  // Red
      0x05, 0x23, 0xcd, 0xeb, 0x0f, 0x2d, 0xc3, 0xe1,  // Green
      0x07, 0x25, 0xcf, 0xed, 0x11, 0x2f, 0xc5, 0xe3,  // Blue
      0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff,  // identity tail
  };

  const auto assert_modeled_payload = [](const patchy::Layer& layer,
                                          const std::vector<std::uint8_t>& expected) {
    CHECK(expected.size() == 40U);
    CHECK(layer.raw_psd_blending_ranges() == expected);
    const auto decoded = patchy::decode_layer_blend_if(expected);
    CHECK(decoded.status == patchy::BlendIfPayloadStatus::Supported);
    CHECK(layer.blend_if_payload_status() == patchy::BlendIfPayloadStatus::Supported);
    CHECK(layer.blend_if() == decoded.settings);
  };

  const auto assert_document = [&](const patchy::Document& document) {
    CHECK(document.layers().size() == 4U);
    const auto& background = document.layers()[0];
    CHECK(background.name() == "Background");
    CHECK(background.kind() == patchy::LayerKind::Pixel);
    assert_modeled_payload(background, identity);

    const auto& group = document.layers()[1];
    CHECK(group.name() == "Blend If Group");
    CHECK(group.kind() == patchy::LayerKind::Group);
    assert_modeled_payload(group, group_ranges);
    CHECK(group.raw_psd_group_boundary_blending_ranges() == identity);
    CHECK(group.raw_psd_group_boundary_blending_ranges().size() == 40U);
    CHECK(group.children().size() == 1U);
    CHECK(group.children().front().name() == "Group Child");
    CHECK(group.children().front().kind() == patchy::LayerKind::Pixel);
    assert_modeled_payload(group.children().front(), identity);

    const auto& levels = document.layers()[2];
    CHECK(levels.name() == "Blend If Levels");
    CHECK(levels.kind() == patchy::LayerKind::Adjustment);
    const auto levels_settings = patchy::adjustment_settings_from_layer(levels);
    CHECK(levels_settings.has_value());
    CHECK(levels_settings->kind == patchy::AdjustmentKind::Levels);
    CHECK(layer_has_psd_block(levels, "levl"));
    assert_modeled_payload(levels, levels_ranges);

    const auto& normal = document.layers()[3];
    CHECK(normal.name() == "Blend If Normal");
    CHECK(normal.kind() == patchy::LayerKind::Pixel);
    assert_modeled_payload(normal, normal_ranges);
  };

  const auto psd_path =
      patchy::test::committed_psd_fixture_path("photoshop-blend-if-4b-roundtrip.psd");
  const auto bmp_path = psd_path.parent_path() / "photoshop-blend-if-4b-render.bmp";
  CHECK(std::filesystem::exists(psd_path));
  CHECK(std::filesystem::exists(bmp_path));

  const auto editable = patchy::psd::DocumentIo::read_file(psd_path);
  assert_document(editable);

  const auto resaved_bytes = patchy::psd::DocumentIo::write_layered_rgb8(editable);
  const std::vector<PsdRawLayerRecord> expected_records{
      {"Background", 0, identity},
      {"</Layer group>", 3, identity},
      {"Group Child", 0, identity},
      {"Blend If Group", 1, group_ranges},
      {"Blend If Levels", 0, levels_ranges},
      {"Blend If Normal", 0, normal_ranges},
  };
  const auto raw_records = psd_raw_layer_records(resaved_bytes);
  CHECK(raw_records.size() == expected_records.size());
  for (std::size_t index = 0; index < expected_records.size(); ++index) {
    CHECK(raw_records[index].name == expected_records[index].name);
    CHECK(raw_records[index].section_divider_type == expected_records[index].section_divider_type);
    CHECK(raw_records[index].blending_ranges == expected_records[index].blending_ranges);
  }
  const auto reread = patchy::psd::DocumentIo::read(resaved_bytes);
  assert_document(reread);

  const auto photoshop_render = patchy::bmp::DocumentIo::read_file(bmp_path);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(photoshop_render);
  const auto editable_flat = patchy::Compositor{}.flatten_rgb8(editable);
  const auto metrics = rgb_diff_metrics(reference_flat, editable_flat);
  CHECK(metrics.max_channel_delta <= 2);
  CHECK(metrics.mean_abs_channel_delta <= 0.60);
}

void psd_photoshop_channel_restrictions_fixture_matches_render() {
  // Photoshop 2026-authored Advanced Blending "Channels" fixture (July 2026):
  // arms over an opaque (100,120,140) backdrop for Normal, Multiply, a fill-50
  // Linear Burn with only Green blending, a green-excluded square with a green
  // drop shadow and color overlay, and an all-channels-excluded layer that
  // must vanish entirely.
  const auto psd_path =
      patchy::test::committed_psd_fixture_path("photoshop-channel-restrictions.psd");
  const auto bmp_path = psd_path.parent_path() / "photoshop-channel-restrictions.bmp";
  CHECK(std::filesystem::exists(psd_path));
  CHECK(std::filesystem::exists(bmp_path));

  const auto document = patchy::psd::DocumentIo::read_file(psd_path);
  const auto expect_mask = [&](const char* name, std::uint8_t mask) {
    const auto* layer = find_layer_named(document.layers(), name);
    CHECK(layer != nullptr);
    if (layer != nullptr) {
      CHECK(layer->channel_restriction_supported());
      CHECK(layer->restricted_channels() == mask);
    }
  };
  expect_mask("normal no G", patchy::kRestrictGreen);
  expect_mask("multiply no G", patchy::kRestrictGreen);
  expect_mask("fill50 linear burn only G",
              static_cast<std::uint8_t>(patchy::kRestrictRed | patchy::kRestrictBlue));
  expect_mask("effects no G", patchy::kRestrictGreen);
  expect_mask("all restricted", patchy::kRestrictAllChannels);

  const auto photoshop_render = patchy::bmp::DocumentIo::read_file(bmp_path);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(photoshop_render);
  const auto rendered_flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto metrics = rgb_diff_metrics(reference_flat, rendered_flat);
  CHECK(metrics.max_channel_delta <= 2);
  CHECK(metrics.mean_abs_channel_delta <= 0.60);

  // Round trip: the resave regenerates each brst from the model and rereads to
  // the same masks.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  const auto* reread_all = find_layer_named(reread.layers(), "all restricted");
  CHECK(reread_all != nullptr);
  if (reread_all != nullptr) {
    CHECK(reread_all->restricted_channels() == patchy::kRestrictAllChannels);
  }
  const auto* reread_fill = find_layer_named(reread.layers(), "fill50 linear burn only G");
  CHECK(reread_fill != nullptr);
  if (reread_fill != nullptr) {
    CHECK(reread_fill->restricted_channels() ==
          static_cast<std::uint8_t>(patchy::kRestrictRed | patchy::kRestrictBlue));
  }
}

void psd_channel_restrictions_empty_payload_reads_unrestricted_if_available() {
  // polymega_famicom.psd carries a genuine Photoshop 'brst' block with length
  // zero (nothing restricted): it must import as an unrestricted, still
  // editable mask, and a resave drops the empty block (absence means the same
  // thing to Photoshop, matching the lmgm/infx omit-default precedent).
  const auto path = patchy::test::local_psd_fixture_path("polymega_famicom.psd");
  patchy::test::skip_unless_exists(path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto check_layers = [](const auto& self, const std::vector<patchy::Layer>& layers) -> void {
    for (const auto& layer : layers) {
      CHECK(layer.channel_restriction_supported());
      CHECK(layer.restricted_channels() == 0U);
      self(self, layer.children());
    }
  };
  check_layers(check_layers, document.layers());
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  const auto no_brst = [](const auto& self, const std::vector<patchy::Layer>& layers) -> bool {
    for (const auto& layer : layers) {
      if (patchy::test::layer_has_psd_block(layer, "brst") || !self(self, layer.children())) {
        return false;
      }
    }
    return true;
  };
  CHECK(no_brst(no_brst, reread.layers()));
}

void psd_akiko_channel_restriction_imports_green_if_available() {
  // The July 2026 report file: Layer 0 excludes Green (brst payload
  // 00 00 00 01) on top of a Gray Blend If, which Photoshop renders as the
  // magenta look the pre-brst Patchy missed entirely. The BMP beside it is
  // Photoshop 2026's own flatten of the file.
  const auto psd_path = patchy::test::local_psd_fixture_path("akiko_cycling_okinawa.psd");
  const auto bmp_path = patchy::test::local_psd_fixture_path("akiko_cycling_okinawa_photoshop.bmp");
  patchy::test::skip_unless_exists(psd_path);
  patchy::test::skip_unless_exists(bmp_path);
  const auto document = patchy::psd::DocumentIo::read_file(psd_path);
  const auto* restricted = find_layer_named(document.layers(), "Layer 0");
  CHECK(restricted != nullptr);
  if (restricted != nullptr) {
    CHECK(restricted->channel_restriction_supported());
    CHECK(restricted->restricted_channels() == patchy::kRestrictGreen);
  }
  const auto photoshop_render = patchy::bmp::DocumentIo::read_file(bmp_path);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(photoshop_render);
  std::vector<std::uint8_t> merged_alpha;
  auto rendered_flat = patchy::Compositor{}.flatten_rgb8(document, &merged_alpha);
  // The document's canvas stays partly transparent (the Blend If gate thins
  // Layer 0's coverage); Photoshop's flatten mats that onto white, so mat
  // Patchy's straight-color flatten the same way before diffing.
  for (std::int32_t y = 0; y < rendered_flat.height(); ++y) {
    for (std::int32_t x = 0; x < rendered_flat.width(); ++x) {
      const auto alpha =
          static_cast<float>(
              merged_alpha[static_cast<std::size_t>(y) * static_cast<std::size_t>(rendered_flat.width()) +
                           static_cast<std::size_t>(x)]) /
          255.0F;
      auto* pixel = rendered_flat.pixel(x, y);
      for (int channel = 0; channel < 3; ++channel) {
        pixel[channel] = static_cast<std::uint8_t>(
            std::lround(static_cast<float>(pixel[channel]) * alpha + 255.0F * (1.0F - alpha)));
      }
    }
  }
  // Measured July 2026: max 6, mean 0.29. The residue sits where the Blend If
  // feather leaves partial coverage (Patchy's float coverage vs Photoshop's
  // internal quantization, amplified by the white matting), not in the
  // restricted channel; a restriction regression here shifts green by 50+.
  const auto metrics = rgb_diff_metrics(reference_flat, rendered_flat);
  CHECK(metrics.max_channel_delta <= 8);
  CHECK(metrics.mean_abs_channel_delta <= 0.50);
}

void psd_round_trips_clipping_flag() {
  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Base", solid_rgb(2, 2, 200, 60, 60));
  document.add_pixel_layer("Clip", solid_rgb(2, 2, 40, 200, 90));
  document.layers()[1].set_clipped(true);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  settings.levels.black_input = 16;
  patchy::Layer adjustment(document.allocate_layer_id(), "Clip Levels", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  adjustment.set_clipped(true);
  document.add_layer(std::move(adjustment));

  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Group Base", solid_rgba(2, 2, 180, 20, 20, 255)));
  patchy::Layer group_clip(document.allocate_layer_id(), "Group Clip", solid_rgba(2, 2, 20, 40, 220, 255));
  group_clip.set_clipped(true);
  group.add_child(std::move(group_clip));
  document.add_layer(std::move(group));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 4);
  CHECK(!read.layers()[0].clipped());
  CHECK(read.layers()[1].clipped());
  CHECK(read.layers()[2].clipped());
  CHECK(read.layers()[2].kind() == patchy::LayerKind::Adjustment);
  const auto& folder = read.layers()[3];
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(!folder.clipped());
  CHECK(folder.children().size() == 2);
  CHECK(!folder.children()[0].clipped());
  CHECK(folder.children()[1].clipped());

  // Second pass proves the writer emits the byte the reader consumed.
  const auto read_again = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(read));
  CHECK(read_again.layers()[1].clipped());
  CHECK(read_again.layers()[3].children()[1].clipped());
}

void psd_clipped_first_in_group_round_trips_and_renders_unclipped() {
  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(2, 2, 255, 255, 255));

  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  patchy::Layer orphan(document.allocate_layer_id(), "Orphan", solid_rgba(2, 2, 10, 130, 250, 255));
  orphan.set_clipped(true);  // nothing below it inside the group: no base
  group.add_child(std::move(orphan));
  document.add_layer(std::move(group));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flattened.pixel(0, 0)[0] == 10);
  CHECK(flattened.pixel(0, 0)[2] == 250);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto read = patchy::psd::DocumentIo::read(bytes);
  const auto& folder = read.layers().back();
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(folder.children().size() == 1);
  CHECK(folder.children().front().clipped());
  const auto read_flattened = patchy::Compositor{}.flatten_rgb8(read);
  CHECK(read_flattened.pixel(0, 0)[0] == 10);
  CHECK(read_flattened.pixel(0, 0)[2] == 250);
}

void psd_photoshop_clipping_fixture_matches_composite() {
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-clipping-mask.psd");
  CHECK(std::filesystem::exists(path));

  const auto editable = patchy::psd::DocumentIo::read_file(path);
  CHECK(editable.layers().size() == 4);
  const auto* base = find_layer_named(editable.layers(), "Clip Base");
  const auto* member = find_layer_named(editable.layers(), "Clip Multiply");
  const auto* levels = find_layer_named(editable.layers(), "Levels 1");
  CHECK(base != nullptr);
  CHECK(member != nullptr);
  CHECK(levels != nullptr);
  CHECK(!base->clipped());
  CHECK(member->clipped());
  CHECK(member->blend_mode() == patchy::BlendMode::Multiply);
  CHECK(levels->clipped());
  CHECK(levels->kind() == patchy::LayerKind::Adjustment);

  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto reference_flat =
      patchy::Compositor{}.flatten_rgb8(patchy::psd::DocumentIo::read_file(path, flat_options));
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(editable);
  const auto metrics = rgb_diff_metrics(reference_flat, patchy_flat);
  // Photoshop 2026's own render of this document matches Patchy's clipping
  // compositor exactly; the semi-transparent base region pins the
  // blend-against-base-color (destination alpha 1) model.
  CHECK(metrics.max_channel_delta == 0);
}

void compositor_clips_layer_to_base_alpha() {
  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(8, 8, 255, 255, 255));

  patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(4, 4, 200, 30, 30, 255));
  base.set_bounds(patchy::Rect{2, 2, 4, 4});
  document.add_layer(std::move(base));

  patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_rgba(8, 8, 20, 200, 60, 255));
  clipped.set_clipped(true);
  document.add_layer(std::move(clipped));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flattened.pixel(4, 4)[1] == 200);  // member shows over the base
  CHECK(flattened.pixel(4, 4)[0] == 20);
  CHECK(flattened.pixel(0, 0)[0] == 255);  // outside the base: untouched white
  CHECK(flattened.pixel(0, 0)[1] == 255);
  CHECK(flattened.pixel(7, 7)[1] == 255);
  CHECK(flattened.pixel(1, 4)[0] == 255);  // just left of the base column
  CHECK(flattened.pixel(2, 4)[1] == 200);  // first base column
}

void compositor_clipped_layer_uses_own_blend_mode_and_opacity() {
  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(2, 2, 40, 40, 40));
  document.add_pixel_layer("Base", solid_rgba(2, 2, 180, 180, 180, 255));

  patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_rgba(2, 2, 200, 60, 100, 255));
  clipped.set_clipped(true);
  clipped.set_blend_mode(patchy::BlendMode::Multiply);
  clipped.set_opacity(0.5F);
  document.add_layer(std::move(clipped));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  // Inside the isolated group the member blends against the base's color at
  // full strength (destination alpha 1), with its own mode and opacity.
  const std::array<std::uint8_t, 3> base_rgb{180, 180, 180};
  const std::array<std::uint8_t, 3> member_rgb{200, 60, 100};
  const auto expected =
      patchy::composite_blended_rgb(member_rgb, base_rgb, patchy::BlendMode::Multiply, 0.5F, 1.0F);
  CHECK(flattened.pixel(0, 0)[0] == expected[0]);
  CHECK(flattened.pixel(0, 0)[1] == expected[1]);
  CHECK(flattened.pixel(0, 0)[2] == expected[2]);
}

void compositor_clip_group_blends_with_base_mode_and_opacity() {
  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(2, 2, 120, 200, 80));

  patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(2, 2, 180, 180, 180, 255));
  base.set_blend_mode(patchy::BlendMode::Multiply);
  base.set_opacity(0.5F);
  document.add_layer(std::move(base));

  patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_rgba(2, 2, 250, 40, 40, 255));
  clipped.set_clipped(true);
  document.add_layer(std::move(clipped));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  // The clipped member replaces the base color inside the group (Normal at
  // full strength); the ensemble then blends into the canvas as a unit with
  // the BASE's blend mode and opacity.
  const std::array<std::uint8_t, 3> group_rgb{250, 40, 40};
  const std::array<std::uint8_t, 3> backdrop_rgb{120, 200, 80};
  const auto expected =
      patchy::composite_blended_rgb(group_rgb, backdrop_rgb, patchy::BlendMode::Multiply, 0.5F, 1.0F);
  CHECK(flattened.pixel(1, 1)[0] == expected[0]);
  CHECK(flattened.pixel(1, 1)[1] == expected[1]);
  CHECK(flattened.pixel(1, 1)[2] == expected[2]);
}

void compositor_clip_base_effects_render_over_members() {
  // GitHub issue 41, COM-probed against Photoshop 2026 (docs/ps-compat.md
  // "Clipping masks"): a clipping base's Color Overlay draws OVER its clipped
  // members unless "Blend Clipped Layers as Group" is off while "Blend Interior
  // Effects as Group" is on, and an inside Stroke draws over them in every
  // combination. The base is a 12x12 square at (2, 2) with a 6x6 member in
  // its top-left corner.
  struct Probe {
    bool clipped_group;
    bool interior_group;
    std::array<int, 3> overlay_over_member;
  };
  const std::array<Probe, 4> probes{Probe{true, false, {127, 0, 128}}, Probe{true, true, {127, 0, 128}},
                                    Probe{false, false, {127, 0, 128}}, Probe{false, true, {255, 0, 0}}};
  const auto check_near = [](const patchy::PixelBuffer& flat, std::int32_t x, std::int32_t y,
                             std::array<int, 3> expected) {
    const auto* pixel = flat.pixel(x, y);
    CHECK(std::abs(static_cast<int>(pixel[0]) - expected[0]) <= 1);
    CHECK(std::abs(static_cast<int>(pixel[1]) - expected[1]) <= 1);
    CHECK(std::abs(static_cast<int>(pixel[2]) - expected[2]) <= 1);
  };
  const auto build = [](const Probe& probe, bool stroke_arm) {
    patchy::Document document(16, 16, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_rgb(16, 16, 255, 255, 255));
    patchy::Layer base(document.allocate_layer_id(), "Base",
                       stroke_arm ? solid_rgba(12, 12, 0, 0, 255, 255) : solid_rgba(12, 12, 255, 255, 255, 255));
    base.set_bounds(patchy::Rect{2, 2, 12, 12});
    if (stroke_arm) {
      patchy::LayerStroke stroke;
      stroke.enabled = true;
      stroke.blend_mode = patchy::BlendMode::Normal;
      stroke.color = patchy::RgbColor{0, 255, 0};
      stroke.opacity = 1.0F;
      stroke.size = 3.0F;
      stroke.position = patchy::LayerStrokePosition::Inside;
      base.layer_style().strokes.push_back(stroke);
    } else {
      patchy::LayerColorOverlay overlay;
      overlay.enabled = true;
      overlay.blend_mode = patchy::BlendMode::Normal;
      overlay.color = patchy::RgbColor{0, 0, 255};
      overlay.opacity = 0.5F;
      base.layer_style().color_overlays.push_back(overlay);
    }
    base.layer_style().blend_clipped_elements = probe.clipped_group;
    base.layer_style().blend_interior_elements = probe.interior_group;
    document.add_layer(std::move(base));
    patchy::Layer member(document.allocate_layer_id(), "Member", solid_rgba(6, 6, 255, 0, 0, 255));
    member.set_bounds(patchy::Rect{2, 2, 6, 6});
    member.set_clipped(true);
    document.add_layer(std::move(member));
    return patchy::Compositor{}.flatten_rgb8(document);
  };
  for (const auto& probe : probes) {
    const auto overlay = build(probe, false);
    check_near(overlay, 4, 4, probe.overlay_over_member);
    check_near(overlay, 10, 10, {127, 127, 255});  // the base alone: 50% blue over white
    check_near(overlay, 0, 0, {255, 255, 255});
    check_near(overlay, 15, 15, {255, 255, 255});

    const auto stroke = build(probe, true);
    check_near(stroke, 3, 3, {0, 255, 0});  // the inside stroke band covers the member
    check_near(stroke, 6, 6, {255, 0, 0});  // the member inside the band
    check_near(stroke, 9, 9, {0, 0, 255});  // the base inside the band
    check_near(stroke, 0, 0, {255, 255, 255});
  }
}

void compositor_clipped_adjustment_affects_base_only() {
  patchy::AdjustmentSettings warm;
  warm.kind = patchy::AdjustmentKind::ColorBalance;
  warm.color_balance = patchy::ColorBalanceAdjustment{50, 0, 0};

  const auto build_document = [&warm](bool clipped) {
    patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_rgb(8, 8, 100, 100, 100));
    patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(4, 4, 60, 200, 0, 255));
    base.set_bounds(patchy::Rect{2, 2, 4, 4});
    document.add_layer(std::move(base));
    patchy::Layer adjustment(document.allocate_layer_id(), "Warmth", patchy::LayerKind::Adjustment);
    adjustment.set_bounds(patchy::Rect::from_size(8, 8));
    patchy::configure_adjustment_layer(adjustment, warm);
    adjustment.set_clipped(clipped);
    document.add_layer(std::move(adjustment));
    return document;
  };

  const auto clipped_flat = patchy::Compositor{}.flatten_rgb8(build_document(true));
  // Midtones red +50 is a red gamma of 1.41 (Photoshop's Color Balance): 60 -> 91, 100 -> 131.
  CHECK(clipped_flat.pixel(4, 4)[0] == 91);   // base square adjusted
  CHECK(clipped_flat.pixel(4, 4)[1] == 200);
  CHECK(clipped_flat.pixel(0, 0)[0] == 100);   // backdrop untouched
  CHECK(clipped_flat.pixel(7, 7)[0] == 100);

  const auto unclipped_flat = patchy::Compositor{}.flatten_rgb8(build_document(false));
  CHECK(unclipped_flat.pixel(4, 4)[0] == 91);
  CHECK(unclipped_flat.pixel(0, 0)[0] == 131);  // backdrop adjusted too
}

void compositor_group_mask_attenuates_pass_through_children() {
  // A masked group stays pass-through: the mask attenuates each child's
  // contribution in place, so an interior adjustment still reaches the
  // backdrop below the group where (and only as much as) the mask reveals it.
  patchy::Document document(4, 1, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Backdrop", solid_rgb(4, 1, 100, 100, 100));

  patchy::AdjustmentSettings invert;
  invert.kind = patchy::AdjustmentKind::Invert;
  patchy::Layer adjustment(document.allocate_layer_id(), "Invert", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, invert);

  patchy::Layer group(document.allocate_layer_id(), "Masked Folder", patchy::LayerKind::Group);
  group.set_blend_mode(patchy::BlendMode::PassThrough);  // Photoshop's group default
  const auto group_id = group.id();
  group.add_child(std::move(adjustment));
  patchy::PixelBuffer mask_pixels(4, 1, patchy::PixelFormat::gray8());
  *mask_pixels.pixel(0, 0) = 255;
  *mask_pixels.pixel(1, 0) = 0;
  *mask_pixels.pixel(2, 0) = 128;
  *mask_pixels.pixel(3, 0) = 255;
  group.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 4, 1}, std::move(mask_pixels), 255, false});
  document.add_layer(std::move(group));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flattened.pixel(0, 0)[0] == 155);  // fully revealed: inverted backdrop
  CHECK(flattened.pixel(1, 0)[0] == 100);  // fully masked: backdrop untouched
  const auto half = flattened.pixel(2, 0)[0];
  CHECK(half > 120 && half < 135);  // half-strength adjustment
  CHECK(flattened.pixel(3, 0)[0] == 155);

  // A disabled group mask is a no-op.
  auto* folder = document.find_layer(group_id);
  CHECK(folder != nullptr);
  folder->mask()->disabled = true;
  const auto with_disabled = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(with_disabled.pixel(1, 0)[0] == 155);
}

void compositor_nested_group_masks_multiply() {
  patchy::Document document(2, 1, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Backdrop", solid_rgb(2, 1, 0, 0, 0));

  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  inner.set_blend_mode(patchy::BlendMode::PassThrough);
  inner.add_child(patchy::Layer(document.allocate_layer_id(), "White", solid_rgba(2, 1, 255, 255, 255, 255)));
  patchy::PixelBuffer inner_mask(2, 1, patchy::PixelFormat::gray8());
  inner_mask.clear(128);
  inner.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 2, 1}, std::move(inner_mask), 255, false});

  patchy::Layer outer(document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  outer.set_blend_mode(patchy::BlendMode::PassThrough);
  outer.add_child(std::move(inner));
  patchy::PixelBuffer outer_mask(2, 1, patchy::PixelFormat::gray8());
  *outer_mask.pixel(0, 0) = 255;
  *outer_mask.pixel(1, 0) = 64;
  outer.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 2, 1}, std::move(outer_mask), 255, false});
  document.add_layer(std::move(outer));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  // White over black through the mask chain: 128/255, then 128/255 * 64/255.
  const auto single = flattened.pixel(0, 0)[0];
  CHECK(single > 124 && single < 132);
  const auto stacked = flattened.pixel(1, 0)[0];
  CHECK(stacked > 28 && stacked < 36);
}

void compositor_clipping_run_edge_cases() {
  // (a) A clipped layer with nothing below renders unclipped.
  {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
    patchy::Layer orphan(document.allocate_layer_id(), "Orphan", solid_rgba(2, 2, 10, 130, 250, 255));
    orphan.set_clipped(true);
    document.add_layer(std::move(orphan));
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flattened.pixel(0, 0)[2] == 250);
  }
  // (b) A clipped layer above a group is limited to the group's content.
  {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
    patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
    group.add_child(patchy::Layer(document.allocate_layer_id(), "Inside", solid_rgba(1, 1, 255, 0, 0, 255)));
    document.add_layer(std::move(group));
    patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_rgba(2, 2, 10, 130, 250, 255));
    clipped.set_clipped(true);
    document.add_layer(std::move(clipped));
    std::vector<std::uint8_t> alpha;
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document, &alpha);
    CHECK(flattened.pixel(0, 0)[2] == 250);
    CHECK(alpha[0] == 255);
    CHECK(alpha[3] == 0);  // the member cannot expand the folder's coverage
  }
  // (c) A clipped layer above an adjustment layer renders unclipped.
  {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::ColorBalance;
    settings.color_balance = patchy::ColorBalanceAdjustment{50, 0, 0};
    patchy::Layer adjustment(document.allocate_layer_id(), "Adjust", patchy::LayerKind::Adjustment);
    adjustment.set_bounds(patchy::Rect::from_size(2, 2));
    patchy::configure_adjustment_layer(adjustment, settings);
    document.add_layer(std::move(adjustment));
    patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_rgba(2, 2, 10, 130, 250, 255));
    clipped.set_clipped(true);
    document.add_layer(std::move(clipped));
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flattened.pixel(0, 0)[2] == 250);
  }
  // (d) A hidden base hides every member; (e) a hidden member is skipped.
  {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_rgb(2, 2, 255, 255, 255));
    patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(2, 2, 200, 30, 30, 255));
    base.set_visible(false);
    document.add_layer(std::move(base));
    patchy::Layer member(document.allocate_layer_id(), "Member", solid_rgba(2, 2, 10, 130, 250, 255));
    member.set_clipped(true);
    document.add_layer(std::move(member));
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flattened.pixel(0, 0)[0] == 255);  // hidden base hides the whole group
  }
  {
    patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Base", solid_rgb(2, 2, 200, 30, 30));
    patchy::Layer hidden_member(document.allocate_layer_id(), "Hidden", solid_rgba(2, 2, 0, 255, 0, 255));
    hidden_member.set_clipped(true);
    hidden_member.set_visible(false);
    document.add_layer(std::move(hidden_member));
    patchy::Layer member(document.allocate_layer_id(), "Member", solid_rgba(2, 2, 10, 130, 250, 255));
    member.set_clipped(true);
    document.add_layer(std::move(member));
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flattened.pixel(0, 0)[2] == 250);  // visible member still applies over base
    CHECK(flattened.pixel(0, 0)[1] == 130);
  }
  // (f) A run inside a group's children behaves like a root run.
  {
    patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_rgb(8, 8, 255, 255, 255));
    patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
    patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(4, 4, 200, 30, 30, 255));
    base.set_bounds(patchy::Rect{2, 2, 4, 4});
    folder.add_child(std::move(base));
    patchy::Layer member(document.allocate_layer_id(), "Member", solid_rgba(8, 8, 10, 130, 250, 255));
    member.set_clipped(true);
    folder.add_child(std::move(member));
    document.add_layer(std::move(folder));
    const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flattened.pixel(4, 4)[2] == 250);
    CHECK(flattened.pixel(0, 0)[0] == 255);
  }
}

void compositor_clipping_is_thread_count_stable() {
  // Big enough (>= 4 Mpx, >= 2 strips) to engage the parallel strip renderer;
  // the clip run spans every strip boundary.
  patchy::Document document(2400, 2000, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(2400, 2000, 30, 60, 90));
  patchy::Layer base(document.allocate_layer_id(), "Base", solid_rgba(1200, 2000, 200, 180, 40, 255));
  base.set_bounds(patchy::Rect{600, 0, 1200, 2000});
  base.set_opacity(0.75F);
  document.add_layer(std::move(base));
  patchy::Layer member(document.allocate_layer_id(), "Member", solid_rgba(2400, 2000, 60, 200, 160, 255));
  member.set_clipped(true);
  member.set_blend_mode(patchy::BlendMode::Multiply);
  document.add_layer(std::move(member));

  // A faded pass-through group and a fractional-opacity Normal group also span
  // the strip boundaries, covering the group-opacity fade and isolated-merge
  // paths in the parity check.
  patchy::Layer faded(document.allocate_layer_id(), "Faded PT", patchy::LayerKind::Group);
  faded.set_blend_mode(patchy::BlendMode::PassThrough);
  faded.set_opacity(0.37F);
  patchy::Layer faded_child(document.allocate_layer_id(), "Faded Child",
                            solid_rgba(2000, 1600, 250, 60, 20, 200));
  faded_child.set_bounds(patchy::Rect{200, 200, 2000, 1600});
  faded.add_child(std::move(faded_child));
  document.add_layer(std::move(faded));
  patchy::Layer isolated(document.allocate_layer_id(), "Iso Normal", patchy::LayerKind::Group);
  isolated.set_blend_mode(patchy::BlendMode::Normal);
  isolated.set_opacity(0.6F);
  patchy::Layer isolated_child(document.allocate_layer_id(), "Iso Child",
                               solid_rgba(1000, 1800, 20, 200, 90, 255));
  isolated_child.set_bounds(patchy::Rect{1300, 100, 1000, 1800});
  isolated_child.set_blend_mode(patchy::BlendMode::Multiply);
  isolated.add_child(std::move(isolated_child));
  document.add_layer(std::move(isolated));

  const auto parallel = patchy::Compositor{}.flatten_rgb8(document);
#ifdef _WIN32
  _putenv_s("PATCHY_RENDER_SINGLE_THREADED", "1");
#else
  setenv("PATCHY_RENDER_SINGLE_THREADED", "1", 1);
#endif
  const auto sequential = patchy::Compositor{}.flatten_rgb8(document);
#ifdef _WIN32
  _putenv_s("PATCHY_RENDER_SINGLE_THREADED", "");
#else
  unsetenv("PATCHY_RENDER_SINGLE_THREADED");
#endif
  CHECK(parallel.width() == sequential.width());
  CHECK(parallel.height() == sequential.height());
  bool identical = true;
  for (std::int32_t y = 0; y < parallel.height() && identical; ++y) {
    identical = std::memcmp(parallel.pixel(0, y), sequential.pixel(0, y),
                            static_cast<std::size_t>(parallel.width()) * 3U) == 0;
  }
  CHECK(identical);
}

void psd_far_offcanvas_layer_keeps_true_origin() {
  // Layers may sit far outside the canvas and Photoshop composites the
  // off-canvas slice in place. The old reader clamped the origin into
  // [-canvas, 2*canvas] WITHOUT cropping the pixels, silently shifting such
  // content (stroke_from_photoshop.psd's 2155-tall frame layer at top -780 on
  // a 240-tall canvas rendered a slice 540 px off, and a resave would have
  // baked the shift in permanently).
  patchy::Document document(40, 30, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(40, 30, 255, 255, 255));
  patchy::PixelBuffer tall(20, 140, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 140; ++y) {
    for (std::int32_t x = 0; x < 20; ++x) {
      auto* px = tall.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(y);  // row marker
      px[1] = 10;
      px[2] = 20;
      px[3] = 255;
    }
  }
  patchy::Layer offcanvas(document.allocate_layer_id(), "Tall", std::move(tall));
  offcanvas.set_bounds(patchy::Rect{5, -100, 20, 140});
  document.add_layer(std::move(offcanvas));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 2);
  const auto& layer = read.layers()[1];
  CHECK(layer.bounds().x == 5);
  CHECK(layer.bounds().y == -100);
  const auto flattened = patchy::Compositor{}.flatten_rgb8(read);
  // Canvas row 0 shows the layer's row 100 (the old clamp showed row 30).
  CHECK(flattened.pixel(10, 0)[0] == 100);
  CHECK(flattened.pixel(10, 29)[0] == 129);
}

void psd_ipad_main_v04_preserves_folders_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);

  const auto document = patchy::psd::DocumentIo::read_file(path);
  CHECK(document.width() == 1024);
  CHECK(document.height() == 768);
  CHECK(document.layers().size() == 5);
  CHECK(document.layers()[0].name() == "BG");
  CHECK(document.layers()[2].name() == "Buttons");
  CHECK(document.layers()[4].name() == "RT Soft small");

  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&, const std::string&)> find_group =
      [&](const std::vector<patchy::Layer>& layers, const std::string& name) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      if (layer.kind() == patchy::LayerKind::Group && layer.name() == name) {
        return &layer;
      }
      if (const auto* found = find_group(layer.children(), name); found != nullptr) {
        return found;
      }
    }
    return nullptr;
  };

  const auto* bg = find_group(document.layers(), "BG");
  const auto* fire = find_group(document.layers(), "Fire");
  const auto* buttons = find_group(document.layers(), "Buttons");
  CHECK(bg != nullptr);
  CHECK(fire != nullptr);
  CHECK(buttons != nullptr);
  CHECK(bg->children().size() == 6);
  CHECK(fire->children().size() == 4);
  CHECK(buttons->children().size() == 14);
  CHECK(buttons->children().front().name() == "Add-on Quests");
  CHECK(buttons->children().back().name() == "Quit copy");
}

void psd_writer_preserves_layer_additional_blocks_and_long_names() {
  const std::string long_name = "Long Photoshop layer name " + std::string(280, 'X');
  const std::string text = "Editable text survives";
  const std::string engine_data =
      "/EngineData << /Editor << /Text (" + text +
      "\\r) >> /StyleRun << /StyleSheetData << /FontSize 42 /FillColor << /Type 1 /Values [ 1.0 1.0 1.0 1.0 ] "
      ">> >> >> >>";
  const auto text_payload =
      std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(engine_data.data()),
                                reinterpret_cast<const std::uint8_t*>(engine_data.data()) + engine_data.size());
  const std::vector<std::uint8_t> custom_payload{9, 8, 7, 6, 5};

  patchy::Document document(3, 2, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer(long_name, solid_rgba(3, 2, 20, 40, 60, 255));
  layer.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"zzzz", custom_payload});
  layer.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"TySh", text_payload});

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra_data = psd_first_layer_extra_data(bytes);
  const std::vector<std::uint8_t> custom_block_header{'8', 'B', 'I', 'M', 'z', 'z', 'z', 'z'};
  const auto custom_block =
      std::search(extra_data.begin(), extra_data.end(), custom_block_header.begin(), custom_block_header.end());
  CHECK(custom_block != extra_data.end());
  const auto custom_block_offset = static_cast<std::size_t>(custom_block - extra_data.begin());
  // The odd 5-byte payload gets the even-length envelope: declared length 6
  // with one zero pad byte inside it. Photoshop's layer-record walk advances by
  // the length rounded up to even, so an odd declared length would turn every
  // following block into "unknown data" there.
  CHECK(read_u32_be_at(extra_data, custom_block_offset + 8U) ==
        static_cast<std::uint32_t>(custom_payload.size() + 1U));
  CHECK(read_u32_be_at(extra_data, custom_block_offset + 8U) % 2U == 0U);
  CHECK(extra_data[custom_block_offset + 12U + custom_payload.size()] == 0U);
  const auto next_signature_offset = custom_block_offset + 12U + custom_payload.size() + 1U;
  CHECK(next_signature_offset + 4U <= extra_data.size());
  CHECK(extra_data[next_signature_offset] == static_cast<std::uint8_t>('8'));
  CHECK(extra_data[next_signature_offset + 1U] == static_cast<std::uint8_t>('B'));
  CHECK(extra_data[next_signature_offset + 2U] == static_cast<std::uint8_t>('I'));
  CHECK(extra_data[next_signature_offset + 3U] == static_cast<std::uint8_t>('M'));

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 1);
  CHECK(read.layers().front().name() == long_name);
  CHECK(read.layers().front().metadata().at(patchy::kLayerMetadataText) == text);
  CHECK(read.layers().front().metadata().at(patchy::kLayerMetadataTextSize) == "42");
  CHECK(read.layers().front().metadata().at(patchy::kLayerMetadataTextColor) == "#ffffff");
  CHECK(read.layers().front().metadata().at(patchy::kLayerMetadataTextSourceBlock) == "TySh");
  CHECK(read.layers().front().metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview");

  bool found_custom = false;
  bool found_text = false;
  bool found_unicode_name = false;
  // The read-back payload carries the envelope's pad byte (declared length 6).
  const std::vector<std::uint8_t> padded_custom_payload{9, 8, 7, 6, 5, 0};
  for (const auto& block : read.layers().front().unknown_psd_blocks()) {
    if (block.key == "zzzz" && block.payload == padded_custom_payload) {
      found_custom = true;
    }
    if (block.key == "TySh" && block.payload == text_payload) {
      found_text = true;
    }
    if (block.key == "luni") {
      found_unicode_name = true;
    }
  }
  CHECK(found_custom);
  CHECK(found_text);
  CHECK(found_unicode_name);

  const auto read_again = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(read));
  CHECK(read_again.layers().size() == 1);
  CHECK(read_again.layers().front().name() == long_name);
  CHECK(read_again.layers().front().metadata().at(patchy::kLayerMetadataText) == text);
}

// A Photoshop 6 era file carries an empty 'shpa' pattern list (8 zero bytes) on every layer
// record, folders included (GitHub issue 768). The key is understood data, and the block is
// written back byte for byte, once per layer, on every save.
void psd_shpa_layer_block_is_understood_and_round_trips() {
  CHECK(patchy::psd::is_understood_layer_block_key("shpa"));
  const std::vector<std::uint8_t> shpa(8, 0);

  patchy::Document document(2, 2, patchy::PixelFormat::rgb8());
  auto& pixel = document.add_pixel_layer("Layer 1", solid_rgba(2, 2, 20, 40, 60, 255));
  pixel.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"shpa", shpa});
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"shpa", shpa});
  patchy::Layer child(document.allocate_layer_id(), "Child", solid_rgba(2, 2, 180, 20, 20, 255));
  child.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"shpa", shpa});
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  const auto check_file = [&shpa](const std::vector<std::uint8_t>& bytes) {
    const auto names = psd_raw_layer_record_names(bytes);
    int records_with_block = 0;
    for (std::size_t index = 0; index < names.size(); ++index) {
      if (names[index] != "Layer 1" && names[index] != "Folder" && names[index] != "Child") {
        continue;
      }
      const auto payload = patchy::test::psd_layer_block_payload(
          patchy::test::psd_layer_extra_data(bytes, static_cast<std::int16_t>(index)), "shpa");
      CHECK(payload.has_value());
      CHECK(payload.has_value() && *payload == shpa);
      ++records_with_block;
    }
    CHECK(records_with_block == 3);
  };
  const auto check_layer = [&shpa](const patchy::Layer& layer) {
    int blocks = 0;
    for (const auto& block : layer.unknown_psd_blocks()) {
      if (block.key == "shpa") {
        CHECK(block.payload == shpa);
        ++blocks;
      }
    }
    CHECK(blocks == 1);
  };
  const auto check_document = [&check_layer](const patchy::Document& read) {
    CHECK(read.layers().size() == 2);
    if (read.layers().size() != 2) {
      return;
    }
    check_layer(read.layers()[0]);
    check_layer(read.layers()[1]);
    CHECK(read.layers()[1].kind() == patchy::LayerKind::Group);
    CHECK(read.layers()[1].children().size() == 1);
    if (read.layers()[1].children().size() == 1) {
      check_layer(read.layers()[1].children().front());
    }
  };

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check_file(bytes);
  const auto read = patchy::psd::DocumentIo::read(bytes);
  check_document(read);
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(read);
  check_file(resaved);
  check_document(patchy::psd::DocumentIo::read(resaved));
}

// Saves `bytes` as test-artifacts/psd-background/<name> for the Photoshop open check
// (scripts/dev/photoshop-open-check.ps1, docs/background-layer.md).
void save_background_psd_artifact(const char* name, const std::vector<std::uint8_t>& bytes) {
  const auto dir = std::filesystem::path("test-artifacts") / "psd-background";
  std::filesystem::create_directories(dir);
  std::ofstream out(dir / name, std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// GitHub issue 274: a bottom record with no transparency channel is Photoshop's Background.
// A Patchy-written one (an unlocked opaque bottom layer) comes back as the locked Background
// Photoshop shows, under its own name, and stays one through another round trip.
void psd_bottom_record_without_transparency_reads_as_background() {
  patchy::Document document(4, 3, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Paper", patchy::test::solid_rgb(4, 3, 240, 230, 220));
  document.add_pixel_layer("Paint", patchy::test::solid_rgba(4, 3, 10, 20, 30, 128));
  CHECK(patchy::background_layer(document.layers(), 4, 3) == nullptr);
  auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(reread.layers().size() == 2U);
  const auto* background = patchy::background_layer(std::as_const(reread).layers(), 4, 3);
  CHECK(background != nullptr);
  if (background == nullptr) {
    return;
  }
  CHECK(background->name() == "Paper");
  CHECK((patchy::layer_lock_flags(*background) & (patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels)) ==
        (patchy::kLayerLockPosition | patchy::kLayerLockTransparentPixels));
  CHECK(background->pixels().pixel(0, 0)[0] == 240);
  // And again: the Background stays one, the layer above stays ordinary.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(reread);
  save_background_psd_artifact("background-and-layer.psd", resaved);
  const auto again = patchy::psd::DocumentIo::read(resaved);
  CHECK(patchy::background_layer(again.layers(), 4, 3) != nullptr);
  CHECK(again.layers().back().name() == "Paint");
  CHECK(patchy::layer_lock_flags(again.layers().back()) == patchy::kLayerLockNone);
}

// The issue's sample, ag-psd's test/write/float-size/expected.psd (MIT; copied into
// local-test-fixtures/ag-psd/float-size with Photoshop 2026's flatten ps-flat.png): one
// 300x200 record without a transparency channel on a 2000x2000 canvas. Photoshop opens it as
// a full-canvas Background, white outside the record.
void psd_ag_psd_float_size_background_fills_the_canvas_if_available() {
  const auto path =
      patchy::test::local_fixtures_root() / "ag-psd" / "float-size" / "expected.psd";
  patchy::test::skip_unless_exists(path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  CHECK(document.width() == 2000 && document.height() == 2000);
  CHECK(document.layers().size() == 1U);
  const auto* background = patchy::background_layer(document.layers(), 2000, 2000);
  CHECK(background != nullptr);
  if (background == nullptr) {
    return;
  }
  CHECK(background->name() == "test");  // Photoshop shows "Background"; the record's name is kept
  // Photoshop's flatten: 20900 non-white pixels, all inside the record, and this byte sum.
  std::uint64_t sum = 0;
  std::size_t non_white = 0;
  const auto& pixels = background->pixels();
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const auto* px = pixels.pixel(x, y);
      sum += static_cast<std::uint64_t>(px[0]) + px[1] + px[2];
      if (px[0] != 255 || px[1] != 255 || px[2] != 255) {
        ++non_white;
        CHECK(x >= 1588 && x < 1888 && y >= 148 && y < 348);
      }
    }
  }
  CHECK(non_white == 20900U);
  CHECK(sum == 3053627952ULL);
  const auto composite = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(composite.pixel(0, 0)[0] == 255 && composite.pixel(1999, 1999)[2] == 255);
  CHECK(composite.pixel(1700, 250)[0] == 0 && composite.pixel(1700, 250)[1] == 173 &&
        composite.pixel(1700, 250)[2] == 226);
  // A save writes it back as Photoshop's Background (full canvas, no transparency channel).
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  save_background_psd_artifact("float-size-resave.psd", resaved);
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  CHECK(patchy::background_layer(reread.layers(), 2000, 2000) != nullptr);
}

void psd_fill_opacity_block_round_trips_and_omits_default() {
  patchy::Document document(1, 1, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer("Fill", solid_rgba(1, 1, 20, 40, 60, 255));
  layer.set_fill_opacity(37.0F / 100.0F);
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const std::array<std::uint8_t, 12> header{'8', 'B', 'I', 'M', 'i', 'O', 'p', 'a', 0, 0, 0, 4};
  const auto found = std::search(bytes.begin(), bytes.end(), header.begin(), header.end());
  CHECK(found != bytes.end());
  CHECK(*(found + 12) == 94U);

  auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 1U);
  CHECK(std::abs(read.layers().front().fill_opacity() - 94.0F / 255.0F) < 0.0001F);
  read.layers().front().set_fill_opacity(1.0F);
  const auto default_bytes = patchy::psd::DocumentIo::write_layered_rgb8(read);
  CHECK(std::search(default_bytes.begin(), default_bytes.end(), header.begin(), header.end()) ==
        default_bytes.end());
}

}  // namespace

std::vector<patchy::test::TestCase> psd_structure_tests() {
  return {
      {"psd_reader_tolerates_legacy_patchy_top_to_bottom_background_files",
       psd_reader_tolerates_legacy_patchy_top_to_bottom_background_files},
      {"psd_reader_preserves_layer_group_hierarchy", psd_reader_preserves_layer_group_hierarchy},
      {"psd_writer_round_trips_layer_groups", psd_writer_round_trips_layer_groups},
      {"psd_writer_saves_applied_layer_group_disclosure", psd_writer_saves_applied_layer_group_disclosure},
      {"psd_group_records_match_photoshop_fixtures", psd_group_records_match_photoshop_fixtures},
      {"psd_group_records_written_like_photoshop", psd_group_records_written_like_photoshop},
      {"psd_group_records_from_older_patchy_files_still_read", psd_group_records_from_older_patchy_files_still_read},
      {"psd_adjustment_records_match_photoshop_fixtures", psd_adjustment_records_match_photoshop_fixtures},
      {"psd_adjustment_records_written_like_photoshop", psd_adjustment_records_written_like_photoshop},
      {"psd_adjustment_records_from_older_patchy_files_still_read",
       psd_adjustment_records_from_older_patchy_files_still_read},
      {"psd_blending_ranges_round_trip_for_layers_and_group_records",
       psd_blending_ranges_round_trip_for_layers_and_group_records},
      {"psd_photoshop_blend_if_4b_fixture_round_trips_and_matches_render",
       psd_photoshop_blend_if_4b_fixture_round_trips_and_matches_render},
      {"psd_photoshop_channel_restrictions_fixture_matches_render",
       psd_photoshop_channel_restrictions_fixture_matches_render},
      {"psd_channel_restrictions_empty_payload_reads_unrestricted_if_available",
       psd_channel_restrictions_empty_payload_reads_unrestricted_if_available},
      {"psd_akiko_channel_restriction_imports_green_if_available",
       psd_akiko_channel_restriction_imports_green_if_available},
      {"psd_round_trips_clipping_flag", psd_round_trips_clipping_flag},
      {"psd_clipped_first_in_group_round_trips_and_renders_unclipped",
       psd_clipped_first_in_group_round_trips_and_renders_unclipped},
      {"psd_photoshop_clipping_fixture_matches_composite", psd_photoshop_clipping_fixture_matches_composite},
      {"compositor_clips_layer_to_base_alpha", compositor_clips_layer_to_base_alpha},
      {"compositor_clipped_layer_uses_own_blend_mode_and_opacity",
       compositor_clipped_layer_uses_own_blend_mode_and_opacity},
      {"compositor_clip_group_blends_with_base_mode_and_opacity",
       compositor_clip_group_blends_with_base_mode_and_opacity},
      {"compositor_clip_base_effects_render_over_members", compositor_clip_base_effects_render_over_members},
      {"compositor_clipped_adjustment_affects_base_only", compositor_clipped_adjustment_affects_base_only},
      {"compositor_group_mask_attenuates_pass_through_children",
       compositor_group_mask_attenuates_pass_through_children},
      {"compositor_nested_group_masks_multiply", compositor_nested_group_masks_multiply},
      {"compositor_clipping_run_edge_cases", compositor_clipping_run_edge_cases},
      {"compositor_clipping_is_thread_count_stable", compositor_clipping_is_thread_count_stable},
      {"psd_far_offcanvas_layer_keeps_true_origin", psd_far_offcanvas_layer_keeps_true_origin},
      {"psd_ipad_main_v04_preserves_folders_if_available", psd_ipad_main_v04_preserves_folders_if_available},
      {"psd_writer_preserves_layer_additional_blocks_and_long_names",
       psd_writer_preserves_layer_additional_blocks_and_long_names},
      {"psd_shpa_layer_block_is_understood_and_round_trips", psd_shpa_layer_block_is_understood_and_round_trips},
      {"psd_fill_opacity_block_round_trips_and_omits_default",
       psd_fill_opacity_block_round_trips_and_omits_default},
      {"psd_bottom_record_without_transparency_reads_as_background",
       psd_bottom_record_without_transparency_reads_as_background},
      {"psd_ag_psd_float_size_background_fills_the_canvas_if_available",
       psd_ag_psd_float_size_background_fills_the_canvas_if_available},
  };
}
