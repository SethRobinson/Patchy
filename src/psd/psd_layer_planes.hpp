#pragma once

#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_io_internal.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// The layer planes of a PSD/PSB layer section, decoded by several threads
// (docs/performance-psd-open.md). The result never depends on the thread count.

namespace patchy::psd {

// What every layer of one section shares.
struct LayerPlaneFormat {
  std::uint16_t color_mode{0};
  std::uint16_t depth{8};
  bool large_document{false};
  // A 16 or 32-bit file kept at its depth: planes are stored at the file's depth.
  bool native_depth{false};
  const CmykColorConverter* colors{nullptr};
};

// Whether layers of this format keep their color at the file's depth (the rest of a deep
// file, such as 32-bit CMYK, converts to 8 bits), and whether they also keep the file's own
// CMYK, Lab or gray planes for a save in the source color mode.
[[nodiscard]] bool layer_planes_native_color(const LayerPlaneFormat& format) noexcept;
[[nodiscard]] bool layer_planes_keep_source_color(const LayerPlaneFormat& format) noexcept;

struct DecodedLayerPlanes {
  // 8-bit RGB or RGBA. Left empty for a native-color layer without text, where nothing reads it.
  PixelBuffer pixels;
  // RGB or RGBA at the file's depth, when layer_planes_native_color.
  PixelBuffer native_pixels;
  // The file's own color planes, when layer_planes_keep_source_color.
  std::array<std::vector<std::uint8_t>, 4> source_color_planes;
  std::optional<LayerMask> mask;
  std::optional<LayerMask> real_user_mask;
  std::size_t damaged_rows{0};
};

// Reads the channel image data of `records` from `reader`, which stands at the first
// channel. The constructor walks and checks every channel on the calling thread, in file
// order; decoding then runs on psd_decode_workers() threads for the section's size, the
// caller of take() included (1 decodes inside take()). `records`, the reader's bytes and the
// format's colors must outlive this.
class LayerPlaneDecoder {
public:
  LayerPlaneDecoder(BigEndianReader& reader, std::span<const LayerRecord> records, const LayerPlaneFormat& format);
  ~LayerPlaneDecoder();
  LayerPlaneDecoder(const LayerPlaneDecoder&) = delete;
  LayerPlaneDecoder& operator=(const LayerPlaneDecoder&) = delete;

  // The planes of record `index`; each index once, in order. Throws what reading that
  // record's channels throws, so the first bad record in file order decides the error.
  [[nodiscard]] DecodedLayerPlanes take(std::size_t index);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace patchy::psd
