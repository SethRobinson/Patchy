#include <string_view>
#include "core/adjustment_deep.hpp"
#include "core/adjustment_layer.hpp"
#include "core/blend_math.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/grain.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pixel_depth.hpp"
#include "core/psd_source_colors.hpp"
#include "core/splitmix64.hpp"
#include "filters/filter_registry.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/document_flatten.hpp"
#include "formats/gif_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/ilbm_document_io.hpp"
#include "formats/pcx_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"
#include "render/compositor.hpp"
#include "render/native_adjustment_stack.hpp"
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
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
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
using patchy::test::psd_layer_block_payload;
using patchy::test::psd_layer_extra_data;
using patchy::test::psd_raw_layer_record_names;
using patchy::test::rgb_diff_metrics;
using patchy::test::solid_rgb;
using patchy::test::solid_rgb_document;
using patchy::test::solid_rgba;
using patchy::test::write_ascii4;
using patchy::test::write_pascal_padded;
using patchy::test::write_rgb8_bmp_artifact;
using patchy::test::write_test_layer_block;

patchy::LevelsRecord psd_levels_payload_record(std::span<const std::uint8_t> payload, int record_index) {
  patchy::psd::BigEndianReader reader(payload);
  CHECK(reader.read_u16() == 2);
  CHECK(record_index >= 0);
  CHECK(record_index < 29);
  reader.skip(static_cast<std::size_t>(record_index) * 10U);
  const auto black_input = static_cast<int>(reader.read_u16());
  const auto white_input = static_cast<int>(reader.read_u16());
  const auto black_output = static_cast<int>(reader.read_u16());
  const auto white_output = static_cast<int>(reader.read_u16());
  const auto gamma_percent = static_cast<int>(reader.read_u16());
  return patchy::LevelsRecord{black_input, white_input, gamma_percent, black_output, white_output};
}

std::vector<std::uint8_t> test_photoshop_levels_payload(const std::array<patchy::LevelsRecord, 4>& records) {
  patchy::psd::BigEndianWriter writer;
  writer.write_u16(2);
  for (int index = 0; index < 29; ++index) {
    const auto record = index < 4 ? records[static_cast<std::size_t>(index)] : patchy::LevelsRecord{};
    writer.write_u16(static_cast<std::uint16_t>(record.black_input));
    writer.write_u16(static_cast<std::uint16_t>(record.white_input));
    writer.write_u16(static_cast<std::uint16_t>(record.black_output));
    writer.write_u16(static_cast<std::uint16_t>(record.white_output));
    writer.write_u16(static_cast<std::uint16_t>(record.gamma_percent));
  }
  return writer.bytes();
}

std::vector<std::uint8_t> single_adjustment_layer_psd(
    const std::vector<std::pair<std::array<char, 4>, std::vector<std::uint8_t>>>& blocks,
    std::uint16_t mode = patchy::psd::kColorModeRgb) {
  patchy::psd::BigEndianWriter layer_extra;
  layer_extra.write_u32(0);
  layer_extra.write_u32(0);
  write_pascal_padded(layer_extra, "Levels", 4);
  for (const auto& [key, payload] : blocks) {
    char key_string[5] = {key[0], key[1], key[2], key[3], '\0'};
    write_test_layer_block(layer_extra, key_string, payload);
  }

  patchy::psd::BigEndianWriter layer_info;
  layer_info.write_u16(1);
  layer_info.write_u32(0);
  layer_info.write_u32(0);
  layer_info.write_u32(1);
  layer_info.write_u32(1);
  layer_info.write_u16(0);
  write_ascii4(layer_info, "8BIM");
  write_ascii4(layer_info, "norm");
  layer_info.write_u8(255);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u32(static_cast<std::uint32_t>(layer_extra.bytes().size()));
  layer_info.write_bytes(layer_extra.bytes());
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  patchy::psd::BigEndianWriter layer_mask;
  layer_mask.write_u32(static_cast<std::uint32_t>(layer_info.bytes().size()));
  layer_mask.write_bytes(layer_info.bytes());
  layer_mask.write_u32(0);

  patchy::psd::BigEndianWriter writer;
  const auto channels = static_cast<std::uint16_t>(mode == patchy::psd::kColorModeCmyk ? 4 :
      mode == patchy::psd::kColorModeGrayscale ? 1 : 3);
  patchy::psd::write_header(writer, patchy::psd::Header{false, channels, 1, 1, 8, mode});
  writer.write_u32(0);
  writer.write_u32(0);
  writer.write_u32(static_cast<std::uint32_t>(layer_mask.bytes().size()));
  writer.write_bytes(layer_mask.bytes());
  writer.write_u16(0);
  const std::array<std::uint8_t, 4> components{0, 200, 0, 255};
  writer.write_bytes(std::span(components).first(channels));
  return writer.bytes();
}

void curves_control_points_normalize_and_build_composed_luts() {
  const auto normalized = patchy::normalized_curve_control_points(
      {{255, 260}, {64, 20}, {64, 45}, {-8, 12}, {128, 190}});
  const patchy::CurveControlPoints expected{{0, 12}, {64, 45}, {128, 190}, {255, 255}};
  CHECK(normalized == expected);

  const auto identity = patchy::build_curve_lut({{0, 0}, {128, 128}, {255, 255}});
  for (std::size_t value = 0; value < identity.size(); ++value) {
    CHECK(identity[value] == value);
  }
  const auto endpoint_clamped = patchy::build_curve_lut({{16, 9}, {240, 246}});
  for (std::size_t value = 0; value <= 16U; ++value) {
    CHECK(endpoint_clamped[value] == 9U);
  }
  for (std::size_t value = 240U; value < 256U; ++value) {
    CHECK(endpoint_clamped[value] == 246U);
  }

  patchy::CurvesAdjustment curves;
  curves.rgb = {{0, 8}, {64, 35}, {128, 190}, {255, 245}};
  curves.red = {{0, 20}, {255, 230}};
  curves.green = {{0, 0}, {96, 120}, {255, 255}};
  curves.blue = {{0, 255}, {255, 0}};
  const auto master = patchy::build_curve_lut(curves.rgb);
  const auto red = patchy::build_curve_lut(curves.red);
  const auto green = patchy::build_curve_lut(curves.green);
  const auto blue = patchy::build_curve_lut(curves.blue);
  const auto composed = patchy::build_curves_lut(curves);
  for (std::size_t value = 0; value < 256U; ++value) {
    CHECK(composed.red[value] == master[red[value]]);
    CHECK(composed.green[value] == master[green[value]]);
    CHECK(composed.blue[value] == master[blue[value]]);
  }

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Curves;
  settings.curves.rgb = {{0, 0}, {32, 32}, {128, 128}, {255, 255}};
  CHECK(!patchy::adjustment_has_effect(settings));
  settings.curves.red = {{0, 0}, {128, 160}, {255, 255}};
  CHECK(patchy::adjustment_has_effect(settings));
  const auto adjusted = patchy::apply_adjustment_to_color({128, 128, 128}, settings);
  CHECK(adjusted.red == patchy::build_curves_lut(settings.curves).red[128]);
  settings.curves = {};
  const auto identity_after_settings_change = patchy::apply_adjustment_to_color({128, 128, 128}, settings);
  CHECK(identity_after_settings_change.red == 128U);
  CHECK(identity_after_settings_change.green == 128U);
  CHECK(identity_after_settings_change.blue == 128U);
}

void curves_lut_matches_photoshop_2026_calibration() {
  // Captured by applying each curve to an exact 0..255 RGB ramp in Photoshop
  // 2026 and exporting an uncompressed 24-bit BMP. These hashes pin every LUT
  // byte, including spline boundary behavior, rounding and channel order.
  const auto hash_lut = [](const std::array<std::uint8_t, 256>& lut) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const auto value : lut) {
      hash ^= value;
      hash *= 1099511628211ULL;
    }
    return hash;
  };
  const auto check_curve = [&hash_lut](const char* name, const patchy::CurveControlPoints& points,
                                      std::uint64_t expected) {
    const auto hash = hash_lut(patchy::build_curve_lut(points));
    if (hash != expected) {
      std::cout << "Photoshop Curves LUT hash for " << name << ": 0x" << std::hex << hash << std::dec
                << "\n";
    }
    CHECK(hash == expected);
  };

  check_curve("identity", {{0, 0}, {255, 255}}, 0x16d173bdfcdae583ULL);
  check_curve("invert", {{0, 255}, {255, 0}}, 0x7ec50c4b6e7dc283ULL);
  check_curve("legacy", {{0, 0}, {128, 220}, {255, 255}}, 0x011a874190be8f3aULL);
  check_curve("asymmetric", {{0, 0}, {64, 30}, {128, 200}, {200, 180}, {255, 255}},
              0x6bf59b8d1add82b7ULL);
  check_curve("nonuniform", {{0, 0}, {17, 64}, {91, 80}, {173, 230}, {255, 255}},
              0x25b500895b388a20ULL);
  check_curve("plateau", {{0, 0}, {64, 64}, {128, 64}, {192, 192}, {255, 255}},
              0x7eff683aa1d494ebULL);
  check_curve("tight", {{0, 0}, {127, 0}, {128, 255}, {255, 255}}, 0xe8c09cd965f43303ULL);
  check_curve("moved endpoints", {{16, 0}, {128, 160}, {240, 255}}, 0x2c49d26da6d1523eULL);
  check_curve("alternating 16",
              {{0, 0},     {17, 48},   {34, 20},   {51, 92},   {68, 55},   {85, 140},
               {102, 80},  {119, 180}, {136, 110}, {153, 215}, {170, 135}, {187, 235},
               {204, 170}, {221, 248}, {238, 205}, {255, 255}},
              0x12dd8b9c1d5dc5b8ULL);

  patchy::CurvesAdjustment combined;
  combined.rgb = {{0, 8}, {64, 35}, {128, 190}, {255, 245}};
  combined.red = {{0, 20}, {80, 45}, {160, 225}, {255, 230}};
  const auto combined_lut = patchy::build_curves_lut(combined);
  CHECK(hash_lut(combined_lut.red) == 0xe19b4c2c6f440cb5ULL);
}

void curves_eyedroppers_rebuild_neutral_component_curves() {
  patchy::CurvesEyedropperSamples samples;
  samples.black = patchy::RgbColor{20, 30, 40};
  samples.gray = patchy::RgbColor{100, 110, 120};
  samples.white = patchy::RgbColor{220, 230, 240};
  const auto curves = patchy::curves_adjustment_from_eyedropper_samples(samples);
  CHECK(curves.rgb == patchy::CurveControlPoints({{0, 0}, {255, 255}}));
  CHECK(curves.red == patchy::CurveControlPoints({{20, 0}, {100, 128}, {220, 255}}));
  CHECK(curves.green == patchy::CurveControlPoints({{30, 0}, {110, 128}, {230, 255}}));
  CHECK(curves.blue == patchy::CurveControlPoints({{40, 0}, {120, 128}, {240, 255}}));

  const auto lut = patchy::build_curves_lut(curves);
  CHECK(lut.red[20] == 0U);
  CHECK(lut.green[30] == 0U);
  CHECK(lut.blue[40] == 0U);
  CHECK(lut.red[100] == 128U);
  CHECK(lut.green[110] == 128U);
  CHECK(lut.blue[120] == 128U);
  CHECK(lut.red[220] == 255U);
  CHECK(lut.green[230] == 255U);
  CHECK(lut.blue[240] == 255U);

  patchy::CurvesEyedropperSamples degenerate;
  degenerate.black = patchy::RgbColor{255, 255, 255};
  degenerate.white = patchy::RgbColor{0, 0, 0};
  const auto bounded = patchy::curves_adjustment_from_eyedropper_samples(degenerate);
  for (const auto channel : {patchy::CurvesChannel::Red, patchy::CurvesChannel::Green,
                             patchy::CurvesChannel::Blue}) {
    const auto& points = patchy::curve_points_for_channel(bounded, channel);
    CHECK(points.size() == 2U);
    CHECK(points[0].input < points[1].input);
  }
}

void acv_v4_reads_photoshop_rgb_order_and_writes_canonical_bytes() {
  patchy::CurvesAdjustment expected;
  expected.rgb = {{0, 0}, {64, 48}, {255, 255}};
  expected.red = {{0, 12}, {127, 160}, {255, 240}};
  expected.green = {{0, 0}, {255, 255}};
  expected.blue = {{0, 255}, {255, 0}};

  patchy::psd::BigEndianWriter photoshop;
  photoshop.write_u16(4);  // counted ACV version
  photoshop.write_u16(5);  // Photoshop RGB: master, R, G, B, reserved identity
  const auto add_curve = [&photoshop](const patchy::CurveControlPoints& points) {
    photoshop.write_u16(static_cast<std::uint16_t>(points.size()));
    for (const auto& point : points) {
      photoshop.write_u16(static_cast<std::uint16_t>(point.output));
      photoshop.write_u16(static_cast<std::uint16_t>(point.input));
    }
  };
  add_curve(expected.rgb);
  add_curve(expected.red);
  add_curve(expected.green);
  add_curve(expected.blue);
  add_curve({{0, 0}, {255, 255}});

  CHECK(patchy::acv::read(photoshop.bytes()) == expected);
  CHECK(patchy::acv::write(expected) == photoshop.bytes());

  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/curves-roundtrip.acv";
  patchy::acv::write_file(path, expected);
  CHECK(patchy::acv::read_file(path) == expected);

  // Valid single-master presets apply identity to unspecified RGB channels.
  patchy::psd::BigEndianWriter master_only;
  master_only.write_u16(4);
  master_only.write_u16(1);
  master_only.write_u16(3);
  master_only.write_u16(0);
  master_only.write_u16(0);
  master_only.write_u16(190);
  master_only.write_u16(128);
  master_only.write_u16(255);
  master_only.write_u16(255);
  patchy::CurvesAdjustment master_expected;
  master_expected.rgb = {{0, 0}, {128, 190}, {255, 255}};
  CHECK(patchy::acv::read(master_only.bytes()) == master_expected);
}

void acv_v1_reads_photoshop_bitmap_and_indexed_extension() {
  const auto add_curve = [](patchy::psd::BigEndianWriter& writer,
                            const patchy::CurveControlPoints& points) {
    writer.write_u16(static_cast<std::uint16_t>(points.size()));
    for (const auto& point : points) {
      writer.write_u16(static_cast<std::uint16_t>(point.output));
      writer.write_u16(static_cast<std::uint16_t>(point.input));
    }
  };

  // Photoshop 2026 native `curv` bodies use a BE u32 bitmap. The indexed
  // extension repeats the channels and is authoritative.
  patchy::psd::BigEndianWriter current;
  current.write_u16(1);
  current.write_u32(0x0000000bU);  // Composite, Red, Blue.
  add_curve(current, {{0, 0}, {128, 180}, {255, 255}});
  add_curve(current, {{0, 10}, {255, 245}});
  add_curve(current, {{0, 250}, {255, 5}});
  current.write_bytes(std::array<std::uint8_t, 4>{'C', 'r', 'v', ' '});
  current.write_u16(4);
  current.write_u32(4);
  current.write_u16(0);
  add_curve(current, {{0, 0}, {128, 190}, {255, 255}});
  current.write_u16(1);
  add_curve(current, {{0, 12}, {255, 240}});
  current.write_u16(2);
  add_curve(current, {{0, 4}, {96, 120}, {255, 251}});
  current.write_u16(3);
  add_curve(current, {{0, 255}, {255, 0}});

  patchy::CurvesAdjustment current_expected;
  current_expected.rgb = {{0, 0}, {128, 190}, {255, 255}};
  current_expected.red = {{0, 12}, {255, 240}};
  current_expected.green = {{0, 4}, {96, 120}, {255, 251}};
  current_expected.blue = {{0, 255}, {255, 0}};
  CHECK(patchy::acv::read(current.bytes()) == current_expected);

  // Adobe's published ACV table documents a legacy u16 bitmap. Missing
  // component records remain identity.
  patchy::psd::BigEndianWriter legacy;
  legacy.write_u16(1);
  legacy.write_u16(0x0005U);  // Composite and Green.
  add_curve(legacy, {{0, 0}, {128, 175}, {255, 255}});
  add_curve(legacy, {{0, 3}, {255, 252}});
  patchy::CurvesAdjustment legacy_expected;
  legacy_expected.rgb = {{0, 0}, {128, 175}, {255, 255}};
  legacy_expected.green = {{0, 3}, {255, 252}};
  CHECK(patchy::acv::read(legacy.bytes()) == legacy_expected);

  // The high word is part of Photoshop's u32 bitmap, not a legacy u16 bitmap.
  // Channel 18 is validated and ignored by Patchy's RGB-only model.
  patchy::psd::BigEndianWriter high_channel;
  high_channel.write_u16(1);
  high_channel.write_u32(0x00040001U);  // Composite and channel 18.
  add_curve(high_channel, {{0, 7}, {255, 248}});
  add_curve(high_channel, {{0, 30}, {255, 220}});
  patchy::CurvesAdjustment high_channel_expected;
  high_channel_expected.rgb = {{0, 7}, {255, 248}};
  CHECK(patchy::acv::read(high_channel.bytes()) == high_channel_expected);

  // A zero bitmap is valid when all curves live in the indexed extension.
  patchy::psd::BigEndianWriter extension_only;
  extension_only.write_u16(1);
  extension_only.write_u32(0);
  extension_only.write_bytes(std::array<std::uint8_t, 4>{'C', 'r', 'v', ' '});
  extension_only.write_u16(4);
  extension_only.write_u32(1);
  extension_only.write_u16(0);
  add_curve(extension_only, {{0, 8}, {255, 247}});
  patchy::CurvesAdjustment extension_expected;
  extension_expected.rgb = {{0, 8}, {255, 247}};
  CHECK(patchy::acv::read(extension_only.bytes()) == extension_expected);

  // Exact bodies captured from Photoshop 2026 native `curv` blocks after
  // removing the PSD-only one-byte prefix. They pin the current u32 bitmap,
  // repeated indexed records, output/input order, zero-count identity, and
  // body padding.
  const std::vector<std::uint8_t> photoshop_identity{
      0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 'C',  'r',  'v',  ' ',  0x00, 0x04, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(patchy::acv::read(photoshop_identity) == patchy::CurvesAdjustment{});

  const std::vector<std::uint8_t> photoshop_rich{
      0x00, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x04, 0x00, 0x08, 0x00, 0x00, 0x00, 0x23,
      0x00, 0x40, 0x00, 0xbe, 0x00, 0x80, 0x00, 0xf5, 0x00, 0xff, 0x00, 0x04, 0x00, 0x14,
      0x00, 0x00, 0x00, 0x2d, 0x00, 0x50, 0x00, 0xe1, 0x00, 0xa0, 0x00, 0xe6, 0x00, 0xff,
      0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x78, 0x00, 0x60, 0x00, 0xee, 0x00, 0xdc,
      0x00, 0xfa, 0x00, 0xff, 0x00, 0x03, 0x00, 0xfa, 0x00, 0x00, 0x00, 0xa0, 0x00, 0x70,
      0x00, 0x05, 0x00, 0xff, 'C',  'r',  'v',  ' ',  0x00, 0x04, 0x00, 0x00, 0x00, 0x04,
      0x00, 0x00, 0x00, 0x04, 0x00, 0x08, 0x00, 0x00, 0x00, 0x23, 0x00, 0x40, 0x00, 0xbe,
      0x00, 0x80, 0x00, 0xf5, 0x00, 0xff, 0x00, 0x01, 0x00, 0x04, 0x00, 0x14, 0x00, 0x00,
      0x00, 0x2d, 0x00, 0x50, 0x00, 0xe1, 0x00, 0xa0, 0x00, 0xe6, 0x00, 0xff, 0x00, 0x02,
      0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x78, 0x00, 0x60, 0x00, 0xee, 0x00, 0xdc,
      0x00, 0xfa, 0x00, 0xff, 0x00, 0x03, 0x00, 0x03, 0x00, 0xfa, 0x00, 0x00, 0x00, 0xa0,
      0x00, 0x70, 0x00, 0x05, 0x00, 0xff, 0x00, 0x00, 0x00};
  patchy::CurvesAdjustment photoshop_rich_expected;
  photoshop_rich_expected.rgb = {{0, 8}, {64, 35}, {128, 190}, {255, 245}};
  photoshop_rich_expected.red = {{0, 20}, {80, 45}, {160, 225}, {255, 230}};
  photoshop_rich_expected.green = {{0, 4}, {96, 120}, {220, 238}, {255, 250}};
  photoshop_rich_expected.blue = {{0, 250}, {112, 160}, {255, 5}};
  CHECK(patchy::acv::read(photoshop_rich) == photoshop_rich_expected);
}

void acv_rejects_malformed_data_and_invalid_models() {
  const auto read_throws = [](std::span<const std::uint8_t> bytes) {
    try {
      (void)patchy::acv::read(bytes);
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };

  CHECK(read_throws({}));
  CHECK(read_throws(std::array<std::uint8_t, 2>{0, 3}));
  CHECK(read_throws(std::array<std::uint8_t, 4>{0, 4, 0, 0}));
  CHECK(read_throws(std::array<std::uint8_t, 4>{0, 4, 0, 20}));

  patchy::psd::BigEndianWriter bad_point_count;
  bad_point_count.write_u16(4);
  bad_point_count.write_u16(1);
  bad_point_count.write_u16(1);
  bad_point_count.write_u16(0);
  bad_point_count.write_u16(0);
  CHECK(read_throws(bad_point_count.bytes()));

  patchy::psd::BigEndianWriter out_of_range;
  out_of_range.write_u16(4);
  out_of_range.write_u16(1);
  out_of_range.write_u16(2);
  out_of_range.write_u16(0);
  out_of_range.write_u16(0);
  out_of_range.write_u16(256);
  out_of_range.write_u16(255);
  CHECK(read_throws(out_of_range.bytes()));

  patchy::psd::BigEndianWriter duplicate_input;
  duplicate_input.write_u16(4);
  duplicate_input.write_u16(1);
  duplicate_input.write_u16(2);
  duplicate_input.write_u16(0);
  duplicate_input.write_u16(64);
  duplicate_input.write_u16(255);
  duplicate_input.write_u16(64);
  CHECK(read_throws(duplicate_input.bytes()));

  auto trailing = patchy::acv::write(patchy::CurvesAdjustment{});
  trailing.push_back(1);
  CHECK(read_throws(trailing));

  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path oversized_path = "test-artifacts/curves-oversized.acv";
  {
    std::ofstream file(oversized_path, std::ios::binary);
    const std::vector<char> oversized_bytes(4097, 0);
    file.write(oversized_bytes.data(), static_cast<std::streamsize>(oversized_bytes.size()));
    CHECK(static_cast<bool>(file));
  }
  bool oversized_file_threw = false;
  try {
    (void)patchy::acv::read_file(oversized_path);
  } catch (const std::runtime_error&) {
    oversized_file_threw = true;
  }
  CHECK(oversized_file_threw);

  patchy::CurvesAdjustment invalid;
  invalid.red = {{0, 0}};
  bool write_threw = false;
  try {
    (void)patchy::acv::write(invalid);
  } catch (const std::runtime_error&) {
    write_threw = true;
  }
  CHECK(write_threw);

  invalid = {};
  invalid.blue = {{0, 0}, {0, 255}};
  write_threw = false;
  try {
    (void)patchy::acv::write(invalid);
  } catch (const std::runtime_error&) {
    write_threw = true;
  }
  CHECK(write_threw);
}

void curves_lut_export_targets_match_reference_and_preserve_alpha() {
  patchy::Document document(4, 1, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(4, 1, patchy::PixelFormat::rgba8());
  constexpr std::array<patchy::RgbColor, 4> kColors{{{12, 34, 56}, {64, 96, 128}, {127, 128, 129}, {230, 180, 90}}};
  constexpr std::array<std::uint8_t, 4> kAlpha{{0, 64, 128, 255}};
  for (std::int32_t x = 0; x < 4; ++x) {
    auto* pixel = pixels.pixel(x, 0);
    const auto& color = kColors[static_cast<std::size_t>(x)];
    pixel[0] = color.red;
    pixel[1] = color.green;
    pixel[2] = color.blue;
    pixel[3] = kAlpha[static_cast<std::size_t>(x)];
  }
  document.add_pixel_layer("Source", std::move(pixels));
  const auto unadjusted_rgba = patchy::flatten_document_rgba8(document);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Curves;
  settings.curves.rgb = {{0, 8}, {64, 35}, {128, 190}, {255, 245}};
  settings.curves.red = {{0, 20}, {80, 45}, {160, 225}, {255, 230}};
  settings.curves.green = {{0, 0}, {96, 120}, {255, 255}};
  settings.curves.blue = {{0, 255}, {255, 0}};
  constexpr float kAmount = 0.625F;
  patchy::Layer adjustment(document.allocate_layer_id(), "Curves", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  adjustment.set_opacity(kAmount);
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto lut = patchy::build_curves_lut(settings.curves);
  const auto rgba_flattened = patchy::flatten_document_rgba8(document);
  for (std::int32_t x = 0; x < 4; ++x) {
    const auto* before = unadjusted_rgba.pixel(x, 0);
    const auto* after = rgba_flattened.pixel(x, 0);
    CHECK(after[3] == before[3]);
    if (before[3] == 0) {
      CHECK(after[0] == before[0]);
      CHECK(after[1] == before[1]);
      CHECK(after[2] == before[2]);
      continue;
    }
    CHECK(after[0] == patchy::clamp_byte(static_cast<float>(lut.red[before[0]]) * kAmount +
                                         static_cast<float>(before[0]) * (1.0F - kAmount)));
    CHECK(after[1] == patchy::clamp_byte(static_cast<float>(lut.green[before[1]]) * kAmount +
                                         static_cast<float>(before[1]) * (1.0F - kAmount)));
    CHECK(after[2] == patchy::clamp_byte(static_cast<float>(lut.blue[before[2]]) * kAmount +
                                         static_cast<float>(before[2]) * (1.0F - kAmount)));
  }

  const auto rgba_bytes = patchy::bmp::DocumentIo::write(
      document,
      patchy::bmp::WriteOptions{patchy::bmp::BmpEncoding::Rgba32, patchy::bmp::BmpPaletteMode::Exact, true});
  const auto rgba_read = patchy::bmp::DocumentIo::read(rgba_bytes);
  const auto rgba_read_data = rgba_read.layers().front().pixels().data();
  const auto rgba_flattened_data = rgba_flattened.data();
  CHECK(rgba_read_data.size() == rgba_flattened_data.size());
  CHECK(std::equal(rgba_read_data.begin(), rgba_read_data.end(), rgba_flattened_data.begin()));

  const auto rgb_bytes = patchy::bmp::DocumentIo::write(
      document,
      patchy::bmp::WriteOptions{patchy::bmp::BmpEncoding::Rgb24, patchy::bmp::BmpPaletteMode::Exact, true});
  const auto rgb_read = patchy::bmp::DocumentIo::read(rgb_bytes);
  const auto& rgb_pixels = rgb_read.layers().front().pixels();
  for (std::int32_t x = 0; x < 4; ++x) {
    const auto& color = kColors[static_cast<std::size_t>(x)];
    const std::array<std::uint8_t, 3> source{color.red, color.green, color.blue};
    const std::array<std::uint8_t, 3> white{255, 255, 255};
    const auto on_white = patchy::composite_blended_rgb(
        source, white, patchy::BlendMode::Normal,
        static_cast<float>(kAlpha[static_cast<std::size_t>(x)]) / 255.0F, 1.0F);
    const auto* actual = rgb_pixels.pixel(x, 0);
    CHECK(actual[0] == patchy::clamp_byte(static_cast<float>(lut.red[on_white[0]]) * kAmount +
                                          static_cast<float>(on_white[0]) * (1.0F - kAmount)));
    CHECK(actual[1] == patchy::clamp_byte(static_cast<float>(lut.green[on_white[1]]) * kAmount +
                                          static_cast<float>(on_white[1]) * (1.0F - kAmount)));
    CHECK(actual[2] == patchy::clamp_byte(static_cast<float>(lut.blue[on_white[2]]) * kAmount +
                                          static_cast<float>(on_white[2]) * (1.0F - kAmount)));
  }
}

void curves_metadata_prefers_rich_points_and_keeps_legacy_fallback() {
  patchy::Layer legacy(1, "Legacy Curves", patchy::LayerKind::Adjustment);
  legacy.metadata()[patchy::kLayerMetadataAdjustmentType] = "curves";
  legacy.metadata()[patchy::kLayerMetadataAdjustmentCurvesShadowOutput] = "14";
  legacy.metadata()[patchy::kLayerMetadataAdjustmentCurvesMidtoneOutput] = "171";
  legacy.metadata()[patchy::kLayerMetadataAdjustmentCurvesHighlightOutput] = "241";
  const auto legacy_settings = patchy::adjustment_settings_from_layer(legacy);
  CHECK(legacy_settings.has_value());
  CHECK(legacy_settings->curves.rgb ==
        patchy::CurveControlPoints({{0, 14}, {128, 171}, {255, 241}}));
  CHECK(legacy_settings->curves.red == patchy::CurveControlPoints({{0, 0}, {255, 255}}));

  patchy::AdjustmentSettings rich;
  rich.kind = patchy::AdjustmentKind::Curves;
  rich.curves.rgb = {{9, 9}, {72, 44}, {128, 188}, {247, 247}};
  rich.curves.red = {{4, 0}, {110, 148}, {250, 255}};
  rich.curves.green = {{8, 4}, {246, 251}};
  rich.curves.blue = {{6, 18}, {180, 160}, {244, 238}};
  patchy::Layer layer(2, "Rich Curves", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, rich);
  const auto round_tripped = patchy::adjustment_settings_from_layer(std::as_const(layer));
  CHECK(round_tripped.has_value());
  CHECK(round_tripped->curves == rich.curves);
  const auto master = patchy::build_curve_lut(rich.curves.rgb);
  const auto& metadata = std::as_const(layer).metadata();
  CHECK(metadata.at(patchy::kLayerMetadataAdjustmentCurvesShadowOutput) == std::to_string(master[0]));
  CHECK(metadata.at(patchy::kLayerMetadataAdjustmentCurvesMidtoneOutput) == std::to_string(master[128]));
  CHECK(metadata.at(patchy::kLayerMetadataAdjustmentCurvesHighlightOutput) == std::to_string(master[255]));
  CHECK(metadata.at(patchy::kLayerMetadataAdjustmentCurvesRgbPoints) == "9:9;72:44;128:188;247:247");
}

std::vector<std::uint8_t> test_patchy_curves_plad_payload(const patchy::CurvesAdjustment& curves,
                                                          bool include_rich_tail) {
  patchy::psd::BigEndianWriter writer;
  writer.write_bytes(std::array<std::uint8_t, 4>{'P', 'L', 'A', 'D'});
  writer.write_u16(4);
  writer.write_u8(1);  // Curves.
  const auto write_i32 = [&writer](int value) { writer.write_u32(static_cast<std::uint32_t>(value)); };
  for (int channel = 0; channel < 4; ++channel) {
    write_i32(0);
    write_i32(255);
    write_i32(100);
    write_i32(0);
    write_i32(255);
  }
  write_i32(0);  // Levels channel.
  const auto composite = patchy::build_curve_lut(curves.rgb);
  write_i32(composite[0]);
  write_i32(composite[128]);
  write_i32(composite[255]);
  for (int unused_adjustment_value = 0; unused_adjustment_value < 6; ++unused_adjustment_value) {
    write_i32(0);
  }
  write_i32(0);   // Hue/Saturation colorize disabled.
  write_i32(0);   // Colorize hue.
  write_i32(25);  // Colorize saturation default.
  write_i32(0);   // Colorize lightness.

  if (include_rich_tail) {
    patchy::psd::BigEndianWriter extension;
    extension.write_u16(1);
    extension.write_u16(4);
    constexpr std::array channels{patchy::CurvesChannel::Rgb, patchy::CurvesChannel::Red,
                                  patchy::CurvesChannel::Green, patchy::CurvesChannel::Blue};
    for (std::size_t channel_index = 0; channel_index < channels.size(); ++channel_index) {
      const auto points =
          patchy::normalized_curve_control_points(patchy::curve_points_for_channel(curves, channels[channel_index]));
      extension.write_u8(static_cast<std::uint8_t>(channel_index));
      extension.write_u8(0);
      extension.write_u16(static_cast<std::uint16_t>(points.size()));
      for (const auto& point : points) {
        extension.write_u16(static_cast<std::uint16_t>(point.input));
        extension.write_u16(static_cast<std::uint16_t>(point.output));
      }
    }
    writer.write_bytes(std::array<std::uint8_t, 4>{'C', 'R', 'V', '2'});
    writer.write_u32(static_cast<std::uint32_t>(extension.bytes().size()));
    writer.write_bytes(extension.bytes());
  }
  return writer.bytes();
}

// Legacy plAD v4 payload for the non-Curves kinds (never written since 2026-07;
// synthesized here to pin the read path): 'PLAD', u16 version 4, kind byte,
// four levels records, levels channel, legacy composite curve outputs,
// hue/sat/lightness, color balance, and the trailing colorize extension.
std::vector<std::uint8_t> test_patchy_plad_payload(
    std::uint8_t kind, int levels_channel,
    std::array<patchy::LevelsRecord, 4> levels_records =
        {patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 0, 255},
         patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 0, 255}},
    std::array<int, 3> hue_saturation = {0, 0, 0}) {
  patchy::psd::BigEndianWriter writer;
  writer.write_bytes(std::array<std::uint8_t, 4>{'P', 'L', 'A', 'D'});
  writer.write_u16(4);
  writer.write_u8(kind);
  const auto write_i32 = [&writer](int value) { writer.write_u32(static_cast<std::uint32_t>(value)); };
  for (const auto& record : levels_records) {
    write_i32(record.black_input);
    write_i32(record.white_input);
    write_i32(record.gamma_percent);
    write_i32(record.black_output);
    write_i32(record.white_output);
  }
  write_i32(levels_channel);
  write_i32(0);    // Legacy composite curve shadow output.
  write_i32(128);  // Legacy composite curve midtone output.
  write_i32(255);  // Legacy composite curve highlight output.
  for (const auto value : hue_saturation) {
    write_i32(value);
  }
  for (int color_balance_value = 0; color_balance_value < 3; ++color_balance_value) {
    write_i32(0);
  }
  write_i32(0);   // Hue/Saturation colorize disabled.
  write_i32(0);   // Colorize hue.
  write_i32(25);  // Colorize saturation default.
  write_i32(0);   // Colorize lightness.
  return writer.bytes();
}

void psd_curves_native_output_omits_private_plad_and_migrates_legacy() {
  const auto write_document = [](const patchy::CurvesAdjustment& curves) {
    patchy::Document document = solid_rgb_document(1, 1, "Base", 80, 100, 120);
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Curves;
    settings.curves = curves;
    patchy::Layer adjustment(document.allocate_layer_id(), "Curves", patchy::LayerKind::Adjustment);
    adjustment.set_bounds(patchy::Rect::from_size(1, 1));
    patchy::configure_adjustment_layer(adjustment, settings);
    document.add_layer(std::move(adjustment));
    return patchy::psd::DocumentIo::write_layered_rgb8(document);
  };
  const auto identity_bytes = write_document(patchy::CurvesAdjustment{});
  const auto identity_extra = psd_layer_extra_data(identity_bytes, 1);
  CHECK(!psd_layer_block_payload(identity_extra, "plAD").has_value());
  const auto identity_native = psd_layer_block_payload(identity_extra, "curv");
  CHECK(identity_native.has_value());
  const std::vector<std::uint8_t> expected_identity_native{
      0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 'C', 'r', 'v', ' ',
      0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(*identity_native == expected_identity_native);

  const auto legacy_curves = patchy::curves_adjustment_from_legacy_outputs(17, 184, 243);
  const auto legacy_bytes = write_document(legacy_curves);
  const auto legacy_extra = psd_layer_extra_data(legacy_bytes, 1);
  CHECK(!psd_layer_block_payload(legacy_extra, "plAD").has_value());
  CHECK(psd_layer_block_payload(legacy_extra, "curv").has_value());

  const auto private_payload = test_patchy_curves_plad_payload(legacy_curves, false);
  const auto private_bytes = single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, private_payload}});
  const auto private_document = patchy::psd::DocumentIo::read(private_bytes);
  CHECK(private_document.layers().size() == 1U);
  const auto private_settings = patchy::adjustment_settings_from_layer(private_document.layers().front());
  CHECK(private_settings.has_value());
  CHECK(private_settings->curves == legacy_curves);

  const auto migrated = patchy::psd::DocumentIo::write_layered_rgb8(private_document);
  const auto migrated_extra = psd_layer_extra_data(migrated, 0);
  CHECK(!psd_layer_block_payload(migrated_extra, "plAD").has_value());
  CHECK(psd_layer_block_payload(migrated_extra, "curv").has_value());
  const auto migrated_document = patchy::psd::DocumentIo::read(migrated);
  const auto migrated_settings = patchy::adjustment_settings_from_layer(migrated_document.layers().front());
  CHECK(migrated_settings.has_value());
  CHECK(migrated_settings->curves == legacy_curves);
}

void psd_curves_private_plad_v4_imports_and_malformed_tail_migrates_fallback() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Curves;
  settings.curves.rgb = {{12, 6}, {48, 24}, {128, 201}, {220, 214}, {248, 249}};
  settings.curves.red = {{5, 0}, {100, 140}, {252, 255}};
  settings.curves.green = {{8, 12}, {247, 244}};
  settings.curves.blue = {{3, 255}, {96, 180}, {249, 0}};
  const auto payload = test_patchy_curves_plad_payload(settings.curves, true);
  constexpr std::size_t kCurvesTailOffset = 4U + 2U + 1U + 30U * 4U + 4U * 4U;
  CHECK(payload.size() > kCurvesTailOffset + 8U);
  CHECK(payload[4] == 0U);
  CHECK(payload[5] == 4U);
  CHECK(std::string(payload.begin() + static_cast<std::ptrdiff_t>(kCurvesTailOffset),
                    payload.begin() + static_cast<std::ptrdiff_t>(kCurvesTailOffset + 4U)) == "CRV2");

  const auto read = patchy::psd::DocumentIo::read(
      single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, payload}}));
  const auto rich_settings = patchy::adjustment_settings_from_layer(read.layers().front());
  CHECK(rich_settings.has_value());
  CHECK(rich_settings->kind == patchy::AdjustmentKind::Curves);
  CHECK(rich_settings->curves == settings.curves);
  const auto rich_migrated = patchy::psd::DocumentIo::write_layered_rgb8(read);
  const auto rich_migrated_extra = psd_layer_extra_data(rich_migrated, 0);
  CHECK(!psd_layer_block_payload(rich_migrated_extra, "plAD").has_value());
  CHECK(psd_layer_block_payload(rich_migrated_extra, "curv").has_value());
  const auto rich_round_trip = patchy::psd::DocumentIo::read(rich_migrated);
  const auto rich_round_trip_settings =
      patchy::adjustment_settings_from_layer(rich_round_trip.layers().front());
  CHECK(rich_round_trip_settings.has_value());
  CHECK(rich_round_trip_settings->curves == settings.curves);

  const auto master = patchy::build_curve_lut(settings.curves.rgb);
  const auto expected_fallback =
      patchy::curves_adjustment_from_legacy_outputs(master[0], master[128], master[255]);
  const auto check_fallback = [&expected_fallback](const std::vector<std::uint8_t>& candidate) {
    const auto candidate_psd = single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, candidate}});
    const auto fallback_document = patchy::psd::DocumentIo::read(candidate_psd);
    CHECK(fallback_document.layers().size() == 1U);
    const auto fallback_settings = patchy::adjustment_settings_from_layer(fallback_document.layers().front());
    CHECK(fallback_settings.has_value());
    CHECK(fallback_settings->kind == patchy::AdjustmentKind::Curves);
    CHECK(fallback_settings->curves == expected_fallback);
    const auto rewritten = patchy::psd::DocumentIo::write_layered_rgb8(fallback_document);
    const auto rewritten_extra = psd_layer_extra_data(rewritten, 0);
    CHECK(!psd_layer_block_payload(rewritten_extra, "plAD").has_value());
    CHECK(psd_layer_block_payload(rewritten_extra, "curv").has_value());
    const auto migrated_document = patchy::psd::DocumentIo::read(rewritten);
    const auto migrated_settings =
        patchy::adjustment_settings_from_layer(migrated_document.layers().front());
    CHECK(migrated_settings.has_value());
    CHECK(migrated_settings->curves == expected_fallback);
  };

  auto malformed = payload;
  malformed[kCurvesTailOffset + 4U] = 0x7fU;
  malformed[kCurvesTailOffset + 5U] = 0xffU;
  malformed[kCurvesTailOffset + 6U] = 0xffU;
  malformed[kCurvesTailOffset + 7U] = 0xffU;
  check_fallback(malformed);

  const auto write_u32_at = [](std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
    bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 16U);
    bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 8U);
    bytes[offset + 3U] = static_cast<std::uint8_t>(value);
  };
  auto truncated = payload;
  truncated.resize(truncated.size() - 2U);
  write_u32_at(truncated, kCurvesTailOffset + 4U,
               static_cast<std::uint32_t>(truncated.size() - kCurvesTailOffset - 8U));
  check_fallback(truncated);

  constexpr std::size_t kExtensionBodyOffset = kCurvesTailOffset + 8U;
  constexpr std::size_t kFirstChannelIdOffset = kExtensionBodyOffset + 4U;
  auto invalid_channel = payload;
  invalid_channel[kFirstChannelIdOffset] = 9U;
  check_fallback(invalid_channel);

  const auto first_channel_count =
      (static_cast<std::size_t>(payload[kFirstChannelIdOffset + 2U]) << 8U) |
      static_cast<std::size_t>(payload[kFirstChannelIdOffset + 3U]);
  const auto second_channel_id_offset = kFirstChannelIdOffset + 4U + first_channel_count * 4U;
  auto duplicate_channel = payload;
  duplicate_channel[second_channel_id_offset] = duplicate_channel[kFirstChannelIdOffset];
  check_fallback(duplicate_channel);

  auto future_version = payload;
  future_version[kExtensionBodyOffset] = 0U;
  future_version[kExtensionBodyOffset + 1U] = 2U;
  check_fallback(future_version);

  // The v1 shape can never exceed 324 bytes (four 19-point channels). Reject
  // larger declared records before copying them, even when the enclosing plAD
  // really contains all of those bytes. Migration keeps the modeled fallback.
  // Reserved up front: growing in place makes GCC 15 report a false -Warray-bounds.
  std::vector<std::uint8_t> oversized;
  oversized.reserve(kCurvesTailOffset + 8U + 325U);
  oversized.assign(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(kCurvesTailOffset));
  oversized.insert(oversized.end(), {'C', 'R', 'V', '2'});
  oversized.resize(kCurvesTailOffset + 8U + 325U, 0xa5U);
  write_u32_at(oversized, kCurvesTailOffset + 4U, 325U);
  check_fallback(oversized);

  // Once Patchy changes the modeled curve, the opaque future record must no
  // longer shadow the edit: the modeled fallback plus edit migrate to curv.
  auto edited_document = patchy::psd::DocumentIo::read(
      single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, future_version}}));
  auto edited_settings = patchy::adjustment_settings_from_layer(edited_document.layers().front());
  CHECK(edited_settings.has_value());
  edited_settings->curves.red = {{0, 5}, {96, 142}, {255, 250}};
  patchy::configure_adjustment_layer(edited_document.layers().front(), *edited_settings);
  const auto edited_bytes = patchy::psd::DocumentIo::write_layered_rgb8(edited_document);
  const auto edited_extra = psd_layer_extra_data(edited_bytes, 0);
  CHECK(!psd_layer_block_payload(edited_extra, "plAD").has_value());
  CHECK(psd_layer_block_payload(edited_extra, "curv").has_value());
  const auto edited_round_trip = patchy::psd::DocumentIo::read(edited_bytes);
  const auto edited_round_trip_settings =
      patchy::adjustment_settings_from_layer(edited_round_trip.layers().front());
  CHECK(edited_round_trip_settings.has_value());
  CHECK(edited_round_trip_settings->curves == edited_settings->curves);
}

void psd_native_curves_suppresses_private_fallback_and_preserves_both_blocks() {
  patchy::AdjustmentSettings stale_settings;
  stale_settings.kind = patchy::AdjustmentKind::Curves;
  stale_settings.curves.rgb = {{0, 0}, {128, 220}, {255, 255}};
  const auto stale_plad = test_patchy_curves_plad_payload(stale_settings.curves, false);

  const std::vector<std::uint8_t> native_curv{0x00, 0x01, 0x00, 0x00, 0x12, 0x34, 0x56, 0x78};
  const auto bytes = single_adjustment_layer_psd(
      {{{'c', 'u', 'r', 'v'}, native_curv}, {{'p', 'l', 'A', 'D'}, stale_plad}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 1U);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Pixel);
  CHECK(!patchy::adjustment_settings_from_layer(document.layers().front()).has_value());

  const auto rewritten = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto rewritten_extra = psd_layer_extra_data(rewritten, 0);
  const auto rewritten_curv = psd_layer_block_payload(rewritten_extra, "curv");
  const auto rewritten_plad = psd_layer_block_payload(rewritten_extra, "plAD");
  CHECK(rewritten_curv.has_value());
  CHECK(*rewritten_curv == native_curv);
  // The preserved odd 143-byte plAD re-emits with the even-length envelope pad
  // (declared length includes one trailing zero byte); the content is intact.
  CHECK(rewritten_plad.has_value());
  CHECK(rewritten_plad->size() == stale_plad.size() + 1U);
  CHECK(std::equal(stale_plad.begin(), stale_plad.end(), rewritten_plad->begin()));
  CHECK(rewritten_plad->back() == 0U);

  patchy::Document native_document = solid_rgb_document(1, 1, "Base", 40, 80, 120);
  patchy::AdjustmentSettings native_settings;
  native_settings.kind = patchy::AdjustmentKind::Curves;
  native_settings.curves.rgb = {{0, 4}, {128, 180}, {255, 250}};
  native_settings.curves.red = {{0, 12}, {255, 242}};
  patchy::Layer native_adjustment(native_document.allocate_layer_id(), "Native Curves",
                                  patchy::LayerKind::Adjustment);
  native_adjustment.set_bounds(patchy::Rect::from_size(1, 1));
  patchy::configure_adjustment_layer(native_adjustment, native_settings);
  native_document.add_layer(std::move(native_adjustment));
  const auto native_extra =
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(native_document), 1);
  const auto valid_native_curv = psd_layer_block_payload(native_extra, "curv");
  CHECK(valid_native_curv.has_value());

  const auto conflicting_bytes = single_adjustment_layer_psd(
      {{{'c', 'u', 'r', 'v'}, *valid_native_curv}, {{'p', 'l', 'A', 'D'}, stale_plad}});
  const auto conflicting_document = patchy::psd::DocumentIo::read(conflicting_bytes);
  CHECK(conflicting_document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto conflicting_settings =
      patchy::adjustment_settings_from_layer(conflicting_document.layers().front());
  CHECK(conflicting_settings.has_value());
  CHECK(conflicting_settings->curves == native_settings.curves);
}

void psd_photoshop_curves_fixtures_import_preserve_regenerate_and_round_trip() {
  patchy::CurvesAdjustment expected;
  expected.rgb = {{0, 8}, {64, 35}, {128, 190}, {255, 245}};
  expected.red = {{0, 20}, {80, 45}, {160, 225}, {255, 230}};
  expected.green = {{0, 4}, {96, 120}, {220, 238}, {255, 250}};
  expected.blue = {{0, 250}, {112, 160}, {255, 5}};

  struct FixtureCase {
    const char* filename;
    const char* layer_name;
    bool clipped;
    bool patterned_mask;
  };
  constexpr std::array<FixtureCase, 2> kCases{{
      {"photoshop-curves-masked.psd", "Curves rich-masked", false, true},
      {"photoshop-curves-clipped.psd", "Curves rich-clipped", true, false},
  }};

  const auto block_payload = [](const patchy::Layer& layer,
                                std::string_view key) -> const std::vector<std::uint8_t>* {
    const auto& blocks = layer.unknown_psd_blocks();
    const auto found = std::find_if(blocks.begin(), blocks.end(), [key](const patchy::UnknownPsdBlock& block) {
      return block.key == key;
    });
    return found == blocks.end() ? nullptr : &found->payload;
  };

  const auto check_mask = [](const patchy::Layer& layer, bool patterned) {
    if (!patterned) {
      // Photoshop stores an explicit Reveal All mask with an empty -2
      // channel. Its identity survives even though it does not alter pixels.
      CHECK(layer.mask().has_value());
      CHECK(layer.mask()->pixels.empty());
      CHECK(layer.mask()->bounds.empty());
      CHECK(layer.mask()->default_color == 255);
      CHECK(!layer.mask()->disabled);
      return;
    }
    CHECK(layer.mask().has_value());
    const auto& mask = *layer.mask();
    CHECK(mask.bounds.x == 0);
    CHECK(mask.bounds.y == 0);
    CHECK(mask.bounds.width == 4);
    CHECK(mask.bounds.height == 8);
    CHECK(mask.default_color == 255);
    for (std::int32_t y = 0; y < 8; ++y) {
      for (std::int32_t x = 0; x < 4; ++x) {
        CHECK(mask.pixels.pixel(x, y)[0] == 0);
      }
    }
  };

  patchy::Document fresh_document = solid_rgb_document(8, 8, "Base", 50, 100, 150);
  patchy::AdjustmentSettings fresh_settings;
  fresh_settings.kind = patchy::AdjustmentKind::Curves;
  fresh_settings.curves = expected;
  patchy::Layer fresh_adjustment(fresh_document.allocate_layer_id(), "Fresh Curves",
                                 patchy::LayerKind::Adjustment);
  fresh_adjustment.set_bounds(patchy::Rect::from_size(8, 8));
  patchy::configure_adjustment_layer(fresh_adjustment, fresh_settings);
  fresh_document.add_layer(std::move(fresh_adjustment));
  const auto fresh_curv = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(fresh_document), 1), "curv");
  CHECK(fresh_curv.has_value());
  CHECK(fresh_curv->size() == 164U);

  for (const auto& fixture : kCases) {
    const auto path = patchy::test::committed_psd_fixture_path(fixture.filename);
    CHECK(std::filesystem::exists(path));
    auto document = patchy::psd::DocumentIo::read_file(path);
    CHECK(document.width() == 8);
    CHECK(document.height() == 8);
    CHECK(document.layers().size() == 2U);

    const auto* adjustment = find_layer_named(std::as_const(document).layers(), fixture.layer_name);
    CHECK(adjustment != nullptr);
    CHECK(adjustment->kind() == patchy::LayerKind::Adjustment);
    CHECK(adjustment->clipped() == fixture.clipped);
    check_mask(*adjustment, fixture.patterned_mask);
    const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
    CHECK(settings.has_value());
    CHECK(settings->kind == patchy::AdjustmentKind::Curves);
    CHECK(settings->curves == expected);

    const auto* original_curv = block_payload(*adjustment, "curv");
    CHECK(original_curv != nullptr);
    CHECK(original_curv->size() == 164U);
    const auto original_curv_copy = *original_curv;
    CHECK(original_curv_copy == *fresh_curv);

    const auto rewritten_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const auto round_tripped = patchy::psd::DocumentIo::read(rewritten_bytes);
    const auto* round_tripped_adjustment =
        find_layer_named(round_tripped.layers(), fixture.layer_name);
    CHECK(round_tripped_adjustment != nullptr);
    CHECK(round_tripped_adjustment->clipped() == fixture.clipped);
    check_mask(*round_tripped_adjustment, fixture.patterned_mask);
    const auto round_tripped_settings = patchy::adjustment_settings_from_layer(*round_tripped_adjustment);
    CHECK(round_tripped_settings.has_value());
    CHECK(round_tripped_settings->curves == expected);
    const auto* round_tripped_curv = block_payload(*round_tripped_adjustment, "curv");
    CHECK(round_tripped_curv != nullptr);
    CHECK(*round_tripped_curv == original_curv_copy);

    auto edited = *settings;
    edited.curves.red[1].output = 52;
    auto* mutable_adjustment = document.find_layer(adjustment->id());
    CHECK(mutable_adjustment != nullptr);
    patchy::configure_adjustment_layer(*mutable_adjustment, edited);

    const auto edited_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const auto edited_round_trip = patchy::psd::DocumentIo::read(edited_bytes);
    const auto* edited_adjustment = find_layer_named(edited_round_trip.layers(), fixture.layer_name);
    CHECK(edited_adjustment != nullptr);
    CHECK(edited_adjustment->clipped() == fixture.clipped);
    check_mask(*edited_adjustment, fixture.patterned_mask);
    const auto edited_settings = patchy::adjustment_settings_from_layer(*edited_adjustment);
    CHECK(edited_settings.has_value());
    CHECK(edited_settings->curves == edited.curves);
    const auto* edited_curv = block_payload(*edited_adjustment, "curv");
    CHECK(edited_curv != nullptr);
    CHECK(edited_curv->size() == 164U);
    CHECK(*edited_curv != original_curv_copy);
  }
}

void psd_levels_adjustment_channel_round_trips() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 0, 200, 0);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  settings.levels.channel = patchy::LevelsChannel::Red;
  settings.levels.red.black_output = 255;
  patchy::Layer adjustment(document.allocate_layer_id(), "Red Levels", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flattened.pixel(0, 0)[0] == 255);
  CHECK(flattened.pixel(0, 0)[1] == 200);
  CHECK(flattened.pixel(0, 0)[2] == 0);

  // Fresh saves are native-levl only (no private plAD since 2026-07), and levl
  // has no field for the dialog's selected channel tab: the values round-trip
  // while the selection resets to the composite default, matching Photoshop.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto round_tripped = patchy::psd::DocumentIo::read(bytes);
  CHECK(round_tripped.layers().size() == 2);
  const auto round_tripped_settings = patchy::adjustment_settings_from_layer(round_tripped.layers().back());
  CHECK(round_tripped_settings.has_value());
  CHECK(round_tripped_settings->kind == patchy::AdjustmentKind::Levels);
  CHECK(round_tripped_settings->levels.red.black_output == 255);
  CHECK(round_tripped_settings->levels.channel == patchy::LevelsChannel::Rgb);
  const auto round_tripped_flattened = patchy::Compositor{}.flatten_rgb8(round_tripped);
  CHECK(round_tripped_flattened.pixel(0, 0)[0] == 255);
  CHECK(round_tripped_flattened.pixel(0, 0)[1] == 200);
  CHECK(round_tripped_flattened.pixel(0, 0)[2] == 0);

  // Legacy files still restore the channel tab: native levl stays authoritative
  // for the values while the plAD merge supplies the selection.
  std::array<patchy::LevelsRecord, 4> native_records{};
  native_records[1].black_output = 255;
  const auto legacy_bytes =
      single_adjustment_layer_psd({{{'l', 'e', 'v', 'l'}, test_photoshop_levels_payload(native_records)},
                                   {{'p', 'l', 'A', 'D'}, test_patchy_plad_payload(0U, 1)}});
  const auto legacy_settings =
      patchy::adjustment_settings_from_layer(patchy::psd::DocumentIo::read(legacy_bytes).layers().front());
  CHECK(legacy_settings.has_value());
  CHECK(legacy_settings->levels.red.black_output == 255);
  CHECK(legacy_settings->levels.channel == patchy::LevelsChannel::Red);
}

void psd_levels_adjustment_writes_native_levl_only() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 32, 128, 220);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  settings.levels = patchy::LevelsAdjustment{12, 240, 125, 4, 250};
  settings.levels.red = patchy::LevelsRecord{5, 230, 90, 11, 244};
  settings.levels.green = patchy::LevelsRecord{9, 220, 110, 13, 242};
  settings.levels.blue = patchy::LevelsRecord{17, 210, 140, 19, 238};
  patchy::Layer adjustment(document.allocate_layer_id(), "Native Levels", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra_data = psd_layer_extra_data(bytes, 1);
  const auto levl = psd_layer_block_payload(extra_data, "levl");
  CHECK(levl.has_value());
  CHECK(!psd_layer_block_payload(extra_data, "plAD").has_value());
  CHECK(levl->size() == 2U + 29U * 10U);
  CHECK(psd_levels_payload_record(*levl, 0).black_input == 12);
  CHECK(psd_levels_payload_record(*levl, 0).gamma_percent == 125);
  CHECK(psd_levels_payload_record(*levl, 1).black_output == 11);
  CHECK(psd_levels_payload_record(*levl, 2).white_input == 220);
  CHECK(psd_levels_payload_record(*levl, 3).white_output == 238);
  CHECK(psd_levels_payload_record(*levl, 4).black_input == 0);
  CHECK(psd_levels_payload_record(*levl, 4).white_input == 255);
  CHECK(psd_levels_payload_record(*levl, 4).black_output == 0);
  CHECK(psd_levels_payload_record(*levl, 4).white_output == 255);
  CHECK(psd_levels_payload_record(*levl, 4).gamma_percent == 100);
}

void psd_native_levels_adjustment_imports_without_patchy_block() {
  std::array<patchy::LevelsRecord, 4> records{};
  records[1].black_output = 255;
  const auto bytes = single_adjustment_layer_psd({{{'l', 'e', 'v', 'l'}, test_photoshop_levels_payload(records)}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::Levels);
  CHECK(settings->levels.red.black_output == 255);

  patchy::Document composited = solid_rgb_document(1, 1, "Base", 0, 200, 0);
  patchy::Layer adjustment(composited.allocate_layer_id(), "Native Levels", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(adjustment, *settings);
  composited.add_layer(std::move(adjustment));
  const auto flattened = patchy::Compositor{}.flatten_rgb8(composited);
  CHECK(flattened.pixel(0, 0)[0] == 255);
  CHECK(flattened.pixel(0, 0)[1] == 200);
  CHECK(flattened.pixel(0, 0)[2] == 0);
}

void psd_native_levels_overrides_stale_patchy_fallback() {
  // Fresh saves no longer write plAD, so synthesize the block a pre-2026-07
  // build would have produced: blue black output raised to 255.
  std::array<patchy::LevelsRecord, 4> stale_records{
      patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 0, 255},
      patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 255, 255}};
  const auto stale_plad = test_patchy_plad_payload(0U, 0, stale_records);

  std::array<patchy::LevelsRecord, 4> native_records{};
  native_records[1].black_output = 255;
  const auto bytes = single_adjustment_layer_psd({{{'l', 'e', 'v', 'l'}, test_photoshop_levels_payload(native_records)},
                                                  {{'p', 'l', 'A', 'D'}, stale_plad}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->levels.red.black_output == 255);
  CHECK(settings->levels.blue.black_output == 0);
}

// Photoshop's hue2 payload: 16-byte header + six hextant band records + the
// 36-byte trailer PS always writes (see docs/ps-compat.md).
std::vector<std::uint8_t> test_hue2_payload(bool colorize, int colorize_hue, int colorize_saturation,
                                            int colorize_lightness, int master_hue, int master_saturation,
                                            int master_lightness, bool include_trailer = true,
                                            int first_band_setting = 0) {
  patchy::psd::BigEndianWriter writer;
  const auto write_i16 = [&writer](int value) {
    writer.write_u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(value)));
  };
  writer.write_u16(2);
  writer.write_u8(colorize ? 1 : 0);
  writer.write_u8(0);
  write_i16(colorize_hue);
  write_i16(colorize_saturation);
  write_i16(colorize_lightness);
  write_i16(master_hue);
  write_i16(master_saturation);
  write_i16(master_lightness);
  constexpr std::array<std::array<int, 4>, 6> band_ranges{{{315, 345, 15, 45},
                                                           {15, 45, 75, 105},
                                                           {75, 105, 135, 165},
                                                           {135, 165, 195, 225},
                                                           {195, 225, 255, 285},
                                                           {255, 285, 315, 345}}};
  for (std::size_t band = 0; band < band_ranges.size(); ++band) {
    for (const auto value : band_ranges[band]) {
      write_i16(value);
    }
    write_i16(band == 0 ? first_band_setting : 0);
    write_i16(0);
    write_i16(0);
  }
  if (include_trailer) {
    for (int k = 0; k < 6; ++k) {
      write_i16(k * 60);
      write_i16(100);
      write_i16(50);
    }
  }
  return writer.bytes();
}

void adjustment_float_photo_filter_matches_linear_photoshop_controls() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::PhotoFilter;
  const auto check = [&](const patchy::DeepChannels& input, const patchy::DeepChannels& expected) {
    auto color = input;
    for (auto& v : color) v *= 255.0F;
    const auto out = patchy::DeepAdjuster(settings, patchy::DeepDomain::Linear).apply(color);
    for (std::size_t c = 0; c < color.size(); ++c) CHECK(std::abs(out[c] / 255.0F - expected[c]) < 0.0004F);
  };
  // Independent RGB float TIFFs from Photoshop, including negative source and filtered channels.
  settings.photo_filter = {8150, 941, 8219, 40, true};
  check({1, 0, 0}, {1.028375F, -0.007975F, -0.004575F});
  check({1, 1, 1}, {1.193376F, 0.970955F, 0.718160F});
  settings.photo_filter = {6310, -2420, -3630, 65, false};
  check({-0.2F, -0.7F, 0.6F}, {-0.132649F, -0.393882F, 0.442525F});
  settings.photo_filter = {0, 0, 0, 100, true};
  check({1, 2, 3}, {0, 0, 0});
}

void adjustment_float_mixer_colorize_and_black_white_match_photoshop() {
  patchy::AdjustmentSettings settings;
  const auto check = [&](patchy::DeepChannels input, patchy::DeepChannels expected) {
    for (float& value : input) value *= 255.0F;
    const auto out = patchy::DeepAdjuster(settings, patchy::DeepDomain::Linear).apply(input);
    for (std::size_t c = 0; c < out.size(); ++c) CHECK(std::abs(out[c] / 255.0F - expected[c]) < 0.00001F);
  };
  // Photoshop 28 float TIFFs for linear samples, including values outside [0,1].
  settings.kind = patchy::AdjustmentKind::ChannelMixer;
  settings.channel_mixer.red = {80, 30, -10, 0};
  settings.channel_mixer.green = {10, 90, 0, 5};
  settings.channel_mixer.blue = {0, 20, 70, 0};
  check({2.0F, -0.4F, 0.1F}, {1.46972656F, -0.13564453F, -0.009765625F});
  settings.channel_mixer.monochrome = true;
  settings.channel_mixer.gray = {37, 69, -19, 17};
  check({-0.5F, -0.5F, -0.5F}, {-0.349609375F, -0.349609375F, -0.349609375F});
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  settings.hue_saturation.colorize = true;
  settings.hue_saturation.colorize_hue = 44;
  settings.hue_saturation.colorize_saturation = 80;
  settings.hue_saturation.colorize_lightness = -45;
  check({-0.5F, -0.5F, -0.5F}, {-0.72F, -0.6026667F, -0.28F});
  check({4.0F, 4.0F, 4.0F}, {1.672F, 1.9536F, 2.728F});
  settings.kind = patchy::AdjustmentKind::BlackWhite;
  settings.black_white.tint = true;
  settings.black_white.tint_color = {225, 211, 179};
  check({-0.5F, -0.5F, -0.5F}, {0.0019607844F, 0.0019607844F, 0.0019607844F});
  check({2.0F, -0.4F, 0.1F}, {0.8122352F, 0.7573332F, 0.6318430F});
  check({2.0F, 2.0F, 2.0F}, {2.0522351F, 1.9973333F, 1.8718431F});
}

void adjustment_float_legacy_contrast_and_exposure_keep_hdr() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast = {20, 30, true};
  const auto check = [&](const patchy::DeepChannels& expected) {
    const auto rgb = patchy::DeepAdjuster(settings, patchy::DeepDomain::Linear).apply({-127.5F, 0.0F, 510.0F});
    for (std::size_t c = 0; c < rgb.size(); ++c) CHECK(std::abs(rgb[c] / 255.0F - expected[c]) < 0.0001F);
  };
  // Photoshop's flattened float TIFF for the linear inputs -0.5, 0 and 2.
  check({-0.815686F, -0.101401F, 2.755742F});
  settings.brightness_contrast = {-20, -30, true};
  check({-0.279020F, 0.070980F, 1.470980F});
  settings.brightness_contrast.contrast = 100;
  check({0.0F, 0.0F, 1.0F});
  settings.kind = patchy::AdjustmentKind::Exposure;
  settings.exposure.exposure_hundredths = 60;
  settings.exposure.offset_ten_thousandths = -200;
  settings.exposure.gamma_hundredths = 120;
  check({-0.8111F, -0.038388F, 2.5060F});
}

void adjustment_levels_gamma_matches_photoshop_toe() {
  // Photoshop 2026's destructive Levels on an 8-bit gray ramp (inputs 0..255, outputs
  // 0..255). Above gamma 1 its curve leaves black on a cubic toe instead of the plain
  // power x^(1/gamma), which would give 8, 12, 16 for inputs 1, 2, 3 at gamma 1.6.
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  const auto run = [&settings](int gamma_percent, std::uint8_t input) {
    settings.levels.gamma_percent = gamma_percent;
    return static_cast<int>(patchy::apply_adjustment_to_color(patchy::RgbColor{input, input, input}, settings).red);
  };
  const std::array<std::pair<int, int>, 12> gamma_160{{{1, 3}, {2, 6}, {3, 9}, {4, 12}, {6, 17}, {8, 23},
                                                        {12, 33}, {16, 42}, {24, 58}, {32, 70}, {64, 107},
                                                        {128, 166}}};
  for (const auto& [input, expected] : gamma_160) {
    CHECK(run(160, static_cast<std::uint8_t>(input)) == expected);
  }
  const std::array<std::pair<int, int>, 12> gamma_300{{{1, 8}, {2, 16}, {3, 23}, {4, 30}, {6, 44}, {8, 56},
                                                        {12, 78}, {16, 95}, {24, 116}, {32, 128}, {64, 161},
                                                        {128, 203}}};
  for (const auto& [input, expected] : gamma_300) {
    CHECK(std::abs(run(300, static_cast<std::uint8_t>(input)) - expected) <= 1);
  }
  // Below gamma 1 there is no toe: the plain power, exactly.
  CHECK(std::abs(patchy::levels_gamma_curve(0.25, 0.5) - 0.0625) < 1e-12);
  CHECK(patchy::levels_gamma_curve(0.0, 1.6) == 0.0);
  CHECK(std::abs(patchy::levels_gamma_curve(1.0, 1.6) - 1.0) < 1e-12);
}

void adjustment_hue_saturation_colorize_matches_photoshop_reference() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  settings.hue_saturation.colorize = true;
  settings.hue_saturation.colorize_hue = 203;
  settings.hue_saturation.colorize_saturation = 52;
  settings.hue_saturation.colorize_lightness = 0;
  // Stale master values must be ignored while colorize is active (PS-verified).
  settings.hue_saturation.hue_shift = -180;
  settings.hue_saturation.saturation_delta = -61;

  CHECK(patchy::adjustment_has_effect(settings));

  const auto check_color = [&settings](patchy::RgbColor input, patchy::RgbColor expected) {
    const auto actual = patchy::apply_adjustment_to_color(input, settings);
    CHECK(actual.red == expected.red);
    CHECK(actual.green == expected.green);
    CHECK(actual.blue == expected.blue);
  };
  // Pinned against Photoshop 2026 renders (docs/ps-compat.md calibration).
  check_color({0, 0, 0}, {0, 0, 0});
  check_color({64, 64, 64}, {31, 71, 97});
  check_color({120, 120, 120}, {58, 132, 182});
  check_color({128, 128, 128}, {62, 141, 194});
  check_color({200, 200, 200}, {172, 206, 229});
  check_color({255, 255, 255}, {255, 255, 255});
  check_color({220, 140, 60}, {81, 152, 200});

  settings.hue_saturation.colorize_hue = 204;
  settings.hue_saturation.colorize_lightness = 40;
  check_color({100, 100, 100}, {114, 170, 210});
  settings.hue_saturation.colorize_lightness = -40;
  check_color({100, 100, 100}, {29, 65, 91});
  settings.hue_saturation.colorize_lightness = 0;

  settings.hue_saturation.colorize_hue = 0;
  settings.hue_saturation.colorize_saturation = 25;
  check_color({128, 128, 128}, {160, 97, 97});
  settings.hue_saturation.colorize_hue = 120;
  settings.hue_saturation.colorize_saturation = 100;
  check_color({128, 128, 128}, {1, 255, 1});
  settings.hue_saturation.colorize_hue = 300;
  settings.hue_saturation.colorize_saturation = 52;
  check_color({90, 90, 90}, {137, 44, 137});

  // Colorize-only settings survive the metadata round-trip.
  patchy::Layer layer(1, "Colorize", patchy::LayerKind::Adjustment);
  settings.hue_saturation.colorize_hue = 203;
  patchy::configure_adjustment_layer(layer, settings);
  const auto round_tripped = patchy::adjustment_settings_from_layer(layer);
  CHECK(round_tripped.has_value());
  CHECK(round_tripped->hue_saturation.colorize);
  CHECK(round_tripped->hue_saturation.colorize_hue == 203);
  CHECK(round_tripped->hue_saturation.colorize_saturation == 52);
  CHECK(round_tripped->hue_saturation.colorize_lightness == 0);
  CHECK(round_tripped->hue_saturation.hue_shift == -180);

  // The identity master settings with colorize OFF have no effect.
  patchy::AdjustmentSettings identity;
  identity.kind = patchy::AdjustmentKind::HueSaturation;
  CHECK(!patchy::adjustment_has_effect(identity));
  identity.hue_saturation.colorize = true;
  CHECK(patchy::adjustment_has_effect(identity));
}

void adjustment_hue_saturation_master_matches_photoshop_reference() {
  // Every expected triple below is Photoshop 2026's own render of the same
  // input under the same sliders, read off the byte-patched hue2 probe sweep
  // described in docs/adjustments-calibration.md "Hue/Saturation master".
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  // Stale colorize values must be ignored while colorize is OFF.
  settings.hue_saturation.colorize_hue = 203;
  settings.hue_saturation.colorize_saturation = 52;

  const auto sliders = [&settings](int hue, int saturation, int lightness) {
    settings.hue_saturation.hue_shift = hue;
    settings.hue_saturation.saturation_delta = saturation;
    settings.hue_saturation.lightness_delta = lightness;
  };
  const auto check_color = [&settings](patchy::RgbColor input, patchy::RgbColor expected) {
    const auto actual = patchy::apply_adjustment_to_color(input, settings);
    CHECK(actual.red == expected.red);
    CHECK(actual.green == expected.green);
    CHECK(actual.blue == expected.blue);
  };

  // The wordpress_banner3.psd sliders, the case this calibration came from.
  sliders(-12, 14, -14);
  CHECK(patchy::adjustment_has_effect(settings));
  check_color({128, 128, 128}, {110, 110, 110});  // neutrals stay neutral
  check_color({60, 60, 60}, {52, 52, 52});
  check_color({200, 50, 50}, {183, 33, 63});
  check_color({255, 0, 0}, {220, 0, 44});
  check_color({180, 90, 20}, {166, 45, 6});
  check_color({200, 85, 50}, {183, 38, 33});
  check_color({200, 173, 50}, {183, 125, 33});
  check_color({50, 200, 85}, {33, 183, 38});
  check_color({50, 200, 173}, {33, 183, 125});

  // Hue only: a pure rotation on Photoshop's 1530-step wheel.
  sliders(45, 0, 0);
  check_color({200, 50, 50}, {200, 162, 50});
  sliders(-90, 0, 0);
  check_color({200, 50, 50}, {125, 50, 200});

  // Saturation -100 is exactly neutral, and is byte-exact on every probe pixel.
  sliders(0, -100, 0);
  check_color({200, 50, 50}, {125, 125, 125});
  check_color({255, 0, 0}, {127, 127, 127});

  // Lightness only, blending per channel toward white and black.
  sliders(0, 0, 40);
  check_color({200, 50, 50}, {222, 132, 132});
  check_color({64, 64, 64}, {140, 140, 140});
  sliders(0, 0, -40);
  check_color({200, 50, 50}, {120, 30, 30});
  check_color({200, 200, 200}, {120, 120, 120});

  // All three stages at once, on colors with three distinct channels.
  sliders(30, -40, 20);
  check_color({200, 85, 50}, {187, 168, 115});
  check_color({200, 138, 50}, {181, 187, 115});
  check_color({200, 173, 50}, {164, 187, 115});
  check_color({85, 200, 50}, {115, 187, 134});

  // Residual envelope: no probed pixel is off by more than 2/255. This one is
  // the worst case seen on the banner corpus, where Photoshop renders
  // (65, 159, 181); pin the bound rather than the byte so a future refinement
  // that closes the gap does not have to re-pin an approximation.
  sliders(-12, 14, -14);
  const auto residual = patchy::apply_adjustment_to_color(patchy::RgbColor{86, 155, 200}, settings);
  CHECK(std::abs(static_cast<int>(residual.red) - 65) <= 2);
  CHECK(std::abs(static_cast<int>(residual.green) - 159) <= 2);
  CHECK(std::abs(static_cast<int>(residual.blue) - 181) <= 2);
}

void adjustment_hue_saturation_master_identity_and_neutrals() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;

  // All sliders zero is a byte-exact identity over the whole RGB cube. This is
  // what the asymmetric q/p rounding in photoshop_hsl_reconstruct buys, and it
  // is the invariant a future refactor is most likely to break.
  CHECK(!patchy::adjustment_has_effect(settings));
  for (int red = 0; red < 256; red += 3) {
    for (int green = 0; green < 256; green += 5) {
      for (int blue = 0; blue < 256; blue += 7) {
        const patchy::RgbColor input{static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green),
                                     static_cast<std::uint8_t>(blue)};
        const auto actual = patchy::apply_adjustment_to_color(input, settings);
        CHECK(actual.red == input.red);
        CHECK(actual.green == input.green);
        CHECK(actual.blue == input.blue);
      }
    }
  }

  // Photoshop never tints a neutral pixel from the master sliders, at any hue
  // or saturation. The pre-calibration additive-HSL math turned gray 128 into
  // (105, 79, 85) under the banner's own sliders.
  constexpr std::array<int, 5> hues{-180, -12, 0, 45, 180};
  constexpr std::array<int, 5> saturations{-100, -14, 0, 14, 100};
  for (const auto hue : hues) {
    for (const auto saturation : saturations) {
      settings.hue_saturation.hue_shift = hue;
      settings.hue_saturation.saturation_delta = saturation;
      settings.hue_saturation.lightness_delta = 0;
      for (int value = 0; value < 256; ++value) {
        const auto gray = static_cast<std::uint8_t>(value);
        const auto actual = patchy::apply_adjustment_to_color(patchy::RgbColor{gray, gray, gray}, settings);
        CHECK(actual.red == gray);
        CHECK(actual.green == gray);
        CHECK(actual.blue == gray);
      }
    }
  }

  // The saturation limit clamps the reconstructed bytes, never the incoming
  // chroma: {min == 0, max odd} and {max == 255, min even} exceed a normalized
  // saturation of 1 because the lightness floors, and clamping there would
  // break the identity above.
  settings.hue_saturation.hue_shift = 0;
  settings.hue_saturation.saturation_delta = 0;
  for (const patchy::RgbColor input :
       {patchy::RgbColor{7, 3, 0}, patchy::RgbColor{255, 128, 0}, patchy::RgbColor{255, 200, 2},
        patchy::RgbColor{1, 0, 0}, patchy::RgbColor{255, 254, 254}}) {
    const auto actual = patchy::apply_adjustment_to_color(input, settings);
    CHECK(actual.red == input.red);
    CHECK(actual.green == input.green);
    CHECK(actual.blue == input.blue);
  }

  // Photoshop's lightness slider quantizes the percent to a byte before
  // blending, so -1 is not a no-op and +100/-100 reach pure white and black.
  settings.hue_saturation.lightness_delta = 100;
  const auto white = patchy::apply_adjustment_to_color(patchy::RgbColor{40, 90, 200}, settings);
  CHECK(white.red == 255);
  CHECK(white.green == 255);
  CHECK(white.blue == 255);
  settings.hue_saturation.lightness_delta = -100;
  const auto black = patchy::apply_adjustment_to_color(patchy::RgbColor{40, 90, 200}, settings);
  CHECK(black.red == 0);
  CHECK(black.green == 0);
  CHECK(black.blue == 0);
}

void psd_native_hue2_colorize_adjustment_imports_and_renders() {
  // The exact header generic_bg.psd carries: colorize on, hue -157 (= 203),
  // saturation 52, stale master (-180, -61, 0).
  const auto bytes =
      single_adjustment_layer_psd({{{'h', 'u', 'e', '2'}, test_hue2_payload(true, -157, 52, 0, -180, -61, 0)}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::HueSaturation);
  CHECK(settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_hue == 203);
  CHECK(settings->hue_saturation.colorize_saturation == 52);
  CHECK(settings->hue_saturation.colorize_lightness == 0);
  CHECK(settings->hue_saturation.hue_shift == -180);
  CHECK(settings->hue_saturation.saturation_delta == -61);

  patchy::Document composited = solid_rgb_document(1, 1, "Base", 120, 120, 120);
  patchy::Layer adjustment(composited.allocate_layer_id(), "Native Colorize", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(adjustment, *settings);
  composited.add_layer(std::move(adjustment));
  const auto flattened = patchy::Compositor{}.flatten_rgb8(composited);
  CHECK(flattened.pixel(0, 0)[0] == 58);
  CHECK(flattened.pixel(0, 0)[1] == 132);
  CHECK(flattened.pixel(0, 0)[2] == 182);
}

void psd_hue_saturation_adjustment_writes_native_hue2_only() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 120, 120, 120);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  settings.hue_saturation.colorize = true;
  settings.hue_saturation.colorize_hue = 203;
  settings.hue_saturation.colorize_saturation = 52;
  patchy::Layer adjustment(document.allocate_layer_id(), "Colorize", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(1, 1));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra = psd_layer_extra_data(bytes, 1);
  const auto hue2 = psd_layer_block_payload(extra, "hue2");
  CHECK(hue2.has_value());
  // A Patchy-authored layer emits the byte-exact fresh-layer template PS writes.
  CHECK(*hue2 == test_hue2_payload(true, -157, 52, 0, 0, 0, 0));
  // hue2 alone carries the full model including colorize; the private plAD is
  // gone (Photoshop reported the unknown key as "unknown data" on open).
  CHECK(!psd_layer_block_payload(extra, "plAD").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  const auto round_tripped = patchy::adjustment_settings_from_layer(read.layers().back());
  CHECK(round_tripped.has_value());
  CHECK(round_tripped->hue_saturation.colorize);
  CHECK(round_tripped->hue_saturation.colorize_hue == 203);
  CHECK(round_tripped->hue_saturation.colorize_saturation == 52);
}

void psd_native_hue2_overrides_stale_patchy_fallback() {
  // Fresh saves no longer write plAD, so synthesize the block a pre-2026-07
  // build would have produced: a hue shift of 90 that must lose to native hue2.
  const auto stale_plad = test_patchy_plad_payload(
      2U, 0,
      {patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 0, 255},
       patchy::LevelsRecord{0, 255, 100, 0, 255}, patchy::LevelsRecord{0, 255, 100, 0, 255}},
      {90, 0, 0});

  const auto bytes =
      single_adjustment_layer_psd({{{'h', 'u', 'e', '2'}, test_hue2_payload(true, -157, 52, 0, 0, 0, 0)},
                                   {{'p', 'l', 'A', 'D'}, stale_plad}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::HueSaturation);
  CHECK(settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_hue == 203);
  CHECK(settings->hue_saturation.hue_shift == 0);  // the stale plAD's 90 must lose
}

void psd_hue2_round_trip_patches_header_and_preserves_bands_and_tail() {
  // Non-default band settings prove the patch-in-place writer never regenerates them.
  const auto original = test_hue2_payload(true, -157, 52, 0, -180, -61, 0, true, 17);
  const auto bytes = single_adjustment_layer_psd({{{'h', 'u', 'e', '2'}, original}});
  auto document = patchy::psd::DocumentIo::read(bytes);

  // Pass 1: unchanged settings re-emit the payload byte-identically.
  const auto unchanged = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "hue2");
  CHECK(unchanged.has_value());
  CHECK(*unchanged == original);

  // Pass 2: editing the hue patches the header and keeps bands + trailer bytes.
  auto& layer = document.layers().front();
  auto settings = patchy::adjustment_settings_from_layer(layer);
  CHECK(settings.has_value());
  settings->hue_saturation.colorize_hue = 90;
  patchy::configure_adjustment_layer(layer, *settings);
  const auto patched = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "hue2");
  CHECK(patched.has_value());
  CHECK(patched->size() == original.size());
  const auto expected_header = test_hue2_payload(true, 90, 52, 0, -180, -61, 0);
  CHECK(std::equal(patched->begin(), patched->begin() + 16, expected_header.begin()));
  CHECK(std::equal(patched->begin() + 16, patched->end(), original.begin() + 16));
}

void psd_hue2_legacy_100_byte_payload_round_trips() {
  const auto original = test_hue2_payload(true, 30, 40, -10, 0, 0, 0, false);
  CHECK(original.size() == 100);
  const auto bytes = single_adjustment_layer_psd({{{'h', 'u', 'e', '2'}, original}});
  auto document = patchy::psd::DocumentIo::read(bytes);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_hue == 30);
  CHECK(settings->hue_saturation.colorize_saturation == 40);
  CHECK(settings->hue_saturation.colorize_lightness == -10);

  const auto rewritten = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "hue2");
  CHECK(rewritten.has_value());
  CHECK(*rewritten == original);  // patch-in-place keeps the tail-less length
}

void psd_patchy_adjustment_block_without_colorize_fields_still_parses() {
  // A pre-colorize plAD (version 4, exactly 30 i32s, 127 bytes) must load with
  // colorize defaults - the trailing extension is optional.
  patchy::psd::BigEndianWriter writer;
  writer.write_u8('P');
  writer.write_u8('L');
  writer.write_u8('A');
  writer.write_u8('D');
  writer.write_u16(4);
  writer.write_u8(2);  // AdjustmentKind::HueSaturation
  const auto write_i32 = [&writer](int value) {
    writer.write_u32(static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
  };
  for (int record = 0; record < 4; ++record) {
    write_i32(0);
    write_i32(255);
    write_i32(100);
    write_i32(0);
    write_i32(255);
  }
  write_i32(0);  // levels channel
  write_i32(0);
  write_i32(128);
  write_i32(255);
  write_i32(45);  // hue shift
  write_i32(10);
  write_i32(-5);
  write_i32(0);
  write_i32(0);
  write_i32(0);
  const auto payload = writer.bytes();
  CHECK(payload.size() == 127);

  const auto bytes = single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, payload}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::HueSaturation);
  CHECK(settings->hue_saturation.hue_shift == 45);
  CHECK(settings->hue_saturation.saturation_delta == 10);
  CHECK(settings->hue_saturation.lightness_delta == -5);
  CHECK(!settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_saturation == 25);
}

void psd_photoshop_hue_saturation_colorize_fixture_matches_composite() {
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-hue-saturation-colorize.psd");
  CHECK(std::filesystem::exists(path));

  const auto editable = patchy::psd::DocumentIo::read_file(path);
  const auto* adjustment = find_layer_named(editable.layers(), "Hue/Saturation 1");
  CHECK(adjustment != nullptr);
  CHECK(adjustment->kind() == patchy::LayerKind::Adjustment);
  CHECK(adjustment->mask().has_value());
  const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
  CHECK(settings.has_value());
  CHECK(settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_hue == 203);
  CHECK(settings->hue_saturation.colorize_saturation == 52);

  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto photoshop_reference = patchy::psd::DocumentIo::read_file(path, flat_options);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(photoshop_reference);
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(editable);
  const auto metrics = rgb_diff_metrics(reference_flat, patchy_flat);
  CHECK(metrics.max_channel_delta <= 2);
  CHECK(metrics.mean_abs_channel_delta <= 0.1);
}

// Photoshop 2026 authored photoshop-hue-saturation-master.psd/.bmp via COM
// (July 2026): one self-authored raster of gray ramps, a full-chroma hue
// wheel, and two mid-chroma ramps, with six MASKED Hue/Saturation layers over
// it, one 40px band each, carrying (-12,+14,-14), hue-only +45 and -90,
// saturation -100 and +60, and lightness +40. The adjustment layers were
// created with default sliders and their hue2 headers byte-patched, so the
// band order matches the bottom-to-top layer record order.
void psd_photoshop_hue_saturation_master_fixture_matches_render() {
  const auto psd_path = patchy::test::committed_psd_fixture_path("photoshop-hue-saturation-master.psd");
  const auto bmp_path = psd_path.parent_path() / "photoshop-hue-saturation-master.bmp";
  CHECK(std::filesystem::exists(psd_path));
  CHECK(std::filesystem::exists(bmp_path));

  const auto document = patchy::psd::DocumentIo::read_file(psd_path);
  constexpr std::array<std::array<int, 3>, 6> expected_sliders{
      {{-12, 14, -14}, {45, 0, 0}, {-90, 0, 0}, {0, -100, 0}, {0, 60, 0}, {0, 0, 40}}};
  for (std::size_t band = 0; band < expected_sliders.size(); ++band) {
    const auto name = "Master " + std::to_string(band + 1U);
    const auto* layer = find_layer_named(document.layers(), name);
    CHECK(layer != nullptr);
    CHECK(layer->kind() == patchy::LayerKind::Adjustment);
    CHECK(layer->mask().has_value());
    const auto settings = patchy::adjustment_settings_from_layer(*layer);
    CHECK(settings.has_value());
    CHECK(!settings->hue_saturation.colorize);
    CHECK(settings->hue_saturation.hue_shift == expected_sliders[band][0]);
    CHECK(settings->hue_saturation.saturation_delta == expected_sliders[band][1]);
    CHECK(settings->hue_saturation.lightness_delta == expected_sliders[band][2]);
  }

  const auto reference = patchy::Compositor{}.flatten_rgb8(patchy::bmp::DocumentIo::read_file(bmp_path));
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto metrics = rgb_diff_metrics(reference, flat);
  // The calibration envelope: no probed pixel anywhere in the sweep is off by
  // more than 2/255 (docs/adjustments-calibration.md "Hue/Saturation master").
  CHECK(metrics.max_channel_delta <= 2);
  CHECK(metrics.mean_abs_channel_delta <= 0.5);
}

// Photoshop 2026 authored photoshop-hue-saturation-bands.psd/.bmp via COM
// (July 2026) on the same probe raster as the master fixture: six masked bands,
// each exercising one per-hue-range behaviour - a reds hue rotation, a greens
// saturation boost, reds lightness up and down, two overlapping ranges pulling
// opposite ways, and a blues desaturation stacked on nonzero master sliders.
void psd_photoshop_hue_saturation_bands_fixture_matches_render() {
  const auto psd_path = patchy::test::committed_psd_fixture_path("photoshop-hue-saturation-bands.psd");
  const auto bmp_path = psd_path.parent_path() / "photoshop-hue-saturation-bands.bmp";
  CHECK(std::filesystem::exists(psd_path));
  CHECK(std::filesystem::exists(bmp_path));

  const auto document = patchy::psd::DocumentIo::read_file(psd_path);
  const auto* first = find_layer_named(document.layers(), "Master 1");
  CHECK(first != nullptr);
  const auto first_settings = patchy::adjustment_settings_from_layer(*first);
  CHECK(first_settings.has_value());
  // Band 0 carries the reds hue rotation; the ranges are Photoshop's hextants.
  const auto& reds = first_settings->hue_saturation.bands[0];
  CHECK(reds.hue_shift == 60);
  CHECK(reds.saturation_delta == 0);
  CHECK(reds.outer_start == 315);
  CHECK(reds.inner_start == 345);
  CHECK(reds.inner_end == 15);
  CHECK(reds.outer_end == 45);
  CHECK(patchy::adjustment_has_effect(*first_settings));

  const auto* fifth = find_layer_named(document.layers(), "Master 5");
  CHECK(fifth != nullptr);
  const auto fifth_settings = patchy::adjustment_settings_from_layer(*fifth);
  CHECK(fifth_settings.has_value());
  CHECK(fifth_settings->hue_saturation.bands[0].hue_shift == 40);
  CHECK(fifth_settings->hue_saturation.bands[1].hue_shift == -40);

  const auto reference = patchy::Compositor{}.flatten_rgb8(patchy::bmp::DocumentIo::read_file(bmp_path));
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto metrics = rgb_diff_metrics(reference, flat);
  // Bands are looser than the master sliders: the plateau matches within 2 but
  // the feather ramps carry up to 7/255 (docs/ps-compat.md records the gap).
  CHECK(metrics.max_channel_delta <= 7);
  CHECK(metrics.mean_abs_channel_delta <= 0.2);
}

void adjustment_hue_saturation_bands_weight_and_composition() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  CHECK(!patchy::adjustment_has_effect(settings));

  // Defaults are Photoshop's hextants and render as no effect at all.
  const auto defaults = patchy::default_hue_saturation_bands();
  CHECK(settings.hue_saturation.bands == defaults);
  CHECK(defaults[0].outer_start == 315);
  CHECK(defaults[5].outer_end == 345);
  for (int red = 0; red < 256; red += 7) {
    for (int green = 0; green < 256; green += 11) {
      const patchy::RgbColor input{static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green), 90};
      const auto actual = patchy::apply_adjustment_to_color(input, settings);
      CHECK(actual.red == input.red);
      CHECK(actual.green == input.green);
      CHECK(actual.blue == input.blue);
    }
  }

  // A band only touches hues inside its range. Reds +60 rotates pure red but
  // leaves pure green and pure cyan alone, and neutrals stay neutral because a
  // gray pixel has no hue to match.
  settings.hue_saturation.bands[0].hue_shift = 60;
  CHECK(patchy::adjustment_has_effect(settings));
  const auto rotated = patchy::apply_adjustment_to_color(patchy::RgbColor{255, 0, 0}, settings);
  CHECK(rotated.red == 255);
  CHECK(rotated.green > 200);  // red -> yellow
  CHECK(rotated.blue == 0);
  for (const patchy::RgbColor untouched : {patchy::RgbColor{0, 255, 0}, patchy::RgbColor{0, 255, 255},
                                           patchy::RgbColor{128, 128, 128}, patchy::RgbColor{0, 0, 255}}) {
    const auto actual = patchy::apply_adjustment_to_color(untouched, settings);
    CHECK(actual.red == untouched.red);
    CHECK(actual.green == untouched.green);
    CHECK(actual.blue == untouched.blue);
  }

  // A band Lightness collapses the range toward its max channel (positive) or
  // its min channel (negative), which is NOT the master blend toward white.
  settings.hue_saturation.bands[0] = defaults[0];
  settings.hue_saturation.bands[0].lightness_delta = 100;
  const auto flattened = patchy::apply_adjustment_to_color(patchy::RgbColor{150, 0, 0}, settings);
  CHECK(flattened.red == 150);
  CHECK(flattened.green == 150);
  CHECK(flattened.blue == 150);
  settings.hue_saturation.bands[0].lightness_delta = -100;
  const auto darkened = patchy::apply_adjustment_to_color(patchy::RgbColor{150, 20, 20}, settings);
  CHECK(darkened.red == 20);
  CHECK(darkened.green == 20);
  CHECK(darkened.blue == 20);

  // Band settings survive the layer metadata round trip, including the ranges.
  settings.hue_saturation.bands[0].lightness_delta = -30;
  settings.hue_saturation.bands[3] = patchy::HueSaturationBand{100, 130, 200, 240, -25, 40, 15};
  patchy::Layer layer(1, "Bands", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, settings);
  const auto round_tripped = patchy::adjustment_settings_from_layer(layer);
  CHECK(round_tripped.has_value());
  CHECK(round_tripped->hue_saturation.bands == settings.hue_saturation.bands);
}

void psd_wordpress_banner3_master_hue_saturation_matches_photoshop_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("wordpress_banner3.psd");
  patchy::test::skip_unless_exists(path);

  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto* adjustment = find_layer_named(document.layers(), "Hue/Saturation 1");
  CHECK(adjustment != nullptr);
  CHECK(adjustment->clipped());
  const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
  CHECK(settings.has_value());
  CHECK(!settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.hue_shift == -12);
  CHECK(settings->hue_saturation.saturation_delta == 14);
  CHECK(settings->hue_saturation.lightness_delta == -14);

  // This file has no usable embedded composite (all white), so pin absolute
  // colors Photoshop 2026 renders inside the clipped band instead. Before the
  // master calibration these were off by up to 63/255 and Testy's strict mode
  // reported 38.6% of the canvas bad; the whole difference was this one layer.
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flat.width() == 1200);
  CHECK(flat.height() == 280);
  write_rgb8_bmp_artifact("psd_wordpress_banner3_patchy_composite", flat);

  struct PhotoshopPixel {
    std::int32_t x;
    std::int32_t y;
    std::array<int, 3> expected;
  };
  constexpr std::array<PhotoshopPixel, 6> pins{{{760, 140, {50, 48, 47}},
                                                {820, 180, {56, 50, 50}},
                                                {940, 140, {187, 122, 79}},
                                                {1000, 140, {153, 109, 79}},
                                                {1000, 260, {184, 131, 96}},
                                                {1120, 140, {193, 159, 128}}}};
  for (const auto& pin : pins) {
    const auto* actual = flat.pixel(pin.x, pin.y);
    for (std::size_t channel = 0; channel < 3U; ++channel) {
      CHECK(std::abs(static_cast<int>(actual[channel]) - pin.expected[channel]) <= 2);
    }
  }
}

void psd_eonkun_modern_brightness_contrast_matches_photoshop_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("EonKun Goodboy Chest.psd");
  patchy::test::skip_unless_exists(path);

  // The July 2026 report file behind the modern Brightness/Contrast
  // calibration: a colorized grass smart object under a modern-mode
  // Brightness/Contrast 1 (63, -12). The legacy approximation rendered the
  // whole grass patch ~30/255 too light; the calibrated modern model matches
  // Photoshop 2026's flatten byte-for-byte at every pinned point.
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto* adjustment = find_layer_named(document.layers(), "Brightness/Contrast 1");
  CHECK(adjustment != nullptr);
  const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
  CHECK(settings.has_value());
  CHECK(!settings->brightness_contrast.use_legacy);
  CHECK(settings->brightness_contrast.brightness == 63);
  CHECK(settings->brightness_contrast.contrast == -12);

  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flat.width() == 4961);
  CHECK(flat.height() == 7016);
  struct PhotoshopPixel {
    std::int32_t x;
    std::int32_t y;
    std::array<int, 3> expected;
  };
  // Photoshop 2026 flattened-render samples inside the grass patch, clear of
  // the two 20%-opacity strip layers.
  constexpr std::array<PhotoshopPixel, 6> pins{{{1000, 2500, {121, 142, 82}},
                                                {1500, 3000, {120, 141, 80}},
                                                {600, 2200, {116, 135, 77}},
                                                {2000, 2600, {120, 140, 80}},
                                                {2900, 3500, {135, 156, 90}},
                                                {350, 2150, {116, 136, 77}}}};
  for (const auto& pin : pins) {
    const auto* actual = flat.pixel(pin.x, pin.y);
    for (std::size_t channel = 0; channel < 3U; ++channel) {
      CHECK(std::abs(static_cast<int>(actual[channel]) - pin.expected[channel]) <= 1);
    }
  }
}

void psd_generic_bg_colorize_writes_comparison_artifacts_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("generic_bg.psd");
  patchy::test::skip_unless_exists(path);

  const auto editable = patchy::psd::DocumentIo::read_file(path);
  const auto* adjustment = find_layer_named(editable.layers(), "Hue/Saturation 1");
  CHECK(adjustment != nullptr);
  CHECK(adjustment->kind() == patchy::LayerKind::Adjustment);
  CHECK(adjustment->mask().has_value());
  const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
  CHECK(settings.has_value());
  CHECK(settings->hue_saturation.colorize);
  CHECK(settings->hue_saturation.colorize_hue == 203);
  CHECK(settings->hue_saturation.colorize_saturation == 52);

  // generic_bg.psd carries no usable embedded composite (old save without a
  // real compatibility image), so pin PS-calibrated absolute colors instead:
  // panel bodies are gray 128 colorized with (203, 52, 0) -> (61, 140, 193)
  // per the docs/ps-compat.md calibration; the masked logo stays orange.
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(editable);
  write_rgb8_bmp_artifact("psd_generic_bg_patchy_composite", patchy_flat);
  const auto pixel_close = [&](int x, int y, patchy::RgbColor expected, int tolerance) {
    const auto* actual = patchy_flat.pixel(x, y);
    return std::abs(int(expected.red) - int(actual[0])) <= tolerance &&
           std::abs(int(expected.green) - int(actual[1])) <= tolerance &&
           std::abs(int(expected.blue) - int(actual[2])) <= tolerance;
  };
  CHECK(pixel_close(150, 260, {61, 140, 193}, 2));  // Blip Tennis panel body (colorized blue)
  CHECK(pixel_close(420, 165, {61, 140, 193}, 2));  // Setup & Config panel body (colorized blue)
  CHECK(pixel_close(140, 60, {254, 154, 0}, 2));    // logo (masked out of the adjustment, stays orange)

  // Round trip: settings survive and the hue2 payload is byte-identical.
  const auto rewritten_bytes = patchy::psd::DocumentIo::write_layered_rgb8(editable);
  const auto round_tripped = patchy::psd::DocumentIo::read(rewritten_bytes);
  const auto* round_tripped_adjustment = find_layer_named(round_tripped.layers(), "Hue/Saturation 1");
  CHECK(round_tripped_adjustment != nullptr);
  const auto round_tripped_settings = patchy::adjustment_settings_from_layer(*round_tripped_adjustment);
  CHECK(round_tripped_settings.has_value());
  CHECK(round_tripped_settings->hue_saturation.colorize);
  CHECK(round_tripped_settings->hue_saturation.colorize_hue == 203);
  const auto original_hue2 = [&]() -> std::vector<std::uint8_t> {
    for (const auto& block : adjustment->unknown_psd_blocks()) {
      if (block.key == "hue2") {
        return block.payload;
      }
    }
    return {};
  }();
  const auto rewritten_hue2 = [&]() -> std::vector<std::uint8_t> {
    for (const auto& block : round_tripped_adjustment->unknown_psd_blocks()) {
      if (block.key == "hue2") {
        return block.payload;
      }
    }
    return {};
  }();
  CHECK(!original_hue2.empty());
  CHECK(original_hue2 == rewritten_hue2);
}

void psd_writer_uses_photoshop_bottom_to_top_layer_record_order() {
  patchy::Document document = solid_rgb_document(3, 2, "Background", 255, 255, 255);
  document.add_pixel_layer("Middle", solid_rgba(3, 2, 80, 120, 180, 255));
  document.add_pixel_layer("Top", solid_rgba(3, 2, 220, 20, 60, 192));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto names = psd_raw_layer_record_names(bytes);

  CHECK(names.size() == 3);
  CHECK(names[0] == "Background");
  CHECK(names[1] == "Middle");
  CHECK(names[2] == "Top");

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 3);
  CHECK(read.layers()[0].name() == "Background");
  CHECK(read.layers()[1].name() == "Middle");
  CHECK(read.layers()[2].name() == "Top");

  patchy::Document no_background(3, 2, patchy::PixelFormat::rgb8());
  no_background.add_pixel_layer("Bottom", solid_rgba(3, 2, 20, 40, 60, 255));
  no_background.add_pixel_layer("Top", solid_rgba(3, 2, 220, 20, 60, 192));

  const auto no_background_bytes = patchy::psd::DocumentIo::write_layered_rgb8(no_background);
  const auto no_background_names = psd_raw_layer_record_names(no_background_bytes);
  CHECK(no_background_names.size() == 2);
  CHECK(no_background_names[0] == "Bottom");
  CHECK(no_background_names[1] == "Top");

  const auto no_background_read = patchy::psd::DocumentIo::read(no_background_bytes);
  CHECK(no_background_read.layers().size() == 2);
  CHECK(no_background_read.layers()[0].name() == "Bottom");
  CHECK(no_background_read.layers()[1].name() == "Top");
}

void adjustment_invert_math_lut_and_metadata_round_trip() {
  CHECK(patchy::adjustment_kind_key(patchy::AdjustmentKind::Invert) == "invert");
  const auto kind = patchy::adjustment_kind_from_key("invert");
  CHECK(kind.has_value());
  CHECK(*kind == patchy::AdjustmentKind::Invert);
  CHECK(patchy::adjustment_display_name(patchy::AdjustmentKind::Invert) == "Invert");

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Invert;
  CHECK(patchy::adjustment_has_effect(settings));

  patchy::Layer layer(1, "Invert", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, settings);
  CHECK(patchy::layer_is_adjustment(layer));
  const auto restored = patchy::adjustment_settings_from_layer(layer);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::Invert);

  const auto inverted = patchy::apply_adjustment_to_color(patchy::RgbColor{1, 2, 3}, settings);
  CHECK(inverted.red == 254);
  CHECK(inverted.green == 253);
  CHECK(inverted.blue == 252);

  const auto lut = patchy::build_adjustment_lut(settings);
  CHECK(lut.has_value());
  for (int value = 0; value < 256; ++value) {
    const auto index = static_cast<std::size_t>(value);
    CHECK(lut->red[index] == 255 - value);
    CHECK(lut->green[index] == 255 - value);
    CHECK(lut->blue[index] == 255 - value);
  }

  // The destructive catalog filter shares the 255 - v formula; at its default
  // amount the two paths must stay byte-identical over a full-ramp buffer.
  auto adjusted = solid_rgb(16, 16, 0, 0, 0);
  auto filtered = solid_rgb(16, 16, 0, 0, 0);
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      const auto value = static_cast<std::uint8_t>(y * 16 + x);
      auto* adjusted_px = adjusted.pixel(x, y);
      auto* filtered_px = filtered.pixel(x, y);
      adjusted_px[0] = filtered_px[0] = value;
      adjusted_px[1] = filtered_px[1] = static_cast<std::uint8_t>(255 - value);
      adjusted_px[2] = filtered_px[2] = static_cast<std::uint8_t>(value ^ 0x5A);
    }
  }
  patchy::apply_adjustment_to_pixels(adjusted, settings);
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  registry.apply(registry.default_invocation("patchy.filters.invert"), filtered);
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      const auto* adjusted_px = adjusted.pixel(x, y);
      const auto* filtered_px = filtered.pixel(x, y);
      CHECK(adjusted_px[0] == filtered_px[0]);
      CHECK(adjusted_px[1] == filtered_px[1]);
      CHECK(adjusted_px[2] == filtered_px[2]);
    }
  }
}

void psd_invert_adjustment_writes_native_nvrt_only_and_round_trips() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 10, 200, 30);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Invert;
  patchy::Layer adjustment(document.allocate_layer_id(), "Invert", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra_data = psd_layer_extra_data(bytes, 1);
  const auto nvrt = psd_layer_block_payload(extra_data, "nvrt");
  CHECK(nvrt.has_value());
  CHECK(nvrt->empty());
  // Kinds newer than plAD v4 are native-block only: an old build reading a
  // plAD with an unknown kind byte would misread the layer as Levels.
  CHECK(!psd_layer_block_payload(extra_data, "plAD").has_value());
  CHECK(!psd_layer_block_payload(extra_data, "levl").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 2);
  CHECK(read.layers()[1].kind() == patchy::LayerKind::Adjustment);
  const auto restored = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::Invert);

  const auto flattened = patchy::Compositor{}.flatten_rgb8(read);
  CHECK(flattened.pixel(0, 0)[0] == 245);
  CHECK(flattened.pixel(0, 0)[1] == 55);
  CHECK(flattened.pixel(0, 0)[2] == 225);

  // A resave keeps the same native-only block shape.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(read);
  const auto resaved_extra = psd_layer_extra_data(resaved, 1);
  CHECK(psd_layer_block_payload(resaved_extra, "nvrt").has_value());
  CHECK(!psd_layer_block_payload(resaved_extra, "plAD").has_value());
}

void psd_photoshop_invert_fixture_imports_renders_and_round_trips() {
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-invert.psd");
  CHECK(std::filesystem::exists(path));

  const auto editable = patchy::psd::DocumentIo::read_file(path);
  const auto* adjustment = find_layer_named(editable.layers(), "Invert 1");
  CHECK(adjustment != nullptr);
  CHECK(adjustment->kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(*adjustment);
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::Invert);

  // Invert is exactly 255 - v per channel in Photoshop too, so Patchy's
  // composite must match Photoshop's flattened result byte for byte.
  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto photoshop_reference = patchy::psd::DocumentIo::read_file(path, flat_options);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(photoshop_reference);
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(editable);
  const auto metrics = rgb_diff_metrics(reference_flat, patchy_flat);
  CHECK(metrics.max_channel_delta == 0);

  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(editable);
  const auto extra = psd_layer_extra_data(resaved, 1);
  CHECK(psd_layer_block_payload(extra, "nvrt").has_value());
  CHECK(!psd_layer_block_payload(extra, "plAD").has_value());
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  const auto* reread_adjustment = find_layer_named(reread.layers(), "Invert 1");
  CHECK(reread_adjustment != nullptr);
  const auto reread_settings = patchy::adjustment_settings_from_layer(*reread_adjustment);
  CHECK(reread_settings.has_value());
  CHECK(reread_settings->kind == patchy::AdjustmentKind::Invert);
}

void adjustment_posterize_threshold_math_lut_and_metadata_round_trip() {
  CHECK(patchy::adjustment_kind_key(patchy::AdjustmentKind::Posterize) == "posterize");
  CHECK(patchy::adjustment_kind_key(patchy::AdjustmentKind::Threshold) == "threshold");
  CHECK(patchy::adjustment_kind_from_key("posterize") == patchy::AdjustmentKind::Posterize);
  CHECK(patchy::adjustment_kind_from_key("threshold") == patchy::AdjustmentKind::Threshold);
  CHECK(patchy::adjustment_display_name(patchy::AdjustmentKind::Posterize) == "Posterize");
  CHECK(patchy::adjustment_display_name(patchy::AdjustmentKind::Threshold) == "Threshold");

  // Metadata round trip clamps to the model ranges.
  patchy::AdjustmentSettings posterize;
  posterize.kind = patchy::AdjustmentKind::Posterize;
  posterize.posterize.levels = 300;
  patchy::Layer posterize_layer(1, "Posterize", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(posterize_layer, posterize);
  auto restored = patchy::adjustment_settings_from_layer(posterize_layer);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::Posterize);
  CHECK(restored->posterize.levels == 255);

  patchy::AdjustmentSettings threshold;
  threshold.kind = patchy::AdjustmentKind::Threshold;
  threshold.threshold.level = 0;
  patchy::Layer threshold_layer(2, "Threshold", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(threshold_layer, threshold);
  restored = patchy::adjustment_settings_from_layer(threshold_layer);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::Threshold);
  CHECK(restored->threshold.level == 1);

  // Posterize bucket boundaries at levels 2 and 4.
  CHECK(patchy::posterize_channel_value(127, 2) == 0);
  CHECK(patchy::posterize_channel_value(128, 2) == 255);
  CHECK(patchy::posterize_channel_value(0, 4) == 0);
  CHECK(patchy::posterize_channel_value(63, 4) == 0);
  CHECK(patchy::posterize_channel_value(64, 4) == 85);
  CHECK(patchy::posterize_channel_value(128, 4) == 170);
  CHECK(patchy::posterize_channel_value(255, 4) == 255);
  // Photoshop's steps drop the fraction: 3 levels are 0, 127, 255 and 7 levels are
  // 0, 42, 85, 127, 170, 212, 255 (its render of psd-tools' posterize_rgb.psd).
  CHECK(patchy::posterize_channel_value(85, 3) == 0);
  CHECK(patchy::posterize_channel_value(86, 3) == 127);
  CHECK(patchy::posterize_channel_value(171, 3) == 255);
  CHECK(patchy::posterize_channel_value(40, 7) == 42);
  CHECK(patchy::posterize_channel_value(200, 7) == 212);

  // Levels applies the component channel before Composite RGB. Both pixels are
  // Photoshop's render of psd-tools' levels_rgb.psd; the reverse order gives 64 and 194.
  patchy::AdjustmentSettings ordered_levels;
  ordered_levels.kind = patchy::AdjustmentKind::Levels;
  ordered_levels.levels.black_input = 34;
  ordered_levels.levels.gamma_percent = 116;
  ordered_levels.levels.white_output = 203;
  ordered_levels.levels.green = patchy::LevelsRecord{0, 222, 63, 55, 255};
  CHECK(patchy::apply_adjustment_to_color(patchy::RgbColor{87, 59, 54}, ordered_levels).green == 52);
  ordered_levels.levels = patchy::LevelsAdjustment{};
  ordered_levels.levels.white_input = 213;
  ordered_levels.levels.gamma_percent = 122;
  ordered_levels.levels.black_output = 48;
  ordered_levels.levels.red = patchy::LevelsRecord{0, 255, 47, 0, 194};
  CHECK(patchy::apply_adjustment_to_color(patchy::RgbColor{222, 199, 210}, ordered_levels).red == 199);

  // Threshold decisions use the mixed luminance, pinned by a colored pixel
  // where a per-channel map would answer differently.
  threshold.threshold.level = 128;
  const auto red_result = patchy::apply_adjustment_to_color(patchy::RgbColor{255, 0, 0}, threshold);
  CHECK(red_result.red == 0);  // luminance 76 < 128 -> black despite red = 255
  const auto green_result = patchy::apply_adjustment_to_color(patchy::RgbColor{0, 255, 0}, threshold);
  CHECK(green_result.red == 255);  // luminance 150 >= 128 -> white
  CHECK(!patchy::build_adjustment_lut(threshold).has_value());
  CHECK(patchy::adjustment_has_effect(threshold));

  posterize.posterize.levels = 4;
  const auto posterize_lut = patchy::build_adjustment_lut(posterize);
  CHECK(posterize_lut.has_value());
  for (int value = 0; value < 256; ++value) {
    const auto expected = patchy::posterize_channel_value(static_cast<std::uint8_t>(value), 4);
    CHECK(posterize_lut->red[static_cast<std::size_t>(value)] == expected);
  }
  CHECK(patchy::adjustment_has_effect(posterize));

  // Destructive catalog parity over a deterministic ramp: the two paths share
  // one formula and must stay byte-identical (posterize at the destructive
  // range's edges, threshold at the shared default).
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  for (const int levels : {2, 4, 16, 17, 255}) {
    auto adjusted = solid_rgb(16, 16, 0, 0, 0);
    auto filtered = solid_rgb(16, 16, 0, 0, 0);
    for (std::int32_t y = 0; y < 16; ++y) {
      for (std::int32_t x = 0; x < 16; ++x) {
        const auto value = static_cast<std::uint8_t>(y * 16 + x);
        auto* adjusted_px = adjusted.pixel(x, y);
        auto* filtered_px = filtered.pixel(x, y);
        adjusted_px[0] = filtered_px[0] = value;
        adjusted_px[1] = filtered_px[1] = static_cast<std::uint8_t>(255 - value);
        adjusted_px[2] = filtered_px[2] = static_cast<std::uint8_t>(value ^ 0x5A);
      }
    }
    posterize.posterize.levels = levels;
    patchy::apply_adjustment_to_pixels(adjusted, posterize);
    auto invocation = registry.default_invocation("patchy.filters.posterize");
    invocation.parameters["levels"] = static_cast<std::int64_t>(levels);
    registry.apply(invocation, filtered);
    for (std::int32_t y = 0; y < 16; ++y) {
      for (std::int32_t x = 0; x < 16; ++x) {
        CHECK(std::memcmp(adjusted.pixel(x, y), filtered.pixel(x, y), 3) == 0);
      }
    }
  }
  {
    auto adjusted = solid_rgb(16, 16, 0, 0, 0);
    auto filtered = solid_rgb(16, 16, 0, 0, 0);
    for (std::int32_t y = 0; y < 16; ++y) {
      for (std::int32_t x = 0; x < 16; ++x) {
        const auto value = static_cast<std::uint8_t>(y * 16 + x);
        auto* adjusted_px = adjusted.pixel(x, y);
        auto* filtered_px = filtered.pixel(x, y);
        adjusted_px[0] = filtered_px[0] = value;
        adjusted_px[1] = filtered_px[1] = static_cast<std::uint8_t>(255 - value);
        adjusted_px[2] = filtered_px[2] = static_cast<std::uint8_t>(value ^ 0x5A);
      }
    }
    threshold.threshold.level = 128;
    patchy::apply_adjustment_to_pixels(adjusted, threshold);
    registry.apply(registry.default_invocation("patchy.filters.threshold"), filtered);
    for (std::int32_t y = 0; y < 16; ++y) {
      for (std::int32_t x = 0; x < 16; ++x) {
        CHECK(std::memcmp(adjusted.pixel(x, y), filtered.pixel(x, y), 3) == 0);
      }
    }
  }
}

void adjustment_exposure_math_metadata_and_psd_round_trip() {
  CHECK(patchy::adjustment_kind_key(patchy::AdjustmentKind::Exposure) == "exposure");
  CHECK(patchy::adjustment_kind_from_key("exposure") == patchy::AdjustmentKind::Exposure);
  CHECK(patchy::adjustment_display_name(patchy::AdjustmentKind::Exposure) == "Exposure");

  patchy::AdjustmentSettings exposure;
  exposure.kind = patchy::AdjustmentKind::Exposure;
  CHECK(!patchy::adjustment_has_effect(exposure));
  for (int value = 0; value < 256; ++value) {
    CHECK(patchy::exposure_channel_value(static_cast<std::uint8_t>(value), exposure.exposure) == value);
  }

  // Photoshop's render of psd-tools' exposure_rgb.psd, one pixel per setting triple
  // (the whole strips agree within 1/255).
  struct Probe {
    patchy::ExposureAdjustment settings;
    patchy::RgbColor input;
    patchy::RgbColor expected;
  };
  const Probe probes[] = {
      {{-182, 1203, 100}, {72, 54, 49}, {104, 101, 100}},
      {{125, 0, 152}, {229, 211, 221}, {255, 255, 255}},
      {{-4, 4144, 44}, {162, 177, 193}, {195, 216, 240}},
      {{203, 775, 152}, {79, 88, 107}, {192, 204, 227}},
  };
  for (const auto& probe : probes) {
    exposure.exposure = probe.settings;
    CHECK(patchy::adjustment_has_effect(exposure));
    const auto result = patchy::apply_adjustment_to_color(probe.input, exposure);
    CHECK(std::abs(static_cast<int>(result.red) - static_cast<int>(probe.expected.red)) <= 1);
    CHECK(std::abs(static_cast<int>(result.green) - static_cast<int>(probe.expected.green)) <= 1);
    CHECK(std::abs(static_cast<int>(result.blue) - static_cast<int>(probe.expected.blue)) <= 1);
  }
  const auto lut = patchy::build_adjustment_lut(exposure);
  CHECK(lut.has_value());
  CHECK(lut->green[88] == patchy::exposure_channel_value(88, exposure.exposure));

  // Grayscale documents: profile-converted gray in and out of Photoshop's composite of
  // psd-tools' exposure_grayscale.psd, from strips one layer covers alone.
  struct GrayProbe {
    patchy::ExposureAdjustment settings;
    int input;
    int expected;
  };
  const GrayProbe gray_probes[] = {
      {{-182, 1203, 100}, 2, 97},   {{-182, 1203, 100}, 63, 102},  {{-182, 1203, 100}, 128, 118},
      {{-182, 1203, 100}, 200, 146}, {{-182, 1203, 100}, 248, 167}, {{125, 0, 152}, 4, 40},
      {{125, 0, 152}, 32, 93},      {{125, 0, 152}, 64, 137},      {{125, 0, 152}, 129, 212},
      {{125, 0, 152}, 171, 253},    {{125, 0, 152}, 200, 255},
  };
  for (const auto& probe : gray_probes) {
    const auto result = patchy::exposure_gray_channel_value(static_cast<std::uint8_t>(probe.input), probe.settings);
    CHECK(std::abs(static_cast<int>(result) - probe.expected) <= 1);
  }
  for (int value = 0; value < 256; ++value) {
    CHECK(patchy::exposure_gray_channel_value(static_cast<std::uint8_t>(value), patchy::ExposureAdjustment{}) == value);
  }

  // Out-of-range values clamp to Photoshop's field ranges.
  const auto clamped = patchy::clamp_exposure(patchy::ExposureAdjustment{99999, -99999, 0});
  CHECK(clamped.exposure_hundredths == 2000);
  CHECK(clamped.offset_ten_thousandths == -5000);
  CHECK(clamped.gamma_hundredths == 1);

  patchy::Document document = solid_rgb_document(1, 1, "Base", 79, 88, 107);
  patchy::Layer layer(document.allocate_layer_id(), "Exposure", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(layer, exposure);
  document.add_layer(std::move(layer));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra = psd_layer_extra_data(bytes, 1);
  const auto block = psd_layer_block_payload(extra, "expA");
  CHECK(block.has_value());
  // Photoshop's own bytes for 2.03 / 0.0775 / 1.52 (psd-tools' exposure_rgb.psd).
  const std::array<std::uint8_t, 16> expected_block{0x00, 0x01, 0x40, 0x01, 0xEB, 0x85, 0x3D, 0x9E,
                                                    0xB8, 0x52, 0x3F, 0xC2, 0x8F, 0x5C, 0x00, 0x00};
  CHECK(block->size() == expected_block.size());
  CHECK(std::equal(block->begin(), block->end(), expected_block.begin(), expected_block.end()));
  CHECK(!psd_layer_block_payload(extra, "plAD").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 2);
  const auto restored = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::Exposure);
  CHECK(restored->exposure.exposure_hundredths == 203);
  CHECK(restored->exposure.offset_ten_thousandths == 775);
  CHECK(restored->exposure.gamma_hundredths == 152);
  const auto flattened = patchy::Compositor{}.flatten_rgb8(read);
  CHECK(std::abs(static_cast<int>(flattened.pixel(0, 0)[0]) - 192) <= 1);
  CHECK(std::abs(static_cast<int>(flattened.pixel(0, 0)[1]) - 204) <= 1);
  CHECK(std::abs(static_cast<int>(flattened.pixel(0, 0)[2]) - 227) <= 1);
}

void psd_posterize_threshold_write_native_blocks_and_round_trip() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 100, 100, 100);

  patchy::AdjustmentSettings posterize;
  posterize.kind = patchy::AdjustmentKind::Posterize;
  posterize.posterize.levels = 6;
  patchy::Layer posterize_layer(document.allocate_layer_id(), "Posterize", patchy::LayerKind::Adjustment);
  posterize_layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(posterize_layer, posterize);
  document.add_layer(std::move(posterize_layer));

  patchy::AdjustmentSettings threshold;
  threshold.kind = patchy::AdjustmentKind::Threshold;
  threshold.threshold.level = 96;
  patchy::Layer threshold_layer(document.allocate_layer_id(), "Threshold", patchy::LayerKind::Adjustment);
  threshold_layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(threshold_layer, threshold);
  document.add_layer(std::move(threshold_layer));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto posterize_extra = psd_layer_extra_data(bytes, 1);
  const auto post = psd_layer_block_payload(posterize_extra, "post");
  CHECK(post.has_value());
  CHECK(post->size() == 4);
  CHECK((*post)[0] == 0 && (*post)[1] == 6 && (*post)[2] == 0 && (*post)[3] == 0);
  CHECK(!psd_layer_block_payload(posterize_extra, "plAD").has_value());
  const auto threshold_extra = psd_layer_extra_data(bytes, 2);
  const auto thrs = psd_layer_block_payload(threshold_extra, "thrs");
  CHECK(thrs.has_value());
  CHECK(thrs->size() == 4);
  CHECK((*thrs)[0] == 0 && (*thrs)[1] == 96 && (*thrs)[2] == 0 && (*thrs)[3] == 0);
  CHECK(!psd_layer_block_payload(threshold_extra, "plAD").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 3);
  const auto read_posterize = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(read_posterize.has_value());
  CHECK(read_posterize->kind == patchy::AdjustmentKind::Posterize);
  CHECK(read_posterize->posterize.levels == 6);
  const auto read_threshold = patchy::adjustment_settings_from_layer(read.layers()[2]);
  CHECK(read_threshold.has_value());
  CHECK(read_threshold->kind == patchy::AdjustmentKind::Threshold);
  CHECK(read_threshold->threshold.level == 96);
}

void psd_photoshop_posterize_threshold_fixtures_import_and_round_trip() {
  const auto posterize_path = patchy::test::committed_psd_fixture_path("photoshop-posterize.psd");
  CHECK(std::filesystem::exists(posterize_path));
  const auto posterize_doc = patchy::psd::DocumentIo::read_file(posterize_path);
  const auto* posterize_layer = find_layer_named(posterize_doc.layers(), "Posterize 1");
  CHECK(posterize_layer != nullptr);
  const auto posterize_settings = patchy::adjustment_settings_from_layer(*posterize_layer);
  CHECK(posterize_settings.has_value());
  CHECK(posterize_settings->kind == patchy::AdjustmentKind::Posterize);
  CHECK(posterize_settings->posterize.levels == 6);
  // An unedited resave re-emits the imported payload byte-for-byte.
  const auto posterize_resaved = patchy::psd::DocumentIo::write_layered_rgb8(posterize_doc);
  const auto resaved_post = psd_layer_block_payload(psd_layer_extra_data(posterize_resaved, 1), "post");
  CHECK(resaved_post.has_value());
  CHECK((*resaved_post)[1] == 6);

  const auto threshold_path = patchy::test::committed_psd_fixture_path("photoshop-threshold.psd");
  CHECK(std::filesystem::exists(threshold_path));
  const auto threshold_doc = patchy::psd::DocumentIo::read_file(threshold_path);
  const auto* threshold_layer = find_layer_named(threshold_doc.layers(), "Threshold 1");
  CHECK(threshold_layer != nullptr);
  const auto threshold_settings = patchy::adjustment_settings_from_layer(*threshold_layer);
  CHECK(threshold_settings.has_value());
  CHECK(threshold_settings->kind == patchy::AdjustmentKind::Threshold);
  CHECK(threshold_settings->threshold.level == 96);
  CHECK(threshold_layer->mask().has_value());

  // Every fixture color's luminance (117..148) sits far above level 96, so
  // Patchy's threshold decisions match Photoshop's on this file and the
  // composite comparison is exact.
  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto reference = patchy::psd::DocumentIo::read_file(threshold_path, flat_options);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(reference);
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(threshold_doc);
  const auto metrics = rgb_diff_metrics(reference_flat, patchy_flat);
  CHECK(metrics.max_channel_delta == 0);
}

void adjustment_brightness_contrast_math_lut_and_metadata_round_trip() {
  CHECK(patchy::adjustment_kind_key(patchy::AdjustmentKind::BrightnessContrast) == "brightness_contrast");
  CHECK(patchy::adjustment_kind_from_key("brightness_contrast") == patchy::AdjustmentKind::BrightnessContrast);
  CHECK(patchy::adjustment_display_name(patchy::AdjustmentKind::BrightnessContrast) == "Brightness/Contrast");

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.use_legacy = true;
  settings.brightness_contrast.brightness = 150;
  settings.brightness_contrast.contrast = -120;
  patchy::Layer layer(1, "Brightness/Contrast", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, settings);
  const auto restored = patchy::adjustment_settings_from_layer(layer);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::BrightnessContrast);
  CHECK(restored->brightness_contrast.use_legacy);
  CHECK(restored->brightness_contrast.brightness == 100);
  CHECK(restored->brightness_contrast.contrast == -100);

  // Modern mode keeps Photoshop's wider ranges through the metadata round
  // trip (brightness -150..150, contrast -50..100).
  settings.brightness_contrast.use_legacy = false;
  settings.brightness_contrast.brightness = 150;
  settings.brightness_contrast.contrast = -120;
  patchy::configure_adjustment_layer(layer, settings);
  const auto restored_modern = patchy::adjustment_settings_from_layer(layer);
  CHECK(restored_modern.has_value());
  CHECK(!restored_modern->brightness_contrast.use_legacy);
  CHECK(restored_modern->brightness_contrast.brightness == 150);
  CHECK(restored_modern->brightness_contrast.contrast == -50);

  // A layer without the use_legacy key (pre-July-2026 document) loads legacy.
  patchy::Layer old_layer(2, "Old Brightness/Contrast", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(old_layer, settings);
  old_layer.metadata().erase(patchy::kLayerMetadataAdjustmentBrightnessContrastUseLegacy);
  const auto restored_old = patchy::adjustment_settings_from_layer(old_layer);
  CHECK(restored_old.has_value());
  CHECK(restored_old->brightness_contrast.use_legacy);

  // Points pinned exactly by the PS 2026 legacy-mode ramp captures.
  CHECK(patchy::brightness_contrast_channel_value(0, 30, 0, true) == 30);  // pure brightness is a plain add
  CHECK(patchy::brightness_contrast_channel_value(250, 30, 0, true) == 255);
  CHECK(patchy::brightness_contrast_channel_value(64, 0, 50, true) == 1);  // slope 2 around the 127.5 pivot
  CHECK(patchy::brightness_contrast_channel_value(65, 0, 50, true) == 3);
  CHECK(patchy::brightness_contrast_channel_value(69, 0, 50, true) == 11);
  CHECK(patchy::brightness_contrast_channel_value(126, 0, 100, true) == 0);  // c = 100 thresholds at v + b >= 127
  CHECK(patchy::brightness_contrast_channel_value(127, 0, 100, true) == 255);
  CHECK(patchy::brightness_contrast_channel_value(176, -50, 100, true) == 0);  // brightness folds into the input
  CHECK(patchy::brightness_contrast_channel_value(177, -50, 100, true) == 255);
  // Negative contrast adds brightness to the OUTPUT (model value; PS's own
  // LUT wobbles within +/-1 of this formula).
  CHECK(patchy::brightness_contrast_channel_value(1, -40, -40, true) == 12);

  // Deliberate divergence from the byte-pinned destructive filter: positive
  // contrast uses Photoshop's 100/(100-c) slope, not the catalog's linear
  // (100+c)/100. If this ever "unifies", pinned pixels change - keep both.
  CHECK(patchy::brightness_contrast_channel_value(64, 0, 50, true) !=
        static_cast<std::uint8_t>(std::clamp(std::lround((64.0 - 128.0) * 1.5 + 128.0), 0L, 255L)));

  settings.brightness_contrast.use_legacy = true;
  settings.brightness_contrast.brightness = 20;
  settings.brightness_contrast.contrast = 35;
  const auto lut = patchy::build_adjustment_lut(settings);
  CHECK(lut.has_value());
  for (int value = 0; value < 256; ++value) {
    const auto expected =
        patchy::brightness_contrast_channel_value(static_cast<std::uint8_t>(value), 20, 35, true);
    CHECK(lut->red[static_cast<std::size_t>(value)] == expected);
    CHECK(lut->green[static_cast<std::size_t>(value)] == expected);
    CHECK(lut->blue[static_cast<std::size_t>(value)] == expected);
  }
  CHECK(patchy::adjustment_has_effect(settings));
  settings.brightness_contrast = patchy::BrightnessContrastAdjustment{};
  CHECK(!patchy::adjustment_has_effect(settings));
}

void adjustment_modern_brightness_contrast_matches_photoshop_captures() {
  // Pinned against the July 2026 Photoshop 2026 COM ramp captures behind the
  // calibrated modern model (docs/adjustments-calibration.md "Modern Brightness/Contrast";
  // capture PNGs/TIFFs live machine-local in local-test-fixtures/ps-bc-captures).
  // The (63, -12) capture below is EonKun Goodboy Chest.psd's exact setting and
  // matched byte-for-byte, so it pins full equality; the spot grid across both
  // signs, the b > 100 composition regime, the tau floor (b >= 89), and the
  // contrast range pins within the same +/-1 envelope as the legacy-mode
  // calibration (Photoshop's fixed-point LUT splits exact halves differently
  // on three of the 451 captured curves, all in ray regions with sigma ties).
  const auto modern = [](std::uint8_t value, int brightness, int contrast) {
    return patchy::brightness_contrast_channel_value(value, brightness, contrast, false);
  };

  static constexpr std::array<std::uint8_t, 256> kCapture63Neg12 = {
      0, 2, 3, 5, 6, 8, 10, 11, 13, 14, 16, 18, 19, 21, 22, 24,
      26, 27, 29, 30, 32, 33, 35, 36, 38, 40, 41, 43, 44, 46, 47, 49,
      50, 52, 53, 55, 56, 58, 59, 61, 62, 64, 65, 67, 68, 70, 71, 73,
      74, 76, 77, 79, 80, 82, 83, 84, 86, 87, 89, 90, 92, 93, 95, 96,
      97, 99, 100, 102, 103, 104, 106, 107, 109, 110, 111, 113, 114, 116, 117, 118,
      120, 121, 122, 124, 125, 127, 128, 129, 131, 132, 133, 135, 136, 137, 138, 140,
      141, 142, 144, 145, 146, 147, 149, 150, 151, 152, 154, 155, 156, 157, 158, 160,
      161, 162, 163, 164, 165, 167, 168, 169, 170, 171, 172, 173, 174, 176, 177, 178,
      179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194,
      195, 196, 197, 198, 199, 200, 200, 201, 202, 203, 204, 205, 206, 207, 207, 208,
      209, 210, 211, 212, 212, 213, 214, 215, 216, 216, 217, 218, 219, 219, 220, 221,
      221, 222, 223, 224, 224, 225, 226, 226, 227, 227, 228, 229, 229, 230, 231, 231,
      232, 232, 233, 234, 234, 235, 235, 236, 236, 237, 237, 238, 238, 239, 239, 240,
      240, 241, 241, 242, 242, 243, 243, 243, 244, 244, 245, 245, 245, 246, 246, 247,
      247, 247, 248, 248, 248, 249, 249, 249, 250, 250, 250, 251, 251, 251, 251, 252,
      252, 252, 252, 253, 253, 253, 253, 254, 254, 254, 254, 254, 254, 255, 255, 255,
  };
  for (int value = 0; value < 256; ++value) {
    CHECK(modern(static_cast<std::uint8_t>(value), 63, -12) == kCapture63Neg12[static_cast<std::size_t>(value)]);
  }

  struct CaptureSample {
    int brightness;
    int contrast;
    std::uint8_t input;
    std::uint8_t expected;
  };
  static constexpr std::array<CaptureSample, 364> kCaptureSamples = {{
      {150, 0, 0, 0}, {150, 0, 1, 3}, {150, 0, 16, 41}, {150, 0, 33, 85},
      {150, 0, 64, 162}, {150, 0, 96, 214}, {150, 0, 127, 238}, {150, 0, 128, 239},
      {150, 0, 160, 249}, {150, 0, 192, 253}, {150, 0, 224, 254}, {150, 0, 240, 255},
      {150, 0, 254, 255}, {150, 0, 255, 255}, {125, 0, 0, 0}, {125, 0, 1, 2},
      {125, 0, 16, 35}, {125, 0, 33, 73}, {125, 0, 64, 141}, {125, 0, 96, 198},
      {125, 0, 127, 229}, {125, 0, 128, 230}, {125, 0, 160, 245}, {125, 0, 192, 251},
      {125, 0, 224, 254}, {125, 0, 240, 254}, {125, 0, 254, 255}, {125, 0, 255, 255},
      {110, 0, 0, 0}, {110, 0, 1, 2}, {110, 0, 16, 32}, {110, 0, 33, 66},
      {110, 0, 64, 128}, {110, 0, 96, 185}, {110, 0, 127, 220}, {110, 0, 128, 221},
      {110, 0, 160, 240}, {110, 0, 192, 249}, {110, 0, 224, 253}, {110, 0, 240, 254},
      {110, 0, 254, 255}, {110, 0, 255, 255}, {101, 0, 0, 0}, {101, 0, 1, 2},
      {101, 0, 16, 30}, {101, 0, 33, 62}, {101, 0, 64, 121}, {101, 0, 96, 174},
      {101, 0, 127, 210}, {101, 0, 128, 211}, {101, 0, 160, 233}, {101, 0, 192, 246},
      {101, 0, 224, 252}, {101, 0, 240, 254}, {101, 0, 254, 255}, {101, 0, 255, 255},
      {100, 0, 0, 0}, {100, 0, 1, 2}, {100, 0, 16, 30}, {100, 0, 33, 62},
      {100, 0, 64, 120}, {100, 0, 96, 173}, {100, 0, 127, 208}, {100, 0, 128, 209},
      {100, 0, 160, 232}, {100, 0, 192, 245}, {100, 0, 224, 252}, {100, 0, 240, 253},
      {100, 0, 254, 255}, {100, 0, 255, 255}, {89, 0, 0, 0}, {89, 0, 1, 2},
      {89, 0, 16, 28}, {89, 0, 33, 58}, {89, 0, 64, 112}, {89, 0, 96, 164},
      {89, 0, 127, 200}, {89, 0, 128, 201}, {89, 0, 160, 227}, {89, 0, 192, 242},
      {89, 0, 224, 251}, {89, 0, 240, 253}, {89, 0, 254, 255}, {89, 0, 255, 255},
      {63, 0, 0, 0}, {63, 0, 1, 1}, {63, 0, 16, 24}, {63, 0, 33, 49},
      {63, 0, 64, 95}, {63, 0, 96, 142}, {63, 0, 127, 181}, {63, 0, 128, 182},
      {63, 0, 160, 212}, {63, 0, 192, 233}, {63, 0, 224, 248}, {63, 0, 240, 252},
      {63, 0, 254, 255}, {63, 0, 255, 255}, {25, 0, 0, 0}, {25, 0, 1, 1},
      {25, 0, 16, 19}, {25, 0, 33, 39}, {25, 0, 64, 75}, {25, 0, 96, 112},
      {25, 0, 127, 148}, {25, 0, 128, 150}, {25, 0, 160, 185}, {25, 0, 192, 216},
      {25, 0, 224, 240}, {25, 0, 240, 249}, {25, 0, 254, 255}, {25, 0, 255, 255},
      {1, 0, 0, 0}, {1, 0, 1, 1}, {1, 0, 16, 16}, {1, 0, 33, 33},
      {1, 0, 64, 64}, {1, 0, 96, 97}, {1, 0, 127, 128}, {1, 0, 128, 129},
      {1, 0, 160, 161}, {1, 0, 192, 194}, {1, 0, 224, 225}, {1, 0, 240, 241},
      {1, 0, 254, 254}, {1, 0, 255, 255}, {-1, 0, 0, 0}, {-1, 0, 1, 1},
      {-1, 0, 16, 16}, {-1, 0, 33, 33}, {-1, 0, 64, 64}, {-1, 0, 96, 95},
      {-1, 0, 127, 126}, {-1, 0, 128, 127}, {-1, 0, 160, 159}, {-1, 0, 192, 190},
      {-1, 0, 224, 223}, {-1, 0, 240, 239}, {-1, 0, 254, 254}, {-1, 0, 255, 255},
      {-25, 0, 0, 0}, {-25, 0, 1, 1}, {-25, 0, 16, 14}, {-25, 0, 33, 28},
      {-25, 0, 64, 55}, {-25, 0, 96, 82}, {-25, 0, 127, 108}, {-25, 0, 128, 109},
      {-25, 0, 160, 137}, {-25, 0, 192, 167}, {-25, 0, 224, 202}, {-25, 0, 240, 224},
      {-25, 0, 254, 252}, {-25, 0, 255, 255}, {-63, 0, 0, 0}, {-63, 0, 1, 1},
      {-63, 0, 16, 11}, {-63, 0, 33, 22}, {-63, 0, 64, 43}, {-63, 0, 96, 65},
      {-63, 0, 127, 85}, {-63, 0, 128, 86}, {-63, 0, 160, 109}, {-63, 0, 192, 138},
      {-63, 0, 224, 177}, {-63, 0, 240, 205}, {-63, 0, 254, 249}, {-63, 0, 255, 255},
      {-100, 0, 0, 0}, {-100, 0, 1, 1}, {-100, 0, 16, 9}, {-100, 0, 33, 18},
      {-100, 0, 64, 34}, {-100, 0, 96, 51}, {-100, 0, 127, 68}, {-100, 0, 128, 68},
      {-100, 0, 160, 87}, {-100, 0, 192, 111}, {-100, 0, 224, 147}, {-100, 0, 240, 177},
      {-100, 0, 254, 245}, {-100, 0, 255, 255}, {-110, 0, 0, 0}, {-110, 0, 1, 1},
      {-110, 0, 16, 8}, {-110, 0, 33, 17}, {-110, 0, 64, 32}, {-110, 0, 96, 48},
      {-110, 0, 127, 64}, {-110, 0, 128, 64}, {-110, 0, 160, 81}, {-110, 0, 192, 101},
      {-110, 0, 224, 132}, {-110, 0, 240, 160}, {-110, 0, 254, 238}, {-110, 0, 255, 255},
      {-125, 0, 0, 0}, {-125, 0, 1, 0}, {-125, 0, 16, 7}, {-125, 0, 33, 15},
      {-125, 0, 64, 29}, {-125, 0, 96, 44}, {-125, 0, 127, 58}, {-125, 0, 128, 58},
      {-125, 0, 160, 73}, {-125, 0, 192, 92}, {-125, 0, 224, 120}, {-125, 0, 240, 147},
      {-125, 0, 254, 228}, {-125, 0, 255, 255}, {-150, 0, 0, 0}, {-150, 0, 1, 0},
      {-150, 0, 16, 6}, {-150, 0, 33, 13}, {-150, 0, 64, 25}, {-150, 0, 96, 37},
      {-150, 0, 127, 49}, {-150, 0, 128, 50}, {-150, 0, 160, 63}, {-150, 0, 192, 79},
      {-150, 0, 224, 106}, {-150, 0, 240, 131}, {-150, 0, 254, 214}, {-150, 0, 255, 255},
      {0, 100, 0, 0}, {0, 100, 1, 0}, {0, 100, 16, 5}, {0, 100, 33, 14},
      {0, 100, 64, 40}, {0, 100, 96, 78}, {0, 100, 127, 127}, {0, 100, 128, 128},
      {0, 100, 160, 178}, {0, 100, 192, 216}, {0, 100, 224, 242}, {0, 100, 240, 250},
      {0, 100, 254, 255}, {0, 100, 255, 255}, {0, 75, 0, 0}, {0, 75, 1, 0},
      {0, 75, 16, 8}, {0, 75, 33, 19}, {0, 75, 64, 46}, {0, 75, 96, 82},
      {0, 75, 127, 127}, {0, 75, 128, 128}, {0, 75, 160, 174}, {0, 75, 192, 210},
      {0, 75, 224, 237}, {0, 75, 240, 248}, {0, 75, 254, 255}, {0, 75, 255, 255},
      {0, 50, 0, 0}, {0, 50, 1, 1}, {0, 50, 16, 11}, {0, 50, 33, 24},
      {0, 50, 64, 52}, {0, 50, 96, 87}, {0, 50, 127, 127}, {0, 50, 128, 128},
      {0, 50, 160, 169}, {0, 50, 192, 204}, {0, 50, 224, 233}, {0, 50, 240, 245},
      {0, 50, 254, 254}, {0, 50, 255, 255}, {0, 25, 0, 0}, {0, 25, 1, 1},
      {0, 25, 16, 13}, {0, 25, 33, 28}, {0, 25, 64, 58}, {0, 25, 96, 91},
      {0, 25, 127, 127}, {0, 25, 128, 128}, {0, 25, 160, 165}, {0, 25, 192, 198},
      {0, 25, 224, 228}, {0, 25, 240, 243}, {0, 25, 254, 254}, {0, 25, 255, 255},
      {0, -12, 0, 0}, {0, -12, 1, 1}, {0, -12, 16, 17}, {0, -12, 33, 35},
      {0, -12, 64, 67}, {0, -12, 96, 98}, {0, -12, 127, 127}, {0, -12, 128, 128},
      {0, -12, 160, 158}, {0, -12, 192, 189}, {0, -12, 224, 222}, {0, -12, 240, 239},
      {0, -12, 254, 254}, {0, -12, 255, 255}, {0, -50, 0, 0}, {0, -50, 1, 1},
      {0, -50, 16, 21}, {0, -50, 33, 42}, {0, -50, 64, 76}, {0, -50, 96, 105},
      {0, -50, 127, 127}, {0, -50, 128, 128}, {0, -50, 160, 151}, {0, -50, 192, 180},
      {0, -50, 224, 215}, {0, -50, 240, 235}, {0, -50, 254, 254}, {0, -50, 255, 255},
      {63, 50, 0, 0}, {63, 50, 1, 1}, {63, 50, 16, 16}, {63, 50, 33, 38},
      {63, 50, 64, 86}, {63, 50, 96, 147}, {63, 50, 127, 192}, {63, 50, 128, 193},
      {63, 50, 160, 223}, {63, 50, 192, 240}, {63, 50, 224, 250}, {63, 50, 240, 253},
      {63, 50, 254, 255}, {63, 50, 255, 255}, {100, -50, 0, 0}, {100, -50, 1, 3},
      {100, -50, 16, 39}, {100, -50, 33, 74}, {100, -50, 64, 123}, {100, -50, 96, 162},
      {100, -50, 127, 197}, {100, -50, 128, 198}, {100, -50, 160, 225}, {100, -50, 192, 242},
      {100, -50, 224, 250}, {100, -50, 240, 253}, {100, -50, 254, 255}, {100, -50, 255, 255},
      {-100, 100, 0, 0}, {-100, 100, 1, 0}, {-100, 100, 16, 2}, {-100, 100, 33, 6},
      {-100, 100, 64, 15}, {-100, 100, 96, 28}, {-100, 100, 127, 43}, {-100, 100, 128, 44},
      {-100, 100, 160, 66}, {-100, 100, 192, 100}, {-100, 100, 224, 159}, {-100, 100, 240, 200},
      {-100, 100, 254, 252}, {-100, 100, 255, 255}, {50, 25, 0, 0}, {50, 25, 1, 1},
      {50, 25, 16, 18}, {50, 25, 33, 40}, {50, 25, 64, 83}, {50, 25, 96, 132},
      {50, 25, 127, 175}, {50, 25, 128, 177}, {50, 25, 160, 209}, {50, 25, 192, 232},
      {50, 25, 224, 247}, {50, 25, 240, 252}, {50, 25, 254, 255}, {50, 25, 255, 255},
  }};
  int exact = 0;
  for (const auto& sample : kCaptureSamples) {
    const auto actual = modern(sample.input, sample.brightness, sample.contrast);
    CHECK(std::abs(static_cast<int>(actual) - static_cast<int>(sample.expected)) <= 1);
    exact += actual == sample.expected;
  }
  // Only the b = -110 sigma = 1/2 rounding ties may differ; everything else is
  // byte-exact. Guard against silent drift toward the tolerance.
  CHECK(exact >= static_cast<int>(kCaptureSamples.size()) - 8);

  // The modern LUT rides the shared channel-separable fast path bit-identically.
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.brightness = 63;
  settings.brightness_contrast.contrast = -12;
  const auto lut = patchy::build_adjustment_lut(settings);
  CHECK(lut.has_value());
  for (int value = 0; value < 256; ++value) {
    CHECK(lut->red[static_cast<std::size_t>(value)] == kCapture63Neg12[static_cast<std::size_t>(value)]);
  }
}

void psd_brightness_contrast_writes_native_brit_only_and_round_trips() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 100, 100, 100);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.use_legacy = true;
  settings.brightness_contrast.brightness = 30;
  settings.brightness_contrast.contrast = -20;
  patchy::Layer adjustment(document.allocate_layer_id(), "Brightness/Contrast", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra = psd_layer_extra_data(bytes, 1);
  const auto brit = psd_layer_block_payload(extra, "brit");
  CHECK(brit.has_value());
  CHECK(brit->size() == 8);
  // Photoshop 2026's legacy-mode shape: brightness i16, contrast i16,
  // mean 127, lab 0, pad 0.
  const std::array<std::uint8_t, 8> expected{0x00, 0x1E, 0xFF, 0xEC, 0x00, 0x7F, 0x00, 0x00};
  CHECK(std::equal(brit->begin(), brit->end(), expected.begin()));
  CHECK(!psd_layer_block_payload(extra, "CgEd").has_value());
  CHECK(!psd_layer_block_payload(extra, "plAD").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  const auto restored = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::BrightnessContrast);
  CHECK(restored->brightness_contrast.use_legacy);
  CHECK(restored->brightness_contrast.brightness == 30);
  CHECK(restored->brightness_contrast.contrast == -20);
}

void psd_brightness_contrast_modern_writes_cged_and_round_trips() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 100, 100, 100);

  // Patchy-authored modern settings (the default mode, like Photoshop's):
  // values ride the CgEd descriptor beside Photoshop's all-zero compatibility
  // 'brit', including values beyond the legacy ranges.
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.brightness = 135;
  settings.brightness_contrast.contrast = -35;
  patchy::Layer adjustment(document.allocate_layer_id(), "Brightness/Contrast", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra = psd_layer_extra_data(bytes, 1);
  const auto brit = psd_layer_block_payload(extra, "brit");
  CHECK(brit.has_value());
  CHECK(brit->size() == 8);
  CHECK(std::all_of(brit->begin(), brit->end(), [](std::uint8_t byte) { return byte == 0; }));
  const auto descriptor = psd_layer_block_payload(extra, "CgEd");
  CHECK(descriptor.has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  const auto restored = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::BrightnessContrast);
  CHECK(!restored->brightness_contrast.use_legacy);
  CHECK(restored->brightness_contrast.brightness == 135);
  CHECK(restored->brightness_contrast.contrast == -35);
}

void psd_photoshop_brightness_contrast_fixtures_import_edit_and_preserve() {
  // Legacy fixture: 'brit' only, exact parameter recovery, and a composite
  // match within the calibrated +/-1 envelope.
  const auto legacy_path = patchy::test::committed_psd_fixture_path("photoshop-brightness-contrast-legacy.psd");
  CHECK(std::filesystem::exists(legacy_path));
  const auto legacy_doc = patchy::psd::DocumentIo::read_file(legacy_path);
  const auto* legacy_layer = find_layer_named(legacy_doc.layers(), "Brightness/Contrast 1");
  CHECK(legacy_layer != nullptr);
  const auto legacy_settings = patchy::adjustment_settings_from_layer(*legacy_layer);
  CHECK(legacy_settings.has_value());
  CHECK(legacy_settings->kind == patchy::AdjustmentKind::BrightnessContrast);
  CHECK(legacy_settings->brightness_contrast.use_legacy);
  CHECK(legacy_settings->brightness_contrast.brightness == 30);
  CHECK(legacy_settings->brightness_contrast.contrast == -20);

  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto legacy_reference = patchy::psd::DocumentIo::read_file(legacy_path, flat_options);
  const auto reference_flat = patchy::Compositor{}.flatten_rgb8(legacy_reference);
  const auto patchy_flat = patchy::Compositor{}.flatten_rgb8(legacy_doc);
  const auto metrics = rgb_diff_metrics(reference_flat, patchy_flat);
  CHECK(metrics.max_channel_delta <= 1);

  // Unedited resave re-emits the imported 'brit' byte-for-byte.
  const auto legacy_original_brit =
      psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(legacy_doc), 1),
                              "brit");
  CHECK(legacy_original_brit.has_value());
  const std::array<std::uint8_t, 8> legacy_expected{0x00, 0x1E, 0xFF, 0xEC, 0x00, 0x7F, 0x00, 0x00};
  CHECK(legacy_original_brit->size() == 8);
  CHECK(std::equal(legacy_original_brit->begin(), legacy_original_brit->end(), legacy_expected.begin()));

  // Modern fixture: the CgEd descriptor is authoritative (the compatibility
  // 'brit' beside it is all zeros) and renders with the calibrated modern
  // algorithm, matching Photoshop's embedded composite.
  const auto modern_path = patchy::test::committed_psd_fixture_path("photoshop-brightness-contrast-modern.psd");
  CHECK(std::filesystem::exists(modern_path));
  const auto modern_doc = patchy::psd::DocumentIo::read_file(modern_path);
  const auto* modern_layer = find_layer_named(modern_doc.layers(), "Brightness/Contrast 1");
  CHECK(modern_layer != nullptr);
  const auto modern_settings = patchy::adjustment_settings_from_layer(*modern_layer);
  CHECK(modern_settings.has_value());
  CHECK(!modern_settings->brightness_contrast.use_legacy);
  CHECK(modern_settings->brightness_contrast.brightness == 40);
  CHECK(modern_settings->brightness_contrast.contrast == 25);

  patchy::psd::ReadOptions modern_flat_options;
  modern_flat_options.prefer_flat_composite = true;
  const auto modern_reference = patchy::psd::DocumentIo::read_file(modern_path, modern_flat_options);
  const auto modern_reference_flat = patchy::Compositor{}.flatten_rgb8(modern_reference);
  const auto modern_patchy_flat = patchy::Compositor{}.flatten_rgb8(modern_doc);
  const auto modern_metrics = rgb_diff_metrics(modern_reference_flat, modern_patchy_flat);
  CHECK(modern_metrics.max_channel_delta <= 1);

  // Unedited: both original blocks survive byte-for-byte.
  const auto modern_resaved = patchy::psd::DocumentIo::write_layered_rgb8(modern_doc);
  const auto modern_extra = psd_layer_extra_data(modern_resaved, 1);
  const auto modern_brit = psd_layer_block_payload(modern_extra, "brit");
  CHECK(modern_brit.has_value());
  CHECK(std::all_of(modern_brit->begin(), modern_brit->end(), [](std::uint8_t byte) { return byte == 0; }));
  CHECK(psd_layer_block_payload(modern_extra, "CgEd").has_value());

  // A modern edit keeps the values on a regenerated CgEd descriptor (with the
  // all-zero compatibility brit), including values beyond the legacy ranges.
  auto edited_doc = patchy::psd::DocumentIo::read_file(modern_path);
  auto* edited_layer = edited_doc.find_layer(find_layer_named(edited_doc.layers(), "Brightness/Contrast 1")->id());
  CHECK(edited_layer != nullptr);
  auto edited_settings = *patchy::adjustment_settings_from_layer(*edited_layer);
  edited_settings.brightness_contrast.brightness = -130;
  edited_settings.brightness_contrast.contrast = 60;
  patchy::configure_adjustment_layer(*edited_layer, edited_settings);
  const auto edited_resaved = patchy::psd::DocumentIo::write_layered_rgb8(edited_doc);
  const auto edited_extra = psd_layer_extra_data(edited_resaved, 1);
  const auto edited_brit = psd_layer_block_payload(edited_extra, "brit");
  CHECK(edited_brit.has_value());
  CHECK(edited_brit->size() == 8);
  CHECK(std::all_of(edited_brit->begin(), edited_brit->end(), [](std::uint8_t byte) { return byte == 0; }));
  CHECK(psd_layer_block_payload(edited_extra, "CgEd").has_value());
  const auto edited_read = patchy::psd::DocumentIo::read(edited_resaved);
  const auto edited_restored =
      patchy::adjustment_settings_from_layer(*find_layer_named(edited_read.layers(), "Brightness/Contrast 1"));
  CHECK(edited_restored.has_value());
  CHECK(!edited_restored->brightness_contrast.use_legacy);
  CHECK(edited_restored->brightness_contrast.brightness == -130);
  CHECK(edited_restored->brightness_contrast.contrast == 60);

  // Switching an imported modern layer to legacy regenerates a value-carrying
  // brit plus a CgEd with useLegacy = true, exactly Photoshop's legacy-save
  // shape for a file that carried a descriptor.
  auto legacy_switch_doc = patchy::psd::DocumentIo::read_file(modern_path);
  auto* legacy_switch_layer =
      legacy_switch_doc.find_layer(find_layer_named(legacy_switch_doc.layers(), "Brightness/Contrast 1")->id());
  auto legacy_switch_settings = *patchy::adjustment_settings_from_layer(*legacy_switch_layer);
  legacy_switch_settings.brightness_contrast.use_legacy = true;
  legacy_switch_settings.brightness_contrast.brightness = -15;
  legacy_switch_settings.brightness_contrast.contrast = 60;
  patchy::configure_adjustment_layer(*legacy_switch_layer, legacy_switch_settings);
  const auto legacy_switch_resaved = patchy::psd::DocumentIo::write_layered_rgb8(legacy_switch_doc);
  const auto legacy_switch_extra = psd_layer_extra_data(legacy_switch_resaved, 1);
  const auto legacy_switch_brit = psd_layer_block_payload(legacy_switch_extra, "brit");
  CHECK(legacy_switch_brit.has_value());
  const std::array<std::uint8_t, 8> legacy_switch_expected{0xFF, 0xF1, 0x00, 0x3C, 0x00, 0x7F, 0x00, 0x00};
  CHECK(legacy_switch_brit->size() == 8);
  CHECK(std::equal(legacy_switch_brit->begin(), legacy_switch_brit->end(), legacy_switch_expected.begin()));
  CHECK(psd_layer_block_payload(legacy_switch_extra, "CgEd").has_value());
  const auto legacy_switch_read = patchy::psd::DocumentIo::read(legacy_switch_resaved);
  const auto legacy_switch_restored = patchy::adjustment_settings_from_layer(
      *find_layer_named(legacy_switch_read.layers(), "Brightness/Contrast 1"));
  CHECK(legacy_switch_restored.has_value());
  CHECK(legacy_switch_restored->brightness_contrast.use_legacy);
  CHECK(legacy_switch_restored->brightness_contrast.brightness == -15);
  CHECK(legacy_switch_restored->brightness_contrast.contrast == 60);
}

void psd_color_balance_writes_native_blnc_only_and_round_trips() {
  patchy::Document document = solid_rgb_document(1, 1, "Base", 100, 100, 100);

  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::ColorBalance;
  settings.color_balance = patchy::ColorBalanceAdjustment{45, -25, 35};
  patchy::Layer adjustment(document.allocate_layer_id(), "Color Balance", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(adjustment, settings);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra = psd_layer_extra_data(bytes, 1);
  const auto blnc = psd_layer_block_payload(extra, "blnc");
  CHECK(blnc.has_value());
  CHECK(blnc->size() == 20);
  // PS 2026's midtones-only shape: zero shadows, the model triple as
  // midtones, zero highlights, preserve luminosity off.
  const std::array<std::uint8_t, 20> expected{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2D, 0xFF, 0xE7,
                                              0x00, 0x23, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(std::equal(blnc->begin(), blnc->end(), expected.begin()));
  // A plAD-only Color Balance opened in Photoshop as an opaque white NORMAL
  // raster layer; the private block is gone for good.
  CHECK(!psd_layer_block_payload(extra, "plAD").has_value());

  const auto read = patchy::psd::DocumentIo::read(bytes);
  const auto restored = patchy::adjustment_settings_from_layer(read.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->kind == patchy::AdjustmentKind::ColorBalance);
  CHECK(restored->color_balance.cyan_red == 45);
  CHECK(restored->color_balance.magenta_green == -25);
  CHECK(restored->color_balance.yellow_blue == 35);
}

void psd_legacy_plad_color_balance_migrates_to_native_blnc() {
  patchy::psd::BigEndianWriter writer;
  writer.write_bytes(std::array<std::uint8_t, 4>{'P', 'L', 'A', 'D'});
  writer.write_u16(4);
  writer.write_u8(3);  // Color Balance.
  const auto write_i32 = [&writer](int value) { writer.write_u32(static_cast<std::uint32_t>(value)); };
  for (int channel = 0; channel < 4; ++channel) {
    write_i32(0);
    write_i32(255);
    write_i32(100);
    write_i32(0);
    write_i32(255);
  }
  write_i32(0);    // Levels channel.
  write_i32(0);    // Curve shadow output.
  write_i32(128);  // Curve midtone output.
  write_i32(255);  // Curve highlight output.
  write_i32(0);    // Hue shift.
  write_i32(0);    // Saturation delta.
  write_i32(0);    // Lightness delta.
  write_i32(50);   // Cyan/red.
  write_i32(-10);  // Magenta/green.
  write_i32(20);   // Yellow/blue.
  write_i32(0);    // Colorize disabled.
  write_i32(0);
  write_i32(25);
  write_i32(0);

  const auto bytes = single_adjustment_layer_psd({{{'p', 'l', 'A', 'D'}, writer.bytes()}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 1);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::ColorBalance);
  CHECK(settings->color_balance.cyan_red == 50);

  const auto migrated = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto migrated_extra = psd_layer_extra_data(migrated, 0);
  CHECK(!psd_layer_block_payload(migrated_extra, "plAD").has_value());
  const auto blnc = psd_layer_block_payload(migrated_extra, "blnc");
  CHECK(blnc.has_value());
  const auto migrated_settings =
      patchy::adjustment_settings_from_layer(patchy::psd::DocumentIo::read(migrated).layers().front());
  CHECK(migrated_settings.has_value());
  CHECK(migrated_settings->kind == patchy::AdjustmentKind::ColorBalance);
  CHECK(migrated_settings->color_balance.cyan_red == 50);
  CHECK(migrated_settings->color_balance.magenta_green == -10);
  CHECK(migrated_settings->color_balance.yellow_blue == 20);
}

void psd_photoshop_color_balance_fixtures_import_patch_and_preserve() {
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-color-balance.psd");
  CHECK(std::filesystem::exists(path));
  std::vector<std::string> notices;
  patchy::psd::ReadOptions options;
  options.notices = &notices;
  const auto document = patchy::psd::DocumentIo::read_file(path, options);
  const auto* layer = find_layer_named(document.layers(), "Color Balance 1");
  CHECK(layer != nullptr);
  const auto settings = patchy::adjustment_settings_from_layer(*layer);
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::ColorBalance);
  CHECK(settings->color_balance.cyan_red == 45);
  CHECK(settings->color_balance.magenta_green == -25);
  CHECK(settings->color_balance.yellow_blue == 35);
  CHECK(!settings->color_balance.shadows.has_effect());
  CHECK(!settings->color_balance.highlights.has_effect());
  CHECK(!settings->color_balance.preserve_luminosity);
  // Unedited resave is byte-identical (patching identical midtones is a no-op).
  const auto resaved = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 1), "blnc");
  CHECK(resaved.has_value());
  const std::array<std::uint8_t, 20> expected{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2D, 0xFF, 0xE7,
                                              0x00, 0x23, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(resaved->size() == 20);
  CHECK(std::equal(resaved->begin(), resaved->end(), expected.begin()));

  // The full fixture carries shadows, highlights and Preserve Luminosity; all of it
  // imports and renders (#250).
  const auto full_path = patchy::test::committed_psd_fixture_path("photoshop-color-balance-full.psd");
  CHECK(std::filesystem::exists(full_path));
  std::vector<std::string> full_notices;
  patchy::psd::ReadOptions full_options;
  full_options.notices = &full_notices;
  auto full_document = patchy::psd::DocumentIo::read_file(full_path, full_options);
  const auto* full_layer = find_layer_named(full_document.layers(), "Color Balance 1");
  CHECK(full_layer != nullptr);
  const auto full_settings = patchy::adjustment_settings_from_layer(*full_layer);
  CHECK(full_settings.has_value());
  CHECK(full_settings->color_balance.cyan_red == 45);
  CHECK((full_settings->color_balance.shadows == patchy::ColorBalanceTone{-10, 5, 15}));
  CHECK((full_settings->color_balance.highlights == patchy::ColorBalanceTone{-30, 20, -5}));
  CHECK(full_settings->color_balance.preserve_luminosity);
  CHECK(std::none_of(full_notices.begin(), full_notices.end(), [](const std::string& notice) {
    return notice.find("Color Balance") != std::string::npos;
  }));
  const auto full_original{psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(full_document), 1), "blnc")};
  CHECK(full_original.has_value());
  const std::array<std::uint8_t, 20> full_expected{0xFF, 0xF6, 0x00, 0x05, 0x00, 0x0F, 0x00, 0x2D, 0xFF, 0xE7,
                                                   0x00, 0x23, 0xFF, 0xE2, 0x00, 0x14, 0xFF, 0xFB, 0x01, 0x00};
  CHECK(full_original->size() == 20);
  CHECK(std::equal(full_original->begin(), full_original->end(), full_expected.begin()));

  // A midtones edit rewrites the midtones bytes; shadows, highlights and the
  // Preserve Luminosity byte carry the model's (unchanged) values.
  auto* editable = full_document.find_layer(full_layer->id());
  CHECK(editable != nullptr);
  auto edited_settings = *full_settings;
  edited_settings.color_balance.set_tone(patchy::ColorBalanceToneRange::Midtones,
                                         patchy::ColorBalanceTone{-60, 15, 0});
  patchy::configure_adjustment_layer(*editable, edited_settings);
  const auto edited = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(full_document), 1), "blnc");
  CHECK(edited.has_value());
  const std::array<std::uint8_t, 20> edited_expected{0xFF, 0xF6, 0x00, 0x05, 0x00, 0x0F, 0xFF, 0xC4, 0x00, 0x0F,
                                                     0x00, 0x00, 0xFF, 0xE2, 0x00, 0x14, 0xFF, 0xFB, 0x01, 0x00};
  CHECK(edited->size() == 20);
  CHECK(std::equal(edited->begin(), edited->end(), edited_expected.begin()));
}

// Photoshop 2026's Color Balance, read back from a COM probe (#250; method and model in
// docs/adjustments-calibration.md, "Color Balance"). Each row applies its shadows, midtones
// and highlights triples, with or without Preserve Luminosity, to the same four colors.
void color_balance_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    Triple shadows;
    Triple midtones;
    Triple highlights;
    bool preserve;
    std::array<Triple, 4> expected;
  };
  const std::array<Triple, 4> inputs{{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}}};
  const std::array<Row, 16> rows{{
      {{100, 0, 0}, {0, 0, 0}, {0, 0, 0}, false, {{{37, 68, 204}, {163, 136, 136}, {81, 170, 238}, {218, 102, 34}}}},
      {{100, 0, 0}, {0, 0, 0}, {0, 0, 0}, true, {{{17, 0, 171}, {136, 59, 59}, {51, 115, 227}, {204, 3, 0}}}},
      {{-100, 0, 0}, {0, 0, 0}, {0, 0, 0}, false, {{{0, 68, 204}, {32, 136, 136}, {0, 170, 238}, {145, 102, 34}}}},
      {{-100, 0, 0}, {0, 0, 0}, {0, 0, 0}, true, {{{0, 68, 204}, {59, 136, 136}, {0, 170, 238}, {171, 102, 34}}}},
      {{0, 0, 0}, {100, 0, 0}, {0, 0, 0}, false, {{{58, 68, 204}, {186, 136, 136}, {114, 170, 238}, {228, 102, 34}}}},
      {{0, 0, 0}, {100, 0, 0}, {0, 0, 0}, true, {{{37, 40, 186}, {163, 105, 105}, {81, 144, 231}, {218, 70, 15}}}},
      {{0, 0, 0}, {-100, 0, 0}, {0, 0, 0}, false, {{{1, 68, 204}, {73, 136, 136}, {10, 170, 238}, {163, 102, 34}}}},
      {{0, 0, 0}, {-100, 0, 0}, {0, 0, 0}, true, {{{6, 100, 218}, {105, 163, 163}, {26, 191, 243}, {186, 133, 61}}}},
      {{0, 0, 0}, {0, 0, 0}, {100, 0, 0}, false, {{{53, 68, 204}, {233, 136, 136}, {116, 170, 238}, {255, 102, 34}}}},
      {{0, 0, 0}, {0, 0, 0}, {100, 0, 0}, true, {{{28, 68, 204}, {224, 136, 136}, {84, 170, 238}, {255, 102, 34}}}},
      {{0, 0, 0}, {0, 0, 0}, {-100, 0, 0}, false, {{{6, 68, 204}, {105, 136, 136}, {26, 170, 238}, {186, 102, 34}}}},
      {{0, 0, 0}, {0, 0, 0}, {-100, 0, 0}, true, {{{17, 112, 255}, {136, 224, 224}, {51, 255, 255}, {204, 168, 56}}}},
      {{0, 0, 0}, {16, -21, 33}, {38, 35, 38}, false,
       {{{34, 76, 244}, {177, 156, 184}, {82, 195, 255}, {243, 115, 70}}}},
      {{0, 0, 0}, {16, -21, 33}, {38, 35, 38}, true,
       {{{20, 52, 214}, {144, 120, 154}, {58, 156, 243}, {209, 85, 48}}}},
      {{-40, 25, 60}, {30, -50, 10}, {-20, 45, -70}, false,
       {{{0, 73, 206}, {114, 157, 139}, {13, 201, 239}, {195, 114, 37}}}},
      {{-40, 25, 60}, {30, -50, 10}, {-20, 45, -70}, true,
       {{{0, 55, 210}, {113, 242, 148}, {0, 255, 240}, {253, 142, 44}}}},
  }};
  const auto tone = [](const Triple& value) { return patchy::ColorBalanceTone{value[0], value[1], value[2]}; };
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::ColorBalance;
    settings.color_balance.shadows = tone(row.shadows);
    settings.color_balance.set_tone(patchy::ColorBalanceToneRange::Midtones, tone(row.midtones));
    settings.color_balance.highlights = tone(row.highlights);
    settings.color_balance.preserve_luminosity = row.preserve;
    // Both modes stay per channel, so the LUT path exists and must agree.
    const auto lut = patchy::build_adjustment_lut(settings);
    CHECK(lut.has_value());
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const auto& expected = row.expected[index];
      CHECK(adjusted.red == expected[0]);
      CHECK(adjusted.green == expected[1]);
      CHECK(adjusted.blue == expected[2]);
      CHECK(lut->red[color.red] == adjusted.red);
      CHECK(lut->green[color.green] == adjusted.green);
      CHECK(lut->blue[color.blue] == adjusted.blue);
      // The deep path is the same transfer without the 8-bit point rounding.
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(static_cast<double>(deep_out[c]) - expected[c]) <= 1.5);
      }
    }
  }
}

// The committed Photoshop fixtures render to Photoshop's own composite: one with midtones
// only, one with all three tone ranges and Preserve Luminosity (#250). The artifact shows
// each swatch as Photoshop's composite (upper half) over Patchy's render (lower half).
void color_balance_fixtures_render_like_photoshop() {
  using Triple = std::array<int, 3>;
  const std::array<std::pair<const char*, std::array<Triple, 8>>, 2> fixtures{{
      {"photoshop-color-balance.psd",
       {{{32, 237, 34}, {72, 208, 50}, {104, 180, 64}, {133, 152, 77}, {160, 125, 90}, {186, 99, 102},
         {210, 74, 114}, {233, 50, 126}}}},
      {"photoshop-color-balance-full.psd",
       {{{0, 255, 33}, {37, 255, 48}, {76, 230, 64}, {111, 190, 78}, {143, 152, 91}, {172, 115, 105},
         {201, 82, 118}, {229, 50, 131}}}},
  }};
  constexpr std::int32_t kCell = 24;
  patchy::Document artifact(8 * kCell, 4 * kCell, patchy::PixelFormat::rgb8());
  patchy::PixelBuffer strip(8 * kCell, 4 * kCell, patchy::PixelFormat::rgb8());
  std::vector<patchy::PixelBuffer> renders;
  for (std::size_t row = 0; row < fixtures.size(); ++row) {
    const auto document =
        patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path(fixtures[row].first));
    renders.push_back(patchy::Compositor{}.flatten_rgb8(document));
    for (std::int32_t x = 0; x < 8 * kCell; ++x) {
      for (std::int32_t y = 0; y < 2 * kCell; ++y) {
        const auto swatch = static_cast<std::size_t>(x / kCell);
        auto* out = strip.pixel(x, static_cast<std::int32_t>(row) * 2 * kCell + y);
        const auto* rendered = renders.back().pixel(static_cast<std::int32_t>(swatch), 3);
        for (std::size_t c = 0; c < 3U; ++c) {
          out[c] = y < kCell ? static_cast<std::uint8_t>(fixtures[row].second[swatch][c]) : rendered[c];
        }
      }
    }
  }
  artifact.add_pixel_layer("Photoshop over Patchy", std::move(strip));
  patchy::test::write_bmp_artifact("color_balance_vs_photoshop", artifact);
  for (std::size_t row = 0; row < fixtures.size(); ++row) {
    for (std::int32_t x = 0; x < 8; ++x) {
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(static_cast<int>(renders[row].pixel(x, 3)[c]) == fixtures[row].second[static_cast<std::size_t>(x)][c]);
      }
    }
  }
}

// All three tone ranges and Preserve Luminosity survive layer metadata and the native
// 'blnc' block; a 12-byte payload of the older midtones-only shape still reads (#250).
void color_balance_tones_round_trip_metadata_and_blnc() {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::ColorBalance;
  settings.color_balance.shadows = {-40, 25, 60};
  settings.color_balance.set_tone(patchy::ColorBalanceToneRange::Midtones, {30, -50, 10});
  settings.color_balance.highlights = {-20, 45, -70};
  settings.color_balance.preserve_luminosity = true;

  patchy::Document document = solid_rgb_document(2, 2, "Base", 136, 136, 136);
  patchy::Layer adjustment(document.allocate_layer_id(), "Color Balance", patchy::LayerKind::Adjustment);
  adjustment.set_bounds(patchy::Rect::from_size(2, 2));
  patchy::configure_adjustment_layer(adjustment, settings);
  const auto from_metadata = patchy::adjustment_settings_from_layer(adjustment);
  CHECK(from_metadata.has_value());
  CHECK(from_metadata->color_balance == settings.color_balance);
  document.add_layer(std::move(adjustment));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto blnc = psd_layer_block_payload(psd_layer_extra_data(bytes, 1), "blnc");
  CHECK(blnc.has_value());
  const std::array<std::uint8_t, 20> expected{0xFF, 0xD8, 0x00, 0x19, 0x00, 0x3C, 0x00, 0x1E, 0xFF, 0xCE,
                                              0x00, 0x0A, 0xFF, 0xEC, 0x00, 0x2D, 0xFF, 0xBA, 0x01, 0x00};
  CHECK(blnc->size() == expected.size());
  CHECK(std::equal(blnc->begin(), blnc->end(), expected.begin()));
  const auto reread = patchy::psd::DocumentIo::read(bytes);
  const auto restored = patchy::adjustment_settings_from_layer(reread.layers()[1]);
  CHECK(restored.has_value());
  CHECK(restored->color_balance == settings.color_balance);
  const auto flattened = patchy::Compositor{}.flatten_rgb8(reread);
  CHECK(flattened.pixel(0, 0)[0] == 113);  // Photoshop's value for gray 136 (calibration table)
  CHECK(flattened.pixel(0, 0)[1] == 242);
  CHECK(flattened.pixel(0, 0)[2] == 148);

  const std::vector<std::uint8_t> short_payload{0x00, 0x05, 0x00, 0x00, 0x00, 0x00,
                                                0x00, 0x2D, 0xFF, 0xE7, 0x00, 0x23};
  const auto short_document =
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'b', 'l', 'n', 'c'}, short_payload}}));
  const auto short_settings = patchy::adjustment_settings_from_layer(short_document.layers().front());
  CHECK(short_settings.has_value());
  CHECK((short_settings->color_balance.shadows == patchy::ColorBalanceTone{5, 0, 0}));
  CHECK((short_settings->color_balance.tone(patchy::ColorBalanceToneRange::Midtones) ==
         patchy::ColorBalanceTone{45, -25, 35}));
  CHECK(!short_settings->color_balance.highlights.has_effect());
  CHECK(!short_settings->color_balance.preserve_luminosity);
}

// Photoshop adjustment settings Patchy cannot apply import as empty placeholder layers that
// name their kind, raise one import notice, render nothing, and write their native block
// back byte for byte (#250).
void psd_unsupported_adjustments_import_as_placeholders_and_round_trip() {
  // Every #250 kind has a real implementation now, but a block its parser does not read
  // (this 8-byte stub) still imports as a placeholder.
  const std::array<std::pair<std::array<char, 4>, const char*>, 9> kinds{{
      {{'c', 'l', 'r', 'd'}, "clarity_dehaze"},
      {{'g', 'r', 'n', 'A'}, "grain"},
      {{'v', 'i', 'b', 'A'}, "vibrance"},
      {{'b', 'l', 'w', 'h'}, "black_white"},
      {{'p', 'h', 'f', 'l'}, "photo_filter"},
      {{'m', 'i', 'x', 'r'}, "channel_mixer"},
      {{'c', 'l', 'r', 'L'}, "color_lookup"},
      {{'g', 'r', 'd', 'm'}, "gradient_map"},
      {{'s', 'e', 'l', 'c'}, "selective_color"},
  }};
  const std::vector<std::uint8_t> payload{0x00, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
  for (const auto& [key, kind] : kinds) {
    const auto bytes = single_adjustment_layer_psd({{key, payload}});
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    const auto document = patchy::psd::DocumentIo::read(bytes, options);
    CHECK(document.layers().size() == 1);
    const auto& layer = document.layers().front();
    CHECK(layer.kind() == patchy::LayerKind::Pixel);
    CHECK(patchy::adjustment_placeholder_kind(layer) == kind);
    CHECK(std::count_if(notices.begin(), notices.end(), [](const std::string& notice) {
            return notice.find("Patchy cannot apply") != std::string::npos;
          }) == 1);

    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const char key_text[5]{key[0], key[1], key[2], key[3], '\0'};
    const auto block = psd_layer_block_payload(psd_layer_extra_data(resaved, 0), key_text);
    CHECK(block.has_value());
    CHECK(*block == payload);
  }

  // A plain empty layer is not a placeholder and raises no notice.
  std::vector<std::string> notices;
  patchy::psd::ReadOptions options;
  options.notices = &notices;
  const auto plain = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({}), options);
  CHECK(patchy::adjustment_placeholder_kind(plain.layers().front()).empty());
  CHECK(std::none_of(notices.begin(), notices.end(), [](const std::string& notice) {
    return notice.find("Patchy cannot apply") != std::string::npos;
  }));
}

// Photoshop 27's Light (GitHub issue 894) is stored under the Brightness/Contrast keys: an
// all-zero 'brit' and a 'CgEd' descriptor whose brightnessMode is brightnessModeLight, with
// Brgh 0 and Light's own Contrast in Cntr. It opens with its six sliders, both blocks are
// written back byte for byte until a slider moves, and an edited or new layer writes the same
// 13 items. The same descriptor in the two older modes stays an ordinary Brightness/Contrast
// layer. The blocks are the documented layout written out by hand.
void psd_light_opens_as_editable_layer_and_round_trips() {
  struct Item {
    std::string_view key;
    std::string_view type;
    double value{0.0};
    std::string_view enum_value{};
  };
  const auto descriptor_block = [](const std::vector<Item>& items) {
    patchy::psd::BigEndianWriter writer;
    const auto write_key = [&writer](std::string_view key) {
      writer.write_u32(key.size() == 4U ? 0U : static_cast<std::uint32_t>(key.size()));
      for (const char c : key) {
        writer.write_u8(static_cast<std::uint8_t>(c));
      }
    };
    writer.write_u32(16);
    writer.write_u32(1);
    writer.write_u16(0);
    write_key("null");
    writer.write_u32(static_cast<std::uint32_t>(items.size()));
    for (const auto& item : items) {
      write_key(item.key);
      for (const char c : item.type) {
        writer.write_u8(static_cast<std::uint8_t>(c));
      }
      if (item.type == "long") {
        writer.write_u32(static_cast<std::uint32_t>(static_cast<std::int32_t>(item.value)));
      } else if (item.type == "doub") {
        const auto bits = std::bit_cast<std::uint64_t>(item.value);
        writer.write_u32(static_cast<std::uint32_t>(bits >> 32U));
        writer.write_u32(static_cast<std::uint32_t>(bits));
      } else if (item.type == "bool") {
        writer.write_u8(item.value != 0.0 ? 1U : 0U);
      } else {
        write_key("brightnessModeType");
        write_key(item.enum_value);
      }
    }
    while (writer.bytes().size() % 4U != 0U) {
      writer.write_u8(0);
    }
    return std::vector<std::uint8_t>(writer.bytes());
  };
  // Photoshop's item order; the sliders are exposure, contrast, highlights, shadows, whites, blacks.
  const auto light_block = [&descriptor_block](const std::array<double, 6>& sliders) {
    return descriptor_block({{"Vrsn", "long", 1},
                             {"brightnessExposure", "doub", sliders[0]},
                             {"Brgh", "long", 0},
                             {"Cntr", "long", sliders[1]},
                             {"brightnessWhites", "long", sliders[4]},
                             {"brightnessBlacks", "long", sliders[5]},
                             {"brightnessHighlights", "long", sliders[2]},
                             {"brightnessShadows", "long", sliders[3]},
                             {"means", "long", 127},
                             {"Lab ", "bool", 0},
                             {"brightnessMode", "enum", 0, "brightnessModeLight"},
                             {"useLegacy", "bool", 0},
                             {"Auto", "bool", 0}});
  };
  const std::vector<std::uint8_t> zero_brit(8, 0);
  const std::array<char, 4> brit{'b', 'r', 'i', 't'};
  const std::array<char, 4> cged{'C', 'g', 'E', 'd'};
  const auto light_of = [](const patchy::Layer& layer) -> std::optional<patchy::LightAdjustment> {
    const auto settings = patchy::adjustment_settings_from_layer(layer);
    return settings.has_value() ? settings->brightness_contrast.light : std::nullopt;
  };
  const auto blocks_are = [&](const patchy::Document& document, const std::vector<std::uint8_t>& payload) {
    const auto extra = psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0);
    return psd_layer_block_payload(extra, "brit") == zero_brit && psd_layer_block_payload(extra, "CgEd") == payload;
  };

  // A new layer with nothing set is Photoshop's own 352-byte block.
  CHECK(light_block({0, 0, 0, 0, 0, 0}).size() == 352U);
  const std::vector<std::array<double, 6>> settings{
      {0, 0, 0, 0, 0, 0}, {0, 30, 0, 0, 0, 0}, {1.25, -60, -40, 30, 15, -20}, {-5, 100, 100, -100, -100, 100}};
  for (const auto& sliders : settings) {
    for (const bool descriptor_first : {false, true}) {
      const auto payload = light_block(sliders);
      std::vector<std::string> notices;
      patchy::psd::ReadOptions options;
      options.notices = &notices;
      const auto bytes = descriptor_first ? single_adjustment_layer_psd({{cged, payload}, {brit, zero_brit}})
                                          : single_adjustment_layer_psd({{brit, zero_brit}, {cged, payload}});
      auto document = patchy::psd::DocumentIo::read(bytes, options);
      CHECK(document.layers().size() == 1U);
      const auto& layer = std::as_const(document).layers().front();
      CHECK(layer.kind() == patchy::LayerKind::Adjustment);
      CHECK(patchy::adjustment_placeholder_kind(layer).empty());
      CHECK(notices.empty());
      const patchy::LightAdjustment expected{static_cast<int>(std::lround(sliders[0] * 100.0)),
                                             static_cast<int>(sliders[1]), static_cast<int>(sliders[2]),
                                             static_cast<int>(sliders[3]), static_cast<int>(sliders[4]),
                                             static_cast<int>(sliders[5])};
      CHECK(light_of(layer) == expected);
      CHECK(blocks_are(document, payload));

      // A rename, an opacity change, a mask and OK without a change leave the block alone too.
      auto& edited = document.layers().front();
      edited.set_name("Renamed");
      edited.set_opacity(0.5F);
      patchy::PixelBuffer mask(1, 1, patchy::PixelFormat::gray8());
      mask.clear(128);
      edited.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 1, 1}, std::move(mask), 255, false});
      auto values = *patchy::adjustment_settings_from_layer(std::as_const(edited));
      patchy::configure_adjustment_layer(edited, values);
      CHECK(blocks_are(document, payload));
      const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
      CHECK(light_of(reread.layers().front()) == expected);
      CHECK(reread.layers().front().mask().has_value());

      // Every slider moved: Photoshop's block for the new values.
      values.brightness_contrast.light = patchy::LightAdjustment{-225, 12, -34, 56, -78, 90};
      patchy::configure_adjustment_layer(edited, values);
      CHECK(blocks_are(document, light_block({-2.25, 12, -34, 56, -78, 90})));

      // Switched to an older version and back to Light.
      patchy::AdjustmentSettings older;
      older.kind = patchy::AdjustmentKind::BrightnessContrast;
      older.brightness_contrast = {40, 20, false};
      patchy::configure_adjustment_layer(edited, older);
      const auto switched = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
      const auto switched_settings = patchy::adjustment_settings_from_layer(switched.layers().front());
      CHECK(switched_settings.has_value() && switched_settings->brightness_contrast == older.brightness_contrast);
      patchy::configure_adjustment_layer(edited, values);
      CHECK(blocks_are(document, light_block({-2.25, 12, -34, 56, -78, 90})));
    }
  }

  // Photoshop keeps the stops as a float32, and a value typed there with more decimals shows as
  // its nearest hundredth while the block stays as it was.
  {
    const auto stops = static_cast<double>(static_cast<float>(1.2345));
    const auto payload = light_block({stops, 0, 0, 0, 0, 0});
    auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{brit, zero_brit}, {cged, payload}}));
    const auto light = light_of(document.layers().front());
    CHECK(light.has_value() && light->exposure_hundredths == 123);
    CHECK(blocks_are(document, payload));
    auto moved = *patchy::adjustment_settings_from_layer(std::as_const(document).layers().front());
    moved.brightness_contrast.light->exposure_hundredths = 130;
    patchy::configure_adjustment_layer(document.layers().front(), moved);
    CHECK(blocks_are(document, light_block({static_cast<double>(1.3F), 0, 0, 0, 0, 0})));
  }

  // Patchy's own private block never speaks over a Light layer's settings (its payload has an
  // odd length and the helper writes no padding, so it goes last).
  const auto private_payload =
      test_patchy_curves_plad_payload(patchy::curves_adjustment_from_legacy_outputs(17, 184, 243), false);
  const auto with_private = patchy::psd::DocumentIo::read(single_adjustment_layer_psd(
      {{brit, zero_brit}, {cged, light_block({0, 30, 0, 0, 0, 0})}, {{'p', 'l', 'A', 'D'}, private_payload}}));
  CHECK((light_of(with_private.layers().front()) == patchy::LightAdjustment{0, 30, 0, 0, 0, 0}));

  // What Patchy cannot draw as Light stays a named placeholder with its bytes: a key it does
  // not know, and any file that is not RGB, where Photoshop has no Light.
  const std::array<std::string_view, 6> keys{"brightnessExposure", "Cntr",             "brightnessHighlights",
                                             "brightnessShadows",  "brightnessWhites", "brightnessBlacks"};
  const std::array<double, 6> sliders{1.25, -60, -40, 30, 15, -20};
  const auto unknown = descriptor_block({{"Vrsn", "long", 1},
                                         {"brightnessExposure", "doub", sliders[0]},
                                         {"Brgh", "long", 0},
                                         {"Cntr", "long", sliders[1]},
                                         {"brightnessWhites", "long", sliders[4]},
                                         {"brightnessBlacks", "long", sliders[5]},
                                         {"brightnessHighlights", "long", sliders[2]},
                                         {"brightnessShadows", "long", sliders[3]},
                                         {"brightnessLater", "long", 5},
                                         {"brightnessMode", "enum", 0, "brightnessModeLight"}});
  const std::array<std::pair<std::vector<std::uint8_t>, std::uint16_t>, 4> kept{{
      {unknown, patchy::psd::kColorModeRgb},
      {light_block(sliders), patchy::psd::kColorModeCmyk},
      {light_block(sliders), patchy::psd::kColorModeGrayscale},
      {light_block(sliders), patchy::psd::kColorModeLab},
  }};
  for (const auto& [payload, mode] : kept) {
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    const auto document =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{brit, zero_brit}, {cged, payload}}, mode), options);
    const auto& layer = document.layers().front();
    CHECK(layer.kind() == patchy::LayerKind::Pixel);
    CHECK(!patchy::adjustment_settings_from_layer(layer).has_value());
    CHECK(patchy::adjustment_placeholder_kind(layer) == "light");
    CHECK(std::any_of(notices.begin(), notices.end(), [](const std::string& notice) {
      return notice.find("Patchy cannot apply") != std::string::npos && notice.find("Light") != std::string::npos;
    }));
    const auto values = patchy::psd::adjustment_placeholder_values(layer);
    CHECK(values.size() >= keys.size());
    for (std::size_t index = 0; index < keys.size(); ++index) {
      CHECK(values[index].key == keys[index]);
      CHECK(values[index].value == sliders[index]);
    }
    CHECK(blocks_are(document, payload));
  }

  // Photoshop 27's Legacy (pre-2026) and Legacy (pre-2007) layers carry the same brightnessMode
  // key and stay Brightness/Contrast layers with their bytes kept.
  for (const bool legacy : {false, true}) {
    const auto payload = descriptor_block(
        {{"Vrsn", "long", 1},
         {"Brgh", "long", 40},
         {"Cntr", "long", 20},
         {"means", "long", 127},
         {"Lab ", "bool", 0},
         {"brightnessMode", "enum", 0, legacy ? "brightnessModeLegacy" : "brightnessModeModern"},
         {"useLegacy", "bool", legacy ? 1.0 : 0.0},
         {"Auto", "bool", 0}});
    CHECK(payload.size() == 200U);
    const auto compatibility =
        legacy ? std::vector<std::uint8_t>{0x00, 0x28, 0x00, 0x14, 0x00, 0x7F, 0x00, 0x00} : zero_brit;
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    const auto document = patchy::psd::DocumentIo::read(
        single_adjustment_layer_psd({{brit, compatibility}, {cged, payload}}), options);
    const auto& layer = document.layers().front();
    CHECK(patchy::adjustment_placeholder_kind(layer).empty());
    CHECK(patchy::psd::adjustment_placeholder_values(layer).empty());
    CHECK(notices.empty());
    const auto parsed = patchy::adjustment_settings_from_layer(layer);
    CHECK(parsed.has_value() && parsed->kind == patchy::AdjustmentKind::BrightnessContrast);
    CHECK(parsed->brightness_contrast.brightness == 40);
    CHECK(parsed->brightness_contrast.contrast == 20);
    CHECK(parsed->brightness_contrast.use_legacy == legacy);
    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(resaved, 0), "brit") == compatibility);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(resaved, 0), "CgEd") == payload);
  }
}

constexpr patchy::GrainCanvas kGrainCanvas{1600, 1200};
constexpr patchy::GrainAdjustment kTestGrain{60, 40, 30, 895};

std::vector<float> grain_values(const patchy::GrainAdjustment& settings, const patchy::GrainCanvas& canvas,
                                patchy::Rect rect) {
  std::vector<float> values(static_cast<std::size_t>(rect.width) * static_cast<std::size_t>(rect.height));
  patchy::GrainField(settings, canvas).fill(rect, values);
  return values;
}

// The values every toolchain must give. GCC, Clang and MSVC builds all run this test.
void grain_field_values_are_pinned() {
  struct Case {
    patchy::GrainAdjustment settings;
    patchy::GrainCanvas canvas;
    std::int32_t x;
    std::int32_t y;
    std::uint32_t bits;
  };
  const std::array<Case, 8> cases{{
      {{100, 25, 50, 1}, {1024, 1024}, 0, 0, 0x4160cd13U},
      {{100, 25, 50, 1}, {1024, 1024}, 1, 0, 0x422f2258U},
      {{100, 25, 50, 1}, {1024, 1024}, 1023, 1023, 0x42a11233U},
      {{60, 40, 30, 895}, {1600, 1200}, 517, 333, 0xc08dcb0eU},
      {{60, 40, 30, -2147483647}, {1600, 1200}, 517, 333, 0x41bccae4U},
      {{35, 100, 0, 7}, {6000, 4000}, 5999, 1, 0xbf1f2bfeU},
      {{35, 0, 100, 7}, {200, 100}, -40, -7, 0xc08998b7U},
      {{80, 60, 50, 42}, {4096, 4096, 3}, 200, 100, 0xc159bf10U},
  }};
  bool all = true;
  for (const auto& entry : cases) {
    const auto value = patchy::GrainField(entry.settings, entry.canvas).at(entry.x, entry.y);
    const auto bits = std::bit_cast<std::uint32_t>(value);
    if (bits != entry.bits) {
      std::cerr << "grain at " << entry.x << ',' << entry.y << ": " << value << " 0x" << std::hex << bits << std::dec
                << '\n';
      all = false;
    }
  }
  CHECK(all);
  // The stored seed is never zero, and the same bits always give the same seed.
  CHECK(patchy::grain_seed_from_bits(0) == 1896895516);
  CHECK(patchy::grain_seed_from_bits(895) == 1814105440);
  for (std::uint64_t bits = 0; bits < 2000U; ++bits) {
    CHECK(patchy::grain_seed_from_bits(bits) > 0);
  }
}

// One pixel, a row, a patch and the whole picture give the same value for a document pixel.
void grain_field_is_the_same_in_any_piece() {
  constexpr patchy::Rect kArea{100, 60, 150, 90};
  for (const auto& settings :
       {kTestGrain, patchy::GrainAdjustment{100, 0, 0, 3}, patchy::GrainAdjustment{100, 100, 100, 3}}) {
    for (const int level : {0, 1, 3, 6}) {
      auto canvas = kGrainCanvas;
      canvas.level = level;
      const auto area = level > 3 ? patchy::Rect{3, 2, 20, 12} : kArea;
      const auto whole = grain_values(settings, canvas, area);
      const auto value = [&](std::int32_t x, std::int32_t y) {
        return whole[static_cast<std::size_t>(y - area.y) * static_cast<std::size_t>(area.width) +
                     static_cast<std::size_t>(x - area.x)];
      };
      const patchy::GrainField field(settings, canvas);
      bool points = true;
      for (std::int32_t y = area.y; y < area.y + area.height; y += 7) {
        for (std::int32_t x = area.x; x < area.x + area.width; x += 5) {
          points = points && field.at(x, y) == value(x, y);
        }
      }
      CHECK(points);
      const patchy::Rect patch{area.x + 5, area.y + 3, area.width - 9, area.height - 4};
      const auto part = grain_values(settings, canvas, patch);
      bool same = true;
      for (std::int32_t y = 0; y < patch.height; ++y) {
        for (std::int32_t x = 0; x < patch.width; ++x) {
          same = same && part[static_cast<std::size_t>(y) * static_cast<std::size_t>(patch.width) +
                              static_cast<std::size_t>(x)] == value(patch.x + x, patch.y + y);
        }
      }
      CHECK(same);
    }
  }
  // Another seed is another pattern, and Amount 0 is no grain at all.
  auto other = kTestGrain;
  other.seed = 896;
  CHECK(grain_values(other, kGrainCanvas, kArea) != grain_values(kTestGrain, kGrainCanvas, kArea));
  other = kTestGrain;
  other.amount = 0;
  const auto nothing = grain_values(other, kGrainCanvas, kArea);
  CHECK(std::all_of(nothing.begin(), nothing.end(), [](float value) { return value == 0.0F; }));
  // Amount only scales.
  auto half = kTestGrain;
  half.amount = 30;
  const auto full_values = grain_values(kTestGrain, kGrainCanvas, kArea);
  const auto half_values = grain_values(half, kGrainCanvas, kArea);
  for (std::size_t i = 0; i < full_values.size(); i += 97U) {
    CHECK(std::abs(full_values[i] - 2.0F * half_values[i]) < 0.001F);
  }
}

void grain_transfer_keeps_black_white_and_grays() {
  using patchy::RgbColor;
  for (const float offset : {-90.0F, -12.5F, 0.0F, 3.25F, 90.0F}) {
    CHECK((patchy::apply_grain(RgbColor{0, 0, 0}, offset) == RgbColor{0, 0, 0}));
    CHECK((patchy::apply_grain(RgbColor{255, 255, 255}, offset) == RgbColor{255, 255, 255}));
    for (const auto domain : {patchy::DeepDomain::Encoded, patchy::DeepDomain::Linear}) {
      CHECK((patchy::apply_grain_deep({0.0F, 0.0F, 0.0F}, offset, domain) == patchy::DeepChannels{0.0F, 0.0F, 0.0F}));
      CHECK((patchy::apply_grain_deep({255.0F, 255.0F, 255.0F}, offset, domain) ==
             patchy::DeepChannels{255.0F, 255.0F, 255.0F}));
    }
    // Light beyond white keeps its value in a 32-bit document.
    CHECK((patchy::apply_grain_deep({900.0F, 700.0F, 800.0F}, offset, patchy::DeepDomain::Linear) ==
           patchy::DeepChannels{900.0F, 700.0F, 800.0F}));
    for (int gray = 0; gray < 256; gray += 5) {
      const auto byte = static_cast<std::uint8_t>(gray);
      const auto out = patchy::apply_grain(RgbColor{byte, byte, byte}, offset);
      CHECK(out.red == out.green && out.green == out.blue);
      // A full step away from black and white, a gray moves by the offset itself.
      if (gray >= 13 && gray <= 242) {
        const auto expected = std::clamp(std::floor(static_cast<double>(gray) + static_cast<double>(offset) + 0.5), 0.0, 255.0);
        CHECK(static_cast<double>(out.red) == expected);
      }
    }
  }
  // No offset leaves every color alone.
  for (const auto color : {RgbColor{200, 30, 30}, RgbColor{10, 90, 250}, RgbColor{1, 2, 3}, RgbColor{254, 255, 250}}) {
    CHECK(patchy::apply_grain(color, 0.0F) == color);
  }
  // The deep forms agree with the 8-bit one to its rounding.
  for (int i = 0; i < 400; ++i) {
    const auto hash = patchy::splitmix64(static_cast<std::uint64_t>(i));
    const RgbColor color{static_cast<std::uint8_t>(hash), static_cast<std::uint8_t>(hash >> 8U),
                         static_cast<std::uint8_t>(hash >> 16U)};
    const float offset = static_cast<float>(static_cast<int>((hash >> 24U) & 0x7FU) - 64) / 2.0F;
    const auto flat = patchy::apply_grain(color, offset);
    const auto deep = patchy::apply_grain_deep(
        {static_cast<float>(color.red), static_cast<float>(color.green), static_cast<float>(color.blue)}, offset,
        patchy::DeepDomain::Encoded);
    CHECK(std::abs(deep[0] - static_cast<float>(flat.red)) <= 0.52F);
    CHECK(std::abs(deep[1] - static_cast<float>(flat.green)) <= 0.52F);
    CHECK(std::abs(deep[2] - static_cast<float>(flat.blue)) <= 0.52F);
  }
}

// Strength and coarseness against numbers measured from Photoshop 2027's output
// (docs/adjustment-kinds-photoshop-27.md, "Grain"): the deviation in levels at Amount 50 and
// the correlation of pixels side by side. Photoshop's finest dots are more evenly spaced, a
// recorded difference, so the correlation is held tightly only at Roughness 100.
void grain_statistics_match_photoshop_2027() {
  const auto statistics = [](const patchy::GrainAdjustment& settings, const patchy::GrainCanvas& canvas) {
    constexpr patchy::Rect kArea{64, 64, 384, 384};
    const auto values = grain_values(settings, canvas, kArea);
    double mean = 0.0;
    for (const auto value : values) {
      mean += static_cast<double>(value);
    }
    mean /= static_cast<double>(values.size());
    double variance = 0.0;
    double neighbor = 0.0;
    for (std::size_t i = 0; i + 1U < values.size(); ++i) {
      const auto here = static_cast<double>(values[i]) - mean;
      variance += here * here;
      neighbor += here * (static_cast<double>(values[i + 1U]) - mean);
    }
    return std::array<double, 3>{mean, std::sqrt(variance / static_cast<double>(values.size())), neighbor / variance};
  };
  struct Target {
    patchy::GrainCanvas canvas;
    int size;
    int roughness;
    double deviation;
    double correlation;
  };
  constexpr std::array<Target, 14> targets{{{{512, 512}, 25, 50, 22.63, -0.163},
                                            {{1024, 1024}, 0, 0, 39.97, -0.253},
                                            {{1024, 1024}, 25, 50, 20.18, -0.102},
                                            {{1024, 1024}, 25, 100, 19.74, 0.196},
                                            {{1024, 1024}, 100, 0, 20.40, 0.082},
                                            {{1024, 1024}, 100, 100, 14.13, 0.530},
                                            {{2048, 2048}, 25, 50, 15.29, 0.072},
                                            {{2048, 2048}, 100, 50, 7.38, 0.711},
                                            {{4096, 4096}, 25, 50, 9.64, 0.453},
                                            {{4096, 1024}, 25, 100, 13.85, 0.552},
                                            {{1024, 4096}, 100, 50, 6.44, 0.846},
                                            {{6000, 4000}, 25, 50, 8.49, 0.575},
                                            {{6000, 4000}, 25, 100, 11.65, 0.741},
                                            {{6000, 4000}, 0, 100, 22.54, 0.088}}};
  for (const auto& target : targets) {
    const auto measured = statistics({50, target.size, target.roughness, 802}, target.canvas);
    const double slack = target.roughness == 100 ? 0.05 : target.roughness == 50 ? 0.23 : 0.28;
    const bool matches = std::abs(measured[1] / target.deviation - 1.0) < 0.04 &&
                         measured[2] - target.correlation > -0.05 && measured[2] - target.correlation < slack;
    if (!matches) {
      std::cerr << "grain " << target.canvas.width << 'x' << target.canvas.height << " size " << target.size
                << " roughness " << target.roughness << ": deviation " << measured[1] << " for " << target.deviation
                << ", correlation " << measured[2] << " for " << target.correlation << '\n';
    }
    CHECK(matches);
  }
  constexpr patchy::GrainCanvas kSquare{1024, 1024};
  const auto base = statistics({100, 25, 50, 802}, kSquare);
  CHECK(std::abs(base[0]) < 1.0);
  const auto amount = statistics({50, 25, 50, 802}, kSquare);
  CHECK(std::abs(amount[1] * 2.0 - base[1]) < 0.01);
  // Size makes the grain coarser, and weaker per pixel.
  const auto fine = statistics({100, 0, 50, 802}, kSquare);
  const auto coarse = statistics({100, 100, 50, 802}, kSquare);
  CHECK(fine[2] < base[2] && base[2] < coarse[2]);
  // Roughness 100 reads only the wide lattice, 0 only the fine one.
  const auto smooth = statistics({100, 50, 0, 802}, kSquare);
  const auto rough = statistics({100, 50, 100, 802}, kSquare);
  CHECK(smooth[2] < rough[2]);
  // The pattern grows with the picture, and a small one keeps its finest grain at every Size.
  const auto large = statistics({100, 25, 50, 802}, {4096, 4096});
  CHECK(large[2] > base[2]);
  CHECK(statistics({100, 0, 50, 802}, {400, 400}) == statistics({100, 100, 50, 802}, {400, 400}));
}

patchy::Document grain_test_document(std::int32_t width, std::int32_t height, const patchy::GrainAdjustment& grain) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(40 + (x * 180) / width);
      pixel[1] = static_cast<std::uint8_t>(60 + (y * 140) / height);
      pixel[2] = static_cast<std::uint8_t>(x % 3 == 0 ? 90 : 150);
      pixel[3] = 255;
    }
  }
  document.add_pixel_layer("Paint", std::move(pixels));
  patchy::Layer layer(document.allocate_layer_id(), "Grain", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(width, height));
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Grain;
  settings.grain = grain;
  patchy::configure_adjustment_layer(layer, settings);
  document.add_layer(std::move(layer));
  return document;
}

// The layer changes each pixel by exactly its field value, in every depth and every writer.
void grain_layer_renders_alike_at_every_depth() {
  constexpr std::int32_t kWidth = 200;
  constexpr std::int32_t kHeight = 140;
  const auto document = grain_test_document(kWidth, kHeight, kTestGrain);
  const auto stored = patchy::adjustment_settings_from_layer(document.layers().back());
  CHECK(stored.has_value() && stored->kind == patchy::AdjustmentKind::Grain && stored->grain == kTestGrain);
  const auto& source = document.layers().front().pixels();
  const auto values = grain_values(kTestGrain, {kWidth, kHeight}, patchy::Rect::from_size(kWidth, kHeight));
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto rgba = patchy::flatten_document_rgba8(document);
  bool same = true;
  int changed = 0;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const auto* in = source.pixel(x, y);
      const patchy::RgbColor color{in[0], in[1], in[2]};
      const auto expected =
          patchy::apply_grain(color, values[static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                                            static_cast<std::size_t>(x)]);
      const auto* out = flat.pixel(x, y);
      const auto* out_rgba = rgba.pixel(x, y);
      same = same && (patchy::RgbColor{out[0], out[1], out[2]} == expected) &&
             (patchy::RgbColor{out_rgba[0], out_rgba[1], out_rgba[2]} == expected) && out_rgba[3] == 255;
      changed += color == expected ? 0 : 1;
    }
  }
  CHECK(same);
  CHECK(changed > kWidth * kHeight / 2);

  // 16-bit: the same grain, unrounded. 32-bit: the same grain once encoded for display.
  for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto deep_document = document;
    patchy::convert_document_depth(deep_document, depth);
    const auto deep = patchy::Compositor{}.flatten_rgba_deep(deep_document);
    const auto back = patchy::convert_pixel_buffer_depth(deep, patchy::BitDepth::UInt8, patchy::SampleKind::Color);
    int worst = 0;
    for (std::int32_t y = 0; y < kHeight; ++y) {
      for (std::int32_t x = 0; x < kWidth; ++x) {
        for (int channel = 0; channel < 3; ++channel) {
          worst = std::max(worst, std::abs(static_cast<int>(back.pixel(x, y)[channel]) -
                                           static_cast<int>(flat.pixel(x, y)[channel])));
        }
      }
    }
    if (worst > 1) {
      std::cerr << "depth " << static_cast<int>(depth) << ": " << worst << " levels from the 8-bit render\n";
    }
    CHECK(worst <= 1);
  }

  // Amount 0 is the picture itself.
  auto none = kTestGrain;
  none.amount = 0;
  const auto untouched = patchy::Compositor{}.flatten_rgb8(grain_test_document(kWidth, kHeight, none));
  bool unchanged = true;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      unchanged = unchanged && std::equal(untouched.pixel(x, y), untouched.pixel(x, y) + 3, source.pixel(x, y));
    }
  }
  CHECK(unchanged);
}

void grain_layer_respects_mask_opacity_clipping_and_groups() {
  constexpr std::int32_t kWidth = 96;
  constexpr std::int32_t kHeight = 64;
  const auto document = grain_test_document(kWidth, kHeight, kTestGrain);
  const auto full = patchy::Compositor{}.flatten_rgb8(document);
  const auto& source = document.layers().front().pixels();

  // Hidden by the mask on the left, half opacity on the right.
  auto masked = document;
  {
    patchy::PixelBuffer mask(kWidth, kHeight, patchy::PixelFormat::gray8());
    for (std::int32_t y = 0; y < kHeight; ++y) {
      for (std::int32_t x = 0; x < kWidth; ++x) {
        mask.pixel(x, y)[0] = x < kWidth / 2 ? 0U : 255U;
      }
    }
    auto& layer = masked.layers().back();
    layer.set_mask(patchy::LayerMask{patchy::Rect::from_size(kWidth, kHeight), std::move(mask), 255, false});
    layer.set_opacity(0.5F);
  }
  const auto halved = patchy::Compositor{}.flatten_rgb8(masked);
  bool left = true;
  bool right = true;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        const int before = source.pixel(x, y)[channel];
        const int after = halved.pixel(x, y)[channel];
        if (x < kWidth / 2) {
          left = left && after == before;
        } else {
          right = right && std::abs(2 * after - before - full.pixel(x, y)[channel]) <= 1;
        }
      }
    }
  }
  CHECK(left);
  CHECK(right);

  // Inside a Pass Through group, and clipped to a layer covering the whole canvas, the
  // pattern stays where the document pixels are.
  auto grouped = grain_test_document(kWidth, kHeight, kTestGrain);
  {
    auto grain_layer = std::as_const(grouped).layers().back();
    grouped.layers().pop_back();
    patchy::Layer group(grouped.allocate_layer_id(), "Group", patchy::LayerKind::Group);
    group.set_blend_mode(patchy::BlendMode::PassThrough);
    group.add_child(std::move(grain_layer));
    grouped.add_layer(std::move(group));
  }
  CHECK(std::ranges::equal(patchy::Compositor{}.flatten_rgb8(grouped).data(), full.data()));

  auto clipped = document;
  clipped.layers().back().set_clipped(true);
  CHECK(std::ranges::equal(patchy::Compositor{}.flatten_rgb8(clipped).data(), full.data()));

  // Clipped to a small offset layer, only that layer's pixels get grain, and the same grain.
  auto patch_document = grain_test_document(kWidth, kHeight, kTestGrain);
  {
    auto grain_layer = std::as_const(patch_document).layers().back();
    patch_document.layers().pop_back();
    patchy::PixelBuffer patch(20, 16, patchy::PixelFormat::rgba8());
    for (std::int32_t y = 0; y < 16; ++y) {
      for (std::int32_t x = 0; x < 20; ++x) {
        std::copy_n(std::as_const(source).pixel(30 + x, 21 + y), 4, patch.pixel(x, y));
      }
    }
    patchy::Layer patch_layer(patch_document.allocate_layer_id(), "Patch", std::move(patch));
    patch_layer.set_bounds(patchy::Rect{30, 21, 20, 16});
    patch_document.add_layer(std::move(patch_layer));
    grain_layer.set_clipped(true);
    patch_document.add_layer(std::move(grain_layer));
  }
  const auto patched = patchy::Compositor{}.flatten_rgb8(patch_document);
  bool inside = true;
  bool outside = true;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const bool in_patch = x >= 30 && x < 50 && y >= 21 && y < 37;
      const auto* expected = in_patch ? full.pixel(x, y) : source.pixel(x, y);
      const bool equal = std::equal(patched.pixel(x, y), patched.pixel(x, y) + 3, expected);
      inside = inside && (!in_patch || equal);
      outside = outside && (in_patch || equal);
    }
  }
  CHECK(inside);
  CHECK(outside);
}

// Large enough for the threaded strips (4 megapixels): every row is the field's own value, so
// no strip edge shows, whatever the thread count.
void grain_layer_has_no_strip_edges() {
  constexpr std::int32_t kWidth = 2100;
  constexpr std::int32_t kHeight = 1950;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer gray(kWidth, kHeight, patchy::PixelFormat::rgba8());
  std::ranges::fill(gray.data(), std::uint8_t{128});
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      gray.pixel(x, y)[3] = 255;
    }
  }
  document.add_pixel_layer("Gray", std::move(gray));
  {
    auto source = grain_test_document(8, 8, kTestGrain);
    auto layer = std::as_const(source).layers().back();
    layer.set_bounds(patchy::Rect::from_size(kWidth, kHeight));
    document.add_layer(std::move(layer));
  }
  const auto values = grain_values(kTestGrain, {kWidth, kHeight}, patchy::Rect::from_size(kWidth, kHeight));
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto rgba = patchy::flatten_document_rgba8(document);
  std::int64_t wrong = 0;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const auto expected = static_cast<std::uint8_t>(std::clamp(
          std::floor(128.0 + static_cast<double>(values[static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                                                        static_cast<std::size_t>(x)]) +
                     0.5),
          0.0, 255.0));
      wrong += flat.pixel(x, y)[0] == expected && rgba.pixel(x, y)[0] == expected ? 0 : 1;
    }
  }
  CHECK(wrong == 0);
}

// A canvas preview composited at a reduced size shows the grain the full-size picture has.
void grain_preview_shows_the_mean_of_full_size_grain() {
  constexpr std::int32_t kWidth = 640;
  constexpr std::int32_t kHeight = 480;
  const auto document = grain_test_document(kWidth, kHeight, kTestGrain);
  CHECK(!document.preview_reduction().has_value());
  const auto full = grain_values(kTestGrain, {kWidth, kHeight}, patchy::Rect::from_size(kWidth, kHeight));
  for (const int level : {1, 2}) {
    const auto scaled = patchy::build_preview_scaled_document(document, level);
    CHECK(scaled.preview_reduction().has_value() && scaled.preview_reduction()->level == level &&
          scaled.preview_reduction()->width == kWidth && scaled.preview_reduction()->height == kHeight);
    const auto reduced = grain_values(kTestGrain, {kWidth, kHeight, level}, {10, 12, 40, 30});
    const auto block = std::int32_t{1} << level;
    double worst = 0.0;
    for (std::int32_t y = 0; y < 30; ++y) {
      for (std::int32_t x = 0; x < 40; ++x) {
        double sum = 0.0;
        for (std::int32_t v = 0; v < block; ++v) {
          for (std::int32_t u = 0; u < block; ++u) {
            sum += static_cast<double>(
                full[static_cast<std::size_t>((12 + y) * block + v) * static_cast<std::size_t>(kWidth) +
                     static_cast<std::size_t>((10 + x) * block + u)]);
          }
        }
        worst = std::max(worst, std::abs(sum / (block * block) -
                                         static_cast<double>(reduced[static_cast<std::size_t>(y) * 40U +
                                                                     static_cast<std::size_t>(x)])));
      }
    }
    CHECK(worst < 1e-4);
    // The reduced picture itself: each pixel moved by its block's mean.
    const auto preview = patchy::Compositor{}.flatten_rgb8(scaled);
    const auto& base = scaled.layers().front().pixels();
    bool same = true;
    for (std::int32_t y = 0; y < 30; ++y) {
      for (std::int32_t x = 0; x < 40; ++x) {
        const auto* in = base.pixel(10 + x, 12 + y);
        const auto* out = preview.pixel(10 + x, 12 + y);
        const auto expected = patchy::apply_grain(
            patchy::RgbColor{in[0], in[1], in[2]},
            reduced[static_cast<std::size_t>(y) * 40U + static_cast<std::size_t>(x)]);
        same = same && (patchy::RgbColor{out[0], out[1], out[2]} == expected);
      }
    }
    CHECK(same);
  }
}

// Photoshop 27's Grain block ('grnA', GitHub issue 895): a version 16 descriptor holding only
// the values off their defaults. An unedited block is written back as it was; an edited one
// and a new layer's are written in Photoshop's own order.
void psd_grain_reads_and_writes_grna() {
  const auto descriptor_block = [](std::initializer_list<std::pair<std::string_view, std::int32_t>> longs) {
    std::vector<std::uint8_t> bytes{0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
                                    0x00, 0x00, 0x00, 0x00, 'n',  'u',  'l',  'l'};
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
  };
  const auto block_of = [](const patchy::Document& document) {
    return psd_layer_block_payload(
        psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document),
                             static_cast<std::int16_t>(document.layers().size() - 1U)),
        "grnA");
  };
  struct Case {
    std::vector<std::uint8_t> payload;
    std::size_t size;
    patchy::GrainAdjustment expected;
  };
  // The sizes are those of the blocks Photoshop 2027 wrote for the same settings.
  const std::array<Case, 4> cases{{
      {descriptor_block({}), 24U, {0, 25, 50, 0}},
      {descriptor_block({{"grainAmount", 40}, {"grainSeed", 802}}), 68U, {40, 25, 50, 802}},
      {descriptor_block({{"grainAmount", 70}, {"grainSize", 60}, {"grainRoughness", 20}, {"grainSeed", 7}}),
       116U,
       {70, 60, 20, 7}},
      // Another order and a value left out: read, and kept as it was.
      {descriptor_block({{"grainSeed", -5}, {"grainAmount", 12}}), 68U, {12, 25, 50, -5}},
  }};
  for (const auto& entry : cases) {
    CHECK(entry.payload.size() == entry.size);
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    auto document =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'n', 'A'}, entry.payload}}), options);
    CHECK(notices.empty());
    CHECK(document.layers().size() == 1U);
    const auto& layer = std::as_const(document).layers().front();
    CHECK(layer.kind() == patchy::LayerKind::Adjustment);
    CHECK(patchy::adjustment_placeholder_kind(layer).empty());
    auto settings = patchy::adjustment_settings_from_layer(layer);
    CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Grain && settings->grain == entry.expected);
    CHECK(block_of(document) == entry.payload);
    // OK without a change keeps the bytes; a slider moved rewrites them and keeps the seed.
    patchy::configure_adjustment_layer(document.layers().front(), *settings);
    CHECK(block_of(document) == entry.payload);
    settings->grain.amount = 55;
    settings->grain.size = 25;
    settings->grain.roughness = 80;
    patchy::configure_adjustment_layer(document.layers().front(), *settings);
    const auto edited = entry.expected.seed == 0
                            ? descriptor_block({{"grainAmount", 55}, {"grainRoughness", 80}})
                            : descriptor_block({{"grainAmount", 55}, {"grainRoughness", 80},
                                                {"grainSeed", entry.expected.seed}});
    CHECK(block_of(document) == edited);
    const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
    const auto reread_settings = patchy::adjustment_settings_from_layer(reread.layers().front());
    CHECK(reread_settings.has_value() && reread_settings->grain == settings->grain);
  }

  // A layer made in Patchy: one 'grnA' block, and the picture renders the same after reopening.
  const auto fresh = grain_test_document(90, 70, kTestGrain);
  CHECK(block_of(fresh) ==
        descriptor_block({{"grainAmount", 60}, {"grainSize", 40}, {"grainRoughness", 30}, {"grainSeed", 895}}));
  const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(fresh));
  CHECK(std::ranges::equal(patchy::Compositor{}.flatten_rgb8(reopened).data(),
                           patchy::Compositor{}.flatten_rgb8(fresh).data()));
  CHECK(patchy::psd::is_understood_layer_block_key("grnA"));

  // Left for a check in Photoshop: layers made in Patchy, at 8 and 16 bits.
  std::filesystem::create_directories("test-artifacts");
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    auto sheet = grain_test_document(640, 480, kTestGrain);
    sheet.layers().back().set_name("Patchy Grain 60 40 30 seed 895");
    if (depth == patchy::BitDepth::UInt16) {
      patchy::convert_document_depth(sheet, depth);
    }
    const auto path = std::filesystem::path("test-artifacts") /
                      (depth == patchy::BitDepth::UInt8 ? "grain-895.psd" : "grain-895-16.psd");
    patchy::psd::DocumentIo::write_layered_rgb8_file(sheet, path);
    const auto settings = patchy::adjustment_settings_from_layer(patchy::psd::DocumentIo::read_file(path).layers().back());
    CHECK(settings.has_value() && settings->grain == kTestGrain);
  }

  // Values outside the sliders' range are held to it, and their block still comes back as it was.
  const auto wild = descriptor_block({{"grainAmount", 400}, {"grainSize", -3}, {"grainSeed", 1}});
  const auto wild_document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'n', 'A'}, wild}}));
  const auto wild_settings = patchy::adjustment_settings_from_layer(wild_document.layers().front());
  CHECK(wild_settings.has_value() && wild_settings->grain == patchy::GrainAdjustment({100, 0, 50, 1}));
  CHECK(block_of(wild_document) == wild);
}

// Photoshop 27's Clarity and Dehaze ('clrd') adjustment layer with Dehaze set or a key Patchy
// does not know (GitHub issue 802), and a Grain ('grnA') block holding such a key, open as
// named placeholders (Clarity alone is a real layer, #895:
// psd_clarity_reads_edits_and_writes_photoshops_block): not applied,
// one notice, their sliders readable for the Layers panel (a key left out is at its default),
// the block written back byte for byte. The blocks are the documented layout written out by
// hand: u32 version 16, an empty name, class 'null', then one long per slider that is off its
// default.
void psd_clarity_dehaze_and_unknown_grain_open_as_named_placeholders() {
  // `newer_algorithm` adds Color and Vibrance's useLegacy false.
  const auto descriptor_block = [](std::initializer_list<std::pair<std::string_view, std::int32_t>> longs,
                                   bool newer_algorithm = false) {
    std::vector<std::uint8_t> bytes{0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
                                    0x00, 0x00, 0x00, 0x00, 'n',  'u',  'l',  'l'};
    const auto put_u32 = [&bytes](std::uint32_t value) {
      for (int shift = 24; shift >= 0; shift -= 8) {
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
      }
    };
    put_u32(static_cast<std::uint32_t>(longs.size() + (newer_algorithm ? 1U : 0U)));
    for (const auto& [key, value] : longs) {
      put_u32(static_cast<std::uint32_t>(key.size()));
      bytes.insert(bytes.end(), key.begin(), key.end());
      bytes.insert(bytes.end(), {'l', 'o', 'n', 'g'});
      put_u32(static_cast<std::uint32_t>(value));
    }
    if (newer_algorithm) {
      const std::string_view key = "useLegacy";
      put_u32(static_cast<std::uint32_t>(key.size()));
      bytes.insert(bytes.end(), key.begin(), key.end());
      bytes.insert(bytes.end(), {'b', 'o', 'o', 'l', 0x00});
    }
    while (bytes.size() % 4U != 0U) {
      bytes.push_back(0);
    }
    return bytes;
  };
  struct Case {
    std::array<char, 4> key;
    const char* kind;
    std::vector<std::uint8_t> payload;
    std::vector<std::pair<std::string_view, std::int32_t>> expected;
  };
  const std::vector<Case> cases{
      {{'c', 'l', 'r', 'd'}, "clarity_dehaze", descriptor_block({{"dehaze", 30}}), {{"clarity", 0}, {"dehaze", 30}}},
      {{'c', 'l', 'r', 'd'},
       "clarity_dehaze",
       descriptor_block({{"clarity", 40}, {"dehaze", -30}}),
       {{"clarity", 40}, {"dehaze", -30}}},
      {{'c', 'l', 'r', 'd'},
       "clarity_dehaze",
       descriptor_block({{"clarity", 40}, {"clarityRadius", 1}}),
       {{"clarity", 40}, {"dehaze", 0}}},
      {{'g', 'r', 'n', 'A'},
       "grain",
       descriptor_block({{"grainAmount", 40}, {"grainRoughness", 20}, {"grainSeed", 802}, {"grainMonochrome", 1}}),
       {{"grainAmount", 40}, {"grainSize", 25}, {"grainRoughness", 20}}},
  };
  for (const auto& entry : cases) {
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    const auto document =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{entry.key, entry.payload}}), options);
    CHECK(document.layers().size() == 1);
    const auto& layer = document.layers().front();
    CHECK(layer.kind() == patchy::LayerKind::Pixel);
    CHECK(!patchy::adjustment_settings_from_layer(layer).has_value());
    CHECK(patchy::adjustment_placeholder_kind(layer) == entry.kind);
    CHECK(notices.size() == 1U && notices.front().find("Patchy cannot apply") != std::string::npos &&
          notices.front().find("Dehaze") != std::string::npos &&
          notices.front().find("Grain") == std::string::npos);
    const auto values = patchy::psd::adjustment_placeholder_values(layer);
    CHECK(values.size() == entry.expected.size());
    for (std::size_t index = 0; index < values.size() && index < entry.expected.size(); ++index) {
      CHECK(values[index].key == entry.expected[index].first);
      CHECK(values[index].value == entry.expected[index].second);
    }
    const char key_text[5]{entry.key[0], entry.key[1], entry.key[2], entry.key[3], '\0'};
    CHECK(patchy::psd::is_understood_layer_block_key(key_text));
    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(resaved, 0), key_text) == entry.payload);
    // A second open and save still holds the same bytes and the same kind.
    const auto reread = patchy::psd::DocumentIo::read(resaved);
    CHECK(patchy::adjustment_placeholder_kind(reread.layers().front()) == entry.kind);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(reread), 0),
                                  key_text) == entry.payload);
  }

  // A block that is not a version 16 descriptor is still a named placeholder, with no sliders
  // to show; a layer that is not a placeholder has none either.
  const std::vector<std::uint8_t> stub{0x00, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
  const auto unreadable = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'n', 'A'}, stub}}));
  CHECK(patchy::adjustment_placeholder_kind(unreadable.layers().front()) == "grain");
  CHECK(patchy::psd::adjustment_placeholder_values(unreadable.layers().front()).empty());
  const auto plain = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({}));
  CHECK(patchy::psd::adjustment_placeholder_values(plain.layers().front()).empty());

  // The Color and Vibrance placeholder (a 'vibA' block with a key Patchy does not know) shows
  // its four sliders the same way.
  const auto color_vibrance = patchy::psd::DocumentIo::read(single_adjustment_layer_psd(
      {{{'v', 'i', 'b', 'A'},
        descriptor_block({{"temperature", 35}, {"tint", -15}, {"vibrance", 40}, {"futureSlider", 3}}, true)}}));
  CHECK(patchy::adjustment_placeholder_kind(color_vibrance.layers().front()) == "color_vibrance");
  const auto sliders = patchy::psd::adjustment_placeholder_values(color_vibrance.layers().front());
  CHECK(sliders.size() == 4U);
  if (sliders.size() == 4U) {
    CHECK(sliders[0].key == "temperature" && sliders[0].value == 35);
    CHECK(sliders[1].key == "tint" && sliders[1].value == -15);
    CHECK(sliders[2].key == "vibrance" && sliders[2].value == 40);
    CHECK(sliders[3].key == "Strt" && sliders[3].value == 0);
  }
}

// Channel Mixer output pinned to Photoshop 2026 (#250): weights and the constant sit on a
// 1/1024 scale truncated toward zero, so plain percentage math is off by one on many of
// these inputs, such as (0, 0, 153) through a 20% blue weight.
void channel_mixer_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  using Quad = std::array<int, 4>;
  struct Row {
    bool monochrome;
    Quad red;
    Quad green;
    Quad blue;
    Quad gray;
    std::array<Triple, 6> expected;
  };
  const std::array<Triple, 6> inputs{{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}, {0, 102, 34},
                                      {0, 0, 153}}};
  const std::array<Row, 6> rows{{
      {false, {70, 20, 10, 0}, {-50, 150, 0, 0}, {30, -20, 90, 0}, {40, 40, 20, 0},
       {{{46, 94, 175}, {136, 136, 136}, {93, 230, 195}, {166, 51, 71}, {24, 153, 10}, {15, 0, 138}}}},
      {false, {100, 0, 0, 30}, {0, 100, 0, -45}, {0, 0, 100, 7}, {40, 40, 20, 0},
       {{{93, 0, 222}, {212, 21, 154}, {127, 55, 255}, {255, 0, 52}, {76, 0, 52}, {76, 0, 171}}}},
      {false, {200, -200, 50, -100}, {-200, 200, 33, 150}, {17, 29, -71, 200}, {40, 40, 20, 0},
       {{{0, 255, 255}, {0, 255, 255}, {0, 255, 255}, {0, 190, 255}, {0, 255, 255}, {0, 255, 255}}}},
      {true, {100, 0, 0, 0}, {0, 100, 0, 0}, {0, 0, 100, 0}, {40, 40, 20, 0},
       {{{75, 75, 75}, {136, 136, 136}, {136, 136, 136}, {129, 129, 129}, {48, 48, 48}, {30, 30, 30}}}},
      {true, {100, 0, 0, 0}, {0, 100, 0, 0}, {0, 0, 100, 0}, {33, 51, 17, -12},
       {{{45, 45, 45}, {107, 107, 107}, {114, 114, 114}, {95, 95, 95}, {27, 27, 27}, {0, 0, 0}}}},
      {false, {33, 33, 33, 0}, {33, 34, 33, 0}, {1, 1, 1, 1}, {40, 40, 20, 0},
       {{{95, 96, 5}, {134, 136, 6}, {151, 153, 7}, {112, 113, 6}, {45, 46, 4}, {50, 50, 4}}}},
  }};
  const auto mix_row = [](const Quad& value) {
    return patchy::ChannelMixerRow{value[0], value[1], value[2], value[3]};
  };
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::ChannelMixer;
    settings.channel_mixer.monochrome = row.monochrome;
    settings.channel_mixer.red = mix_row(row.red);
    settings.channel_mixer.green = mix_row(row.green);
    settings.channel_mixer.blue = mix_row(row.blue);
    settings.channel_mixer.gray = mix_row(row.gray);
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // channels mix, so no per-channel LUT
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const auto& expected = row.expected[index];
      CHECK(adjusted.red == expected[0]);
      CHECK(adjusted.green == expected[1]);
      CHECK(adjusted.blue == expected[2]);
      // The deep path is the same mix without the 8-bit rounding.
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(static_cast<double>(deep_out[c]) - expected[c]) <= 0.5);
      }
    }
  }
  CHECK(patchy::channel_mixer_weight(20) == 204);
  CHECK(patchy::channel_mixer_weight(-71) == -727);
  CHECK(patchy::channel_mixer_weight(-200) == -2048);
}

// Photo Filter reads and writes Photoshop's 'phfl' block (#250): version 2 with a Lab color,
// a density and Preserve Luminosity. An unedited block re-emits byte for byte, an edit
// rewrites only the modeled fields, and a version the parser does not read stays a
// placeholder.
void psd_photo_filter_reads_and_writes_phfl() {
  // Photoshop 2026's own block for sRGB (236, 138, 0) at 25 % with Preserve Luminosity on.
  const std::vector<std::uint8_t> payload{0x00, 0x02, 0x00, 0x07, 0x1A, 0x3F, 0x0C, 0xF2, 0x1C, 0x6F,
                                          0x00, 0x00, 0x00, 0x00, 0x00, 0x19, 0x01, 0x00, 0x00, 0x00};
  auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'p', 'h', 'f', 'l'}, payload}}));
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::PhotoFilter);
  const auto& filter = settings->photo_filter;
  CHECK(filter.lab_l == 6719 && filter.lab_a == 3314 && filter.lab_b == 7279);
  CHECK(filter.density == 25);
  CHECK(filter.preserve_luminosity);
  CHECK(filter == patchy::PhotoFilterAdjustment{});  // Photoshop's default is Patchy's default
  const auto color = patchy::photo_filter_color(filter);
  CHECK(color.red == 236 && color.green == 138 && color.blue == 0);
  // The swatch path stores the same Lab Photoshop does for this color.
  CHECK(patchy::photo_filter_with_color({}, patchy::RgbColor{236, 138, 0}) == filter);
  const auto red = patchy::photo_filter_with_color({}, patchy::RgbColor{255, 0, 0});
  CHECK(red.lab_l == 5429 && red.lab_a == 8081 && red.lab_b == 6989);

  const auto unedited = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(unedited, 0), "phfl") == payload);

  auto edited = *settings;
  edited.photo_filter.density = 63;
  edited.photo_filter.preserve_luminosity = false;
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  const auto rewritten = patchy::psd::DocumentIo::write_layered_rgb8(document);
  auto expected = payload;
  expected[15] = 63;
  expected[16] = 0;
  CHECK(psd_layer_block_payload(psd_layer_extra_data(rewritten, 0), "phfl") == expected);
  const auto reread = patchy::adjustment_settings_from_layer(patchy::psd::DocumentIo::read(rewritten).layers().front());
  CHECK(reread.has_value());
  CHECK(reread->photo_filter == edited.photo_filter);

  // A fresh layer writes Photoshop's 20-byte shape.
  patchy::AdjustmentSettings fresh;
  fresh.kind = patchy::AdjustmentKind::PhotoFilter;
  fresh.photo_filter = patchy::photo_filter_with_color({}, patchy::RgbColor{40, 200, 120});
  fresh.photo_filter.density = 63;
  patchy::Document created(4, 4, patchy::PixelFormat::rgba8());
  patchy::Layer layer(created.allocate_layer_id(), "Photo Filter", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(4, 4));
  patchy::configure_adjustment_layer(layer, fresh);
  created.add_layer(std::move(layer));
  const auto fresh_bytes = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(created), 0), "phfl");
  CHECK(fresh_bytes.has_value());
  CHECK((*fresh_bytes == std::vector<std::uint8_t>{0x00, 0x02, 0x00, 0x07, 0x1B, 0xF5, 0xEA, 0x82, 0x0B, 0x0C,
                                                   0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0x01, 0x00, 0x00, 0x00}));

  // Version 3 is not read: the layer stays a Photo Filter placeholder with its block kept.
  auto version3 = payload;
  version3[1] = 0x03;
  const auto placeholder =
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'p', 'h', 'f', 'l'}, version3}}));
  CHECK(patchy::adjustment_placeholder_kind(placeholder.layers().front()) == "photo_filter");
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(placeholder), 0),
                                "phfl") == version3);
}

// Photo Filter output pinned to Photoshop 2026 (#250). The filter scales each XYZ (D50)
// component toward the filter color's by the density; Preserve Luminosity restores the
// source luma with PDF SetLum. These inputs match Photoshop to the level except a few bright
// clipped colors (one level); the calibration note records the wider clip gap.
void photo_filter_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    Triple lab;
    int density;
    bool preserve;
    std::array<Triple, 7> expected;
  };
  const std::array<Triple, 7> inputs{
      {{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}, {255, 255, 255}, {0, 102, 34}, {238, 34, 255}}};
  const std::array<Row, 7> rows{{
      {{6719, 3314, 7279}, 25, false,
       {{{50, 59, 180}, {133, 124, 119}, {80, 155, 210}, {194, 90, 26}, {250, 233, 225}, {17, 93, 27}, {230, 0, 226}}}},
      {{5429, 8081, 6989}, 100, false,
       {{{99, 0, 25}, {136, 0, 0}, {145, 38, 20}, {163, 0, 0}, {255, 0, 0}, {57, 36, 0}, {209, 0, 40}}}},
      {{7157, -5502, 2828}, 63, false,
       {{{0, 61, 151}, {87, 118, 97}, {0, 145, 175}, {146, 96, 7}, {166, 222, 186}, {0, 85, 17}, {174, 69, 189}}}},
      {{6719, 3314, 7279}, 25, true,
       {{{48, 57, 178}, {143, 134, 129}, {83, 158, 213}, {205, 101, 37}, {255, 255, 255}, {18, 94, 28}, {255, 28, 251}}}},
      {{5429, 8081, 6989}, 100, true,
       {{{135, 36, 61}, {231, 95, 95}, {219, 112, 94}, {239, 76, 76}, {255, 255, 255}, {83, 62, 26}, {255, 57, 95}}}},
      {{7157, -5502, 2828}, 63, true,
       {{{15, 76, 166}, {117, 148, 127}, {37, 182, 212}, {170, 120, 31}, {255, 255, 255}, {12, 97, 29}, {180, 75, 195}}}},
      {{4829, 1981, -8106}, 50, true,
       {{{14, 68, 213}, {128, 135, 166}, {51, 167, 255}, {189, 102, 71}, {255, 255, 255}, {14, 92, 54}, {188, 61, 255}}}},
  }};
  int exact = 0;
  int total = 0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::PhotoFilter;
    settings.photo_filter = patchy::PhotoFilterAdjustment{row.lab[0], row.lab[1], row.lab[2], row.density, row.preserve};
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // XYZ mixes channels
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const auto& expected = row.expected[index];
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(got[c] - expected[c]) <= 1);
        exact += got[c] == expected[c] ? 1 : 0;
        ++total;
        // The deep path skips the 8-bit stage rounding, which can move a level or two.
        CHECK(std::abs(static_cast<double>(deep_out[c]) - expected[c]) <= 2.5);
      }
    }
  }
  // The model misses five of these channel values, each by one level, all on bright colors
  // where Preserve Luminosity clips.
  std::cout << "[INFO] Photo Filter calibration: " << exact << " of " << total << " channel values exact\n";
  CHECK(exact >= total - 5);
}

// Gradient Map reads and writes Photoshop's 'grdm' block (#250): version 3 with its method
// key, or version 1 without one, RGB stops, midpoints and smoothness. An unedited block
// re-emits byte for byte, an edit regenerates Photoshop's layout keeping the noise fields,
// and a block the parser does not read stays a placeholder.
void psd_gradient_map_reads_and_writes_grdm() {
  // Photoshop 2026's blocks: black to white, Classic, 100 %; and three stops with midpoints
  // 30 (unused on the first stop), 50 and 70.
  const std::vector<std::uint8_t> bw_classic {0x00, 0x03, 0x00, 0x00, 0x47, 0x63, 0x6C, 0x73, 0x00, 0x00, 0x00, 0x11, 0x00, 0x50, 0x00, 0x72,
       0x00, 0x6F, 0x00, 0x62, 0x00, 0x65, 0x00, 0x20, 0x00, 0x62, 0x00, 0x77, 0x00, 0x5F, 0x00, 0x63,
       0x00, 0x6C, 0x00, 0x61, 0x00, 0x73, 0x00, 0x73, 0x00, 0x69, 0x00, 0x63, 0x00, 0x00, 0x00, 0x02,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0xFF, 0xFF,
       0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x32, 0x00, 0xFF, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x32, 0x00, 0xFF, 0x00, 0x02,
       0x10, 0x00, 0x00, 0x20, 0x00, 0x00, 0x78, 0x77, 0xCD, 0x49, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x08, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0x00,
       0x80, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00};
  const std::vector<std::uint8_t> three_mid {0x00, 0x03, 0x00, 0x00, 0x47, 0x63, 0x6C, 0x73, 0x00, 0x00, 0x00, 0x10, 0x00, 0x50, 0x00, 0x72,
       0x00, 0x6F, 0x00, 0x62, 0x00, 0x65, 0x00, 0x20, 0x00, 0x74, 0x00, 0x68, 0x00, 0x72, 0x00, 0x65,
       0x00, 0x65, 0x00, 0x5F, 0x00, 0x6D, 0x00, 0x69, 0x00, 0x64, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00,
       0x01, 0x9A, 0x00, 0x00, 0x00, 0x1E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0E, 0x66, 0x00, 0x00, 0x00, 0x46, 0x00, 0x00,
       0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x32, 0x00, 0xFF, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x32, 0x00, 0xFF,
       0x00, 0x02, 0x10, 0x00, 0x00, 0x20, 0x00, 0x00, 0x29, 0xF9, 0xDC, 0xD5, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x08, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00,
       0x80, 0x00, 0x80, 0x00, 0x80, 0x00, 0x00, 0x00};
  const auto read_settings = [](const std::vector<std::uint8_t>& payload) {
    return patchy::adjustment_settings_from_layer(
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, payload}})).layers().front());
  };
  const auto bw = read_settings(bw_classic);
  CHECK(bw.has_value());
  CHECK(bw->kind == patchy::AdjustmentKind::GradientMap);
  const auto& bw_gradient = bw->gradient_map.gradient;
  CHECK(bw_gradient.name == "Probe bw_classic");
  CHECK(bw_gradient.interpolation == patchy::GradientInterpolationMethod::Classic);
  CHECK(bw_gradient.smoothness == 4096);
  CHECK(!bw_gradient.reverse && !bw_gradient.dither);
  CHECK(bw_gradient.color_stops.size() == 2U);
  CHECK((bw_gradient.color_stops[1].color == patchy::RgbColor{255, 255, 255}));

  const auto three = read_settings(three_mid);
  CHECK(three.has_value());
  const auto& stops = three->gradient_map.gradient.color_stops;
  CHECK(stops.size() == 3U);
  CHECK(std::lround(stops[0].location * 4096.0F) == 410);
  CHECK(std::lround(stops[2].location * 4096.0F) == 3686);
  CHECK(std::lround(stops[2].midpoint * 100.0F) == 70);
  CHECK((stops[1].color == patchy::RgbColor{255, 0, 0}));

  // Unedited: the block comes back unchanged.
  for (const auto* payload : {&bw_classic, &three_mid}) {
    const auto document =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, *payload}}));
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                  "grdm") == *payload);
  }

  // The generator rebuilds Photoshop's exact bytes: against an original that differs only in
  // its smoothness, it writes the probe block again.
  for (const auto* payload : {&bw_classic, &three_mid}) {
    auto altered = *payload;
    const auto settings = read_settings(*payload);
    CHECK(settings.has_value());
    const std::size_t smoothness_offset = settings->gradient_map.gradient.color_stops.size() == 2U ? 112U : 130U;
    CHECK(altered[smoothness_offset] == 0x10 && altered[smoothness_offset + 1] == 0x00);
    altered[smoothness_offset] = 0x00;
    auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, altered}}));
    patchy::configure_adjustment_layer(document.layers().front(), *settings);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                  "grdm") == *payload);
  }

  // Edited: a new method and reverse land in a version 3 block that reads back the same.
  auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, bw_classic}}));
  auto edited = *bw;
  edited.gradient_map.gradient.interpolation = patchy::GradientInterpolationMethod::Linear;
  edited.gradient_map.gradient.reverse = true;
  edited.gradient_map.gradient.color_stops[0].color = patchy::RgbColor{20, 40, 200};
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  const auto rewritten = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "grdm");
  CHECK(rewritten.has_value());
  CHECK(rewritten->size() % 4U == 0U);
  CHECK((*rewritten)[2] == 1U);  // reverse
  CHECK(std::string(rewritten->begin() + 4, rewritten->begin() + 8) == "Lnr ");
  const auto reread = read_settings(*rewritten);
  CHECK(reread.has_value());
  CHECK(reread->gradient_map == edited.gradient_map);

  // Version 1 has no method key and means Classic.
  std::vector<std::uint8_t> version1(bw_classic.begin(), bw_classic.begin() + 4);
  version1[1] = 0x01;
  version1.insert(version1.end(), bw_classic.begin() + 8, bw_classic.end() - 4);
  const auto v1 = read_settings(version1);
  CHECK(v1.has_value());
  CHECK(v1->kind == patchy::AdjustmentKind::GradientMap);
  CHECK(v1->gradient_map.gradient.interpolation == patchy::GradientInterpolationMethod::Classic);
  CHECK(v1->gradient_map.gradient.color_stops == bw_gradient.color_stops);

  // Each stop has its own color space. These are wire values (big-endian), including
  // the signed a*/b* of a Photoshop dark-blue stop, and 75% black expressed as gray.
  struct StopCase {
    std::array<std::uint16_t, 5> values;
    patchy::RgbColor expected;
  };
  const std::array stop_cases{
      StopCase{{2, 0, 65535, 65535, 65535}, {0, 255, 255}},
      StopCase{{7, 0x0308, 0x097e, 0xefd2, 0}, {20, 10, 80}},
      StopCase{{8, 7500, 0, 0, 0}, {64, 64, 64}},
  };
  for (const auto& sample : stop_cases) {
    auto block = bw_classic;
    for (std::size_t i = 0; i < sample.values.size(); ++i) {
      block[56 + i * 2] = static_cast<std::uint8_t>(sample.values[i] >> 8U);
      block[57 + i * 2] = static_cast<std::uint8_t>(sample.values[i]);
    }
    const auto imported =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, block}}));
    const auto decoded = patchy::adjustment_settings_from_layer(imported.layers().front());
    CHECK(decoded.has_value() && decoded->kind == patchy::AdjustmentKind::GradientMap);
    const auto actual = decoded->gradient_map.gradient.color_stops.front().color;
    CHECK(std::abs(int(actual.red) - sample.expected.red) <= 1);
    CHECK(std::abs(int(actual.green) - sample.expected.green) <= 1);
    CHECK(std::abs(int(actual.blue) - sample.expected.blue) <= 1);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(imported), 0),
                                  "grdm") == block);
  }

  // Photoshop writes solid stops in the document space. Keep those component values
  // on a native-mode save and encode display RGB stops when the save changes mode.
  for (const auto& sample : stop_cases) {
    const auto stop_space = sample.values.front();
    const auto mode = stop_space == 2 ? patchy::psd::kColorModeCmyk :
        stop_space == 7 ? patchy::psd::kColorModeLab : patchy::psd::kColorModeGrayscale;
    auto block = bw_classic;
    for (std::size_t i = 0; i < 5; ++i) {
      const auto first = sample.values[i];
      const auto last = i == 0 ? stop_space : std::uint16_t{0};
      block[56 + i * 2] = static_cast<std::uint8_t>(first >> 8U);
      block[57 + i * 2] = static_cast<std::uint8_t>(first);
      block[76 + i * 2] = static_cast<std::uint8_t>(last >> 8U);
      block[77 + i * 2] = static_cast<std::uint8_t>(last);
    }
    auto native = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g','r','d','m'}, block}}, mode));
    const auto& original = std::as_const(native).layers().front();
    const auto settings = patchy::adjustment_settings_from_layer(original);
    CHECK(settings && settings->native_gradient_map);
    if (stop_space == 2) {
      const auto midpoint = patchy::native_gradient_inks(*settings->native_gradient_map, 0.5);
      CHECK((midpoint == std::array<std::uint16_t, 4>{0, 32768, 32768, 32768}));
    }
    const auto native_bytes = patchy::psd::DocumentIo::write_layered_rgb8(native);
    CHECK(native_bytes[25] == mode);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(native_bytes, 0), "grdm") == block);
    patchy::psd::WriteOptions rgb;
    rgb.preserve_source_color_mode = false;
    const auto converted = patchy::psd::DocumentIo::write_layered_rgb8(native, rgb);
    CHECK(converted[25] == patchy::psd::kColorModeRgb);
    const auto rgb_block = psd_layer_block_payload(psd_layer_extra_data(converted, 0), "grdm");
    CHECK(rgb_block.has_value() && (*rgb_block)[57] == 0 && (*rgb_block)[77] == 0);
    const auto projected = read_settings(*rgb_block);
    CHECK(projected && projected->gradient_map == settings->gradient_map);
    auto edited_map = *settings;
    edited_map.gradient_map.gradient.color_stops.front().color = {12, 34, 56};
    patchy::configure_adjustment_layer(native.layers().front(), edited_map);
    CHECK(!patchy::adjustment_settings_from_layer(original)->native_gradient_map);
    patchy::configure_adjustment_layer(native.layers().front(), *settings);
    CHECK(patchy::adjustment_settings_from_layer(original)->native_gradient_map != nullptr);
  }

  // An HSB stop is not read: the layer stays a Gradient Map placeholder with its block kept.
  auto hsb = bw_classic;
  hsb[57] = 0x01;
  const auto placeholder =
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'g', 'r', 'd', 'm'}, hsb}}));
  CHECK(patchy::adjustment_placeholder_kind(placeholder.layers().front()) == "gradient_map");
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(placeholder), 0),
                                "grdm") == hsb);

  // Metadata round trip of a fresh map.
  patchy::AdjustmentSettings fresh;
  fresh.kind = patchy::AdjustmentKind::GradientMap;
  CHECK(fresh.gradient_map.gradient.color_stops.size() == 2U);
  patchy::Layer layer(1, "Gradient Map", patchy::LayerKind::Adjustment);
  fresh.gradient_map.gradient.name = "Mine";
  fresh.gradient_map.gradient.interpolation = patchy::GradientInterpolationMethod::Perceptual;
  patchy::configure_adjustment_layer(layer, fresh);
  const auto from_metadata = patchy::adjustment_settings_from_layer(layer);
  CHECK(from_metadata.has_value());
  CHECK(from_metadata->gradient_map == fresh.gradient_map);
}

void psd_lab_adjustment_channels_masks_and_native_edits() {
  using patchy::BitDepth;
  using patchy::LayerKind;
  using Sample = std::array<std::uint16_t, 3>;
  for (const bool deep : {false, true}) {
    const auto depth = deep ? BitDepth::UInt16 : BitDepth::UInt8;
    const auto format = deep ? patchy::PixelFormat::rgb16() : patchy::PixelFormat::rgb8();
    const Sample input = deep ? Sample{16383, 32767, 49151} : Sample{31, 127, 192};
    const Sample four_levels = deep ? Sample{21844, 43689, 65535} : Sample{0, 85, 255};
    patchy::Document document(2, 1, format);
    auto space = std::make_shared<patchy::PsdNativeColorSpace>();
    space->mode = patchy::psd::kColorModeLab;
    space->depth = depth;
    document.metadata().psd_native_color_space = space;
    auto& base = document.add_pixel_layer("Original", patchy::PixelBuffer(2, 1, format));
    auto color = std::make_shared<patchy::PsdNativeLayerColors>();
    color->width = 2;
    color->height = 1;
    color->space = space;
    color->imported = std::make_shared<patchy::Layer>(base);
    for (std::size_t c = 0; c < 3; ++c) {
      for (int x = 0; x < 2; ++x) {
        if (deep) color->planes[c].push_back(static_cast<std::uint8_t>(input[c] >> 8U));
        color->planes[c].push_back(static_cast<std::uint8_t>(input[c]));
      }
    }
    base.set_psd_native_colors(color);
    patchy::Layer layer(document.allocate_layer_id(), "Posterize", LayerKind::Adjustment);
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Posterize;
    settings.posterize.levels = 4;
    patchy::configure_adjustment_layer(layer, settings);
    layer.unknown_psd_blocks().push_back({"post", {0, 4, 0, 0}, false});
    patchy::PixelBuffer mask(2, 1, patchy::PixelFormat::gray8());
    mask.data()[0] = 255;
    layer.set_mask({{0, 0, 2, 1}, std::move(mask), 0, false});
    auto adj_source = std::make_shared<patchy::PsdNativeLayerColors>();
    adj_source->space = space;
    adj_source->imported = std::make_shared<patchy::Layer>(layer);
    layer.set_psd_native_colors(adj_source);
    document.add_layer(std::move(layer));
    const auto read_sample = [deep](const patchy::PixelBuffer& plates, int x) {
      Sample value{};
      if (deep) std::memcpy(value.data(), plates.pixel(x, 0), sizeof(value));
      else std::copy_n(plates.pixel(x, 0), 3, value.begin());
      return value;
    };
    const auto plates = patchy::render_native_lab_adjustments(document, {0, 0, 2, 1}, depth, nullptr,
                                                               patchy::LabRenderOutput::NativeLab);
    CHECK(plates && read_sample(*plates, 0) == four_levels && read_sample(*plates, 1) == input);
    const auto display = patchy::render_native_lab_adjustments(document, {0, 0, 1, 1}, depth);
    CHECK(display && display->format().channels == 4 && display->format().bit_depth == depth);
    if (deep) CHECK(display->pixel(0, 0)[6] == 255 && display->pixel(0, 0)[7] == 255);
    else CHECK(display->pixel(0, 0)[3] == 255);

    auto& adjustment = document.layers().back();
    adjustment.set_opacity(0.5F);
    const auto half = patchy::render_native_lab_adjustments(document, {0, 0, 1, 1}, depth, nullptr,
                                                            patchy::LabRenderOutput::NativeLab);
    CHECK(half.has_value());
    for (std::size_t c = 0; c < 3; ++c) {
      CHECK(read_sample(*half, 0)[c] == std::lround((input[c] + four_levels[c]) * 0.5));
    }
    adjustment.set_opacity(1.0F);
    settings.posterize.levels = 7;
    patchy::configure_adjustment_layer(adjustment, settings);
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    CHECK(bytes[23] == static_cast<std::uint8_t>(depth) && bytes[25] == patchy::psd::kColorModeLab);
    patchy::psd::ReadOptions read_options;
    read_options.keep_bit_depth = true;
    const auto saved = patchy::psd::DocumentIo::read(bytes, read_options);
    CHECK(patchy::adjustment_settings_from_layer(saved.layers().back())->posterize.levels == 7);
    CHECK(saved.layers().back().mask().has_value());
    CHECK(patchy::layer_mask_alpha_at(saved.layers().back(), 0, 0) == 1.0F);
    CHECK(patchy::layer_mask_alpha_at(saved.layers().back(), 1, 0) == 0.0F);
    CHECK(saved.layers().front().psd_native_colors() != nullptr);
    CHECK(saved.layers().front().psd_native_colors()->planes == color->planes);
    std::filesystem::create_directories("test-artifacts");
    const auto artifact = std::filesystem::path("test-artifacts") /
        (deep ? "lab-posterize-edited16.psd" : "lab-posterize-edited8.psd");
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, artifact);

    // Photoshop's native Lab TIFFs change a* alone for slot 2 and ignore a
    // nonidentity master. The same routing applies to point curves and Levels.
    for (const auto kind : {patchy::AdjustmentKind::Curves, patchy::AdjustmentKind::Levels}) {
      auto probe = document;
      auto& current = probe.layers().back();
      patchy::AdjustmentSettings tone;
      tone.kind = kind;
      const bool curves = kind == patchy::AdjustmentKind::Curves;
      const auto payload = curves ? patchy::psd::photoshop_curves_payload(tone.curves, nullptr) :
                                    patchy::psd::photoshop_levels_payload(tone.levels);
      current.unknown_psd_blocks() = {{curves ? "curv" : "levl", payload, false}};
      patchy::configure_adjustment_layer(current, tone);
      current.set_psd_native_colors(nullptr);
      auto tone_source = std::make_shared<patchy::PsdNativeLayerColors>();
      tone_source->space = space;
      tone_source->imported = std::make_shared<patchy::Layer>(current);
      current.set_psd_native_colors(tone_source);
      if (curves) {
        tone.curves.rgb = {{0, 13}, {255, 13}};
        tone.curves.green = {{0, 85}, {255, 85}};
      } else {
        tone.levels.black_output = tone.levels.white_output = 13;
        tone.levels.green.black_output = tone.levels.green.white_output = 85;
      }
      patchy::configure_adjustment_layer(current, tone);
      const auto toned = patchy::render_native_lab_adjustments(probe, {0, 0, 2, 1}, depth, nullptr,
                                                               patchy::LabRenderOutput::NativeLab);
      CHECK(toned.has_value());
      CHECK((read_sample(*toned, 0) == Sample{input[0], static_cast<std::uint16_t>(deep ? 85 * 257 : 85), input[2]}));
      CHECK(read_sample(*toned, 1) == input);
      const auto tone_bytes = patchy::psd::DocumentIo::write_layered_rgb8(probe);
      CHECK(tone_bytes[25] == patchy::psd::kColorModeLab);
      const auto tone_saved = patchy::psd::DocumentIo::read(tone_bytes, read_options);
      const auto restored = patchy::adjustment_settings_from_layer(tone_saved.layers().back());
      CHECK(restored && restored->kind == kind);
      if (curves) CHECK(restored->curves == tone.curves);
      else CHECK(restored->levels == tone.levels);
      const auto name = std::string(curves ? "lab-curves-edited" : "lab-levels-edited") + (deep ? "16.psd" : "8.psd");
      patchy::psd::DocumentIo::write_layered_rgb8_file(probe, std::filesystem::path("test-artifacts") / name);
    }

    // Photoshop's full L* ramps put the first white sample at 64/255 or
    // 16447/65535 for Threshold 64. Both output chroma planes are neutral.
    for (const auto light_kind : {patchy::AdjustmentKind::Threshold, patchy::AdjustmentKind::BrightnessContrast}) {
      const bool threshold = light_kind == patchy::AdjustmentKind::Threshold;
      for (const bool legacy : {false, true}) {
        if (threshold && legacy) continue;
        auto probe = document;
        auto& current = probe.layers().back();
        patchy::AdjustmentSettings tone;
        tone.kind = light_kind;
        tone.brightness_contrast.use_legacy = legacy;
        patchy::configure_adjustment_layer(current, tone);
        current.set_psd_native_colors(nullptr);
        auto& blocks = current.unknown_psd_blocks();
        blocks.clear();
        if (threshold) {
          blocks.push_back({"thrs", {0, 128, 0, 0}, false});
        } else {
          blocks.push_back({"brit", {0, 0, 0, 0, 0, static_cast<std::uint8_t>(legacy ? 127 : 0),
                                     static_cast<std::uint8_t>(legacy), 0}, false});
          if (!legacy) {
            // Modern Photoshop requires the Lab descriptor field even when false.
            // Classic files carry the flag in brit and need no descriptor.
            patchy::Layer empty(0, "Original", LayerKind::Adjustment);
            const auto data = patchy::psd::photoshop_brightness_contrast_descriptor_payload(tone.brightness_contrast, empty);
            CHECK(data.has_value());
            blocks.push_back({"CgEd", *data, false});
          }
        }
        auto source = std::make_shared<patchy::PsdNativeLayerColors>();
        source->space = space;
        source->brightness_contrast_lightness_only = legacy;
        source->imported = std::make_shared<patchy::Layer>(current);
        current.set_psd_native_colors(source);
        if (threshold) tone.threshold.level = 64;
        else tone.brightness_contrast.brightness = 25;
        patchy::configure_adjustment_layer(current, tone);
        const auto bytes_after_edit = patchy::psd::DocumentIo::write_layered_rgb8(probe);
        CHECK(bytes_after_edit[25] == patchy::psd::kColorModeLab);
        const auto roundtrip = patchy::psd::DocumentIo::read(bytes_after_edit, read_options);
        const auto& reopened = roundtrip.layers().back();
        const auto imported_settings = patchy::adjustment_settings_from_layer(reopened);
        CHECK(imported_settings && imported_settings->kind == light_kind && reopened.psd_native_colors());
        CHECK(reopened.psd_native_colors()->brightness_contrast_lightness_only == legacy);
        const auto rendered = patchy::render_native_lab_adjustments(roundtrip, {0, 0, 2, 1}, depth, nullptr,
                                                                   patchy::LabRenderOutput::NativeLab);
        CHECK(rendered.has_value() && read_sample(*rendered, 1) == input);
        const auto first = read_sample(*rendered, 0);
        if (threshold) {
          CHECK(imported_settings->threshold.level == 64);
          const auto neutral = static_cast<std::uint16_t>(deep ? 32768 : 128);
          CHECK((first == Sample{0, neutral, neutral}));
          auto edges = std::make_shared<patchy::PsdNativeLayerColors>(*color);
          edges->planes[0] = deep ? std::vector<std::uint8_t>{0x40, 0x3e, 0x40, 0x3f} :
                                    std::vector<std::uint8_t>{63, 64};
          probe.layers().front().set_psd_native_colors(edges);
          current.clear_mask();
          const auto boundary = patchy::render_native_lab_adjustments(probe, {0, 0, 2, 1}, depth, nullptr,
                                                                      patchy::LabRenderOutput::NativeLab);
          CHECK(boundary.has_value() && read_sample(*boundary, 0)[0] == 0 &&
                read_sample(*boundary, 1)[0] == (deep ? 65535 : 255));
        } else {
          CHECK(imported_settings->brightness_contrast.brightness == 25);
          CHECK(first[0] > input[0]);
          CHECK((first[1] == input[1]) == legacy && (first[2] == input[2]) == legacy);
          const auto raw = std::find_if(reopened.unknown_psd_blocks().begin(), reopened.unknown_psd_blocks().end(),
                                        [](const auto& block) { return block.key == "CgEd"; });
          if (legacy) {
            CHECK(raw == reopened.unknown_psd_blocks().end());
          } else {
            CHECK(raw != reopened.unknown_psd_blocks().end());
            patchy::psd::BigEndianReader reader(raw->payload);
            CHECK(reader.read_u32() == 16);
            CHECK(!patchy::psd::read_descriptor(reader).values.at("Lab ").bool_value);
          }
        }
        const std::string kind = threshold ? "threshold" : legacy ? "bc-legacy" : "bc-modern";
        const auto path = std::filesystem::path("test-artifacts") / ("lab-" + kind + "-edited" +
                                                                    (deep ? "16.psd" : "8.psd"));
        patchy::psd::write_file_bytes(path, bytes_after_edit);
      }
    }

    settings.kind = patchy::AdjustmentKind::Invert;
    patchy::configure_adjustment_layer(adjustment, settings);
    const auto inverted = patchy::render_native_lab_adjustments(document, {0, 0, 1, 1}, depth, nullptr,
                                                                patchy::LabRenderOutput::NativeLab);
    CHECK(inverted.has_value());
    for (std::size_t c = 0; c < 3; ++c) CHECK(read_sample(*inverted, 0)[c] == (deep ? 65535 : 255) - input[c]);
    adjustment.set_blend_mode(patchy::BlendMode::Multiply);
    CHECK(!patchy::render_native_lab_adjustments(document, {0, 0, 1, 1}, depth));
    adjustment.set_blend_mode(patchy::BlendMode::Normal);
    document.layers().front().pixels().data()[0] = 17;
    CHECK(!patchy::render_native_lab_adjustments(document, {0, 0, 1, 1}, depth));
    CHECK(!patchy::psd::DocumentIo::layered_save_keeps_source_color_mode(document));
  }
}

// Gradient Map output pinned to Photoshop 2026 (#250): luma round((30R + 59G + 11B) / 100)
// through the gradient, with the two-stop Classic ease, the midpoint and smoothness rules of
// gradient fills, and the Perceptual and Linear methods. Photoshop's luma differs by one
// level from this formula on about 1.5 % of colors, such as (0, 255, 255).
void gradient_map_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  const std::array<Triple, 11> inputs{{{0, 0, 0}, {32, 32, 32}, {64, 64, 64}, {128, 128, 128}, {192, 192, 192},
                                       {240, 240, 240}, {255, 255, 255}, {17, 68, 204}, {204, 102, 34},
                                       {0, 255, 255}, {238, 34, 255}}};
  struct Case {
    const char* name;
    std::array<Triple, 11> expected;
  };
  const std::array<Case, 10> cases{{
      {"bw_classic", {{{0, 0, 0}, {22, 22, 22}, {52, 52, 52}, {128, 128, 128}, {204, 204, 204}, {246, 246, 246}, {255, 255, 255}, {56, 56, 56}, {125, 125, 125}, {189, 189, 189}, {117, 117, 117}}}},
      {"bw_linear", {{{0, 0, 0}, {82, 82, 82}, {125, 125, 125}, {188, 188, 188}, {231, 231, 231}, {251, 251, 251}, {255, 255, 255}, {129, 129, 129}, {186, 186, 186}, {224, 224, 224}, {181, 181, 181}}}},
      {"bw_perceptual", {{{0, 0, 0}, {2, 2, 2}, {23, 23, 23}, {100, 100, 100}, {190, 190, 190}, {243, 243, 243}, {255, 255, 255}, {26, 26, 26}, {96, 96, 96}, {171, 171, 171}, {88, 88, 88}}}},
      {"bw_smooth0", {{{0, 0, 0}, {32, 32, 32}, {64, 64, 64}, {128, 128, 128}, {192, 192, 192}, {240, 240, 240}, {255, 255, 255}, {68, 68, 68}, {125, 125, 125}, {178, 178, 178}, {119, 119, 119}}}},
      {"rb_classic", {{{255, 0, 0}, {233, 0, 22}, {203, 0, 52}, {127, 0, 128}, {51, 0, 204}, {9, 0, 246}, {0, 0, 255}, {199, 0, 56}, {130, 0, 125}, {66, 0, 189}, {138, 0, 117}}}},
      {"rb_perceptual", {{{255, 0, 0}, {236, 47, 60}, {208, 68, 98}, {140, 83, 163}, {68, 66, 219}, {18, 27, 249}, {0, 0, 255}, {205, 70, 102}, {143, 83, 160}, {83, 72, 208}, {149, 83, 155}}}},
      {"rb_linear", {{{255, 0, 0}, {245, 0, 82}, {231, 0, 125}, {187, 0, 188}, {124, 0, 231}, {52, 0, 251}, {0, 0, 255}, {229, 0, 129}, {189, 0, 186}, {139, 0, 224}, {194, 0, 181}}}},
      {"rb_reverse", {{{0, 0, 255}, {22, 0, 233}, {52, 0, 203}, {128, 0, 127}, {204, 0, 51}, {246, 0, 9}, {255, 0, 0}, {56, 0, 199}, {125, 0, 130}, {189, 0, 66}, {117, 0, 138}}}},
      {"three_mid", {{{0, 0, 0}, {10, 0, 0}, {89, 0, 0}, {255, 0, 0}, {255, 112, 0}, {255, 255, 0}, {255, 255, 0}, {100, 0, 0}, {252, 0, 0}, {255, 83, 0}, {243, 0, 0}}}},
      {"three_mid_smooth0", {{{0, 0, 0}, {16, 0, 0}, {96, 0, 0}, {255, 1, 0}, {255, 115, 0}, {255, 255, 0}, {255, 255, 0}, {105, 0, 0}, {249, 0, 0}, {255, 91, 0}, {235, 0, 0}}}},
  }};
  const auto stop = [](int location, int midpoint, patchy::RgbColor color) {
    return patchy::GradientColorStop{static_cast<float>(location) / 4096.0F, color,
                                     static_cast<float>(midpoint) / 100.0F};
  };
  const patchy::RgbColor black{0, 0, 0};
  const patchy::RgbColor white{255, 255, 255};
  const patchy::RgbColor red{255, 0, 0};
  const patchy::RgbColor blue{0, 0, 255};
  const patchy::RgbColor yellow{255, 255, 0};
  int worst_overall = 0;
  for (const auto& test_case : cases) {
    const std::string name = test_case.name;
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::GradientMap;
    auto& gradient = settings.gradient_map.gradient;
    gradient.smoothness = name.find("smooth0") != std::string::npos ? 0 : 4096;
    gradient.interpolation = name.find("linear") != std::string::npos ? patchy::GradientInterpolationMethod::Linear
                             : name.find("perceptual") != std::string::npos
                                 ? patchy::GradientInterpolationMethod::Perceptual
                                 : patchy::GradientInterpolationMethod::Classic;
    gradient.reverse = name.find("reverse") != std::string::npos;
    if (name.rfind("bw_", 0) == 0) {
      gradient.color_stops = {stop(0, 50, black), stop(4096, 50, white)};
    } else if (name.rfind("rb_", 0) == 0) {
      gradient.color_stops = {stop(0, 50, red), stop(4096, 50, blue)};
    } else {
      gradient.color_stops = {stop(410, 30, black), stop(2048, 50, red), stop(3686, 70, yellow)};
    }
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // luma mixes channels
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    int worst = 0;
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        const int error = std::abs(got[c] - test_case.expected[index][c]);
        worst = std::max(worst, error);
        CHECK(std::abs(static_cast<double>(deep_out[c]) - got[c]) <= 3.0);
      }
    }
    std::cout << "[INFO] Gradient Map " << name << ": worst " << worst << '\n';
    worst_overall = std::max(worst_overall, worst);
  }
  CHECK(worst_overall <= 1);
}

// The Black & White dialog's presets and slider measurement (#528): permanent unique ids, the
// first preset is the default weights, applying one keeps the tint, and the measurement splits
// each pixel's spans between the primary and secondary weights, ignoring grays and
// transparent pixels, at any depth.
void black_white_presets_and_weight_influence() {
  // Neutral presets first (ids black_white.*), then tinted ones (black_white.tinted.*).
  const auto presets = patchy::builtin_black_white_presets();
  CHECK(presets.size() == 21);
  std::unordered_set<std::string_view> ids;
  bool seen_tinted = false;
  std::size_t tinted_count = 0;
  for (const auto& preset : presets) {
    const std::string_view id(preset.id);
    CHECK(id.starts_with("black_white."));
    CHECK(id.starts_with("black_white.tinted.") == preset.tint);
    CHECK(ids.insert(preset.id).second);
    CHECK(!seen_tinted || preset.tint);
    seen_tinted = seen_tinted || preset.tint;
    tinted_count += preset.tint ? 1U : 0U;
    for (const auto weight : preset.weights) {
      CHECK(weight >= -200 && weight <= 300);
    }
  }
  CHECK(tinted_count == 9);
  CHECK(std::string_view(presets[0].id) == "black_white.default");
  const patchy::BlackWhiteAdjustment defaults;
  CHECK(patchy::matching_black_white_preset(defaults) == &presets[0]);

  // A neutral preset clears Tint but keeps the color for later; a tinted one sets both.
  patchy::BlackWhiteAdjustment tinted;
  tinted.tint = true;
  tinted.tint_color = patchy::RgbColor{40, 90, 220};
  const auto red_lens = patchy::black_white_with_preset(tinted, presets[4]);
  CHECK(std::string_view(presets[4].id) == "black_white.red_lens");
  CHECK(red_lens.reds == 115 && red_lens.yellows == 95 && red_lens.greens == -15 && red_lens.cyans == -45 &&
        red_lens.blues == -55 && red_lens.magentas == 105);
  CHECK(!red_lens.tint && (red_lens.tint_color == patchy::RgbColor{40, 90, 220}));
  CHECK(patchy::matching_black_white_preset(red_lens) == &presets[4]);
  auto edited = red_lens;
  edited.reds += 1;
  CHECK(patchy::matching_black_white_preset(edited) == nullptr);
  auto ticked = red_lens;
  ticked.tint = true;
  CHECK(patchy::matching_black_white_preset(ticked) == nullptr);
  const auto sepia = std::find_if(presets.begin(), presets.end(), [](const patchy::BlackWhitePreset& preset) {
    return std::string_view(preset.id) == "black_white.tinted.sepia";
  });
  CHECK(sepia != presets.end());
  if (sepia != presets.end()) {
    const auto sepia_settings = patchy::black_white_with_preset(red_lens, *sepia);
    CHECK(sepia_settings.tint && (sepia_settings.tint_color == patchy::RgbColor{162, 128, 86}));
    CHECK(patchy::matching_black_white_preset(sepia_settings) == &*sepia);
    auto recolored = sepia_settings;
    recolored.tint_color.red = 161;
    CHECK(patchy::matching_black_white_preset(recolored) == nullptr);
    const auto back = patchy::black_white_with_preset(sepia_settings, presets[0]);
    CHECK(!back.tint);
  }

  // Tint Hue and Saturation: hue in degrees, saturation the chroma; the color they build keeps
  // that saturation exactly and the hue within a degree (the dialog never re-derives the sliders
  // from a color they built, so a drag cannot drift).
  const auto hue_distance = [](int a, int b) {
    const auto difference = std::abs(a - b) % 360;
    return std::min(difference, 360 - difference);
  };
  for (int saturation = 0; saturation <= 100; saturation += 5) {
    for (int hue = 0; hue < 360; hue += 7) {
      const auto color = patchy::black_white_tint_color(hue, saturation);
      const auto back_hs = patchy::black_white_tint_hue_saturation(color, hue);
      CHECK(back_hs.saturation == saturation);
      if (saturation >= 20) {
        CHECK(hue_distance(back_hs.hue, hue) <= 1);
      }
    }
  }
  const auto gray_tint = patchy::black_white_tint_hue_saturation(patchy::RgbColor{90, 90, 90}, 210);
  CHECK(gray_tint.hue == 210 && gray_tint.saturation == 0);
  const auto red = patchy::black_white_tint_hue_saturation(patchy::RgbColor{255, 0, 0});
  CHECK(red.hue == 0 && red.saturation == 100);
  const auto cyan = patchy::black_white_tint_hue_saturation(patchy::RgbColor{0, 255, 255});
  CHECK(cyan.hue == 180 && cyan.saturation == 100);
  // Photoshop's default tint (225, 211, 179): hue 42, chroma 46 of 255.
  const auto default_tint = patchy::black_white_tint_hue_saturation(patchy::BlackWhiteAdjustment{}.tint_color);
  CHECK(default_tint.hue == 42 && default_tint.saturation == 18);

  // Two reds, two yellows, two oranges, two grays and two transparent blues.
  patchy::PixelBuffer pixels(10, 1, patchy::PixelFormat::rgba8());
  const std::array<std::array<std::uint8_t, 4>, 10> colors{{{255, 0, 0, 255},
                                                            {255, 0, 0, 255},
                                                            {255, 255, 0, 255},
                                                            {255, 255, 0, 255},
                                                            {255, 128, 0, 255},
                                                            {255, 128, 0, 255},
                                                            {90, 90, 90, 255},
                                                            {200, 200, 200, 255},
                                                            {0, 0, 255, 0},
                                                            {0, 0, 255, 0}}};
  for (std::int32_t x = 0; x < 10; ++x) {
    std::copy(colors[static_cast<std::size_t>(x)].begin(), colors[static_cast<std::size_t>(x)].end(),
              pixels.pixel(x, 0));
  }
  const auto near = [](double value, double expected) { return std::abs(value - expected) < 1e-9; };
  // Reds: 2 * 255 + 2 * 127; yellows: 2 * 255 + 2 * 128; total 2 * 1020.
  const auto influence = patchy::black_white_weight_influence(pixels);
  CHECK(near(influence[0], 764.0 / 1530.0));
  CHECK(near(influence[1], 766.0 / 1530.0));
  CHECK(near(influence[2], 0.0) && near(influence[3], 0.0) && near(influence[4], 0.0) && near(influence[5], 0.0));

  // The same image at 16 bits measures the same.
  auto deep = patchy::PixelBuffer(10, 1, patchy::PixelFormat{patchy::ColorMode::RGB, patchy::BitDepth::UInt16, 4});
  for (std::int32_t x = 0; x < 10; ++x) {
    const auto& color = colors[static_cast<std::size_t>(x)];
    patchy::store_pixel(deep.format(), deep.pixel(x, 0),
                        {static_cast<float>(color[0]), static_cast<float>(color[1]), static_cast<float>(color[2]),
                         static_cast<float>(color[3])});
  }
  const auto deep_influence = patchy::black_white_weight_influence(deep);
  for (std::size_t index = 0; index < 6; ++index) {
    CHECK(std::abs(deep_influence[index] - influence[index]) < 1e-6);
  }

  // A gray or empty buffer measures nothing.
  patchy::PixelBuffer gray(4, 4, patchy::PixelFormat::rgb8());
  gray.clear(120);
  const auto none = patchy::black_white_weight_influence(gray);
  CHECK(std::all_of(none.begin(), none.end(), [](double value) { return value == 0.0; }));
  CHECK(patchy::black_white_weight_influence(patchy::PixelBuffer{})[0] == 0.0);

  // A large buffer is sampled, not read whole: a 2000x2000 half-blue image still splits evenly
  // between blues and nothing else.
  patchy::PixelBuffer large(2000, 2000, patchy::PixelFormat::rgb8());
  large.clear(0);
  for (std::int32_t y = 0; y < 2000; ++y) {
    for (std::int32_t x = 0; x < 1000; ++x) {
      large.pixel(x, y)[2] = 255;
    }
  }
  const auto sampled = patchy::black_white_weight_influence(large, 1000);
  CHECK(near(sampled[4], 1.0));
}

// Black & White reads and writes Photoshop's 'blwh' descriptor block (#250): the six
// weights, the tint flag and the tint color. An unedited block re-emits byte for byte, an
// edit rewrites only the modeled values, and a fresh layer starts from Photoshop's own block.
void psd_black_white_reads_and_writes_blwh() {
  // Photoshop 2026's blocks: the default weights without a tint, and with a (40, 90, 220) tint.
  const std::vector<std::uint8_t> default_block {0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x6E, 0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x52, 0x64,
       0x20, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x00,
       0x59, 0x6C, 0x6C, 0x77, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x00,
       0x00, 0x00, 0x47, 0x72, 0x6E, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x28,
       0x00, 0x00, 0x00, 0x00, 0x43, 0x79, 0x6E, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00,
       0x00, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x42, 0x6C, 0x20, 0x20, 0x6C, 0x6F, 0x6E, 0x67,
       0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x4D, 0x67, 0x6E, 0x74, 0x6C, 0x6F,
       0x6E, 0x67, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x07, 0x75, 0x73, 0x65, 0x54,
       0x69, 0x6E, 0x74, 0x62, 0x6F, 0x6F, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x09, 0x74, 0x69,
       0x6E, 0x74, 0x43, 0x6F, 0x6C, 0x6F, 0x72, 0x4F, 0x62, 0x6A, 0x63, 0x00, 0x00, 0x00,
       0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x52, 0x47, 0x42, 0x43, 0x00, 0x00, 0x00,
       0x03, 0x00, 0x00, 0x00, 0x00, 0x52, 0x64, 0x20, 0x20, 0x64, 0x6F, 0x75, 0x62, 0x00,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x47, 0x72, 0x6E,
       0x20, 0x64, 0x6F, 0x75, 0x62, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x42, 0x6C, 0x20, 0x20, 0x64, 0x6F, 0x75, 0x62, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x62, 0x77, 0x50, 0x72, 0x65,
       0x73, 0x65, 0x74, 0x4B, 0x69, 0x6E, 0x64, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00,
       0x04, 0x00, 0x00, 0x00, 0x1B, 0x62, 0x6C, 0x61, 0x63, 0x6B, 0x41, 0x6E, 0x64, 0x57,
       0x68, 0x69, 0x74, 0x65, 0x50, 0x72, 0x65, 0x73, 0x65, 0x74, 0x46, 0x69, 0x6C, 0x65,
       0x4E, 0x61, 0x6D, 0x65, 0x54, 0x45, 0x58, 0x54, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
       0x00, 0x00};
  const std::vector<std::uint8_t> tint_block {0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
       0x6E, 0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x52, 0x64,
       0x20, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x00,
       0x59, 0x6C, 0x6C, 0x77, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x00,
       0x00, 0x00, 0x47, 0x72, 0x6E, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x28,
       0x00, 0x00, 0x00, 0x00, 0x43, 0x79, 0x6E, 0x20, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00,
       0x00, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x42, 0x6C, 0x20, 0x20, 0x6C, 0x6F, 0x6E, 0x67,
       0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x00, 0x4D, 0x67, 0x6E, 0x74, 0x6C, 0x6F,
       0x6E, 0x67, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x07, 0x75, 0x73, 0x65, 0x54,
       0x69, 0x6E, 0x74, 0x62, 0x6F, 0x6F, 0x6C, 0x01, 0x00, 0x00, 0x00, 0x09, 0x74, 0x69,
       0x6E, 0x74, 0x43, 0x6F, 0x6C, 0x6F, 0x72, 0x4F, 0x62, 0x6A, 0x63, 0x00, 0x00, 0x00,
       0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x52, 0x47, 0x42, 0x43, 0x00, 0x00, 0x00,
       0x03, 0x00, 0x00, 0x00, 0x00, 0x52, 0x64, 0x20, 0x20, 0x64, 0x6F, 0x75, 0x62, 0x40,
       0x44, 0x00, 0x00, 0x0B, 0xE0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x47, 0x72, 0x6E,
       0x20, 0x64, 0x6F, 0x75, 0x62, 0x40, 0x56, 0x80, 0x00, 0x09, 0x60, 0x00, 0x00, 0x00,
       0x00, 0x00, 0x00, 0x42, 0x6C, 0x20, 0x20, 0x64, 0x6F, 0x75, 0x62, 0x40, 0x6B, 0x80,
       0x00, 0x04, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x62, 0x77, 0x50, 0x72, 0x65,
       0x73, 0x65, 0x74, 0x4B, 0x69, 0x6E, 0x64, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00,
       0x04, 0x00, 0x00, 0x00, 0x1B, 0x62, 0x6C, 0x61, 0x63, 0x6B, 0x41, 0x6E, 0x64, 0x57,
       0x68, 0x69, 0x74, 0x65, 0x50, 0x72, 0x65, 0x73, 0x65, 0x74, 0x46, 0x69, 0x6C, 0x65,
       0x4E, 0x61, 0x6D, 0x65, 0x54, 0x45, 0x58, 0x54, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
       0x00, 0x00};
  const auto read_settings = [](const std::vector<std::uint8_t>& payload) {
    return patchy::adjustment_settings_from_layer(
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'b', 'l', 'w', 'h'}, payload}})).layers().front());
  };
  const auto plain = read_settings(default_block);
  CHECK(plain.has_value());
  CHECK(plain->kind == patchy::AdjustmentKind::BlackWhite);
  const auto& bw = plain->black_white;
  CHECK(bw.reds == 40 && bw.yellows == 60 && bw.greens == 40 && bw.cyans == 60 && bw.blues == 20 &&
        bw.magentas == 80);
  CHECK(!bw.tint);
  const auto tinted = read_settings(tint_block);
  CHECK(tinted.has_value());
  CHECK(tinted->black_white.tint);
  // Photoshop stores 40.0000027 for 40; the byte color reads back exact.
  CHECK((tinted->black_white.tint_color == patchy::RgbColor{40, 90, 220}));

  for (const auto* payload : {&default_block, &tint_block}) {
    const auto document =
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'b', 'l', 'w', 'h'}, *payload}}));
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                  "blwh") == *payload);
  }

  // Edited: the new weights and tint read back; the block keeps Photoshop's size and keys.
  auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'b', 'l', 'w', 'h'}, default_block}}));
  auto edited = *plain;
  edited.black_white.reds = 17;
  edited.black_white.yellows = -45;
  edited.black_white.magentas = 260;
  edited.black_white.tint = true;
  edited.black_white.tint_color = patchy::RgbColor{200, 30, 120};
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  const auto rewritten = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "blwh");
  CHECK(rewritten.has_value());
  CHECK(rewritten->size() == default_block.size());
  const auto reread = read_settings(*rewritten);
  CHECK(reread.has_value());
  CHECK(reread->black_white == edited.black_white);

  // A fresh layer with Photoshop's weights and no tint writes Photoshop's block except the
  // tint color doubles (Patchy's default tint color is kept for when the tint is turned on).
  patchy::AdjustmentSettings fresh;
  fresh.kind = patchy::AdjustmentKind::BlackWhite;
  fresh.black_white.tint_color = patchy::RgbColor{0, 0, 0};
  patchy::Document created(4, 4, patchy::PixelFormat::rgba8());
  patchy::Layer layer(created.allocate_layer_id(), "Black & White", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(4, 4));
  patchy::configure_adjustment_layer(layer, fresh);
  created.add_layer(std::move(layer));
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(created), 0),
                                "blwh") == default_block);

  // A block that is not a version 16 descriptor stays a placeholder.
  auto broken = default_block;
  broken[3] = 0x11;
  const auto placeholder =
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'b', 'l', 'w', 'h'}, broken}}));
  CHECK(patchy::adjustment_placeholder_kind(placeholder.layers().front()) == "black_white");
}

// Black & White output pinned to Photoshop 2026 (#250). The gray is exact on every probe
// value for the default, extreme and single-color weights; mixed negative weights round a
// few values one level differently, and the tint (PDF SetLum) is within one level.
void black_white_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    std::array<int, 6> weights;
    bool tint;
    Triple tint_color;
    std::array<Triple, 8> expected;
  };
  const std::array<Triple, 8> inputs{{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}, {0, 136, 17},
                                      {255, 0, 0}, {238, 34, 255}, {16, 16, 16}}};
  const std::array<Row, 6> rows{{
      {{40, 60, 40, 60, 20, 80}, false, {225, 211, 179},
       {{{75, 75, 75}, {136, 136, 136}, {136, 136, 136}, {116, 116, 116}, {58, 58, 58}, {102, 102, 102}, {201, 201, 201}, {16, 16, 16}}}},
      {{17, -45, 133, 72, -150, 260}, false, {225, 211, 179},
       {{{0, 0, 0}, {136, 136, 136}, {35, 35, 35}, {21, 21, 21}, {170, 170, 170}, {43, 43, 43}, {255, 255, 255}, {16, 16, 16}}}},
      {{300, -200, 300, -200, 300, -200}, false, {225, 211, 179},
       {{{255, 255, 255}, {136, 136, 136}, {17, 17, 17}, {204, 204, 204}, {255, 255, 255}, {255, 255, 255}, {0, 0, 0}, {16, 16, 16}}}},
      {{40, 60, 40, 60, 20, 80}, true, {225, 211, 179},
       {{{88, 74, 42}, {149, 135, 103}, {149, 135, 103}, {129, 115, 83}, {71, 57, 25}, {115, 101, 69}, {214, 200, 168}, {22, 16, 1}}}},
      {{40, 60, 40, 60, 20, 80}, true, {40, 90, 220},
       {{{26, 76, 206}, {92, 137, 255}, {92, 137, 255}, {67, 117, 247}, {9, 59, 189}, {53, 103, 233}, {182, 201, 255}, {1, 16, 59}}}},
      {{17, -45, 133, 72, -150, 260}, true, {200, 30, 120},
       {{{0, 0, 0}, {245, 75, 165}, {98, 1, 52}, {59, 1, 31}, {255, 123, 193}, {120, 1, 63}, {255, 255, 255}, {45, 1, 24}}}},
  }};
  int exact = 0;
  int total = 0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::BlackWhite;
    auto& bw = settings.black_white;
    bw.reds = row.weights[0];
    bw.yellows = row.weights[1];
    bw.greens = row.weights[2];
    bw.cyans = row.weights[3];
    bw.blues = row.weights[4];
    bw.magentas = row.weights[5];
    bw.tint = row.tint;
    bw.tint_color = patchy::RgbColor{static_cast<std::uint8_t>(row.tint_color[0]),
                                     static_cast<std::uint8_t>(row.tint_color[1]),
                                     static_cast<std::uint8_t>(row.tint_color[2])};
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // channels mix
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(got[c] - row.expected[index][c]) <= 1);
        exact += got[c] == row.expected[index][c] ? 1 : 0;
        ++total;
        // The deep path skips the byte rounding of the gray and the luma, which can move a
        // tinted value by up to two levels.
        CHECK(std::abs(static_cast<double>(deep_out[c]) - row.expected[index][c]) <= 2.5);
      }
      if (!row.tint) {
        CHECK(got[0] == got[1] && got[1] == got[2]);
      }
    }
  }
  std::cout << "[INFO] Black & White calibration: " << exact << " of " << total << " channel values exact" << '\n';
  CHECK(exact >= total - 13);
}

// The probe look the Color Lookup tests use (#250): Patchy's own non-separable test LUT, so
// no third-party look enters the repository. Nodes are its 17-point table as a .cube file
// prints them (six decimals), red fastest.
std::shared_ptr<const patchy::ColorLookupTable> probe_color_lookup_table() {
  constexpr int size = 17;
  std::vector<std::uint16_t> values;
  values.reserve(size * size * size * 3);
  const auto node = [](double value) {
    const double printed = std::round(std::min(1.0, value) * 1.0e6) / 1.0e6;
    return static_cast<std::uint16_t>(std::lround(printed * 65535.0));
  };
  for (int b = 0; b < size; ++b) {
    for (int g = 0; g < size; ++g) {
      for (int r = 0; r < size; ++r) {
        const double red = r / 16.0;
        const double green = g / 16.0;
        const double blue = b / 16.0;
        values.push_back(node(0.7 * green + 0.3 * red * red));
        values.push_back(node(std::pow(blue, 0.7)));
        values.push_back(node(0.6 * red + 0.4 * (1.0 - green) * blue));
      }
    }
  }
  return patchy::make_color_lookup_table(size, std::move(values));
}

// Color Lookup reads Photoshop's 'clrL' block through its ICC profile, as Photoshop renders
// it, and writes an unedited block back byte for byte (#250). Photoshop 2026 renders the
// probe look, carried in a device link of the shape Patchy generates, to these values; the
// tetrahedral render matches within a level. A block without a profile is identity.
void psd_color_lookup_renders_and_round_trips_clrL() {
  const auto table = probe_color_lookup_table();
  CHECK(table != nullptr);
  if (table == nullptr) {
    return;
  }
  patchy::ColorLookupAdjustment look;
  look.table = table;
  look.name = "probe17.cube";
  const auto payload = patchy::psd::photoshop_color_lookup_payload(look, nullptr);
  auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'c', 'l', 'r', 'L'}, payload}}));
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  if (!settings.has_value()) {
    return;
  }
  CHECK(settings->kind == patchy::AdjustmentKind::ColorLookup);
  CHECK(settings->color_lookup.name == "probe17.cube");
  const auto read_table = settings->color_lookup.table;
  CHECK(read_table != nullptr);
  if (read_table == nullptr) {
    return;
  }
  // The generated profile carries the grid, and sampling it at the nodes returns the nodes.
  CHECK(read_table->size == 17);
  int worst_node = 0;
  for (std::size_t index = 0; index < table->values.size() && index < read_table->values.size(); ++index) {
    worst_node = std::max(worst_node, std::abs(static_cast<int>(table->values[index]) -
                                               static_cast<int>(read_table->values[index])));
  }
  CHECK(worst_node <= 2);

  using Triple = std::array<int, 3>;
  const std::array<Triple, 11> inputs{{{0, 0, 0}, {255, 255, 255}, {128, 128, 128}, {17, 68, 204}, {204, 102, 34},
                                       {51, 170, 238}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {238, 34, 255},
                                       {37, 37, 37}}};
  const std::array<Triple, 11> photoshop{{{0, 0, 0}, {255, 255, 153}, {109, 157, 102}, {48, 218, 70}, {120, 62, 131},
                                          {122, 243, 62}, {76, 0, 153}, {178, 0, 0}, {0, 255, 102}, {90, 255, 231},
                                          {28, 66, 35}}};
  CHECK(!patchy::build_adjustment_lut(*settings).has_value());  // channels mix
  const patchy::DeepAdjuster deep(*settings, patchy::DeepDomain::Encoded);
  for (std::size_t index = 0; index < inputs.size(); ++index) {
    const auto& in = inputs[index];
    const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                 static_cast<std::uint8_t>(in[2])};
    const auto adjusted = patchy::apply_adjustment_to_color(color, *settings);
    const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
    const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                      static_cast<float>(in[2])});
    for (std::size_t c = 0; c < 3U; ++c) {
      CHECK(std::abs(got[c] - photoshop[index][c]) <= 1);
      CHECK(std::abs(static_cast<double>(deep_out[c]) - photoshop[index][c]) <= 1.5);
    }
  }

  // Unedited: the block comes back unchanged.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(resaved, 0), "clrL") == payload);

  // Photoshop renders a lookup without a profile as identity; so does Patchy.
  patchy::ColorLookupAdjustment empty;
  empty.name = "none.cube";
  const auto bare = patchy::adjustment_settings_from_layer(
      patchy::psd::DocumentIo::read(
          single_adjustment_layer_psd({{{'c', 'l', 'r', 'L'}, patchy::psd::photoshop_color_lookup_payload(empty, nullptr)}}))
          .layers()
          .front());
  CHECK(bare.has_value());
  CHECK(bare.has_value() && bare->kind == patchy::AdjustmentKind::ColorLookup && bare->color_lookup.table == nullptr);
  if (bare.has_value()) {
    const auto same = patchy::apply_adjustment_to_color(patchy::RgbColor{17, 68, 204}, *bare);
    CHECK((same == patchy::RgbColor{17, 68, 204}));
  }

  // Layer metadata keeps the table through its registered id.
  patchy::AdjustmentSettings metadata_settings;
  metadata_settings.kind = patchy::AdjustmentKind::ColorLookup;
  metadata_settings.color_lookup = look;
  patchy::Layer layer(1, "Color Lookup", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, metadata_settings);
  const auto from_metadata = patchy::adjustment_settings_from_layer(layer);
  CHECK(from_metadata.has_value());
  CHECK(from_metadata.has_value() && from_metadata->color_lookup == look);

  // The generated document opens in Photoshop (docs/photoshop-com.md); keep it for the check.
  std::filesystem::create_directories("test-artifacts");
  std::ofstream artifact("test-artifacts/color-lookup-probe-patchy.psd", std::ios::binary);
  artifact.write(reinterpret_cast<const char*>(resaved.data()), static_cast<std::streamsize>(resaved.size()));
}

// LUT files a user picks (#250): a .cube (red fastest, comments and TITLE allowed, the
// default domain only) and a .3dl (input row, then integer rows with blue fastest, scaled by
// the implied output depth) both land in Patchy's red-fastest table, keep their bytes, and
// embed them in a Patchy-made 'clrL' the way Photoshop does. Anything else is refused.
void color_lookup_files_parse_and_embed() {
  const std::string cube =
      "# Patchy two-point probe\nTITLE \"two\"\nLUT_3D_SIZE 2\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1.0 1.0 1.0\n"
      "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n.5 0.25 1e-1\n";
  const auto bytes = [](const std::string& text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
  };
  const auto cube_bytes = bytes(cube);
  const auto parsed = patchy::parse_color_lookup_file(cube_bytes, ".CUBE");
  CHECK(parsed.table != nullptr);
  if (parsed.table == nullptr) {
    return;
  }
  CHECK(parsed.table->size == 2);
  CHECK(parsed.table->source_format == "cube");
  CHECK(parsed.table->source == cube_bytes);
  // The last row (red, green and blue all 1) holds 0.5, 0.25, 0.1.
  CHECK(parsed.table->values[21] == 32768 && parsed.table->values[22] == 16384 && parsed.table->values[23] == 6554);
  CHECK(parsed.table->values[3] == 65535 && parsed.table->values[4] == 0);  // red 1 maps to red
  // Photoshop 2026 interpolates a two-point grid trilinearly: gray 128 through this look.
  patchy::AdjustmentSettings two;
  two.kind = patchy::AdjustmentKind::ColorLookup;
  two.color_lookup.table = parsed.table;
  CHECK((patchy::apply_adjustment_to_color(patchy::RgbColor{128, 128, 128}, two) == patchy::RgbColor{112, 104, 99}));

  // A .3dl of the same look: 12-bit outputs, blue fastest.
  const std::string three_dl = "0 1023\n0 0 0\n0 0 4095\n0 4095 0\n0 4095 4095\n"
                               "4095 0 0\n4095 0 4095\n4095 4095 0\n2048 1024 410\n";
  const auto from_3dl = patchy::parse_color_lookup_file(bytes(three_dl), "3dl");
  CHECK(from_3dl.table != nullptr);
  if (from_3dl.table != nullptr) {
    CHECK(from_3dl.table->size == 2);
    CHECK(from_3dl.table->source_format == "3dl");
    // Red-fastest index 1 is red 1, green 0, blue 0: the .3dl row for (1, 0, 0) is 4095 0 0.
    CHECK(from_3dl.table->values[3] == 65535 && from_3dl.table->values[4] == 0 && from_3dl.table->values[5] == 0);
    CHECK(std::abs(static_cast<int>(from_3dl.table->values[21]) - 32776) <= 1);
  }

  for (const auto& [text, extension] : std::vector<std::pair<std::string, std::string>>{
           {"LUT_1D_SIZE 2\n0 0 0\n1 1 1\n", "cube"},
           {"LUT_3D_SIZE 2\n0 0 0\n", "cube"},
           {"LUT_3D_SIZE 2\nDOMAIN_MAX 2 2 2\n", "cube"},
           {"LUT_3D_SIZE 2\n0 0 zero\n", "cube"},
           {cube, "look"},
       }) {
    const auto refused = patchy::parse_color_lookup_file(bytes(text), extension);
    CHECK(refused.table == nullptr);
    CHECK(!refused.error.empty());
  }

  // A Patchy-made lookup embeds the file: format, orders, data and name follow the profile.
  patchy::ColorLookupAdjustment look;
  look.table = parsed.table;
  look.name = "two.cube";
  const auto payload = patchy::psd::photoshop_color_lookup_payload(look, nullptr);
  patchy::psd::BigEndianReader reader(payload);
  CHECK(reader.read_u16() == 1U);
  CHECK(reader.read_u32() == 16U);
  const auto descriptor = patchy::psd::read_descriptor(reader);
  const auto* format = patchy::psd::descriptor_value(descriptor, "LUTFormat");
  CHECK(format != nullptr && format->enum_value == "LUTFormatCUBE");
  const auto* data = patchy::psd::descriptor_value(descriptor, "LUT3DFileData");
  CHECK(data != nullptr && data->raw_value == cube_bytes);
  const auto* name = patchy::psd::descriptor_value(descriptor, "LUT3DFileName");
  CHECK(name != nullptr && name->string_value == "two.cube");
  CHECK(patchy::psd::descriptor_value(descriptor, "profile") != nullptr);
  const auto reread = patchy::adjustment_settings_from_layer(
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'c', 'l', 'r', 'L'}, payload}})).layers().front());
  CHECK(reread.has_value() && reread->color_lookup.table != nullptr && reread->color_lookup.name == "two.cube");

  // The block, for the Photoshop open and render check (docs/photoshop-com.md).
  std::filesystem::create_directories("test-artifacts");
  std::ofstream artifact("test-artifacts/color-lookup-cube-patchy.clrL", std::ios::binary);
  artifact.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
}

// Selective Color reads and writes Photoshop's 'selc' block (#250): the method and nine
// corrections. An unedited block re-emits byte for byte, an edit rewrites only the modeled
// fields, a fresh layer writes Photoshop's all-zero Relative block, and a block the parser
// does not read stays a placeholder.
void psd_selective_color_reads_and_writes_selc() {
  // Photoshop 2026's block: Absolute, with reds, yellows, neutrals and blacks corrected.
  const std::vector<std::uint8_t> payload{
      0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11,
      0xFF, 0xDF, 0x00, 0x29, 0xFF, 0xF7, 0xFF, 0xCE, 0x00, 0x14, 0x00, 0x00, 0x00, 0x0D,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05,
      0x00, 0x0A, 0xFF, 0xF1, 0x00, 0x14, 0xFF, 0xE2, 0x00, 0x00, 0x00, 0x19, 0x00, 0x00};
  CHECK(payload.size() == 84U);
  const auto read_settings = [](const std::vector<std::uint8_t>& bytes) {
    return patchy::adjustment_settings_from_layer(
        patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'s', 'e', 'l', 'c'}, bytes}})).layers().front());
  };
  const auto settings = read_settings(payload);
  CHECK(settings.has_value());
  if (!settings.has_value()) {
    return;
  }
  CHECK(settings->kind == patchy::AdjustmentKind::SelectiveColor);
  const auto& selective = settings->selective_color;
  CHECK(selective.absolute);
  CHECK((selective.ranges[0] == patchy::SelectiveColorCorrection{17, -33, 41, -9}));  // reds
  CHECK((selective.ranges[1] == patchy::SelectiveColorCorrection{-50, 20, 0, 13}));   // yellows
  CHECK((selective.ranges[7] == patchy::SelectiveColorCorrection{5, 10, -15, 20}));   // neutrals
  CHECK((selective.ranges[8] == patchy::SelectiveColorCorrection{-30, 0, 25, 0}));    // blacks

  auto document = patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'s', 'e', 'l', 'c'}, payload}}));
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                "selc") == payload);

  auto edited = *settings;
  edited.selective_color.absolute = false;
  edited.selective_color.ranges[6] = patchy::SelectiveColorCorrection{0, 0, -40, 0};  // whites
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  const auto rewritten = psd_layer_block_payload(
      psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0), "selc");
  CHECK(rewritten.has_value() && rewritten->size() == 84U);
  if (rewritten.has_value()) {
    CHECK((*rewritten)[3] == 0U);  // Relative
    const auto reread = read_settings(*rewritten);
    CHECK(reread.has_value() && reread->selective_color == edited.selective_color);
  }

  // A fresh layer with no corrections is Photoshop's own new-layer block.
  patchy::AdjustmentSettings fresh;
  fresh.kind = patchy::AdjustmentKind::SelectiveColor;
  patchy::Document created(4, 4, patchy::PixelFormat::rgba8());
  patchy::Layer layer(created.allocate_layer_id(), "Selective Color", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(4, 4));
  patchy::configure_adjustment_layer(layer, fresh);
  created.add_layer(std::move(layer));
  std::vector<std::uint8_t> zero_block(84, 0U);
  zero_block[1] = 1U;
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(created), 0),
                                "selc") == zero_block);

  // Version 2 is not read: a Selective Color placeholder with its block kept.
  auto version2 = payload;
  version2[1] = 2U;
  const auto placeholder =
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'s', 'e', 'l', 'c'}, version2}}));
  CHECK(patchy::adjustment_placeholder_kind(placeholder.layers().front()) == "selective_color");

  // Layer metadata keeps every range and the method.
  patchy::Layer metadata_layer(1, "Selective Color", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(metadata_layer, edited);
  const auto from_metadata = patchy::adjustment_settings_from_layer(metadata_layer);
  CHECK(from_metadata.has_value() && from_metadata->selective_color == edited.selective_color);
}

// Selective Color output pinned to Photoshop 2026 (#250), in both methods: each range
// weighs the color by its max, middle and min channels, and every ink shifts its channel
// by ((-1 - ink) * black - ink), scaled by 1 - value in Relative, clipped to the channel's
// room and weighted. Within two levels of Photoshop on these inputs.
void selective_color_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  using Correction = std::array<int, 4>;
  struct Row {
    bool absolute;
    std::array<Correction, 9> ranges;
    std::array<Triple, 8> expected;
  };
  const std::array<Triple, 8> inputs{{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}, {255, 0, 0},
                                      {238, 204, 170}, {37, 37, 37}, {221, 221, 221}}};
  const std::array<Row, 8> rows{{
      {false, {{{17, -33, 41, -9}, {-50, 20, 0, 13}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {5, 10, -15, 20}, {-30, 0, 25, 0}}},
       {{{12, 52, 204}, {107, 101, 134}, {37, 163, 238}, {204, 95, 12}, {255, 99, 0}, {237, 198, 165}, {72, 26, 10}, {219, 218, 221}}}},  // mixed_rel
      {true, {{{17, -33, 41, -9}, {-50, 20, 0, 13}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {5, 10, -15, 20}, {-30, 0, 25, 0}}},
       {{{12, 50, 203}, {74, 59, 131}, {37, 148, 237}, {190, 90, 10}, {240, 99, 0}, {212, 166, 154}, {81, 26, 9}, {203, 199, 220}}}},  // mixed_abs
      {true, {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 30}, {0, 0, 0, 0}}},
       {{{12, 50, 183}, {64, 64, 64}, {37, 149, 217}, {178, 76, 23}, {255, 0, 0}, {207, 173, 139}, {26, 26, 26}, {200, 200, 200}}}},  // ntrl_k30_abs
      {true, {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, -40, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
       {{{17, 68, 204}, {136, 136, 143}, {51, 170, 238}, {204, 102, 34}, {255, 0, 0}, {238, 204, 198}, {37, 37, 37}, {221, 221, 246}}}},  // whts_y-40_abs
      {false, {{{0, 0, 0, 50}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
       {{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {194, 72, 20}, {255, 0, 0}, {237, 201, 164}, {37, 37, 37}, {221, 221, 221}}}},  // reds_k50_rel
      {false, {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, -40}}},
       {{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34}, {255, 0, 0}, {238, 204, 170}, {99, 99, 99}, {221, 221, 221}}}},  // blks_k-40_rel
      {true, {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, -70, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
       {{{17, 163, 204}, {136, 136, 136}, {51, 193, 238}, {204, 102, 34}, {255, 0, 0}, {238, 204, 170}, {37, 37, 37}, {221, 221, 221}}}},  // bls_m-70_abs
      {true, {{{0, 0, 0, 0}, {0, 50, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
       {{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 75, 34}, {255, 0, 0}, {238, 187, 170}, {37, 37, 37}, {221, 221, 221}}}},  // ylws_m50_abs
  }};
  int exact = 0;
  int total = 0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::SelectiveColor;
    settings.selective_color.absolute = row.absolute;
    for (std::size_t index = 0; index < row.ranges.size(); ++index) {
      const auto& value = row.ranges[index];
      settings.selective_color.ranges[index] = patchy::SelectiveColorCorrection{value[0], value[1], value[2], value[3]};
    }
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // ranges mix channels
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(got[c] - row.expected[index][c]) <= 2);
        exact += got[c] == row.expected[index][c] ? 1 : 0;
        ++total;
        CHECK(std::abs(static_cast<double>(deep_out[c]) - row.expected[index][c]) <= 2.5);
      }
    }
  }
  std::cout << "[INFO] Selective Color calibration: " << exact << " of " << total << " channel values exact" << '\n';
  // 171 of these 192 values are exact; the rest differ by one level (two in the Absolute mix).
  CHECK(exact >= 171);
}

// Vibrance reads and writes Photoshop's legacy 'vibA' block (#250): a descriptor holding
// only the non-zero sliders. An unedited block re-emits byte for byte, an edit writes
// exactly the block Photoshop writes for the same values, a fresh layer writes the empty
// legacy descriptor, and a block with Photoshop's newer Color and Vibrance settings stays
// a "color_vibrance" placeholder with its bytes kept.
void psd_vibrance_reads_and_writes_viba() {
  // Photoshop 2026's legacy blocks for Vibrance -40 / Saturation 30 and 50 / 50.
  const std::vector<std::uint8_t> payload{
      0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E,
      0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x76, 0x69, 0x62, 0x72,
      0x61, 0x6E, 0x63, 0x65, 0x6C, 0x6F, 0x6E, 0x67, 0xFF, 0xFF, 0xFF, 0xD8, 0x00, 0x00, 0x00,
      0x00, 0x53, 0x74, 0x72, 0x74, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x1E, 0x00, 0x00};
  const std::vector<std::uint8_t> photoshop_50_50{
      0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E,
      0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x76, 0x69, 0x62, 0x72,
      0x61, 0x6E, 0x63, 0x65, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00,
      0x00, 0x53, 0x74, 0x72, 0x74, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00};
  const auto read_document = [](const std::vector<std::uint8_t>& bytes, std::vector<std::string>* notices = nullptr) {
    patchy::psd::ReadOptions options;
    options.notices = notices;
    return patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'v', 'i', 'b', 'A'}, bytes}}), options);
  };
  auto document = read_document(payload);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  if (!settings.has_value()) {
    return;
  }
  CHECK(settings->kind == patchy::AdjustmentKind::Vibrance);
  CHECK((settings->vibrance == patchy::VibranceAdjustment{-40, 30}));
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                "vibA") == payload);

  auto edited = *settings;
  edited.vibrance = patchy::VibranceAdjustment{50, 50};
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                "vibA") == photoshop_50_50);

  // A fresh layer at zero is the legacy descriptor with no keys, which Photoshop opens as
  // legacy Vibrance (its own new-layer default, useLegacy false, would select Color and
  // Vibrance).
  patchy::AdjustmentSettings fresh;
  fresh.kind = patchy::AdjustmentKind::Vibrance;
  patchy::Document created(4, 4, patchy::PixelFormat::rgba8());
  patchy::Layer layer(created.allocate_layer_id(), "Vibrance", patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(4, 4));
  patchy::configure_adjustment_layer(layer, fresh);
  created.add_layer(std::move(layer));
  const std::vector<std::uint8_t> empty_block{0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                                              0x00, 0x00, 0x6E, 0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(created), 0),
                                "vibA") == empty_block);
  const auto reread_fresh = patchy::adjustment_settings_from_layer(read_document(empty_block).layers().front());
  CHECK(reread_fresh.has_value() && reread_fresh->kind == patchy::AdjustmentKind::Vibrance &&
        !reread_fresh->vibrance.has_effect());

  // useLegacy true is the legacy default spelled out, so it still reads.
  const std::vector<std::uint8_t> explicit_legacy{
      0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E,
      0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x09, 0x75, 0x73, 0x65, 0x4C,
      0x65, 0x67, 0x61, 0x63, 0x79, 0x62, 0x6F, 0x6F, 0x6C, 0x01};
  const auto legacy = patchy::adjustment_settings_from_layer(read_document(explicit_legacy).layers().front());
  CHECK(legacy.has_value() && legacy->kind == patchy::AdjustmentKind::Vibrance);

  // Photoshop's newer Color and Vibrance algorithm at work, useLegacy false with Vibrance 50, is
  // a real layer too (psd_vibrance_reads_and_writes_newer_algorithm). A key Patchy does not
  // know ('clarity', a long, here) keeps the block as the Color and Vibrance placeholder.
  const std::vector<std::uint8_t> newer_vibrance{
      0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E,
      0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x09, 0x75, 0x73, 0x65, 0x4C,
      0x65, 0x67, 0x61, 0x63, 0x79, 0x62, 0x6F, 0x6F, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x08, 0x76,
      0x69, 0x62, 0x72, 0x61, 0x6E, 0x63, 0x65, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x32};
  const auto newer = patchy::adjustment_settings_from_layer(read_document(newer_vibrance).layers().front());
  CHECK(newer.has_value() && newer->kind == patchy::AdjustmentKind::Vibrance &&
        (newer->vibrance == patchy::VibranceAdjustment{50, 0, 0, 0, true}));
  const std::vector<std::vector<std::uint8_t>> unknown_keys{
      {0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E,
       0x75, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x07, 0x63, 0x6C, 0x61, 0x72,
       0x69, 0x74, 0x79, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x08,
       0x76, 0x69, 0x62, 0x72, 0x61, 0x6E, 0x63, 0x65, 0x6C, 0x6F, 0x6E, 0x67, 0x00, 0x00, 0x00,
       0x32, 0x00, 0x00, 0x00}};
  for (const auto& block : unknown_keys) {
    std::vector<std::string> notices;
    const auto placeholder = read_document(block, &notices);
    CHECK(placeholder.layers().front().kind() == patchy::LayerKind::Pixel);
    CHECK(patchy::adjustment_placeholder_kind(placeholder.layers().front()) == "color_vibrance");
    CHECK(notices.size() == 1U && notices.front().find("Patchy cannot apply") != std::string::npos);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(placeholder), 0),
                                  "vibA") == block);
  }

  // Layer metadata keeps both sliders.
  patchy::Layer metadata_layer(1, "Vibrance", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(metadata_layer, edited);
  const auto from_metadata = patchy::adjustment_settings_from_layer(metadata_layer);
  CHECK(from_metadata.has_value() && from_metadata->vibrance == edited.vibrance);

  // A hue (across) by saturation (down) sweep, bright above and dark below, under Vibrance
  // 60 / Saturation -20: the Photoshop open check reads this PSD (docs/photoshop-com.md) and
  // compares its composite with Patchy's, saved beside it.
  constexpr std::int32_t kWidth = 96;
  constexpr std::int32_t kHeight = 64;
  patchy::Document sweep(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const double hue = 6.0 * x / kWidth;
      const double saturation = (y % 32) / 31.0;
      const double value = y < 32 ? 1.0 : 0.45;
      const double f = hue - std::floor(hue);
      const std::array<double, 6> rise{1.0, 1.0 - f, 0.0, 0.0, f, 1.0};
      const auto sector = static_cast<std::size_t>(hue);
      const std::array<double, 3> unit{rise[sector], rise[(sector + 4U) % 6U], rise[(sector + 2U) % 6U]};
      auto* pixel = pixels.pixel(x, y);
      for (std::size_t c = 0; c < 3U; ++c) {
        pixel[c] = static_cast<std::uint8_t>(std::lround(255.0 * value * (1.0 - saturation * (1.0 - unit[c]))));
      }
      pixel[3] = 255;
    }
  }
  sweep.add_pixel_layer("Sweep", std::move(pixels));
  patchy::Layer vibrance_layer(sweep.allocate_layer_id(), "Vibrance 1", patchy::LayerKind::Adjustment);
  vibrance_layer.set_bounds(patchy::Rect::from_size(kWidth, kHeight));
  patchy::AdjustmentSettings sweep_settings;
  sweep_settings.kind = patchy::AdjustmentKind::Vibrance;
  sweep_settings.vibrance = patchy::VibranceAdjustment{60, -20};
  patchy::configure_adjustment_layer(vibrance_layer, sweep_settings);
  sweep.add_layer(std::move(vibrance_layer));
  const auto sweep_bytes = patchy::psd::DocumentIo::write_layered_rgb8(sweep);
  std::filesystem::create_directories("test-artifacts");
  std::ofstream sweep_file("test-artifacts/vibrance-sweep-patchy.psd", std::ios::binary);
  sweep_file.write(reinterpret_cast<const char*>(sweep_bytes.data()), static_cast<std::streamsize>(sweep_bytes.size()));
  patchy::Document render(kWidth, kHeight, patchy::PixelFormat::rgb8());
  render.add_pixel_layer("Patchy", patchy::Compositor{}.flatten_rgb8(sweep));
  patchy::test::write_bmp_artifact("vibrance_sweep_patchy", render);
}

// Vibrance output against Photoshop 2026's legacy Vibrance (#250). Saturation is
// Photoshop's own math (a linear-light scale around 0.288 R + 0.712 G) and matches to one
// level. Vibrance is Patchy's fitted curve: within 10 levels of Photoshop on these inputs
// (docs/adjustment-kinds.md, "Vibrance", records the tolerance), Vibrance runs before
// Saturation, and gray never changes.
void vibrance_matches_photoshop_2026_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    int vibrance;
    int saturation;
    std::array<Triple, 12> expected;
  };
  const std::array<Triple, 12> inputs{{{17, 68, 204}, {136, 136, 136}, {51, 170, 238}, {204, 102, 34},
                                       {255, 0, 0}, {238, 204, 170}, {85, 85, 119}, {136, 119, 119},
                                       {119, 136, 119}, {221, 51, 102}, {102, 170, 34}, {34, 17, 17}}};
  const std::array<Row, 10> rows{{
      {100, 0, {{{3, 66, 204}, {136, 136, 136}, {19, 167, 238}, {204, 98, 11}, {255, 0, 0}, {240, 198, 155}, {55, 55, 124}, {140, 115, 115}, {100, 140, 100}, {222, 21, 94}, {99, 171, 10}, {35, 15, 15}}}},
      {50, 0, {{{11, 67, 204}, {136, 136, 136}, {39, 169, 238}, {204, 100, 25}, {255, 0, 0}, {239, 203, 166}, {76, 76, 121}, {137, 118, 118}, {114, 138, 114}, {221, 40, 98}, {101, 170, 25}, {34, 16, 16}}}},
      {25, 0, {{{14, 67, 204}, {136, 136, 136}, {45, 169, 238}, {204, 101, 30}, {255, 0, 0}, {238, 203, 169}, {81, 81, 120}, {136, 119, 119}, {117, 137, 117}, {221, 46, 100}, {101, 170, 30}, {34, 17, 17}}}},
      {-50, 0, {{{82, 101, 204}, {136, 136, 136}, {110, 182, 237}, {203, 123, 88}, {255, 99, 99}, {235, 215, 197}, {91, 91, 109}, {128, 120, 120}, {120, 128, 120}, {220, 104, 130}, {114, 168, 76}, {32, 25, 25}}}},
      {-100, 0, {{{111, 123, 203}, {136, 136, 136}, {142, 192, 237}, {202, 139, 117}, {255, 137, 137}, {231, 222, 214}, {90, 90, 97}, {119, 117, 117}, {117, 119, 117}, {219, 133, 150}, {124, 167, 99}, {30, 28, 28}}}},
      {0, 100, {{{0, 76, 255}, {136, 136, 136}, {0, 189, 255}, {248, 0, 0}, {255, 0, 0}, {255, 193, 100}, {85, 85, 144}, {147, 114, 114}, {105, 140, 105}, {255, 0, 52}, {0, 184, 0}, {42, 9, 9}}}},
      {0, -50, {{{43, 63, 154}, {136, 136, 136}, {113, 159, 200}, {176, 124, 105}, {210, 106, 106}, {227, 209, 194}, {85, 85, 104}, {130, 122, 122}, {125, 134, 125}, {184, 102, 118}, {131, 162, 115}, {29, 20, 20}}}},
      {50, 50, {{{0, 71, 242}, {136, 136, 136}, {0, 179, 255}, {228, 69, 0}, {255, 0, 0}, {250, 197, 133}, {76, 76, 138}, {143, 115, 115}, {104, 141, 104}, {252, 0, 76}, {49, 178, 0}, {39, 12, 12}}}},
      {-40, 30, {{{68, 97, 225}, {136, 136, 136}, {71, 185, 255}, {216, 108, 34}, {255, 41, 41}, {240, 211, 183}, {91, 91, 116}, {131, 119, 119}, {118, 130, 118}, {237, 73, 117}, {94, 172, 0}, {34, 23, 23}}}},
      {70, -60, {{{44, 60, 141}, {136, 136, 136}, {116, 155, 190}, {170, 126, 112}, {199, 115, 115}, {224, 208, 195}, {70, 70, 95}, {130, 122, 122}, {124, 134, 124}, {174, 104, 118}, {136, 161, 123}, {28, 20, 20}}}},
  }};
  int exact = 0;
  int total = 0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance = patchy::VibranceAdjustment{row.vibrance, row.saturation};
    CHECK(patchy::adjustment_has_effect(settings));
    CHECK(!patchy::build_adjustment_lut(settings).has_value());  // the gain depends on all three channels
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    const int tolerance = row.vibrance == 0 ? 1 : 10;
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const patchy::RgbColor color{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                                   static_cast<std::uint8_t>(in[2])};
      const auto adjusted = patchy::apply_adjustment_to_color(color, settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out = deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]),
                                        static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(got[c] - row.expected[index][c]) <= tolerance);
        exact += got[c] == row.expected[index][c] ? 1 : 0;
        ++total;
        CHECK(std::abs(static_cast<double>(deep_out[c]) - row.expected[index][c]) <= tolerance + 0.5);
      }
    }
  }
  std::cout << "[INFO] Vibrance calibration: " << exact << " of " << total << " channel values exact" << '\n';
  // 221 of these 360 values are exact; Saturation alone is exact on all 72 of its own.
  CHECK(exact >= 215);

  patchy::AdjustmentSettings none;
  none.kind = patchy::AdjustmentKind::Vibrance;
  CHECK(!patchy::adjustment_has_effect(none));
  const patchy::RgbColor sample{204, 102, 34};
  const auto unchanged = patchy::apply_adjustment_to_color(sample, none);
  CHECK(unchanged.red == 204 && unchanged.green == 102 && unchanged.blue == 34);
}

// Legacy Vibrance and Saturation with Temperature and Tint at zero render what they rendered
// before those two sliders existed (GitHub issue 802): a digest of the 8-bit output over an
// 18-level color cube at eight settings, taken on the commit before that change.
void vibrance_legacy_output_is_unchanged_without_temperature_and_tint() {
  constexpr std::array<std::array<int, 2>, 8> pairs{
      {{100, 0}, {50, 0}, {-50, 0}, {-100, 0}, {0, 100}, {0, -50}, {50, 50}, {70, -60}}};
  std::uint64_t digest = 14695981039346656037ULL;
  for (const auto& pair : pairs) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance.vibrance = pair[0];
    settings.vibrance.saturation = pair[1];
    for (int red = 0; red <= 255; red += 15) {
      for (int green = 0; green <= 255; green += 15) {
        for (int blue = 0; blue <= 255; blue += 15) {
          const auto adjusted = patchy::apply_adjustment_to_color(
              patchy::RgbColor{static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green),
                               static_cast<std::uint8_t>(blue)},
              settings);
          for (const std::uint8_t value : {adjusted.red, adjusted.green, adjusted.blue}) {
            digest = (digest ^ value) * 1099511628211ULL;
          }
        }
      }
    }
  }
  std::cout << "[INFO] legacy Vibrance digest: " << digest << '\n';
  CHECK(digest == 12188042535006095206ULL);
}

// Temperature and Tint against the reference model the constants were fitted with
// (docs/adjustment-kinds-photoshop-27.md, "Temperature and Tint"): unrounded values for
// seven colors at twelve settings, the four corners of the slider plane included. Both
// sliders at zero change nothing, and black stays black.
void temperature_tint_transfer_matches_reference_model() {
  using Triple = std::array<double, 3>;
  struct Row {
    int temperature;
    int tint;
    std::array<Triple, 7> expected;
  };
  const std::array<Triple, 7> inputs{
      {{128, 128, 128}, {200, 60, 50}, {12, 200, 255}, {255, 255, 255}, {0, 0, 0}, {1, 2, 3}, {250, 128, 4}}};
  const std::array<Row, 12> rows{{
      {50, 0, {{{201.7685, 169.5802, 119.8413}, {255.0, 84.1631, 33.058}, {82.5353, 239.7354, 250.3176}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {2.8364, 3.46, 2.7781}, {255.0, 141.0852, 0.0}}}},
      {-50, 0, {{{100.2913, 145.3109, 211.1704}, {192.684, 74.0265, 122.7983}, {171.0811, 213.0714, 255.0}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {0.0, 2.5165, 9.1437}, {235.7168, 152.4473, 105.9765}}}},
      {0, 50, {{{144.3745, 125.0605, 156.9064}, {211.6768, 50.9025, 70.7082}, {145.3983, 203.0315, 255.0}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {1.3467, 1.9338, 4.2467}, {255.0, 122.2402, 47.7868}}}},
      {0, -50, {{{127.8394, 154.6733, 124.2522}, {214.5196, 81.7449, 43.9328}, {0.0, 217.8152, 253.5149}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {0.8146, 2.7676, 2.8984}, {255.0, 149.2426, 0.0}}}},
      {100, 0, {{{234.317, 188.375, 115.9143}, {255.0, 93.8534, 19.6612}, {124.4419, 255.0, 245.0062}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {4.687, 4.8046, 2.5972}, {255.0, 142.6266, 0.0}}}},
      {-100, 0, {{{153.5495, 175.0877, 255.0}, {156.5154, 107.9045, 237.3171}, {160.7462, 221.7916, 255.0}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {0.0, 2.6392, 40.6726}, {202.8491, 190.7475, 226.0822}}}},
      {-60, 60, {{{122.9983, 143.106, 0.0}, {187.8148, 87.0246, 0.0}, {0.0, 251.2173, 0.0}, {255.0, 255.0, 46.3842}, {0.0, 0.0, 0.0}, {0.9991, 2.4456, 0.0}, {236.3578, 148.8565, 0.0}}}},
      {30, -20, {{{174.5419, 161.878, 121.9515}, {245.8173, 81.9802, 38.3668}, {0.0, 229.4999, 251.804}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {1.8926, 3.0597, 2.8433}, {255.0, 143.6576, 0.0}}}},
      {-100, 100, {{{92.9735, 162.0173, 0.0}, {180.8671, 99.9471, 0.0}, {0.0, 255.0, 0.0}, {248.3418, 255.0, 50.5084}, {0.0, 0.0, 0.0}, {0.1787, 3.0654, 0.0}, {223.8487, 169.2696, 0.0}}}},
      {100, 100, {{{255.0, 152.9217, 118.6228}, {255.0, 52.1934, 23.8025}, {217.1571, 244.3605, 248.3466}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {8.8424, 3.2967, 2.6649}, {255.0, 99.2506, 0.0}}}},
      {100, -100, {{{144.1484, 224.3983, 114.7371}, {255.0, 138.8132, 0.0}, {0.0, 255.0, 204.027}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {0.0, 7.6296, 2.4274}, {255.0, 200.3894, 0.0}}}},
      {-100, -100, {{{0.0, 213.0241, 144.9167}, {177.7205, 140.9504, 62.2239}, {0.0, 247.625, 255.0}, {255.0, 255.0, 255.0}, {0.0, 0.0, 0.0}, {0.0, 5.841, 4.1221}, {182.6454, 219.127, 11.2002}}}},
  }};
  for (const auto& row : rows) {
    const patchy::VibranceAdjustment settings{0, 0, row.temperature, row.tint};
    CHECK(settings.has_effect());
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto out = patchy::vibrance_transfer(settings, inputs[index][0], inputs[index][1], inputs[index][2]);
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(out[c] - row.expected[index][c]) <= 0.02);
      }
    }
  }
  // Out-of-range slider values clamp to the ends, as Photoshop's render does.
  const auto clamped = patchy::vibrance_transfer(patchy::VibranceAdjustment{0, 0, 250, -400}, 128, 128, 128);
  const auto ends = patchy::vibrance_transfer(patchy::VibranceAdjustment{0, 0, 100, -100}, 128, 128, 128);
  CHECK(clamped == ends);
  // Both at zero: the identity, with no rounding of its own.
  const auto unchanged = patchy::temperature_tint_transfer(0, 0, {0.25, 0.5, 0.75});
  CHECK(unchanged[0] == 0.25 && unchanged[1] == 0.5 && unchanged[2] == 0.75);
  patchy::AdjustmentSettings none;
  none.kind = patchy::AdjustmentKind::Vibrance;
  CHECK(!patchy::adjustment_has_effect(none));
  none.vibrance.tint = 1;
  CHECK(patchy::adjustment_has_effect(none));
  CHECK(!patchy::build_adjustment_lut(none).has_value());  // channels mix: no per-channel table
}

// Temperature and Tint against Photoshop 2027 (GitHub issue 802): the first 16 colors of a
// seeded random picture at 14 settings that were never used for the fit, four of them with
// Vibrance or Saturation in the same layer (Temperature and Tint run first). The model is
// Patchy's own fit, so this pins the documented tolerance rather than exact values
// (docs/adjustment-kinds-photoshop-27.md): most values within 2 levels, bright saturated
// colors near clipping far off in one channel (the 51 here is 81, 229, 196 at Tint -65).
// At 16 bits the same function runs unrounded; at 32 bits Temperature and Tint take the
// linear values as they are, so a 32-bit copy of a picture gets the same look.
void temperature_tint_matches_photoshop_2027_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    int temperature;
    int tint;
    int vibrance;
    int saturation;
    std::array<Triple, 16> expected;
  };
  const std::array<Triple, 16> inputs{{{70, 27, 180}, {152, 125, 58}, {194, 151, 63}, {146, 22, 148},
                                       {81, 229, 196}, {108, 79, 63}, {147, 240, 234}, {235, 59, 142},
                                       {134, 76, 213}, {158, 26, 230}, {125, 231, 195}, {159, 5, 197},
                                       {32, 70, 147}, {12, 52, 173}, {192, 178, 241}, {59, 181, 133}}};
  const std::array<Row, 14> rows{{
      {35, 0, 0, 0, {{{111, 52, 178}, {208, 154, 41}, {246, 175, 51}, {198, 41, 146}, {172, 243, 197}, {157, 104, 54}, {209, 249, 228}, {255, 101, 138}, {185, 104, 210}, {210, 51, 228}, {188, 245, 198}, {213, 41, 194}, {83, 94, 145}, {70, 75, 171}, {232, 204, 234}, {137, 210, 131}}}},
      {-35, 0, 0, 0, {{{50, 40, 228}, {136, 138, 108}, {176, 166, 120}, {134, 30, 205}, {70, 226, 239}, {96, 88, 106}, {167, 233, 254}, {225, 72, 202}, {119, 98, 248}, {133, 73, 255}, {107, 231, 237}, {136, 53, 239}, {0, 76, 202}, {0, 59, 223}, {188, 191, 255}, {0, 192, 192}}}},
      {0, 35, 0, 0, {{{74, 21, 197}, {163, 123, 72}, {204, 148, 80}, {152, 5, 166}, {111, 227, 214}, {116, 77, 75}, {175, 234, 245}, {241, 56, 159}, {138, 78, 228}, {158, 39, 243}, {144, 230, 212}, {161, 3, 213}, {44, 67, 165}, {28, 49, 190}, {197, 179, 250}, {89, 179, 152}}}},
      {0, -35, 0, 0, {{{74, 42, 179}, {156, 141, 53}, {198, 168, 57}, {155, 38, 147}, {74, 241, 192}, {112, 91, 61}, {147, 250, 229}, {243, 79, 140}, {141, 91, 212}, {168, 44, 230}, {122, 242, 193}, {168, 33, 196}, {22, 83, 146}, {0, 64, 172}, {198, 192, 239}, {34, 197, 130}}}},
      {65, 0, 0, 0, {{{139, 68, 177}, {239, 170, 27}, {255, 185, 51}, {229, 60, 141}, {195, 248, 199}, {191, 122, 45}, {225, 251, 230}, {255, 122, 140}, {219, 124, 208}, {245, 68, 224}, {207, 250, 199}, {245, 64, 188}, {113, 112, 143}, {99, 92, 170}, {247, 218, 229}, {169, 225, 130}}}},
      {0, -65, 0, 0, {{{75, 59, 178}, {157, 163, 43}, {197, 189, 49}, {164, 56, 146}, {56, 250, 186}, {114, 108, 57}, {148, 255, 222}, {250, 103, 139}, {147, 111, 210}, {177, 64, 227}, {116, 250, 189}, {178, 55, 195}, {0, 100, 144}, {0, 80, 171}, {201, 207, 235}, {0, 215, 128}}}},
      {30, -20, 0, 0, {{{105, 54, 178}, {200, 157, 41}, {238, 179, 49}, {192, 45, 146}, {160, 245, 196}, {149, 106, 55}, {201, 251, 227}, {255, 102, 138}, {178, 107, 210}, {204, 55, 228}, {179, 246, 197}, {207, 45, 195}, {72, 96, 145}, {61, 77, 171}, {227, 205, 235}, {122, 211, 131}}}},
      {15, 45, 0, 0, {{{86, 20, 182}, {177, 122, 57}, {218, 145, 64}, {161, 10, 150}, {142, 226, 199}, {127, 76, 63}, {185, 237, 235}, {250, 56, 142}, {152, 73, 215}, {173, 16, 232}, {168, 228, 199}, {175, 0, 199}, {63, 67, 149}, {49, 48, 175}, {209, 176, 242}, {117, 178, 136}}}},
      {70, 70, 0, 0, {{{157, 51, 178}, {255, 147, 40}, {255, 161, 65}, {242, 37, 140}, {223, 241, 197}, {213, 105, 46}, {240, 246, 229}, {255, 113, 139}, {238, 106, 207}, {255, 45, 223}, {236, 242, 196}, {255, 44, 186}, {142, 96, 143}, {125, 77, 171}, {255, 209, 227}, {217, 211, 126}}}},
      {-80, -30, 0, 0, {{{46, 72, 251}, {86, 171, 156}, {139, 196, 169}, {116, 72, 237}, {64, 228, 253}, {53, 115, 153}, {171, 235, 255}, {197, 120, 235}, {124, 129, 255}, {126, 106, 255}, {93, 234, 252}, {123, 92, 255}, {0, 100, 235}, {0, 84, 248}, {202, 211, 255}, {0, 208, 228}}}},
      {35, 0, 45, 0, {{{109, 42, 179}, {208, 153, 33}, {246, 174, 41}, {198, 32, 145}, {162, 244, 191}, {158, 102, 46}, {205, 249, 226}, {255, 89, 131}, {184, 90, 211}, {210, 40, 228}, {180, 245, 192}, {213, 32, 194}, {72, 87, 147}, {58, 65, 172}, {232, 201, 235}, {126, 211, 118}}}},
      {-45, 0, 0, 35, {{{46, 47, 255}, {125, 144, 122}, {170, 170, 129}, {141, 5, 248}, {0, 230, 255}, {91, 91, 133}, {159, 237, 255}, {235, 43, 238}, {120, 104, 255}, {135, 77, 255}, {67, 234, 255}, {140, 52, 255}, {0, 83, 245}, {0, 66, 255}, {189, 194, 255}, {0, 199, 222}}}},
      {25, -35, 55, -25, {{{88, 48, 160}, {186, 162, 93}, {223, 186, 109}, {172, 65, 138}, {158, 240, 196}, {138, 109, 73}, {197, 248, 226}, {236, 112, 138}, {158, 99, 194}, {183, 71, 208}, {177, 242, 199}, {185, 69, 180}, {59, 92, 134}, {46, 71, 154}, {217, 205, 229}, {123, 208, 142}}}},
      {0, 60, -40, 0, {{{103, 78, 214}, {167, 130, 110}, {209, 159, 131}, {159, 63, 187}, {170, 219, 225}, {116, 85, 94}, {216, 236, 249}, {247, 105, 189}, {159, 124, 239}, {170, 108, 252}, {185, 221, 223}, {169, 83, 228}, {87, 92, 182}, {85, 88, 207}, {218, 208, 255}, {126, 170, 167}}}},
  }};
  const auto decode = [](double byte) {
    const double v = byte / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  const auto encode = [](double linear) {
    const double v = std::clamp(linear, 0.0, 1.0);
    return 255.0 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055);
  };
  int within_two = 0;
  int within_six = 0;
  int total = 0;
  double sum = 0.0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance = patchy::VibranceAdjustment{row.vibrance, row.saturation, row.temperature, row.tint};
    CHECK(patchy::adjustment_has_effect(settings));
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    const patchy::DeepAdjuster linear(settings, patchy::DeepDomain::Linear);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const auto adjusted = patchy::apply_adjustment_to_color(
          patchy::RgbColor{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                           static_cast<std::uint8_t>(in[2])},
          settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out =
          deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]), static_cast<float>(in[2])});
      const auto linear_out = linear.apply({static_cast<float>(decode(in[0]) * 255.0),
                                            static_cast<float>(decode(in[1]) * 255.0),
                                            static_cast<float>(decode(in[2]) * 255.0)});
      for (std::size_t c = 0; c < 3U; ++c) {
        const int error = std::abs(got[c] - row.expected[index][c]);
        CHECK(error <= 55);
        within_two += error <= 2 ? 1 : 0;
        within_six += error <= 6 ? 1 : 0;
        sum += error;
        ++total;
        // The 8-bit result is the 16-bit one rounded half up.
        CHECK(std::abs(static_cast<double>(deep_out[c]) - got[c]) <= 0.5 + 1.0e-3);
        if (row.vibrance == 0 && row.saturation == 0) {
          CHECK(std::abs(encode(static_cast<double>(linear_out[c]) / 255.0) - static_cast<double>(deep_out[c])) <=
                0.05);
        }
      }
    }
  }
  std::cout << "[INFO] Temperature and Tint calibration: " << within_two << " of " << total
            << " channel values within 2 levels, " << within_six << " within 6, mean " << sum / total << '\n';
  // The reference model gives 548 and 640 of these 672 values, mean 1.80.
  CHECK(within_two >= 540);
  CHECK(within_six >= 632);
  CHECK(sum / total <= 1.9);
}

// Photoshop 27's newer Vibrance and Saturation (Use Legacy off) against the reference model the
// constants were fitted with (docs/adjustment-kinds-photoshop-27.md, "Newer Vibrance and
// Saturation"): unrounded values for seven colors at twelve settings (Vibrance, Saturation,
// Temperature, Tint). Gray stays gray under Vibrance and Saturation; Saturation -100 gives one
// gray; black and white stay.
void color_vibrance_transfer_matches_reference_model() {
  using Triple = std::array<double, 3>;
  struct Row {
    int vibrance;
    int saturation;
    int temperature;
    int tint;
    std::array<Triple, 7> expected;
  };
  const std::array<Triple, 7> inputs{
      {{128, 128, 128}, {200, 60, 50}, {12, 200, 255}, {255, 255, 255}, {0, 0, 0}, {1, 2, 3}, {250, 128, 4}}};
  const std::array<Row, 12> rows{{
      {50, 0, 0, 0, {{{128.0000, 128.0000, 128.0000}, {204.1542, 48.2577, 33.3717}, {0.0000, 189.8902, 255.0000}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {0.0000, 1.9627, 3.9535}, {252.7746, 124.4158, 0.0000}}}},
      {-50, 0, 0, 0, {{{128.0000, 128.0000, 128.0000}, {174.5450, 85.2101, 81.3177}, {166.1189, 218.6748, 248.6796}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.3587, 1.7718, 2.1849}, {231.3889, 141.7613, 95.2354}}}},
      {100, 0, 0, 0, {{{128.0000, 128.0000, 128.0000}, {208.9652, 27.7352, 0.0000}, {0.0000, 179.4075, 255.0000}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {0.0000, 1.0865, 3.8814}, {255.0000, 121.7984, 0.0000}}}},
      {-100, 0, 0, 0, {{{128.0000, 128.0000, 128.0000}, {146.1348, 94.5420, 92.7802}, {201.9896, 227.6782, 244.3841}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.6107, 1.6116, 1.6125}, {213.5172, 150.4430, 124.1160}}}},
      {0, 50, 0, 0, {{{128.0000, 128.0000, 128.0000}, {225.4419, 15.3289, 0.0000}, {0.0000, 190.2111, 255.0000}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {0.5484, 2.1023, 3.6561}, {255.0000, 108.8893, 0.0000}}}},
      {0, -100, 0, 0, {{{128.0000, 128.0000, 128.0000}, {109.9861, 109.9861, 109.9861}, {197.7001, 197.7001, 197.7001}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.8203, 1.8203, 1.8203}, {170.7364, 170.7364, 170.7364}}}},
      {0, 100, 0, 0, {{{128.0000, 128.0000, 128.0000}, {244.0777, 0.0000, 0.0000}, {0.0000, 176.1721, 255.0000}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {0.0722, 2.2094, 4.3467}, {255.0000, 78.4693, 0.0000}}}},
      {30, -40, 0, 0, {{{128.0000, 128.0000, 128.0000}, {176.6566, 79.0178, 74.4110}, {102.8821, 199.9937, 243.8077}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.1085, 1.9879, 2.8672}, {228.8191, 144.2815, 102.5859}}}},
      {-60, 25, 0, 0, {{{128.0000, 128.0000, 128.0000}, {187.5153, 82.0172, 76.9104}, {169.2574, 223.7534, 254.7559}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.3033, 1.7159, 2.1284}, {246.8471, 134.7206, 62.5567}}}},
      {45, -30, 20, -15, {{{165.2847, 156.3657, 129.1588}, {218.1482, 88.5062, 68.8086}, {67.6258, 219.1509, 248.2732}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.4475, 2.8386, 3.0739}, {255.0000, 153.2732, 92.5646}}}},
      {-70, -50, -20, 40, {{{129.8414, 130.6245, 141.9620}, {125.2333, 98.6193, 103.2124}, {212.6692, 220.0347, 234.3794}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {1.7864, 1.9063, 2.3430}, {179.2836, 153.9467, 148.1305}}}},
      {100, 100, 10, 10, {{{167.8331, 128.0664, 90.5939}, {255.0000, 0.0000, 0.0000}, {0.0000, 179.7392, 255.0000}, {255.0000, 255.0000, 255.0000}, {0.0000, 0.0000, 0.0000}, {0.0000, 1.6149, 5.3797}, {255.0000, 60.3514, 0.0000}}}},
  }};
  for (const auto& row : rows) {
    const patchy::VibranceAdjustment settings{row.vibrance, row.saturation, row.temperature, row.tint, true};
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto out = patchy::vibrance_transfer(settings, inputs[index][0], inputs[index][1], inputs[index][2]);
      for (std::size_t c = 0; c < 3U; ++c) {
        CHECK(std::abs(out[c] - row.expected[index][c]) <= 0.05);
      }
    }
  }
}

// The newer Vibrance and Saturation against Photoshop 2027 (GitHub issue 802): the same 16
// random colors as the Temperature and Tint calibration, at 16 settings never used for the
// fit (Vibrance and Saturation alone, together, and with Temperature or Tint). Patchy's own
// fit, so this pins the documented tolerance (docs/adjustment-kinds-photoshop-27.md). At 16
// bits the same function runs unrounded.
void color_vibrance_matches_photoshop_2027_calibration() {
  using Triple = std::array<int, 3>;
  struct Row {
    int vibrance;
    int saturation;
    int temperature;
    int tint;
    std::array<Triple, 16> expected;
  };
  const std::array<Triple, 16> inputs{{{70, 27, 180}, {152, 125, 58}, {194, 151, 63}, {146, 22, 148},
                                       {81, 229, 196}, {108, 79, 63}, {147, 240, 234}, {235, 59, 142},
                                       {134, 76, 213}, {158, 26, 230}, {125, 231, 195}, {159, 5, 197},
                                       {32, 70, 147}, {12, 52, 173}, {192, 178, 241}, {59, 181, 133}}};
  const std::array<Row, 16> rows{{
      {10, 0, 0, 0, {{{68, 18, 181}, {153, 126, 55}, {195, 151, 58}, {147, 11, 149}, {67, 230, 195}, {108, 79, 63}, {142, 241, 234}, {236, 54, 142}, {132, 70, 214}, {157, 0, 231}, {118, 232, 194}, {159, 0, 198}, {23, 68, 148}, {0, 48, 174}, {190, 175, 242}, {46, 182, 131}}}},
      {40, 0, 0, 0, {{{59, 0, 183}, {158, 127, 39}, {200, 152, 36}, {150, 0, 152}, {0, 233, 193}, {110, 79, 61}, {118, 242, 235}, {240, 28, 140}, {126, 43, 216}, {154, 0, 232}, {86, 235, 190}, {159, 0, 200}, {0, 58, 151}, {0, 32, 176}, {183, 165, 244}, {0, 186, 124}}}},
      {70, 0, 0, 0, {{{54, 0, 184}, {162, 128, 0}, {204, 152, 0}, {152, 0, 155}, {0, 237, 189}, {114, 79, 58}, {69, 245, 236}, {246, 0, 136}, {119, 0, 218}, {152, 0, 234}, {0, 238, 184}, {159, 0, 202}, {0, 44, 153}, {0, 0, 178}, {172, 148, 246}, {0, 190, 113}}}},
      {90, 0, 0, 0, {{{54, 0, 185}, {165, 129, 0}, {207, 152, 0}, {154, 0, 156}, {0, 241, 185}, {118, 78, 53}, {0, 247, 237}, {251, 0, 133}, {114, 0, 220}, {152, 0, 234}, {0, 241, 177}, {160, 0, 203}, {0, 29, 155}, {0, 0, 179}, {161, 130, 248}, {0, 193, 101}}}},
      {-15, 0, 0, 0, {{{80, 52, 176}, {145, 121, 67}, {187, 149, 77}, {141, 44, 143}, {113, 225, 197}, {102, 78, 65}, {164, 237, 232}, {226, 83, 144}, {140, 96, 209}, {163, 73, 227}, {144, 227, 197}, {158, 53, 193}, {52, 77, 142}, {46, 66, 169}, {198, 187, 238}, {84, 176, 136}}}},
      {-40, 0, 0, 0, {{{92, 74, 170}, {133, 115, 76}, {176, 144, 92}, {132, 62, 134}, {143, 217, 197}, {93, 75, 67}, {183, 233, 229}, {211, 105, 146}, {148, 119, 202}, {169, 109, 221}, {164, 221, 199}, {157, 82, 186}, {69, 84, 133}, {70, 82, 162}, {205, 197, 234}, {106, 166, 138}}}},
      {-70, 0, 0, 0, {{{101, 90, 162}, {119, 106, 82}, {161, 137, 102}, {121, 74, 122}, {162, 208, 195}, {81, 71, 66}, {197, 228, 226}, {193, 120, 146}, {154, 134, 194}, {174, 134, 215}, {178, 213, 199}, {154, 101, 177}, {79, 88, 121}, {86, 93, 153}, {209, 204, 228}, {119, 154, 137}}}},
      {-90, 0, 0, 0, {{{105, 97, 156}, {110, 100, 82}, {151, 132, 105}, {114, 77, 115}, {170, 202, 192}, {73, 67, 64}, {203, 224, 223}, {181, 124, 144}, {155, 140, 188}, {177, 144, 211}, {184, 208, 198}, {151, 109, 170}, {82, 89, 114}, {92, 98, 147}, {211, 207, 225}, {123, 146, 134}}}},
      {0, 40, 0, 0, {{{72, 0, 202}, {159, 124, 0}, {204, 149, 0}, {164, 0, 166}, {0, 238, 188}, {115, 77, 52}, {49, 246, 237}, {255, 0, 143}, {140, 65, 230}, {166, 0, 247}, {0, 239, 184}, {172, 0, 216}, {0, 69, 166}, {0, 47, 195}, {193, 176, 251}, {0, 188, 118}}}},
      {0, -60, 0, 0, {{{66, 52, 125}, {139, 127, 106}, {174, 156, 132}, {111, 65, 112}, {177, 216, 204}, {95, 83, 77}, {203, 231, 229}, {187, 111, 139}, {121, 94, 168}, {135, 78, 182}, {188, 220, 207}, {127, 72, 150}, {61, 71, 108}, {51, 60, 121}, {189, 182, 216}, {134, 170, 152}}}},
      {0, 80, 0, 0, {{{74, 0, 217}, {163, 124, 0}, {210, 147, 0}, {178, 0, 181}, {0, 247, 179}, {122, 74, 38}, {0, 252, 240}, {255, 0, 144}, {144, 55, 243}, {172, 0, 255}, {0, 246, 169}, {182, 0, 231}, {0, 68, 182}, {0, 43, 210}, {194, 175, 255}, {0, 194, 102}}}},
      {30, -20, 0, 0, {{{61, 12, 168}, {153, 127, 68}, {193, 153, 80}, {138, 22, 140}, {104, 228, 198}, {105, 80, 67}, {158, 239, 233}, {225, 70, 140}, {125, 63, 204}, {149, 0, 220}, {137, 230, 197}, {150, 0, 187}, {22, 63, 138}, {0, 43, 161}, {186, 171, 236}, {70, 181, 135}}}},
      {-60, 60, 0, 0, {{{115, 97, 199}, {152, 120, 12}, {201, 149, 0}, {157, 59, 159}, {69, 226, 192}, {93, 71, 59}, {154, 238, 233}, {236, 103, 157}, {171, 143, 225}, {192, 138, 244}, {129, 226, 193}, {180, 96, 212}, {80, 98, 157}, {91, 103, 191}, {219, 212, 247}, {68, 169, 127}}}},
      {50, 0, -20, 0, {{{30, 0, 211}, {150, 135, 67}, {193, 160, 69}, {141, 0, 184}, {0, 235, 226}, {104, 83, 85}, {114, 236, 251}, {240, 0, 175}, {105, 41, 239}, {133, 0, 251}, {0, 239, 222}, {141, 0, 226}, {0, 54, 182}, {0, 19, 205}, {169, 166, 255}, {0, 194, 165}}}},
      {0, 40, 0, 25, {{{75, 0, 212}, {168, 122, 4}, {213, 145, 0}, {168, 0, 179}, {0, 236, 206}, {122, 74, 63}, {120, 239, 247}, {255, 0, 157}, {142, 66, 240}, {165, 0, 255}, {52, 237, 201}, {173, 0, 227}, {14, 66, 179}, {0, 44, 206}, {198, 177, 255}, {0, 186, 137}}}},
      {-30, 0, 40, -20, {{{120, 86, 168}, {200, 160, 78}, {237, 184, 99}, {186, 81, 140}, {195, 242, 210}, {146, 109, 70}, {222, 249, 234}, {255, 145, 161}, {185, 135, 200}, {211, 111, 219}, {205, 244, 211}, {206, 90, 185}, {94, 105, 133}, {92, 98, 160}, {230, 214, 229}, {153, 208, 151}}}},
  }};
  int within_two = 0;
  int within_six = 0;
  int total = 0;
  int largest = 0;
  double sum = 0.0;
  for (const auto& row : rows) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance = patchy::VibranceAdjustment{row.vibrance, row.saturation, row.temperature, row.tint, true};
    CHECK(patchy::adjustment_has_effect(settings));
    const patchy::DeepAdjuster deep(settings, patchy::DeepDomain::Encoded);
    for (std::size_t index = 0; index < inputs.size(); ++index) {
      const auto& in = inputs[index];
      const auto adjusted = patchy::apply_adjustment_to_color(
          patchy::RgbColor{static_cast<std::uint8_t>(in[0]), static_cast<std::uint8_t>(in[1]),
                           static_cast<std::uint8_t>(in[2])},
          settings);
      const std::array<int, 3> got{adjusted.red, adjusted.green, adjusted.blue};
      const auto deep_out =
          deep.apply({static_cast<float>(in[0]), static_cast<float>(in[1]), static_cast<float>(in[2])});
      for (std::size_t c = 0; c < 3U; ++c) {
        const int error = std::abs(got[c] - row.expected[index][c]);
        largest = std::max(largest, error);
        within_two += error <= 2 ? 1 : 0;
        within_six += error <= 6 ? 1 : 0;
        sum += error;
        ++total;
        // The 8-bit result is the 16-bit one rounded half up.
        CHECK(std::abs(static_cast<double>(deep_out[c]) - got[c]) <= 0.5 + 1.0e-3);
      }
    }
  }
  std::cout << "[INFO] newer Vibrance calibration: " << within_two << " of " << total << " channel values within 2 levels, "
            << within_six << " within 6, mean " << sum / total << ", largest " << largest << '\n';
  // The reference model gives 662 and 758 of these 768 values, mean 1.22, largest 17.
  CHECK(within_two >= 655);
  CHECK(within_six >= 752);
  CHECK(sum / total <= 1.3);
  CHECK(largest <= 20);
}

// The White Balance eyedropper (GitHub issue 802): the Temperature and Tint it picks bring the
// clicked color to gray through the same map as the sliders, within a level; a gray needs
// nothing; a cast the sliders cannot remove gives the end of the range and the nearest gray
// they reach.
void white_balance_eyedropper_neutralizes_clicked_color() {
  const auto spread_after = [](const std::array<int, 3>& color, const std::array<int, 2>& values) {
    const auto out = patchy::vibrance_transfer(patchy::VibranceAdjustment{0, 0, values[0], values[1]}, color[0],
                                               color[1], color[2]);
    return std::max({out[0], out[1], out[2]}) - std::min({out[0], out[1], out[2]});
  };
  for (const std::array<int, 3> color : {std::array<int, 3>{150, 130, 100}, std::array<int, 3>{120, 140, 160},
                                         std::array<int, 3>{200, 170, 150}, std::array<int, 3>{110, 130, 110},
                                         std::array<int, 3>{140, 120, 140}, std::array<int, 3>{90, 100, 80},
                                         std::array<int, 3>{230, 220, 200}}) {
    const auto values = patchy::neutral_temperature_tint(color[0], color[1], color[2]);
    CHECK(values[0] >= -100 && values[0] <= 100 && values[1] >= -100 && values[1] <= 100);
    CHECK(values[0] != 0 || values[1] != 0);
    const double spread = spread_after(color, values);
    CHECK(spread <= 1.5);
    // Vibrance and Saturation keep that gray close to gray (they scale what is left).
    const auto newer = patchy::vibrance_transfer(patchy::VibranceAdjustment{60, 30, values[0], values[1], true},
                                                 color[0], color[1], color[2]);
    CHECK(std::max({newer[0], newer[1], newer[2]}) - std::min({newer[0], newer[1], newer[2]}) <= 3.0 * spread + 1.0);
  }
  // A warm cast needs cooling, a cool one warming.
  CHECK(patchy::neutral_temperature_tint(150, 130, 100)[0] < 0);
  CHECK(patchy::neutral_temperature_tint(120, 140, 160)[0] > 0);
  for (const int gray : {0, 1, 128, 255}) {
    CHECK((patchy::neutral_temperature_tint(gray, gray, gray) == std::array<int, 2>{0, 0}));
  }
  // Deep blue: Temperature stops at +100 and the result is still blue, but less so.
  const auto blue = patchy::neutral_temperature_tint(30, 60, 250);
  CHECK(blue[0] == 100);
  const double before = 250.0 - 30.0;
  const double after = spread_after({30, 60, 250}, blue);
  CHECK(after > 10.0 && after < before);
}

// Temperature and Tint in Photoshop's 'vibA' block (GitHub issue 802): two longs beside
// Vibrance and Saturation. A legacy block holding them is a real Vibrance layer, an unedited
// one re-emits byte for byte, and Patchy's own writer makes exactly the bytes Photoshop 2027
// writes for the same values (temperature, tint, vibrance, Strt; 'tint' in the long key
// form). The newer algorithm (useLegacy false) reads and writes the same way.
void psd_vibrance_reads_and_writes_temperature_and_tint() {
  const auto bytes_of = [](std::string_view hex) {
    const auto nibble = [](char c) { return static_cast<std::uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    std::vector<std::uint8_t> bytes;
    for (std::size_t index = 0; index + 1U < hex.size(); index += 2U) {
      bytes.push_back(static_cast<std::uint8_t>(nibble(hex[index]) << 4U | nibble(hex[index + 1U])));
    }
    return bytes;
  };
  // Photoshop 2027's blocks for Temperature 35, Tint -15, Vibrance 40, Saturation 10; for
  // Temperature -40 alone; and for Tint 50 alone.
  const auto all_four = bytes_of(
      "00000010000000010000000000006e756c6c000000040000000b74656d70657261747572656c6f6e6700000023"
      "0000000474696e746c6f6e67fffffff10000000876696272616e63656c6f6e670000002800000000537472746c6f"
      "6e670000000a000000");
  const auto temperature_only =
      bytes_of("00000010000000010000000000006e756c6c000000010000000b74656d70657261747572656c6f6e67ffffffd8000000");
  const auto tint_only = bytes_of("00000010000000010000000000006e756c6c000000010000000474696e746c6f6e67000000320000");
  CHECK(all_four.size() == 100U && temperature_only.size() == 48U && tint_only.size() == 40U);
  const auto read_document = [](const std::vector<std::uint8_t>& block, std::vector<std::string>* notices = nullptr) {
    patchy::psd::ReadOptions options;
    options.notices = notices;
    return patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'v', 'i', 'b', 'A'}, block}}), options);
  };
  const auto written_block = [](const patchy::Document& document) {
    return psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                   "vibA")
        .value_or(std::vector<std::uint8_t>{});
  };
  const auto fresh_block = [&written_block](patchy::VibranceAdjustment vibrance) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance = vibrance;
    patchy::Document created(4, 4, patchy::PixelFormat::rgba8());
    patchy::Layer layer(created.allocate_layer_id(), "Vibrance", patchy::LayerKind::Adjustment);
    layer.set_bounds(patchy::Rect::from_size(4, 4));
    patchy::configure_adjustment_layer(layer, settings);
    created.add_layer(std::move(layer));
    return written_block(created);
  };

  std::vector<std::string> notices;
  auto document = read_document(all_four, &notices);
  CHECK(notices.empty());
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  CHECK(patchy::adjustment_placeholder_kind(document.layers().front()).empty());
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Vibrance);
  if (!settings.has_value()) {
    return;
  }
  CHECK((settings->vibrance == patchy::VibranceAdjustment{40, 10, 35, -15}));
  CHECK(written_block(document) == all_four);
  CHECK(fresh_block(patchy::VibranceAdjustment{40, 10, 35, -15}) == all_four);
  CHECK(fresh_block(patchy::VibranceAdjustment{0, 0, -40, 0}) == temperature_only);
  CHECK(fresh_block(patchy::VibranceAdjustment{0, 0, 0, 50}) == tint_only);

  // An edit rewrites the block in Photoshop's layout; setting both back to zero leaves the
  // plain legacy block.
  auto edited = *settings;
  edited.vibrance = patchy::VibranceAdjustment{0, 0, -40, 0};
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  CHECK(written_block(document) == temperature_only);
  const auto reread = patchy::adjustment_settings_from_layer(read_document(written_block(document)).layers().front());
  CHECK(reread.has_value() && reread->vibrance == edited.vibrance);
  edited.vibrance = patchy::VibranceAdjustment{50, 50, 0, 0};
  patchy::configure_adjustment_layer(document.layers().front(), edited);
  CHECK(written_block(document) == fresh_block(patchy::VibranceAdjustment{50, 50}));

  // Layer metadata keeps all four, and stays the two-value form without Temperature and Tint.
  patchy::Layer metadata_layer(1, "Vibrance", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(metadata_layer, *settings);
  CHECK(metadata_layer.metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "40;10;35;-15");
  const auto from_metadata = patchy::adjustment_settings_from_layer(metadata_layer);
  CHECK(from_metadata.has_value() && from_metadata->vibrance == settings->vibrance);
  patchy::configure_adjustment_layer(metadata_layer, edited);
  CHECK(metadata_layer.metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "50;50");

  // A stored value past the slider's end reads clamped (Photoshop renders it clamped), and
  // the untouched block still goes back out as it came in.
  auto beyond = temperature_only;
  beyond[beyond.size() - 4U] = 0x96;  // -40 becomes 0xFFFFFF96, -106
  const auto clamped_document = read_document(beyond);
  const auto clamped = patchy::adjustment_settings_from_layer(clamped_document.layers().front());
  CHECK(clamped.has_value() && clamped->vibrance.temperature == -100);
  CHECK(written_block(clamped_document) == beyond);

  // Photoshop's newer algorithm with a Temperature and its own Vibrance 40: a real layer too,
  // kept byte for byte, and Patchy writes the same bytes for the same values.
  const auto newer = bytes_of(
      "00000010000000010000000000006e756c6c000000030000000b74656d70657261747572656c6f6e67ffffffc4"
      "000000097573654c6567616379626f6f6c000000000876696272616e63656c6f6e670000002800");
  notices.clear();
  const auto newer_document = read_document(newer, &notices);
  CHECK(notices.empty());
  CHECK(newer_document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto newer_settings = patchy::adjustment_settings_from_layer(newer_document.layers().front());
  CHECK(newer_settings.has_value() && (newer_settings->vibrance == patchy::VibranceAdjustment{40, 0, -60, 0, true}));
  CHECK(written_block(newer_document) == newer);
  CHECK(fresh_block(patchy::VibranceAdjustment{40, 0, -60, 0, true}) == newer);

  // A hue by saturation sweep under a Patchy-made layer with all four sliders: the Photoshop
  // open check reads this PSD (docs/photoshop-com.md) and compares its composite with
  // Patchy's, saved beside it.
  constexpr std::int32_t kWidth = 96;
  constexpr std::int32_t kHeight = 64;
  patchy::Document sweep(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const double hue = 6.0 * x / kWidth;
      const double saturation = (y % 32) / 31.0;
      const double value = y < 32 ? 0.85 : 0.45;
      const double f = hue - std::floor(hue);
      const std::array<double, 6> rise{1.0, 1.0 - f, 0.0, 0.0, f, 1.0};
      const auto sector = static_cast<std::size_t>(hue);
      const std::array<double, 3> unit{rise[sector], rise[(sector + 4U) % 6U], rise[(sector + 2U) % 6U]};
      auto* pixel = pixels.pixel(x, y);
      for (std::size_t c = 0; c < 3U; ++c) {
        pixel[c] = static_cast<std::uint8_t>(std::lround(255.0 * value * (1.0 - saturation * (1.0 - unit[c]))));
      }
      pixel[3] = 255;
    }
  }
  sweep.add_pixel_layer("Sweep", std::move(pixels));
  patchy::Layer sweep_layer(sweep.allocate_layer_id(), "Vibrance 1", patchy::LayerKind::Adjustment);
  sweep_layer.set_bounds(patchy::Rect::from_size(kWidth, kHeight));
  patchy::AdjustmentSettings sweep_settings;
  sweep_settings.kind = patchy::AdjustmentKind::Vibrance;
  sweep_settings.vibrance = patchy::VibranceAdjustment{20, -10, 35, -15};
  patchy::configure_adjustment_layer(sweep_layer, sweep_settings);
  sweep.add_layer(std::move(sweep_layer));
  const auto sweep_bytes = patchy::psd::DocumentIo::write_layered_rgb8(sweep);
  std::filesystem::create_directories("test-artifacts");
  std::ofstream sweep_file("test-artifacts/temperature-tint-sweep-patchy.psd", std::ios::binary);
  sweep_file.write(reinterpret_cast<const char*>(sweep_bytes.data()), static_cast<std::streamsize>(sweep_bytes.size()));
  patchy::Document render(kWidth, kHeight, patchy::PixelFormat::rgb8());
  render.add_pixel_layer("Patchy", patchy::Compositor{}.flatten_rgb8(sweep));
  patchy::test::write_bmp_artifact("temperature_tint_sweep_patchy", render);
}

// A Color and Vibrance layer as Photoshop 27 makes it carries 'useLegacy' false: its newer
// Vibrance and Saturation algorithm (GitHub issue 802), Use Legacy unticked in Patchy. Such a
// block is a real Vibrance layer: untouched it re-emits byte for byte, an edit writes the
// bytes Photoshop 2027 writes for the same values (temperature, tint, useLegacy, vibrance,
// Strt), and ticking Use Legacy writes the legacy block. With Vibrance and Saturation at 0 the
// two algorithms render the same.
void psd_vibrance_reads_and_writes_newer_algorithm() {
  const auto bytes_of = [](std::string_view hex) {
    const auto nibble = [](char c) { return static_cast<std::uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
    std::vector<std::uint8_t> bytes;
    for (std::size_t index = 0; index + 1U < hex.size(); index += 2U) {
      bytes.push_back(static_cast<std::uint8_t>(nibble(hex[index]) << 4U | nibble(hex[index + 1U])));
    }
    return bytes;
  };
  // Photoshop 2027's blocks, all with useLegacy false: Temperature 35 with Tint -15,
  // Temperature -40, Tint 50, and a new layer with nothing set.
  const auto warm = bytes_of(
      "00000010000000010000000000006e756c6c000000030000000b74656d70657261747572656c6f6e6700000023"
      "0000000474696e746c6f6e67fffffff1000000097573654c6567616379626f6f6c0000");
  const auto cool = bytes_of(
      "00000010000000010000000000006e756c6c000000020000000b74656d70657261747572656c6f6e67ffffffd8"
      "000000097573654c6567616379626f6f6c0000");
  const auto tint = bytes_of(
      "00000010000000010000000000006e756c6c000000020000000474696e746c6f6e6700000032"
      "000000097573654c6567616379626f6f6c00");
  const auto untouched = bytes_of("00000010000000010000000000006e756c6c00000001000000097573654c6567616379626f6f6c00");
  CHECK(warm.size() == 80U && cool.size() == 64U && tint.size() == 56U && untouched.size() == 40U);
  const auto read_document = [](const std::vector<std::uint8_t>& block, std::vector<std::string>* notices = nullptr) {
    patchy::psd::ReadOptions options;
    options.notices = notices;
    return patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'v', 'i', 'b', 'A'}, block}}), options);
  };
  const auto written_block = [](const patchy::Document& document) {
    return psd_layer_block_payload(psd_layer_extra_data(patchy::psd::DocumentIo::write_layered_rgb8(document), 0),
                                   "vibA")
        .value_or(std::vector<std::uint8_t>{});
  };
  const auto set_vibrance = [](patchy::Document& document, patchy::VibranceAdjustment vibrance) {
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Vibrance;
    settings.vibrance = patchy::clamp_vibrance(vibrance);
    patchy::configure_adjustment_layer(document.layers().front(), settings);
  };
  const auto vibrance_of = [](const patchy::Document& document) {
    const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
    CHECK(settings.has_value() && settings->kind == patchy::AdjustmentKind::Vibrance);
    return settings.has_value() ? settings->vibrance : patchy::VibranceAdjustment{};
  };

  // A real layer, newer algorithm, with no notice; untouched it goes back out byte for byte, twice.
  struct Case {
    const std::vector<std::uint8_t>* block;
    patchy::VibranceAdjustment expected;
  };
  const std::array<Case, 4> cases{{{&warm, {0, 0, 35, -15, true}},
                                   {&cool, {0, 0, -40, 0, true}},
                                   {&tint, {0, 0, 0, 50, true}},
                                   {&untouched, {0, 0, 0, 0, true}}}};
  for (const auto& entry : cases) {
    std::vector<std::string> notices;
    const auto document = read_document(*entry.block, &notices);
    CHECK(notices.empty());
    CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
    CHECK(patchy::adjustment_placeholder_kind(document.layers().front()).empty());
    CHECK(vibrance_of(document) == entry.expected);
    const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
    CHECK(psd_layer_block_payload(psd_layer_extra_data(resaved, 0), "vibA") == *entry.block);
    const auto reread = patchy::psd::DocumentIo::read(resaved);
    CHECK(vibrance_of(reread) == entry.expected);
    CHECK(written_block(reread) == *entry.block);
  }

  // With Vibrance and Saturation at 0 the algorithm changes nothing: the legacy layer's colors.
  patchy::AdjustmentSettings marked;
  marked.kind = patchy::AdjustmentKind::Vibrance;
  marked.vibrance = patchy::VibranceAdjustment{0, 0, 35, -15, true};
  auto legacy = marked;
  legacy.vibrance.newer_algorithm = false;
  CHECK(patchy::adjustment_has_effect(marked));
  for (const patchy::RgbColor color : {patchy::RgbColor{128, 128, 128}, patchy::RgbColor{200, 60, 50},
                                       patchy::RgbColor{12, 200, 255}, patchy::RgbColor{250, 128, 4}}) {
    const auto with_mark = patchy::apply_adjustment_to_color(color, marked);
    const auto without = patchy::apply_adjustment_to_color(color, legacy);
    CHECK(with_mark.red == without.red && with_mark.green == without.green && with_mark.blue == without.blue);
  }
  patchy::AdjustmentSettings nothing_set;
  nothing_set.kind = patchy::AdjustmentKind::Vibrance;
  nothing_set.vibrance.newer_algorithm = true;
  CHECK(!patchy::adjustment_has_effect(nothing_set));

  // Editing Temperature or Tint keeps the algorithm and writes Photoshop's own bytes.
  auto document = read_document(untouched);
  set_vibrance(document, {0, 0, -40, 0, true});
  CHECK(written_block(document) == cool);
  set_vibrance(document, {0, 0, 0, 50, true});
  CHECK(written_block(document) == tint);
  set_vibrance(document, {0, 0, 35, -15, true});
  CHECK(written_block(document) == warm);
  set_vibrance(document, {0, 0, 0, 0, true});
  CHECK(written_block(document) == untouched);

  // Vibrance and Saturation keep the algorithm too (clamp_vibrance no longer drops it): the
  // settings, the layer's metadata and the file keep useLegacy false, with Photoshop 2027's own
  // bytes for Temperature 35 and Vibrance 40, and for Saturation 10 alone.
  CHECK(patchy::clamp_vibrance(patchy::VibranceAdjustment{30, 0, 35, -15, true}).newer_algorithm);
  CHECK(!patchy::clamp_vibrance(patchy::VibranceAdjustment{30, 0, 35, -15, false}).newer_algorithm);
  const auto newer_vibrance = bytes_of(
      "00000010000000010000000000006e756c6c000000030000000b74656d70657261747572656c6f6e6700000023"
      "000000097573654c6567616379626f6f6c000000000876696272616e63656c6f6e670000002800");
  const auto newer_saturation =
      bytes_of("00000010000000010000000000006e756c6c00000002000000097573654c6567616379626f6f6c00"
               "00000000537472746c6f6e670000000a");
  auto switched = read_document(warm);
  CHECK(switched.layers().front().metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "0;0;35;-15;1");
  set_vibrance(switched, {30, 0, 35, -15, true});
  CHECK(switched.layers().front().metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "30;0;35;-15;1");
  CHECK((vibrance_of(switched) == patchy::VibranceAdjustment{30, 0, 35, -15, true}));
  set_vibrance(switched, {40, 0, 35, 0, true});
  CHECK(written_block(switched) == newer_vibrance);
  set_vibrance(switched, {0, 10, 0, 0, true});
  CHECK(written_block(switched) == newer_saturation);
  for (const auto& block : {newer_vibrance, newer_saturation}) {
    std::vector<std::string> notices;
    const auto from_photoshop = read_document(block, &notices);
    CHECK(notices.empty());
    CHECK(from_photoshop.layers().front().kind() == patchy::LayerKind::Adjustment);
    CHECK(patchy::adjustment_placeholder_kind(from_photoshop.layers().front()).empty());
    CHECK(vibrance_of(from_photoshop).newer_algorithm);
    CHECK(written_block(from_photoshop) == block);
  }
  CHECK((vibrance_of(read_document(newer_vibrance)) == patchy::VibranceAdjustment{40, 0, 35, 0, true}));
  CHECK((vibrance_of(read_document(newer_saturation)) == patchy::VibranceAdjustment{0, 10, 0, 0, true}));

  // Use Legacy ticked: the block a legacy layer writes, with no useLegacy key.
  set_vibrance(switched, {30, 0, 35, -15, false});
  CHECK(switched.layers().front().metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "30;0;35;-15");
  auto legacy_document = read_document(untouched);
  set_vibrance(legacy_document, {30, 0, 35, -15});
  const auto legacy_block = written_block(legacy_document);
  CHECK(written_block(switched) == legacy_block);
  const std::string_view mark_key = "useLegacy";
  CHECK(std::search(legacy_block.begin(), legacy_block.end(), mark_key.begin(), mark_key.end()) == legacy_block.end());
  CHECK((vibrance_of(read_document(legacy_block)) == patchy::VibranceAdjustment{30, 0, 35, -15}));
  // A layer with nothing set keeps the algorithm in the metadata too.
  auto plain_marked = read_document(untouched);
  CHECK(plain_marked.layers().front().metadata()[patchy::kLayerMetadataAdjustmentVibrance] == "0;0;0;0;1");

  // The two algorithms render differently once Vibrance or Saturation is set.
  patchy::AdjustmentSettings newer_render;
  newer_render.kind = patchy::AdjustmentKind::Vibrance;
  newer_render.vibrance = patchy::VibranceAdjustment{50, 0, 0, 0, true};
  auto legacy_render = newer_render;
  legacy_render.vibrance.newer_algorithm = false;
  const auto newer_color = patchy::apply_adjustment_to_color(patchy::RgbColor{200, 120, 90}, newer_render);
  const auto legacy_color = patchy::apply_adjustment_to_color(patchy::RgbColor{200, 120, 90}, legacy_render);
  CHECK(newer_color.red != legacy_color.red || newer_color.green != legacy_color.green ||
        newer_color.blue != legacy_color.blue);

  // A hue by saturation sweep under a Patchy-made newer-algorithm layer (Temperature 20,
  // Tint -10, Vibrance 45, Saturation -15): the Photoshop open check reads this PSD
  // (docs/photoshop-com.md) and compares its composite with Patchy's, saved beside it.
  constexpr std::int32_t kWidth = 96;
  constexpr std::int32_t kHeight = 64;
  patchy::Document sweep(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      const double hue = 6.0 * x / kWidth;
      const double saturation = (y % 32) / 31.0;
      const double value = y < 32 ? 0.85 : 0.45;
      const double f = hue - std::floor(hue);
      const std::array<double, 6> rise{1.0, 1.0 - f, 0.0, 0.0, f, 1.0};
      const auto sector = static_cast<std::size_t>(hue);
      const std::array<double, 3> unit{rise[sector], rise[(sector + 4U) % 6U], rise[(sector + 2U) % 6U]};
      auto* pixel = pixels.pixel(x, y);
      for (std::size_t c = 0; c < 3U; ++c) {
        pixel[c] = static_cast<std::uint8_t>(std::lround(255.0 * value * (1.0 - saturation * (1.0 - unit[c]))));
      }
      pixel[3] = 255;
    }
  }
  sweep.add_pixel_layer("Sweep", std::move(pixels));
  patchy::Layer sweep_layer(sweep.allocate_layer_id(), "Color and Vibrance 1", patchy::LayerKind::Adjustment);
  sweep_layer.set_bounds(patchy::Rect::from_size(kWidth, kHeight));
  patchy::AdjustmentSettings sweep_settings;
  sweep_settings.kind = patchy::AdjustmentKind::Vibrance;
  sweep_settings.vibrance = patchy::VibranceAdjustment{45, -15, 20, -10, true};
  patchy::configure_adjustment_layer(sweep_layer, sweep_settings);
  sweep.add_layer(std::move(sweep_layer));
  const auto sweep_bytes = patchy::psd::DocumentIo::write_layered_rgb8(sweep);
  std::filesystem::create_directories("test-artifacts");
  std::ofstream sweep_file("test-artifacts/color-vibrance-newer-sweep-patchy.psd", std::ios::binary);
  sweep_file.write(reinterpret_cast<const char*>(sweep_bytes.data()), static_cast<std::streamsize>(sweep_bytes.size()));
  patchy::Document render(kWidth, kHeight, patchy::PixelFormat::rgb8());
  render.add_pixel_layer("Patchy", patchy::Compositor{}.flatten_rgb8(sweep));
  patchy::test::write_bmp_artifact("color_vibrance_newer_sweep_patchy", render);
}

// Channel Mixer reads and writes Photoshop's 'mixr' block: the rows land on the right
// outputs, monochrome keeps its gray mix, an unedited block re-emits byte for byte, and
// the preset-name 'CgEd' goes once the mix is edited (#250).
void psd_channel_mixer_reads_and_writes_mixr() {
  const auto row_bytes = [](int red, int green, int blue, int constant) {
    std::vector<std::uint8_t> out;
    for (const int value : {red, green, blue, 0, constant}) {
      const auto encoded = static_cast<std::uint16_t>(static_cast<std::int16_t>(value));
      out.push_back(static_cast<std::uint8_t>(encoded >> 8U));
      out.push_back(static_cast<std::uint8_t>(encoded & 0xFFU));
    }
    return out;
  };
  std::vector<std::uint8_t> payload{0x00, 0x01, 0x00, 0x00};
  for (const auto& row : {row_bytes(70, 20, 10, 0), row_bytes(-50, 150, 0, -45), row_bytes(30, -20, 90, 7),
                          row_bytes(0, 0, 0, 0)}) {
    payload.insert(payload.end(), row.begin(), row.end());
  }
  CHECK(payload.size() == 44U);
  const std::vector<std::uint8_t> descriptor{0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01};
  auto native_payload = payload;
  native_payload[11] = 60; // K input in the cyan row
  native_payload[35] = 25; // C input in the black row
  native_payload[41] = 70; // K input in the black row
  auto native = patchy::psd::DocumentIo::read(single_adjustment_layer_psd(
      {{{'m', 'i', 'x', 'r'}, native_payload}}, patchy::psd::kColorModeCmyk));
  auto native_settings = patchy::adjustment_settings_from_layer(std::as_const(native).layers().front());
  CHECK(native_settings && native_settings->channel_mixer.ink_channels);
  const auto& inks = *native_settings->channel_mixer.ink_channels;
  CHECK((inks.black_inputs == std::array<int, 4>{60, 0, 0, 70}));
  CHECK(inks.black_output.red == 25);
  const auto retained = patchy::psd::DocumentIo::write_layered_rgb8(native);
  CHECK(retained[25] == patchy::psd::kColorModeCmyk);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(retained, 0), "mixr") == native_payload);
  const auto reread_native = patchy::psd::DocumentIo::read(retained);
  CHECK(patchy::adjustment_settings_from_layer(reread_native.layers().front())->channel_mixer ==
        native_settings->channel_mixer);
  native_settings->channel_mixer.red.constant = 20;
  patchy::configure_adjustment_layer(native.layers().front(), *native_settings);
  CHECK(patchy::psd::DocumentIo::write_layered_rgb8(native)[25] == patchy::psd::kColorModeRgb);
  auto document = patchy::psd::DocumentIo::read(
      single_adjustment_layer_psd({{{'m', 'i', 'x', 'r'}, payload}, {{'C', 'g', 'E', 'd'}, descriptor}}));
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::ChannelMixer);
  const auto& mixer = settings->channel_mixer;
  CHECK(!mixer.monochrome);
  CHECK((mixer.red == patchy::ChannelMixerRow{70, 20, 10, 0}));
  CHECK((mixer.green == patchy::ChannelMixerRow{-50, 150, 0, -45}));
  CHECK((mixer.blue == patchy::ChannelMixerRow{30, -20, 90, 7}));

  // Unedited: both blocks come back unchanged.
  const auto unedited = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(unedited, 0), "mixr") == payload);
  CHECK(psd_layer_block_payload(psd_layer_extra_data(unedited, 0), "CgEd") == descriptor);

  // Edited: the rows are rewritten and the stale preset descriptor is dropped.
  auto edited = *settings;
  edited.channel_mixer.blue = patchy::ChannelMixerRow{0, 0, 100, 0};
  patchy::configure_adjustment_layer(*document.find_layer(document.layers().front().id()), edited);
  const auto rewritten = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto rewritten_mixr = psd_layer_block_payload(psd_layer_extra_data(rewritten, 0), "mixr");
  CHECK(rewritten_mixr.has_value());
  auto expected = payload;
  const auto blue_row = row_bytes(0, 0, 100, 0);
  std::copy(blue_row.begin(), blue_row.end(), expected.begin() + 24);
  CHECK(*rewritten_mixr == expected);
  CHECK(!psd_layer_block_payload(psd_layer_extra_data(rewritten, 0), "CgEd").has_value());
  const auto reread = patchy::adjustment_settings_from_layer(patchy::psd::DocumentIo::read(rewritten).layers().front());
  CHECK(reread.has_value());
  CHECK(reread->channel_mixer == edited.channel_mixer);

  // Monochrome keeps its mix in the first row, as the ag-psd sample's "Black & White with
  // Green Filter" preset does.
  std::vector<std::uint8_t> mono{0x00, 0x01, 0x00, 0x01};
  for (const auto& row : {row_bytes(0, 100, 0, 0), row_bytes(0, 0, 0, 0), row_bytes(0, 0, 0, 0),
                          row_bytes(0, 0, 0, 0)}) {
    mono.insert(mono.end(), row.begin(), row.end());
  }
  const auto mono_settings = patchy::adjustment_settings_from_layer(
      patchy::psd::DocumentIo::read(single_adjustment_layer_psd({{{'m', 'i', 'x', 'r'}, mono}})).layers().front());
  CHECK(mono_settings.has_value());
  CHECK(mono_settings->channel_mixer.monochrome);
  CHECK((mono_settings->channel_mixer.gray == patchy::ChannelMixerRow{0, 100, 0, 0}));

  // Layer metadata round trip, including the stashed rows of the other mode.
  patchy::AdjustmentSettings metadata_settings;
  metadata_settings.kind = patchy::AdjustmentKind::ChannelMixer;
  metadata_settings.channel_mixer.monochrome = true;
  metadata_settings.channel_mixer.gray = {33, 51, 17, -12};
  metadata_settings.channel_mixer.red = {80, 10, 10, 5};
  patchy::Layer layer(1, "Mixer", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(layer, metadata_settings);
  const auto from_metadata = patchy::adjustment_settings_from_layer(layer);
  CHECK(from_metadata.has_value());
  CHECK(from_metadata->channel_mixer == metadata_settings.channel_mixer);
}

void psd_native_nvrt_adjustment_imports_and_renders() {
  const auto bytes = single_adjustment_layer_psd({{{'n', 'v', 'r', 't'}, {}}});
  const auto document = patchy::psd::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 1);
  CHECK(document.layers().front().kind() == patchy::LayerKind::Adjustment);
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().front());
  CHECK(settings.has_value());
  CHECK(settings->kind == patchy::AdjustmentKind::Invert);

  patchy::Document composited = solid_rgb_document(1, 1, "Base", 0, 200, 64);
  patchy::Layer adjustment(composited.allocate_layer_id(), "Invert", patchy::LayerKind::Adjustment);
  patchy::configure_adjustment_layer(adjustment, *settings);
  composited.add_layer(std::move(adjustment));
  const auto flattened = patchy::Compositor{}.flatten_rgb8(composited);
  CHECK(flattened.pixel(0, 0)[0] == 255);
  CHECK(flattened.pixel(0, 0)[1] == 55);
  CHECK(flattened.pixel(0, 0)[2] == 191);
}

}  // namespace

std::vector<patchy::test::TestCase> adjustments_curves_tests() {
  return {
      {"curves_control_points_normalize_and_build_composed_luts",
       curves_control_points_normalize_and_build_composed_luts},
      {"curves_lut_matches_photoshop_2026_calibration", curves_lut_matches_photoshop_2026_calibration},
      {"curves_eyedroppers_rebuild_neutral_component_curves",
       curves_eyedroppers_rebuild_neutral_component_curves},
      {"acv_v4_reads_photoshop_rgb_order_and_writes_canonical_bytes",
       acv_v4_reads_photoshop_rgb_order_and_writes_canonical_bytes},
      {"acv_v1_reads_photoshop_bitmap_and_indexed_extension",
       acv_v1_reads_photoshop_bitmap_and_indexed_extension},
      {"acv_rejects_malformed_data_and_invalid_models", acv_rejects_malformed_data_and_invalid_models},
      {"curves_lut_export_targets_match_reference_and_preserve_alpha",
       curves_lut_export_targets_match_reference_and_preserve_alpha},
      {"curves_metadata_prefers_rich_points_and_keeps_legacy_fallback",
       curves_metadata_prefers_rich_points_and_keeps_legacy_fallback},
      {"psd_curves_native_output_omits_private_plad_and_migrates_legacy",
       psd_curves_native_output_omits_private_plad_and_migrates_legacy},
      {"psd_curves_private_plad_v4_imports_and_malformed_tail_migrates_fallback",
       psd_curves_private_plad_v4_imports_and_malformed_tail_migrates_fallback},
      {"psd_native_curves_suppresses_private_fallback_and_preserves_both_blocks",
       psd_native_curves_suppresses_private_fallback_and_preserves_both_blocks},
      {"psd_photoshop_curves_fixtures_import_preserve_regenerate_and_round_trip",
       psd_photoshop_curves_fixtures_import_preserve_regenerate_and_round_trip},
      {"psd_levels_adjustment_channel_round_trips", psd_levels_adjustment_channel_round_trips},
      {"psd_levels_adjustment_writes_native_levl_only", psd_levels_adjustment_writes_native_levl_only},
      {"psd_native_levels_adjustment_imports_without_patchy_block",
       psd_native_levels_adjustment_imports_without_patchy_block},
      {"psd_native_levels_overrides_stale_patchy_fallback",
       psd_native_levels_overrides_stale_patchy_fallback},
      {"adjustment_levels_gamma_matches_photoshop_toe", adjustment_levels_gamma_matches_photoshop_toe},
      {"adjustment_float_legacy_contrast_and_exposure_keep_hdr", adjustment_float_legacy_contrast_and_exposure_keep_hdr},
      {"adjustment_float_mixer_colorize_and_black_white_match_photoshop", adjustment_float_mixer_colorize_and_black_white_match_photoshop},
      {"adjustment_float_photo_filter_matches_linear_photoshop_controls",
       adjustment_float_photo_filter_matches_linear_photoshop_controls},
      {"adjustment_hue_saturation_colorize_matches_photoshop_reference",
       adjustment_hue_saturation_colorize_matches_photoshop_reference},
      {"adjustment_hue_saturation_master_matches_photoshop_reference",
       adjustment_hue_saturation_master_matches_photoshop_reference},
      {"adjustment_hue_saturation_master_identity_and_neutrals",
       adjustment_hue_saturation_master_identity_and_neutrals},
      {"psd_native_hue2_colorize_adjustment_imports_and_renders",
       psd_native_hue2_colorize_adjustment_imports_and_renders},
      {"psd_hue_saturation_adjustment_writes_native_hue2_only",
       psd_hue_saturation_adjustment_writes_native_hue2_only},
      {"psd_native_hue2_overrides_stale_patchy_fallback", psd_native_hue2_overrides_stale_patchy_fallback},
      {"psd_hue2_round_trip_patches_header_and_preserves_bands_and_tail",
       psd_hue2_round_trip_patches_header_and_preserves_bands_and_tail},
      {"psd_hue2_legacy_100_byte_payload_round_trips", psd_hue2_legacy_100_byte_payload_round_trips},
      {"psd_patchy_adjustment_block_without_colorize_fields_still_parses",
       psd_patchy_adjustment_block_without_colorize_fields_still_parses},
      {"psd_photoshop_hue_saturation_colorize_fixture_matches_composite",
       psd_photoshop_hue_saturation_colorize_fixture_matches_composite},
      {"psd_photoshop_hue_saturation_master_fixture_matches_render",
       psd_photoshop_hue_saturation_master_fixture_matches_render},
      {"adjustment_hue_saturation_bands_weight_and_composition",
       adjustment_hue_saturation_bands_weight_and_composition},
      {"psd_photoshop_hue_saturation_bands_fixture_matches_render",
       psd_photoshop_hue_saturation_bands_fixture_matches_render},
      {"psd_wordpress_banner3_master_hue_saturation_matches_photoshop_if_available",
       psd_wordpress_banner3_master_hue_saturation_matches_photoshop_if_available},
      {"psd_eonkun_modern_brightness_contrast_matches_photoshop_if_available",
       psd_eonkun_modern_brightness_contrast_matches_photoshop_if_available},
      {"psd_generic_bg_colorize_writes_comparison_artifacts_if_available",
       psd_generic_bg_colorize_writes_comparison_artifacts_if_available},
      {"psd_writer_uses_photoshop_bottom_to_top_layer_record_order",
       psd_writer_uses_photoshop_bottom_to_top_layer_record_order},
      {"adjustment_invert_math_lut_and_metadata_round_trip",
       adjustment_invert_math_lut_and_metadata_round_trip},
      {"psd_invert_adjustment_writes_native_nvrt_only_and_round_trips",
       psd_invert_adjustment_writes_native_nvrt_only_and_round_trips},
      {"psd_native_nvrt_adjustment_imports_and_renders", psd_native_nvrt_adjustment_imports_and_renders},
      {"psd_photoshop_invert_fixture_imports_renders_and_round_trips",
       psd_photoshop_invert_fixture_imports_renders_and_round_trips},
      {"adjustment_posterize_threshold_math_lut_and_metadata_round_trip",
       adjustment_posterize_threshold_math_lut_and_metadata_round_trip},
      {"psd_posterize_threshold_write_native_blocks_and_round_trip",
       psd_posterize_threshold_write_native_blocks_and_round_trip},
      {"adjustment_exposure_math_metadata_and_psd_round_trip", adjustment_exposure_math_metadata_and_psd_round_trip},
      {"psd_photoshop_posterize_threshold_fixtures_import_and_round_trip",
       psd_photoshop_posterize_threshold_fixtures_import_and_round_trip},
      {"adjustment_brightness_contrast_math_lut_and_metadata_round_trip",
       adjustment_brightness_contrast_math_lut_and_metadata_round_trip},
      {"adjustment_modern_brightness_contrast_matches_photoshop_captures",
       adjustment_modern_brightness_contrast_matches_photoshop_captures},
      {"psd_brightness_contrast_writes_native_brit_only_and_round_trips",
       psd_brightness_contrast_writes_native_brit_only_and_round_trips},
      {"psd_brightness_contrast_modern_writes_cged_and_round_trips",
       psd_brightness_contrast_modern_writes_cged_and_round_trips},
      {"psd_photoshop_brightness_contrast_fixtures_import_edit_and_preserve",
       psd_photoshop_brightness_contrast_fixtures_import_edit_and_preserve},
      {"psd_color_balance_writes_native_blnc_only_and_round_trips",
       psd_color_balance_writes_native_blnc_only_and_round_trips},
      {"psd_legacy_plad_color_balance_migrates_to_native_blnc",
       psd_legacy_plad_color_balance_migrates_to_native_blnc},
      {"psd_photoshop_color_balance_fixtures_import_patch_and_preserve",
       psd_photoshop_color_balance_fixtures_import_patch_and_preserve},
      {"color_balance_matches_photoshop_2026_calibration", color_balance_matches_photoshop_2026_calibration},
      {"color_balance_fixtures_render_like_photoshop", color_balance_fixtures_render_like_photoshop},
      {"color_balance_tones_round_trip_metadata_and_blnc", color_balance_tones_round_trip_metadata_and_blnc},
      {"psd_unsupported_adjustments_import_as_placeholders_and_round_trip",
       psd_unsupported_adjustments_import_as_placeholders_and_round_trip},
      {"psd_light_opens_as_editable_layer_and_round_trips", psd_light_opens_as_editable_layer_and_round_trips},
      {"psd_clarity_dehaze_and_unknown_grain_open_as_named_placeholders",
       psd_clarity_dehaze_and_unknown_grain_open_as_named_placeholders},
      {"grain_field_values_are_pinned", grain_field_values_are_pinned},
      {"grain_field_is_the_same_in_any_piece", grain_field_is_the_same_in_any_piece},
      {"grain_transfer_keeps_black_white_and_grays", grain_transfer_keeps_black_white_and_grays},
      {"grain_statistics_match_photoshop_2027", grain_statistics_match_photoshop_2027},
      {"grain_layer_renders_alike_at_every_depth", grain_layer_renders_alike_at_every_depth},
      {"grain_layer_respects_mask_opacity_clipping_and_groups", grain_layer_respects_mask_opacity_clipping_and_groups},
      {"grain_layer_has_no_strip_edges", grain_layer_has_no_strip_edges},
      {"grain_preview_shows_the_mean_of_full_size_grain", grain_preview_shows_the_mean_of_full_size_grain},
      {"psd_grain_reads_and_writes_grna", psd_grain_reads_and_writes_grna},
      {"psd_channel_mixer_reads_and_writes_mixr", psd_channel_mixer_reads_and_writes_mixr},
      {"channel_mixer_matches_photoshop_2026_calibration", channel_mixer_matches_photoshop_2026_calibration},
      {"psd_photo_filter_reads_and_writes_phfl", psd_photo_filter_reads_and_writes_phfl},
      {"photo_filter_matches_photoshop_2026_calibration", photo_filter_matches_photoshop_2026_calibration},
      {"psd_gradient_map_reads_and_writes_grdm", psd_gradient_map_reads_and_writes_grdm},
      {"psd_lab_adjustment_channels_masks_and_native_edits", psd_lab_adjustment_channels_masks_and_native_edits},
      {"gradient_map_matches_photoshop_2026_calibration", gradient_map_matches_photoshop_2026_calibration},
      {"psd_black_white_reads_and_writes_blwh", psd_black_white_reads_and_writes_blwh},
      {"black_white_presets_and_weight_influence", black_white_presets_and_weight_influence},
      {"black_white_matches_photoshop_2026_calibration", black_white_matches_photoshop_2026_calibration},
      {"psd_color_lookup_renders_and_round_trips_clrL", psd_color_lookup_renders_and_round_trips_clrL},
      {"color_lookup_files_parse_and_embed", color_lookup_files_parse_and_embed},
      {"psd_selective_color_reads_and_writes_selc", psd_selective_color_reads_and_writes_selc},
      {"selective_color_matches_photoshop_2026_calibration", selective_color_matches_photoshop_2026_calibration},
      {"psd_vibrance_reads_and_writes_viba", psd_vibrance_reads_and_writes_viba},
      {"vibrance_matches_photoshop_2026_calibration", vibrance_matches_photoshop_2026_calibration},
      {"vibrance_legacy_output_is_unchanged_without_temperature_and_tint",
       vibrance_legacy_output_is_unchanged_without_temperature_and_tint},
      {"temperature_tint_transfer_matches_reference_model", temperature_tint_transfer_matches_reference_model},
      {"temperature_tint_matches_photoshop_2027_calibration", temperature_tint_matches_photoshop_2027_calibration},
      {"psd_vibrance_reads_and_writes_temperature_and_tint", psd_vibrance_reads_and_writes_temperature_and_tint},
      {"psd_vibrance_reads_and_writes_newer_algorithm", psd_vibrance_reads_and_writes_newer_algorithm},
      {"color_vibrance_transfer_matches_reference_model", color_vibrance_transfer_matches_reference_model},
      {"color_vibrance_matches_photoshop_2027_calibration", color_vibrance_matches_photoshop_2027_calibration},
      {"white_balance_eyedropper_neutralizes_clicked_color", white_balance_eyedropper_neutralizes_clicked_color},
  };
}
