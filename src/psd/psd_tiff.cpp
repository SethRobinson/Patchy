#include "psd/psd_tiff.hpp"
#include "psd/psd_tiff_internal.hpp"

#include "psd/psd_binary.hpp"
#include "psd/psd_document_data.hpp"
#include "psd/psd_io_internal.hpp"
#include "psd/psd_little_endian.hpp"
#include "support/atomic_file_write.hpp"
#include "support/translate_noop.hpp"

#include "formats/miniz/miniz.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace patchy::psd {
namespace {

constexpr std::string_view kDocumentDataHeader{"Adobe Photoshop Document Data Block\0", 36};
constexpr std::string_view kLargeDocumentDataHeader{"Adobe Photoshop Document Data V0002\0", 36};

using namespace tiff_detail;

// The TIFF's wording for what psd_document_data reports.
constexpr DocumentDataMessages kTiffMessages{
    PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's Photoshop layer data mixes byte orders"),
    PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's Photoshop layer data is cut short"),
    PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's Photoshop layer data holds no layers"),
    PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's Photoshop layer data is too large"),
    PATCHY_TRANSLATE_NOOP(
        "QObject",
        "This TIFF stores its layers in IBM PC byte order, and some of that layer data is in a form Patchy "
        "cannot convert yet. Patchy left it out, so some layers may look different than in Photoshop."),
    nullptr};

std::span<const std::uint8_t> source_data_span(const TiffBytes& tiff, const Directory& directory) {
  const auto* entry = directory.find(kTagImageSourceData);
  if (entry == nullptr || (entry->type != 7 && entry->type != 1) || entry->size < kDocumentDataHeader.size()) {
    return {};
  }
  return tiff.span(entry->offset, entry->size);
}

bool has_document_data_header(std::span<const std::uint8_t> data) noexcept {
  if (data.size() < kDocumentDataHeader.size()) {
    return false;
  }
  const std::string_view head(reinterpret_cast<const char*>(data.data()), kDocumentDataHeader.size());
  return head == kDocumentDataHeader || head == kLargeDocumentDataHeader;
}

// The tagged blocks after the header (psd_document_data.hpp). Photoshop writes them in the
// TIFF's own byte order, but each block's signature is what describes the bytes that follow.
DocumentData parse_layer_data(std::span<const std::uint8_t> data) {
  const bool large_document =
      std::string_view(reinterpret_cast<const char*>(data.data()), kLargeDocumentDataHeader.size()) ==
      kLargeDocumentDataHeader;
  return parse_document_data(data.subspan(kDocumentDataHeader.size()), large_document, kTiffMessages);
}

struct ColorLayout {
  std::uint16_t mode{0};
  std::uint16_t channels{0};
};

ColorLayout color_layout(std::uint32_t photometric) {
  switch (photometric) {
    case 0:
    case 1: return {kColorModeGrayscale, 1};
    case 2: return {kColorModeRgb, 3};
    case 5: return {kColorModeCmyk, 4};
    case 8:
    case 9: return {kColorModeLab, 3};
    default:
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Patchy reads TIFF layers only in RGB, CMYK, grayscale and Lab files"));
  }
}

// Resource 1005 (pixels per inch as 16.16 fixed point) from the TIFF's resolution tags,
// for files whose resources lack it.
std::vector<std::uint8_t> resolution_resource(double horizontal_ppi, double vertical_ppi) {
  BigEndianWriter writer;
  const auto fixed = [](double ppi) {
    return static_cast<std::uint32_t>(std::clamp(ppi, 1.0, 30000.0) * 65536.0 + 0.5);
  };
  writer.write_u32(fixed(horizontal_ppi));
  writer.write_u16(1);
  writer.write_u16(1);
  writer.write_u32(fixed(vertical_ppi));
  writer.write_u16(1);
  writer.write_u16(1);
  return writer.bytes();
}

std::int16_t layer_count_of(std::span<const std::uint8_t> big_endian_layer_info) {
  if (big_endian_layer_info.size() < 2U) {
    return 0;
  }
  return static_cast<std::int16_t>((big_endian_layer_info[0] << 8U) | big_endian_layer_info[1]);
}

// True when the data after the header holds a layer block with a layer count other than 0.
// Some flat TIFFs carry the header alone (GitHub issue 772): nothing is lost by opening those
// as the plain flat files they are. Data that does not walk counts as layers, so the read
// names what is wrong with it.
bool layer_data_holds_layers(std::span<const std::uint8_t> data) noexcept {
  try {
    return document_data_holds_layers(parse_layer_data(data));
  } catch (const std::exception&) {
    return true;
  }
}

}  // namespace

