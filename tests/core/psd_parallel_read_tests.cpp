// A PSD/PSB read is the same document whatever the number of decode threads
// (docs/performance-psd-open.md): synthetic files over the color modes, depths, compressions
// and both containers, damaged and cut-short files included, read with one thread and several.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "formats/miniz/miniz.h"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"
#include "core_test_support.hpp"
#include "psd_load_digest.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;
using patchy::psd::BigEndianWriter;
using patchy::test::write_ascii4;

constexpr std::uint16_t kGray = 1;
constexpr std::uint16_t kRgb = 3;
constexpr std::uint16_t kCmyk = 4;
constexpr std::uint16_t kLab = 9;
constexpr std::uint16_t kRaw = 0;
constexpr std::uint16_t kRle = 1;
constexpr std::uint16_t kZip = 2;
constexpr std::uint16_t kZipPrediction = 3;

std::uint64_t splitmix64(std::uint64_t& state) {
  state += 0x9E3779B97F4A7C15ULL;
  auto z = state;
  z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31U);
}

// One channel's samples, big-endian at the file's depth: ramps with runs and noise, so that
// PackBits rows hold both kinds of packet.
Bytes plane_samples(std::int32_t width, std::int32_t height, std::uint16_t depth, std::uint64_t seed) {
  BigEndianWriter plane;
  auto state = seed;
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const auto noise = (x / 16) % 3 == 0 ? static_cast<std::uint32_t>(splitmix64(state) & 0x3FFFU) : 0U;
      const auto value =
          (static_cast<std::uint32_t>(x / 24 * 1777 + y * 131) + noise + static_cast<std::uint32_t>(seed)) & 0xFFFFU;
      if (depth == 8) {
        plane.write_u8(static_cast<std::uint8_t>(value >> 8U));
      } else if (depth == 16) {
        plane.write_u16(static_cast<std::uint16_t>(value));
      } else {
        const float sample = static_cast<float>(value) / 65535.0F;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &sample, sizeof(bits));
        plane.write_u32(bits);
      }
    }
  }
  return plane.bytes();
}

Bytes deflated(std::span<const std::uint8_t> raw) {
  Bytes compressed(mz_compressBound(static_cast<mz_ulong>(raw.size())));
  auto length = static_cast<mz_ulong>(compressed.size());
  CHECK(mz_compress(compressed.data(), &length, raw.data(), static_cast<mz_ulong>(raw.size())) == MZ_OK);
  compressed.resize(length);
  return compressed;
}

// Photoshop's "zip with prediction" input: each row's samples as differences; a 32-bit row is
// split into its four byte planes first.
Bytes predicted(Bytes samples, std::size_t row_bytes, std::uint16_t depth) {
  for (std::size_t start = 0; start + row_bytes <= samples.size() && row_bytes > 0; start += row_bytes) {
    auto* row = samples.data() + start;
    if (depth == 16) {
      for (std::size_t i = row_bytes - 2U; i >= 2U; i -= 2U) {
        const auto here = static_cast<std::uint32_t>(row[i]) << 8U | row[i + 1U];
        const auto before = static_cast<std::uint32_t>(row[i - 2U]) << 8U | row[i - 1U];
        const auto difference = here - before;
        row[i] = static_cast<std::uint8_t>(difference >> 8U);
        row[i + 1U] = static_cast<std::uint8_t>(difference);
      }
      continue;
    }
    if (depth == 32) {
      const Bytes copy(row, row + row_bytes);
      const auto count = row_bytes / 4U;
      for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t plane = 0; plane < 4U; ++plane) {
          row[plane * count + i] = copy[i * 4U + plane];
        }
      }
    }
    for (std::size_t i = row_bytes - 1U; i >= 1U; --i) {
      row[i] = static_cast<std::uint8_t>(row[i] - row[i - 1U]);
    }
  }
  return samples;
}

using DamageRow = void (*)(std::int32_t row, Bytes& encoded);

