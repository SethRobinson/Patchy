// Layer-record codec for the PSD reader/writer: the per-layer record read
// (bounds/channels/blend/flags/mask/blending-ranges/name and the tagged-block
// walk) and the layer-record write/encode pipeline behind write_layer_record
// and append_encoded_layers. Split out of psd_document_io.cpp as a pure move.

#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"

#include "color/color_management.hpp"
#include "core/adjustment_layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "core/pattern_resource.hpp"
#include "core/psd_source_colors.hpp"
#include "core/smart_object.hpp"
#include "core/style_contour.hpp"
#include "core/text_warp.hpp"
#include "formats/acv_curves_io.hpp"
#include "psd/psd_artboard.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_filter_effects.hpp"
#include "psd/psd_layer_effects.hpp"
#include "psd/psd_patterns.hpp"
#include "psd/psd_smart_objects.hpp"
#include "render/compositor.hpp"
#include "support/string_utils.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>


namespace patchy::psd {

LayerLockFlags layer_locks_from_psd_protection(std::uint32_t protection) noexcept {
  const LayerLockFlags autonest =
      (protection & kPsdProtectArtboardAutonest) != 0U ? kLayerLockArtboardAutonest : kLayerLockNone;
  if ((protection & kPsdProtectAll) != 0U) {
    return kLayerLockAll | autonest;
  }
  return (protection & (kPsdProtectTransparency | kPsdProtectComposite | kPsdProtectPosition)) | autonest;
}

std::uint32_t psd_protection_for_layer(const Layer& layer) {
  const auto locks = layer_lock_flags(layer) & kLayerLockStoredFlags;
  std::uint32_t stored = 0U;
  if (const auto found = layer.metadata().find(kLayerMetadataPsdProtectionFlags); found != layer.metadata().end()) {
    stored = static_cast<std::uint32_t>(std::strtoul(found->second.c_str(), nullptr, 10));
  }
  if (stored != 0U && layer_locks_from_psd_protection(stored) == locks) {
    return stored;
  }
  const auto editing = locks & kLayerLockAll;
  const std::uint32_t singles = editing == kLayerLockAll ? kPsdProtectAll : editing;
  return singles | ((locks & kLayerLockArtboardAutonest) != kLayerLockNone ? kPsdProtectArtboardAutonest : 0U);
}


namespace {

// Keep the original native record on untouched Lab saves. When a supported Lab
// adjustment was edited, replace its modeled fields without canonicalizing its peers.
std::optional<std::vector<std::uint8_t>> edited_lab_adjustment(const Layer& layer, const UnknownPsdBlock& block) {
  if (block.key != "post" && block.key != "thrs" && block.key != "levl" && block.key != "curv" &&
      block.key != "brit" && block.key != "CgEd") return std::nullopt;
  const auto& native = layer.psd_native_colors();
  if (!native || !native->space || native->space->mode != kColorModeLab || !native->imported ||
      native->imported->metadata() == layer.metadata()) return std::nullopt;
  const auto settings = adjustment_settings_from_layer(layer);
  if (!settings) return std::nullopt;
  if (settings->kind == AdjustmentKind::Curves && block.key == "curv")
    return photoshop_curves_payload(settings->curves, &block);
  if (settings->kind == AdjustmentKind::Levels && block.key == "levl" && block.payload.size() >= 42U) {
    auto payload = block.payload;
    const auto records = photoshop_levels_payload(settings->levels);
    std::copy_n(records.begin() + 2, 40, payload.begin() + 2);  // master plus L*, a*, b*
    return payload;
  }
  if (((settings->kind == AdjustmentKind::Posterize && block.key == "post") ||
       (settings->kind == AdjustmentKind::Threshold && block.key == "thrs")) && block.payload.size() >= 2U) {
    auto payload = block.payload;
    payload[0] = 0;
    payload[1] = static_cast<std::uint8_t>(block.key == "post" ? settings->posterize.levels :
                                                                  settings->threshold.level);
    return payload;
  }
  if (settings->kind == AdjustmentKind::BrightnessContrast) {
    const auto& bc = settings->brightness_contrast;
    if (block.key == "brit" && bc.use_legacy && block.payload.size() >= 4U) {
      auto payload = block.payload;
      const auto brightness = static_cast<std::uint16_t>(bc.brightness);
      const auto contrast = static_cast<std::uint16_t>(bc.contrast);
      payload[0] = static_cast<std::uint8_t>(brightness >> 8U);
      payload[1] = static_cast<std::uint8_t>(brightness);
      payload[2] = static_cast<std::uint8_t>(contrast >> 8U);
      payload[3] = static_cast<std::uint8_t>(contrast);
      return payload;  // Keep the Lab flag, means and trailing bytes.
    }
    if (block.key == "CgEd" && parse_photoshop_brightness_contrast_descriptor(block.payload)) {
      BigEndianReader reader(block.payload);
      BigEndianWriter writer;
      writer.write_u32(reader.read_u32());
      auto descriptor = read_descriptor(reader);
      descriptor.values.at("Brgh").integer_value = bc.brightness;
      descriptor.values.at("Cntr").integer_value = bc.contrast;
      write_descriptor(writer, descriptor);
      writer.write_bytes(reader.read_bytes(reader.remaining()));
      return writer.bytes();
    }
  }
  return std::nullopt;
}

// Layer and mask rectangles come straight from the file as four signed edges. Subtracting
// them in 32 bits can overflow (undefined, and in practice a wrapped size that then sizes a
// plane), so form the size in 64 bits and refuse anything past what a PSB can hold. Inverted
// edges are clamped to empty, which is how an empty old-Photoshop layer is stored.
Rect checked_record_rect(std::int32_t left, std::int32_t top, std::int32_t right, std::int32_t bottom,
                         const char* what) {
  const auto width = static_cast<std::int64_t>(right) - static_cast<std::int64_t>(left);
  const auto height = static_cast<std::int64_t>(bottom) - static_cast<std::int64_t>(top);
  if (width > kMaxPsbDimension || height > kMaxPsbDimension) {
    throw std::runtime_error(std::string("Invalid PSD ") + what + " rectangle");
  }
  return Rect{left, top, static_cast<std::int32_t>(std::max<std::int64_t>(0, width)),
              static_cast<std::int32_t>(std::max<std::int64_t>(0, height))};
}

bool payload_contains_ascii(std::span<const std::uint8_t> payload, std::string_view marker) {
  const auto begin = reinterpret_cast<const char*>(payload.data());
  const auto end = begin + payload.size();
  return std::search(begin, end, marker.begin(), marker.end()) != end;
}

bool encoded_layer_uses_source_state(const EncodedLayer& encoded) noexcept {
  return encoded.layer != nullptr && encoded.kind != EncodedLayerKind::GroupBoundary;
}

std::string encoded_layer_name(const EncodedLayer& encoded) {
  return encoded.kind == EncodedLayerKind::GroupBoundary ? "</Layer group>" : encoded.layer->name();
}

bool encoded_layer_is_section(const EncodedLayer& encoded) noexcept {
  return encoded.kind == EncodedLayerKind::Group || encoded.kind == EncodedLayerKind::GroupBoundary;
}

// Folder, closing and adjustment records hold no pixels. Photoshop writes them in one shape:
// a zero rect, empty channels, the "pixel data irrelevant" flag and an explicit lspf
// (docs/psd-layer-blocks.md, "Folder records" and "Adjustment records").
bool encoded_layer_has_no_pixels(const EncodedLayer& encoded) noexcept {
  return encoded_layer_is_section(encoded) || encoded.kind == EncodedLayerKind::Adjustment ||
         encoded.kind == EncodedLayerKind::AdjustmentPlaceholder;
}

// An adjustment layer Patchy keeps without applying it: the model holds a pixel layer without
// pixels. One something was painted on is an ordinary pixel layer to the writer.
bool layer_is_empty_adjustment_placeholder(const Layer& layer) {
  return layer.kind() == LayerKind::Pixel && layer.pixels().empty() && !layer_is_vector_shape(layer) &&
         has_adjustment_block(layer.unknown_psd_blocks());
}

BlendMode encoded_layer_blend_mode(const EncodedLayer& encoded) noexcept {
  if (!encoded_layer_uses_source_state(encoded)) {
    return BlendMode::Normal;
  }
  const auto mode = encoded.layer->blend_mode();
  // Photoshop keeps Pass Through in the folder's lsct block only: the record itself says Normal.
  // Every other mode stands in both places.
  return encoded.kind == EncodedLayerKind::Group && mode == BlendMode::PassThrough ? BlendMode::Normal : mode;
}

float encoded_layer_opacity(const EncodedLayer& encoded) noexcept {
  return encoded_layer_uses_source_state(encoded) ? encoded.layer->opacity() : 1.0F;
}

bool encoded_layer_visible(const EncodedLayer& encoded) noexcept {
  return encoded_layer_uses_source_state(encoded) ? encoded.layer->visible() : true;
}

std::uint8_t encoded_layer_clipping(const EncodedLayer& encoded) noexcept {
  // Divider records (Group folders + GroupBoundary) always write clipping 0:
  // Photoshop cannot clip groups and boundary records carry no layer state.
  return encoded_layer_uses_source_state(encoded) && encoded.kind != EncodedLayerKind::Group &&
                 encoded.layer->clipped()
             ? 1U
             : 0U;
}

std::uint32_t group_section_divider_type(const Layer& layer) {
  if (!layer_group_expanded(layer)) {
    return 2U;
  }
  return 1U;
}

std::vector<std::uint8_t> section_divider_payload(std::uint32_t type, BlendMode blend_mode,
                                                  bool include_blend_mode) {
  BigEndianWriter payload;
  payload.write_u32(type);
  if (include_blend_mode) {
    write_signature(payload, {'8', 'B', 'I', 'M'});
    write_signature(payload, blend_mode_key(writable_layer_blend_mode(blend_mode)));
  }
  return payload.bytes();
}

// Per-layer smart object blocks reference embedded sources stored in the document-global
// 'lnk2'/'lnkD' blocks. Photoshop opens a file where those references dangle, but its
// save pipeline fails ("disk error (-1)"), so they must never be written without the data.
bool is_smart_object_reference_block(std::string_view key) {
  return key == "PlLd" || key == "plLd" || key == "SoLd" || key == "SoLE";
}

const UnknownPsdBlock* find_layer_block(const Layer& layer, std::string_view key);

bool should_skip_layer_block(const EncodedLayer& encoded, const UnknownPsdBlock& block, bool generated_text_block,
                             bool generated_style_block, bool generated_vector_blocks) {
  // Runtime/legacy compound markers travel in plug-in resource 4211. Unknown
  // per-layer keys make Photoshop warn that editable data will be discarded.
  if (block.key == "pvcl" || block.key == "pvfi" ||
      block.key == "luni" || block.key == "plFX" || block.key == "lspf" || block.key == "lclr" ||
      block.key == "lmgm" ||
      block.key == "vmgm" || block.key == "infx" || block.key == "clbl" ||
      (block.key == "plAD" && encoded.kind == EncodedLayerKind::Adjustment)) {
    return true;
  }
  // A modeled channel restriction regenerates 'brst' (or drops it when nothing
  // is restricted); only unmodelable payloads re-emit the preserved block.
  if (block.key == "brst" && encoded.layer != nullptr &&
      encoded.layer->channel_restriction_supported()) {
    return true;
  }
  // Edited vector content regenerates its blocks; the preserved originals
  // would be stale (dirty-or-verbatim rule). vowv rides along with vogk.
  if (generated_vector_blocks && (is_vector_content_block_key(block.key) || block.key == "vowv")) {
    return true;
  }
  // A moved/transformed smart object regenerates its placed-layer blocks (see the
  // block_dirty handling at the end of write_layer_record) instead of re-emitting the
  // stale originals.
  if (encoded.layer != nullptr && is_smart_object_reference_block(block.key) &&
      layer_smart_object_block_dirty(*encoded.layer)) {
    return true;
  }
  if (!encoded.preserve_native_color_blocks && encoded.kind == EncodedLayerKind::Adjustment &&
      is_native_adjustment_block_key(block.key)) {
    return true;
  }
  if (encoded.omit_blocks_refused_at_32_bits && adjustment_block_key_refused_at_32_bits(block.key)) {
    return true;
  }
  // The Brightness/Contrast emitter owns 'CgEd' (preserved, regenerated, or
  // deliberately absent); re-emitting the raw block beside it would leave a
  // stale descriptor Photoshop reads as authoritative over the new values.
  if (!encoded.preserve_native_color_blocks && encoded.kind == EncodedLayerKind::Adjustment && block.key == "CgEd" && encoded.layer != nullptr) {
    if (const auto settings = adjustment_settings_from_layer(*encoded.layer);
        settings.has_value() && settings->kind == AdjustmentKind::BrightnessContrast) {
      return true;
    }
    // A Channel Mixer's 'CgEd' only names the preset it came from; once the mix is edited
    // that name is stale, so it goes.
    if (const auto settings = adjustment_settings_from_layer(*encoded.layer);
        settings.has_value() && settings->kind == AdjustmentKind::ChannelMixer) {
      const auto* original = find_layer_block(*encoded.layer, "mixr");
      return original == nullptr ||
             photoshop_channel_mixer_payload(settings->channel_mixer, original) != original->payload;
    }
  }
  if (generated_style_block && (block.key == "lfx2" || block.key == "lfxs" || block.key == "lrFX" || block.key == "lmfx")) {
    return true;
  }
  if (generated_text_block && (block.key == "TySh" || block.key == "tySh")) {
    return true;
  }
  return encoded.kind == EncodedLayerKind::Group && (block.key == "lsct" || block.key == "lsdk");
}

bool layer_preserves_photoshop_layer_style(const Layer& layer) {
  return std::any_of(layer.unknown_psd_blocks().begin(), layer.unknown_psd_blocks().end(),
                     [](const UnknownPsdBlock& block) {
                       return block.key == "lfx2" || block.key == "lfxs" || block.key == "lrFX" || block.key == "lmfx";
                     });
}

const UnknownPsdBlock* find_layer_block(const Layer& layer, std::string_view key) {
  for (const auto& block : layer.unknown_psd_blocks()) {
    if (block.key == key) {
      return &block;
    }
  }
  return nullptr;
}

// A shape layer's own path carries Photoshop's vector-mask parameters too
// (photoshop-shape-feather.psd: the same mask-data parameters form and
// derived plane as a vector mask on a pixel layer). Returns the mask whose
// non-default density/feather need the parameters form, from either slot.
std::optional<LayerVectorMask> parameterized_vector_mask(const Layer& layer) {
  if (const auto* mask = layer.vector_mask();
      mask != nullptr && (mask->density != 255 || mask->feather > 0.0)) {
    return *mask;
  }
  const auto* shape = layer.vector_shape();
  if (shape == nullptr || shape->path.empty() || (shape->density == 255 && !(shape->feather > 0.0))) {
    return std::nullopt;
  }
  LayerVectorMask mask;
  mask.path = shape->path;
  mask.disabled = shape->path_disabled;
  mask.inverted = shape->path_inverted;
  mask.density = shape->density;
  mask.feather = shape->feather;
  return mask;
}

// Photoshop writes only the parameter bits that are set (feather alone is a
// 28-byte section, density alone 20, both 28), so mirror that.
std::uint8_t vector_parameter_flags(const LayerVectorMask& mask) {
  std::uint8_t flags = 0;
  if (mask.density != 255) { flags |= 0x04U; }
  if (mask.feather > 0.0) { flags |= 0x08U; }
  return flags;
}

// A deep document's mask plane (any stored depth) as big-endian samples at `depth`.
EncodedChannel encode_mask_at_depth(const PixelBuffer& mask_pixels, BitDepth depth, bool large_document) {
  const auto converted = convert_pixel_buffer_depth(mask_pixels, depth, SampleKind::Coverage);
  return encode_channel_at_depth(kChannelUserMask, converted.width(), converted.height(),
                                 big_endian_plane(converted, 0), depth, large_document);
}

// The mask channel of an adjustment or group record in a deep document: the raster mask,
// else the baked plane of a parameterized vector mask (the 8-bit encoders' rules).
void append_deep_mask_channel(const Layer& layer, EncodedLayer& encoded, BitDepth depth, bool large_document) {
  if (layer.mask().has_value()) {
    const auto& mask = *layer.mask();
    if (mask.bounds.width != mask.pixels.width() || mask.bounds.height != mask.pixels.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layer mask bounds do not match mask pixels"));
    }
    encoded.channels.push_back(encode_mask_at_depth(mask.pixels, depth, large_document));
  } else if (const auto parameters = parameterized_vector_mask(layer); parameters.has_value()) {
    const auto plane = vector_mask_derived_plane(*parameters);
    if (!plane.bounds.empty()) {
      encoded.channels.push_back(encode_mask_at_depth(plane.pixels, depth, large_document));
    }
  }
}

// Photoshop gives every adjustment record a mask channel. Without a painted mask it holds the
// vector mask's coverage (8-bit files, enabled mask) or nothing, which means full coverage, and
// write_layer_record marks it as rendered (docs/psd-layer-blocks.md, "Adjustment records").
void append_rendered_mask_channel(const Layer& layer, EncodedLayer& encoded, BitDepth depth, bool large_document) {
  encoded.rendered_mask_bounds = Rect{};
  if (const auto* mask = layer.vector_mask();
      depth == BitDepth::UInt8 && mask != nullptr && !mask->disabled && !mask->inverted) {
    const auto plane = vector_mask_derived_plane(*mask);
    if (!plane.bounds.empty()) {
      encoded.rendered_mask_bounds = plane.bounds;
      encoded.channels.push_back(encode_channel(kChannelUserMask, plane.pixels.width(), plane.pixels.height(),
                                                plane.pixels.data(), large_document));
      return;
    }
  }
  encoded.channels.push_back(EncodedChannel{kChannelUserMask, 0, 0, kCompressionRaw, {}});
}

// encode_layer for a 16 or 32-bit document: the same channels in the same order, with
// samples at `depth`. Rasters an 8-bit generator produced (text, smart object previews)
// convert on the way out.
EncodedLayer encode_deep_layer(const Layer& layer, bool large_document, bool bottom_record, Rect canvas,
                               BitDepth depth, const PixelBuffer& source, Rect bounds) {
  if (source.format().channels < 3 || source.format().channels > 4) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export currently supports RGB/RGBA 8-bit layers only"));
  }
  const auto pixels = convert_pixel_buffer_depth(source, depth, SampleKind::Color);
  EncodedLayer encoded;
  encoded.layer = &layer;
  encoded.kind = EncodedLayerKind::Pixel;
  encoded.bounds = bounds.empty() ? Rect::from_size(pixels.width(), pixels.height()) : bounds;
  encoded.blending_ranges = &layer.raw_psd_blending_ranges();
  std::vector<std::uint16_t> channel_ids{kChannelRed, kChannelGreen, kChannelBlue};
  const bool photoshop_background = bottom_record && encoded.bounds.x == canvas.x && encoded.bounds.y == canvas.y &&
                                    encoded.bounds.width == canvas.width && encoded.bounds.height == canvas.height;
  if (pixels.format().channels >= 4 || !photoshop_background) {
    channel_ids.push_back(kChannelTransparency);
  }
  if (layer.mask().has_value()) {
    const auto& mask = *layer.mask();
    if (mask.bounds.width != mask.pixels.width() || mask.bounds.height != mask.pixels.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layer mask bounds do not match mask pixels"));
    }
    channel_ids.push_back(kChannelUserMask);
  }
  CoverageBuffer derived_plane;
  if (const auto parameters = parameterized_vector_mask(layer);
      parameters.has_value() && !layer.mask().has_value()) {
    derived_plane = vector_mask_derived_plane(*parameters);
    if (!derived_plane.bounds.empty()) {
      channel_ids.push_back(kChannelUserMask);
    }
  }
  encoded.channels.reserve(channel_ids.size());
  for (std::size_t channel_index = 0; channel_index < channel_ids.size(); ++channel_index) {
    const auto channel_id = channel_ids[channel_index];
    if (channel_id == kChannelUserMask) {
      encoded.channels.push_back(encode_mask_at_depth(
          layer.mask().has_value() ? layer.mask()->pixels : derived_plane.pixels, depth, large_document));
      continue;
    }
    const auto source_channel = channel_id == kChannelTransparency ? std::size_t{3} : channel_index;
    encoded.channels.push_back(encode_channel_at_depth(channel_id, pixels.width(), pixels.height(),
                                                       big_endian_plane(pixels, source_channel), depth,
                                                       large_document));
  }
  return encoded;
}

EncodedLayer encode_layer(const Layer& layer, bool large_document, bool bottom_record, Rect canvas,
                          BitDepth depth) {
  if (layer.kind() != LayerKind::Pixel) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export currently supports pixel and group layers only"));
  }
  if (layer_is_vector_shape(layer)) {
    // Photoshop's shape/fill layer convention (docs/vector-psd-encodings.md): empty
    // record bounds and 2-byte channels (just the compression marker) for
    // transparency + RGB; the fill regenerates from the vector blocks.
    EncodedLayer encoded;
    encoded.layer = &layer;
    encoded.kind = EncodedLayerKind::Pixel;
    encoded.bounds = Rect{};
    encoded.blending_ranges = &layer.raw_psd_blending_ranges();
    for (const auto channel_id :
         {kChannelTransparency, kChannelRed, kChannelGreen, kChannelBlue}) {
      encoded.channels.push_back(EncodedChannel{channel_id, 0, 0, kCompressionRaw, {}});
    }
    if (depth != BitDepth::UInt8 && layer.mask().has_value()) {
      encoded.channels.push_back(encode_mask_at_depth(layer.mask()->pixels, depth, large_document));
    } else if (layer.mask().has_value() && layer.mask()->pixels.format() == PixelFormat::gray8()) {
      const auto& mask_pixels = layer.mask()->pixels;
      encoded.channels.push_back(encode_channel(kChannelUserMask, mask_pixels.width(),
                                                mask_pixels.height(), mask_pixels.data(),
                                                large_document));
    }
    return encoded;
  }
  // The merged image uses the displayed raster, but the PSD layer channel data
  // precedes the shared filter mask. An intervening pixel edit invalidates the pair.
  const auto* stack = layer.smart_filter_stack();
  const auto* preview = stack ? stack->layer_preview.get() : nullptr;
  if (preview && !preview->matches(layer)) preview = nullptr;
  const auto& source = preview ? preview->unmasked : layer.pixels();
  const auto bounds = preview ? preview->unmasked_bounds : layer.bounds();
  if (depth != BitDepth::UInt8) {
    return encode_deep_layer(layer, large_document, bottom_record, canvas, depth, source, bounds);
  }
  const auto pixels = convert_pixel_buffer_depth(source, depth, SampleKind::Color);
  if (pixels.format().bit_depth != BitDepth::UInt8 || pixels.format().channels < 3 || pixels.format().channels > 4) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export currently supports RGB/RGBA 8-bit layers only"));
  }

  EncodedLayer encoded;
  encoded.layer = &layer;
  encoded.kind = EncodedLayerKind::Pixel;
  encoded.bounds = bounds;
  if (encoded.bounds.empty()) encoded.bounds = Rect::from_size(pixels.width(), pixels.height());
  encoded.blending_ranges = &layer.raw_psd_blending_ranges();
  std::vector<std::uint16_t> channel_ids{kChannelRed, kChannelGreen, kChannelBlue};
  // Photoshop reads a pixel record with no transparency channel as its Background layer: opaque
  // over the WHOLE canvas, whatever the record bounds say. It writes one only as the bottom
  // record covering exactly the canvas, so an opaque (RGB) layer anywhere else gets an all-255
  // transparency channel; without it an imported photo painted over every layer beneath it
  // (September 2026: a poster that rendered blank in Photoshop).
  const bool photoshop_background = bottom_record && encoded.bounds.x == canvas.x && encoded.bounds.y == canvas.y &&
                                    encoded.bounds.width == canvas.width && encoded.bounds.height == canvas.height;
  if (pixels.format().channels >= 4 || !photoshop_background) {
    channel_ids.push_back(kChannelTransparency);
  }
  if (layer.mask().has_value()) {
    const auto& mask = *layer.mask();
    if (mask.pixels.format() != PixelFormat::gray8()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export requires 8-bit grayscale layer masks"));
    }
    if (mask.bounds.width != mask.pixels.width() || mask.bounds.height != mask.pixels.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layer mask bounds do not match mask pixels"));
    }
    channel_ids.push_back(kChannelUserMask);
  }
  // Non-default vector-mask density/feather ride the mask-parameters form,
  // which Photoshop pairs with a baked "derived" user-mask plane
  // (docs/vector-psd-encodings.md). Only when no real raster mask occupies the slot.
  CoverageBuffer derived_plane;
  if (const auto parameters = parameterized_vector_mask(layer);
      parameters.has_value() && !layer.mask().has_value()) {
    derived_plane = vector_mask_derived_plane(*parameters);
    if (!derived_plane.bounds.empty()) {
      channel_ids.push_back(kChannelUserMask);
    }
  }

  const auto pixel_count = static_cast<std::size_t>(pixels.width()) * static_cast<std::size_t>(pixels.height());
  encoded.channels.reserve(channel_ids.size());
  for (std::size_t channel_index = 0; channel_index < channel_ids.size(); ++channel_index) {
    const auto channel_id = channel_ids[channel_index];
    if (channel_id == kChannelUserMask) {
      const auto& mask_pixels =
          layer.mask().has_value() ? layer.mask()->pixels : derived_plane.pixels;
      encoded.channels.push_back(encode_channel(channel_id, mask_pixels.width(), mask_pixels.height(),
                                                mask_pixels.data(), large_document));
    } else {
      std::vector<std::uint8_t> channel;
      channel.resize(pixel_count, 255U);
      const auto source_channel = channel_id == kChannelTransparency ? 3 : channel_index;
      if (source_channel < static_cast<std::size_t>(pixels.format().channels)) {
        for (std::size_t i = 0; i < pixel_count; ++i) {
          channel[i] = pixels.data()[i * pixels.format().channels + source_channel];
        }
      }
      encoded.channels.push_back(encode_channel(channel_id, pixels.width(), pixels.height(), channel, large_document));
    }
  }
  return encoded;
}