bool tiff_has_photoshop_layers(std::span<const std::uint8_t> bytes) noexcept {
  const auto little = tiff_little_endian(bytes);
  if (!little.has_value()) {
    return false;
  }
  const TiffBytes tiff(bytes, *little);
  const auto directory = read_directory(tiff, tiff.u32(4));
  if (!directory.has_value()) {
    return false;
  }
  const auto source_data = source_data_span(tiff, *directory);
  return has_document_data_header(source_data) && layer_data_holds_layers(source_data);
}

std::vector<std::uint32_t> tiff_page_directory_offsets(std::span<const std::uint8_t> bytes) {
  std::vector<std::uint32_t> pages;
  const auto little = tiff_little_endian(bytes);
  if (!little.has_value()) {
    return pages;
  }
  const TiffBytes tiff(bytes, *little);
  std::set<std::uint32_t> seen;
  for (auto offset = tiff.u32(4); offset != 0U && seen.size() < kMaxPages && seen.insert(offset).second;) {
    const auto directory = read_directory(tiff, offset);
    if (!directory.has_value()) {
      break;
    }
    const auto subfile = unsigned_value(tiff, directory->find(kTagNewSubfileType)).value_or(0U);
    if ((subfile & 0x01U) == 0U) {
      pages.push_back(offset);
    }
    offset = directory->next;
  }
  return pages;
}

std::size_t tiff_page_count(std::span<const std::uint8_t> bytes) noexcept {
  try {
    return tiff_page_directory_offsets(bytes).size();
  } catch (const std::exception&) {
    return 0;  // out of memory for the offset list
  }
}