struct TestLayer {
  std::string name;
  patchy::Rect bounds;
  std::optional<patchy::Rect> user_mask;
};

struct TestFile {
  std::uint16_t color_mode{kRgb};
  std::uint16_t depth{8};
  std::uint16_t compression{kRle};
  bool large{false};
  std::vector<TestLayer> layers;
  DamageRow damage{nullptr};  // rewrites PackBits rows of the first layer's second channel
};

Bytes encoded_channel(const TestFile& file, std::int32_t width, std::int32_t height, std::uint64_t seed,
                      bool damage) {
  BigEndianWriter channel;
  channel.write_u16(file.compression);
  auto samples = plane_samples(width, height, file.depth, seed);
  const auto row_bytes = static_cast<std::size_t>(width) * (file.depth / 8U);
  if (file.compression == kRaw) {
    channel.write_bytes(samples);
  } else if (file.compression == kRle) {
    std::vector<Bytes> rows;
    for (std::int32_t y = 0; y < height; ++y) {
      rows.push_back(patchy::psd::encode_packbits_row(
          std::span(samples).subspan(static_cast<std::size_t>(y) * row_bytes, row_bytes)));
      if (damage) {
        file.damage(y, rows.back());
      }
    }
    for (const auto& row : rows) {
      if (file.large) {
        channel.write_u32(static_cast<std::uint32_t>(row.size()));
      } else {
        channel.write_u16(static_cast<std::uint16_t>(row.size()));
      }
    }
    for (const auto& row : rows) {
      channel.write_bytes(row);
    }
  } else {
    channel.write_bytes(deflated(file.compression == kZip ? samples : predicted(samples, row_bytes, file.depth)));
  }
  return channel.bytes();
}

struct BuiltFile {
  Bytes bytes;
  std::size_t channel_data_begin{0};
  std::size_t channel_data_end{0};
};

