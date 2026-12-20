#include "formats/heif_document_io.hpp"
#include "formats/animation_frames.hpp"
#include "formats/animation_timing.hpp"
#include "formats/apng_writer.hpp"
#include "formats/webp_animation_io.hpp"
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/miniz/miniz.h"
#include "color/rgb_profiles.hpp"
#include "formats/avif_document_io.hpp"
#include "formats/document_flatten.hpp"
#include "core/palette_presets.hpp"
#include "formats/layered_blend_support.hpp"
#include "formats/format_registry.hpp"
#include "formats/gif_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/ilbm_document_io.hpp"
#include "formats/image_open_diagnosis.hpp"
#include "formats/exr_document_io.hpp"
#include "formats/hdr_document_io.hpp"
#include "formats/jp2_document_io.hpp"
#include "formats/jpeg_deep_reader.hpp"
#include "formats/pdf_document_io.hpp"
#include "formats/pdf_image_writer.hpp"
#include "core/pixel_depth.hpp"
#include "formats/pcx_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_document_io.hpp"
#include "core/palette.hpp"
#include "core/palette_presets.hpp"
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
#include <numeric>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>
#include "core_test_support.hpp"
#include "test_groups.hpp"

namespace {

using patchy::test::solid_rgb;
using patchy::test::solid_rgba;

patchy::PixelBuffer solid_rgba_square(std::int32_t size, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                      std::uint8_t a) {
  patchy::PixelBuffer pixels(size, size, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < size; ++y) {
    for (std::int32_t x = 0; x < size; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = r;
      px[1] = g;
      px[2] = b;
      px[3] = a;
    }
  }
  return pixels;
}

void ico_reads_multi_size_and_round_trips_named_layers() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("32x32", solid_rgba_square(32, 20, 40, 200, 255));
  {
    patchy::Layer small_layer(document.allocate_layer_id(), "16x16", solid_rgba_square(16, 200, 30, 10, 255));
    small_layer.set_visible(false);
    document.add_layer(std::move(small_layer));
  }

  const auto bytes = patchy::ico::DocumentIo::write(document, patchy::ico::WriteOptions{{16, 32}, true, false, 0, 0});
  CHECK(patchy::ico::DocumentIo::can_read(bytes));

  std::vector<std::string> notices;
  const auto read_back = patchy::ico::DocumentIo::read(bytes, &notices);
  CHECK(read_back.width() == 32);
  CHECK(read_back.height() == 32);
  CHECK(read_back.layers().size() == 2);
  CHECK(read_back.layers()[0].name() == "16x16");
  CHECK(!read_back.layers()[0].visible());
  CHECK(read_back.layers()[1].name() == "32x32");
  CHECK(read_back.layers()[1].visible());
  // Exact-size layers are written verbatim, so both sizes survive byte-for-byte.
  const auto* small_px = read_back.layers()[0].pixels().pixel(3, 3);
  CHECK(small_px[0] == 200);
  CHECK(small_px[1] == 30);
  CHECK(small_px[2] == 10);
  CHECK(small_px[3] == 255);
  const auto* large_px = read_back.layers()[1].pixels().pixel(20, 20);
  CHECK(large_px[0] == 20);
  CHECK(large_px[1] == 40);
  CHECK(large_px[2] == 200);
  CHECK(!notices.empty());
}

void ico_transparent_pixels_round_trip_and_mask_fallback_applies() {
  patchy::Document document(8, 8, patchy::PixelFormat::rgba8());
  auto pixels = solid_rgba_square(8, 90, 120, 30, 255);
  pixels.pixel(0, 0)[3] = 0;
  pixels.pixel(7, 7)[3] = 0;
  document.add_pixel_layer("8x8", std::move(pixels));

  const auto bytes = patchy::ico::DocumentIo::write(document, patchy::ico::WriteOptions{{8}, true, false, 0, 0});
  const auto read_back = patchy::ico::DocumentIo::read(bytes);
  CHECK(read_back.layers().size() == 1);
  CHECK(read_back.layers()[0].pixels().pixel(0, 0)[3] == 0);
  CHECK(read_back.layers()[0].pixels().pixel(7, 7)[3] == 0);
  CHECK(read_back.layers()[0].pixels().pixel(4, 4)[3] == 255);

  // A 32-bit entry whose alpha channel is uniformly zero must fall back to the AND mask
  // (the classic real-world authoring bug) instead of importing fully transparent.
  auto broken = bytes;
  // Find the XOR pixel data: header 6 + entry 16 + BITMAPINFOHEADER 40, rows of 8 RGBA px.
  const std::size_t xor_offset = 6 + 16 + 40;
  for (std::size_t px = 0; px < 64; ++px) {
    broken[xor_offset + px * 4 + 3] = 0;
  }
  const auto masked = patchy::ico::DocumentIo::read(broken);
  CHECK(masked.layers()[0].pixels().pixel(4, 4)[3] == 255);
  CHECK(masked.layers()[0].pixels().pixel(0, 0)[3] == 0);
}

void cur_round_trips_hotspot() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("32x32", solid_rgba_square(32, 255, 255, 255, 255));

  const auto bytes = patchy::ico::DocumentIo::write(document, patchy::ico::WriteOptions{{16, 32}, true, true, 10, 12});
  CHECK(bytes[2] == 2);  // ICONDIR type = cursor

  const auto read_back = patchy::ico::DocumentIo::read(bytes);
  CHECK(read_back.layers().size() == 2);
  const auto& largest = read_back.layers().back();
  const auto found = largest.metadata().find(patchy::ico::kLayerMetadataCursorHotspot);
  CHECK(found != largest.metadata().end());
  CHECK(found->second == "10,12");
  // The 16px entry scales the hotspot proportionally.
  const auto& small_layer = read_back.layers().front();
  const auto small_found = small_layer.metadata().find(patchy::ico::kLayerMetadataCursorHotspot);
  CHECK(small_found != small_layer.metadata().end());
  CHECK(small_found->second == "5,6");
}

void ico_writer_png_entry_for_256() {
  // A fake PNG codec exercises the container plumbing without Qt: the payload is the PNG
  // signature + LE dimensions + raw RGBA.
  patchy::ico::set_png_codec(
      [](std::span<const std::uint8_t> bytes) {
        patchy::ico::RgbaImage image;
        if (bytes.size() < 16) {
          return image;
        }
        image.width = static_cast<std::int32_t>(bytes[8] | (bytes[9] << 8U) | (bytes[10] << 16U) | (bytes[11] << 24U));
        image.height =
            static_cast<std::int32_t>(bytes[12] | (bytes[13] << 8U) | (bytes[14] << 16U) | (bytes[15] << 24U));
        image.rgba.assign(bytes.begin() + 16, bytes.end());
        return image;
      },
      [](const patchy::ico::RgbaImage& image) {
        std::vector<std::uint8_t> bytes = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
        for (const auto value : {image.width, image.height}) {
          bytes.push_back(static_cast<std::uint8_t>(value & 0xff));
          bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
          bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
          bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
        }
        bytes.insert(bytes.end(), image.rgba.begin(), image.rgba.end());
        return bytes;
      });

  patchy::Document document(256, 256, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("256x256", solid_rgba_square(256, 10, 200, 100, 255));
  const auto bytes = patchy::ico::DocumentIo::write(document, patchy::ico::WriteOptions{{32, 256}, true, false, 0, 0});

  // Directory: the 256 entry stores width/height bytes as 0 and a PNG payload.
  const std::size_t second_entry = 6 + 16;
  CHECK(bytes[second_entry] == 0);
  CHECK(bytes[second_entry + 1] == 0);
  const auto payload_offset = static_cast<std::size_t>(bytes[second_entry + 12] | (bytes[second_entry + 13] << 8U) |
                                                       (bytes[second_entry + 14] << 16U) |
                                                       (bytes[second_entry + 15] << 24U));
  CHECK(bytes[payload_offset] == 0x89);
  CHECK(bytes[payload_offset + 1] == 0x50);

  const auto read_back = patchy::ico::DocumentIo::read(bytes);
  CHECK(read_back.width() == 256);
  CHECK(read_back.layers().back().name() == "256x256");
  const auto* px = read_back.layers().back().pixels().pixel(128, 128);
  CHECK(px[0] == 10);
  CHECK(px[1] == 200);
  CHECK(px[2] == 100);

  patchy::ico::set_png_codec(nullptr, nullptr);
}

void ico_reads_real_world_samples() {
  // Committed fixtures: pillow-* are Pillow-authored; cpython-py.ico (PSF-2.0) and
  // vscode-code.ico (MIT) are real-world multi-size icons (see NOTICE-THIRD-PARTY.md).
  // The core suite has no PNG decoder, so PNG-compressed entries are skipped with a notice
  // here; the UI suite re-reads these fixtures with the Qt codec installed.
  patchy::ico::set_png_codec(nullptr, nullptr);
  // pillow-multisize-png.ico is ALL PNG entries: without a decoder it must fail with a clear
  // message rather than open empty (the UI suite reads it fully with the Qt codec).
  bool all_png_rejected = false;
  try {
    (void)patchy::ico::DocumentIo::read_file(
        patchy::test::committed_format_fixture_path("ico", "pillow-multisize-png.ico"));
  } catch (const std::exception& error) {
    all_png_rejected = std::string(error.what()).find("no readable images") != std::string::npos;
  }
  CHECK(all_png_rejected);

  const std::array<const char*, 5> names = {"pillow-bmp32.ico", "pillow-indexed.ico", "pillow-cursor.cur",
                                            "cpython-py.ico", "vscode-code.ico"};
  for (const auto* name : names) {
    const auto path = patchy::test::committed_format_fixture_path("ico", name);
    CHECK(std::filesystem::exists(path));
    std::vector<std::string> notices;
    const auto document = patchy::ico::DocumentIo::read_file(path, &notices);
    CHECK(!document.layers().empty());
    CHECK(document.width() > 0);
    CHECK(document.height() > 0);
    for (const auto& layer : document.layers()) {
      CHECK(layer.pixels().width() > 0);
      CHECK(layer.pixels().height() > 0);
    }
  }

  const auto cursor =
      patchy::ico::DocumentIo::read_file(patchy::test::committed_format_fixture_path("ico", "pillow-cursor.cur"));
  const auto hotspot = cursor.layers().back().metadata().find(patchy::ico::kLayerMetadataCursorHotspot);
  CHECK(hotspot != cursor.layers().back().metadata().end());
  CHECK(hotspot->second == "7,9");

  const auto indexed =
      patchy::ico::DocumentIo::read_file(patchy::test::committed_format_fixture_path("ico", "pillow-indexed.ico"));
  CHECK(indexed.width() == 32);
  // The Pillow art is a green disc with a yellow inset square; (24, 24) is disc-only.
  const auto* disc = indexed.layers().back().pixels().pixel(24, 24);
  CHECK(disc[3] == 255);
  CHECK(disc[1] > disc[0]);
}

void tga_reads_types_1_2_9_10_and_origin_flags() {
  const auto header = [](std::uint8_t color_map_type, std::uint8_t image_type, std::uint16_t map_length,
                         std::uint8_t map_bits, std::uint16_t width, std::uint16_t height, std::uint8_t depth,
                         std::uint8_t descriptor) {
    std::vector<std::uint8_t> bytes = {0, color_map_type, image_type, 0, 0,
                                       static_cast<std::uint8_t>(map_length & 0xff),
                                       static_cast<std::uint8_t>(map_length >> 8U), map_bits, 0, 0, 0, 0,
                                       static_cast<std::uint8_t>(width & 0xff),
                                       static_cast<std::uint8_t>(width >> 8U),
                                       static_cast<std::uint8_t>(height & 0xff),
                                       static_cast<std::uint8_t>(height >> 8U), depth, descriptor};
    return bytes;
  };

  // Type 2 raw, default bottom-up origin: the FIRST file row is the BOTTOM image row.
  {
    auto bytes = header(0, 2, 0, 0, 2, 2, 24, 0);
    // bottom row: blue, green; top row: red, white (BGR order in the file)
    const std::uint8_t px[] = {255, 0, 0, /**/ 0, 255, 0, /**/ 0, 0, 255, /**/ 255, 255, 255};
    bytes.insert(bytes.end(), std::begin(px), std::end(px));
    const auto document = patchy::tga::DocumentIo::read(bytes);
    CHECK(document.layers().front().pixels().pixel(0, 0)[0] == 255);  // top-left red
    CHECK(document.layers().front().pixels().pixel(1, 1)[1] == 255);  // bottom-right green
    CHECK(document.layers().front().pixels().pixel(0, 1)[2] == 255);  // bottom-left blue
  }
  // Type 2 top-down + right-to-left: both axes mirror.
  {
    auto bytes = header(0, 2, 0, 0, 2, 1, 24, 0x30);
    const std::uint8_t px[] = {255, 0, 0, /**/ 0, 255, 0};  // file order: blue, green
    bytes.insert(bytes.end(), std::begin(px), std::end(px));
    const auto document = patchy::tga::DocumentIo::read(bytes);
    CHECK(document.layers().front().pixels().pixel(1, 0)[2] == 255);  // blue lands right
    CHECK(document.layers().front().pixels().pixel(0, 0)[1] == 255);  // green lands left
  }
  // Type 10 RLE: a 3-pixel run + 1 literal, top-down.
  {
    auto bytes = header(0, 10, 0, 0, 4, 1, 32, 0x28);
    const std::uint8_t packets[] = {0x82, 10, 20, 30, 255, /**/ 0x00, 40, 50, 60, 128};
    bytes.insert(bytes.end(), std::begin(packets), std::end(packets));
    const auto document = patchy::tga::DocumentIo::read(bytes);
    const auto& pixels = document.layers().front().pixels();
    CHECK(pixels.pixel(0, 0)[2] == 10);
    CHECK(pixels.pixel(2, 0)[2] == 10);
    CHECK(pixels.pixel(3, 0)[2] == 40);
    CHECK(pixels.pixel(3, 0)[3] == 128);
  }
  // Type 1 indexed with a 2-entry color map; the palette must reach indexed_palette().
  {
    auto bytes = header(1, 1, 2, 24, 2, 1, 8, 0x20);
    const std::uint8_t map[] = {0, 0, 200, /**/ 0, 180, 0};  // BGR entries: red-ish, green-ish
    bytes.insert(bytes.end(), std::begin(map), std::end(map));
    bytes.push_back(0);
    bytes.push_back(1);
    const auto document = patchy::tga::DocumentIo::read(bytes);
    CHECK(document.layers().front().pixels().pixel(0, 0)[0] == 200);
    CHECK(document.layers().front().pixels().pixel(1, 0)[1] == 180);
    CHECK(document.indexed_palette().has_value());
    CHECK(document.indexed_palette()->colors.size() == 2);
  }
  // Type 9 RLE indexed.
  {
    auto bytes = header(1, 9, 2, 24, 3, 1, 8, 0x20);
    const std::uint8_t map[] = {30, 30, 30, /**/ 250, 250, 250};
    bytes.insert(bytes.end(), std::begin(map), std::end(map));
    const std::uint8_t packets[] = {0x81, 1, /**/ 0x00, 0};  // run of two index-1, literal index-0
    bytes.insert(bytes.end(), std::begin(packets), std::end(packets));
    const auto document = patchy::tga::DocumentIo::read(bytes);
    CHECK(document.layers().front().pixels().pixel(0, 0)[0] == 250);
    CHECK(document.layers().front().pixels().pixel(1, 0)[0] == 250);
    CHECK(document.layers().front().pixels().pixel(2, 0)[0] == 30);
  }
  // 16-bit files are rejected with a clear message.
  {
    auto bytes = header(0, 2, 0, 0, 1, 1, 16, 0);
    bytes.push_back(0);
    bytes.push_back(0);
    bool rejected = false;
    try {
      (void)patchy::tga::DocumentIo::read(bytes);
    } catch (const std::exception& error) {
      rejected = std::string(error.what()).find("16-bit") != std::string::npos;
    }
    CHECK(rejected);
  }
}

void tga_writer_rle32_round_trips() {
  patchy::Document document(33, 7, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(33, 7, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 7; ++y) {
    for (std::int32_t x = 0; x < 33; ++x) {
      auto* px = pixels.pixel(x, y);
      // Mix of long runs and per-pixel noise to exercise both packet kinds.
      if (y < 3) {
        px[0] = 200;
        px[1] = 100;
        px[2] = 50;
        px[3] = 255;
      } else {
        px[0] = static_cast<std::uint8_t>(x * 7);
        px[1] = static_cast<std::uint8_t>(y * 31);
        px[2] = static_cast<std::uint8_t>(x + y);
        px[3] = x % 5 == 0 ? 0 : 255;
      }
    }
  }
  document.add_pixel_layer("Art", pixels);

  const auto bytes = patchy::tga::DocumentIo::write(document);
  CHECK(patchy::tga::DocumentIo::can_read(bytes));
  const auto read_back = patchy::tga::DocumentIo::read(bytes);
  CHECK(read_back.width() == 33);
  CHECK(read_back.height() == 7);
  const auto& round = read_back.layers().front().pixels();
  for (std::int32_t y = 0; y < 7; ++y) {
    for (std::int32_t x = 0; x < 33; ++x) {
      const auto* expected = pixels.pixel(x, y);
      const auto* actual = round.pixel(x, y);
      CHECK(actual[3] == expected[3]);
      if (expected[3] == 0) {
        // The flatten composites fully transparent pixels away; their RGB is not preserved.
        continue;
      }
      CHECK(actual[0] == expected[0]);
      CHECK(actual[1] == expected[1]);
      CHECK(actual[2] == expected[2]);
    }
  }
}

void tga_palette_mode_writes_indexed() {
  patchy::Document document(8, 4, patchy::PixelFormat::rgb8());
  const auto* preset = patchy::find_builtin_palette_preset("gameboy");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  document.palette_editing() = editing;

  patchy::PixelBuffer pixels(8, 4, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 4; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      const auto& color = preset->colors[static_cast<std::size_t>(x % 4)];
      auto* px = pixels.pixel(x, y);
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
    }
  }
  document.add_pixel_layer("Pixels", std::move(pixels));

  const auto bytes = patchy::tga::DocumentIo::write(document);
  CHECK(bytes[2] == 1);  // image type 1 = raw indexed
  const auto read_back = patchy::tga::DocumentIo::read(bytes);
  CHECK(read_back.indexed_palette().has_value());
  CHECK(read_back.indexed_palette()->colors.size() == preset->colors.size());
  for (std::int32_t x = 0; x < 8; ++x) {
    const auto& expected = preset->colors[static_cast<std::size_t>(x % 4)];
    const auto* px = read_back.layers().front().pixels().pixel(x, 2);
    CHECK(px[0] == expected.red);
    CHECK(px[1] == expected.green);
    CHECK(px[2] == expected.blue);
  }
}

void tga_reads_real_world_samples() {
  const std::array<const char*, 5> names = {"pillow-rgb24-raw.tga", "pillow-rgb24-rle.tga", "pillow-rgba32-rle.tga",
                                            "pillow-indexed.tga", "pillow-gray.tga"};
  for (const auto* name : names) {
    const auto path = patchy::test::committed_format_fixture_path("tga", name);
    CHECK(std::filesystem::exists(path));
    const auto document = patchy::tga::DocumentIo::read_file(path);
    CHECK(document.width() == 48);
    CHECK(document.height() == 32);
    const auto& pixels = document.layers().front().pixels();
    // Red quadrant top-left, background top-right (identical Pillow art in every mode).
    const auto* red = pixels.pixel(5, 5);
    const auto* background = pixels.pixel(40, 5);
    const bool gray = std::string(name).find("gray") != std::string::npos;
    if (gray) {
      CHECK(pixels.pixel(5, 5)[0] == pixels.pixel(5, 5)[1]);
      CHECK(red[0] > background[0]);
    } else {
      CHECK(red[0] > 150);
      CHECK(red[1] < 100);
      CHECK(background[2] > background[0]);
    }
  }
  const auto indexed =
      patchy::tga::DocumentIo::read_file(patchy::test::committed_format_fixture_path("tga", "pillow-indexed.tga"));
  CHECK(indexed.indexed_palette().has_value());
  const auto rgba =
      patchy::tga::DocumentIo::read_file(patchy::test::committed_format_fixture_path("tga", "pillow-rgba32-rle.tga"));
  CHECK(rgba.layers().front().pixels().pixel(40, 28)[3] == 128);  // ellipse half-alpha survives
}

// Minimal spec-compliant GIF parser + LZW decoder used ONLY to validate Patchy's encoder
// with no external dependencies (Qt's qgif and Pillow provide the real-world checks).
// Parses a full frame sequence (GCE delay/disposal/transparency, local color tables,
// NETSCAPE loop extension); the legacy top-level fields mirror frame 0 plus the global
// table so single-frame tests read them directly.
struct DecodedGifFrame {
  std::vector<patchy::RgbColor> palette;  // the local table when present, else the global
  bool has_local_table{false};
  int transparent_index{-1};
  int delay_cs{0};
  int disposal{0};
  std::vector<std::uint8_t> indexes;
};

struct DecodedGif {
  std::int32_t width{0};
  std::int32_t height{0};
  std::vector<patchy::RgbColor> palette;  // the global color table (padded entries included)
  int transparent_index{-1};
  std::vector<std::uint8_t> indexes;
  std::vector<DecodedGifFrame> frames;
  bool loop_forever{false};
};

std::vector<std::uint8_t> reference_decode_gif_lzw(std::span<const std::uint8_t> data, int min_code_size) {
  std::vector<std::uint8_t> indexes;
  const auto clear_code = 1U << min_code_size;
  const auto end_code = clear_code + 1U;
  std::array<std::uint16_t, 4096> prefix{};
  std::array<std::uint8_t, 4096> suffix{};
  std::uint32_t next = clear_code + 2;
  int width_bits = min_code_size + 1;
  std::uint32_t bit_pos = 0;
  const auto read_code = [&]() -> std::uint32_t {
    std::uint32_t code = 0;
    for (int bit = 0; bit < width_bits; ++bit) {
      const auto byte_index = (bit_pos + static_cast<std::uint32_t>(bit)) / 8U;
      const auto bit_index = (bit_pos + static_cast<std::uint32_t>(bit)) % 8U;
      CHECK(byte_index < data.size());
      code |= static_cast<std::uint32_t>((data[byte_index] >> bit_index) & 1U) << bit;
    }
    bit_pos += static_cast<std::uint32_t>(width_bits);
    return code;
  };
  const auto expand = [&](std::uint32_t code, std::vector<std::uint8_t>& out) {
    std::vector<std::uint8_t> reversed;
    while (code >= clear_code + 2) {
      reversed.push_back(suffix[code]);
      code = prefix[code];
    }
    reversed.push_back(static_cast<std::uint8_t>(code));
    out.insert(out.end(), reversed.rbegin(), reversed.rend());
  };
  const auto first_symbol = [&](std::uint32_t code) {
    while (code >= clear_code + 2) {
      code = prefix[code];
    }
    return static_cast<std::uint8_t>(code);
  };
  std::int64_t prev = -1;
  while (true) {
    const auto code = read_code();
    if (code == clear_code) {
      next = clear_code + 2;
      width_bits = min_code_size + 1;
      prev = -1;
      continue;
    }
    if (code == end_code) {
      break;
    }
    if (prev < 0) {
      CHECK(code < clear_code);
      indexes.push_back(static_cast<std::uint8_t>(code));
      prev = static_cast<std::int64_t>(code);
      continue;
    }
    if (code < next) {
      expand(code, indexes);
      prefix[next] = static_cast<std::uint16_t>(prev);
      suffix[next] = first_symbol(code);
    } else {
      CHECK(code == next);
      prefix[next] = static_cast<std::uint16_t>(prev);
      suffix[next] = first_symbol(static_cast<std::uint32_t>(prev));
      expand(code, indexes);
    }
    ++next;
    if (next == (1U << width_bits) && width_bits < 12) {
      ++width_bits;
    }
    prev = static_cast<std::int64_t>(code);
  }
  return indexes;
}

DecodedGif reference_decode_gif(std::span<const std::uint8_t> bytes) {
  DecodedGif result;
  std::size_t pos = 0;
  const auto u8 = [&] { return bytes[pos++]; };
  const auto u16 = [&] {
    const auto value = static_cast<std::uint16_t>(bytes[pos] | (bytes[pos + 1] << 8U));
    pos += 2;
    return value;
  };
  const auto read_color_table = [&](std::size_t entries) {
    std::vector<patchy::RgbColor> table;
    for (std::size_t i = 0; i < entries; ++i) {
      const auto r = u8();
      const auto g = u8();
      const auto b = u8();
      table.push_back(patchy::RgbColor{r, g, b});
    }
    return table;
  };
  CHECK(bytes.size() > 13);
  CHECK(std::equal(bytes.begin(), bytes.begin() + 6, reinterpret_cast<const std::uint8_t*>("GIF89a")));
  pos = 6;
  result.width = u16();
  result.height = u16();
  const auto packed = u8();
  u8();  // background index
  u8();  // aspect
  CHECK((packed & 0x80U) != 0);
  result.palette = read_color_table(std::size_t{1} << ((packed & 0x07U) + 1U));

  // GCE state applies to the next image descriptor only.
  int pending_transparent = -1;
  int pending_delay_cs = 0;
  int pending_disposal = 0;
  while (pos < bytes.size()) {
    const auto block = u8();
    if (block == 0x3b) {
      break;
    }
    if (block == 0x21) {
      const auto label = u8();
      if (label == 0xf9) {
        const auto size = u8();
        CHECK(size == 4);
        const auto gce_packed = u8();
        pending_disposal = static_cast<int>((gce_packed >> 2U) & 0x07U);
        pending_delay_cs = u16();
        const auto transparent = u8();
        if ((gce_packed & 0x01U) != 0) {
          pending_transparent = transparent;
        }
        CHECK(u8() == 0);
      } else if (label == 0xff) {
        const auto app_size = u8();
        CHECK(app_size == 11);
        const auto app_id_start = pos;
        pos += app_size;
        const bool netscape = std::equal(bytes.begin() + static_cast<std::ptrdiff_t>(app_id_start),
                                         bytes.begin() + static_cast<std::ptrdiff_t>(app_id_start + app_size),
                                         reinterpret_cast<const std::uint8_t*>("NETSCAPE2.0"));
        for (auto size = u8(); size != 0; size = u8()) {
          if (netscape && size == 3 && bytes[pos] == 1) {
            const auto loop_count = static_cast<std::uint16_t>(bytes[pos + 1] | (bytes[pos + 2] << 8U));
            result.loop_forever = loop_count == 0;
          }
          pos += size;
        }
      } else {
        for (auto size = u8(); size != 0; size = u8()) {
          pos += size;
        }
      }
      continue;
    }
    CHECK(block == 0x2c);
    CHECK(u16() == 0);  // left
    CHECK(u16() == 0);  // top
    CHECK(u16() == result.width);
    CHECK(u16() == result.height);
    const auto image_packed = u8();
    CHECK((image_packed & 0x40U) == 0);  // not interlaced
    DecodedGifFrame frame;
    frame.has_local_table = (image_packed & 0x80U) != 0;
    frame.palette = frame.has_local_table ? read_color_table(std::size_t{1} << ((image_packed & 0x07U) + 1U))
                                          : result.palette;
    frame.transparent_index = pending_transparent;
    frame.delay_cs = pending_delay_cs;
    frame.disposal = pending_disposal;
    pending_transparent = -1;
    pending_delay_cs = 0;
    pending_disposal = 0;
    const auto min_code_size = u8();
    std::vector<std::uint8_t> data;
    for (auto size = u8(); size != 0; size = u8()) {
      data.insert(data.end(), bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                  bytes.begin() + static_cast<std::ptrdiff_t>(pos + size));
      pos += size;
    }
    frame.indexes = reference_decode_gif_lzw(data, min_code_size);
    result.frames.push_back(std::move(frame));
  }

  CHECK(!result.frames.empty());
  result.transparent_index = result.frames.front().transparent_index;
  result.indexes = result.frames.front().indexes;
  return result;
}

void gif_lzw_round_trips_through_reference_decoder() {
  // A pattern with long runs, noise, and >256 dictionary entries so the code width grows.
  const std::int32_t width = 101;
  const std::int32_t height = 53;
  std::vector<patchy::RgbColor> palette;
  for (int i = 0; i < 200; ++i) {
    palette.push_back(patchy::RgbColor{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(255 - i),
                                       static_cast<std::uint8_t>(i * 3)});
  }
  std::vector<std::uint8_t> indexes(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  std::uint64_t state = 0x243F6A8885A308D3ULL;
  for (std::size_t i = 0; i < indexes.size(); ++i) {
    if ((i / 97) % 2 == 0) {
      indexes[i] = static_cast<std::uint8_t>((i / 13) % palette.size());
    } else {
      state = state * 6364136223846793005ULL + 1442695040888963407ULL;
      indexes[i] = static_cast<std::uint8_t>((state >> 33U) % palette.size());
    }
  }

  const auto bytes = patchy::gif::encode(width, height, palette, indexes, 5);
  const auto decoded = reference_decode_gif(bytes);
  CHECK(decoded.width == width);
  CHECK(decoded.height == height);
  CHECK(decoded.transparent_index == 5);
  CHECK(decoded.indexes == indexes);
  CHECK(decoded.palette.size() >= palette.size());
  for (std::size_t i = 0; i < palette.size(); ++i) {
    CHECK(decoded.palette[i].red == palette[i].red);
    CHECK(decoded.palette[i].green == palette[i].green);
    CHECK(decoded.palette[i].blue == palette[i].blue);
  }
}

void gif_encoder_bytes_are_stable() {
  // Cross-platform byte-identical rule: the exact encoder output is pinned by an FNV-1a
  // hash. A change here means the GIF bytes changed — re-pin only for deliberate encoder
  // changes (the failure output prints the new hash).
  std::vector<patchy::RgbColor> palette = {{0, 0, 0}, {255, 255, 255}, {200, 30, 40}, {40, 60, 200}};
  std::vector<std::uint8_t> indexes;
  for (int i = 0; i < 64; ++i) {
    indexes.push_back(static_cast<std::uint8_t>((i / 3) % 4));
  }
  const auto bytes = patchy::gif::encode(8, 8, palette, indexes, 3);
  std::uint64_t hash = 1469598103934665603ULL;
  for (const auto byte : bytes) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  constexpr std::uint64_t kExpected = 0x67535dc068a89baaULL;
  if (hash != kExpected) {
    std::cout << "gif encoder hash: 0x" << std::hex << hash << std::dec << " size " << bytes.size() << "\n";
  }
  CHECK(hash == kExpected);

  const auto decoded = reference_decode_gif(bytes);
  CHECK(decoded.indexes == indexes);
}

// A 48 x 32 gradient with more than 256 colors and a transparent left column: the
// fixture for the Export for Web quantizer options (docs/web-export.md).
patchy::Document quantize_fixture_document() {
  patchy::Document document(48, 32, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(48, 32, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 32; ++y) {
    for (std::int32_t x = 0; x < 48; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 5);
      px[1] = static_cast<std::uint8_t>(y * 7);
      px[2] = static_cast<std::uint8_t>((x * 3 + y * 4) % 256);
      px[3] = x == 0 ? 0 : 255;
    }
  }
  document.add_pixel_layer("Gradient", std::move(pixels));
  return document;
}

std::uint64_t indexed_digest(const patchy::IndexedFlattenResult& indexed) {
  std::uint64_t hash = 1469598103934665603ULL;
  const auto mix = [&hash](std::uint8_t byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  };
  for (const auto& color : indexed.palette) {
    mix(color.red);
    mix(color.green);
    mix(color.blue);
  }
  mix(static_cast<std::uint8_t>(indexed.transparent_index + 1));
  for (const auto index : indexed.indexes) {
    mix(index);
  }
  return hash;
}

void gif_quantize_default_options_keep_the_plain_writer_bytes() {
  // Export for Web passes QuantizeOptions; the defaults must be today's writer exactly.
  const auto document = quantize_fixture_document();
  CHECK(patchy::gif::write(document) == patchy::gif::write(document, patchy::QuantizeOptions{}));
  const auto flat = patchy::flatten_document_rgba8(document);
  const auto plain = patchy::indexed_rgba8_quantized(flat, 256, patchy::gif::kQuantizeAlphaThreshold);
  const auto no_amount = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                         patchy::QuantizeOptions{256, true, 0});
  CHECK(indexed_digest(plain) == indexed_digest(no_amount));
}

void gif_quantize_respects_the_color_count() {
  const auto flat = patchy::flatten_document_rgba8(quantize_fixture_document());
  for (const std::size_t colors : {2U, 16U, 64U, 256U}) {
    for (const bool diffuse : {false, true}) {
      const auto indexed = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                           patchy::QuantizeOptions{colors, diffuse, 100});
      // The transparent slot counts toward the total, as in a GIF color table.
      CHECK(indexed.palette.size() <= colors);
      CHECK(indexed.transparent_index >= 0);
      CHECK(indexed.indexes[0] == static_cast<std::uint8_t>(indexed.transparent_index));
      for (const auto index : indexed.indexes) {
        CHECK(index < indexed.palette.size());
      }
    }
  }
}