std::vector<std::uint8_t> photoshop_document_from_tiff(std::span<const std::uint8_t> bytes,
                                                       std::vector<std::string>* notices) {
  const auto little = tiff_little_endian(bytes);
  if (!little.has_value()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Not a TIFF file Patchy reads layers from"));
  }
  const TiffBytes tiff(bytes, *little);
  const auto directory = read_directory(tiff, tiff.u32(4));
  if (!directory.has_value()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's first directory is damaged"));
  }
  const auto source_data = source_data_span(tiff, *directory);
  if (!has_document_data_header(source_data)) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The TIFF has no Photoshop layer data"));
  }

  const auto width = unsigned_value(tiff, directory->find(kTagImageWidth));
  const auto height = unsigned_value(tiff, directory->find(kTagImageLength));
  const auto* bits_entry = directory->find(kTagBitsPerSample);
  const auto bits = unsigned_value(tiff, bits_entry).value_or(1U);
  const auto photometric = unsigned_value(tiff, directory->find(kTagPhotometric));
  const auto sample_format = unsigned_value(tiff, directory->find(kTagSampleFormat)).value_or(1U);
  if (!width.has_value() || !height.has_value() || !photometric.has_value()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's first directory lacks its image size or color layout"));
  }
  if (!((bits == 8U || bits == 16U) && sample_format == 1U) && !(bits == 32U && sample_format == 3U)) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Patchy reads TIFF layers only at 8 or 16 bits or 32-bit float"));
  }
  const auto layout = color_layout(*photometric);

  const auto layer_data = parse_layer_data(source_data);

  // Image resources: tag 34377 is big-endian in either byte order. The TIFF's profile and
  // resolution tags stand in for resources the block lacks.
  std::vector<std::uint8_t> resources;
  if (const auto* entry = directory->find(kTagPhotoshopResources);
      entry != nullptr && entry->size >= 4U && std::memcmp(bytes.data() + entry->offset, "8BIM", 4U) == 0) {
    const auto span = tiff.span(entry->offset, entry->size);
    resources.assign(span.begin(), span.end());
  }
  if (const auto* icc = directory->find(kTagIccProfile);
      icc != nullptr && icc->size > 0U && !find_image_resource_payload(resources, kImageResourceIccProfile)) {
    append_image_resource(resources, kImageResourceIccProfile, tiff.span(icc->offset, icc->size));
  }
  if (!find_image_resource_payload(resources, kImageResourceResolutionInfo)) {
    auto horizontal = rational_value(tiff, directory->find(kTagXResolution));
    auto vertical = rational_value(tiff, directory->find(kTagYResolution));
    if (horizontal.has_value()) {
      const double scale = unsigned_value(tiff, directory->find(kTagResolutionUnit)).value_or(2U) == 3U ? 2.54 : 1.0;
      append_image_resource(resources, kImageResourceResolutionInfo,
                            resolution_resource(*horizontal * scale, vertical.value_or(*horizontal) * scale));
    }
  }

  // The PSD stream: header, empty color mode data, resources, the layer and mask
  // section, and a two-byte image data section the layered read never decodes.
  DocumentDataShape shape;
  shape.width = *width;
  shape.height = *height;
  shape.depth = static_cast<std::uint16_t>(bits);
  shape.color_mode = layout.mode;
  shape.color_channels = layout.channels;
  return photoshop_document_from_document_data(layer_data, shape, std::move(resources), kTiffMessages, notices);
}

Document read_layered_tiff(std::span<const std::uint8_t> bytes, ReadOptions options) {
  const auto psd = photoshop_document_from_tiff(bytes, options.notices);
  options.prefer_flat_composite = false;
  options.retain_flat_composite = false;
  auto document = DocumentIo::read(psd, options);
  if (document.layers().empty()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The TIFF's Photoshop layer data holds no layers"));
  }
  document.metadata().values["tiff.layers"] = "photoshop";
  return document;
}

Document read_layered_tiff_file(const std::filesystem::path& path, ReadOptions options) {
  const auto bytes = read_file_bytes(path);
  return read_layered_tiff(bytes, std::move(options));
}