BuiltFile build(const TestFile& file, std::int32_t width, std::int32_t height) {
  const int color_channels = file.color_mode == kGray ? 1 : file.color_mode == kCmyk ? 4 : 3;
  const auto write_length = [&](BigEndianWriter& writer, std::size_t length) {
    if (file.large) {
      writer.write_u32(0);
    }
    writer.write_u32(static_cast<std::uint32_t>(length));
  };
  BigEndianWriter info;
  info.write_u16(static_cast<std::uint16_t>(file.layers.size()));
  std::vector<Bytes> channel_data;
  std::uint64_t seed = 1000;
  for (std::size_t index = 0; index < file.layers.size(); ++index) {
    const auto& layer = file.layers[index];
    std::vector<std::pair<std::int16_t, Bytes>> channels;
    for (int channel = -1; channel < color_channels; ++channel) {
      channels.emplace_back(static_cast<std::int16_t>(channel),
                            encoded_channel(file, layer.bounds.width, layer.bounds.height, seed++,
                                            file.damage != nullptr && index == 0 && channel == 0));
    }
    BigEndianWriter extra;
    if (layer.user_mask.has_value()) {
      const auto& mask = *layer.user_mask;
      channels.emplace_back(std::int16_t{-2}, encoded_channel(file, mask.width, mask.height, seed++, false));
      extra.write_u32(20);
      extra.write_u32(static_cast<std::uint32_t>(mask.y));
      extra.write_u32(static_cast<std::uint32_t>(mask.x));
      extra.write_u32(static_cast<std::uint32_t>(mask.y + mask.height));
      extra.write_u32(static_cast<std::uint32_t>(mask.x + mask.width));
      extra.write_u8(255);
      extra.write_u8(0);
      extra.write_u16(0);
    } else {
      extra.write_u32(0);
    }
    extra.write_u32(0);  // no blending ranges
    patchy::test::write_pascal_padded(extra, layer.name, 4);

    info.write_u32(static_cast<std::uint32_t>(layer.bounds.y));
    info.write_u32(static_cast<std::uint32_t>(layer.bounds.x));
    info.write_u32(static_cast<std::uint32_t>(layer.bounds.y + layer.bounds.height));
    info.write_u32(static_cast<std::uint32_t>(layer.bounds.x + layer.bounds.width));
    info.write_u16(static_cast<std::uint16_t>(channels.size()));
    for (auto& [id, data] : channels) {
      info.write_u16(static_cast<std::uint16_t>(id));
      write_length(info, data.size());
      channel_data.push_back(std::move(data));
    }
    write_ascii4(info, "8BIM");
    write_ascii4(info, "norm");
    info.write_u8(200);
    info.write_u8(0);
    info.write_u8(0);
    info.write_u8(0);
    info.write_u32(static_cast<std::uint32_t>(extra.bytes().size()));
    info.write_bytes(extra.bytes());
  }
  const auto records_size = info.bytes().size();
  for (const auto& data : channel_data) {
    info.write_bytes(data);
  }
  const auto channel_bytes = info.bytes().size() - records_size;
  while (info.bytes().size() % 4U != 0U) {
    info.write_u8(0);
  }

  BigEndianWriter section;
  std::size_t info_offset = 0;
  if (file.depth == 8) {
    write_length(section, info.bytes().size());
    info_offset = section.bytes().size();
    section.write_bytes(info.bytes());
    section.write_u32(0);
  } else {
    write_length(section, 0);
    section.write_u32(0);
    write_ascii4(section, "8BIM");
    if (file.depth == 16) {
      write_ascii4(section, "Lr16");
    } else {
      write_ascii4(section, "Lr32");
    }
    write_length(section, info.bytes().size());
    info_offset = section.bytes().size();
    section.write_bytes(info.bytes());
  }

  BigEndianWriter writer;
  patchy::psd::write_header(
      writer, patchy::psd::Header{file.large, static_cast<std::uint16_t>(color_channels),
                                  static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(width), file.depth,
                                  file.color_mode});
  writer.write_u32(0);
  writer.write_u32(0);
  write_length(writer, section.bytes().size());
  const auto section_offset = writer.bytes().size();
  writer.write_bytes(section.bytes());
  writer.write_u16(kRaw);
  for (int channel = 0; channel < color_channels; ++channel) {
    writer.write_bytes(plane_samples(width, height, file.depth, 77U + static_cast<std::uint64_t>(channel)));
  }
  const auto begin = section_offset + info_offset + records_size;
  return BuiltFile{writer.bytes(), begin, begin + channel_bytes};
}

struct Outcome {
  std::string text;  // the document's digest, or the exception
  std::vector<std::string> notices;
  std::optional<patchy::Document> document;
};

Outcome read_with(std::span<const std::uint8_t> bytes, int workers, bool keep_depth) {
  Outcome outcome;
  patchy::psd::ReadOptions options;
  options.decode_workers = workers;
  options.keep_bit_depth = keep_depth;
  options.retain_flat_composite = true;
  options.notices = &outcome.notices;
  try {
    outcome.document = patchy::psd::DocumentIo::read(bytes, options);
    std::ostringstream text;
    text << "digest " << std::hex << patchy::test::psd_load_digest(*outcome.document, outcome.notices);
    outcome.text = text.str();
  } catch (const std::runtime_error& error) {
    outcome.text = std::string("runtime_error: ") + error.what();
  } catch (const std::exception& error) {
    outcome.text = std::string("exception: ") + error.what();
  }
  return outcome;
}

// Under node every thread the web suite starts keeps its worker, about 19 MB, until the process
// ends: a finished one is only reused once the main thread is idle, which a test never is. The
// whole random damage test left 2000 of them and ran out of memory, so the web suite reads with
// two workers only and takes fewer damaged files. The app stays within its pool (worker_budget.hpp).
#if defined(__EMSCRIPTEN__)
constexpr std::array kWorkerCounts{2};
constexpr int kDamageRounds = 6;
#else
constexpr std::array kWorkerCounts{2, 7};
constexpr int kDamageRounds = 24;
#endif