void gif_quantize_diffusion_is_deterministic() {
  // Integer error diffusion: pinned so every toolchain writes the same pixels. Re-pin only
  // for a deliberate quantizer change (the failure prints the new digests).
  const auto flat = patchy::flatten_document_rgba8(quantize_fixture_document());
  const auto full = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                    patchy::QuantizeOptions{16, true, 100});
  const auto half = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                    patchy::QuantizeOptions{16, true, 50});
  const auto none = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                    patchy::QuantizeOptions{16, false, 100});
  constexpr std::uint64_t kFull = 0x4f48228ece3a7ef8ULL;
  constexpr std::uint64_t kHalf = 0x20cca18ed5648844ULL;
  if (indexed_digest(full) != kFull || indexed_digest(half) != kHalf) {
    std::cout << "quantize digests: full 0x" << std::hex << indexed_digest(full) << " half 0x" << indexed_digest(half)
              << std::dec << "\n";
  }
  CHECK(indexed_digest(full) == kFull);
  CHECK(indexed_digest(half) == kHalf);
  // Same palette, different mapping.
  CHECK(full.palette == none.palette);
  CHECK(full.indexes != none.indexes);
  CHECK(half.indexes != full.indexes);
}

// GIF and PNG Options' Palette row (GitHub issue 863): a fixed palette is written whole, in its
// order, every pixel on one of its colors; dither still applies.
void gif_quantize_fixed_palette_writes_only_its_colors() {
  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  const std::vector<patchy::RgbColor> fixed(preset->colors.begin(), preset->colors.end());
  auto flat = patchy::flatten_document_rgba8(quantize_fixture_document());
  for (const bool diffuse : {false, true}) {
    // The fixture's first column is transparent: one entry is appended for it.
    const auto indexed = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                         patchy::QuantizeOptions{2, diffuse, 100, fixed});
    CHECK(indexed.palette.size() == fixed.size() + 1);
    CHECK(std::equal(fixed.begin(), fixed.end(), indexed.palette.begin()));
    CHECK(indexed.transparent_index == static_cast<int>(fixed.size()));
    for (const auto index : indexed.indexes) {
      CHECK(index < indexed.palette.size());
    }
  }
  for (std::int32_t y = 0; y < flat.height(); ++y) {
    flat.pixel(0, y)[3] = 255;
  }
  const auto opaque = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                      patchy::QuantizeOptions{256, false, 100, fixed});
  CHECK(opaque.palette == fixed);
  CHECK(opaque.transparent_index == -1);
  // Through the writer: the GIF's global color table (after the 13-byte header) starts with the
  // preset, in its order.
  const auto bytes = patchy::gif::write(quantize_fixture_document(), patchy::QuantizeOptions{256, false, 100, fixed});
  CHECK(bytes.size() > 13 + fixed.size() * 3);
  CHECK((bytes[10] & 0x80U) != 0);
  bool table_matches = true;
  for (std::size_t index = 0; index < fixed.size(); ++index) {
    table_matches = table_matches && bytes[13 + index * 3] == fixed[index].red &&
                    bytes[14 + index * 3] == fixed[index].green && bytes[15 + index * 3] == fixed[index].blue;
  }
  CHECK(table_matches);
}

// A full 256-color palette on an image with transparency: the last entry gives way to the
// transparent one, so the table stays 256 long.
void gif_quantize_fixed_palette_256_keeps_transparency() {
  std::vector<patchy::RgbColor> fixed;
  for (int index = 0; index < 256; ++index) {
    fixed.push_back(patchy::RgbColor{static_cast<std::uint8_t>(index), static_cast<std::uint8_t>(255 - index),
                                     static_cast<std::uint8_t>(index / 2)});
  }
  const auto flat = patchy::flatten_document_rgba8(quantize_fixture_document());
  const auto indexed = patchy::indexed_rgba8_quantized(flat, patchy::gif::kQuantizeAlphaThreshold,
                                                       patchy::QuantizeOptions{256, true, 100, fixed});
  CHECK(indexed.palette.size() == 256U);
  CHECK(indexed.transparent_index == 255);
  CHECK(std::equal(fixed.begin(), fixed.begin() + 255, indexed.palette.begin()));
  CHECK(indexed.indexes[0] == 255);
}

// A photo-sized buffer (over a million pixels, so the dense color count and the bucketed
// exact lookup run) quantizes to the same palette and indexes as before those speedups
// (GitHub issue 571). Re-pin only for a deliberate quantizer change.
patchy::PixelBuffer large_quantize_fixture(bool with_transparency) {
  constexpr std::int32_t kWidth = 1200;
  constexpr std::int32_t kHeight = 1000;
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  std::uint64_t state = 0x9e3779b97f4a7c15ULL;
  for (std::int32_t y = 0; y < kHeight; ++y) {
    for (std::int32_t x = 0; x < kWidth; ++x) {
      state += 0x9e3779b97f4a7c15ULL;
      std::uint64_t z = state;
      z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
      z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
      z ^= z >> 31U;
      const int noise = static_cast<int>(z % 24U) - 12;
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(std::clamp(x * 255 / (kWidth - 1) + noise, 0, 255));
      px[1] = static_cast<std::uint8_t>(std::clamp(y * 255 / (kHeight - 1) - noise, 0, 255));
      px[2] = static_cast<std::uint8_t>(std::clamp(((x + y) * 255 / (kWidth + kHeight - 2)) + noise / 2, 0, 255));
      px[3] = with_transparency && x < 40 && y < 30 ? 0 : 255;
    }
  }
  return pixels;
}

void gif_quantize_large_image_is_pinned() {
  const auto opaque = large_quantize_fixture(false);
  const auto counts = patchy::collect_color_counts(opaque, patchy::gif::kQuantizeAlphaThreshold);
  std::uint64_t total = 0;
  bool sorted = true;
  for (std::size_t index = 0; index < counts.size(); ++index) {
    total += counts[index].count;
    sorted = sorted && (index == 0 || patchy::palette_color_key(counts[index - 1].color) <
                                          patchy::palette_color_key(counts[index].color));
  }
  CHECK(total == 1200U * 1000U);
  CHECK(sorted);
  const auto transparent = large_quantize_fixture(true);
  const auto plain = patchy::indexed_rgba8_quantized(opaque, patchy::gif::kQuantizeAlphaThreshold,
                                                     patchy::QuantizeOptions{256, false, 100});
  const auto diffused = patchy::indexed_rgba8_quantized(opaque, patchy::gif::kQuantizeAlphaThreshold,
                                                        patchy::QuantizeOptions{256, true, 100});
  const auto cut = patchy::indexed_rgba8_quantized(transparent, patchy::gif::kQuantizeAlphaThreshold,
                                                   patchy::QuantizeOptions{64, false, 100});
  constexpr std::uint64_t kPlain = 0x6033bf7cde8fbafcULL;
  constexpr std::uint64_t kDiffused = 0xf2188d6a6c5f58abULL;
  constexpr std::uint64_t kCut = 0xc0ddc88861669fc2ULL;
  if (indexed_digest(plain) != kPlain || indexed_digest(diffused) != kDiffused || indexed_digest(cut) != kCut) {
    std::cout << "large quantize digests: colors " << counts.size() << " plain 0x" << std::hex << indexed_digest(plain)
              << " diffused 0x" << indexed_digest(diffused) << " cut 0x" << indexed_digest(cut) << std::dec << "\n";
  }
  CHECK(indexed_digest(plain) == kPlain);
  CHECK(indexed_digest(diffused) == kDiffused);
  CHECK(indexed_digest(cut) == kCut);
  CHECK(cut.transparent_index >= 0 && cut.indexes[0] == static_cast<std::uint8_t>(cut.transparent_index));
}