namespace {

// Image resources a layered TIFF keeps in its own tags instead (Photoshop's own files
// carry none of them in 34377): the ICC profile (34675), XMP (700), IPTC (33723 with its
// digest) and EXIF (34665), the last three injected from File Info on save.
bool resource_lives_in_tiff_tags(std::uint16_t id) noexcept {
  return id == kImageResourceIccProfile || id == 1060U || id == 1058U || id == 1059U || id == 1028U || id == 1061U;
}

std::vector<std::uint8_t> tiff_image_resources(std::span<const std::uint8_t> resources) {
  BigEndianWriter kept;
  std::size_t position = 0;
  while (resources.size() - position >= 12U) {
    const auto start = position;
    if (std::memcmp(resources.data() + position, "8BIM", 4U) != 0) {
      break;
    }
    const auto id = static_cast<std::uint16_t>((resources[position + 4U] << 8U) | resources[position + 5U]);
    position += 6U;
    const auto name_bytes = ((1U + static_cast<std::size_t>(resources[position]) + 1U) / 2U) * 2U;
    if (name_bytes + 4U > resources.size() - position) {
      break;
    }
    position += name_bytes;
    const auto length = (static_cast<std::size_t>(resources[position]) << 24U) |
                        (static_cast<std::size_t>(resources[position + 1U]) << 16U) |
                        (static_cast<std::size_t>(resources[position + 2U]) << 8U) | resources[position + 3U];
    position += 4U;
    const auto padded = length + (length % 2U);
    if (padded > resources.size() - position) {
      break;
    }
    position += padded;
    if (!resource_lives_in_tiff_tags(id)) {
      kept.write_bytes(resources.subspan(start, position - start));
    }
  }
  return std::move(kept.bytes());
}

// The pieces of a PSD stream a layered TIFF reuses.
struct PsdParts {
  Header header;
  std::vector<std::uint8_t> resources;
  std::vector<std::uint8_t> layer_info;
  std::vector<std::uint8_t> global_mask;
  std::vector<std::pair<std::string, std::vector<std::uint8_t>>> blocks;
  std::vector<std::vector<std::uint8_t>> planes;  // composite samples, big-endian
};

PsdParts split_psd(std::span<const std::uint8_t> psd) {
  PsdParts parts;
  BigEndianReader reader(psd);
  parts.header = read_header(reader);
  if (parts.header.large_document || parts.header.color_mode != kColorModeRgb) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Patchy writes layered TIFF files in RGB only"));
  }
  reader.skip(reader.read_u32());  // color mode data
  parts.resources = reader.read_bytes(reader.read_u32());
  auto section = reader.read_span(reader.read_u32());
  BigEndianReader layers(section);
  parts.layer_info = layers.read_bytes(layers.read_u32());
  parts.global_mask = layers.read_bytes(layers.read_u32());
  while (layers.remaining() >= 12U) {
    (void)read_signature(layers);
    auto key = key_string(read_signature(layers));
    const auto length = layers.read_u32();
    parts.blocks.emplace_back(std::move(key), layers.read_bytes(length));
    layers.skip(std::min<std::size_t>((4U - (length % 4U)) % 4U, layers.remaining()));
  }
  const auto compression = reader.read_u16();
  parts.planes = read_flat_image_channels_from(reader, parts.header, compression, 0, nullptr, /*keep_native*/ true);
  return parts;
}

// Horizontal differencing (TIFF predictor 2) of one interleaved big-endian row.
void difference_row(std::span<std::uint8_t> row, std::size_t samples, std::size_t sample_bytes) {
  const auto stride = samples * sample_bytes;
  if (sample_bytes == 1U) {
    for (auto index = row.size(); index-- > stride;) {
      row[index] = static_cast<std::uint8_t>(row[index] - row[index - stride]);
    }
    return;
  }
  for (auto index = row.size(); index >= stride + 2U; index -= 2U) {
    const auto at = index - 2U;
    const auto value = static_cast<std::uint16_t>((row[at] << 8U) | row[at + 1U]);
    const auto left = static_cast<std::uint16_t>((row[at - stride] << 8U) | row[at - stride + 1U]);
    const auto difference = static_cast<std::uint16_t>(value - left);
    row[at] = static_cast<std::uint8_t>(difference >> 8U);
    row[at + 1U] = static_cast<std::uint8_t>(difference & 0xFFU);
  }
}

std::vector<std::uint8_t> deflate_strip(std::span<const std::uint8_t> data) {
  auto bound = mz_compressBound(static_cast<mz_ulong>(data.size()));
  std::vector<std::uint8_t> out(static_cast<std::size_t>(bound));
  if (mz_compress2(out.data(), &bound, data.data(), static_cast<mz_ulong>(data.size()), 6) != MZ_OK) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Could not compress the TIFF image data"));
  }
  out.resize(static_cast<std::size_t>(bound));
  return out;
}