bool same_for_every_worker_count(std::span<const std::uint8_t> bytes, bool keep_depth, const std::string& label,
                                 Outcome* serial = nullptr) {
  auto expected = read_with(bytes, 1, keep_depth);
  bool same = true;
  for (const int workers : kWorkerCounts) {
    const auto actual = read_with(bytes, workers, keep_depth);
    if (actual.text != expected.text) {
      std::cout << "  " << label << ", " << workers << " workers: " << actual.text << ", expected "
                << expected.text << '\n';
      same = false;
    }
  }
  if (serial != nullptr) {
    *serial = std::move(expected);
  }
  return same;
}

// A layer larger than one row task beside small, empty, off-canvas and masked ones.
std::vector<TestLayer> mixed_layers() {
  return {TestLayer{"Large", {3, 5, 700, 560}, patchy::Rect{10, 12, 600, 400}},
          TestLayer{"Small", {40, 30, 37, 21}, std::nullopt},
          TestLayer{"Empty", {0, 0, 0, 0}, std::nullopt},
          TestLayer{"Off canvas", {-120, 500, 260, 300}, patchy::Rect{-20, 480, 90, 33}},
          TestLayer{"Pixel", {9, 9, 1, 1}, std::nullopt}};
}

std::string file_label(const TestFile& file) {
  return "mode " + std::to_string(file.color_mode) + ", " + std::to_string(file.depth) + "-bit, compression " +
         std::to_string(file.compression) + (file.large ? ", PSB" : ", PSD");
}

void psd_parallel_read_matches_one_thread_for_every_mode_and_depth() {
  int variant = 0;
  for (const auto mode : {kRgb, kCmyk, kGray, kLab}) {
    for (const std::uint16_t depth : {std::uint16_t{8}, std::uint16_t{16}, std::uint16_t{32}}) {
      if (depth == 32 && (mode == kCmyk || mode == kLab)) {
        continue;  // Photoshop has no such files
      }
      // Whether a layer's planes were stored raw, packed or zipped, they are the same pixels.
      std::vector<std::vector<std::uint64_t>> layer_digests;
      for (const auto compression : {kRaw, kRle, kZip, kZipPrediction}) {
        TestFile file{mode, depth, compression, variant++ % 2 != 0, mixed_layers()};
        const auto built = build(file, 720, 600);
        for (const bool keep_depth : {false, true}) {
          if (keep_depth && depth == 8) {
            continue;
          }
          Outcome serial;
          CHECK(same_for_every_worker_count(built.bytes, keep_depth, file_label(file), &serial));
          CHECK(serial.document.has_value());
          if (!serial.document.has_value()) {
            std::cout << "  " << file_label(file) << ": " << serial.text << '\n';
            continue;
          }
          const auto& layers = std::as_const(*serial.document).layers();
          CHECK(layers.size() == file.layers.size());
          CHECK(layers.front().mask().has_value());
          if (keep_depth) {
            continue;
          }
          std::vector<std::uint64_t> digests;
          for (const auto& layer : layers) {
            patchy::test::LoadDigest digest;
            digest.pixels(layer.pixels());
            if (layer.mask().has_value()) {
              digest.pixels(layer.mask()->pixels);
            }
            digests.push_back(digest.value());
          }
          layer_digests.push_back(std::move(digests));
          if (mode == kRgb && depth == 8) {
            const auto red = plane_samples(700, 560, 8, 1001);
            const auto alpha = plane_samples(700, 560, 8, 1000);
            const auto* pixel = layers.front().pixels().pixel(699, 559);
            CHECK(pixel[0] == red.back() && pixel[3] == alpha.back());
          }
        }
      }
      for (const auto& digests : layer_digests) {
        CHECK(digests == layer_digests.front());
      }
    }
  }
}