EncodedLayer encode_adjustment_layer(const Layer& layer, bool large_document, BitDepth depth) {
  const bool placeholder = layer_is_empty_adjustment_placeholder(layer);
  if (!placeholder && (layer.kind() != LayerKind::Adjustment || !adjustment_settings_from_layer(layer).has_value())) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Adjustment layer is missing Patchy adjustment settings"));
  }

  EncodedLayer encoded;
  encoded.layer = &layer;
  encoded.kind = placeholder ? EncodedLayerKind::AdjustmentPlaceholder : EncodedLayerKind::Adjustment;
  // The record rect stays empty like a folder's, although the model gives the layer canvas-sized
  // bounds: it sizes the empty channels add_empty_record_channels gives the record.
  encoded.blending_ranges = &layer.raw_psd_blending_ranges();
  if (depth != BitDepth::UInt8) {
    append_deep_mask_channel(layer, encoded, depth, large_document);
  } else if (layer.mask().has_value()) {
    const auto& mask = *layer.mask();
    if (mask.pixels.format() != PixelFormat::gray8()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export requires 8-bit grayscale layer masks"));
    }
    if (mask.bounds.width != mask.pixels.width() || mask.bounds.height != mask.pixels.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layer mask bounds do not match mask pixels"));
    }
    encoded.channels.push_back(encode_channel(kChannelUserMask, mask.pixels.width(), mask.pixels.height(),
                                              mask.pixels.data(), large_document));
  } else if (const auto parameters = parameterized_vector_mask(layer); parameters.has_value()) {
    const auto plane = vector_mask_derived_plane(*parameters);
    if (!plane.bounds.empty()) {
      encoded.channels.push_back(encode_channel(kChannelUserMask, plane.pixels.width(), plane.pixels.height(),
                                                plane.pixels.data(), large_document));
    }
  }
  if (encoded.channels.empty()) {
    append_rendered_mask_channel(layer, encoded, depth, large_document);
  }
  return encoded;
}