std::pair<std::uint32_t, std::uint32_t> rational_for(double value) {
  const auto scaled = static_cast<std::uint64_t>(std::llround(std::clamp(value, 0.001, 1.0e6) * 1000.0));
  std::uint64_t numerator = std::max<std::uint64_t>(scaled, 1U);
  std::uint64_t denominator = 1000U;
  while (numerator % 10U == 0U && denominator % 10U == 0U) {
    numerator /= 10U;
    denominator /= 10U;
  }
  return {static_cast<std::uint32_t>(numerator), static_cast<std::uint32_t>(denominator)};
}

std::vector<std::uint8_t> big_endian_shorts(std::span<const std::uint16_t> values) {
  BigEndianWriter writer;
  for (const auto value : values) {
    writer.write_u16(value);
  }
  return std::move(writer.bytes());
}

std::vector<std::uint8_t> big_endian_longs(std::span<const std::uint32_t> values) {
  BigEndianWriter writer;
  for (const auto value : values) {
    writer.write_u32(value);
  }
  return std::move(writer.bytes());
}

}  // namespace

namespace {

// The document data a layered TIFF's tag 37724 holds after its header, and a Photoshop PDF's
// /StandardImageFileData holds whole: the layer block first (the depth's own key), then the
// global layer mask info as 'LMsk', then the PSD's document-level blocks in their order, each
// padded to 4 bytes. `merged_transparency` reports a negative layer count (the composite has
// an alpha channel). With `positive_layer_count` the count is written positive whatever it
// was, as Photoshop's PDF writes it.
std::vector<std::uint8_t> document_data_blocks(const PsdParts& parts, bool positive_layer_count,
                                               bool& merged_transparency) {
  const auto& header = parts.header;
  const std::string layer_key = header.depth == 16 ? "Lr16" : header.depth == 32 ? "Lr32" : "Layr";
  std::span<const std::uint8_t> layer_block;
  if (header.depth == 8) {
    layer_block = parts.layer_info;
  }
  for (const auto& [key, payload] : parts.blocks) {
    if (key == layer_key && header.depth != 8) {
      layer_block = payload;
    }
  }
  if (layer_block.size() < 2U) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The document has no layers to write"));
  }
  const auto layer_count = layer_count_of(layer_block);
  merged_transparency = layer_count < 0;
  std::vector<std::uint8_t> positive_block;
  if (positive_layer_count && layer_count < 0) {
    positive_block.assign(layer_block.begin(), layer_block.end());
    const auto count = static_cast<std::uint16_t>(-static_cast<std::int32_t>(layer_count));
    positive_block[0] = static_cast<std::uint8_t>(count >> 8U);
    positive_block[1] = static_cast<std::uint8_t>(count & 0xFFU);
    layer_block = positive_block;
  }
  std::vector<std::pair<std::string, std::span<const std::uint8_t>>> blocks;
  blocks.emplace_back(layer_key, layer_block);
  if (!parts.global_mask.empty()) {
    blocks.emplace_back("LMsk", parts.global_mask);
  }
  for (const auto& [key, payload] : parts.blocks) {
    if (key != layer_key) {
      blocks.emplace_back(key, payload);
    }
  }
  BigEndianWriter source;
  for (const auto& [key, payload] : blocks) {
    source.write_bytes(std::array<std::uint8_t, 4>{'8', 'B', 'I', 'M'});
    source.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(key.data()), 4U));
    source.write_u32(static_cast<std::uint32_t>(payload.size()));
    source.write_bytes(payload);
    for (auto pad = (4U - (payload.size() % 4U)) % 4U; pad > 0U; --pad) {
      source.write_u8(0);
    }
  }
  return std::move(source.bytes());
}

// Saved-channel resources (alpha names, identifiers, display info): a Photoshop PDF keeps its
// saved channels in an 'Alph' block, which Patchy does not write, so their resources go too.
bool is_saved_channel_resource(std::uint16_t id) noexcept {
  return id == 1006U || id == 1007U || id == 1045U || id == 1053U || id == 1077U;
}

}  // namespace