void gif_document_write_quantizes_and_round_trips() {
  // RGB document: exact colors fit, so quantization must preserve them; transparency
  // reserves one slot.
  patchy::Document document(16, 8, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(16, 8, patchy::PixelFormat::rgba8());
  const std::array<patchy::RgbColor, 3> colors = {{{10, 200, 50}, {240, 240, 240}, {60, 60, 220}}};
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      auto* px = pixels.pixel(x, y);
      if (x < 2) {
        px[3] = 0;
        continue;
      }
      const auto& color = colors[static_cast<std::size_t>(x % 3)];
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
      px[3] = 255;
    }
  }
  document.add_pixel_layer("Art", std::move(pixels));

  const auto bytes = patchy::gif::write(document);
  const auto decoded = reference_decode_gif(bytes);
  CHECK(decoded.width == 16);
  CHECK(decoded.height == 8);
  CHECK(decoded.transparent_index >= 0);
  // Transparent pixels map to the transparent slot; opaque ones keep their exact color.
  CHECK(decoded.indexes[0] == static_cast<std::uint8_t>(decoded.transparent_index));
  const auto& c5 = decoded.palette[decoded.indexes[5]];
  CHECK(c5.red == colors[5 % 3].red);
  CHECK(c5.green == colors[5 % 3].green);
  CHECK(c5.blue == colors[5 % 3].blue);
}

void gif_animation_encodes_frames_delays_and_loop() {
  // Three frames with different palettes (frame 2 exercises the local color table path),
  // transparency only on frame 3, and distinct delays.
  const std::int32_t width = 9;
  const std::int32_t height = 7;
  const auto frame_indexes = [&](int seed) {
    std::vector<std::uint8_t> indexes;
    for (std::int32_t i = 0; i < width * height; ++i) {
      indexes.push_back(static_cast<std::uint8_t>((i + seed) % 4));
    }
    return indexes;
  };
  std::vector<patchy::gif::GifFrame> frames(3);
  frames[0].palette = {{0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
  frames[0].indexes = frame_indexes(0);
  frames[0].delay_cs = 10;
  frames[1].palette = {{10, 20, 30}, {40, 50, 60}, {70, 80, 90}, {100, 110, 120}, {130, 140, 150}};
  frames[1].indexes = frame_indexes(1);
  frames[1].delay_cs = 4;
  frames[2].palette = {{200, 200, 200}, {150, 150, 150}, {0, 0, 0}, {255, 255, 0}};
  frames[2].indexes = frame_indexes(2);
  frames[2].transparent_index = 2;
  frames[2].delay_cs = 25;

  const auto bytes = patchy::gif::encode_animation(width, height, frames);
  const auto decoded = reference_decode_gif(bytes);
  CHECK(decoded.width == width);
  CHECK(decoded.height == height);
  CHECK(decoded.loop_forever);
  CHECK(decoded.frames.size() == 3);
  // The global table is frame 1's palette; frame 1 carries no local table, later frames do.
  CHECK(!decoded.frames[0].has_local_table);
  CHECK(decoded.frames[1].has_local_table);
  CHECK(decoded.frames[2].has_local_table);
  for (std::size_t frame = 0; frame < frames.size(); ++frame) {
    const auto& expected = frames[frame];
    const auto& actual = decoded.frames[frame];
    CHECK(actual.indexes == expected.indexes);
    CHECK(actual.delay_cs == expected.delay_cs);
    CHECK(actual.disposal == 2);  // restore to background, so each frame displays alone
    CHECK(actual.transparent_index == expected.transparent_index);
    CHECK(actual.palette.size() >= expected.palette.size());
    for (std::size_t i = 0; i < expected.palette.size(); ++i) {
      CHECK(actual.palette[i].red == expected.palette[i].red);
      CHECK(actual.palette[i].green == expected.palette[i].green);
      CHECK(actual.palette[i].blue == expected.palette[i].blue);
    }
  }
  for (std::size_t i = 0; i < frames[0].palette.size(); ++i) {
    CHECK(decoded.palette[i].red == frames[0].palette[i].red);
    CHECK(decoded.palette[i].green == frames[0].palette[i].green);
    CHECK(decoded.palette[i].blue == frames[0].palette[i].blue);
  }
}

void gif_layer_name_delay_token_round_trips() {
  using patchy::gif::format_delay_seconds_token;
  using patchy::gif::parse_layer_name_delay_cs;
  // Accepted trailing tokens.
  CHECK(parse_layer_name_delay_cs("blink 0.25s") == std::uint16_t{25});
  CHECK(parse_layer_name_delay_cs("Frame 1 0.1s") == std::uint16_t{10});
  CHECK(parse_layer_name_delay_cs("1s") == std::uint16_t{100});
  CHECK(parse_layer_name_delay_cs("0s") == std::uint16_t{0});
  CHECK(parse_layer_name_delay_cs(".5s") == std::uint16_t{50});
  CHECK(parse_layer_name_delay_cs("walk cycle 2.s") == std::uint16_t{200});
  CHECK(parse_layer_name_delay_cs("0.045s") == std::uint16_t{5});   // rounds half-up
  CHECK(parse_layer_name_delay_cs("0.044s") == std::uint16_t{4});
  CHECK(parse_layer_name_delay_cs("700s") == std::uint16_t{65535});  // clamps to the u16 wire range
  CHECK(parse_layer_name_delay_cs("999999999999999999999s") == std::uint16_t{65535});
  CHECK(parse_layer_name_delay_cs("stuff 0.4s  ") == std::uint16_t{40});  // trailing spaces trim
  // Rejected names fall back to the dialog default.
  CHECK(!parse_layer_name_delay_cs("blink").has_value());
  CHECK(!parse_layer_name_delay_cs("0.25S").has_value());  // uppercase S is not a token
  CHECK(!parse_layer_name_delay_cs("2.5.1s").has_value());
  CHECK(!parse_layer_name_delay_cs("s").has_value());
  CHECK(!parse_layer_name_delay_cs(".s").has_value());
  CHECK(!parse_layer_name_delay_cs("12 s").has_value());  // the last token holds no digits
  CHECK(!parse_layer_name_delay_cs("0,5s").has_value());
  CHECK(!parse_layer_name_delay_cs("").has_value());
  CHECK(!parse_layer_name_delay_cs("1e2s").has_value());

  CHECK(format_delay_seconds_token(10) == "0.1s");
  CHECK(format_delay_seconds_token(4) == "0.04s");
  CHECK(format_delay_seconds_token(100) == "1s");
  CHECK(format_delay_seconds_token(250) == "2.5s");
  CHECK(format_delay_seconds_token(0) == "0s");
  CHECK(format_delay_seconds_token(65535) == "655.35s");
  // Every wire value formats to a token that parses back to itself.
  for (std::uint32_t cs = 0; cs <= 65535; cs += 7) {
    const auto token = "layer " + format_delay_seconds_token(static_cast<std::uint16_t>(cs));
    CHECK(parse_layer_name_delay_cs(token) == static_cast<std::uint16_t>(cs));
  }

  // Stripping removes exactly the trailing token plus surrounding whitespace; names
  // without a valid token pass through untouched.
  using patchy::gif::strip_layer_name_delay_token;
  CHECK(strip_layer_name_delay_token("blink 0.25s") == "blink");
  CHECK(strip_layer_name_delay_token("Frame 1 0.1s") == "Frame 1");
  CHECK(strip_layer_name_delay_token("stuff 0.4s  ") == "stuff");
  CHECK(strip_layer_name_delay_token("gap  \t 2s") == "gap");
  CHECK(strip_layer_name_delay_token("0.25s") == "");  // a token-only name strips to empty
  CHECK(strip_layer_name_delay_token("blink") == "blink");
  CHECK(strip_layer_name_delay_token("12 s") == "12 s");
  CHECK(strip_layer_name_delay_token("0.25S") == "0.25S");
  CHECK(strip_layer_name_delay_token("") == "");
}

void aseprite_imports_layers_groups_and_palette() {
  // Fixture authored by Aseprite 1.3.17 itself (scratch script; see the fixture comment in
  // NOTICE-THIRD-PARTY.md): Base, group "Props" holding half-opacity Multiply "Star" at
  // (5,6), hidden "Hidden", and "Weird" with the unsupported Exclusion blend.
  std::vector<std::string> notices;
  const auto document = patchy::aseprite::DocumentIo::read_file(
      patchy::test::committed_format_fixture_path("aseprite", "aseprite-layered.aseprite"), &notices);
  CHECK(document.width() == 32);
  CHECK(document.height() == 24);
  CHECK(document.layers().size() == 4);

  const auto& base = document.layers()[0];
  CHECK(base.name() == "Base");
  CHECK(base.pixels().pixel(3, 3)[2] == 200);

  // An RGB-mode file must NOT adopt its palette chunk (Aseprite pads a 256-black legacy
  // palette into RGB files; adopting it dragged documents into an all-black palette mode).
  CHECK(!document.indexed_palette().has_value());

  const auto& group = document.layers()[1];
  CHECK(group.kind() == patchy::LayerKind::Group);
  CHECK(group.name() == "Props");
  // Header flag bit 2 is unset, so the group chunk's opacity byte (0 in this file!) is
  // meaningless and its children must blend directly over the base outside the group.
  CHECK(group.opacity() == 1.0F);
  CHECK(group.blend_mode() == patchy::BlendMode::PassThrough);
  CHECK(group.children().size() == 1);
  const auto& star = group.children()[0];
  CHECK(star.name() == "Star");
  CHECK(star.blend_mode() == patchy::BlendMode::Multiply);
  CHECK(star.bounds().x == 5);
  CHECK(star.bounds().y == 6);
  CHECK(star.opacity() > 0.45F);
  CHECK(star.opacity() < 0.55F);
  CHECK(star.pixels().pixel(0, 0)[0] == 200);

  CHECK(!document.layers()[2].visible());
  CHECK(document.layers()[3].name() == "Weird");
  // Exclusion is a supported blend mode now (July 2026), so no fallback notice appears.
  CHECK(document.layers()[3].blend_mode() == patchy::BlendMode::Exclusion);
  for (const auto& notice : notices) {
    CHECK(notice.find("Weird") == std::string::npos);
  }

  // The composite must show the group's child: Star multiplies red over blue at 50%, so
  // the star area is a dark blue clearly below the base color (this was the group-opacity
  // regression: the group imported at opacity 0 and Star vanished).
  const auto flattened = patchy::flatten_document_rgba8(document);
  const auto* base_px = flattened.pixel(2, 2);
  CHECK(base_px[0] == 10);
  CHECK(base_px[1] == 20);
  CHECK(base_px[2] == 200);
  const auto* star_px = flattened.pixel(7, 8);
  CHECK(star_px[0] <= 10);  // an isolated group's red child here would raise red above 100
  CHECK(star_px[2] < 160);  // multiplied down from 200
  CHECK(star_px[2] > 60);   // but not black: 50% layer opacity keeps half the base
  // The Exclusion layer renders for real: red over blue gives the magenta Aseprite shows.
  const auto* weird_px = flattened.pixel(22, 12);
  CHECK(weird_px[0] == 194);
  CHECK(weird_px[1] == 54);
  CHECK(weird_px[2] == 178);
  const auto reopened = patchy::aseprite::DocumentIo::read(patchy::aseprite::DocumentIo::write(document));
  CHECK(reopened.layers()[1].blend_mode() == patchy::BlendMode::PassThrough);
  CHECK(std::ranges::equal(flattened.data(), patchy::flatten_document_rgba8(reopened).data()));
}

void aseprite_blend_modes_match_aseprite_render() {
  // Fixture authored in Aseprite 1.3.17: base (10,20,200) with six 4x4 (200,40,40) squares
  // using Exclusion / Hue / Color / Addition / Subtract / Divide. The expected values are
  // Aseprite's own flattened render (committed as aseprite-blend-modes-reference.png);
  // the non-separable modes tolerate 1/255 of double-rounding drift.
  const auto document = patchy::aseprite::DocumentIo::read_file(
      patchy::test::committed_format_fixture_path("aseprite", "aseprite-blend-modes.aseprite"));
  CHECK(document.width() == 24);
  CHECK(document.layers().size() == 7);
  const auto flattened = patchy::flatten_document_rgba8(document);

  struct ExpectedSquare {
    patchy::BlendMode mode;
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
    int tolerance;
  };
  const std::array<ExpectedSquare, 6> expected = {{
      {patchy::BlendMode::Exclusion, 194, 54, 178, 0},
      {patchy::BlendMode::Hue, 122, 0, 0, 1},
      {patchy::BlendMode::Color, 122, 0, 0, 1},
      {patchy::BlendMode::LinearDodge, 210, 60, 240, 0},
      {patchy::BlendMode::Subtract, 0, 0, 160, 0},
      {patchy::BlendMode::Divide, 13, 128, 255, 0},
  }};
  for (std::size_t index = 0; index < expected.size(); ++index) {
    const auto& square = expected[index];
    CHECK(document.layers()[index + 1].blend_mode() == square.mode);
    const auto* px = flattened.pixel(static_cast<std::int32_t>(index) * 4 + 2, 2);
    CHECK(std::abs(static_cast<int>(px[0]) - static_cast<int>(square.r)) <= square.tolerance);
    CHECK(std::abs(static_cast<int>(px[1]) - static_cast<int>(square.g)) <= square.tolerance);
    CHECK(std::abs(static_cast<int>(px[2]) - static_cast<int>(square.b)) <= square.tolerance);
  }

  // Writer round trip: every new mode survives Patchy's own .aseprite writer.
  const auto rewritten = patchy::aseprite::DocumentIo::read(patchy::aseprite::DocumentIo::write(document));
  for (std::size_t index = 0; index < expected.size(); ++index) {
    CHECK(rewritten.layers()[index + 1].blend_mode() == expected[index].mode);
  }
}

void psd_round_trips_new_blend_modes() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Base", solid_rgb(4, 4, 10, 20, 200));
  const std::array<patchy::BlendMode, 7> modes = {patchy::BlendMode::Exclusion,   patchy::BlendMode::Hue,
                                                  patchy::BlendMode::Color,       patchy::BlendMode::LinearDodge,
                                                  patchy::BlendMode::Subtract,    patchy::BlendMode::Divide,
                                                  patchy::BlendMode::Dissolve};
  for (const auto mode : modes) {
    auto& layer = document.add_pixel_layer("Layer", solid_rgba(4, 4, 200, 40, 40, 255));
    layer.set_blend_mode(mode);
  }
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto read_back = patchy::psd::DocumentIo::read(bytes, patchy::psd::ReadOptions{true, false, true});
  CHECK(read_back.layers().size() == modes.size() + 1);
  for (std::size_t index = 0; index < modes.size(); ++index) {
    CHECK(read_back.layers()[index + 1].blend_mode() == modes[index]);
  }
}

void aseprite_indexed_transparent_index() {
  const auto document = patchy::aseprite::DocumentIo::read_file(
      patchy::test::committed_format_fixture_path("aseprite", "aseprite-indexed-frames.aseprite"));
  CHECK(document.width() == 16);
  CHECK(document.height() == 12);
  CHECK(document.indexed_palette().has_value());
  CHECK(document.indexed_palette()->colors.size() == 4);
  const auto frames = patchy::animation::animation_frames(document.layers(), false);
  CHECK(frames.size() == 3);
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const auto& group = *frames[i].layer;
    CHECK(group.name() == "Frame " + std::to_string(i + 1) + " 0.1s");
    CHECK(group.kind() == patchy::LayerKind::Group);
    CHECK(group.blend_mode() == patchy::BlendMode::Normal);
    CHECK(group.children().size() == 1);
    const auto& child = group.children().front();
    CHECK(child.name() == "Pixels");
    CHECK(document.find_layer(child.id()) == &child);
    const auto& pixels = child.pixels();
    CHECK(pixels.pixel(0, 0)[3] == 0);  // transparent index
    CHECK(pixels.pixel(1, 0)[0] == 200);
    CHECK(pixels.pixel(8, 0)[2] == 200);
  }
}

void aseprite_rejects_adobe_swatch_ase() {
  const std::vector<std::uint8_t> swatch = {'A', 'S', 'E', 'F', 0, 1, 0, 0};
  bool rejected = false;
  try {
    (void)patchy::aseprite::DocumentIo::read(swatch);
  } catch (const std::exception& error) {
    rejected = std::string(error.what()).find("Adobe swatch") != std::string::npos;
  }
  CHECK(rejected);
  CHECK(!patchy::aseprite::sniff(swatch));
}

namespace {

// Builds small Aseprite files from hand-rolled chunks.
class AseBytes {
 public:
  void u8(std::uint8_t value) { bytes_.push_back(value); }
  void u16(std::uint16_t value) {
    u8(static_cast<std::uint8_t>(value & 0xFFU));
    u8(static_cast<std::uint8_t>(value >> 8U));
  }
  void u32(std::uint32_t value) {
    u16(static_cast<std::uint16_t>(value & 0xFFFFU));
    u16(static_cast<std::uint16_t>(value >> 16U));
  }
  void zeros(std::size_t count) { bytes_.insert(bytes_.end(), count, 0); }
  void append(std::span<const std::uint8_t> data) { bytes_.insert(bytes_.end(), data.begin(), data.end()); }
  void patch_u32(std::size_t offset, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
      bytes_[offset + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
    }
  }
  [[nodiscard]] std::size_t size() const { return bytes_.size(); }
  [[nodiscard]] const std::vector<std::uint8_t>& bytes() const { return bytes_; }