EncodedLayer encode_group_boundary(const Layer& layer) {
  EncodedLayer encoded;
  encoded.kind = EncodedLayerKind::GroupBoundary;
  encoded.blending_ranges = &layer.raw_psd_group_boundary_blending_ranges();
  return encoded;
}

EncodedLayer encode_group(const Layer& layer, bool large_document, BitDepth depth) {
  EncodedLayer encoded;
  encoded.layer = &layer;
  encoded.kind = EncodedLayerKind::Group;
  // The record rect stays empty, as Photoshop writes it whatever the folder holds: it sizes the
  // empty channels add_empty_record_channels gives the record. A mask has its own rect.
  encoded.blending_ranges = &layer.raw_psd_blending_ranges();
  // Photoshop carries a group's raster mask on the folder record: the -2
  // channel plus the mask-data block (write_layer_record adds the block).
  if (depth != BitDepth::UInt8) {
    append_deep_mask_channel(layer, encoded, depth, large_document);
  } else if (layer.mask().has_value()) {
    const auto& mask = *layer.mask();
    if (mask.pixels.format() != PixelFormat::gray8()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export requires 8-bit grayscale layer masks"));
    }
    if (mask.bounds.width != mask.pixels.width() || mask.bounds.height != mask.pixels.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layer mask bounds do not match mask pixels"));
    }
    encoded.channels.push_back(encode_channel(kChannelUserMask, mask.pixels.width(), mask.pixels.height(),
                                              mask.pixels.data(), large_document));
  } else if (const auto parameters = parameterized_vector_mask(layer); parameters.has_value()) {
    const auto plane = vector_mask_derived_plane(*parameters);
    if (!plane.bounds.empty()) {
      encoded.channels.push_back(encode_channel(kChannelUserMask, plane.pixels.width(), plane.pixels.height(),
                                                plane.pixels.data(), large_document));
    }
  }
  return encoded;
}

}  // namespace

bool has_adjustment_block(const std::vector<UnknownPsdBlock>& blocks) {
  return std::any_of(blocks.begin(), blocks.end(), [](const UnknownPsdBlock& block) {
    return is_native_adjustment_block_key(block.key) || photoshop_placeholder_adjustment_kind(block.key) != nullptr;
  });
}