// PackBits rows that run over, stop early, are empty or claim more than they hold: the same
// rows recover the same way, and the count in the note does not depend on the threads.
void psd_parallel_read_counts_damaged_rows_like_one_thread() {
  const DamageRow damage = [](std::int32_t row, Bytes& encoded) {
    switch (row % 40) {
      case 3:
        encoded = {0xFBU, 200U, 0x01U, 7U, 8U};
        break;
      case 11:
        encoded.resize(encoded.size() / 2U);
        break;
      case 17:
        encoded.clear();
        break;
      case 29:
        encoded.insert(encoded.end(), {0x81U, 9U, 0x02U, 1U, 2U, 3U});
        break;
      default:
        break;
    }
  };
  for (const bool large : {false, true}) {
    for (const std::uint16_t depth : {std::uint16_t{8}, std::uint16_t{16}}) {
      TestFile file{kRgb, depth, kRle, large, mixed_layers(), damage};
      const auto built = build(file, 720, 600);
      Outcome serial;
      CHECK(same_for_every_worker_count(built.bytes, true, "damaged rows, " + file_label(file), &serial));
      CHECK(serial.document.has_value());
      // 560 rows hold 14 of each kind; bytes left over after a full row are not damage.
      CHECK(std::any_of(serial.notices.begin(), serial.notices.end(), [](const std::string& notice) {
        return notice.find("damaged") != std::string::npos && notice.starts_with("42 ");
      }));
    }
  }
}

// A file whose layer data ends early, in the middle of any channel, or a channel that lies
// about its length: the same error, or the same recovered document.
void psd_parallel_read_handles_cut_short_layer_data_like_one_thread() {
  int refused = 0;
  for (const auto compression : {kRaw, kRle, kZip, kZipPrediction}) {
    const TestFile file{kRgb, 8, compression, false,
                        {TestLayer{"First", {0, 0, 640, 500}, patchy::Rect{0, 0, 200, 100}},
                         TestLayer{"Second", {8, 8, 300, 200}, std::nullopt},
                         TestLayer{"Third", {2, 2, 60, 50}, std::nullopt}}};
    const auto built = build(file, 640, 500);
    const auto length = built.channel_data_end - built.channel_data_begin;
    for (const std::size_t kept : {std::size_t{0}, std::size_t{1}, length / 7U, length / 2U, length - 1U}) {
      // The file itself ends there.
      const auto cut = std::span(built.bytes).first(built.channel_data_begin + kept);
      Outcome serial;
      CHECK(same_for_every_worker_count(cut, false, "cut file, " + file_label(file), &serial));
      refused += serial.document.has_value() ? 0 : 1;
      // The bytes went missing, and the lengths in front of the section were fixed up for it.
      auto shortened = Bytes(cut.begin(), cut.end());
      shortened.insert(shortened.end(), built.bytes.begin() + static_cast<std::ptrdiff_t>(built.channel_data_end),
                       built.bytes.end());
      const auto lower_length = [&](std::size_t offset) {
        const auto value = patchy::test::read_u32_be_at(shortened, offset) - static_cast<std::uint32_t>(length - kept);
        for (std::size_t i = 0; i < 4U; ++i) {
          shortened[offset + i] = static_cast<std::uint8_t>(value >> (24U - 8U * i));
        }
      };
      lower_length(34);  // layer and mask section: header 26, two empty sections of 4
      lower_length(38);  // layer info
      CHECK(same_for_every_worker_count(shortened, false, "short section, " + file_label(file)));
    }
  }
  CHECK(refused == 20);
}