 private:
  std::vector<std::uint8_t> bytes_;
};

// A layer chunk (0x2004) with the given child level.
void append_ase_layer_chunk(AseBytes& out, std::uint16_t child_level, std::uint16_t layer_type,
                            const std::string& name, std::uint32_t tileset = 0) {
  const auto start = out.size();
  out.u32(0);  // size, patched below
  out.u16(0x2004);
  out.u16(1);  // flags: visible
  out.u16(layer_type);
  out.u16(child_level);
  out.u16(0);
  out.u16(0);
  out.u16(0);    // blend mode Normal
  out.u8(255);   // opacity
  out.zeros(3);
  out.u16(static_cast<std::uint16_t>(name.size()));
  for (const auto character : name) {
    out.u8(static_cast<std::uint8_t>(character));
  }
  if (layer_type == 2) out.u32(tileset);
  out.patch_u32(start, static_cast<std::uint32_t>(out.size() - start));
}

void finish_ase_frame(AseBytes& out, std::size_t frame_start, std::uint32_t chunk_count) {
  out.patch_u32(frame_start, static_cast<std::uint32_t>(out.size() - frame_start));
  out.patch_u32(frame_start + 12, chunk_count);
}

std::vector<std::uint8_t> finish_ase_file(AseBytes& out, std::size_t frame_start, std::uint32_t chunk_count) {
  finish_ase_frame(out, frame_start, chunk_count);
  out.patch_u32(0, static_cast<std::uint32_t>(out.size()));
  return out.bytes();
}

std::size_t begin_ase_frame(AseBytes& out, std::uint16_t duration) {
  const auto frame_start = out.size();
  out.u32(0);       // frame bytes, patched
  out.u16(0xF1FA);  // frame magic
  out.u16(0);       // old chunk count
  out.u16(duration);
  out.zeros(2);
  out.u32(0);       // new chunk count, patched
  return frame_start;
}

std::size_t begin_ase_file(AseBytes& out, std::uint16_t frames = 1, std::uint16_t depth = 32) {
  out.u32(0);       // file size, patched at the end
  out.u16(0xA5E0);  // magic
  out.u16(frames);
  out.u16(4);       // width
  out.u16(4);       // height
  out.u16(depth);
  out.u32(1);       // flags: layer opacity valid
  out.u16(75);      // legacy duration
  out.zeros(128 - out.size());
  return begin_ase_frame(out, 100);
}

// Set just index 1. Index 0 is transparent.
void append_ase_palette(AseBytes& out, patchy::RgbColor color) {
  out.u32(32);
  out.u16(0x2019);
  out.u32(2);  // two colors in total
  out.u32(1);  // first index
  out.u32(1);  // last index
  out.zeros(8);
  out.u16(0);
  out.u8(color.red);
  out.u8(color.green);
  out.u8(color.blue);
  out.u8(255);
}

void append_ase_indexed_cel(AseBytes& out, std::uint16_t x, std::uint8_t opacity,
                            std::optional<std::uint16_t> link = std::nullopt) {
  out.u32(link ? 24 : 27);
  out.u16(0x2005);
  out.u16(1);  // image layer inside the source group
  out.u16(x);
  out.u16(1);
  out.u8(opacity);
  out.u16(link ? 1 : 0);
  out.zeros(7);
  if (link) {
    out.u16(*link);
  } else {
    out.u16(1);  // width
    out.u16(1);  // height
    out.u8(1);   // palette index
  }
}

std::vector<std::uint8_t> compress_ase_bytes(std::span<const std::uint8_t> data) {
  const auto size = static_cast<mz_ulong>(data.size());
  auto bound = mz_compressBound(size);
  std::vector<std::uint8_t> compressed(bound);
  CHECK(mz_compress(compressed.data(), &bound, data.data(), size) == MZ_OK);
  compressed.resize(bound);
  return compressed;
}

void append_ase_test_tileset(AseBytes& out, std::uint32_t flags, bool indexed = false) {
  const auto start = out.size();
  out.u32(0);
  out.u16(0x2023);
  out.u32(11);
  out.u32(flags);
  out.u32(2);
  out.u16(2);
  out.u16(2);
  out.u16(72);  // display base, independent of the tile IDs stored in the map
  out.zeros(14);
  out.u16(0);
  if ((flags & 1U) != 0) { out.u32(9); out.u32(3); }
  if ((flags & 2U) != 0) {
    const std::array<std::uint8_t, 16> gray{1,255,2,255,3,255,4,255,10,255,20,255,30,255,40,255};
    const std::array<std::uint8_t, 8> indices{0,0,0,0,1,0,0,1};
    const auto compressed = indexed ? compress_ase_bytes(indices) : compress_ase_bytes(gray);
    out.u32(static_cast<std::uint32_t>(compressed.size()));
    out.append(compressed);
  }
  out.patch_u32(start, static_cast<std::uint32_t>(out.size() - start));
}

void append_ase_test_tilemap(AseBytes& out, std::span<const std::uint8_t> words) {
  const auto start = out.size();
  out.u32(0);
  out.u16(0x2005);
  out.u16(1);       // layer inside the group
  out.u16(0xffff);  // x = -1
  out.u16(2);
  out.u8(128);
  out.u16(3);
  out.zeros(7);
  out.u16(static_cast<std::uint16_t>(words.size()));
  out.u16(1);
  out.u16(8);
  out.u32(0x1f);
  out.u32(0x20);
  out.u32(0x40);
  out.u32(0x80);
  out.zeros(10);
  out.append(compress_ase_bytes(words));
  out.patch_u32(start, static_cast<std::uint32_t>(out.size() - start));
}

}  // namespace

void aseprite_tilemaps_render_flips_bounds_and_linked_cels() {
  AseBytes out;
  const auto first = begin_ase_file(out, 2, 16);
  append_ase_layer_chunk(out, 0, 1, "Group");
  append_ase_layer_chunk(out, 1, 2, "Map", 11);
  const std::array<std::uint8_t, 6> map{1, 0x21, 0x41, 0x81, 0xa1, 0};
  append_ase_test_tilemap(out, map);
  append_ase_test_tileset(out, 6);  // embedded tiles follow their layer/cel in the file
  finish_ase_frame(out, first, 4);
  const auto second = begin_ase_frame(out, 64);
  append_ase_indexed_cel(out, 3, 255, std::uint16_t{0});
  std::vector<std::string> notes;
  bool partial = false;
  const auto doc = patchy::aseprite::DocumentIo::read(finish_ase_file(out, second, 1), &notes, &partial);
  CHECK(partial && !notes.empty());
  const auto& original = doc.layers().at(1).children().at(0).children().at(0);
  const auto& linked = doc.layers().at(0).children().at(0).children().at(0);
  CHECK(original.bounds().x == -1 && original.bounds().y == 2);
  CHECK(linked.bounds().x == 3 && linked.bounds().y == 1);
  CHECK(original.opacity() > 0.50F && original.opacity() < 0.51F && linked.opacity() == 1.0F);
  const auto& pix = original.pixels();
  CHECK(pix.width() == 12 && pix.height() == 2);
  const std::array<std::uint8_t, 12> top{10,20,20,10,30,40,10,30,30,10,0,0};
  const std::array<std::uint8_t, 12> bottom{30,40,40,30,10,20,20,40,40,20,0,0};
  for (int x = 0; x < pix.width(); ++x) {
    CHECK(pix.pixel(x, 0)[0] == top[x] && pix.pixel(x, 1)[0] == bottom[x]);
    CHECK(pix.pixel(x, 1)[3] == (x < 10 ? 255 : 0));
    CHECK(linked.pixels().pixel(x, 1)[0] == bottom[x]);
  }
}

void aseprite_native_blends_keep_editable_cels_and_psd_save_choices() {
  using namespace patchy;
  Document authored(1, 1, PixelFormat::rgba8());
  authored.add_pixel_layer("Base", solid_rgba(1, 1, 52, 30, 84, 106));
  authored.add_pixel_layer("Paint", solid_rgba(1, 1, 12, 19, 195, 46)).set_blend_mode(BlendMode::Multiply);
  const auto rgba = [](const Document& document) {
    const auto pixels = flatten_document_rgba8(document);
    std::array<std::uint8_t, 4> value{};
    std::copy_n(pixels.pixel(0, 0), 4, value.begin());
    return value;
  };
  const auto before = rgba(authored);
  const auto standard = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(authored));
  CHECK(rgba(standard) == before);
  CHECK(standard.layers().back().blend_mode() == BlendMode::Multiply);
  auto native = aseprite::DocumentIo::read(aseprite::DocumentIo::write(authored));
  // Independent reference values from two original RGBA cels across the
  // corresponding published Multiply and Normal frame PNGs.
  const std::array<std::uint8_t, 4> multiply{37, 25, 102, 133};
  const std::array<std::uint8_t, 4> normal{39, 27, 122, 133};
  CHECK(rgba(native) == multiply);
  CHECK(before != multiply);
  native.layers().back().set_blend_mode(BlendMode::Normal);
  CHECK(rgba(native) == normal);
  native.layers().back().set_blend_mode(BlendMode::Multiply);
  CHECK(rgba(aseprite::DocumentIo::read(aseprite::DocumentIo::write(native))) == multiply);
  const auto candidates = find_unsupported_blend_modes(native, LayeredSaveFormat::Photoshop);
  CHECK(candidates.layer_names.size() == 1 && candidates.layer_names[0] == "Paint");
  const auto editable = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(native));
  CHECK(editable.layers().size() == 2 && editable.layers().back().blend_mode() == BlendMode::Multiply);
  CHECK(std::ranges::equal(editable.layers().back().pixels().data(), std::as_const(native).layers().back().pixels().data()));
  auto preserved = native;
  CHECK(bake_unsupported_blend_modes(preserved, LayeredSaveFormat::Photoshop).baked == 1);
  const auto kept = psd::DocumentIo::read(psd::DocumentIo::write_layered_rgb8(preserved));
  const auto result = rgba(kept);
  for (std::size_t i = 0; i < 4; ++i) CHECK(std::abs(int(result[i]) - int(multiply[i])) <= 1);
  CHECK(rgba(native) == multiply);
  native.layers().back().set_blend_mode(BlendMode::Normal);
  native.layers().back().set_pixels(solid_rgba(1, 1, 25, 50, 75, 255));
  CHECK(find_unsupported_blend_modes(native, LayeredSaveFormat::Photoshop).empty());
}

void aseprite_tilemaps_handle_legacy_empty_and_external_tilesets() {
  const auto fixture = [](std::uint32_t flags) {
    AseBytes out;
    const auto start = begin_ase_file(out, 1, 16);
    append_ase_layer_chunk(out, 0, 1, "Group");
    append_ase_layer_chunk(out, 1, 2, "Map", 11);
    append_ase_test_tileset(out, flags);
    const std::array<std::uint8_t, 2> map{0, 255};
    append_ase_test_tilemap(out, map);
    return finish_ase_file(out, start, 4);
  };
  bool partial = false;
  const auto doc = patchy::aseprite::DocumentIo::read(fixture(2), nullptr, &partial);
  CHECK(partial);  // ordinary Save must protect a single-frame tilemap too
  const auto& pixels = doc.layers().at(0).children().at(0).pixels();
  CHECK(pixels.pixel(0, 0)[0] == 1 && pixels.pixel(0, 0)[3] == 255);
  CHECK(pixels.pixel(2, 0)[3] == 0);
  std::vector<std::string> notes;
  const auto external = patchy::aseprite::DocumentIo::read(fixture(1), &notes, &partial);
  CHECK(partial && external.layers().at(0).children().empty());
  CHECK(notes.size() == 1 && notes[0].find("unavailable tilesets") != std::string::npos);
}

void aseprite_tilemaps_apply_current_frame_palette_to_links() {
  AseBytes out;
  const auto first = begin_ase_file(out, 2, 8);
  append_ase_layer_chunk(out, 0, 1, "Group");
  append_ase_layer_chunk(out, 1, 2, "Map", 11);
  append_ase_palette(out, {255, 0, 0});
  append_ase_test_tileset(out, 6, true);
  append_ase_test_tilemap(out, std::array<std::uint8_t, 1>{1});
  finish_ase_frame(out, first, 5);
  const auto second = begin_ase_frame(out, 42);
  append_ase_palette(out, {0, 0, 255});
  append_ase_indexed_cel(out, 2, 255, std::uint16_t{0});
  const auto doc = patchy::aseprite::DocumentIo::read(finish_ase_file(out, second, 2));
  CHECK(!doc.indexed_palette());
  const auto& linked = doc.layers().at(0).children().at(0).children().at(0).pixels();
  const auto& original = doc.layers().at(1).children().at(0).children().at(0).pixels();
  CHECK(original.pixel(0, 0)[0] == 255 && original.pixel(0, 0)[2] == 0);
  CHECK(linked.pixel(0, 0)[0] == 0 && linked.pixel(0, 0)[2] == 255);
  CHECK(original.pixel(1, 0)[3] == 0 && linked.pixel(1, 0)[3] == 0);
}

void aseprite_animation_plays_linked_cels_with_frame_palette_and_timing() {
  AseBytes out;
  const auto first = begin_ase_file(out, 4, 8);
  append_ase_layer_chunk(out, 0, 1, "Character");
  append_ase_layer_chunk(out, 1, 0, "Face");
  append_ase_palette(out, {255, 0, 0});
  append_ase_indexed_cel(out, 0, 255);
  finish_ase_frame(out, first, 4);
  const auto second = begin_ase_frame(out, 17);
  append_ase_indexed_cel(out, 1, 128, std::uint16_t{0});
  append_ase_palette(out, {0, 0, 255});
  finish_ase_frame(out, second, 2);
  const auto third = begin_ase_frame(out, 0);  // uses the legacy header speed
  append_ase_indexed_cel(out, 2, 64, std::uint16_t{1});
  finish_ase_frame(out, third, 1);
  const auto fourth = begin_ase_frame(out, 250);  // no cel in this frame

  const auto document = patchy::aseprite::DocumentIo::read(finish_ase_file(out, fourth, 0));
  CHECK(!document.indexed_palette().has_value());
  const auto frames = patchy::animation::animation_frames(document.layers(), false);
  CHECK(frames.size() == 4);
  const std::array<std::string_view, 4> names{"Frame 1 0.1s", "Frame 2 0.017s", "Frame 3 0.075s", "Frame 4 0.25s"};
  const std::array<std::uint8_t, 4> alpha{255, 128, 64, 0};
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const auto& group = *frames[i].layer;
    CHECK(group.name() == names[i]);
    if (i < 3) {
      CHECK(group.children().size() == 1);
      const auto& character = group.children().front();
      CHECK(character.name() == "Character");
      CHECK(character.children().size() == 1);
      CHECK(character.children().front().name() == "Face");
    }
    patchy::Document frame(document.width(), document.height(), document.format());
    frame.layers() = patchy::animation::animation_frame_stack(document.layers(), frames[i]);
    const auto pixels = patchy::flatten_document_rgba8(frame);
    for (int x = 0; x < document.width(); ++x) {
      const auto* pixel = pixels.pixel(x, 1);
      if (x == static_cast<int>(i) && i < 3) {
        CHECK(pixel[0] == (i == 0 ? 255 : 0));
        CHECK(pixel[2] == (i == 0 ? 0 : 255));
        CHECK(pixel[3] == alpha[i]);
      } else {
        CHECK(pixel[3] == 0);
      }
    }
  }
}

void aseprite_animation_forward_link_obeys_cel_z_index() {
  AseBytes out;
  const auto first = begin_ase_file(out, 2, 32);
  append_ase_layer_chunk(out, 0, 0, "Red");
  append_ase_layer_chunk(out, 0, 0, "Blue");
  const auto cel = [&](std::uint16_t layer, std::uint16_t z, std::optional<patchy::RgbColor> color) {
    out.u32(color ? 30U : 24U);
    out.u16(0x2005);
    out.u16(layer);
    out.zeros(4);  // origin
    out.u8(255);
    out.u16(color ? std::uint16_t{0} : std::uint16_t{1});  // raw or linked
    out.u16(z);
    out.zeros(5);
    if (color) {
      out.u16(1);
      out.u16(1);
      out.u8(color->red);
      out.u8(color->green);
      out.u8(color->blue);
      out.u8(255);
    } else {
      out.u16(1);  // link to the second frame on the same layer
    }
  };
  const patchy::RgbColor blue{0, 0, 255};
  cel(0, 1, std::nullopt);  // tied at order 1 with Blue, positive z puts Red above it
  cel(1, 0, blue);
  finish_ase_frame(out, first, 4);
  const auto second = begin_ase_frame(out, 100);
  cel(0, 0, patchy::RgbColor{255, 0, 0});
  cel(1, 0, blue);

  const auto doc = patchy::aseprite::DocumentIo::read(finish_ase_file(out, second, 2));
  const auto frames = patchy::animation::animation_frames(doc.layers(), false);
  CHECK(frames.size() == 2);
  for (std::size_t i = 0; i < frames.size(); ++i) {
    patchy::Document frame(doc.width(), doc.height(), doc.format());
    frame.layers() = patchy::animation::animation_frame_stack(doc.layers(), frames[i]);
    const auto pixels = patchy::flatten_document_rgba8(frame);
    const auto* top = pixels.pixel(0, 0);
    CHECK(top[0] == (i == 0 ? 255 : 0));
    CHECK(top[2] == (i == 0 ? 0 : 255));
    CHECK(top[3] == 255);
  }
}

void aseprite_animation_rejects_damaged_later_frames() {
  AseBytes out;
  const auto first = begin_ase_file(out, 2, 8);
  append_ase_layer_chunk(out, 0, 1, "Character");
  append_ase_layer_chunk(out, 1, 0, "Face");
  append_ase_palette(out, {255, 0, 0});
  append_ase_indexed_cel(out, 0, 255);
  finish_ase_frame(out, first, 4);
  const auto second = begin_ase_frame(out, 50);
  append_ase_indexed_cel(out, 1, 255, std::uint16_t{1});  // links to itself
  const auto rejected = [](const std::vector<std::uint8_t>& bytes) {
    try {
      (void)patchy::aseprite::DocumentIo::read(bytes);
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };
  auto bytes = finish_ase_file(out, second, 1);
  CHECK(rejected(bytes));
  bytes[bytes.size() - 2] = 0;  // valid link to the first frame
  CHECK(!rejected(bytes));
  --bytes[second];  // last byte of the link lies outside the declared frame
  CHECK(rejected(bytes));
  bytes.resize(second);  // missing frame header
  CHECK(rejected(bytes));
}

void aseprite_out_of_range_child_level_lands_at_root() {
  // Two image layers claiming child level 1 with no group open. The reader used to grow
  // its parent stack with null slots for the first and dereference one for the second.
  AseBytes out;
  const auto frame_start = begin_ase_file(out);
  append_ase_layer_chunk(out, 1, 0, "orphan-a");
  append_ase_layer_chunk(out, 1, 0, "orphan-b");
  const auto bytes = finish_ase_file(out, frame_start, 2);
  const auto document = patchy::aseprite::DocumentIo::read(bytes);
  CHECK(document.layers().size() == 2);
  CHECK(document.layers()[0].name() == "orphan-a");
  CHECK(document.layers()[1].name() == "orphan-b");

  // A group at the root followed by a layer that skips a level and one that claims level
  // 1: the skipped level lands at the root and closes the group (the root push_back may
  // have moved it), so the third layer is a root layer too instead of a write through a
  // stale group pointer.
  AseBytes nested;
  const auto nested_start = begin_ase_file(nested);
  append_ase_layer_chunk(nested, 0, 1, "group");
  append_ase_layer_chunk(nested, 2, 0, "skips-a-level");
  append_ase_layer_chunk(nested, 1, 0, "child");
  const auto nested_bytes = finish_ase_file(nested, nested_start, 3);
  const auto nested_document = patchy::aseprite::DocumentIo::read(nested_bytes);
  CHECK(nested_document.layers().size() == 3);
  CHECK(nested_document.layers()[0].name() == "group");
  CHECK(nested_document.layers()[0].children().empty());
  CHECK(nested_document.layers()[1].name() == "skips-a-level");
  CHECK(nested_document.layers()[1].kind() == patchy::LayerKind::Pixel);
  CHECK(nested_document.layers()[2].name() == "child");
}

void aseprite_rejects_cel_chunk_shorter_than_its_header() {
  // A compressed cel whose chunk size (10) ends before its fixed fields: the reader used to
  // compute a wrapped negative payload size and hand inflate the rest of the file.
  AseBytes out;
  const auto frame_start = begin_ase_file(out);
  append_ase_layer_chunk(out, 0, 0, "layer");
  const auto cel_start = out.size();
  out.u32(10);      // declared chunk size, shorter than the 26-byte cel header
  out.u16(0x2005);  // cel chunk
  out.u16(0);       // layer index
  out.u16(0);       // x
  out.u16(0);       // y
  out.u8(255);      // opacity
  out.u16(2);       // compressed image cel
  out.zeros(7);
  out.u16(2);       // width
  out.u16(2);       // height
  out.zeros(16);    // "compressed" payload
  (void)cel_start;
  const auto bytes = finish_ase_file(out, frame_start, 2);
  bool threw = false;
  try {
    (void)patchy::aseprite::DocumentIo::read(bytes);
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);
}

void aseprite_write_read_round_trips_layers_and_palette() {
  patchy::Document document(20, 20, patchy::PixelFormat::rgba8());
  const auto profile = patchy::create_rgb_matrix_profile({"Test RGB profile"});
  CHECK(!profile.empty());
  document.color_state().embedded_icc_profile = profile;
  document.add_pixel_layer("Backdrop", solid_rgba_square(20, 30, 60, 90, 255));
  patchy::set_layer_locks_position(document.layers().front(), true);
  // add_pixel_layer requires full-canvas dimensions; shrink via a hand-built layer.
  {
    patchy::Layer sprite_layer(document.allocate_layer_id(), "Sprite", solid_rgba_square(6, 220, 50, 40, 255));
    sprite_layer.set_bounds(patchy::Rect{7, 3, 6, 6});
    sprite_layer.set_blend_mode(patchy::BlendMode::Multiply);
    sprite_layer.set_opacity(0.5F);
    patchy::set_layer_locks_all(sprite_layer, true);
    document.add_layer(std::move(sprite_layer));
  }
  {
    patchy::Layer group(document.allocate_layer_id(), "Bits", patchy::LayerKind::Group);
    patchy::Layer child(document.allocate_layer_id(), "Dot", solid_rgba_square(2, 10, 250, 10, 255));
    child.set_bounds(patchy::Rect{1, 1, 2, 2});
    child.set_visible(false);
    group.add_child(std::move(child));
    document.add_layer(std::move(group));
  }

  const auto bytes = patchy::aseprite::DocumentIo::write(document);
  CHECK(patchy::aseprite::sniff(bytes));
  const auto read_back = patchy::aseprite::DocumentIo::read(bytes);
  CHECK(read_back.width() == 20);
  CHECK(read_back.height() == 20);
  CHECK(read_back.layers().size() == 3);
  CHECK(read_back.layers()[0].name() == "Backdrop");
  CHECK(read_back.color_state().embedded_icc_profile == profile);
  CHECK(patchy::layer_locks_position(read_back.layers()[0]));
  CHECK(!patchy::layer_locks_all(read_back.layers()[0]));
  CHECK(patchy::layer_locks_all(read_back.layers()[1]));
  CHECK(read_back.layers()[1].name() == "Sprite");
  CHECK(read_back.layers()[1].blend_mode() == patchy::BlendMode::Multiply);
  CHECK(read_back.layers()[1].bounds().x == 7);
  CHECK(read_back.layers()[1].bounds().y == 3);
  CHECK(read_back.layers()[1].opacity() > 0.45F);
  CHECK(read_back.layers()[1].opacity() < 0.55F);
  CHECK(read_back.layers()[2].kind() == patchy::LayerKind::Group);
  CHECK(read_back.layers()[2].children().size() == 1);
  CHECK(!read_back.layers()[2].children()[0].visible());
  CHECK(read_back.layers()[1].pixels().pixel(2, 2)[0] == 220);
  CHECK(patchy::layer_group_expanded(read_back.layers()[2]));

  // Issue 179: a closed folder writes Aseprite's "displayed collapsed" layer flag (32).
  {
    auto folded = document;
    patchy::set_layer_group_expanded(folded.layers()[2], false);
    const auto folded_read = patchy::aseprite::DocumentIo::read(patchy::aseprite::DocumentIo::write(folded));
    CHECK(folded_read.layers()[2].kind() == patchy::LayerKind::Group);
    CHECK(!patchy::layer_group_expanded(folded_read.layers()[2]));
  }

  // Palette-mode documents round trip as indexed with the document palette.
  patchy::Document indexed_doc(8, 4, patchy::PixelFormat::rgb8());
  const auto* preset = patchy::find_builtin_palette_preset("gameboy");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  indexed_doc.palette_editing() = editing;
  patchy::PixelBuffer pixels(8, 4, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 4; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      const auto& color = preset->colors[static_cast<std::size_t>(x % 4)];
      auto* px = pixels.pixel(x, y);
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
    }
  }
  indexed_doc.add_pixel_layer("Pixels", std::move(pixels));
  const auto indexed_bytes = patchy::aseprite::DocumentIo::write(indexed_doc);
  const auto indexed_back = patchy::aseprite::DocumentIo::read(indexed_bytes);
  CHECK(indexed_back.indexed_palette().has_value());
  for (std::int32_t x = 0; x < 8; ++x) {
    const auto& expected = preset->colors[static_cast<std::size_t>(x % 4)];
    const auto* px = indexed_back.layers().front().pixels().pixel(x, 1);
    CHECK(px[0] == expected.red);
    CHECK(px[1] == expected.green);
    CHECK(px[2] == expected.blue);
  }

  // Written to disk for the Aseprite CLI verification pass (Aseprite must open it).
  std::filesystem::create_directories("test-artifacts");
  patchy::aseprite::DocumentIo::write_file(document, "test-artifacts/aseprite_written.aseprite");
  patchy::aseprite::DocumentIo::write_file(indexed_doc, "test-artifacts/aseprite_written_indexed.aseprite");
}

