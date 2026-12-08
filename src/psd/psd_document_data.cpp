#include "psd/psd_document_data.hpp"

#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_io_internal.hpp"
#include "psd/psd_little_endian.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>

namespace patchy::psd {
namespace {

std::int16_t layer_count_of(std::span<const std::uint8_t> big_endian_layer_info) {
  if (big_endian_layer_info.size() < 2U) {
    return 0;
  }
  return static_cast<std::int16_t>((big_endian_layer_info[0] << 8U) | big_endian_layer_info[1]);
}

std::uint64_t ordered_value(std::span<const std::uint8_t> bytes, std::size_t offset, std::size_t width,
                            bool little_endian) noexcept {
  std::uint64_t result = 0;
  for (std::size_t index = 0; index < width; ++index) {
    const auto byte = static_cast<std::uint64_t>(bytes[offset + index]);
    result |= little_endian ? byte << (8U * index) : byte << (8U * (width - 1U - index));
  }
  return result;
}

// One saved channel of an 'Alph' block (docs/pdf-photoshop-layers.md). The pixels cover
// `top..bottom` by `left..right`; everything outside reads `fill`.
struct SavedChannel {
  std::vector<std::uint8_t> name_utf16;  // big-endian code units, no terminator
  std::array<std::uint8_t, 10> color{0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0};
  std::uint8_t opacity{128};  // 0..255
  std::uint8_t kind{1};       // the PSD display info's kind: 0 selected, 1 masked, 2 spot
  std::optional<std::uint32_t> id;
  std::uint8_t fill{0};
  bool has_data{false};
  std::int64_t top{0};
  std::int64_t left{0};
  std::int64_t bottom{0};
  std::int64_t right{0};
  std::uint16_t compression{0};
  std::span<const std::uint8_t> pixels;
};

constexpr std::uint32_t kMaxSavedChannels = 56;  // Photoshop's channel limit

// The block is: u32 channels in the document, u32 saved channels, then one record per saved
// channel, each starting on a 4-byte boundary: u32 length, u32 channel index, u32 fill (0, or
// all ones for a channel that is white outside its stored rectangle), then '8BIM' sub-blocks
// padded to 4 bytes: 'name' (u32 length and UTF-16), 'kind' ('8BIM' and 'prot', 'sele' or
// 'spot'), 'opac' (one byte), 'colr' (the display info's 10 color bytes), 'id  ' (u32) and
// 'data' (top, left, bottom, right, u16 compression, then raw or PackBits rows; absent for a
// channel that is one flat value, and for every spot channel, whose pixels are stored
// elsewhere). Returns nullopt for anything that does not read this way.
std::optional<std::vector<SavedChannel>> parse_saved_channels(std::span<const std::uint8_t> block) {
  try {
    BigEndianReader reader(block);
    (void)reader.read_u32();  // channels in the document
    const auto count = reader.read_u32();
    if (count > kMaxSavedChannels) {
      return std::nullopt;
    }
    std::vector<SavedChannel> channels;
    channels.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
      reader.skip((4U - (reader.position() % 4U)) % 4U);
      const auto length = reader.read_u32();
      if (length < 8U) {
        return std::nullopt;
      }
      BigEndianReader record(reader.read_span(length));
      SavedChannel channel;
      (void)record.read_u32();  // channel index
      channel.fill = static_cast<std::uint8_t>(record.read_u32() & 0xFFU);
      while (record.remaining() >= 12U) {
        const auto signature = record.read_span(4U);
        if (std::memcmp(signature.data(), "8BIM", 4U) != 0) {
          return std::nullopt;
        }
        const auto key_bytes = record.read_span(4U);
        const std::string_view key(reinterpret_cast<const char*>(key_bytes.data()), 4U);
        const auto size = record.read_u32();
        BigEndianReader body(record.read_span(size));
        record.skip(std::min<std::size_t>((4U - (size % 4U)) % 4U, record.remaining()));
        if (key == "name") {
          const auto units = body.read_u32();
          const auto text = body.read_span(static_cast<std::size_t>(units) * 2U);
          channel.name_utf16.assign(text.begin(), text.end());
        } else if (key == "kind") {
          body.skip(4U);
          const auto code_bytes = body.read_span(4U);
          const std::string_view code(reinterpret_cast<const char*>(code_bytes.data()), 4U);
          channel.kind = code == "sele" ? 0U : code == "spot" ? 2U : 1U;
        } else if (key == "opac") {
          channel.opacity = body.read_u8();
        } else if (key == "colr") {
          const auto color = body.read_span(channel.color.size());
          std::copy(color.begin(), color.end(), channel.color.begin());
        } else if (key == "id  ") {
          channel.id = body.read_u32();
        } else if (key == "data") {
          channel.top = read_i32(body);
          channel.left = read_i32(body);
          channel.bottom = read_i32(body);
          channel.right = read_i32(body);
          channel.compression = body.read_u16();
          channel.pixels = body.read_span(body.remaining());
          channel.has_data = channel.bottom > channel.top && channel.right > channel.left;
        }
      }
      channels.push_back(std::move(channel));
    }
    return channels;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

struct SavedChannelSections {
  std::vector<std::uint8_t> resources;   // 1006, 1045, 1053, 1077
  std::vector<std::uint8_t> image_data;  // compression 1, row counts, rows
};

// The saved channels as a PSD carries them: names, identifiers and display info in the image
// resources, and the planes after the composite's color planes. The color planes are written
// as empty RLE rows: the layered read skips them. Returns nullopt when a channel's pixels
// are in a form this does not read (ZIP, a rectangle its data does not fill, a spot channel
// without its plane). 1053 is Photoshop's plain list: merged transparency, when the file has
// it, takes the first id (0), as in the PSD Photoshop saves from the same document.
std::optional<SavedChannelSections> saved_channel_sections(const std::vector<SavedChannel>& channels,
                                                           const DocumentDataShape& shape,
                                                           std::uint16_t leading_channels,
                                                           bool merged_transparency) {
  const auto sample_bytes = static_cast<std::size_t>(shape.depth / 8U);
  const auto row_bytes = static_cast<std::size_t>(shape.width) * sample_bytes;
  if (sample_bytes == 0U || row_bytes == 0U || shape.height == 0U) {
    return std::nullopt;
  }
  SavedChannelSections sections;

  BigEndianWriter names;
  BigEndianWriter unicode_names;
  BigEndianWriter identifiers;
  if (merged_transparency) {
    identifiers.write_u32(0);
  }
  BigEndianWriter display;
  display.write_u32(1);
  bool every_channel_has_id = true;
  for (const auto& channel : channels) {
    const auto units = channel.name_utf16.size() / 2U;
    const auto short_length = std::min<std::size_t>(units, 255U);
    names.write_u8(static_cast<std::uint8_t>(short_length));
    for (std::size_t unit = 0; unit < short_length; ++unit) {
      const auto high = channel.name_utf16[unit * 2U];
      const auto low = channel.name_utf16[unit * 2U + 1U];
      names.write_u8(high == 0U && low >= 0x20U && low < 0x7FU ? low : static_cast<std::uint8_t>('?'));
    }
    unicode_names.write_u32(static_cast<std::uint32_t>(units + 1U));
    unicode_names.write_bytes(std::span<const std::uint8_t>(channel.name_utf16.data(), units * 2U));
    unicode_names.write_u16(0);
    if (channel.id.has_value()) {
      identifiers.write_u32(*channel.id);
    } else {
      every_channel_has_id = false;
    }
    display.write_bytes(channel.color);
    display.write_u16(static_cast<std::uint16_t>((static_cast<unsigned>(channel.opacity) * 100U + 127U) / 255U));
    display.write_u8(channel.kind);
  }
  append_image_resource(sections.resources, kImageResourceAlphaChannelNames, names.bytes());
  append_image_resource(sections.resources, kImageResourceUnicodeAlphaChannelNames, unicode_names.bytes());
  if (every_channel_has_id) {
    append_image_resource(sections.resources, kImageResourceAlphaIdentifiers, identifiers.bytes());
  }
  append_image_resource(sections.resources, kImageResourceDisplayInfoFloat, display.bytes());

  const auto total_channels = static_cast<std::size_t>(leading_channels) + channels.size();
  std::vector<std::uint16_t> row_counts(total_channels * shape.height, std::uint16_t{0});
  std::vector<std::uint8_t> rows;
  std::vector<std::uint8_t> row(row_bytes);
  const auto canvas_width = static_cast<std::int64_t>(shape.width);
  const auto canvas_height = static_cast<std::int64_t>(shape.height);
  std::size_t next_spot_plane = 0;
  for (std::size_t index = 0; index < channels.size(); ++index) {
    const auto& channel = channels[index];
    // A spot channel's record carries no pixels: its plane is the caller's.
    const std::vector<std::uint8_t>* spot_plane = nullptr;
    if (channel.kind == 2U) {
      if (next_spot_plane >= shape.spot_planes.size() ||
          shape.spot_planes[next_spot_plane].size() / row_bytes != shape.height ||
          shape.spot_planes[next_spot_plane].size() % row_bytes != 0U) {
        return std::nullopt;
      }
      spot_plane = &shape.spot_planes[next_spot_plane++];
    }
    const auto rect_width = channel.has_data ? static_cast<std::uint64_t>(channel.right - channel.left) : 0U;
    const auto rect_height = channel.has_data ? static_cast<std::uint64_t>(channel.bottom - channel.top) : 0U;
    const auto rect_row_bytes = rect_width * sample_bytes;
    // Where each stored row starts and how long it is.
    std::vector<std::span<const std::uint8_t>> stored_rows;
    if (channel.has_data && spot_plane == nullptr) {
      if (rect_width > 300000U || rect_height > 300000U) {
        return std::nullopt;
      }
      stored_rows.reserve(static_cast<std::size_t>(rect_height));
      if (channel.compression == 0U) {
        if (channel.pixels.size() / rect_row_bytes < rect_height) {
          return std::nullopt;
        }
        for (std::uint64_t y = 0; y < rect_height; ++y) {
          stored_rows.push_back(channel.pixels.subspan(static_cast<std::size_t>(y * rect_row_bytes),
                                                       static_cast<std::size_t>(rect_row_bytes)));
        }
      } else if (channel.compression == 1U) {
        if (channel.pixels.size() / 2U < rect_height) {
          return std::nullopt;
        }
        auto position = static_cast<std::size_t>(rect_height) * 2U;
        for (std::uint64_t y = 0; y < rect_height; ++y) {
          const auto length = static_cast<std::size_t>((channel.pixels[static_cast<std::size_t>(y) * 2U] << 8U) |
                                                       channel.pixels[static_cast<std::size_t>(y) * 2U + 1U]);
          if (length > channel.pixels.size() - position) {
            return std::nullopt;
          }
          stored_rows.push_back(channel.pixels.subspan(position, length));
          position += length;
        }
      } else {
        return std::nullopt;
      }
    }
    for (std::int64_t y = 0; y < canvas_height; ++y) {
      if (spot_plane != nullptr) {
        std::memcpy(row.data(), spot_plane->data() + static_cast<std::size_t>(y) * row_bytes, row_bytes);
      } else {
        std::fill(row.begin(), row.end(), channel.fill);
      }
      if (spot_plane == nullptr && channel.has_data && y >= channel.top && y < channel.bottom) {
        const auto& stored = stored_rows[static_cast<std::size_t>(y - channel.top)];
        std::vector<std::uint8_t> decoded;
        std::span<const std::uint8_t> samples = stored;
        if (channel.compression == 1U) {
          decoded = decode_packbits_scanline(stored, static_cast<std::size_t>(rect_row_bytes));
          samples = decoded;
        }
        const auto first = std::max<std::int64_t>(channel.left, 0);
        const auto last = std::min<std::int64_t>(channel.right, canvas_width);
        if (last > first) {
          std::memcpy(row.data() + static_cast<std::size_t>(first) * sample_bytes,
                      samples.data() + static_cast<std::size_t>(first - channel.left) * sample_bytes,
                      static_cast<std::size_t>(last - first) * sample_bytes);
        }
      }
      const auto encoded = encode_packbits_row(row);
      if (encoded.size() > std::numeric_limits<std::uint16_t>::max()) {
        return std::nullopt;
      }
      row_counts[(static_cast<std::size_t>(leading_channels) + index) * shape.height + static_cast<std::size_t>(y)] =
          static_cast<std::uint16_t>(encoded.size());
      rows.insert(rows.end(), encoded.begin(), encoded.end());
    }
  }
  BigEndianWriter image;
  image.write_u16(1);  // RLE
  for (const auto count : row_counts) {
    image.write_u16(count);
  }
  image.write_bytes(rows);
  sections.image_data = std::move(image.bytes());
  return sections;
}

}  // namespace

bool is_layer_block_key(std::string_view key) noexcept {
  return key == "Layr" || key == "Lr16" || key == "Lr32";
}

void append_image_resource(std::vector<std::uint8_t>& resources, std::uint16_t id,
                           std::span<const std::uint8_t> payload) {
  BigEndianWriter writer;
  writer.write_bytes(std::array<std::uint8_t, 4>{'8', 'B', 'I', 'M'});
  writer.write_u16(id);
  writer.write_u16(0);  // empty name, padded to even
  writer.write_u32(static_cast<std::uint32_t>(payload.size()));
  writer.write_bytes(payload);
  if ((payload.size() % 2U) != 0U) {
    writer.write_u8(0);
  }
  resources.insert(resources.end(), writer.bytes().begin(), writer.bytes().end());
}

DocumentData parse_document_data(std::span<const std::uint8_t> data, bool large_document,
                                 const DocumentDataMessages& messages) {
  DocumentData result;
  result.large_document = large_document;
  std::size_t position = 0;
  std::optional<bool> order;
  while (data.size() - position >= 12U) {
    const auto signature = std::string_view(reinterpret_cast<const char*>(data.data() + position), 4U);
    bool little = false;
    bool wide_signature = false;
    if (signature == "8BIM" || signature == "8B64") {
      wide_signature = signature == "8B64";
    } else if (signature == "MIB8" || signature == "46B8") {
      little = true;
      wide_signature = signature == "46B8";
    } else {
      break;  // trailing bytes that are not a block: the blocks before still count
    }
    if (order.has_value() && *order != little) {
      throw std::runtime_error(messages.mixed_byte_orders);
    }
    order = little;
    std::string key = little ? little_endian_ostype(std::span<const std::uint8_t, 4>(data.data() + position + 4U, 4U))
                             : std::string(reinterpret_cast<const char*>(data.data() + position + 4U), 4U);
    position += 8U;
    const bool wide = wide_signature || (result.large_document && tagged_block_length_is_u64(key));
    if (wide && data.size() - position < 8U) {
      break;
    }
    const auto length = ordered_value(data, position, wide ? 8U : 4U, little);
    position += wide ? 8U : 4U;
    if (length > data.size() - position) {
      throw std::runtime_error(messages.cut_short);
    }
    result.blocks.push_back(
        DocumentDataBlock{std::move(key), data.subspan(position, static_cast<std::size_t>(length)), wide});
    position += static_cast<std::size_t>(length);
    position += std::min<std::size_t>((4U - (length % 4U)) % 4U, data.size() - position);
  }
  result.little_endian = order.value_or(false);
  return result;
}

bool document_data_holds_layers(const DocumentData& data) noexcept {
  return std::any_of(data.blocks.begin(), data.blocks.end(), [](const DocumentDataBlock& block) {
    return is_layer_block_key(block.key) && block.payload.size() >= 2U &&
           (block.payload[0] != 0U || block.payload[1] != 0U);
  });
}

std::vector<std::uint8_t> photoshop_document_from_document_data(const DocumentData& data,
                                                                const DocumentDataShape& shape,
                                                                std::vector<std::uint8_t> resources,
                                                                const DocumentDataMessages& messages,
                                                                std::vector<std::string>* notices) {
  const LittleEndianSource source{data.large_document};
  const std::string layer_key = shape.depth == 16U ? "Lr16" : shape.depth == 32U ? "Lr32" : "Layr";
  std::vector<std::string> dropped;
  std::optional<std::vector<std::uint8_t>> layer_info;
  std::vector<std::uint8_t> global_mask;
  std::optional<std::vector<std::uint8_t>> saved_channel_block;
  struct OutBlock {
    std::string key;
    std::vector<std::uint8_t> payload;
    bool wide{false};
  };
  std::vector<OutBlock> globals;
  for (const auto& block : data.blocks) {
    if (is_layer_block_key(block.key)) {
      // The depth's own key wins; another layer key stands in only when it is the sole one
      // (a writer that labeled a 16-bit file's layers 'Layr').
      if (layer_info.has_value() && block.key != layer_key) {
        continue;
      }
      layer_info = data.little_endian ? layer_info_to_big_endian(block.payload, source, dropped)
                                      : std::vector<std::uint8_t>(block.payload.begin(), block.payload.end());
      continue;
    }
    std::optional<std::vector<std::uint8_t>> payload =
        data.little_endian ? document_block_to_big_endian(block.key, block.payload, source)
                           : std::vector<std::uint8_t>(block.payload.begin(), block.payload.end());
    if (!payload.has_value()) {
      dropped.push_back(block.key);
      continue;
    }
    if (block.key == "LMsk") {
      global_mask = std::move(*payload);
    } else if (shape.convert_saved_channels && block.key == "Alph") {
      saved_channel_block = std::move(*payload);  // becomes the PSD's saved channels below
    } else {
      globals.push_back(OutBlock{block.key, std::move(*payload), block.wide});
    }
  }
  if (!layer_info.has_value() || layer_count_of(*layer_info) == 0) {
    throw std::runtime_error(messages.no_layers);
  }
  if (!dropped.empty() && notices != nullptr && messages.little_endian_data_dropped != nullptr) {
    notices->push_back(messages.little_endian_data_dropped);
  }

  const bool large = data.large_document;
  const bool merged_transparency = layer_count_of(*layer_info) < 0;
  const auto leading_channels = static_cast<std::uint16_t>(shape.color_channels + (merged_transparency ? 1U : 0U));

  // Saved channels: the PSD keeps them in its image resources and after the composite's
  // color planes, which is where the PSD reader looks for them.
  std::optional<SavedChannelSections> saved_sections;
  std::size_t saved_channel_count = 0;
  if (saved_channel_block.has_value()) {
    const auto channels = parse_saved_channels(*saved_channel_block);
    const bool resources_name_channels =
        find_image_resource_payload(resources, kImageResourceAlphaChannelNames).has_value() ||
        find_image_resource_payload(resources, kImageResourceUnicodeAlphaChannelNames).has_value() ||
        find_image_resource_payload(resources, kImageResourceDisplayInfoFloat).has_value() ||
        find_image_resource_payload(resources, kImageResourceAlphaIdentifiers).has_value();
    if (channels.has_value() && !channels->empty() && !large && !resources_name_channels) {
      saved_sections = saved_channel_sections(*channels, shape, leading_channels, merged_transparency);
      if (saved_sections.has_value()) {
        saved_channel_count = channels->size();
      }
    }
    const bool nothing_to_read = channels.has_value() && channels->empty();
    if (!saved_sections.has_value() && !nothing_to_read && notices != nullptr &&
        messages.saved_channels_dropped != nullptr) {
      notices->push_back(messages.saved_channels_dropped);
    }
  }
  if (saved_sections.has_value()) {
    resources.insert(resources.end(), saved_sections->resources.begin(), saved_sections->resources.end());
  }

  // The layer and mask section.
  BigEndianWriter section;
  const auto write_length = [&section, large](std::uint64_t length, bool wide) {
    if (wide && large) {
      section.write_u64(length);
    } else {
      section.write_u32(static_cast<std::uint32_t>(length));
    }
  };
  if (layer_key == "Layr") {
    const auto padded = layer_info->size() + (layer_info->size() % 2U);
    write_length(padded, true);
    section.write_bytes(*layer_info);
    if (padded != layer_info->size()) {
      section.write_u8(0);
    }
  } else {
    write_length(0, true);
    globals.insert(globals.begin(), OutBlock{layer_key, std::move(*layer_info), true});
  }
  section.write_u32(static_cast<std::uint32_t>(global_mask.size()));
  section.write_bytes(global_mask);
  for (const auto& block : globals) {
    const bool wide = large && (block.wide || tagged_block_length_is_u64(block.key));
    section.write_bytes(std::array<std::uint8_t, 4>{'8', 'B', 'I', 'M'});
    section.write_bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(block.key.data()), 4U));
    if (wide) {
      section.write_u64(block.payload.size());
    } else {
      section.write_u32(static_cast<std::uint32_t>(block.payload.size()));
    }
    section.write_bytes(block.payload);
    for (auto pad = (4U - (block.payload.size() % 4U)) % 4U; pad > 0U; --pad) {
      section.write_u8(0);
    }
  }

  // The PSD stream: header, empty color mode data, resources, the layer and mask section,
  // and an image data section the layered read takes only saved channels from.
  BigEndianWriter writer;
  Header header;
  header.large_document = large;
  header.channels = static_cast<std::uint16_t>(leading_channels + saved_channel_count);
  header.width = shape.width;
  header.height = shape.height;
  header.depth = shape.depth;
  header.color_mode = shape.color_mode;
  write_header(writer, header);
  writer.write_u32(0);  // color mode data
  if (resources.size() > 0xFFFFFFFFULL || (!large && section.bytes().size() > 0xFFFFFFFFULL)) {
    throw std::runtime_error(messages.too_large);
  }
  writer.write_u32(static_cast<std::uint32_t>(resources.size()));
  writer.write_bytes(resources);
  if (large) {
    writer.write_u64(section.bytes().size());
  } else {
    writer.write_u32(static_cast<std::uint32_t>(section.bytes().size()));
  }
  writer.write_bytes(section.bytes());
  if (saved_sections.has_value()) {
    writer.write_bytes(saved_sections->image_data);
  } else {
    writer.write_u16(0);
  }
  return std::move(writer.bytes());
}

}  // namespace patchy::psd