// Random damage anywhere in the layer section. What it does to the file is the file's
// business; no worker may turn it into another result, or into an exception nobody catches.
void psd_parallel_read_survives_random_damage() {
  std::uint64_t state = 876;
  int opened = 0;
  for (const auto compression : {kRaw, kRle, kZip, kZipPrediction}) {
    for (const std::uint16_t depth : {std::uint16_t{8}, std::uint16_t{16}}) {
      const TestFile file{kRgb, depth, compression, depth == 16,
                          {TestLayer{"One", {0, 0, 90, 64}, patchy::Rect{4, 4, 40, 30}},
                           TestLayer{"Two", {10, 10, 33, 47}, std::nullopt},
                           TestLayer{"Three", {-5, 60, 80, 20}, std::nullopt}}};
      const auto built = build(file, 96, 96);
      for (int round = 0; round < kDamageRounds; ++round) {
        auto bytes = built.bytes;
        const auto from = round % 2 == 0 ? built.channel_data_begin : std::size_t{34};
        const auto changes = 1U + splitmix64(state) % 4U;
        for (std::uint64_t i = 0; i < changes; ++i) {
          bytes[from + splitmix64(state) % (built.channel_data_end - from)] =
              static_cast<std::uint8_t>(splitmix64(state));
        }
        Outcome serial;
        CHECK(same_for_every_worker_count(bytes, true, "random damage, " + file_label(file), &serial));
        opened += serial.document.has_value() ? 1 : 0;
      }
    }
  }
  CHECK(opened * 24 > 40 * kDamageRounds);
}

patchy::VectorPath test_path(double left, double top, double right, double bottom) {
  patchy::PathSubpath subpath;
  const auto corner = [&](double x, double y) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    subpath.anchors.push_back(anchor);
  };
  corner(left, top);
  corner(right, top + 3.4);
  corner(right - 9.2, bottom);
  corner(left + 2.7, bottom - 5.1);
  subpath.closed = true;
  patchy::VectorPath path;
  path.subpaths.push_back(std::move(subpath));
  return path;
}

patchy::VectorShapeContent gradient_shape(double left, double top, double right, double bottom, float end_opacity) {
  patchy::VectorShapeContent content;
  content.path = test_path(left, top, right, bottom);
  content.fill.kind = patchy::VectorFillKind::Gradient;
  content.fill.gradient.color_stops = {patchy::GradientColorStop{0.0F, {200, 30, 30}, 0.5F},
                                       patchy::GradientColorStop{1.0F, {30, 30, 200}, 0.5F}};
  content.fill.gradient.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F},
                                       patchy::GradientAlphaStop{1.0F, end_opacity, 0.5F}};
  content.stroke.enabled = false;
  return content;
}

// Shape layers and vector masks are drawn on several threads once the layers are read.
void psd_parallel_read_draws_vector_layers_like_one_thread() {
  patchy::Document document(420, 360, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(420, 360, 250, 250, 250, 255));
  for (int i = 0; i < 40; ++i) {
    const double x = (i % 8) * 50.0 + 4.3;
    const double y = (i / 8) * 68.0 + 2.6;
    patchy::Layer shape(document.allocate_layer_id(), "Shape " + std::to_string(i), patchy::PixelBuffer());
    auto content = gradient_shape(x, y, x + 60.0, y + 70.0, i % 3 == 0 ? 0.25F : 1.0F);
    if (i % 4 == 1) {
      content.fill.kind = patchy::VectorFillKind::Solid;
      content.fill.color = patchy::RgbColor{static_cast<std::uint8_t>(i * 5), 90, 40};
    }
    if (i % 5 == 2) {
      content.density = 140;  // the reader draws these from their path
    } else if (i % 5 == 3) {
      content.feather = 2.5;
    }
    if (i % 7 == 0) {
      content.stroke.enabled = true;
      content.stroke.width = 3.0;
      content.stroke.content.kind = patchy::VectorFillKind::Solid;
      content.stroke.content.color = patchy::RgbColor{10, 60, 10};
    }
    shape.set_vector_shape(content);
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(420, 360), nullptr);
    document.add_layer(std::move(shape));
    patchy::Layer masked(document.allocate_layer_id(), "Masked " + std::to_string(i),
                         patchy::test::solid_rgba(70, 60, 20, static_cast<std::uint8_t>(i * 6), 80, 255));
    masked.set_bounds(patchy::Rect{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 70, 60});
    patchy::LayerVectorMask mask;
    mask.path = test_path(x + 5.0, y + 4.0, x + 52.0, y + 48.0);
    mask.feather = i % 6 == 0 ? 3.0 : 0.0;
    mask.inverted = i % 9 == 0;
    masked.set_vector_mask(mask);
    patchy::update_vector_mask_raster(masked, patchy::Rect::from_size(420, 360));
    document.add_layer(std::move(masked));
  }
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, {});
  Outcome serial;
  CHECK(same_for_every_worker_count(bytes, false, "vector layers", &serial));
  CHECK(serial.document.has_value());
  int shapes = 0;
  int masks = 0;
  int mattes = 0;
  for (const auto& layer : std::as_const(*serial.document).layers()) {
    const auto* shape = layer.vector_shape();
    shapes += shape != nullptr ? 1 : 0;
    mattes += shape != nullptr && !shape->effect_matte_cache.empty() ? 1 : 0;
    masks += layer.vector_mask() != nullptr && !layer.vector_mask()->cache.empty() ? 1 : 0;
  }
  CHECK(shapes == 40);
  CHECK(masks == 40);
  CHECK(mattes > 4);
}