void pcx_reads_8bit_indexed_and_24bit_rle() {
  const std::array<const char*, 3> names = {"pillow-rgb24.pcx", "pillow-indexed.pcx", "pillow-rgb24-odd.pcx"};
  for (const auto* name : names) {
    const auto path = patchy::test::committed_format_fixture_path("pcx", name);
    CHECK(std::filesystem::exists(path));
    const auto document = patchy::pcx::DocumentIo::read_file(path);
    CHECK(document.width() >= 47);
    CHECK(document.height() >= 31);
    const auto& pixels = document.layers().front().pixels();
    const auto* red = pixels.pixel(5, 5);
    CHECK(red[0] > 150);
    CHECK(red[1] < 100);
    const auto* background = pixels.pixel(40, 5);
    CHECK(background[2] > background[0]);
  }
  const auto indexed =
      patchy::pcx::DocumentIo::read_file(patchy::test::committed_format_fixture_path("pcx", "pillow-indexed.pcx"));
  CHECK(indexed.indexed_palette().has_value());
}

void pcx_write_read_round_trips() {
  // RGB path.
  patchy::Document document(21, 9, patchy::PixelFormat::rgb8());
  patchy::PixelBuffer pixels(21, 9, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 9; ++y) {
    for (std::int32_t x = 0; x < 21; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>(x * 12);
      px[1] = static_cast<std::uint8_t>(y * 28);
      px[2] = static_cast<std::uint8_t>(200 - x * 3);
    }
  }
  document.add_pixel_layer("Art", pixels);
  const auto bytes = patchy::pcx::DocumentIo::write(document);
  CHECK(patchy::pcx::DocumentIo::can_read(bytes));
  const auto read_back = patchy::pcx::DocumentIo::read(bytes);
  CHECK(read_back.width() == 21);
  CHECK(read_back.height() == 9);
  for (std::int32_t y = 0; y < 9; ++y) {
    for (std::int32_t x = 0; x < 21; ++x) {
      const auto* expected = pixels.pixel(x, y);
      const auto* actual = read_back.layers().front().pixels().pixel(x, y);
      CHECK(actual[0] == expected[0]);
      CHECK(actual[1] == expected[1]);
      CHECK(actual[2] == expected[2]);
    }
  }

  // Palette-mode path: indexed PCX with the document palette at EOF.
  patchy::Document indexed_doc(8, 4, patchy::PixelFormat::rgb8());
  const auto* preset = patchy::find_builtin_palette_preset("gameboy");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  indexed_doc.palette_editing() = editing;
  patchy::PixelBuffer indexed_pixels(8, 4, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 4; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      const auto& color = preset->colors[static_cast<std::size_t>(x % 4)];
      auto* px = indexed_pixels.pixel(x, y);
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
    }
  }
  indexed_doc.add_pixel_layer("Pixels", std::move(indexed_pixels));
  const auto indexed_bytes = patchy::pcx::DocumentIo::write(indexed_doc);
  const auto indexed_back = patchy::pcx::DocumentIo::read(indexed_bytes);
  CHECK(indexed_back.indexed_palette().has_value());
  for (std::int32_t x = 0; x < 8; ++x) {
    const auto& expected = preset->colors[static_cast<std::size_t>(x % 4)];
    const auto* px = indexed_back.layers().front().pixels().pixel(x, 2);
    CHECK(px[0] == expected.red);
    CHECK(px[1] == expected.green);
    CHECK(px[2] == expected.blue);
  }
  // Written to disk for the Pillow verification pass.
  std::filesystem::create_directories("test-artifacts");
  patchy::pcx::DocumentIo::write_file(document, "test-artifacts/pcx_written_rgb.pcx");
  patchy::pcx::DocumentIo::write_file(indexed_doc, "test-artifacts/pcx_written_indexed.pcx");
}

// Synthesizes a 4-plane ILBM byte-by-byte: 8x2, EHB off, ByteRun1 off (BODY raw),
// masking 2 (transparent color 3).
[[nodiscard]] std::vector<std::uint8_t> synthesize_ilbm_fixture() {
  patchy::psd::BigEndianWriter form;
  const auto put_id = [&form](const char* id) {
    for (int i = 0; i < 4; ++i) {
      form.write_u8(static_cast<std::uint8_t>(id[i]));
    }
  };
  put_id("FORM");
  form.write_u32(0);  // patched at the end
  put_id("ILBM");
  put_id("BMHD");
  form.write_u32(20);
  form.write_u16(8);
  form.write_u16(2);
  form.write_u16(0);
  form.write_u16(0);
  form.write_u8(4);   // planes
  form.write_u8(2);   // masking: transparent color
  form.write_u8(0);   // uncompressed
  form.write_u8(0);
  form.write_u16(3);  // transparent color
  form.write_u8(1);
  form.write_u8(1);
  form.write_u16(8);
  form.write_u16(2);
  put_id("CMAP");
  form.write_u32(16 * 3);
  for (int i = 0; i < 16; ++i) {
    form.write_u8(static_cast<std::uint8_t>(i * 16));
    form.write_u8(static_cast<std::uint8_t>(255 - i * 16));
    form.write_u8(static_cast<std::uint8_t>(i * 8));
  }
  put_id("BODY");
  // 2 rows x 4 planes x 2 bytes (8px word-aligned row). Row pixels: indexes 0..7 then 8..15.
  form.write_u32(2 * 4 * 2);
  const auto write_plane_rows = [&form](std::uint8_t base) {
    for (std::uint8_t plane = 0; plane < 4; ++plane) {
      std::uint8_t byte = 0;
      for (int x = 0; x < 8; ++x) {
        const auto index = static_cast<std::uint8_t>(base + x);
        byte = static_cast<std::uint8_t>(byte << 1U);
        byte |= (index >> plane) & 1U;
      }
      form.write_u8(byte);
      form.write_u8(0);  // word padding
    }
  };
  write_plane_rows(0);
  write_plane_rows(8);
  auto bytes = form.bytes();
  const auto form_size = static_cast<std::uint32_t>(bytes.size() - 8U);
  bytes[4] = static_cast<std::uint8_t>((form_size >> 24U) & 0xffU);
  bytes[5] = static_cast<std::uint8_t>((form_size >> 16U) & 0xffU);
  bytes[6] = static_cast<std::uint8_t>((form_size >> 8U) & 0xffU);
  bytes[7] = static_cast<std::uint8_t>(form_size & 0xffU);
  return bytes;
}

void ilbm_reads_planar_masked_body() {
  const auto bytes = synthesize_ilbm_fixture();
  CHECK(patchy::ilbm::DocumentIo::can_read(bytes));
  const auto document = patchy::ilbm::DocumentIo::read(bytes);
  CHECK(document.width() == 8);
  CHECK(document.height() == 2);
  CHECK(document.indexed_palette().has_value());
  CHECK(document.indexed_palette()->colors.size() == 16);
  const auto& pixels = document.layers().front().pixels();
  // Row 0 holds indexes 0..7: pixel x has color (16x, 255-16x, 8x); index 3 is transparent.
  CHECK(pixels.pixel(2, 0)[0] == 32);
  CHECK(pixels.pixel(2, 0)[1] == 255 - 32);
  CHECK(pixels.pixel(2, 0)[3] == 255);
  CHECK(pixels.pixel(3, 0)[3] == 0);  // transparent color
  CHECK(pixels.pixel(4, 1)[0] == 192);  // row 1 starts at index 8 -> x=4 is index 12
}

void ilbm_rejects_ham_with_message() {
  auto bytes = synthesize_ilbm_fixture();
  // Splice a CAMG chunk with the HAM bit right after the form type by rebuilding: simplest
  // is to flip masking? No — append CAMG before BODY is complex; instead patch a HAM CAMG
  // into a copy by replacing the CMAP id with CAMG (still parsed before BODY).
  // Cleaner: build a minimal HAM file.
  patchy::psd::BigEndianWriter form;
  const auto put_id = [&form](const char* id) {
    for (int i = 0; i < 4; ++i) {
      form.write_u8(static_cast<std::uint8_t>(id[i]));
    }
  };
  put_id("FORM");
  form.write_u32(0);
  put_id("ILBM");
  put_id("BMHD");
  form.write_u32(20);
  form.write_u16(4);
  form.write_u16(1);
  form.write_u16(0);
  form.write_u16(0);
  form.write_u8(6);
  form.write_u8(0);
  form.write_u8(0);
  form.write_u8(0);
  form.write_u16(0);
  form.write_u8(1);
  form.write_u8(1);
  form.write_u16(4);
  form.write_u16(1);
  put_id("CAMG");
  form.write_u32(4);
  form.write_u32(0x800);  // HAM
  put_id("CMAP");
  form.write_u32(3);
  form.write_u8(0);
  form.write_u8(0);
  form.write_u8(0);
  form.write_u8(0);  // pad
  put_id("BODY");
  form.write_u32(6 * 2);
  for (int i = 0; i < 12; ++i) {
    form.write_u8(0);
  }
  auto ham_bytes = form.bytes();
  const auto form_size = static_cast<std::uint32_t>(ham_bytes.size() - 8U);
  ham_bytes[7] = static_cast<std::uint8_t>(form_size & 0xffU);
  ham_bytes[6] = static_cast<std::uint8_t>((form_size >> 8U) & 0xffU);
  bool rejected = false;
  try {
    (void)patchy::ilbm::DocumentIo::read(ham_bytes);
  } catch (const std::exception& error) {
    rejected = std::string(error.what()).find("HAM") != std::string::npos;
  }
  CHECK(rejected);
}