LayerRecord read_layer_record(BigEndianReader& reader, bool large_document,
                              const CmykColorConverter& cmyk, std::span<const TextFrameGeometry> text_frames,
                              bool has_text_engine, bool named_key_text_engine) {
  LayerRecord record;
  bool saw_lfx2_block = false;
  std::optional<std::size_t> lrfx_block_index;
  const auto top = static_cast<std::int32_t>(reader.read_u32());
  const auto left = static_cast<std::int32_t>(reader.read_u32());
  const auto bottom = static_cast<std::int32_t>(reader.read_u32());
  const auto right = static_cast<std::int32_t>(reader.read_u32());
  record.bounds = checked_record_rect(left, top, right, bottom, "layer");

  const auto channel_count = reader.read_u16();
  for (std::uint16_t i = 0; i < channel_count; ++i) {
    record.channels.push_back(LayerChannelInfo{
        reader.read_u16(),
        large_document ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32())});
  }

  const auto signature = read_signature(reader);
  if (signature != std::array<char, 4>{'8', 'B', 'I', 'M'} &&
      signature != std::array<char, 4>{'8', 'B', '6', '4'}) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid PSD layer blend mode signature"));
  }
  record.blend_mode = blend_mode_from_key(read_signature(reader));
  record.opacity = reader.read_u8();
  record.clipping = reader.read_u8() != 0;
  const auto flags = reader.read_u8();
  record.visible = (flags & 0x02U) == 0;
  record.fx_expanded = (flags & 0x20U) != 0;
  reader.skip(1);  // filler

  const auto extra_length = read_section_length(reader, "layer extra data");
  BigEndianReader extra_reader(reader.read_span(extra_length));
  const auto extra_end = extra_reader.remaining();
  if (extra_length >= 8) {
    const auto mask_length = read_section_length(extra_reader, "layer mask data");
    const auto mask_end = extra_reader.position() + mask_length;
    if (mask_length > extra_reader.remaining()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer mask exceeds the layer record"));
    }
    if (mask_length >= 18U) {
      const auto mask_top = static_cast<std::int32_t>(extra_reader.read_u32());
      const auto mask_left = static_cast<std::int32_t>(extra_reader.read_u32());
      const auto mask_bottom = static_cast<std::int32_t>(extra_reader.read_u32());
      const auto mask_right = static_cast<std::int32_t>(extra_reader.read_u32());
      const auto default_color = extra_reader.read_u8();
      const auto mask_flags = extra_reader.read_u8();
      // Flag bit 0 ("position relative to layer" in the spec) is how Photoshop persists the
      // layer/mask link toggle: 1 means the chain icon is off (unlinked).
      record.mask = LayerMaskInfo{checked_record_rect(mask_left, mask_top, mask_right, mask_bottom, "layer mask"),
                                  default_color, (mask_flags & 0x02U) != 0, (mask_flags & 0x01U) == 0};
      // Bit 3: the stored plane was rendered from other data (Photoshop's baked
      // vector-mask coverage). Bit 4: mask parameters follow - flags byte with
      // bit 0 user density (u8), bit 1 user feather (f64), bit 2 vector density
      // (u8, raw 0..255), bit 3 vector feather (f64). Captured layout in
      // docs/vector-psd-encodings.md.
      record.mask->from_rendering = (mask_flags & 0x08U) != 0;
      // The 36+ byte form carries the real-user-mask fields (flags, default
      // color, rect) DIRECTLY after the section flags, ahead of any mask
      // parameters. Adobe's format document lists the parameters first;
      // Photoshop 27.9 writes 48 bytes in this order (captured in
      // photoshop-both-masks-params.psd). The 20-byte form has 2 pad bytes
      // here and the 28-byte parameters-only form has no real fields. Length
      // alone does not decide: a painted (bit 3 clear) mask whose parameters
      // run past 36 bytes - Patchy writes 40 for all four - has no real
      // fields, and Photoshop 27.9 reads it parameters-first too.
      const bool parameters_only = (mask_flags & 0x18U) == 0x10U;
      if (mask_length >= 36U && !parameters_only && mask_end - extra_reader.position() >= 18U) {
        const auto real_flags = extra_reader.read_u8();
        const auto real_default_color = extra_reader.read_u8();
        const auto real_top = static_cast<std::int32_t>(extra_reader.read_u32());
        const auto real_left = static_cast<std::int32_t>(extra_reader.read_u32());
        const auto real_bottom = static_cast<std::int32_t>(extra_reader.read_u32());
        const auto real_right = static_cast<std::int32_t>(extra_reader.read_u32());
        record.mask->real_user_mask = LayerMaskInfo::RealUserMask{
            checked_record_rect(real_left, real_top, real_right, real_bottom, "layer mask"), real_default_color,
            (real_flags & 0x02U) != 0, (real_flags & 0x01U) == 0};
      }
      if ((mask_flags & 0x10U) != 0 && extra_reader.position() < mask_end) {
        const auto parameter_flags = extra_reader.read_u8();
        if ((parameter_flags & 0x01U) != 0 && extra_reader.position() < mask_end) {
          record.mask->user_density = extra_reader.read_u8();
        }
        if ((parameter_flags & 0x02U) != 0 && mask_end - extra_reader.position() >= 8U) {
          record.mask->user_feather = read_f64(extra_reader);
        }
        if ((parameter_flags & 0x04U) != 0 && extra_reader.position() < mask_end) {
          record.mask->vector_density = extra_reader.read_u8();
        }
        if ((parameter_flags & 0x08U) != 0 && mask_end - extra_reader.position() >= 8U) {
          record.mask->vector_feather = read_f64(extra_reader);
        }
      }
    }
    if (extra_reader.position() < mask_end) {
      extra_reader.skip(mask_end - extra_reader.position());
    }
    const auto blending_ranges_length = read_section_length(extra_reader, "layer blending ranges");
    if (extra_reader.position() > extra_end || blending_ranges_length > extra_end - extra_reader.position()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer blending ranges exceed the layer record"));
    }
    record.blending_ranges = extra_reader.read_bytes(blending_ranges_length);
    if (extra_reader.position() < extra_end) {
      record.name = read_pascal_string(extra_reader, 4);
    }
    while (extra_reader.position() + 12 <= extra_end) {
      const auto block_signature = read_signature(extra_reader);
      if (block_signature != std::array<char, 4>{'8', 'B', 'I', 'M'} &&
          block_signature != std::array<char, 4>{'8', 'B', '6', '4'}) {
        break;
      }
      const auto block_key = read_signature(extra_reader);
      const auto key = key_string(block_key);
      // Photoshop's parser picks the length width BY KEY (the documented 8-byte set)
      // in PSBs; the '8B64' signature additionally marks extras like 'cinf'. Both
      // rules must apply on read: PS 2023 writes e.g. 'lnk2' as '8BIM' + u64 in
      // PSBs, and honoring the signature alone misreads the length and derails the
      // whole block walk (the 10cm-table-tent linked-SO regression).
      const bool wide_length = block_signature == std::array<char, 4>{'8', 'B', '6', '4'} ||
                               (large_document && tagged_block_length_is_u64(key));
      if (wide_length && extra_end - extra_reader.position() < 8U) {
        break;
      }
      const auto block_length =
          wide_length ? extra_reader.read_u64() : static_cast<std::uint64_t>(extra_reader.read_u32());
      if (block_length > extra_end - extra_reader.position()) {
        break;
      }
      auto payload = extra_reader.read_bytes(static_cast<std::size_t>(block_length));
      record.additional_blocks.push_back(UnknownPsdBlock{key, payload, wide_length});
      if (key == "iOpa" && payload.size() == 4U) {
        record.fill_opacity = payload[0];
      }
      if (key == "luni") {
        if (auto unicode_name = read_unicode_string_payload(record.additional_blocks.back().payload);
            unicode_name.has_value()) {
          record.name = *unicode_name;
        }
      }
      if (key == "TySh") {
        record.text_source_block = key;
        const auto& text_payload = record.additional_blocks.back().payload;
        const bool patchy_signed = payload_has_patchy_generated_text_signature(text_payload);
        std::vector<PsdTextStyleRun> imported_runs;
        std::vector<PsdTextParagraphRun> imported_paragraphs;
        record.text_patchy_generated_type_block = record.text_patchy_generated_type_block || patchy_signed;
        record.text_patchy_photoshop_layout =
            record.text_patchy_photoshop_layout ||
            (patchy_signed && payload_contains_ascii(text_payload, "/StyleRunAlignment"));
        // The layer's 'Txt2' object (TextIndex), when the document has one.
        const auto type_geometry = extract_type_tool_geometry(text_payload);
        const auto* text_object = type_geometry && type_geometry->text_index >= 0 &&
                                          static_cast<std::size_t>(type_geometry->text_index) < text_frames.size()
                                      ? &text_frames[static_cast<std::size_t>(type_geometry->text_index)]
                                      : nullptr;
        // Each paragraph takes the composer and direction of the Txt2 paragraph run its first
        // character sits in; a paragraph no sheet names keeps World-Ready, as Photoshop 2026
        // lays it out. Photoshop reads the direction only there (/33), so it wins over a TySh
        // key another editor wrote (Photon Studio's /Direction 1 beside /33 0 opens left to
        // right in Photoshop, GitHub issue 683). Photoshop has no auto direction: a paragraph
        // nothing marks right to left is left to right, so one whose first strong character
        // would make auto lay it out right to left (Arabic, Hebrew) is stored as "ltr", which
        // keeps Photoshop's line order and its /Justification on the side Photoshop draws it.
        const auto apply_paragraph_composers = [text_object, named_key_text_engine](
                                                   std::vector<PsdTextParagraphRun>& paragraphs,
                                                   std::string_view text) {
          if (named_key_text_engine) {
            // The old named-key engine has the Latin composer only, and Photoshop 2026 lays every
            // type layer of such a document out with it, the old-text layers (a TySh with no
            // object) included: a save that said World-Ready moved the centered lines of
            // mow_master.psd by the paragraph-end kern (Photoshop readback, November 2026).
            for (auto& paragraph : paragraphs) {
              paragraph.composer = 0;
            }
          }
          if (text_object != nullptr) {
            for (auto& paragraph : paragraphs) {
              int start = 0;
              for (const auto& entry : text_object->paragraph_composers) {
                if (paragraph.start < start + entry.length) {
                  paragraph.composer = entry.composer.value_or(paragraph.composer);
                  // Hyphenate, its settings and the Kashida width: Photoshop trusts the Txt2
                  // object over the TySh run (GitHub issue 683).
                  paragraph.auto_hyphenate = entry.auto_hyphenate.value_or(paragraph.auto_hyphenate);
                  paragraph.kashida_width = entry.kashida_width.value_or(paragraph.kashida_width);
                  paragraph.every_line_composer =
                      entry.every_line_composer.value_or(paragraph.every_line_composer);
                  paragraph.list = entry.list.value_or(paragraph.list);
                  paragraph.hyphenated_word_size =
                      entry.hyphenated_word_size.value_or(paragraph.hyphenated_word_size);
                  paragraph.pre_hyphen = entry.pre_hyphen.value_or(paragraph.pre_hyphen);
                  paragraph.post_hyphen = entry.post_hyphen.value_or(paragraph.post_hyphen);
                  paragraph.consecutive_hyphens = entry.consecutive_hyphens.value_or(paragraph.consecutive_hyphens);
                  paragraph.hyphenation_zone = entry.hyphenation_zone.value_or(paragraph.hyphenation_zone);
                  paragraph.hyphenate_capitalized =
                      entry.hyphenate_capitalized.value_or(paragraph.hyphenate_capitalized);
                  if (entry.direction == 1) {
                    paragraph.direction = "rtl";
                  } else if (entry.direction == 0 && paragraph.direction == "rtl") {
                    paragraph.direction.clear();
                  }
                  break;
                }
                start += entry.length;
              }
            }
          }
          const auto utf16 = utf8_to_utf16(text);
          for (auto& paragraph : paragraphs) {
            if (!paragraph.direction.empty() || paragraph.start < 0 ||
                static_cast<std::size_t>(paragraph.start) >= utf16.size()) {
              continue;
            }
            const auto length = std::min(static_cast<std::size_t>(std::max(0, paragraph.length)),
                                         utf16.size() - static_cast<std::size_t>(paragraph.start));
            const std::span<const std::uint16_t> range(utf16.data() + paragraph.start, length);
            if (first_strong_text_direction(range) == "rtl") {
              paragraph.direction = "ltr";
            }
          }
          // Photoshop's indents are on the start and end sides, Patchy's on the left and right.
          swap_right_to_left_paragraph_indents(paragraphs);
        };
        if (!record.text.has_value()) {
          const auto frame = text_object != nullptr ? *text_object : TextFrameGeometry{};
          const bool native_area = has_text_engine &&
              (frame.kind == TextFrameGeometry::Kind::Area || frame.kind == TextFrameGeometry::Kind::Path ||
               frame.kind == TextFrameGeometry::Kind::Unsupported);
          record.text = extract_engine_data_text(text_payload, native_area, frame.paragraph_composers);
        }
        if (!record.text_size.has_value()) {
          record.text_size = extract_engine_data_font_size(text_payload);
        }
        if (!record.text_color.has_value()) {
          record.text_color = extract_engine_data_fill_color(text_payload, cmyk);
        }
        if (!record.text_anti_alias.has_value()) {
          // The descriptor's method first: Photoshop trusts it over the EngineData number.
          record.text_anti_alias = extract_type_tool_anti_alias(text_payload);
        }
        if (!record.text_anti_alias.has_value()) {
          record.text_anti_alias = extract_engine_data_anti_alias(text_payload);
        }
        if (record.text.has_value() && !record.text_runs.has_value()) {
          if (auto runs = extract_engine_text_runs(
                  text_payload, *record.text, record.text_size.value_or(36),
                  record.text_color.value_or(RgbColor{0, 0, 0}), cmyk,
                  text_object != nullptr ? std::span<const TextParagraphFontSize>(text_object->paragraph_font_sizes)
                                         : std::span<const TextParagraphFontSize>{},
                  text_object != nullptr ? std::span<const TextStyleRunFeatures>(text_object->style_features)
                                         : std::span<const TextStyleRunFeatures>{},
                  text_object != nullptr ? std::span<const TextStyleRunKerning>(text_object->style_kerning)
                                         : std::span<const TextStyleRunKerning>{},
                  text_object != nullptr ? std::span<const TextKernNumber>(text_object->kern_numbers)
                                         : std::span<const TextKernNumber>{},
                  patchy_signed,
                  text_object != nullptr ? std::span<const TextPickedGlyph>(text_object->picked_glyphs)
                                         : std::span<const TextPickedGlyph>{});
              runs.has_value()) {
            if (!runs->empty()) {
              const auto& first_run = runs->front();
              record.text_font = first_run.family;
              record.text_size = std::clamp(static_cast<int>(std::lround(first_run.size)), 1, kMaxTextSizePixels);
              record.text_color = first_run.color;
              record.text_bold = first_run.bold;
              record.text_italic = first_run.italic;
            }
            // /BaselineDirection only means something for vertical type (Photoshop writes 2
            // into horizontal runs too, from its normal sheet); dropping it here keeps
            // horizontal imports on their historical run versions.
            const auto orientation_geometry = extract_type_tool_geometry(text_payload);
            if (!orientation_geometry.has_value() || !orientation_geometry->vertical) {
              for (auto& run : *runs) {
                run.baseline_direction = 0;
              }
            } else {
              *runs = vertical_text_runs_with_panel_scales(
                  std::move(*runs), *record.text, text_payload,
                  text_object != nullptr ? std::span<const TextStyleRunScales>(text_object->style_scales)
                                         : std::span<const TextStyleRunScales>{});
            }
            record.text_runs = serialize_patchy_text_runs(*runs);
            if (auto paragraph_runs = extract_engine_paragraph_runs(text_payload, *record.text);
                paragraph_runs.has_value()) {
              apply_paragraph_composers(*paragraph_runs, *record.text);
              record.text_paragraph_runs = serialize_patchy_paragraph_runs(*paragraph_runs);
              record.text_html = html_from_text_runs(*record.text, *runs, *paragraph_runs);
              imported_paragraphs = std::move(*paragraph_runs);
            } else {
              record.text_html = html_from_text_runs(*record.text, *runs);
            }
            imported_runs = std::move(*runs);
          }
        }
        if (record.text.has_value() && !record.text_paragraph_runs.has_value()) {
          if (auto paragraph_runs = extract_engine_paragraph_runs(text_payload, *record.text);
              paragraph_runs.has_value()) {
            apply_paragraph_composers(*paragraph_runs, *record.text);
            record.text_paragraph_runs = serialize_patchy_paragraph_runs(*paragraph_runs);
          }
        }
        if (!record.text_box.has_value()) {
          record.text_box = extract_type_tool_text_box(text_payload);
        }
        if (!record.text_geometry.has_value()) {
          record.text_geometry = extract_type_tool_geometry(text_payload);
          if (record.text_geometry.has_value() && record.text_patchy_generated_type_block &&
              record.text_box.has_value()) {
            // Patchy moved the transform origin below its frame by the baseline inset and left
            // the frame's top at -inset in 'bounds' (text_geometry_for_layer); put the origin
            // back on the frame Patchy lays out, keeping every rect where it is on the page.
            auto& geometry = *record.text_geometry;
            if (std::isfinite(geometry.bounds.top) && geometry.bounds.top < -0.0005 &&
                std::abs(geometry.box_bounds.top) < 0.0005) {
              const double inset = -geometry.bounds.top;
              geometry.transform[4] -= geometry.transform[2] * inset;
              geometry.transform[5] -= geometry.transform[3] * inset;
              // 'bounds' and 'boundingBox' were translated with the origin; /BoxBounds was
              // written AT the moved origin (Photoshop's frame) and Patchy's frame is the
              // restored origin, so it stays [0 0 w h].
              for (auto* bounds : {&geometry.bounds, &geometry.bounding_box}) {
                bounds->top += inset;
                bounds->bottom += inset;
              }
              record.text_box_baseline_inset = inset;
            }
          }
        }
        if (text_object != nullptr && text_object->dynamic.has_value()) {
          apply_dynamic_block_layout(record, imported_runs, imported_paragraphs, *text_object->dynamic);
        }
      } else if (key == "tySh") {
        // Photoshop 5.0/5.5 "Type tool info": a fixed-layout record with no descriptor and no
        // EngineData, so none of the TySh extractors above apply (extract_type_tool_geometry
        // would misread its font section as a descriptor). psd_text_legacy.cpp decodes it into
        // the same run model; the geometry keeps only the transform (tx/ty = the first
        // baseline at the alignment point) with degenerate bounds, which the UI's CS-era
        // fallback pins to the imported raster. Vertical PS 5 type stays a pixel layer.
        record.text_source_block = key;
        if (const auto legacy = extract_legacy_type_tool(record.additional_blocks.back().payload, cmyk);
            legacy.has_value() && !legacy->unsupported_orientation && !legacy->runs.empty()) {
          record.text = legacy->text;
          const auto& first_run = legacy->runs.front();
          record.text_font = first_run.family;
          record.text_size = std::clamp(static_cast<int>(std::lround(first_run.size)), 1, kMaxTextSizePixels);
          record.text_color = legacy->color;
          record.text_bold = first_run.bold;
          record.text_italic = first_run.italic;
          record.text_anti_alias = legacy_type_tool_anti_alias(legacy->anti_alias_raw);
          record.text_runs = serialize_patchy_text_runs(legacy->runs);
          record.text_paragraph_runs = serialize_patchy_paragraph_runs(legacy->paragraph_runs);
          record.text_html = html_from_text_runs(*record.text, legacy->runs, legacy->paragraph_runs);
          PsdTextGeometry geometry;
          geometry.transform = legacy->transform;
          geometry.box_bounds = PsdTextBoundsD{0.0, 0.0, 1.0, 1.0};  // what a degenerate TySh 'bounds' yields
          record.text_geometry = geometry;
        }
      }
      if (key == "lmfx") {
        // Photoshop's multi-instance effects block (PS 2015.5+, written when a
        // layer stacks several instances of one effect): the payload shape is
        // identical to lfx2 (the parser reads the single keys and the *Multi
        // lists), and it is authoritative over the single-instance
        // compatibility lfx2 Photoshop writes beside it, in either block order.
        record.layer_style = parse_lfx2_layer_style(record.additional_blocks.back().payload, cmyk);
        record.layer_style_from_lmfx = true;
      } else if (key == "lfx2" || key == "lfxs") {
        // 'lfxs' is the layer-SET effects block Photoshop 2026 writes for
        // GROUP styles (discovered 2026-07-28 via the photoshop-group-fx-*
        // COM fixtures: groups carry lfxs + an lrFX legacy mirror and no
        // lfx2). The payload shape is identical to lfx2.
        saw_lfx2_block = true;
        if (!record.layer_style_from_lmfx) {
          merge_missing_layer_style_effects(record.layer_style,
                                            parse_lfx2_layer_style(record.additional_blocks.back().payload, cmyk));
        }
      } else if (key == "lrFX") {
        // Defer: lrFX is Photoshop's PS 5.x compatibility mirror and is IGNORED
        // by Photoshop whenever lfx2/lmfx exists — merging it would resurrect
        // effects the descriptor block deliberately disables (an lfx2 drop
        // shadow with enab=false parses to nothing, which looks "missing").
        lrfx_block_index = record.additional_blocks.size() - 1U;
      } else if (key == "plFX") {
        if (auto patchy_style = parse_patchy_layer_style(record.additional_blocks.back().payload);
            patchy_style.has_value()) {
          record.layer_style = std::move(*patchy_style);
        }
      }
      if (key == "lspf" && record.additional_blocks.back().payload.size() >= 4U) {
        BigEndianReader protection_reader(record.additional_blocks.back().payload);
        record.protection_flags = protection_reader.read_u32();
      }
      if (key == "lclr" && record.additional_blocks.back().payload.size() >= 2U) {
        BigEndianReader color_reader(record.additional_blocks.back().payload);
        record.color_label = color_reader.read_u16();
      }
      if (key == "lmgm" && !record.additional_blocks.back().payload.empty()) {
        // "Layer Mask Hides Effects" blending option (first byte is the bool).
        record.layer_mask_hides_effects = record.additional_blocks.back().payload[0] != 0;
      }
      if (key == "vmgm" && !record.additional_blocks.back().payload.empty()) {
        // "Vector Mask Hides Effects" blending option (first byte is the bool;
        // Photoshop 2026 writes the block only when the option is on).
        record.vector_mask_hides_effects = record.additional_blocks.back().payload[0] != 0;
      }
      if (key == "infx" && !record.additional_blocks.back().payload.empty()) {
        // "Blend Interior Effects as Group" blending option (first byte is the bool).
        record.blend_interior_elements = record.additional_blocks.back().payload[0] != 0;
      }
      if (key == "clbl" && !record.additional_blocks.back().payload.empty()) {
        // "Blend Clipped Layers as Group" blending option (first byte is the bool;
        // Photoshop's default is on and absence means on).
        record.blend_clipped_elements = record.additional_blocks.back().payload[0] != 0;
      }
      if (key == "brst") {
        // Advanced Blending "Channels": a bare list of big-endian u32 channel
        // indices EXCLUDED from compositing, no count prefix (length/4 =
        // count; empty = nothing restricted). Photoshop 2026 writes ascending
        // indices, e.g. the all-unchecked payload 00000000 00000001 00000002.
        const auto& restriction_payload = record.additional_blocks.back().payload;
        if (restriction_payload.size() % 4U == 0U) {
          BigEndianReader restriction_reader(restriction_payload);
          std::vector<std::uint32_t> indices;
          indices.reserve(restriction_payload.size() / 4U);
          while (restriction_reader.remaining() >= 4U) {
            indices.push_back(restriction_reader.read_u32());
          }
          record.channel_restrictions = std::move(indices);
        } else {
          record.channel_restrictions_malformed = true;
        }
      }
      if (key == "lsct" || key == "lsdk") {
        const auto& section_payload = record.additional_blocks.back().payload;
        if (section_payload.size() >= 4U) {
          BigEndianReader section_reader(section_payload);
          record.section_divider_type = section_reader.read_u32();
          if (section_reader.remaining() >= 8U) {
            const auto section_signature = read_signature(section_reader);
            if (section_signature == std::array<char, 4>{'8', 'B', 'I', 'M'} ||
                section_signature == std::array<char, 4>{'8', 'B', '6', '4'}) {
              record.blend_mode = blend_mode_from_key(read_signature(section_reader));
            }
          }
        }
      }
      if (key == "SoLd" || key == "SoLE") {
        if (auto info = parse_placed_layer_block(key, record.additional_blocks.back().payload); info.has_value()) {
          record.placed = std::move(*info);
          record.placed_source_block = key;
          record.placed_from_sold = true;
        } else if (!record.placed_from_sold) {
          // An unreadable SoLd wins over any PlLd fallback: the layer imports as a
          // plain preview with its blobs preserved verbatim.
          record.placed.reset();
          record.placed_parse_failed = true;
        }
      }
      if ((key == "PlLd" || key == "plLd") && !record.placed_from_sold && !record.placed_parse_failed) {
        if (auto info = parse_placed_layer_block(key, record.additional_blocks.back().payload); info.has_value()) {
          record.placed = std::move(*info);
          record.placed_source_block = key;
        }
      }
    }
  }
  if (extra_reader.position() < extra_end) {
    extra_reader.skip(extra_end - extra_reader.position());
  }
  // The legacy lrFX block only speaks for layers that carry no descriptor
  // effects block at all (true PS 5.x-era files).
  if (lrfx_block_index.has_value() && !saw_lfx2_block && !record.layer_style_from_lmfx) {
    merge_missing_layer_style_effects(
        record.layer_style, parse_lrfx_layer_style(record.additional_blocks[*lrfx_block_index].payload, cmyk));
  }
  return record;
}

