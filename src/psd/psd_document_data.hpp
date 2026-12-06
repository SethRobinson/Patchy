#pragma once

// Photoshop "document data": the tagged blocks that carry a document's layers outside a PSD.
// A layered TIFF keeps them in tag 37724 (docs/tiff.md) and a Photoshop PDF saved with its
// editing data in the page's private StandardImageFileData stream
// (docs/pdf-photoshop-layers.md). The layout is the same in both: 'Layr', 'Lr16' or 'Lr32'
// holds the layer info exactly as a PSD's layer info section, 'LMsk' the global layer mask
// info, and the rest are the PSD's document-level blocks. This turns them back into a PSD
// stream the PSD reader parses, so both containers get every layer feature a PSD gets.
// Qt-free.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy::psd {

struct DocumentDataBlock {
  std::string key;
  std::span<const std::uint8_t> payload;
  bool wide{false};
};

struct DocumentData {
  bool little_endian{false};
  bool large_document{false};
  std::vector<DocumentDataBlock> blocks;
};

// What can go wrong, in the container's own words (PATCHY_TRANSLATE_NOOP texts, so each
// names "the TIFF" or "the PDF"). The first four are thrown as std::runtime_error; the
// last two are notices.
struct DocumentDataMessages {
  const char* mixed_byte_orders{nullptr};
  const char* cut_short{nullptr};
  const char* no_layers{nullptr};
  const char* too_large{nullptr};
  // Little-endian (IBM PC) data the converter had to leave out.
  const char* little_endian_data_dropped{nullptr};
  // Saved channels ('Alph') in a form the converter does not read.
  const char* saved_channels_dropped{nullptr};
};

// The tagged blocks in `data` (the bytes after a TIFF's 36-byte header, or a PDF's whole
// stream). Each block's signature says its byte order: '8BIM' or '8B64' is big-endian,
// "MIB8" or "46B8" little-endian. Bytes after the last block that are not a block are
// ignored. Throws messages.mixed_byte_orders or messages.cut_short.
[[nodiscard]] DocumentData parse_document_data(std::span<const std::uint8_t> data, bool large_document,
                                               const DocumentDataMessages& messages);

[[nodiscard]] bool is_layer_block_key(std::string_view key) noexcept;

// True when a layer block ('Layr', 'Lr16', 'Lr32') has a layer count other than 0 (zero
// reads the same in either byte order).
[[nodiscard]] bool document_data_holds_layers(const DocumentData& data) noexcept;

// The image the blocks belong to, from the container's own description of it.
struct DocumentDataShape {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint16_t depth{8};  // bits per channel: 8, 16 or 32
  std::uint16_t color_mode{0};
  std::uint16_t color_channels{0};
  // Turn an 'Alph' block (saved alpha and spot channels) into the PSD's saved channels:
  // the channel resources and the planes after the composite's color channels. Off, the
  // block passes through and the PSD reader ignores it. Photoshop PDFs carry their saved
  // channels this way; a TIFF keeps them as extra samples of its first directory.
  bool convert_saved_channels{false};
  // The pixels of the block's spot channels, which Photoshop keeps outside it (a PDF's
  // /SpotChannels images): one full-canvas plane per 'spot' record, in the records' order,
  // samples big-endian at `depth`. A spot record with no plane of the right size leaves the
  // saved channels out, with the note.
  std::vector<std::vector<std::uint8_t>> spot_planes;
};

// The PSD stream: header, empty color mode data, `resources`, the layer and mask section,
// and an image data section holding only what the layered read uses (nothing, or the saved
// channels). Throws messages.no_layers or messages.too_large; notices get
// messages.little_endian_data_dropped and messages.saved_channels_dropped.
[[nodiscard]] std::vector<std::uint8_t> photoshop_document_from_document_data(
    const DocumentData& data, const DocumentDataShape& shape, std::vector<std::uint8_t> resources,
    const DocumentDataMessages& messages, std::vector<std::string>* notices);

// One image resource block with an empty name, appended to `resources`.
void append_image_resource(std::vector<std::uint8_t>& resources, std::uint16_t id,
                           std::span<const std::uint8_t> payload);

}  // namespace patchy::psd