// The silhouette worked out from a gradient's coverage is the one drawing the gradient gives.
void vector_effect_matte_from_coverage_matches_the_drawn_gradient() {
  const auto canvas = patchy::Rect::from_size(180, 140);
  int with_matte = 0;
  int without = 0;
  const auto check = [&](const patchy::VectorShapeContent& content) {
    patchy::Layer layer(7, "Gradient", patchy::PixelBuffer());
    layer.set_vector_shape(content);
    patchy::update_vector_shape_raster(layer, canvas, nullptr);
    const auto drawn = std::as_const(layer).vector_shape()->effect_matte_cache;
    auto cleared = *std::as_const(layer).vector_shape();
    cleared.effect_matte_cache = patchy::PixelBuffer();
    layer.set_vector_shape(std::move(cleared));
    patchy::refresh_vector_shape_effect_matte(layer, canvas);
    const auto& refreshed = std::as_const(layer).vector_shape()->effect_matte_cache;
    CHECK(refreshed.width() == drawn.width() && refreshed.height() == drawn.height());
    const auto actual = refreshed.data();
    const auto expected = std::as_const(drawn).data();
    CHECK(std::equal(actual.begin(), actual.end(), expected.begin(), expected.end()));
    ++(drawn.empty() ? without : with_matte);
  };
  for (const auto method : {patchy::GradientInterpolationMethod::Classic, patchy::GradientInterpolationMethod::Smooth,
                            patchy::GradientInterpolationMethod::Stripes}) {
    for (const float opacity : {1.0F, 0.999F, 0.5F, 0.0F}) {
      for (const bool aligned : {false, true}) {
        auto content = gradient_shape(12.3, 9.8, 150.6, 120.2, opacity);
        content.fill.gradient.interpolation = method;
        content.fill.gradient.align_with_layer = aligned;
        content.fill.gradient.angle_degrees = 35.0F;
        check(content);
        content.fill.gradient.type = patchy::LayerStyleGradientType::Radial;
        check(content);
        content.path_inverted = true;
        check(content);
        content.path_inverted = false;
        content.path_disabled = true;
        check(content);
        content.path_disabled = false;
        content.path = test_path(-60.5, -40.0, 240.0, 90.0);  // past the canvas
        check(content);
      }
    }
  }
  auto stroked = gradient_shape(12.3, 9.8, 150.6, 120.2, 0.3F);
  stroked.stroke.enabled = true;
  stroked.stroke.width = 4.0;
  stroked.stroke.content.kind = patchy::VectorFillKind::Solid;
  check(stroked);
  auto unfilled = gradient_shape(12.3, 9.8, 150.6, 120.2, 0.3F);
  unfilled.stroke.fill_enabled = false;
  check(unfilled);
  auto noise = gradient_shape(12.3, 9.8, 150.6, 120.2, 1.0F);
  noise.fill.gradient.form = patchy::GradientDefinitionForm::Noise;
  noise.fill.gradient.noise.seed = 9;
  check(noise);
  noise.fill.gradient.noise.add_transparency = true;
  check(noise);
  CHECK(with_matte > 40 && without > 25);
}