void ilbm_write_read_round_trips_indexed() {
  patchy::Document document(19, 7, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(19, 7, patchy::PixelFormat::rgba8());
  const std::array<patchy::RgbColor, 5> colors = {
      {{0, 0, 0}, {255, 255, 255}, {200, 30, 40}, {40, 60, 200}, {30, 180, 40}}};
  for (std::int32_t y = 0; y < 7; ++y) {
    for (std::int32_t x = 0; x < 19; ++x) {
      auto* px = pixels.pixel(x, y);
      if (x == 0 && y == 0) {
        px[3] = 0;  // one transparent pixel -> masking type 2
        continue;
      }
      const auto& color = colors[static_cast<std::size_t>((x + y) % colors.size())];
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
      px[3] = 255;
    }
  }
  document.add_pixel_layer("Art", pixels);
  const auto bytes = patchy::ilbm::DocumentIo::write(document);
  CHECK(patchy::ilbm::DocumentIo::can_read(bytes));
  const auto read_back = patchy::ilbm::DocumentIo::read(bytes);
  CHECK(read_back.width() == 19);
  CHECK(read_back.height() == 7);
  const auto& round = read_back.layers().front().pixels();
  CHECK(round.pixel(0, 0)[3] == 0);
  for (std::int32_t y = 0; y < 7; ++y) {
    for (std::int32_t x = 0; x < 19; ++x) {
      if (x == 0 && y == 0) {
        continue;
      }
      const auto& expected = colors[static_cast<std::size_t>((x + y) % colors.size())];
      const auto* actual = round.pixel(x, y);
      CHECK(actual[0] == expected.red);
      CHECK(actual[1] == expected.green);
      CHECK(actual[2] == expected.blue);
    }
  }
  std::filesystem::create_directories("test-artifacts");
  patchy::ilbm::DocumentIo::write_file(document, "test-artifacts/ilbm_written.lbm");
}

void webp_animation_lossless_timing_loops_and_limits() {
  patchy::PixelBuffer first(16, 12, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer second(16, 12, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 12; ++y) for (int x = 0; x < 16; ++x) {
    auto* a = first.pixel(x, y); auto* b = second.pixel(x, y);
    a[0] = static_cast<std::uint8_t>(x * 13); a[1] = 60; a[2] = 170; a[3] = 127;
    b[0] = 240; b[1] = static_cast<std::uint8_t>(y * 17); b[2] = 20; b[3] = 255;
  }
  for (const auto loops : {0, 1, 3, 65535}) {
    patchy::webp::AnimationEncoder encoder(16, 12, static_cast<std::uint16_t>(loops), 75, true);
    encoder.add(first, 33); encoder.add(second, 67); encoder.add(first, 101);
    const auto bytes = encoder.finish();
    int count = 0;
    const std::array<unsigned, 3> durations{33, 67, 101};
    CHECK(patchy::webp::decode_animation(bytes, 1024 * 1024, [&](const auto& info) {
      CHECK(info.width == 16); CHECK(info.height == 12); CHECK(info.loop_count == loops);
      CHECK(info.frame_count == 3);
    }, [&](patchy::PixelBuffer pixels, unsigned duration) {
      CHECK(duration == durations[static_cast<std::size_t>(count)]);
      const auto& expected = count == 1 ? second : first;
      CHECK(std::equal(pixels.data().begin(), pixels.data().end(), expected.data().begin()));
      ++count;
    }));
    CHECK(count == 3);
    bool threw = false;
    try { patchy::webp::decode_animation(bytes, 10, [](const auto&) {}, [](auto, auto) {}); }
    catch (const std::exception&) { threw = true; }
    CHECK(threw);
    auto truncated = bytes; truncated.resize(bytes.size() / 2);
    threw = false;
    try { patchy::webp::decode_animation(truncated, 0, [](const auto&) {}, [](auto, auto) {}); }
    catch (const std::exception&) { threw = true; }
    CHECK(threw);
  }
  bool threw = false;
  try { patchy::webp::AnimationEncoder invalid(16384, 12, 0, 75, false); }
  catch (const std::exception&) { threw = true; }
  CHECK(threw);
  patchy::webp::AnimationEncoder encoder(16, 12, 0, 20, false);
  encoder.add(first, 0); encoder.add(second, 50);
  CHECK(!encoder.finish().empty());
}

// GitHub issue 366: the APNG writer's chunk stream. Pixels round-trip through the reader
// in ui_apng_export_round_trips_through_the_apng_reader.
void apng_encoder_writes_frame_chunks_in_sequence() {
  const auto crc32 = [](const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffU;
    for (std::size_t i = 0; i < size; ++i) {
      crc ^= data[i];
      for (int k = 0; k < 8; ++k) crc = (crc & 1U) != 0 ? 0xedb88320U ^ (crc >> 1) : crc >> 1;
    }
    return crc ^ 0xffffffffU;
  };
  const auto be32 = [](const std::uint8_t* p) {
    return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) | p[3];
  };
  const auto be16 = [](const std::uint8_t* p) { return static_cast<std::uint32_t>((p[0] << 8) | p[1]); };
  patchy::PixelBuffer first(8, 6, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 6; ++y) for (int x = 0; x < 8; ++x) {
    auto* px = first.pixel(x, y);
    px[0] = static_cast<std::uint8_t>(x * 30); px[1] = static_cast<std::uint8_t>(y * 40); px[2] = 90; px[3] = 200;
  }
  auto second = first;
  second.pixel(2, 1)[0] = 1;  // the changed rectangle is (2,1)-(5,3)
  second.pixel(5, 3)[3] = 0;
  const auto encode = [&] {
    patchy::apng::AnimationEncoder encoder(8, 6, 2, 11811, 11811);
    encoder.add(first, 33);
    encoder.add(second, 70000);
    encoder.add(second, 100);  // identical to the frame before
    return encoder.finish();
  };
  const auto bytes = encode();
  CHECK(bytes == encode());  // deterministic
  CHECK(bytes.size() > 8);
  const std::array<std::uint8_t, 8> signature{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  CHECK(std::equal(signature.begin(), signature.end(), bytes.begin()));
  struct Chunk { std::string type; const std::uint8_t* data; std::uint32_t size; };
  std::vector<Chunk> chunks;
  std::size_t at = 8;
  while (at + 12 <= bytes.size()) {
    const auto size = be32(bytes.data() + at);
    CHECK(at + 12 + size <= bytes.size());
    CHECK(crc32(bytes.data() + at + 4, size + 4) == be32(bytes.data() + at + 8 + size));
    chunks.push_back({std::string(reinterpret_cast<const char*>(bytes.data() + at + 4), 4), bytes.data() + at + 8, size});
    at += 12 + size;
  }
  CHECK(at == bytes.size());
  std::vector<std::string> types;
  for (const auto& chunk : chunks) types.push_back(chunk.type);
  CHECK((types == std::vector<std::string>{"IHDR", "pHYs", "acTL", "fcTL", "IDAT", "fcTL", "fdAT", "fcTL", "fdAT",
                                           "IEND"}));
  CHECK(be32(chunks[0].data) == 8 && be32(chunks[0].data + 4) == 6);
  CHECK(chunks[0].data[8] == 8 && chunks[0].data[9] == 6);  // 8-bit RGBA
  CHECK(be32(chunks[1].data) == 11811 && chunks[1].data[8] == 1);
  CHECK(be32(chunks[2].data) == 3 && be32(chunks[2].data + 4) == 2);
  // fcTL: sequence, width, height, x, y, delay num/den, dispose, blend; fdAT starts with
  // the next sequence number.
  const auto check_fctl = [&](const Chunk& chunk, std::uint32_t sequence, std::uint32_t w, std::uint32_t h,
                              std::uint32_t x, std::uint32_t y, std::uint32_t num, std::uint32_t den) {
    CHECK(chunk.size == 26);
    CHECK(be32(chunk.data) == sequence);
    CHECK(be32(chunk.data + 4) == w && be32(chunk.data + 8) == h);
    CHECK(be32(chunk.data + 12) == x && be32(chunk.data + 16) == y);
    CHECK(be16(chunk.data + 20) == num && be16(chunk.data + 22) == den);
    CHECK(chunk.data[24] == 0 && chunk.data[25] == 0);
  };
  check_fctl(chunks[3], 0, 8, 6, 0, 0, 33, 1000);
  check_fctl(chunks[5], 1, 4, 3, 2, 1, 7000, 100);
  CHECK(be32(chunks[6].data) == 2);
  check_fctl(chunks[7], 3, 1, 1, 0, 0, 100, 1000);
  CHECK(be32(chunks[8].data) == 4);

  bool threw = false;
  try { patchy::apng::AnimationEncoder empty(8, 6, 0); (void)empty.finish(); }
  catch (const std::exception&) { threw = true; }
  CHECK(threw);
  threw = false;
  try { patchy::apng::AnimationEncoder wrong_size(8, 6, 0); wrong_size.add(patchy::PixelBuffer(4, 4, patchy::PixelFormat::rgba8()), 0); }
  catch (const std::exception&) { threw = true; }
  CHECK(threw);
}

void webp_animation_millisecond_tokens_preserve_gif_rounding() {
  using patchy::animation::parse_layer_name_delay_ms;
  CHECK(parse_layer_name_delay_ms("Frame 1 0.033s") == 33u);
  CHECK(parse_layer_name_delay_ms("Frame 1 0.0449s") == 45u);
  CHECK(patchy::gif::parse_layer_name_delay_cs("Frame 1 0.0449s") == 4);
  CHECK(parse_layer_name_delay_ms("Frame 1 .5s") == 500u);
  CHECK(parse_layer_name_delay_ms("Frame 1 0s") == 0u);
  CHECK(parse_layer_name_delay_ms("99999999999999999999999s") == patchy::animation::kMaxFrameDelayMs);
  for (const auto name : {"", "word", "0.5S", "0,5s", "1e2s", "2.3.4s", ".s"}) {
    CHECK(!parse_layer_name_delay_ms(name).has_value());
  }
  for (const unsigned delay : {0U, 1U, 33U, 100U, 1001U, 16777215U}) {
    CHECK(parse_layer_name_delay_ms(patchy::animation::format_delay_seconds_token(delay)) == delay);
  }
}

// GitHub issue 362: a file opens by its content when its name says another format or
// none. The sniff names what Patchy can open and nothing else.
void sniff_openable_image_format_names_what_patchy_opens() {
  using patchy::formats::extensions_share_format;
  using patchy::formats::sniff_openable_image_format;
  using Bytes = std::vector<std::uint8_t>;
  const auto of = [](std::string_view text) {
    return Bytes(text.begin(), text.end());
  };
  const auto extension_of = [&](const Bytes& bytes) {
    const auto sniffed = sniff_openable_image_format(bytes);
    return sniffed.has_value() ? sniffed->extension : std::string("(none)");
  };
  const auto psd = of(std::string_view("8BPS\0\x01\0\0\0\0\0\0\0\x03", 14));
  CHECK(extension_of(psd) == "psd");
  CHECK(sniff_openable_image_format(psd)->name == "Photoshop");
  CHECK(extension_of(of("\x89PNG\r\n\x1a\n")) == "png");
  CHECK(extension_of(Bytes{0xff, 0xd8, 0xff, 0xe0, 0, 16}) == "jpg");
  CHECK(extension_of(of("GIF89a....")) == "gif");
  CHECK(extension_of(of("%PDF-1.7 ...")) == "pdf");
  // Formats Patchy cannot open, unrecognized bytes, text and an empty file: nothing.
  CHECK(extension_of(of("qoif....")) == "(none)");
  CHECK(extension_of(of("PK\x03\x04 zip")) == "(none)");
  // A zip whose first entry is OpenRaster's stored mimetype opens as .ora (docs/ora.md).
  {
    Bytes ora(30, 0);
    ora[0] = 'P';
    ora[1] = 'K';
    ora[2] = 3;
    ora[3] = 4;
    const std::string_view tail = "mimetypeimage/openraster";
    ora.insert(ora.end(), tail.begin(), tail.end());
    CHECK(extension_of(ora) == "ora");
  }
  CHECK(extension_of(Bytes{0x01, 0x02, 0x03, 0x04, 0x05, 0x00, 0xfe, 0xfd}) == "(none)");
  CHECK(extension_of(of("just some text")) == "(none)");
  CHECK(extension_of(Bytes{}) == "(none)");

  CHECK(extensions_share_format("jpg", "JPEG"));
  CHECK(extensions_share_format("tif", "tiff"));
  CHECK(extensions_share_format("psd", "PSB"));
  CHECK(extensions_share_format("psd", "psdt"));
  CHECK(extensions_share_format("png", "apng"));
  CHECK(!extensions_share_format("psd", "bin"));
  CHECK(!extensions_share_format("png", "jpg"));
  CHECK(!extensions_share_format("psd", ""));
}

// GitHub issue 117: the reason a rejected JPEG or TIFF could not be opened, from its bytes.
void undecodable_image_diagnosis_names_the_real_reason() {
  using patchy::formats::diagnose_undecodable_image;
  using Reason = patchy::formats::UndecodableImageReason;
  using Bytes = std::vector<std::uint8_t>;
  const auto of = [](std::string_view text) {
    return Bytes(text.begin(), text.end());
  };

  CHECK(diagnose_undecodable_image(Bytes{}, "jpg").reason == Reason::EmptyFile);
  CHECK(diagnose_undecodable_image(of("<!DOCTYPE html><html><body>Not found</body></html>"), "jpg").reason ==
        Reason::TextContent);
  CHECK(diagnose_undecodable_image(of("this is not a PNG"), "png").reason == Reason::TextContent);

  // Another format's bytes behind the extension, with the rename hint only for formats Patchy opens.
  const Bytes png_head{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  const auto png_as_jpg = diagnose_undecodable_image(png_head, "JPG");
  CHECK(png_as_jpg.reason == Reason::DifferentFormat);
  CHECK(png_as_jpg.detail == "PNG");
  CHECK(png_as_jpg.suggested_extension == "png");
  // The same bytes under their own extension are not "different": a damaged PNG stays Unknown.
  CHECK(diagnose_undecodable_image(png_head, "png").reason == Reason::Unknown);
  Bytes heic{0, 0, 0, 0x18, 'f', 't', 'y', 'p', 'h', 'e', 'i', 'c', 0, 0, 0, 0};
  const auto heic_as_jpg = diagnose_undecodable_image(heic, "jpeg");
  CHECK(heic_as_jpg.reason == Reason::DifferentFormat && heic_as_jpg.detail == "HEIC" &&
        heic_as_jpg.suggested_extension == "heic");
  CHECK(diagnose_undecodable_image(heic, "heif").reason == Reason::Unknown);
  const Bytes jp2{0, 0, 0, 0x0c, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a};
  const auto jp2_as_jpg = diagnose_undecodable_image(jp2, "jpg");
  CHECK(jp2_as_jpg.reason == Reason::DifferentFormat && jp2_as_jpg.detail == "JPEG 2000" &&
        jp2_as_jpg.suggested_extension.empty());
  // An honest name for a format Patchy has no decoder for (JPEG 2000, QOI, OpenEXR, ...).
  const auto jp2_as_jp2 = diagnose_undecodable_image(jp2, "jp2");
  CHECK(jp2_as_jp2.reason == Reason::UnsupportedFormat && jp2_as_jp2.detail == "JPEG 2000");
  const auto qoi = diagnose_undecodable_image(of("qoif...."), "qoi");
  CHECK(qoi.reason == Reason::UnsupportedFormat && qoi.detail == "QOI");
  CHECK(diagnose_undecodable_image(of("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n"), "hdr").detail == "Radiance HDR");
  CHECK(diagnose_undecodable_image(Bytes{0x76, 0x2f, 0x31, 0x01, 2, 0, 0, 0}, "exr").reason == Reason::UnsupportedFormat);
  CHECK(diagnose_undecodable_image(of("qoif...."), "png").reason == Reason::DifferentFormat);
  // AVIF decodes in-process now (docs/avif.md): under its own name a damaged file keeps the
  // decoder's message, under another name the rename hint points at .avif.
  Bytes avif{0, 0, 0, 0x1c, 'f', 't', 'y', 'p', 'a', 'v', 'i', 'f', 0, 0, 0, 0};
  CHECK(diagnose_undecodable_image(avif, "avif").reason == Reason::Unknown);
  const auto avif_as_jpg = diagnose_undecodable_image(avif, "jpg");
  CHECK(avif_as_jpg.reason == Reason::DifferentFormat && avif_as_jpg.detail == "AVIF" &&
        avif_as_jpg.suggested_extension == "avif");
  const auto pdf_as_tif = diagnose_undecodable_image(of("%PDF-1.7 ..."), "tif");
  CHECK(pdf_as_tif.reason == Reason::DifferentFormat && pdf_as_tif.detail == "PDF");
  CHECK(diagnose_undecodable_image(of("<?xml version=\"1.0\"?><svg xmlns=\"x\"/>"), "jpg").detail == "SVG");

  // JPEG: SOI, an APP0, a frame header, then scan data with or without EOI.
  const auto jpeg = [](std::uint8_t frame_marker, std::uint8_t precision, bool with_scan, bool with_eoi) {
    Bytes b{0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
    if (frame_marker != 0) {
      const Bytes sof{0xff, frame_marker, 0, 11, precision, 0, 8, 0, 8, 1, 1, 0x11, 0};
      b.insert(b.end(), sof.begin(), sof.end());
    }
    if (with_scan) {
      const Bytes sos{0xff, 0xda, 0, 8, 1, 1, 0, 0, 63, 0, 0x12, 0x34, 0x56, 0x78};
      b.insert(b.end(), sos.begin(), sos.end());
    }
    if (with_eoi) {
      b.push_back(0xff);
      b.push_back(0xd9);
    }
    return b;
  };
  CHECK(diagnose_undecodable_image(jpeg(0xc0, 8, true, true), "jpg").reason == Reason::Unknown);
  CHECK(diagnose_undecodable_image(jpeg(0xc0, 8, true, false), "jpg").reason == Reason::JpegTruncated);
  CHECK(diagnose_undecodable_image(jpeg(0xc2, 8, false, false), "jpg").reason == Reason::JpegTruncated);
  CHECK(diagnose_undecodable_image(jpeg(0, 8, true, true), "jpg").reason == Reason::JpegNoFrame);
  CHECK(diagnose_undecodable_image(jpeg(0xc3, 8, true, true), "jpg").reason == Reason::JpegLossless);
  CHECK(diagnose_undecodable_image(jpeg(0xc5, 8, true, true), "jpg").reason == Reason::JpegHierarchical);
  CHECK(diagnose_undecodable_image(jpeg(0xc1, 12, true, true), "jpg").reason == Reason::Jpeg12Bit);
  // A segment length that runs past the end of the file (a cut-short header).
  Bytes cut = jpeg(0xc0, 8, true, true);
  cut.resize(8);
  CHECK(diagnose_undecodable_image(cut, "jpg").reason == Reason::JpegTruncated);
  CHECK(diagnose_undecodable_image(Bytes{0x12, 0x34, 0x56, 0x78, 0x9a}, "jpg").reason == Reason::JpegNoFrame);

  // TIFF: a one-entry IFD carrying the Compression tag, in both byte orders and BigTIFF.
  const auto tiff = [](bool little_endian, bool big, std::uint16_t compression, std::uint16_t bits = 8,
                       std::uint16_t samples = 3, std::uint16_t sample_format = 1) {
    Bytes b;
    const auto put = [&b, little_endian](std::uint64_t value, int width) {
      for (int i = 0; i < width; ++i) {
        const int shift = little_endian ? i * 8 : (width - 1 - i) * 8;
        b.push_back(static_cast<std::uint8_t>((value >> shift) & 0xff));
      }
    };
    b.push_back(little_endian ? 'I' : 'M');
    b.push_back(little_endian ? 'I' : 'M');
    if (big) {
      put(43, 2);
      put(8, 2);
      put(0, 2);
      put(16, 8);  // first IFD
      put(4, 8);   // four entries
      const std::pair<std::uint16_t, std::uint16_t> fields[] = {
          {std::uint16_t{258}, bits}, {std::uint16_t{259}, compression}, {std::uint16_t{277}, samples},
          {std::uint16_t{339}, sample_format}};
      for (const auto& [tag, value] : fields) {
        put(tag, 2);
        put(3, 2);
        put(1, 8);
        put(value, 2);
        put(0, 6);
      }
      put(0, 8);  // next IFD
    } else {
      put(42, 2);
      put(8, 4);
      put(4, 2);
      const std::pair<std::uint16_t, std::uint16_t> fields[] = {
          {std::uint16_t{258}, bits}, {std::uint16_t{259}, compression}, {std::uint16_t{277}, samples},
          {std::uint16_t{339}, sample_format}};
      for (const auto& [tag, value] : fields) {
        put(tag, 2);
        put(3, 2);
        put(1, 4);
        put(value, 2);
        put(0, 2);
      }
      put(0, 4);
    }
    return b;
  };
  // Compression 7 is decoded by Patchy itself now (src/ui/tiff_jpeg_reader.cpp): a failure with it
  // means the sample layout, so plain 8-bit says Unknown and 12-bit names the depth.
  CHECK(diagnose_undecodable_image(tiff(true, false, 7), "tif").reason == Reason::Unknown);
  CHECK(diagnose_undecodable_image(tiff(false, false, 6), "tiff").reason == Reason::TiffJpegCompression);
  CHECK(diagnose_undecodable_image(tiff(true, false, 5), "tif").reason == Reason::Unknown);
  CHECK(diagnose_undecodable_image(tiff(false, false, 32773), "tif").reason == Reason::Unknown);
  const auto lzma = diagnose_undecodable_image(tiff(true, false, 34925), "tif");
  CHECK(lzma.reason == Reason::TiffUnsupportedCompression && lzma.detail == "LZMA");
  const auto webp = diagnose_undecodable_image(tiff(true, true, 50001), "tif");
  CHECK(webp.reason == Reason::TiffUnsupportedCompression && webp.detail == "WebP");
  const auto big_lzw = diagnose_undecodable_image(tiff(false, true, 5), "tif");
  CHECK(big_lzw.reason == Reason::Unknown);
  const auto odd = diagnose_undecodable_image(tiff(true, false, 60000), "tif");
  CHECK(odd.reason == Reason::TiffUnsupportedCompression && odd.detail == "code 60000");
  // Sample layouts Qt's reader rejects (measured on the imagecodecs-samples corpus).
  const auto bits12 = diagnose_undecodable_image(tiff(true, false, 1, 12, 1), "tif");
  CHECK(bits12.reason == Reason::TiffUnsupportedBitDepth && bits12.detail == "12");
  const auto bits64 = diagnose_undecodable_image(tiff(false, true, 1, 64, 3, 3), "tif");
  CHECK(bits64.reason == Reason::TiffUnsupportedBitDepth && bits64.detail == "64");
  CHECK(diagnose_undecodable_image(tiff(true, false, 1, 32, 3, 1), "tif").reason == Reason::TiffIntegerSamples);
  CHECK(diagnose_undecodable_image(tiff(true, false, 1, 32, 3, 3), "tif").reason == Reason::Unknown);
  const auto packed = diagnose_undecodable_image(tiff(true, false, 1, 4, 3), "tif");
  CHECK(packed.reason == Reason::TiffPackedColor && packed.detail == "4");
  CHECK(diagnose_undecodable_image(tiff(true, false, 1, 4, 1), "tif").reason == Reason::Unknown);
  CHECK(diagnose_undecodable_image(tiff(true, false, 1, 16, 4, 2), "tif").reason == Reason::Unknown);
  const auto jxr = diagnose_undecodable_image(tiff(true, false, 34934), "tif");
  CHECK(jxr.reason == Reason::TiffUnsupportedCompression && jxr.detail == "JPEG XR");
  CHECK(diagnose_undecodable_image(tiff(true, false, 7, 12), "tif").reason == Reason::TiffUnsupportedBitDepth);
  Bytes short_tiff = tiff(true, false, 7);
  short_tiff.resize(12);
  CHECK(diagnose_undecodable_image(short_tiff, "tif").reason == Reason::TiffUnreadable);
  CHECK(diagnose_undecodable_image(Bytes{0x12, 0x34, 0x56, 0x78, 0x9a}, "tif").reason == Reason::TiffUnreadable);
}

// Radiance HDR, OpenEXR and JPEG 2000 round trips through Patchy's own writers (docs/hdr-formats.md).
patchy::Document float_document_for_hdr_tests(std::int32_t width, std::int32_t height) {
  using patchy::BitDepth;
  const auto format = patchy::with_bit_depth(patchy::PixelFormat::rgba8(), BitDepth::Float32);
  patchy::Document document(width, height, format);
  document.color_state().bit_depth = BitDepth::Float32;
  patchy::PixelBuffer pixels(width, height, format);
  for (std::int32_t y = 0; y < height; ++y) {
    auto* row = reinterpret_cast<float*>(pixels.row(y).data());
    for (std::int32_t x = 0; x < width; ++x) {
      // A range of linear values: dark, mid, bright and well over 1.0 (HDR), with runs.
      const float base = static_cast<float>((x / 4) * 4 + y) * 0.37F;
      row[x * 4 + 0] = base;
      row[x * 4 + 1] = base * 0.5F + 0.01F;
      row[x * 4 + 2] = (x % 7 == 0) ? 12.5F : base * 0.1F;
      row[x * 4 + 3] = 1.0F;
    }
  }
  document.add_pixel_layer("Background", std::move(pixels));
  return document;
}

void check_float_round_trip(const patchy::Document& original, const patchy::Document& reopened,
                            float relative_tolerance) {
  CHECK(reopened.width() == original.width() && reopened.height() == original.height());
  CHECK(std::as_const(reopened).color_state().bit_depth == patchy::BitDepth::Float32);
  CHECK(std::as_const(reopened).layers().size() == 1);
  if (std::as_const(reopened).layers().empty() || reopened.width() != original.width()) {
    return;
  }
  const auto& a = std::as_const(original).layers().front().pixels();
  const auto& b = std::as_const(reopened).layers().front().pixels();
  float worst = 0.0F;
  for (std::int32_t y = 0; y < original.height(); ++y) {
    const auto* ra = reinterpret_cast<const float*>(a.row(y).data());
    const auto* rb = reinterpret_cast<const float*>(b.row(y).data());
    for (std::int32_t x = 0; x < original.width(); ++x) {
      // Relative to the pixel's largest channel (RGBE's shared exponent sets the precision).
      const float largest = std::max({1e-3F, std::abs(ra[x * 4]), std::abs(ra[x * 4 + 1]), std::abs(ra[x * 4 + 2])});
      for (int c = 0; c < 4; ++c) {
        worst = std::max(worst, std::abs(ra[x * 4 + c] - rb[x * 4 + c]) / largest);
      }
    }
  }
  CHECK(worst <= relative_tolerance);
}

void hdr_rgbe_round_trips_linear_values() {
  std::uint8_t rgbe[4];
  const float rgb[3] = {0.5F, 2.0F, 100.0F};
  patchy::hdr::float_to_rgbe(rgb, rgbe);
  float back[3];
  patchy::hdr::rgbe_to_float(rgbe, back);
  // RGBE shares one exponent: each channel's error is relative to the largest channel.
  for (int c = 0; c < 3; ++c) {
    CHECK(std::abs(back[c] - rgb[c]) / 100.0F < 0.005F);
  }
  const float zero[3] = {0.0F, 0.0F, 0.0F};
  patchy::hdr::float_to_rgbe(zero, rgbe);
  CHECK(rgbe[3] == 0);

  // Run-length scanlines (width 24) and flat ones (width 4) both read back.
  for (const auto width : {24, 4}) {
    const auto document = float_document_for_hdr_tests(width, 5);
    const auto bytes = patchy::hdr::write_hdr(document);
    CHECK(patchy::hdr::sniff(bytes));
    const auto reopened = patchy::hdr::read_hdr(bytes);
    check_float_round_trip(document, reopened.document, 0.01F);
  }
  // A bottom-up file flips its rows.
  {
    const auto document = float_document_for_hdr_tests(4, 3);
    auto bytes = patchy::hdr::write_hdr(document);
    const std::string header(bytes.begin(), bytes.end());
    const auto at = header.find("-Y 3");
    CHECK(at != std::string::npos);
    bytes[at] = '+';
    const auto flipped = patchy::hdr::read_hdr(bytes);
    const auto* top =
        reinterpret_cast<const float*>(std::as_const(flipped.document).layers().front().pixels().row(0).data());
    const auto* original_bottom =
        reinterpret_cast<const float*>(std::as_const(document).layers().front().pixels().row(2).data());
    const float largest = std::max({1e-3F, original_bottom[0], original_bottom[1], original_bottom[2]});
    CHECK(std::abs(top[0] - original_bottom[0]) / largest < 0.01F);
  }
  bool rejected = false;
  try {
    const std::string truncated = "#?RADIANCE\n";
    (void)patchy::hdr::read_hdr(std::vector<std::uint8_t>(truncated.begin(), truncated.end()));
  } catch (const std::exception&) {
    rejected = true;
  }
  CHECK(rejected);
}

void exr_round_trips_float_rgba() {
  const auto document = float_document_for_hdr_tests(13, 7);
  const auto bytes = patchy::exr::write_exr(document);
  CHECK(patchy::exr::sniff(bytes));
  const auto reopened = patchy::exr::read_exr(bytes);
  check_float_round_trip(document, reopened.document, 1e-6F);
  bool rejected = false;
  try {
    (void)patchy::exr::read_exr(std::vector<std::uint8_t>{0x76, 0x2f, 0x31, 0x01, 2, 0, 0, 0});
  } catch (const std::exception&) {
    rejected = true;
  }
  CHECK(rejected);
}

// 12-bit and lossless JPEGs decode through the vendored libjpeg-turbo (#438). testorig12.jpg
// is libjpeg-turbo's own 12-bit test image; the lossless files were written by libjpeg-turbo
// from the formulas below (test-fixtures/jpeg, provenance in NOTICE-THIRD-PARTY.md). The
// 12-bit reference values are imagecodecs 2026.10.10's decode of the same file.
void jpeg_deep_reads_12bit_and_lossless_fixtures() {
  using Bytes = std::vector<std::uint8_t>;
  const auto read_fixture = [](const char* name) {
    std::ifstream in(patchy::test::committed_format_fixture_path("jpeg", name), std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  const auto scale12 = [](std::uint32_t v) { return static_cast<std::uint16_t>((v * 65535U + 2047U) / 4095U); };

  const auto twelve = read_fixture("testorig12.jpg");
  CHECK(twelve.size() == 12394U);
  CHECK(patchy::jpeg_deep::needs_deep_decoder(twelve));
  const auto image = patchy::jpeg_deep::read_deep_jpeg(twelve);
  CHECK(image.width == 227 && image.height == 149 && image.channels == 3);
  CHECK(image.precision == 12 && !image.lossless && image.output_bits == 16);
  CHECK(image.samples.size() == 227U * 149U * 3U);
  struct Reference {
    int x;
    int y;
    std::array<std::uint32_t, 3> rgb;
  };
  for (const auto& reference : {Reference{0, 0, {766, 748, 708}}, Reference{10, 10, {745, 712, 681}},
                                Reference{100, 50, {3551, 851, 682}}, Reference{226, 148, {626, 751, 613}},
                                Reference{50, 120, {3535, 3274, 2956}}}) {
    const auto at = (static_cast<std::size_t>(reference.y) * 227U + static_cast<std::size_t>(reference.x)) * 3U;
    for (std::size_t c = 0; c < 3; ++c) {
      CHECK(image.samples[at + c] == scale12(reference.rgb[c]));
    }
  }

  const auto rgb16 = patchy::jpeg_deep::read_deep_jpeg(read_fixture("lossless16-rgb.jpg"));
  CHECK(rgb16.width == 32 && rgb16.height == 24 && rgb16.channels == 3 && rgb16.precision == 16 && rgb16.lossless);
  bool rgb16_exact = rgb16.samples.size() == 32U * 24U * 3U;
  for (std::uint32_t y = 0; rgb16_exact && y < 24; ++y) {
    for (std::uint32_t x = 0; x < 32; ++x) {
      const auto* px = rgb16.samples.data() + (y * 32U + x) * 3U;
      rgb16_exact = rgb16_exact && px[0] == (x * 2000U + y * 7U) % 65536U && px[1] == (y * 2500U + x) % 65536U &&
                    px[2] == (x * y * 97U) % 65536U;
    }
  }
  CHECK(rgb16_exact);

  const auto gray12 = patchy::jpeg_deep::read_deep_jpeg(read_fixture("lossless12-gray.jpg"));
  CHECK(gray12.width == 32 && gray12.height == 24 && gray12.channels == 1 && gray12.precision == 12 &&
        gray12.lossless && gray12.output_bits == 16);
  bool gray12_exact = gray12.samples.size() == 32U * 24U;
  for (std::uint32_t y = 0; gray12_exact && y < 24; ++y) {
    for (std::uint32_t x = 0; x < 32; ++x) {
      gray12_exact = gray12_exact && gray12.samples[y * 32U + x] == scale12((x * 100U + y * 3U) % 4096U);
    }
  }
  CHECK(gray12_exact);

  // Ordinary 8-bit and hierarchical frames are not this reader's: Qt decodes the first and
  // the open-failure diagnosis names the second.
  const Bytes eight{0xff, 0xd8, 0xff, 0xc0, 0, 11, 8, 0, 1, 0, 1, 1, 1, 0x11, 0};
  const Bytes hierarchical{0xff, 0xd8, 0xff, 0xc5, 0, 11, 12, 0, 1, 0, 1, 1, 1, 0x11, 0};
  CHECK(!patchy::jpeg_deep::needs_deep_decoder(eight));
  CHECK(!patchy::jpeg_deep::needs_deep_decoder(hierarchical));
  CHECK(!patchy::jpeg_deep::needs_deep_decoder(Bytes{0x89, 'P', 'N', 'G'}));

  // A file cut off after its frame header has no image to decode: an error, not a crash.
  Bytes cut(twelve.begin(), twelve.begin() + 200);
  CHECK(patchy::jpeg_deep::needs_deep_decoder(cut));
  bool threw = false;
  try {
    (void)patchy::jpeg_deep::read_deep_jpeg(cut);
  } catch (const std::runtime_error& error) {
    threw = std::string(error.what()) == "The JPEG file is damaged or truncated";
  }
  CHECK(threw);
}

void jp2_round_trips_losslessly_at_8_and_16_bits() {
  using patchy::BitDepth;
  for (const auto depth : {BitDepth::UInt8, BitDepth::UInt16}) {
    const auto format = patchy::with_bit_depth(patchy::PixelFormat::rgba8(), depth);
    patchy::Document document(19, 11, format);
    document.color_state().bit_depth = depth;
    patchy::PixelBuffer pixels(19, 11, format);
    for (std::int32_t y = 0; y < 11; ++y) {
      auto row = pixels.row(y);
      for (std::int32_t x = 0; x < 19; ++x) {
        const int values[4] = {x * 13 % 256, y * 23 % 256, (x + y) * 7 % 256, x < 10 ? 255 : 128};
        for (int c = 0; c < 4; ++c) {
          if (depth == BitDepth::UInt8) {
            row[x * 4 + c] = static_cast<std::uint8_t>(values[c]);
          } else {
            reinterpret_cast<std::uint16_t*>(row.data())[x * 4 + c] = static_cast<std::uint16_t>(values[c] * 257);
          }
        }
      }
    }
    const patchy::PixelBuffer expected = pixels;
    document.add_pixel_layer("Background", std::move(pixels));
    const auto bytes = patchy::jp2::write_jp2(document);
    CHECK(patchy::jp2::sniff(bytes));
    const auto reopened = patchy::jp2::read_jp2(bytes);
    CHECK(reopened.document.width() == 19 && reopened.document.height() == 11);
    CHECK(std::as_const(reopened.document).color_state().bit_depth == depth);
    const auto& back = std::as_const(reopened.document).layers().front().pixels();
    CHECK(back.data().size() == expected.data().size());
    if (back.data().size() == expected.data().size()) {
      CHECK(std::equal(back.data().begin(), back.data().end(), expected.data().begin()));
    }
  }
  bool rejected = false;
  try {
    (void)patchy::jp2::read_jp2(std::vector<std::uint8_t>{0xff, 0x4f, 0xff, 0x51, 0, 0});
  } catch (const std::exception&) {
    rejected = true;
  }
  CHECK(rejected);
}


// Save As's JPEG 2000 Options (GitHub issue 845): the default WriteOptions write the lossless
// bytes a save always wrote, and a lossy save is smaller, grows with the quality, keeps the
// document's depth and alpha, and reopens near its PSNR target.
void jp2_lossy_save_follows_its_quality_and_lossless_stays_byte_identical() {
  using patchy::BitDepth;
  CHECK(patchy::jp2::jp2_quality_psnr_db(1) > 20.0 && patchy::jp2::jp2_quality_psnr_db(1) < 21.0);
  CHECK(patchy::jp2::jp2_quality_psnr_db(80) == 44.0);
  CHECK(patchy::jp2::jp2_quality_psnr_db(100) == 50.0);
  CHECK(patchy::jp2::jp2_quality_psnr_db(400) == 50.0);
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  for (const auto depth : {BitDepth::UInt8, BitDepth::UInt16}) {
    const auto format = patchy::with_bit_depth(patchy::PixelFormat::rgba8(), depth);
    patchy::Document document(kWidth, kHeight, format);
    document.color_state().bit_depth = depth;
    patchy::PixelBuffer pixels(kWidth, kHeight, format);
    std::uint64_t state = 0x845ULL;
    std::vector<std::uint8_t> expected8;
    for (std::int32_t y = 0; y < kHeight; ++y) {
      auto row = pixels.row(y);
      for (std::int32_t x = 0; x < kWidth; ++x) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        const int noise = static_cast<int>((state >> 59) & 7U);
        // A soft alpha edge on the right, so the lossy file keeps an alpha channel.
        const int values[4] = {(x * 2 + noise) % 256, (y * 3 + noise) % 256, (x + y + noise) % 256,
                               x < 80 ? 255 : 160};
        for (int c = 0; c < 4; ++c) {
          expected8.push_back(static_cast<std::uint8_t>(values[c]));
          if (depth == BitDepth::UInt8) {
            row[x * 4 + c] = static_cast<std::uint8_t>(values[c]);
          } else {
            reinterpret_cast<std::uint16_t*>(row.data())[x * 4 + c] = static_cast<std::uint16_t>(values[c] * 257);
          }
        }
      }
    }
    document.add_pixel_layer("Background", std::move(pixels));
    const auto lossless = patchy::jp2::write_jp2(document);
    // Quality means nothing while lossless: the bytes stay those of a plain save.
    CHECK(patchy::jp2::write_jp2(document, {true, 20}) == lossless);
    const auto low = patchy::jp2::write_jp2(document, {false, 30});
    const auto high = patchy::jp2::write_jp2(document, {false, 90});
    CHECK(patchy::jp2::sniff(low) && patchy::jp2::sniff(high));
    CHECK(low.size() < high.size());
    CHECK(high.size() < lossless.size());
    // The same choices give the same bytes.
    CHECK(patchy::jp2::write_jp2(document, {false, 30}) == low);
    const auto reopened = patchy::jp2::read_jp2(high);
    CHECK(reopened.document.width() == kWidth && reopened.document.height() == kHeight);
    CHECK(std::as_const(reopened.document).color_state().bit_depth == depth);
    const auto& back = std::as_const(reopened.document).layers().front().pixels();
    CHECK(back.format().channels == 4);
    std::vector<std::uint8_t> back8;
    bool alpha_kept = false;
    for (std::int32_t y = 0; y < kHeight; ++y) {
      const auto row = back.row(y);
      for (std::int32_t x = 0; x < kWidth * 4; ++x) {
        const int value = depth == BitDepth::UInt8
                              ? row[x]
                              : (reinterpret_cast<const std::uint16_t*>(row.data())[x] + 128) / 257;
        back8.push_back(static_cast<std::uint8_t>(value));
        alpha_kept = alpha_kept || (x % 4 == 3 && value < 200);
      }
    }
    CHECK(alpha_kept);
    // Quality 90 aims at 47 dB; the decoded samples land a little under the target.
    const double psnr = patchy::jp2::sample_psnr_db(expected8, back8);
    CHECK(psnr > 40.0);
    CHECK(std::isfinite(psnr));
  }
}

// The JP2 streams PDF image pages use for JPEG 2000 (docs/pdf.md, "Image compression"): the
// same samples give the same bytes, lossy is smaller than lossless, the reference policy is
// never larger than its budget, and Patchy's PDF reader takes the page as one JPX image.
void jp2_pdf_streams_are_deterministic_and_reopen_through_the_pdf_reader() {
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  // Smooth gradients under seeded noise, about what a photo gives the coder.
  std::uint64_t state = 0x5EEDF00DULL;
  const auto noise = [&state] {
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z ^= z >> 31U;
    return static_cast<int>(z >> 61U) - 4;  // -4..3
  };
  std::vector<std::uint8_t> rgb(static_cast<std::size_t>(kWidth) * kHeight * 3U);
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const int base[3] = {40 + x * 2, 30 + y * 3, 200 - x - y};
      for (int c = 0; c < 3; ++c) {
        rgb[(static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 3U + static_cast<std::size_t>(c)] =
            static_cast<std::uint8_t>(std::clamp(base[c] + noise(), 0, 255));
      }
    }
  }
  const patchy::jp2::SampleImage image{rgb, kWidth, kHeight, 3};
  const auto lossy = patchy::jp2::encode_jp2_at_psnr(image, 36.0);
  CHECK(patchy::jp2::sniff(lossy));
  CHECK(lossy == patchy::jp2::encode_jp2_at_psnr(image, 36.0));

  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      auto* pixel = pixels.pixel(x, y);
      for (int c = 0; c < 3; ++c) {
        pixel[c] = rgb[(static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 3U + static_cast<std::size_t>(c)];
      }
      pixel[3] = 255;
    }
  }
  document.add_pixel_layer("Background", std::move(pixels));
  const auto lossless = patchy::jp2::write_jp2(document);
  CHECK(lossy.size() < lossless.size());

  // What comes back is close to what went in.
  const auto decoded_rgb = [](const std::vector<std::uint8_t>& bytes) {
    const auto reopened = patchy::jp2::read_jp2(bytes);
    std::vector<std::uint8_t> out;
    const auto& back = std::as_const(reopened.document).layers().front().pixels();
    for (int y = 0; y < back.height(); ++y) {
      for (int x = 0; x < back.width(); ++x) {
        const auto* pixel = back.pixel(x, y);
        out.insert(out.end(), pixel, pixel + 3);
      }
    }
    return out;
  };
  const auto back = decoded_rgb(lossy);
  CHECK(back.size() == rgb.size());
  CHECK(patchy::jp2::sample_psnr_db(rgb, back) > 33.0);
  CHECK(std::isinf(patchy::jp2::sample_psnr_db(rgb, rgb)));

  // A size budget is kept, and used (these samples hold about 18 KB).
  const auto sized = patchy::jp2::encode_jp2_at_size(image, 2000U);
  CHECK(sized.size() <= 2000U && sized.size() > 1000U);
  // The reference policy: at least the reference's fidelity when that fits, never larger.
  std::vector<std::uint8_t> reference = rgb;
  for (std::size_t i = 0; i < reference.size(); i += 3U) {
    reference[i] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(reference[i]) + noise(), 0, 255));
  }
  const double reference_psnr = patchy::jp2::sample_psnr_db(rgb, reference);
  const auto roomy = patchy::jp2::encode_jp2_like_reference(image, reference, rgb.size());
  CHECK(roomy.size() <= rgb.size());
  CHECK(patchy::jp2::sample_psnr_db(rgb, decoded_rgb(roomy)) >= reference_psnr);
  CHECK(roomy == patchy::jp2::encode_jp2_like_reference(image, reference, rgb.size()));
  const auto tight = patchy::jp2::encode_jp2_like_reference(image, reference, 1500U);
  CHECK(tight.size() <= 1500U);

  // Gray and CMYK samples are coded as they are.
  std::vector<std::uint8_t> gray(static_cast<std::size_t>(kWidth) * kHeight);
  std::vector<std::uint8_t> inks(gray.size() * 4U);
  for (std::size_t i = 0; i < gray.size(); ++i) {
    gray[i] = rgb[i * 3U];
    for (std::size_t c = 0; c < 4U; ++c) {
      inks[i * 4U + c] = static_cast<std::uint8_t>(rgb[i * 3U + c % 3U] / (c + 1U));
    }
  }
  const auto gray_bytes = patchy::jp2::encode_jp2_at_psnr({gray, kWidth, kHeight, 1}, 36.0);
  CHECK(patchy::jp2::read_jp2(gray_bytes).document.width() == kWidth);
  CHECK(patchy::jp2::sniff(patchy::jp2::encode_jp2_at_size({inks, kWidth, kHeight, 4}, 4000U)));
  bool refused = false;
  try {
    (void)patchy::jp2::encode_jp2_at_psnr({rgb, kWidth, kHeight, 2}, 36.0);
  } catch (const std::runtime_error&) {
    refused = true;
  }
  CHECK(refused);

  // Through the PDF writer and back through Patchy's PDF reader: one page that is one JPX image,
  // carried byte for byte.
  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/jp2_pdf_stream.pdf";
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = kWidth;
    page.height_points = kHeight;
    page.image.bytes = lossy;
    page.image.filter = "JPXDecode";
    page.image.color_space = "/DeviceRGB";
    page.image.width = kWidth;
    page.image.height = kHeight;
    writer.add_page(page);
    writer.finish();
  }
  std::ifstream in(path, std::ios::binary);
  const std::vector<std::uint8_t> pdf_bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const patchy::pdf::PageReader reader(pdf_bytes);
  const auto probe = reader.probe_page(0);
  CHECK(probe.images == 1);
  CHECK(probe.source_page != nullptr);
  if (probe.source_page != nullptr) {
    CHECK(probe.source_page->filter == "JPXDecode");
    CHECK(probe.source_page->image_bytes != nullptr && *probe.source_page->image_bytes == lossy);
  }
}