void write_layer_record(BigEndianWriter& writer, const EncodedLayer& encoded, bool strip_smart_object_blocks,
                        bool large_document, std::uint32_t synthesized_photoshop_layer_id,
                        Rect canvas, GlobalLight light) {
  writer.write_u32(static_cast<std::uint32_t>(encoded.bounds.y));
  writer.write_u32(static_cast<std::uint32_t>(encoded.bounds.x));
  writer.write_u32(static_cast<std::uint32_t>(encoded.bounds.y + encoded.bounds.height));
  writer.write_u32(static_cast<std::uint32_t>(encoded.bounds.x + encoded.bounds.width));
  writer.write_u16(static_cast<std::uint16_t>(encoded.channels.size()));

  for (const auto& channel : encoded.channels) {
    writer.write_u16(channel.id);
    if (large_document) {
      writer.write_u64(channel.data.size() + 2);
    } else {
      writer.write_u32(checked_u32(channel.data.size() + 2, "layer channel data length"));
    }
  }

  write_signature(writer, {'8', 'B', 'I', 'M'});
  write_signature(writer, blend_mode_key(writable_layer_blend_mode(encoded_layer_blend_mode(encoded))));
  writer.write_u8(
      static_cast<std::uint8_t>(std::clamp(std::lround(encoded_layer_opacity(encoded) * 255.0F), 0L, 255L)));
  writer.write_u8(encoded_layer_clipping(encoded));
  // Bit 3 marks the record as Photoshop 5.0+. Without it Photoshop falls back to legacy
  // layer semantics — most visibly, an unlinked layer mask's rectangle gets treated as
  // relative to the layer, scrambling masked layers that carry effects.
  std::uint8_t record_flags = 0x08U;
  if (!encoded_layer_visible(encoded)) {
    record_flags |= 0x02U;
  }
  // Bit 4: "pixel data irrelevant to document appearance" — Photoshop sets it
  // on shape/fill layers, adjustment layers and both records of a folder (whose channels are empty).
  if (encoded_layer_has_no_pixels(encoded) ||
      (encoded.layer != nullptr && layer_is_vector_shape(*encoded.layer))) {
    record_flags |= 0x10U;
  }
  const auto protection_flags = encoded.layer != nullptr ? psd_protection_for_layer(*encoded.layer) : 0U;
  // Bit 0: transparency protected. Photoshop sets it beside an lspf that locks transparency,
  // pixels or everything, never for a position lock alone.
  if (encoded_layer_has_no_pixels(encoded) &&
      (protection_flags & (kPsdProtectTransparency | kPsdProtectComposite | kPsdProtectAll)) != 0U) {
    record_flags |= 0x01U;
  }
  // Bit 5: the Layers panel shows the rows under the layer (effects and Smart Filters, one
  // bit for both; issue 361). Photoshop sets it on new effects and keeps it through a resave.
  // Without a recorded state, Smart Filters default to open (the panel's default).
  if (encoded.layer != nullptr && encoded.kind != EncodedLayerKind::GroupBoundary) {
    const auto expanded = layer_fx_expanded(*encoded.layer);
    if (expanded.value_or(encoded.layer->smart_filter_stack() != nullptr)) {
      record_flags |= 0x20U;
    }
  }
  writer.write_u8(record_flags);
  writer.write_u8(0);

  BigEndianWriter extra;
  if (encoded.layer != nullptr &&
      encoded.kind != EncodedLayerKind::GroupBoundary && encoded.layer->mask().has_value()) {
    const auto& mask = *encoded.layer->mask();
    BigEndianWriter mask_data;
    mask_data.write_u32(static_cast<std::uint32_t>(mask.bounds.y));
    mask_data.write_u32(static_cast<std::uint32_t>(mask.bounds.x));
    mask_data.write_u32(static_cast<std::uint32_t>(mask.bounds.y + mask.bounds.height));
    mask_data.write_u32(static_cast<std::uint32_t>(mask.bounds.x + mask.bounds.width));
    mask_data.write_u8(mask.default_color);
    // Bit 0 set = mask unlinked from the layer (Photoshop's chain toggle), bit 1 = mask disabled.
    std::uint8_t mask_flags = 0;
    if (!layer_mask_linked(*encoded.layer)) {
      mask_flags |= 0x01U;
    }
    if (mask.disabled) {
      mask_flags |= 0x02U;
    }
    const auto vector_mask = parameterized_vector_mask(*encoded.layer);
    // Parameter flags, values in bit order: bit 0 user density (u8), bit 1
    // user feather (f64), bits 2/3 the vector pair. Photoshop sets every
    // bit one by one (PS 27.9 captures photoshop-user-mask-params.psd and
    // photoshop-shape-feather.psd).
    std::uint8_t parameter_flags = vector_mask.has_value() ? vector_parameter_flags(*vector_mask) : 0U;
    if (mask.density != 255) { parameter_flags |= 0x01U; }
    if (mask.feather > 0.0) { parameter_flags |= 0x02U; }
    if (parameter_flags != 0) { mask_flags |= 0x10U; }
    mask_data.write_u8(mask_flags);
    if (parameter_flags != 0) {
      mask_data.write_u8(parameter_flags);
      if ((parameter_flags & 0x01U) != 0) { mask_data.write_u8(mask.density); }
      if ((parameter_flags & 0x02U) != 0) { write_f64(mask_data, mask.feather); }
      if ((parameter_flags & 0x04U) != 0) { mask_data.write_u8(vector_mask->density); }
      if ((parameter_flags & 0x08U) != 0) { write_f64(mask_data, vector_mask->feather); }
      // Photoshop pads the section to a multiple of 4 (27 -> 28 for feather
      // alone); the 20- and 28-byte forms need none.
      while (mask_data.bytes().size() % 4U != 0) { mask_data.write_u8(0); }
    } else { mask_data.write_u16(0); }
    write_length_prefixed_block(extra, mask_data.bytes());
  } else if (const auto vector_mask = encoded.layer != nullptr
                                          ? parameterized_vector_mask(*encoded.layer)
                                          : std::optional<LayerVectorMask>{};
             vector_mask.has_value() && encoded.kind != EncodedLayerKind::GroupBoundary) {
    // Non-default vector-mask parameters (vector mask or the shape's own
    // path): the mask-parameters form with the derived-plane rect, section
    // flags bit 3 (rendered from other data) + bit 4 (parameters present),
    // then the SET parameters only, vector density (u8 raw) before vector
    // feather (f64), padded to a multiple of 4 - the PS 27.8/27.9 layouts
    // (both set = 28 bytes, feather alone 27 -> 28, density alone 20).
    const auto plane = vector_mask_derived_plane(*vector_mask);
    BigEndianWriter mask_data;
    mask_data.write_u32(static_cast<std::uint32_t>(plane.bounds.y));
    mask_data.write_u32(static_cast<std::uint32_t>(plane.bounds.x));
    mask_data.write_u32(static_cast<std::uint32_t>(plane.bounds.y + plane.bounds.height));
    mask_data.write_u32(static_cast<std::uint32_t>(plane.bounds.x + plane.bounds.width));
    mask_data.write_u8(0);     // default color
    mask_data.write_u8(0x18);  // bit 3 derived + bit 4 parameters
    const auto parameter_flags = vector_parameter_flags(*vector_mask);
    mask_data.write_u8(parameter_flags);
    if ((parameter_flags & 0x04U) != 0) { mask_data.write_u8(vector_mask->density); }
    if ((parameter_flags & 0x08U) != 0) { write_f64(mask_data, vector_mask->feather); }
    while (mask_data.bytes().size() % 4U != 0) { mask_data.write_u8(0); }
    write_length_prefixed_block(extra, mask_data.bytes());
  } else if (encoded.rendered_mask_bounds.has_value()) {
    const auto& bounds = *encoded.rendered_mask_bounds;
    BigEndianWriter mask_data;
    mask_data.write_u32(static_cast<std::uint32_t>(bounds.y));
    mask_data.write_u32(static_cast<std::uint32_t>(bounds.x));
    mask_data.write_u32(static_cast<std::uint32_t>(bounds.y + bounds.height));
    mask_data.write_u32(static_cast<std::uint32_t>(bounds.x + bounds.width));
    mask_data.write_u8(bounds.empty() ? 255U : 0U);  // default color
    mask_data.write_u8(0x08);                        // bit 3: rendered from other data
    mask_data.write_u16(0);
    write_length_prefixed_block(extra, mask_data.bytes());
  } else {
    extra.write_u32(0);  // layer mask data
  }
  if (encoded.blending_ranges != nullptr) {
    write_length_prefixed_block(extra, *encoded.blending_ranges);
  } else {
    extra.write_u32(0);  // layer blending ranges
  }
  const auto name = encoded_layer_name(encoded);
  write_pascal_string(extra, name, 4);
  auto unicode_name = unicode_string_payload(name);
  write_additional_layer_block(extra, {'l', 'u', 'n', 'i'}, unicode_name, large_document);

  // Photoshop's Smart Filter open path keys placed layers by their 'lyid' layer
  // id: with an FEid cache present, a smart-object layer without one makes
  // Photoshop reject the whole document ("Could not open ... because of a
  // program error"; pinned by byte-level bisection against Photoshop 2026,
  // July 2026). Imported layers re-emit their preserved block below; the caller
  // passes a fresh unique id (nonzero) only for id-less smart-object layers.
  if (synthesized_photoshop_layer_id != 0U) {
    BigEndianWriter layer_id;
    layer_id.write_u32(synthesized_photoshop_layer_id);
    write_additional_layer_block(extra, {'l', 'y', 'i', 'd'}, layer_id.bytes(), large_document);
  }

  if (encoded.kind == EncodedLayerKind::GroupBoundary) {
    const auto payload = section_divider_payload(3U, BlendMode::Normal, false);
    write_additional_layer_block(extra, {'l', 's', 'c', 't'}, payload, large_document);
    // The closing record is never locked, even when its folder is.
    const std::array<std::uint8_t, 4> unlocked{};
    write_additional_layer_block(extra, {'l', 's', 'p', 'f'}, unlocked, large_document);
  } else if (encoded.kind == EncodedLayerKind::Group) {
    const auto payload =
        section_divider_payload(group_section_divider_type(*encoded.layer), encoded.layer->blend_mode(), true);
    write_additional_layer_block(extra, {'l', 's', 'c', 't'}, payload, large_document);
  }

  // An artboard's 'artb' record (docs/artboards.md): the preserved block when it still says
  // what the layer is, else a regenerated one; a layer that stopped being an artboard
  // drops it (the preserved-block loop below skips every artboard key then).
  bool keep_preserved_artboard_block = false;
  if (encoded.kind == EncodedLayerKind::Group && encoded.layer != nullptr) {
    if (const auto& artboard = encoded.layer->artboard(); artboard.has_value()) {
      for (const auto& block : encoded.layer->unknown_psd_blocks()) {
        if (is_artboard_block_key(block.key)) {
          keep_preserved_artboard_block = parse_artboard_block(block.payload) == artboard;
          break;
        }
      }
      if (!keep_preserved_artboard_block) {
        write_additional_layer_block(extra, {'a', 'r', 't', 'b'}, artboard_block_payload(*artboard), large_document);
      }
    }
  }

  bool generated_style_payload = false;
  // LayerStyle::empty() is a rendering predicate, so a style containing only a
  // disabled Satin is "empty" visually but still has a native record to save.
  if (encoded.layer != nullptr &&
      encoded.layer->layer_style().effect_count() != 0 &&
      !layer_preserves_photoshop_layer_style(*encoded.layer)) {
    auto style = encoded.layer->layer_style();
    style.apply_global_light(light);
    const auto payload = photoshop_lfx2_layer_style_payload(style);
    write_additional_layer_block(extra, {'l', 'f', 'x', '2'}, payload, large_document);
    generated_style_payload = true;
  }

  if (!encoded.preserve_native_color_blocks && encoded.layer != nullptr && encoded.kind == EncodedLayerKind::Adjustment) {
    const auto settings = adjustment_settings_from_layer(*encoded.layer);
    if (settings.has_value() && settings->kind == AdjustmentKind::Levels) {
      write_additional_layer_block(extra, kPhotoshopLevelsAdjustmentBlockKey,
                                   photoshop_levels_payload(settings->levels), large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::Curves) {
      write_additional_layer_block(
          extra, kPhotoshopCurvesAdjustmentBlockKey,
          photoshop_curves_payload(settings->curves, find_layer_block(*encoded.layer, "curv")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::HueSaturation) {
      write_additional_layer_block(
          extra, kPhotoshopHueSaturationBlockKey,
          photoshop_hue2_payload(settings->hue_saturation, find_layer_block(*encoded.layer, "hue2")),
          large_document);
    }
    // Invert, Posterize, Threshold, Vibrance, Grain, Clarity and Gradient Map: a 32-bit file
    // carries them in image resource 4216 instead.
    if (const auto block = adjustment_block_refused_at_32_bits(*encoded.layer);
        block.has_value() && !encoded.omit_blocks_refused_at_32_bits) {
      write_additional_layer_block(extra, *block_key_from_string(block->key), block->payload, large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::Exposure) {
      write_additional_layer_block(
          extra, kPhotoshopExposureBlockKey,
          photoshop_exposure_payload(settings->exposure, find_layer_block(*encoded.layer, "expA")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::BrightnessContrast) {
      write_additional_layer_block(
          extra, kPhotoshopBrightnessContrastBlockKey,
          photoshop_brightness_contrast_payload(settings->brightness_contrast, *encoded.layer),
          large_document);
      if (auto descriptor =
              photoshop_brightness_contrast_descriptor_payload(settings->brightness_contrast, *encoded.layer);
          descriptor.has_value()) {
        write_additional_layer_block(extra, kPhotoshopBrightnessContrastDescriptorBlockKey,
                                     std::move(*descriptor), large_document);
      }
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::ColorBalance) {
      write_additional_layer_block(
          extra, kPhotoshopColorBalanceBlockKey,
          photoshop_color_balance_payload(settings->color_balance, find_layer_block(*encoded.layer, "blnc")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::ChannelMixer) {
      write_additional_layer_block(
          extra, kPhotoshopChannelMixerBlockKey,
          photoshop_channel_mixer_payload(settings->channel_mixer, find_layer_block(*encoded.layer, "mixr")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::PhotoFilter) {
      write_additional_layer_block(
          extra, kPhotoshopPhotoFilterBlockKey,
          photoshop_photo_filter_payload(settings->photo_filter, find_layer_block(*encoded.layer, "phfl")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::SelectiveColor) {
      write_additional_layer_block(
          extra, kPhotoshopSelectiveColorBlockKey,
          photoshop_selective_color_payload(settings->selective_color, find_layer_block(*encoded.layer, "selc")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::ColorLookup) {
      write_additional_layer_block(
          extra, kPhotoshopColorLookupBlockKey,
          photoshop_color_lookup_payload(settings->color_lookup, find_layer_block(*encoded.layer, "clrL")),
          large_document);
    }
    if (settings.has_value() && settings->kind == AdjustmentKind::BlackWhite) {
      write_additional_layer_block(
          extra, kPhotoshopBlackWhiteBlockKey,
          photoshop_black_white_payload(settings->black_white, find_layer_block(*encoded.layer, "blwh")),
          large_document);
    }
    // Every adjustment kind is native-block only (2026-07). The private plAD
    // block is a key Photoshop does not know, so it reported "unknown data" on
    // every open, and its odd payload length desynced Photoshop's even-rounded
    // block walk, turning the rest of the layer record into unknown data too.
    // Legacy plAD stays read-only via parse_patchy_adjustment.
  }

  const auto generated_text_payload = should_write_generated_text_block(encoded)
                                          ? photoshop_type_tool_payload_for_layer(*encoded.layer, encoded.bounds,
                                                                                  encoded.text_index_override)
                                          : std::optional<std::vector<std::uint8_t>>{};
  if (generated_text_payload.has_value()) {
    write_additional_layer_block(extra, {'T', 'y', 'S', 'h'}, *generated_text_payload, large_document);
  }

  // Vector shape/mask blocks regenerate when edited (dirty) or authored fresh
  // (no preserved originals); untouched imported layers re-emit their exact
  // original bytes through the preserved loop below instead.
  const bool generated_vector_blocks =
      !encoded.preserve_native_color_blocks && encoded.layer != nullptr && encoded.kind != EncodedLayerKind::GroupBoundary &&
      (encoded.layer->vector_shape() != nullptr || encoded.layer->vector_mask() != nullptr) &&
      vector_lock_reason(*encoded.layer).empty() &&
      (layer_vector_block_dirty(*encoded.layer) ||
       (find_layer_block(*encoded.layer, "vmsk") == nullptr &&
        find_layer_block(*encoded.layer, "vsms") == nullptr));
  if (generated_vector_blocks) {
    if (const auto* content = encoded.layer->vector_shape(); content != nullptr) {
      const auto* fill_key = vector_fill_block_key(content->fill.kind);
      const auto* original_fill = find_layer_block(*encoded.layer, fill_key);
      if (original_fill == nullptr) {
        const auto* legacy = find_layer_block(*encoded.layer, "vscg");
        if (legacy != nullptr && legacy->payload.size() > 8U &&
            std::equal(legacy->payload.begin(), legacy->payload.begin() + 4, fill_key)) {
          original_fill = legacy;
        }
      }
      write_additional_layer_block(
          extra, *block_key_from_string(fill_key),
          vector_fill_block_payload(content->fill, original_fill),
          large_document);
      if (!content->path.empty()) {
        write_additional_layer_block(
            extra, {'v', 'm', 's', 'k'},
            vector_mask_block_payload(content->path, content->path_disabled, content->path_inverted,
                                      false, canvas.width, canvas.height),
            large_document);
      }
      // Photoshop refuses to OPEN a file whose vogk keyDescriptorList covers
      // only some of the vmsk subpath groups (July 2026 bisection: a polygon
      // + live ellipse layer failed with "program error" in every index
      // permutation). A partially-live layer therefore writes NO vogk/vowv —
      // the shapes open as plain paths, PS's own fallback for path-drawn
      // subpaths; only the live parameters are lost on reopen.
      if (!content->origination.empty() &&
          origination_covers_path_groups(content->path, content->origination)) {
        BigEndianWriter vowv;
        vowv.write_u32(2);
        write_additional_layer_block(extra, {'v', 'o', 'w', 'v'}, vowv.bytes(), large_document);
        write_additional_layer_block(
            extra, {'v', 'o', 'g', 'k'},
            vector_origination_block_payload(content->origination,
                                             find_layer_block(*encoded.layer, "vogk")),
            large_document);
      }
      // PSD paint descriptors always carry a concrete color/gradient/pattern.
      // Encode None through the vstk enable flags, including invisible shapes
      // with neither fill nor stroke, so the placeholder color cannot reappear.
      auto stroke = content->stroke;
      stroke.fill_enabled = stroke.fill_enabled && content->fill.kind != VectorFillKind::None;
      stroke.enabled = stroke.enabled && stroke.content.kind != VectorFillKind::None;
      if (stroke.enabled || !stroke.fill_enabled || find_layer_block(*encoded.layer, "vstk") != nullptr) {
        write_additional_layer_block(
            extra, {'v', 's', 't', 'k'},
            vector_stroke_block_payload(stroke, find_layer_block(*encoded.layer, "vstk")),
            large_document);
      }
    } else if (const auto* vector_mask = encoded.layer->vector_mask(); vector_mask != nullptr) {
      write_additional_layer_block(
          extra, {'v', 'm', 's', 'k'},
          vector_mask_block_payload(vector_mask->path, vector_mask->disabled, vector_mask->inverted,
                                    vector_mask->unlinked, canvas.width, canvas.height),
          large_document);
    }
  }

  if (encoded.layer != nullptr) {
    const auto fill_opacity_byte = static_cast<std::uint8_t>(
        std::clamp(std::lround(encoded.layer->fill_opacity() * 255.0F), 0L, 255L));
    bool wrote_fill_opacity = false;
    // Folders and adjustment layers say "nothing locked" outright, as Photoshop's always do
    // (GitHub issue 871).
    if (protection_flags != 0U || encoded_layer_has_no_pixels(encoded)) {
      BigEndianWriter protection;
      protection.write_u32(protection_flags);
      write_additional_layer_block(extra, {'l', 's', 'p', 'f'}, protection.bytes(), large_document);
    }

    // The Layers panel color label (GitHub issue 244), after lspf as Photoshop
    // orders it: a u16 index and six zero bytes. An imported block whose index
    // still matches goes back verbatim; no block means no color.
    const auto color_label = encoded.layer->color_label();
    if (const auto* imported_color = find_layer_block(*encoded.layer, "lclr");
        imported_color != nullptr && imported_color->payload.size() >= 2U &&
        static_cast<LayerColorLabel>((imported_color->payload[0] << 8U) | imported_color->payload[1]) ==
            color_label) {
      write_additional_layer_block(extra, {'l', 'c', 'l', 'r'}, imported_color->payload, large_document);
    } else if (color_label != kLayerColorNone) {
      BigEndianWriter color;
      color.write_u16(color_label);
      color.write_u16(0);
      color.write_u32(0);
      write_additional_layer_block(extra, {'l', 'c', 'l', 'r'}, color.bytes(), large_document);
    }

    if (encoded.layer->layer_style().layer_mask_hides_effects) {
      // "Layer Mask Hides Effects" blending option; absence means off.
      BigEndianWriter mask_hides;
      mask_hides.write_u8(1);
      mask_hides.write_u8(0);
      mask_hides.write_u16(0);
      write_additional_layer_block(extra, {'l', 'm', 'g', 'm'}, mask_hides.bytes(), large_document);
    }

    if (encoded.layer->layer_style().vector_mask_hides_effects) {
      // "Vector Mask Hides Effects" blending option; absence means off.
      BigEndianWriter vector_mask_hides;
      vector_mask_hides.write_u8(1);
      vector_mask_hides.write_u8(0);
      vector_mask_hides.write_u16(0);
      write_additional_layer_block(extra, {'v', 'm', 'g', 'm'}, vector_mask_hides.bytes(), large_document);
    }

    if (encoded.layer->layer_style().blend_interior_elements) {
      // "Blend Interior Effects as Group" blending option; absence means off,
      // which is why an untouched infx=0 import needs no block of its own.
      BigEndianWriter blend_interior;
      blend_interior.write_u8(1);
      blend_interior.write_u8(0);
      blend_interior.write_u16(0);
      write_additional_layer_block(extra, {'i', 'n', 'f', 'x'}, blend_interior.bytes(), large_document);
    }

    if (!encoded.layer->layer_style().blend_clipped_elements) {
      // "Blend Clipped Layers as Group" blending option; Photoshop's default is
      // on and it reads absence as on, so only the off state needs a block.
      BigEndianWriter blend_clipped;
      blend_clipped.write_u8(0);
      blend_clipped.write_u8(0);
      blend_clipped.write_u16(0);
      write_additional_layer_block(extra, {'c', 'l', 'b', 'l'}, blend_clipped.bytes(), large_document);
    }

    if (encoded.layer->channel_restriction_supported() &&
        encoded.layer->restricted_channels() != 0U) {
      // Advanced Blending "Channels": Photoshop writes 'brst' only when at
      // least one channel is unchecked, as ascending big-endian u32 indices of
      // the excluded channels (0=R, 1=G, 2=B).
      BigEndianWriter restrictions;
      for (std::uint32_t index = 0; index < 3U; ++index) {
        if ((encoded.layer->restricted_channels() >> index) & 1U) {
          restrictions.write_u32(index);
        }
      }
      write_additional_layer_block(extra, {'b', 'r', 's', 't'}, restrictions.bytes(), large_document);
    }

    for (const auto& block : encoded.layer->unknown_psd_blocks()) {
      if (should_skip_layer_block(encoded, block, generated_text_payload.has_value(), generated_style_payload,
                                  generated_vector_blocks)) {
        continue;
      }
      if (is_artboard_block_key(block.key) && encoded.kind == EncodedLayerKind::Group &&
          !keep_preserved_artboard_block) {
        continue;
      }
      if (block.key == "iOpa" && block.payload.size() == 4U) {
        if (!wrote_fill_opacity && fill_opacity_byte != 255U) {
          auto payload = block.payload;
          payload[0] = fill_opacity_byte;
          write_additional_layer_block(extra, {'i', 'O', 'p', 'a'}, payload, large_document,
                                       block.long_length);
          wrote_fill_opacity = true;
        }
        continue;
      }
      if (strip_smart_object_blocks && is_smart_object_reference_block(block.key)) {
        continue;
      }
      if (auto key = block_key_from_string(block.key); key.has_value()) {
        if (encoded.preserve_native_color_blocks && encoded.kind == EncodedLayerKind::Adjustment) {
          if (auto edited = edited_lab_adjustment(*encoded.layer, block)) {
            write_additional_layer_block(extra, *key, *edited, large_document, block.long_length);
            continue;
          }
        }
        const auto original_light = encoded.layer->layer_style().source_global_light;
        if (original_light && *original_light != light &&
            (block.key == "lfx2" || block.key == "lmfx" || block.key == "lfxs")) {
          if (auto updated = layer_effects_with_global_light(block.payload, light)) {
            write_additional_layer_block(extra, *key, *updated, large_document, block.long_length);
            continue;
          }
        }
        write_additional_layer_block(extra, *key, block.payload, large_document, block.long_length);
      }
    }
    if (!wrote_fill_opacity && fill_opacity_byte != 255U) {
      const std::array<std::uint8_t, 4> payload{fill_opacity_byte, 0U, 0U, 0U};
      write_additional_layer_block(extra, {'i', 'O', 'p', 'a'}, payload, large_document);
    }

    // A dirty smart-object placement (moved/transformed since import) re-emits its
    // placed-layer blocks with the current quad patched in; unmodeled descriptor
    // fields survive because the regeneration patches the ORIGINAL payload. A failed
    // regeneration falls back to the original bytes (stale quad beats a broken block).
    if (!strip_smart_object_blocks && layer_smart_object_block_dirty(*encoded.layer)) {
      const auto placement = smart_object_placement_from_layer(*encoded.layer);
      const auto warp = smart_object_warp_from_layer(*encoded.layer);
      for (const auto& block : encoded.layer->unknown_psd_blocks()) {
        if (!is_smart_object_reference_block(block.key)) {
          continue;
        }
        const auto key = block_key_from_string(block.key);
        if (!key.has_value()) {
          continue;
        }
        std::optional<std::vector<std::uint8_t>> regenerated;
        if (placement.has_value()) {
          regenerated = regenerate_placed_layer_payload(
              block.key, block.payload, *placement, warp.has_value() ? &*warp : nullptr,
              smart_object_placed_uuid(*encoded.layer),
              [&] {
                const auto* stack = encoded.layer->smart_filter_stack();
                const auto action =
                    stack == nullptr
                        ? SmartFilterDescriptorAction::Remove
                        : stack->support == SmartFilterStackSupport::Supported
                              ? SmartFilterDescriptorAction::Replace
                              : SmartFilterDescriptorAction::Preserve;
                return SmartFilterDescriptorEdit{action, stack};
              }());
        }
        if (regenerated.has_value()) {
          write_additional_layer_block(extra, *key, *regenerated, large_document, block.long_length);
        } else {
          write_additional_layer_block(extra, *key, block.payload, large_document, block.long_length);
        }
      }
    }
  }
  if ((extra.bytes().size() % 2U) != 0) {
    extra.write_u8(0);
  }
  write_length_prefixed_block(writer, extra.bytes());
}

bool adjustment_block_key_refused_at_32_bits(std::string_view key) noexcept {
  // Photoshop 2027 with each of Patchy's kinds alone in a 32-bit file (docs/high-bit-depth-formats.md,
  // "Adjustment layers in 32-bit files"); it opens the other keys.
  static constexpr std::array<std::string_view, 7> kKeys{"nvrt", "post", "thrs", "vibA", "grdm", "grnA", "clrd"};
  return std::find(kKeys.begin(), kKeys.end(), key) != kKeys.end();
}

std::optional<UnknownPsdBlock> adjustment_block_refused_at_32_bits(const Layer& layer) {
  if (layer.kind() == LayerKind::Adjustment) {
    const auto settings = adjustment_settings_from_layer(layer);
    if (!settings.has_value()) {
      return std::nullopt;
    }
    const auto block = [&layer](const char* key, auto&& payload) {
      return UnknownPsdBlock{key, payload(find_layer_block(layer, key))};
    };
    switch (settings->kind) {
      case AdjustmentKind::Invert:
        return UnknownPsdBlock{"nvrt", {}};
      case AdjustmentKind::Posterize:
        return block("post", [&](const auto* original) { return photoshop_posterize_payload(settings->posterize, original); });
      case AdjustmentKind::Threshold:
        return block("thrs", [&](const auto* original) { return photoshop_threshold_payload(settings->threshold, original); });
      case AdjustmentKind::Vibrance:
        return block("vibA", [&](const auto* original) { return photoshop_vibrance_payload(settings->vibrance, original); });
      case AdjustmentKind::Grain:
        return block("grnA", [&](const auto* original) { return photoshop_grain_payload(settings->grain, original); });
      case AdjustmentKind::Clarity:
        return block("clrd", [&](const auto* original) { return photoshop_clarity_payload(settings->clarity, original); });
      case AdjustmentKind::GradientMap:
        return block("grdm", [&](const auto* original) {
          return photoshop_gradient_map_payload(settings->gradient_map, original, layer.psd_native_colors() != nullptr);
        });
      default:
        return std::nullopt;
    }
  }
  // A placeholder keeps its block as it came.
  const auto& blocks = layer.unknown_psd_blocks();
  const auto found = std::find_if(blocks.begin(), blocks.end(), [](const UnknownPsdBlock& block) {
    return adjustment_block_key_refused_at_32_bits(block.key);
  });
  return found != blocks.end() ? std::optional<UnknownPsdBlock>(*found) : std::nullopt;
}

void append_encoded_layers(const Layer& layer, std::vector<EncodedLayer>& encoded_layers, bool large_document,
                           Rect canvas, BitDepth depth) {
  if (layer.kind() == LayerKind::Adjustment || layer_is_empty_adjustment_placeholder(layer)) {
    encoded_layers.push_back(encode_adjustment_layer(layer, large_document, depth));
    return;
  }

  if (layer.kind() == LayerKind::Pixel) {
    encoded_layers.push_back(encode_layer(layer, large_document, encoded_layers.empty(), canvas, depth));
    return;
  }

  if (layer.kind() == LayerKind::Group) {
    encoded_layers.push_back(encode_group_boundary(layer));
    for (const auto& child : layer.children()) {
      append_encoded_layers(child, encoded_layers, large_document, canvas, depth);
    }
    encoded_layers.push_back(encode_group(layer, large_document, depth));
    return;
  }

  throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Layered PSD export currently supports pixel, adjustment, and group layers only"));
}

void add_empty_record_channels(std::vector<EncodedLayer>& encoded_layers, std::uint16_t color_channels) {
  for (auto& encoded : encoded_layers) {
    if (!encoded_layer_has_no_pixels(encoded)) {
      continue;
    }
    std::vector<EncodedChannel> channels;
    channels.reserve(encoded.channels.size() + color_channels + 1U);
    channels.push_back(EncodedChannel{kChannelTransparency, 0, 0, kCompressionRaw, {}});
    for (std::uint16_t channel = 0; channel < color_channels; ++channel) {
      channels.push_back(EncodedChannel{channel, 0, 0, kCompressionRaw, {}});
    }
    // What the encoder put there: the layer's mask, which Photoshop writes last.
    std::move(encoded.channels.begin(), encoded.channels.end(), std::back_inserter(channels));
    encoded.channels = std::move(channels);
  }
}

}  // namespace patchy::psd
