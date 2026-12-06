#pragma once

// Synthetic Photoshop PDFs (docs/pdf-photoshop-layers.md): a one-page PDF whose page carries
// /PieceInfo /AdobePhotoshop /Private with the image resources, the layer data (the tagged
// blocks tests/layered_tiff_fixture.hpp builds for a layered TIFF) and a flattened picture,
// the way Photoshop's "Preserve Photoshop Editing Capabilities" writes them. Byte by byte,
// with the cross-reference offsets computed.

#include "layered_tiff_fixture.hpp"

#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "formats/miniz/miniz.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy::test::photoshop_pdf {

inline std::string deflate(std::span<const std::uint8_t> data, bool end_marker = true) {
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(data.size()));
  std::string out(bound, '\0');
  mz_compress(reinterpret_cast<unsigned char*>(out.data()), &bound, data.data(), static_cast<mz_ulong>(data.size()));
  out.resize(bound);
  if (!end_marker && out.size() > 4U) {
    out.resize(out.size() - 4U);  // the Adler-32 that closes a zlib stream
  }
  return out;
}

// The one image resource the layered TIFF fixture carries: resolution, 72 pixels per inch.
inline std::vector<std::uint8_t> resolution_72() {
  layered_tiff::Encoder resources{false, {}};
  resources.raw(std::array<std::uint8_t, 4>{'8', 'B', 'I', 'M'});
  resources.u16(1005);
  resources.u16(0);
  resources.u32(16);
  resources.u32(72U << 16U);
  resources.u16(1);
  resources.u16(1);
  resources.u32(72U << 16U);
  resources.u16(1);
  resources.u16(1);
  return resources.bytes;
}

// The tagged blocks alone: a layered TIFF's tag 37724 without its 36-byte header.
inline std::vector<std::uint8_t> layer_blocks(const std::vector<layered_tiff::LayerSpec>& layers, int depth,
                                              bool merged_transparency = false) {
  const auto data = layered_tiff::source_data(false, layers, depth, merged_transparency);
  return std::vector<std::uint8_t>(data.begin() + 36, data.end());
}

inline void append_block(std::vector<std::uint8_t>& blocks, std::string_view key,
                         const std::vector<std::uint8_t>& payload) {
  layered_tiff::Encoder out{false, std::move(blocks)};
  out.pad_to(4);
  layered_tiff::tagged_block(out, key, payload);
  out.pad_to(4);
  blocks = std::move(out.bytes);
}

// One saved channel of an 'Alph' block.
struct SavedChannelSpec {
  std::u16string name{u"Alpha 1"};
  std::string kind{"prot"};  // 'prot' masked areas, 'sele' selected areas, 'spot'
  std::uint8_t opacity{128};
  std::uint32_t id{3};
  bool white_outside{false};
  // The stored rectangle; left == right for a channel that is one flat value.
  std::int32_t top{0};
  std::int32_t left{0};
  std::int32_t bottom{0};
  std::int32_t right{0};
  std::uint16_t compression{1};  // 0 raw, 1 PackBits
  std::uint8_t value{255};       // every stored sample (both bytes at 16 bits)
};