// AVIF through the vendored libavif + dav1d (docs/avif.md). An 8x8 lossless 4:4:4 file written
// by Pillow 12.1 (libavif/aom): red, green over blue, half-transparent white, in 511 bytes.
constexpr std::uint8_t kQuadrantsAvif[] = {
    0x00, 0x00, 0x00, 0x20, 0x66, 0x74, 0x79, 0x70, 0x61, 0x76, 0x69, 0x66, 0x00, 0x00, 0x00, 0x00,
    0x61, 0x76, 0x69, 0x66, 0x6d, 0x69, 0x66, 0x31, 0x6d, 0x69, 0x61, 0x66, 0x4d, 0x41, 0x31, 0x41,
    0x00, 0x00, 0x01, 0x86, 0x6d, 0x65, 0x74, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21,
    0x68, 0x64, 0x6c, 0x72, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x69, 0x63, 0x74,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0e, 0x70, 0x69, 0x74, 0x6d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x2c, 0x69,
    0x6c, 0x6f, 0x63, 0x00, 0x00, 0x00, 0x00, 0x44, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x01, 0xc5, 0x00, 0x00, 0x00, 0x3a, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x01, 0xae, 0x00, 0x00, 0x00, 0x17, 0x00, 0x00, 0x00, 0x42, 0x69, 0x69, 0x6e, 0x66, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x1a, 0x69, 0x6e, 0x66, 0x65, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x00, 0x61, 0x76, 0x30, 0x31, 0x43, 0x6f, 0x6c, 0x6f, 0x72, 0x00, 0x00,
    0x00, 0x00, 0x1a, 0x69, 0x6e, 0x66, 0x65, 0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x61,
    0x76, 0x30, 0x31, 0x41, 0x6c, 0x70, 0x68, 0x61, 0x00, 0x00, 0x00, 0x00, 0x1a, 0x69, 0x72, 0x65,
    0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x61, 0x75, 0x78, 0x6c, 0x00, 0x02, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0xc3, 0x69, 0x70, 0x72, 0x70, 0x00, 0x00, 0x00, 0x9d, 0x69,
    0x70, 0x63, 0x6f, 0x00, 0x00, 0x00, 0x14, 0x69, 0x73, 0x70, 0x65, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x10, 0x70, 0x69, 0x78, 0x69, 0x00,
    0x00, 0x00, 0x00, 0x03, 0x08, 0x08, 0x08, 0x00, 0x00, 0x00, 0x0c, 0x61, 0x76, 0x31, 0x43, 0x81,
    0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x13, 0x63, 0x6f, 0x6c, 0x72, 0x6e, 0x63, 0x6c, 0x78, 0x00,
    0x01, 0x00, 0x0d, 0x00, 0x06, 0x80, 0x00, 0x00, 0x00, 0x0e, 0x70, 0x69, 0x78, 0x69, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x08, 0x00, 0x00, 0x00, 0x0c, 0x61, 0x76, 0x31, 0x43, 0x81, 0x00, 0x1c, 0x00,
    0x00, 0x00, 0x00, 0x38, 0x61, 0x75, 0x78, 0x43, 0x00, 0x00, 0x00, 0x00, 0x75, 0x72, 0x6e, 0x3a,
    0x6d, 0x70, 0x65, 0x67, 0x3a, 0x6d, 0x70, 0x65, 0x67, 0x42, 0x3a, 0x63, 0x69, 0x63, 0x70, 0x3a,
    0x73, 0x79, 0x73, 0x74, 0x65, 0x6d, 0x73, 0x3a, 0x61, 0x75, 0x78, 0x69, 0x6c, 0x69, 0x61, 0x72,
    0x79, 0x3a, 0x61, 0x6c, 0x70, 0x68, 0x61, 0x00, 0x00, 0x00, 0x00, 0x1e, 0x69, 0x70, 0x6d, 0x61,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x01, 0x04, 0x01, 0x02, 0x83, 0x04, 0x00,
    0x02, 0x04, 0x01, 0x05, 0x86, 0x07, 0x00, 0x00, 0x00, 0x59, 0x6d, 0x64, 0x61, 0x74, 0x12, 0x00,
    0x0a, 0x05, 0x18, 0x08, 0xbf, 0x61, 0x50, 0x32, 0x0c, 0x10, 0x00, 0x00, 0x18, 0xde, 0xa2, 0x95,
    0x3f, 0xbe, 0x84, 0xa5, 0x28, 0x12, 0x00, 0x0a, 0x05, 0x38, 0x08, 0xbf, 0x60, 0x90, 0x32, 0x2f,
    0x10, 0x00, 0x00, 0x00, 0x0f, 0xfa, 0x40, 0x50, 0x52, 0xae, 0x04, 0x2e, 0x42, 0xd8, 0x40, 0x9c,
    0xa1, 0x59, 0xe0, 0x20, 0x95, 0xf8, 0x2c, 0x68, 0x1d, 0xb6, 0x78, 0x98, 0xfe, 0x14, 0x34, 0x3a,
    0x1f, 0x56, 0x47, 0xec, 0x18, 0x5e, 0xeb, 0xe0, 0xf3, 0x88, 0x43, 0x15, 0x5f, 0xf2, 0x80,
};

