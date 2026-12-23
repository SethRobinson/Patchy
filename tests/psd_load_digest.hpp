#pragma once

// One 64-bit digest of everything a PSD/PSB read produced: the layer tree with its pixels,
// masks, vector caches, metadata and preserved blocks, the saved channels, the document
// metadata and the import notices. Two loads of one file with the same digest are the same
// document, which is what the reader promises for every worker count
// (docs/performance-psd-open.md). Used by psd_core_io's worker tests and by
// `patchy_perf_tests psdopen`, whose printed digests compare two builds on local files.

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/psd_source_colors.hpp"
#include "core/vector_shape.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace patchy::test {

class LoadDigest {
public:
  void bytes(std::span<const std::uint8_t> data) {
    number(data.size());
    // Eight bytes a step: posters hold gigabytes of layer pixels.
    std::size_t offset = 0;
    for (; offset + 8U <= data.size(); offset += 8U) {
      std::uint64_t word = 0;
      std::memcpy(&word, data.data() + offset, sizeof(word));
      mix(word);
    }
    for (; offset < data.size(); ++offset) {
      mix(data[offset]);
    }
  }
  void text(std::string_view value) {
    bytes({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
  }
  template <typename T>
  void number(T value) {
    if constexpr (std::is_same_v<T, double>) {
      mix(std::bit_cast<std::uint64_t>(value));
    } else if constexpr (std::is_same_v<T, float>) {
      mix(std::bit_cast<std::uint32_t>(value));
    } else {
      mix(static_cast<std::uint64_t>(value));
    }
  }
  void rect(const Rect& value) {
    number(value.x);
    number(value.y);
    number(value.width);
    number(value.height);
  }
  void pixels(const PixelBuffer& buffer) {
    number(buffer.width());
    number(buffer.height());
    number(static_cast<int>(buffer.format().color_mode));
    number(static_cast<int>(buffer.format().bit_depth));
    number(buffer.format().channels);
    bytes(buffer.data());
  }
  [[nodiscard]] std::uint64_t value() const noexcept { return hash_; }

private:
  void mix(std::uint64_t word) noexcept {
    hash_ = (hash_ ^ word) * 0x9E3779B97F4A7C15ULL;
    hash_ ^= hash_ >> 32U;
  }

  std::uint64_t hash_{0xCBF29CE484222325ULL};
};

inline void digest_blocks(LoadDigest& digest, const std::vector<UnknownPsdBlock>& blocks) {
  digest.number(blocks.size());
  for (const auto& block : blocks) {
    digest.text(block.key);
    digest.bytes(block.payload);
    digest.number(block.long_length);
    digest.number(block.original_global_index);
  }
}

inline void digest_layer(LoadDigest& digest, const Layer& layer) {
  digest.number(layer.id());
  digest.text(layer.name());
  digest.number(static_cast<int>(layer.kind()));
  digest.number(layer.visible());
  digest.number(layer.clipped());
  digest.number(layer.opacity());
  digest.number(layer.fill_opacity());
  digest.number(static_cast<int>(layer.blend_mode()));
  digest.number(static_cast<std::uint64_t>(layer.lock_flags()));
  digest.number(static_cast<std::uint64_t>(layer.color_label()));
  digest.number(layer.link_group());
  digest.rect(layer.bounds());
  digest.pixels(layer.pixels());
  digest.number(layer.metadata().size());
  for (const auto& [key, value] : layer.metadata()) {
    digest.text(key);
    digest.text(value);
  }
  digest.number(layer.mask().has_value());
  if (const auto& mask = layer.mask(); mask.has_value()) {
    digest.rect(mask->bounds);
    digest.pixels(mask->pixels);
    digest.number(mask->default_color);
    digest.number(mask->disabled);
    digest.number(mask->density);
    digest.number(mask->feather);
    digest.rect(mask->feather_canvas);
  }
  digest.bytes(layer.raw_psd_blending_ranges());
  digest.bytes(layer.raw_psd_group_boundary_blending_ranges());
  digest.number(layer.blend_if_rgb_compatible());
  digest.number(layer.restricted_channels());
  digest.number(layer.channel_restriction_supported());
  digest_blocks(digest, layer.unknown_psd_blocks());
  digest.number(layer.layer_style().effect_count());
  digest.number(layer.layer_style().empty());
  digest.number(layer.smart_filter_stack() != nullptr);
  digest.number(layer.vector_shape() != nullptr);
  if (const auto* shape = layer.vector_shape(); shape != nullptr) {
    digest.number(shape->path.subpaths.size());
    digest.number(shape->origination.size());
    digest.pixels(shape->fill_cache);
    digest.pixels(shape->stroke_cache);
    digest.pixels(shape->effect_matte_cache);
  }
  digest.number(layer.vector_mask() != nullptr);
  if (const auto* mask = layer.vector_mask(); mask != nullptr) {
    digest.number(mask->path.subpaths.size());
    digest.rect(mask->cache_bounds);
    digest.pixels(mask->cache);
  }
  digest.number(layer.psd_native_colors() != nullptr);
  if (const auto& colors = layer.psd_native_colors(); colors != nullptr) {
    digest.number(colors->width);
    digest.number(colors->height);
    for (const auto& plane : colors->planes) {
      digest.bytes(plane);
    }
  }
  digest.number(layer.children().size());
  for (const auto& child : layer.children()) {
    digest_layer(digest, child);
  }
}

[[nodiscard]] inline std::uint64_t psd_load_digest(const Document& document, std::span<const std::string> notices) {
  LoadDigest digest;
  digest.number(document.width());
  digest.number(document.height());
  digest.number(document.layers().size());
  for (const auto& layer : document.layers()) {
    digest_layer(digest, layer);
  }
  digest.number(document.channels().size());
  for (const auto& channel : document.channels()) {
    digest.text(channel.name());
    digest.number(static_cast<int>(channel.kind()));
    digest.number(channel.photoshop_identifier().value_or(0U));
    digest.bytes(channel.raw_photoshop_display_info());
    digest.pixels(channel.pixels());
  }
  const auto& metadata = document.metadata();
  digest.number(metadata.values.size());
  for (const auto& [key, value] : metadata.values) {
    digest.text(key);
    digest.text(value);
  }
  digest_blocks(digest, metadata.unknown_psd_resources);
  digest.bytes(metadata.raw_psd_global_layer_mask_info);
  digest.bytes(metadata.raw_psd_color_mode_data);
  digest.bytes(metadata.raw_psd_image_resources);
  digest.number(metadata.smart_objects.blocks.size());
  digest.number(metadata.smart_filter_effects.blocks.size());
  for (const auto& pattern : metadata.patterns.patterns) {
    digest.text(pattern.id);
    digest.pixels(pattern.tile);
  }
  digest.number(metadata.psd_flat_composite.has_value());
  if (metadata.psd_flat_composite.has_value()) {
    digest.pixels(*metadata.psd_flat_composite);
  }
  digest.number(notices.size());
  for (const auto& notice : notices) {
    digest.text(notice);
  }
  return digest.value();
}

}  // namespace patchy::test