void psd_decode_strips_cover_every_row_and_rethrow() {
  for (const int workers : {1, 2, 5, 64}) {
    const patchy::psd::ScopedPsdDecodeWorkers scope(workers);
    CHECK(patchy::psd::psd_decode_workers(1) == workers);
    for (const std::size_t rows : {std::size_t{0}, std::size_t{1}, std::size_t{4}, std::size_t{37}}) {
      std::vector<std::atomic<int>> seen(rows);
      patchy::psd::for_each_decode_strip(rows, 1, [&](std::size_t begin, std::size_t end) {
        for (auto row = begin; row < end; ++row) {
          ++seen[row];
        }
      });
      CHECK(std::all_of(seen.begin(), seen.end(), [](const std::atomic<int>& count) { return count == 1; }));
    }
    std::string caught;
    try {
      patchy::psd::for_each_decode_strip(37, 1, [](std::size_t begin, std::size_t end) {
        if (begin <= 20 && end > 20) {
          throw std::runtime_error("row 20");
        }
      });
    } catch (const std::runtime_error& error) {
      caught = error.what();
    }
    CHECK(caught == "row 20");
  }
  // Without a count set, little data stays on the calling thread.
  CHECK(patchy::psd::psd_decode_workers(1024) == 1);
}

// A read looks each font name up once; the answer is the one a lookup without the read gives.
void psd_font_names_resolve_the_same_inside_a_read() {
  const std::array<std::string, 5> names{"ArialMT", "Arial-BoldItalicMT", "TimesNewRomanPS-BoldMT",
                                         "PatchyNoSuchFont-Bold", ""};
  std::vector<patchy::psd::ResolvedPhotoshopFont> outside;
  for (const auto& name : names) {
    outside.push_back(patchy::psd::resolve_photoshop_font_name(name));
  }
  const patchy::psd::ScopedPhotoshopFontNames scope;
  for (int pass = 0; pass < 2; ++pass) {
    for (std::size_t i = 0; i < names.size(); ++i) {
      const auto inside = patchy::psd::resolve_photoshop_font_name(names[i]);
      CHECK(inside.family == outside[i].family && inside.style == outside[i].style);
      CHECK(inside.bold == outside[i].bold && inside.italic == outside[i].italic);
    }
  }
}

}  // namespace

std::vector<patchy::test::TestCase> psd_parallel_read_tests() {
  return {
      {"psd_parallel_read_matches_one_thread_for_every_mode_and_depth",
       psd_parallel_read_matches_one_thread_for_every_mode_and_depth},
      {"psd_parallel_read_counts_damaged_rows_like_one_thread",
       psd_parallel_read_counts_damaged_rows_like_one_thread},
      {"psd_parallel_read_handles_cut_short_layer_data_like_one_thread",
       psd_parallel_read_handles_cut_short_layer_data_like_one_thread},
      {"psd_parallel_read_survives_random_damage", psd_parallel_read_survives_random_damage},
      {"psd_parallel_read_draws_vector_layers_like_one_thread",
       psd_parallel_read_draws_vector_layers_like_one_thread},
      {"vector_effect_matte_from_coverage_matches_the_drawn_gradient",
       vector_effect_matte_from_coverage_matches_the_drawn_gradient},
      {"psd_decode_strips_cover_every_row_and_rethrow", psd_decode_strips_cover_every_row_and_rethrow},
      {"psd_font_names_resolve_the_same_inside_a_read", psd_font_names_resolve_the_same_inside_a_read},
  };
}