// Why this build cannot decode AVIF, or nothing when it can.
[[nodiscard]] std::optional<std::string> avif_decoder_missing_reason() {
  if (!patchy::avif::is_available()) {
    return "this build has no AVIF decoder";
  }
  return std::nullopt;
}

void avif_decodes_synthetic_still_and_rejects_damage() {
  CHECK(patchy::avif::is_avif_extension("avif"));
  CHECK(patchy::avif::is_avif_extension(".AVIFS"));
  CHECK(!patchy::avif::is_avif_extension("heic"));
  const std::vector<std::uint8_t> bytes(std::begin(kQuadrantsAvif), std::end(kQuadrantsAvif));
  CHECK(patchy::avif::sniff(bytes));
  // The HEVC HEIF sniff and the AVIF sniff never claim each other's files.
  CHECK(!patchy::heif::sniff(bytes));
  const std::vector<std::uint8_t> heic{0,   0,   0,   0x18, 'f', 't', 'y', 'p', 'h', 'e', 'i', 'c',
                                       0,   0,   0,   0,    'm', 'i', 'f', '1', 'h', 'e', 'i', 'c'};
  CHECK(!patchy::avif::sniff(heic));
  const auto* handler = patchy::builtin_format_registry().find_by_extension("avif");
  CHECK(handler != nullptr && handler->identifier == "patchy.formats.avif" && handler->can_write());
  if (const auto reason = avif_decoder_missing_reason()) {
    std::cout << "  note: decode not checked: " << *reason << '\n';
    return;
  }
  const auto result = patchy::avif::read_avif_detailed(bytes);
  const auto& document = result.read.document;
  CHECK(document.width() == 8 && document.height() == 8);
  CHECK(std::as_const(document).color_state().bit_depth == patchy::BitDepth::UInt8);
  CHECK(std::as_const(document).layers().size() == 1);
  CHECK(result.frame_count == 1);
  CHECK(!result.pixels_in_source_space);  // no ICC profile in the file
  const auto& pixels = std::as_const(document).layers().front().pixels();
  const auto close_to = [&](std::int32_t x, std::int32_t y, int r, int g, int b, int a) {
    const auto px = pixels.pixel(x, y);
    return std::abs(static_cast<int>(px[0]) - r) <= 4 && std::abs(static_cast<int>(px[1]) - g) <= 4 &&
           std::abs(static_cast<int>(px[2]) - b) <= 4 && std::abs(static_cast<int>(px[3]) - a) <= 1;
  };
  CHECK(close_to(1, 1, 255, 0, 0, 255));
  CHECK(close_to(6, 1, 0, 255, 0, 255));
  CHECK(close_to(1, 6, 0, 0, 255, 255));
  CHECK(close_to(6, 6, 255, 255, 255, 128));
  // The registry reaches the same reader.
  CHECK(handler->read(bytes).document.width() == 8);

  bool rejected = false;
  try {
    const std::vector<std::uint8_t> truncated(bytes.begin(), bytes.begin() + 200);
    (void)patchy::avif::read_avif(truncated);
  } catch (const std::exception&) {
    rejected = true;
  }
  CHECK(rejected);
  rejected = false;
  try {
    (void)patchy::avif::read_avif(std::vector<std::uint8_t>{0x89, 'P', 'N', 'G', 0, 0, 0, 0});
  } catch (const std::exception& error) {
    rejected = std::string(error.what()).find("not an AVIF") != std::string::npos;
  }
  CHECK(rejected);
}

void avif_imports_image_sequence_frames_as_layers() {
  if (const auto reason = avif_decoder_missing_reason()) {
    patchy::test::skip(*reason);
  }
  // Three 4x4 frames (100, 200 and 300 ms) written by Pillow as an avis sequence.
  const auto bytes = patchy::test::read_binary_file(patchy::test::committed_format_fixture_path("avif", "frames.avif"));
  CHECK(patchy::avif::sniff(bytes));
  int names = 0;
  patchy::avif::ReadOptions options;
  options.frame_name = [&](int index, std::uint32_t delay_ms) {
    ++names;
    return "F" + std::to_string(index) + "/" + std::to_string(delay_ms);
  };
  const auto result = patchy::avif::read_avif_detailed(bytes, options);
  const auto& document = result.read.document;
  CHECK(result.frame_count == 3);
  CHECK(names == 3);
  const auto& layers = std::as_const(document).layers();
  CHECK(layers.size() == 3);
  if (layers.size() == 3) {
    // Frame 1 on top (the WebP and JPEG XL convention), delays in the names.
    CHECK(layers.back().name() == "F1/100");
    CHECK(layers[1].name() == "F2/200");
    CHECK(layers.front().name() == "F3/300");
    const auto top = layers.back().pixels().pixel(2, 2);
    const auto bottom = layers.front().pixels().pixel(2, 2);
    CHECK(top[0] < 8 && std::abs(static_cast<int>(top[2]) - 200) <= 4);        // frame 1: (0, 50, 200)
    CHECK(std::abs(static_cast<int>(bottom[0]) - 200) <= 4 && bottom[2] < 48);  // frame 3: (200, 50, 40)
  }
  const auto& values = std::as_const(document).metadata().values;
  CHECK(values.find(patchy::avif::kLoopCountMetadata) != values.end());
}

void avif_round_trips_losslessly_and_lossy_through_libaom() {
  if (const auto reason = avif_decoder_missing_reason()) {
    patchy::test::skip(*reason);
  }
  const auto* handler = patchy::builtin_format_registry().find_by_extension("avif");
  CHECK(handler != nullptr && handler->can_write());
  using patchy::BitDepth;
  const auto make = [](BitDepth depth, bool translucent) {
    const auto format = patchy::with_bit_depth(patchy::PixelFormat::rgba8(), depth);
    patchy::Document document(21, 13, format);
    document.color_state().bit_depth = depth;
    patchy::PixelBuffer pixels(21, 13, format);
    for (std::int32_t y = 0; y < 13; ++y) {
      auto row = pixels.row(y);
      for (std::int32_t x = 0; x < 21; ++x) {
        const int values[4] = {x * 12 % 256, y * 19 % 256, (x * y) % 256, translucent && x >= 10 ? 96 + y : 255};
        for (int c = 0; c < 4; ++c) {
          if (depth == BitDepth::UInt8) {
            row[x * 4 + c] = static_cast<std::uint8_t>(values[c]);
          } else {
            reinterpret_cast<std::uint16_t*>(row.data())[x * 4 + c] = static_cast<std::uint16_t>(values[c] * 257);
          }
        }
      }
    }
    document.add_pixel_layer("Background", std::move(pixels));
    return document;
  };
  // 8-bit lossless: the identity matrix and full range give the exact pixels back, alpha too.
  {
    const auto document = make(BitDepth::UInt8, true);
    patchy::avif::WriteOptions options;
    options.lossless = true;
    options.speed = 10;
    const auto bytes = patchy::avif::write_avif(document, options);
    CHECK(patchy::avif::sniff(bytes));
    const auto reopened = patchy::avif::read_avif(bytes);
    CHECK(reopened.document.width() == 21 && reopened.document.height() == 13);
    const auto& back = std::as_const(reopened.document).layers().front().pixels();
    const auto& expected = std::as_const(document).layers().front().pixels();
    CHECK(back.data().size() == expected.data().size());
    if (back.data().size() == expected.data().size()) {
      CHECK(std::equal(back.data().begin(), back.data().end(), expected.data().begin()));
    }
  }
  // An opaque 8-bit lossy save: no alpha plane, colors within the codec's rounding.
  {
    const auto document = make(BitDepth::UInt8, false);
    patchy::avif::WriteOptions options;
    options.quality = 90;
    options.speed = 10;
    const auto bytes = patchy::avif::write_avif(document, options);
    const auto reopened = patchy::avif::read_avif(bytes);
    const auto& back = std::as_const(reopened.document).layers().front().pixels();
    const auto& expected = std::as_const(document).layers().front().pixels();
    int worst = 0;
    for (std::int32_t y = 0; y < 13; ++y) {
      for (std::int32_t x = 0; x < 21; ++x) {
        CHECK(back.pixel(x, y)[3] == 255);
        for (int c = 0; c < 3; ++c) {
          worst = std::max(worst, std::abs(static_cast<int>(back.pixel(x, y)[c]) - static_cast<int>(expected.pixel(x, y)[c])));
        }
      }
    }
    CHECK(worst <= 24);
  }
  // 16-bit documents write 12-bit samples and reopen as 16-bit (deep editing on) within the
  // 12-bit quantization step.
  if (patchy::deep_editing_enabled()) {
    const auto document = make(BitDepth::UInt16, true);
    patchy::avif::WriteOptions options;
    options.lossless = true;
    options.speed = 10;
    const auto bytes = patchy::avif::write_avif(document, options);
    const auto reopened = patchy::avif::read_avif(bytes);
    CHECK(std::as_const(reopened.document).color_state().bit_depth == BitDepth::UInt16);
    const auto* back = reinterpret_cast<const std::uint16_t*>(std::as_const(reopened.document).layers().front().pixels().data().data());
    const auto* expected = reinterpret_cast<const std::uint16_t*>(std::as_const(document).layers().front().pixels().data().data());
    int worst = 0;
    for (std::size_t i = 0; i < 21U * 13U * 4U; ++i) {
      worst = std::max(worst, std::abs(static_cast<int>(back[i]) - static_cast<int>(expected[i])));
    }
    CHECK(worst <= 16);
  }
  // The registry writer uses the defaults and the result opens.
  CHECK(handler->read(handler->write(make(BitDepth::UInt8, false))).document.width() == 21);
}

void avif_decodes_corpus_samples_if_available() {
  if (const auto reason = avif_decoder_missing_reason()) {
    patchy::test::skip(*reason);
  }
  // cgohlke/imagecodecs-samples (CC BY 4.0, untracked local fixtures): gray and RGB, with and
  // without alpha, 8 and 16-bit, stills and sequences.
  const auto directory = patchy::test::local_fixtures_root() / "imagecodecs-samples" / "images";
  patchy::test::skip_unless_exists(directory / "rgb_u2.avif");
  const bool deep = patchy::deep_editing_enabled();
  int decoded = 0;
  for (const auto& entry : std::filesystem::directory_iterator(directory)) {
    const auto name = entry.path().filename().string();
    if (!name.ends_with(".avif")) {
      continue;
    }
    const auto result = patchy::avif::read_avif_detailed(patchy::test::read_binary_file(entry.path()));
    const auto& document = result.read.document;
    CHECK(document.width() > 0 && document.height() > 0);
    const bool sixteen = name.find("_u2") != std::string::npos;
    CHECK(std::as_const(document).color_state().bit_depth ==
          (sixteen && deep ? patchy::BitDepth::UInt16 : patchy::BitDepth::UInt8));
    const bool frames = name.find("_frames") != std::string::npos;
    CHECK(frames ? result.frame_count > 1 : result.frame_count == 1);
    CHECK(std::as_const(document).layers().size() == result.frame_count);
    ++decoded;
  }
  CHECK(decoded == 12);
}

}  // namespace

std::vector<patchy::test::TestCase> flat_formats_misc_tests() {
  return {
      {"ico_reads_multi_size_and_round_trips_named_layers", ico_reads_multi_size_and_round_trips_named_layers},
      {"ico_transparent_pixels_round_trip_and_mask_fallback_applies",
       ico_transparent_pixels_round_trip_and_mask_fallback_applies},
      {"cur_round_trips_hotspot", cur_round_trips_hotspot},
      {"ico_writer_png_entry_for_256", ico_writer_png_entry_for_256},
      {"ico_reads_real_world_samples", ico_reads_real_world_samples},
      {"tga_reads_types_1_2_9_10_and_origin_flags", tga_reads_types_1_2_9_10_and_origin_flags},
      {"tga_writer_rle32_round_trips", tga_writer_rle32_round_trips},
      {"tga_palette_mode_writes_indexed", tga_palette_mode_writes_indexed},
      {"tga_reads_real_world_samples", tga_reads_real_world_samples},
      {"gif_lzw_round_trips_through_reference_decoder", gif_lzw_round_trips_through_reference_decoder},
      {"webp_animation_lossless_timing_loops_and_limits", webp_animation_lossless_timing_loops_and_limits},
      {"apng_encoder_writes_frame_chunks_in_sequence", apng_encoder_writes_frame_chunks_in_sequence},
      {"webp_animation_millisecond_tokens_preserve_gif_rounding", webp_animation_millisecond_tokens_preserve_gif_rounding},
      {"gif_encoder_bytes_are_stable", gif_encoder_bytes_are_stable},
      {"gif_document_write_quantizes_and_round_trips", gif_document_write_quantizes_and_round_trips},
      {"gif_quantize_default_options_keep_the_plain_writer_bytes", gif_quantize_default_options_keep_the_plain_writer_bytes},
      {"gif_quantize_respects_the_color_count", gif_quantize_respects_the_color_count},
      {"gif_quantize_diffusion_is_deterministic", gif_quantize_diffusion_is_deterministic},
      {"gif_quantize_large_image_is_pinned", gif_quantize_large_image_is_pinned},
      {"gif_quantize_fixed_palette_writes_only_its_colors", gif_quantize_fixed_palette_writes_only_its_colors},
      {"gif_quantize_fixed_palette_256_keeps_transparency", gif_quantize_fixed_palette_256_keeps_transparency},
      {"gif_animation_encodes_frames_delays_and_loop", gif_animation_encodes_frames_delays_and_loop},
      {"gif_layer_name_delay_token_round_trips", gif_layer_name_delay_token_round_trips},
      {"sniff_openable_image_format_names_what_patchy_opens", sniff_openable_image_format_names_what_patchy_opens},
      {"undecodable_image_diagnosis_names_the_real_reason", undecodable_image_diagnosis_names_the_real_reason},
      {"hdr_rgbe_round_trips_linear_values", hdr_rgbe_round_trips_linear_values},
      {"exr_round_trips_float_rgba", exr_round_trips_float_rgba},
      {"jp2_round_trips_losslessly_at_8_and_16_bits", jp2_round_trips_losslessly_at_8_and_16_bits},
      {"jp2_lossy_save_follows_its_quality_and_lossless_stays_byte_identical",
       jp2_lossy_save_follows_its_quality_and_lossless_stays_byte_identical},
      {"jp2_pdf_streams_are_deterministic_and_reopen_through_the_pdf_reader",
       jp2_pdf_streams_are_deterministic_and_reopen_through_the_pdf_reader},
      {"jpeg_deep_reads_12bit_and_lossless_fixtures", jpeg_deep_reads_12bit_and_lossless_fixtures},
      {"avif_decodes_synthetic_still_and_rejects_damage", avif_decodes_synthetic_still_and_rejects_damage},
      {"avif_imports_image_sequence_frames_as_layers", avif_imports_image_sequence_frames_as_layers},
      {"avif_decodes_corpus_samples_if_available", avif_decodes_corpus_samples_if_available},
      {"avif_round_trips_losslessly_and_lossy_through_libaom", avif_round_trips_losslessly_and_lossy_through_libaom},
      {"aseprite_imports_layers_groups_and_palette", aseprite_imports_layers_groups_and_palette},
      {"aseprite_indexed_transparent_index", aseprite_indexed_transparent_index},
      {"aseprite_animation_plays_linked_cels_with_frame_palette_and_timing",
       aseprite_animation_plays_linked_cels_with_frame_palette_and_timing},
      {"aseprite_animation_rejects_damaged_later_frames", aseprite_animation_rejects_damaged_later_frames},
      {"aseprite_animation_forward_link_obeys_cel_z_index", aseprite_animation_forward_link_obeys_cel_z_index},
      {"aseprite_rejects_adobe_swatch_ase", aseprite_rejects_adobe_swatch_ase},
      {"aseprite_write_read_round_trips_layers_and_palette", aseprite_write_read_round_trips_layers_and_palette},
      {"aseprite_out_of_range_child_level_lands_at_root", aseprite_out_of_range_child_level_lands_at_root},
      {"aseprite_rejects_cel_chunk_shorter_than_its_header", aseprite_rejects_cel_chunk_shorter_than_its_header},
      {"aseprite_blend_modes_match_aseprite_render", aseprite_blend_modes_match_aseprite_render},
      {"aseprite_tilemaps_render_flips_bounds_and_linked_cels", aseprite_tilemaps_render_flips_bounds_and_linked_cels},
      {"aseprite_native_blends_keep_editable_cels_and_psd_save_choices", aseprite_native_blends_keep_editable_cels_and_psd_save_choices},
      {"aseprite_tilemaps_handle_legacy_empty_and_external_tilesets", aseprite_tilemaps_handle_legacy_empty_and_external_tilesets},
      {"aseprite_tilemaps_apply_current_frame_palette_to_links", aseprite_tilemaps_apply_current_frame_palette_to_links},
      {"psd_round_trips_new_blend_modes", psd_round_trips_new_blend_modes},
      {"pcx_reads_8bit_indexed_and_24bit_rle", pcx_reads_8bit_indexed_and_24bit_rle},
      {"pcx_write_read_round_trips", pcx_write_read_round_trips},
      {"ilbm_reads_planar_masked_body", ilbm_reads_planar_masked_body},
      {"ilbm_rejects_ham_with_message", ilbm_rejects_ham_with_message},
      {"ilbm_write_read_round_trips_indexed", ilbm_write_read_round_trips_indexed},
  };
}