inline std::vector<std::uint8_t> saved_channels_block(const std::vector<SavedChannelSpec>& channels, int depth,
                                                      std::uint32_t color_channels = 3) {
  layered_tiff::Encoder out{false, {}};
  out.u32(color_channels + channels.size());
  out.u32(channels.size());
  std::uint32_t index = color_channels;
  for (const auto& channel : channels) {
    layered_tiff::Encoder record{false, {}};
    record.u32(index++);
    record.u32(channel.white_outside ? 0xFFFFFFFFU : 0U);
    const auto sub_block = [&record](std::string_view key, const std::vector<std::uint8_t>& payload) {
      record.pad_to(4);
      record.ostype("8BIM");
      record.ostype(key);
      record.u32(payload.size());
      record.raw(payload);
    };
    layered_tiff::Encoder name{false, {}};
    name.unicode(channel.name);
    sub_block("name", name.bytes);
    layered_tiff::Encoder kind{false, {}};
    kind.ostype("8BIM");
    kind.ostype(channel.kind);
    sub_block("kind", kind.bytes);
    sub_block("opac", {channel.opacity});
    sub_block("colr", {0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0});
    layered_tiff::Encoder id{false, {}};
    id.u32(channel.id);
    sub_block("id  ", id.bytes);
    if (channel.right > channel.left && channel.bottom > channel.top) {
      layered_tiff::Encoder data{false, {}};
      data.u32(static_cast<std::uint32_t>(channel.top));
      data.u32(static_cast<std::uint32_t>(channel.left));
      data.u32(static_cast<std::uint32_t>(channel.bottom));
      data.u32(static_cast<std::uint32_t>(channel.right));
      data.u16(channel.compression);
      const auto rows = static_cast<std::size_t>(channel.bottom - channel.top);
      const auto row_bytes =
          static_cast<std::size_t>(channel.right - channel.left) * static_cast<std::size_t>(depth / 8);
      if (channel.compression == 1U) {
        // Each row as PackBits repeat runs of up to 128 bytes.
        std::vector<std::uint8_t> row;
        for (auto left = row_bytes; left > 0U;) {
          const auto run = std::min<std::size_t>(left, 128U);
          if (run == 1U) {
            row.push_back(0);
          } else {
            row.push_back(static_cast<std::uint8_t>(257U - run));
          }
          row.push_back(channel.value);
          left -= run;
        }
        for (std::size_t y = 0; y < rows; ++y) {
          data.u16(static_cast<std::uint32_t>(row.size()));
        }
        for (std::size_t y = 0; y < rows; ++y) {
          data.raw(row);
        }
      } else {
        data.bytes.insert(data.bytes.end(), rows * row_bytes, channel.value);
      }
      sub_block("data", data.bytes);
    }
    out.pad_to(4);
    out.u32(record.bytes.size());
    out.raw(record.bytes);
  }
  return out.bytes;
}

struct Spec {
  std::int32_t width{8};
  std::int32_t height{6};
  int depth{8};
  // The flattened picture's /ColorSpace as PDF text, unless icc_profile is set: then it is
  // [/ICCBased N 0 R] with /N icc_components.
  std::string color_space{"/DeviceRGB"};
  std::vector<std::uint8_t> icc_profile;
  int icc_components{3};
  std::vector<std::uint8_t> layer_data;
  std::vector<std::uint8_t> resources{resolution_72()};
  std::string page_date{"D:20261206120000+09'00'"};
  std::string data_date{"D:20261206120000+09'00'"};
  int pages{1};
  bool private_data{true};
  bool layer_stream{true};
  // False: every Flate stream lacks its closing checksum, as some of Photoshop's do.
  bool end_markers{true};
  // /StandardImageFileLength; the real decoded size when unset.
  std::optional<std::size_t> declared_length;
  // The page is the document at this many pixels per inch.
  double pixels_per_inch{72.0};
  // /SpotChannels: one single-component image per plane, at the document's size and depth.
  std::vector<std::vector<std::uint8_t>> spot_planes;
};