PhotoshopPdfLayers photoshop_pdf_layers(const Document& document, const LayeredTiffWriteOptions& options) {
  if (document.color_state().bit_depth == BitDepth::Float32) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP(
        "QObject", "Layers for reopening are not kept for a 32-bit document: Photoshop keeps them up to 16 bits."));
  }
  if (std::max(document.width(), document.height()) > kPhotoshopPdfLayersMaxPixels) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP(
        "QObject", "Layers for reopening are kept only up to 30000 pixels wide and high, as in Photoshop."));
  }
  WriteOptions psd_options;
  psd_options.preserve_source_color_mode = false;
  psd_options.progress = options.progress;
  auto parts = split_psd(DocumentIo::write_layered_rgb8(document, psd_options));
  if (parts.header.depth != 8 && parts.header.depth != 16) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP(
        "QObject", "Layers for reopening are not kept for a 32-bit document: Photoshop keeps them up to 16 bits."));
  }
  if (parts.planes.size() < 3U) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Patchy writes layered TIFF files in RGB only"));
  }
  PhotoshopPdfLayers result;
  result.width = parts.header.width;
  result.height = parts.header.height;
  result.depth = parts.header.depth;
  bool merged_transparency = false;
  result.layer_data = document_data_blocks(parts, /*positive_layer_count*/ true, merged_transparency);
  // The profile is the composite's ICCBased space and XMP the catalog's, as in Photoshop's
  // files; the saved channels are left out with their resources.
  BigEndianWriter kept;
  const auto metadata_free = tiff_image_resources(parts.resources);
  std::size_t position = 0;
  while (metadata_free.size() - position >= 12U) {
    const auto start = position;
    const auto id = static_cast<std::uint16_t>((metadata_free[position + 4U] << 8U) | metadata_free[position + 5U]);
    position += 6U;
    position += ((1U + static_cast<std::size_t>(metadata_free[position]) + 1U) / 2U) * 2U;
    const auto length = (static_cast<std::size_t>(metadata_free[position]) << 24U) |
                        (static_cast<std::size_t>(metadata_free[position + 1U]) << 16U) |
                        (static_cast<std::size_t>(metadata_free[position + 2U]) << 8U) |
                        metadata_free[position + 3U];
    position += 4U + length + (length % 2U);
    if (!is_saved_channel_resource(id)) {
      kept.write_bytes(std::span<const std::uint8_t>(metadata_free).subspan(start, position - start));
    }
  }
  result.image_resources = std::move(kept.bytes());
  for (std::size_t plane = 0; plane < 3U; ++plane) {
    result.composite_planes.push_back(std::move(parts.planes[plane]));
  }
  if (merged_transparency && parts.planes.size() > 3U) {
    result.composite_alpha = std::move(parts.planes[3]);
  }
  result.icc_profile = document.color_state().embedded_icc_profile;
  return result;
}

namespace {

std::vector<std::uint8_t> layered_tiff_source_data(const PsdParts& parts, bool& merged_transparency) {
  BigEndianWriter source;
  source.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(kDocumentDataHeader.data()),
                                                   kDocumentDataHeader.size()));
  source.write_bytes(document_data_blocks(parts, /*positive_layer_count*/ false, merged_transparency));
  return std::move(source.bytes());
}

}  // namespace