inline std::vector<std::uint8_t> pdf_file(const Spec& spec) {
  std::vector<std::string> objects;  // bodies of objects 1..N
  const auto stream_object = [&spec](const std::string& dictionary, std::span<const std::uint8_t> data) {
    const auto encoded = deflate(data, spec.end_markers);
    return "<<" + dictionary + "/Filter/FlateDecode/Length " + std::to_string(encoded.size()) + ">>\nstream\n" +
           encoded + "\nendstream";
  };
  const auto number = [](double value) {
    auto text = std::to_string(value);
    return text;
  };
  const auto page_width = spec.width * 72.0 / spec.pixels_per_inch;
  const auto page_height = spec.height * 72.0 / spec.pixels_per_inch;
  // 1 catalog, 2 page tree, 3..(2+pages) pages, then the private objects.
  const int first_page = 3;
  const int private_at = first_page + spec.pages;
  const int composite_at = private_at + 1;
  const int resources_at = private_at + 2;
  const int layers_at = private_at + 3;
  const int icc_at = private_at + 4;
  const int content_at = private_at + 5;
  const int first_spot_at = private_at + 6;
  objects.push_back("<</Type/Catalog/Pages 2 0 R>>");
  std::string kids;
  for (int page = 0; page < spec.pages; ++page) {
    kids += std::to_string(first_page + page) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Count " + std::to_string(spec.pages) + "/Kids[" + kids + "]>>");
  for (int page = 0; page < spec.pages; ++page) {
    std::string body = "<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + number(page_width) + " " + number(page_height) +
                       "]/Contents " + std::to_string(content_at) + " 0 R/LastModified(" + spec.page_date + ")";
    if (page == 0 && spec.private_data) {
      body += "/PieceInfo<</AdobePhotoshop<</LastModified(" + spec.data_date + ")/Private " +
              std::to_string(private_at) + " 0 R>>>>";
    }
    objects.push_back(body + ">>");
  }
  std::string fields = "<</CompositeImage " + std::to_string(composite_at) + " 0 R/ImageResources " +
                       std::to_string(resources_at) + " 0 R/RoundTrip true";
  if (spec.layer_stream) {
    fields += "/StandardImageFileData " + std::to_string(layers_at) + " 0 R/StandardImageFileLength " +
              std::to_string(spec.declared_length.value_or(spec.layer_data.size()));
  }
  if (!spec.spot_planes.empty()) {
    fields += "/SpotChannels<</N " + std::to_string(spec.spot_planes.size()) + "/XObject<<";
    for (std::size_t index = 0; index < spec.spot_planes.size(); ++index) {
      fields += "/Im" + std::to_string(index + 1U) + " " + std::to_string(first_spot_at + static_cast<int>(index)) +
                " 0 R";
    }
    fields += ">>>>";
  }
  objects.push_back(fields + ">>");
  const std::string color_space =
      spec.icc_profile.empty() ? spec.color_space : "[/ICCBased " + std::to_string(icc_at) + " 0 R]";
  const std::vector<std::uint8_t> picture(
      static_cast<std::size_t>(spec.width) * static_cast<std::size_t>(spec.height) * 3U, 0);
  objects.push_back(stream_object("/Type/XObject/Subtype/Image/Width " + std::to_string(spec.width) + "/Height " +
                                      std::to_string(spec.height) + "/BitsPerComponent " + std::to_string(spec.depth) +
                                      "/ColorSpace" + color_space,
                                  picture));
  objects.push_back(stream_object("", spec.resources));
  objects.push_back(stream_object("", spec.layer_data));
  objects.push_back(stream_object("/N " + std::to_string(spec.icc_components), spec.icc_profile));
  // What the page shows: a gray rectangle over the whole page.
  const std::string content = "0.5 g 0 0 " + number(page_width) + " " + number(page_height) + " re f";
  objects.push_back("<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream");
  for (const auto& plane : spec.spot_planes) {
    objects.push_back(stream_object("/Type/XObject/Subtype/Image/Width " + std::to_string(spec.width) + "/Height " +
                                        std::to_string(spec.height) + "/BitsPerComponent " +
                                        std::to_string(spec.depth) + "/ColorSpace/DeviceGray",
                                    plane));
  }

  std::string pdf = "%PDF-1.4\n";
  std::vector<std::size_t> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1U) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const auto xref_at = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1U) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    auto digits = std::to_string(offset);
    pdf += std::string(10U - digits.size(), '0') + digits + " 00000 n \n";
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1U) + "/Root 1 0 R>>\nstartxref\n" +
         std::to_string(xref_at) + "\n%%EOF\n";
  return std::vector<std::uint8_t>(pdf.begin(), pdf.end());
}

// The layered TIFF fixture's sample document (8 x 6: Background, a masked Multiply layer
// with a Unicode name, a group holding a hidden layer with a color overlay) as a PDF.
inline std::vector<std::uint8_t> sample_pdf(int depth = 8, int scale = 1) {
  Spec spec;
  spec.width = 8 * scale;
  spec.height = 6 * scale;
  spec.depth = depth;
  spec.layer_data = layer_blocks(layered_tiff::sample_layers(scale), depth);
  return pdf_file(spec);
}

}  // namespace patchy::test::photoshop_pdf