std::vector<std::uint8_t> write_layered_tiff(const Document& document, const LayeredTiffWriteOptions& options) {
  WriteOptions psd_options;
  psd_options.preserve_source_color_mode = false;
  psd_options.progress = options.progress;
  const auto parts = split_psd(DocumentIo::write_layered_rgb8(document, psd_options));
  const auto& header = parts.header;
  const auto sample_bytes = static_cast<std::size_t>(header.depth / 8U);
  const auto samples = parts.planes.size();
  const auto width = static_cast<std::size_t>(header.width);
  const auto height = static_cast<std::size_t>(header.height);
  if (samples < 3U || samples > 64U) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Patchy writes layered TIFF files in RGB only"));
  }

  // Tag 37724: the header, then the document data blocks.
  bool merged_transparency = false;
  BigEndianWriter source;
  source.write_bytes(layered_tiff_source_data(parts, merged_transparency));

  // The file: header, strips and out-of-line values, then IFD0.
  BigEndianWriter out;
  out.write_bytes(std::array<std::uint8_t, 4>{'M', 'M', 0, 42});
  out.write_u32(0);  // IFD0 offset, patched below
  const auto align = [&out] {
    if (out.bytes().size() % 2U != 0U) {
      out.write_u8(0);
    }
  };
  const auto place = [&out, &align](std::span<const std::uint8_t> bytes) {
    align();
    const auto offset = out.bytes().size();
    out.write_bytes(bytes);
    return offset;
  };

  const bool floating = header.depth == 32;
  const auto row_bytes = width * samples * sample_bytes;
  const auto rows_per_strip =
      std::max<std::size_t>(1U, std::min<std::size_t>(height, (256U * 1024U) / std::max<std::size_t>(row_bytes, 1U)));
  std::vector<std::uint32_t> strip_offsets;
  std::vector<std::uint32_t> strip_counts;
  std::vector<std::uint8_t> strip;
  for (std::size_t first = 0; first < height; first += rows_per_strip) {
    const auto rows = std::min(rows_per_strip, height - first);
    strip.assign(rows * row_bytes, 0);
    for (std::size_t y = 0; y < rows; ++y) {
      const auto row = std::span<std::uint8_t>(strip).subspan(y * row_bytes, row_bytes);
      const auto plane_row = (first + y) * width * sample_bytes;
      for (std::size_t x = 0; x < width; ++x) {
        for (std::size_t sample = 0; sample < samples; ++sample) {
          std::memcpy(row.data() + (x * samples + sample) * sample_bytes,
                      parts.planes[sample].data() + plane_row + x * sample_bytes, sample_bytes);
        }
      }
      if (!floating) {
        difference_row(row, samples, sample_bytes);
      }
    }
    const auto compressed = deflate_strip(strip);
    const auto offset = place(compressed);
    if (offset > 0xFFFFFFFFULL) {
      throw std::runtime_error(
          PATCHY_TRANSLATE_NOOP("QObject", "The layered TIFF would pass 4 GB, the TIFF limit. Save as PSB instead."));
    }
    strip_offsets.push_back(static_cast<std::uint32_t>(offset));
    strip_counts.push_back(static_cast<std::uint32_t>(compressed.size()));
  }

  struct Field {
    std::uint16_t tag;
    std::uint16_t type;
    std::uint32_t count;
    std::vector<std::uint8_t> value;  // big-endian value bytes
  };
  std::vector<Field> fields;
  const auto add_short = [&fields](std::uint16_t tag, const std::vector<std::uint16_t>& values) {
    fields.push_back(Field{tag, 3, static_cast<std::uint32_t>(values.size()), big_endian_shorts(values)});
  };
  const auto add_long = [&fields](std::uint16_t tag, const std::vector<std::uint32_t>& values) {
    fields.push_back(Field{tag, 4, static_cast<std::uint32_t>(values.size()), big_endian_longs(values)});
  };
  const auto add_rational = [&fields](std::uint16_t tag, double value) {
    const auto fraction = rational_for(value);
    const std::array<std::uint32_t, 2> pair{fraction.first, fraction.second};
    fields.push_back(Field{tag, 5, 1, big_endian_longs(pair)});
  };
  const auto add_bytes = [&fields](std::uint16_t tag, std::uint16_t type, std::span<const std::uint8_t> bytes) {
    fields.push_back(Field{tag, type, static_cast<std::uint32_t>(bytes.size()), {bytes.begin(), bytes.end()}});
  };
  add_long(kTagNewSubfileType, {0});
  add_long(kTagImageWidth, {header.width});
  add_long(kTagImageLength, {header.height});
  add_short(kTagBitsPerSample, std::vector<std::uint16_t>(samples, header.depth));
  add_short(kTagCompression, {8});  // Adobe Deflate
  add_short(kTagPhotometric, {2});
  add_long(kTagStripOffsets, strip_offsets);
  add_short(kTagSamplesPerPixel, {static_cast<std::uint16_t>(samples)});
  add_long(kTagRowsPerStrip, {static_cast<std::uint32_t>(rows_per_strip)});
  add_long(kTagStripByteCounts, strip_counts);
  add_rational(kTagXResolution, document.print_settings().horizontal_ppi);
  add_rational(kTagYResolution, document.print_settings().vertical_ppi);
  add_short(kTagPlanarConfiguration, {1});
  add_short(kTagResolutionUnit, {2});
  if (!floating) {
    add_short(kTagPredictor, {2});
  }
  if (samples > 3U) {
    std::vector<std::uint16_t> extra(samples - 3U, 0);
    extra.front() = merged_transparency ? 2 : 0;  // unassociated alpha, then saved channels
    add_short(kTagExtraSamples, extra);
  }
  add_short(kTagSampleFormat, std::vector<std::uint16_t>(samples, floating ? 3 : 1));
  const auto resources = tiff_image_resources(parts.resources);
  if (!resources.empty()) {
    add_bytes(kTagPhotoshopResources, 1, resources);
  }
  if (const auto& profile = document.color_state().embedded_icc_profile; !profile.empty()) {
    add_bytes(kTagIccProfile, 7, profile);
  }
  add_bytes(kTagImageSourceData, 7, source.bytes());

  std::vector<std::array<std::uint8_t, 12>> entries;
  for (const auto& field : fields) {
    BigEndianWriter entry;
    entry.write_u16(field.tag);
    entry.write_u16(field.type);
    entry.write_u32(field.count);
    if (field.value.size() <= 4U) {
      entry.write_bytes(field.value);
      while (entry.bytes().size() < 12U) {
        entry.write_u8(0);
      }
    } else {
      entry.write_u32(static_cast<std::uint32_t>(std::min<std::size_t>(place(field.value), 0xFFFFFFFFU)));
    }
    std::array<std::uint8_t, 12> raw{};
    std::copy(entry.bytes().begin(), entry.bytes().end(), raw.begin());
    entries.push_back(raw);
  }
  align();
  const auto directory = out.bytes().size();
  out.write_u16(static_cast<std::uint16_t>(entries.size()));
  for (const auto& entry : entries) {
    out.write_bytes(entry);
  }
  out.write_u32(0);
  if (out.bytes().size() > 0xFFFFFFFFULL) {
    throw std::runtime_error(
        PATCHY_TRANSLATE_NOOP("QObject", "The layered TIFF would pass 4 GB, the TIFF limit. Save as PSB instead."));
  }
  auto& bytes = out.bytes();
  bytes[4] = static_cast<std::uint8_t>((directory >> 24U) & 0xFFU);
  bytes[5] = static_cast<std::uint8_t>((directory >> 16U) & 0xFFU);
  bytes[6] = static_cast<std::uint8_t>((directory >> 8U) & 0xFFU);
  bytes[7] = static_cast<std::uint8_t>(directory & 0xFFU);
  return std::move(bytes);
}

void write_layered_tiff_file(const Document& document, const std::filesystem::path& path,
                             const LayeredTiffWriteOptions& options) {
  const auto bytes = write_layered_tiff(document, options);
  write_file_bytes_atomically(path, bytes,
                              PATCHY_TRANSLATE_NOOP("QObject", "Could not open the TIFF file for writing"),
                              PATCHY_TRANSLATE_NOOP("QObject", "Could not write the TIFF file"));
}

}  // namespace patchy::psd
