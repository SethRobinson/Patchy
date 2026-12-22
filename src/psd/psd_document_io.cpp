#include "core/vector_compound.hpp"
#include "core/vector_live_shapes.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"

#include "color/color_management.hpp"
#include "core/adjustment_layer.hpp"
#include "core/document_depth.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "core/psd_source_colors.hpp"
#include "core/pattern_resource.hpp"
#include "core/smart_object.hpp"
#include "core/style_contour.hpp"
#include "core/text_warp.hpp"
#include "core/text_area.hpp"
#include "core/text_path.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/layered_blend_support.hpp"
#include "filters/smart_filter_renderer.hpp"
#include "psd/psd_artboard.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_filter_effects.hpp"
#include "psd/psd_layer_effects.hpp"
#include "psd/psd_patterns.hpp"
#include "psd/psd_smart_objects.hpp"
#include "render/compositor.hpp"
#include "render/native_duotone.hpp"
#include "render/native_adjustment_stack.hpp"
#include "support/decode_budget.hpp"
#include "support/string_utils.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cctype>
#include <cstring>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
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

namespace {

// Rebuilds the document-level text engine block for this save (docs/txt2.md). Starts from the
// preserved block (or the Photoshop 2026 template when the document has none), strips every
// cached layout tree, authors an object for each regenerated type layer at the index its TySh
// will carry (the layer's imported index when that object exists, else appended), keeps the
// objects of untouched imported layers, and records each new index in the encoded layer so the
// TySh writer stamps it. Returns nullopt when there is nothing to author (no type layers) or the
// preserved block cannot be parsed; the caller then falls back to the old-text indices.
std::optional<std::vector<std::uint8_t>> build_text_engine_block(std::vector<EncodedLayer>& encoded_layers,
                                                                 const std::vector<UnknownPsdBlock>& global_blocks) {
  std::vector<EncodedLayer*> text_layers;
  for (auto& encoded : encoded_layers) {
    if (encoded.layer != nullptr && encoded.kind == EncodedLayerKind::Pixel && layer_is_text(*encoded.layer)) {
      const auto text = encoded.layer->metadata().find(kLayerMetadataText);
      if (text != encoded.layer->metadata().end() && (!text->second.empty() || text_layer_has_contour(*encoded.layer))) {
        text_layers.push_back(&encoded);
      }
    }
  }
  if (text_layers.empty()) {
    return std::nullopt;
  }
  // A Photoshop 5.x 'tySh' record only reads as text through Photoshop's old-text path, and
  // the mere presence of a 'Txt2' block switches the whole document to the new engine: every
  // untouched legacy layer then opens as a plain NORMAL layer (Title02.psd resaved through
  // Patchy, COM readback, September 28, 2026; stripping the block restored all six). A document
  // that keeps a verbatim tySh therefore gets no block unless it already had one; a regenerated
  // TySh beside it is still read from its own bytes (docs/psd-legacy-text.md).
  const bool keeps_legacy_type_record = std::any_of(text_layers.begin(), text_layers.end(), [](const EncodedLayer* encoded) {
    return !should_write_generated_text_block(*encoded) &&
           std::any_of(encoded->layer->unknown_psd_blocks().begin(), encoded->layer->unknown_psd_blocks().end(),
                       [](const UnknownPsdBlock& block) { return block.key == "tySh"; });
  });
  const bool has_preserved_block = std::any_of(global_blocks.begin(), global_blocks.end(),
                                               [](const UnknownPsdBlock& block) { return block.key == "Txt2"; });
  const bool has_area_text = std::any_of(text_layers.begin(), text_layers.end(), [](const auto* encoded) {
    return text_area_for_layer(*encoded->layer).has_value();
  });
  // Path text lives only in the block too (docs/path-text.md).
  const bool has_path_text = std::any_of(text_layers.begin(), text_layers.end(), [](const auto* encoded) {
    return text_path_for_layer(*encoded->layer).has_value();
  });
  if (keeps_legacy_type_record && !has_preserved_block) {
    if (has_area_text) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This document's preserved text engine cannot store new area text."));
    }
    if (has_path_text) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This document's preserved text engine cannot store new text on a path."));
    }
    return std::nullopt;
  }
  // A preserved block Patchy cannot author into (the named-key engine Photoshop CS-era files
  // carry) is kept verbatim only while some layer still writes the type record it was read with:
  // such a record addresses an object of that block. When every type record of the document is
  // regenerated (Type > Update All Text Layers), nothing refers to the old objects any more and
  // the block is replaced by an authored one, so the regenerated layers are current text instead
  // of falling back to indices no object has, which Photoshop reads as old text and lays out
  // with its legacy engine (wider, lighter glyphs on the psd-tools pen-text layer).
  const bool every_type_record_is_regenerated =
      std::all_of(encoded_layers.begin(), encoded_layers.end(), [](const EncodedLayer& encoded) {
        if (encoded.layer == nullptr) {
          return true;
        }
        const auto& blocks = encoded.layer->unknown_psd_blocks();
        const bool has_type_record = std::any_of(blocks.begin(), blocks.end(), [](const UnknownPsdBlock& block) {
          return block.key == "TySh" || block.key == "tySh";
        });
        return !has_type_record ||
               (should_write_generated_text_block(encoded) && !text_layer_keeps_photoshop_type_block(*encoded.layer));
      });
  std::optional<TextEngineBlock> block;
  for (const auto& global : global_blocks) {
    if (global.key == "Txt2") {
      block = TextEngineBlock::parse(global.payload);
      if (!block.has_value() && !every_type_record_is_regenerated) {
        if (has_area_text) {
          throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This document's preserved text engine cannot store new area text."));
        }
        if (has_path_text) {
          throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This document's preserved text engine cannot store new text on a path."));
        }
        return std::nullopt;
      }
      break;
    }
  }
  // A block authored from the template starts empty (the document had none, or had one Patchy
  // could not parse): the indices the layers were read with addressed other objects, or none,
  // and mean nothing in it. Honoring them let a later layer's index land on an object an
  // earlier layer had just been given, so two layers shared one object.
  const bool keeps_preserved_objects = block.has_value();
  if (!block.has_value()) {
    block = TextEngineBlock::from_template();
  }
  block->strip_layout_caches();
  for (auto* encoded : text_layers) {
    const auto& layer = *encoded->layer;
    std::optional<std::size_t> stored_index;
    if (const auto stored = layer.metadata().find(kLayerMetadataPsdTextIndex);
        stored != layer.metadata().end() && keeps_preserved_objects) {
      char* end = nullptr;
      const auto value = std::strtol(stored->second.c_str(), &end, 10);
      if (end != stored->second.c_str() && *end == '\0' && value >= 0 &&
          static_cast<std::size_t>(value) < block->object_count()) {
        stored_index = static_cast<std::size_t>(value);
      }
    }
    const bool generated = should_write_generated_text_block(*encoded);
    const bool regenerated = generated && !text_layer_keeps_photoshop_type_block(layer);
    if (!regenerated) {
      if (stored_index.has_value() || !generated) {
        // The imported object stays, or (a verbatim TySh with no object) nothing can be indexed.
        continue;
      }
    }
    const auto inputs = text_engine_inputs_for_layer(layer, encoded->bounds);
    if (!inputs.has_value()) {
      continue;
    }
    const auto index = stored_index.has_value() ? block->set_object(*stored_index, *inputs) : block->append_object(*inputs);
    encoded->text_index_override = static_cast<std::int32_t>(index);
  }
  return block->serialize();
}

void append_document_channels_for_write(
    const Document& document, std::vector<std::span<const std::uint8_t>>& planes,
    std::vector<CompositeChannelInfo>& channel_info) {
  planes.reserve(planes.size() + document.channels().size());
  channel_info.reserve(channel_info.size() + document.channels().size());
  for (const auto& channel : document.channels()) {
    const auto& pixels = channel.pixels();
    if (pixels.format() != with_bit_depth(PixelFormat::gray8(), pixels.format().bit_depth) ||
        pixels.width() != document.width() || pixels.height() != document.height()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD saved channels must be full-canvas 8-bit grayscale images"));
    }
    planes.emplace_back(pixels.data());
    channel_info.push_back(CompositeChannelInfo{channel.name(), false,
                                                channel.photoshop_identifier(),
                                                channel.display_info(),
                                                channel.raw_photoshop_display_info()});
  }
}

void check_composite_channel_limit(std::size_t extra_channel_count, std::uint16_t color_channels = 3) {
  if (color_channels + extra_channel_count > kMaximumPhotoshopChannelCount) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD files support at most 56 total channels, including merged transparency"));
  }
}

bool is_background_layer_name(const std::string& name) {
  return ascii_lower_copy(name) == "background";
}

bool is_full_canvas_background(const Layer& layer, std::int32_t canvas_width, std::int32_t canvas_height) {
  if (!is_background_layer_name(layer.name())) {
    return false;
  }
  const auto bounds = layer.bounds();
  return bounds.x == 0 && bounds.y == 0 && bounds.width >= canvas_width && bounds.height >= canvas_height;
}

// Photoshop reads a bottom pixel record with no transparency channel as its Background layer
// (GitHub issue 274): opaque over the whole canvas, white outside the record whatever the
// background color is, and locked (Photoshop 2026 over COM, on ag-psd's float-size sample: a
// 300x200 record on a 2000x2000 canvas). Patchy makes it the same Background (core
// background_layer), so it renders like Photoshop and saves back as one. Photoshop also
// renames it "Background"; Patchy keeps the record's name, which is the user's.
void adopt_photoshop_background(Document& document) {
  auto& layers = document.layers();
  if (layers.empty()) {
    return;
  }
  auto& bottom = layers.front();
  const auto& source = std::as_const(bottom);
  const auto format = source.pixels().format();
  if (source.kind() != LayerKind::Pixel || layer_is_text(source) || layer_is_smart_object(source) ||
      layer_is_vector_shape(source) || format.channels != 3U || format.color_mode != ColorMode::RGB) {
    return;
  }
  const Rect canvas{0, 0, document.width(), document.height()};
  if (source.bounds() != canvas) {
    // White fill is all-ones bytes at 8 and 16 bits; other depths and native-color planes
    // sized to the record keep the record as it is.
    if ((format.bit_depth != BitDepth::UInt8 && format.bit_depth != BitDepth::UInt16) ||
        source.psd_native_colors() != nullptr || source.mask().has_value()) {
      return;
    }
    PixelBuffer expanded(canvas.width, canvas.height, format);
    expanded.clear(255);
    const auto record = source.bounds();
    const auto pixel_bytes = bytes_per_pixel(format);
    const auto left = std::max(0, record.x);
    const auto right = std::min(canvas.width, record.x + source.pixels().width());
    for (std::int32_t y = std::max(0, record.y); y < std::min(canvas.height, record.y + source.pixels().height());
         ++y) {
      if (right <= left) {
        break;
      }
      const auto from = source.pixels().row(y - record.y);
      auto to = expanded.row(y);
      std::copy_n(from.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(left - record.x) * pixel_bytes),
                  static_cast<std::size_t>(right - left) * pixel_bytes,
                  to.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(left) * pixel_bytes));
    }
    bottom.set_pixels(std::move(expanded));
  }
  set_layer_lock_flags(bottom, layer_lock_flags(source) | kLayerLockPosition | kLayerLockTransparentPixels);
}

bool records_look_like_legacy_top_to_bottom(const std::vector<Layer>& layers, std::int32_t canvas_width,
                                            std::int32_t canvas_height) {
  return !layers.empty() && is_full_canvas_background(layers.back(), canvas_width, canvas_height);
}

// Replaces the saved channels just added (from `first_index` on) with the file's own
// samples, for documents that keep a 16 or 32-bit file's depth.
void keep_native_saved_channels(Document& document, std::size_t first_index,
                                std::span<const std::vector<std::uint8_t>> native_planes, std::uint16_t depth) {
  const auto bit_depth = depth == 32 ? BitDepth::Float32 : BitDepth::UInt16;
  for (std::size_t i = 0; i < native_planes.size() && first_index + i < document.channels().size(); ++i) {
    PixelBuffer plane(document.width(), document.height(), with_bit_depth(PixelFormat::gray8(), bit_depth));
    store_native_plane(plane, 0, native_planes[i], depth);
    document.channels()[first_index + i].set_pixels(std::move(plane));
  }
}

Document read_flat_composite(BigEndianReader& reader, const Header& header,
                             const CmykColorConverter& source_colors,
                             const ParsedCompositeChannelResources& channel_resources,
                             bool has_merged_transparency, std::size_t* damaged_rows = nullptr,
                             bool keep_depth = false, bool retain_native_colors = false) {
  const auto format = format_from_header(header);
  const auto compression = reader.read_u16();
  // An empty layer section leaves the header as the only size: check it against the data
  // before the canvas buffer below is allocated.
  require_composite_fits_data(header, compression, reader.remaining());
  const auto source_is_cmyk = is_cmyk_color_mode(header.color_mode);
  const auto source_is_gray = is_grayscale_color_mode(header.color_mode);
  // Deep files kept at their depth read the file's samples; the 8-bit planes below are
  // converted copies that keep driving the legacy path. 16-bit color conversions
  // below use the original samples on both sides of the transform.
  const bool native_depth = keep_depth && (header.depth == 16 || header.depth == 32) &&
                            header.color_mode != kColorModeBitmap;
  const auto native_bit_depth = header.depth == 32 ? BitDepth::Float32 : BitDepth::UInt16;

  Document document(static_cast<std::int32_t>(header.width), static_cast<std::int32_t>(header.height), format);
  PixelBuffer pixels(static_cast<std::int32_t>(header.width), static_cast<std::int32_t>(header.height), format);
  // A Bitmap document is one 1-bit plane with rows packed to bytes: nothing else in the
  // file can follow it (no alpha, no saved channels), so it is read on its own.
  std::vector<std::vector<std::uint8_t>> native_planes;
  if (native_depth) {
    native_planes = read_flat_image_channels(reader, header, compression, damaged_rows, true);
  }
  const auto color_plane_count = composite_color_channel_count(header.color_mode);
  std::vector<std::vector<std::uint8_t>> converted_planes;
  if (native_depth) {
    converted_planes.reserve(native_planes.size());
    for (std::size_t plane = 0; plane < native_planes.size(); ++plane) {
      converted_planes.push_back(convert_channel_to_8bit(std::vector<std::uint8_t>(native_planes[plane]),
                                                         header.depth, plane < color_plane_count));
    }
  }
  const auto channel_data =
      native_depth ? std::move(converted_planes)
      : header.color_mode == kColorModeBitmap
          ? std::vector<std::vector<std::uint8_t>>{read_bitmap_composite_plane(reader, header, compression,
                                                                                damaged_rows)}
          : read_flat_image_channels(reader, header, compression, damaged_rows);
  const auto channel_pixels = static_cast<std::size_t>(header.width) * static_cast<std::size_t>(header.height);

  if (source_is_cmyk) {
    convert_cmyk_planes_to_rgb(pixels, channel_data[0].data(), channel_data[1].data(),
                               channel_data[2].data(), channel_data[3].data(), channel_pixels,
                               source_colors.icc);
  } else if (header.color_mode == kColorModeIndexed && source_colors.indexed_palette != nullptr) {
    convert_indexed_plane_to_rgb(pixels, channel_data[0].data(), channel_pixels, source_colors.indexed_palette);
  } else if (source_is_gray) {
    convert_gray_plane_to_rgb(pixels, channel_data[0].data(), channel_pixels, source_colors.gray_icc);
    if (source_colors.duotone_colors) {
      auto data = pixels.data();
      for (std::size_t i = 0; i < channel_pixels; ++i) {
        const auto color = (*source_colors.duotone_colors)[channel_data[0][i]];
        auto* px = data.data() + i * pixels.format().channels;
        px[0] = color.red; px[1] = color.green; px[2] = color.blue;
      }
    }
  } else if (header.color_mode == kColorModeMultichannel) {
    convert_multichannel_planes_to_rgb(pixels, channel_data, channel_pixels);
  } else {
    for (std::uint16_t channel = 0; channel < 3; ++channel) {
      for (std::size_t i = 0; i < channel_pixels; ++i) {
        pixels.data()[i * 3 + channel] = channel_data[channel][i];
      }
    }
    if (is_lab_color_mode(header.color_mode)) {
      convert_lab_pixels_to_rgb(pixels);
    }
  }

  const auto color_channel_count = composite_color_channel_count(header.color_mode);
  const auto first_saved_channel = static_cast<std::uint16_t>(
      color_channel_count + (has_merged_transparency ? 1U : 0U));
  if (first_saved_channel > header.channels) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD merged transparency flag has no matching composite channel"));
  }
  const bool native_color =
      native_depth && (header.depth == 16 || header.color_mode == kColorModeRgb ||
                       (source_is_gray && source_colors.gray_icc == nullptr));
  if (native_color) {
    PixelBuffer deep(document.width(), document.height(), with_bit_depth(format, native_bit_depth));
    if (header.depth == 16) {
      convert_16_bit_color_planes_to_rgb(deep, native_planes, header.color_mode, source_colors);
    } else {
      for (std::size_t c = 0; c < 3U; ++c) {
        store_native_plane(deep, c, native_planes[source_is_gray ? 0U : c], header.depth);
      }
    }
    pixels = std::move(deep);
  }
  Layer& background = document.add_pixel_layer("Background", std::move(pixels));
  // A flat CMYK file keeps its ink planes like a layer record does, so an unchanged
  // document saves CMYK again (GitHub issue 220, docs/psd-native-color.md).
  if (retain_native_colors && source_is_cmyk) {
    auto colors = std::make_shared<PsdNativeLayerColors>();
    colors->width = document.width();
    colors->height = document.height();
    colors->flat_composite = true;
    for (std::size_t c = 0; c < colors->planes.size(); ++c) {
      colors->planes[c] = native_depth ? native_planes[c] : channel_data[c];
    }
    background.set_psd_native_colors(std::move(colors));
  }
  if (has_merged_transparency) {
    const auto& merged_alpha = channel_data[color_channel_count];
    if (merged_alpha.size() != channel_pixels) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD merged transparency dimensions do not match the document"));
    }
    PixelBuffer mask_pixels(document.width(), document.height(), PixelFormat::gray8());
    std::copy(merged_alpha.begin(), merged_alpha.end(), mask_pixels.data().begin());
    if (native_depth) {
      mask_pixels = PixelBuffer(document.width(), document.height(),
                                with_bit_depth(PixelFormat::gray8(), native_bit_depth));
      store_native_plane(mask_pixels, 0, native_planes[color_channel_count], header.depth);
    }
    background.set_mask(LayerMask{Rect::from_size(document.width(), document.height()),
                                  std::move(mask_pixels), 255, false});
    set_layer_mask_is_document_alpha(background, true);
  }
  std::vector<std::vector<std::uint8_t>> saved_channels;
  saved_channels.reserve(static_cast<std::size_t>(header.channels - first_saved_channel));
  for (std::uint16_t channel = first_saved_channel; channel < header.channels; ++channel) {
    saved_channels.push_back(std::move(channel_data[channel]));
  }
  if (!saved_channels.empty()) {
    const auto first_index = document.channels().size();
    add_saved_composite_channels(document, std::move(saved_channels), first_saved_channel, header,
                                 channel_resources);
    if (native_depth) {
      keep_native_saved_channels(document, first_index,
                                 std::span<const std::vector<std::uint8_t>>(native_planes).subspan(first_saved_channel),
                                 header.depth);
    }
  }

  return document;
}

struct SmartObjectImportCounts {
  std::size_t editable{0};
  std::size_t preview_locked{0};
  std::size_t external{0};
  std::size_t dangling{0};
};

void apply_imported_smart_filter_mask(Layer& layer, SmartFilterStack& stack, const SmartFilterEffectsRecord& record) {
  const auto& source = std::as_const(layer);
  if (!stack.enabled || !stack.valid_at_position || !record.mask_decoded || !smart_filter_mask_modulates(stack.mask) ||
      static_cast<std::uint32_t>(source.pixels().format().bit_depth) != record.cache_depth ||
      source.bounds().width != source.pixels().width() ||
      source.bounds().height != source.pixels().height()) return;
  const auto base = decode_rgb_filter_effects_cache(record);
  if (!base) return;
  const FilterRenderResult filtered{source.pixels(), source.bounds()};
  const auto displayed = apply_saved_smart_filter_mask({*base, record.cache_bounds}, filtered, stack.mask,
                                                      kMaximumEditableSmartFilterMaskPixels);
  if (!displayed) return;
  stack.layer_preview = std::make_shared<SmartFilterLayerPreview>(
      SmartFilterLayerPreview{filtered.pixels, filtered.bounds, displayed->pixels, displayed->bounds});
  layer.set_pixels(displayed->pixels);
  layer.set_bounds(displayed->bounds);
}

void finalize_smart_filter_layers(std::vector<Layer>& layers, const SmartFilterEffectsStore& store, bool rgb_integer) {
  for (auto& layer : layers) {
    if (!std::as_const(layer).children().empty()) {
      finalize_smart_filter_layers(layer.children(), store, rgb_integer);
    }
    const auto* imported = std::as_const(layer).smart_filter_stack();
    if (imported == nullptr) {
      continue;
    }

    auto stack = *imported;
    const auto placed_uuid = smart_object_placed_uuid(std::as_const(layer));
    const auto* record = store.find_unique(placed_uuid);
    if (record == nullptr || !record->semantic_supported()) {
      stack.native_shape_supported = false;
      stack.support = SmartFilterStackSupport::Unsupported;
      layer.set_smart_filter_stack(std::move(stack));
      continue;
    }

    if (record->mask_present) {
      if (!record->mask_decoded || !record->mask.has_value() ||
          record->mask->samples == nullptr) {
        stack.native_shape_supported = false;
      } else {
        const auto& native_mask = *record->mask;
        const auto expected = static_cast<std::size_t>(native_mask.bounds.width) *
                              static_cast<std::size_t>(native_mask.bounds.height);
        if (native_mask.bounds.empty() || native_mask.samples->size() != expected) {
          stack.native_shape_supported = false;
        } else if (!native_mask.native_pixels.empty() &&
                   std::as_const(layer).pixels().format().bit_depth == BitDepth::UInt16) {
          stack.mask.bounds = native_mask.bounds;
          stack.mask.pixels = native_mask.native_pixels;
        } else {
          PixelBuffer mask_pixels(native_mask.bounds.width, native_mask.bounds.height,
                                  PixelFormat::gray8());
          std::copy(native_mask.samples->begin(), native_mask.samples->end(),
                    mask_pixels.data().begin());
          stack.mask.bounds = native_mask.bounds;
          stack.mask.pixels = std::move(mask_pixels);
        }
      }
    }
    stack.support = smart_filter_stack_support(stack);
    if (rgb_integer) apply_imported_smart_filter_mask(layer, stack, *record);
    const bool executable =
        stack.support == SmartFilterStackSupport::Supported;
    layer.set_smart_filter_stack(std::move(stack));
    if (executable && smart_object_lock_reason(std::as_const(layer)) == "filters") {
      layer.metadata().erase(kLayerMetadataSmartObjectLock);
    }
  }
}

// Resolves each smart-object layer's uuid against the parsed source store: layers with
// missing sources drop their metadata (the preserved blobs stay; the writer's existing
// dangling-reference strip keeps the file Photoshop-safe), and layers whose source is
// not embedded become preview-locked with reason "external".
void finalize_smart_object_layers(std::vector<Layer>& layers, const SmartObjectStore& store,
                                  SmartObjectImportCounts& counts) {
  for (auto& layer : layers) {
    if (!layer.children().empty()) {
      finalize_smart_object_layers(layer.children(), store, counts);
    }
    if (!layer_is_smart_object(std::as_const(layer))) {
      continue;
    }
    const auto uuid = smart_object_source_uuid(std::as_const(layer));
    if (uuid.empty() && smart_object_lock_reason(std::as_const(layer)) == "unparsed") {
      // Unreadable SoLd: the uuid is unknown BY DESIGN (empty), so the dangling
      // cleanup below must not strip the badge/protection metadata.
      ++counts.preview_locked;
      continue;
    }
    const auto* source = store.find(uuid);
    if (source == nullptr) {
      clear_layer_smart_object_metadata(layer);
      ++counts.dangling;
      continue;
    }
    auto lock = smart_object_lock_reason(std::as_const(layer));
    if (source->kind != SmartObjectSourceKind::Embedded && lock.empty()) {
      layer.metadata()[kLayerMetadataSmartObjectLock] = "external";
      lock = "external";
    }
    if (lock.empty()) {
      ++counts.editable;
    } else if (lock == "external") {
      ++counts.external;
    } else {
      ++counts.preview_locked;
    }
  }
}

void append_smart_object_notices(const SmartObjectImportCounts& counts, std::vector<std::string>* notices) {
  if (notices == nullptr) {
    return;
  }
  const auto plural = [](std::size_t count) { return count == 1 ? "" : "s"; };
  // Editable smart objects get no note: it would ask nothing of the user (GitHub issue 669).
  if (counts.preview_locked > 0) {
    notices->push_back(std::to_string(counts.preview_locked) + " smart object layer" +
                       plural(counts.preview_locked) +
                       " use warp, perspective, smart filters, or unsupported data; Photoshop's preview is "
                       "shown (rasterize the layer to edit it in Patchy).");
  }
  if (counts.external > 0) {
    notices->push_back(std::to_string(counts.external) + " smart object layer" + plural(counts.external) +
                       " reference external files; the embedded preview is shown.");
  }
  if (counts.dangling > 0) {
    notices->push_back(std::to_string(counts.dangling) + " smart object layer" + plural(counts.dangling) +
                       " reference missing source data and were imported as regular layers.");
  }
}

bool is_section_divider_folder(std::uint32_t type) noexcept {
  return type == 1U || type == 2U;
}

bool is_section_divider_boundary(std::uint32_t type) noexcept {
  return type == 3U;
}

void copy_layer_state(Layer& target, const Layer& source) {
  target.set_psd_native_colors(source.psd_native_colors());
  target.set_bounds(source.bounds());
  target.set_blend_mode(source.blend_mode());
  target.set_opacity(source.opacity());
  target.set_fill_opacity(source.fill_opacity());
  target.set_visible(source.visible());
  target.set_clipped(source.clipped());
  target.set_lock_flags(source.lock_flags());
  target.set_color_label(source.color_label());
  target.set_link_group(source.link_group());
  target.layer_style() = source.layer_style();
  target.metadata() = source.metadata();
  target.mask() = source.mask();
  target.raw_psd_blending_ranges() = source.raw_psd_blending_ranges();
  target.set_blend_if_rgb_compatible(source.blend_if_rgb_compatible());
  if (source.channel_restriction_supported()) {
    target.set_restricted_channels(source.restricted_channels());
  } else {
    target.set_channel_restriction_unsupported();
  }
  target.raw_psd_group_boundary_blending_ranges() = source.raw_psd_group_boundary_blending_ranges();
  target.unknown_psd_blocks() = source.unknown_psd_blocks();
  if (const auto* smart_filters = source.smart_filter_stack(); smart_filters != nullptr) {
    target.set_smart_filter_stack(*smart_filters);
  }
  if (const auto* vector_shape = source.vector_shape(); vector_shape != nullptr) {
    target.set_vector_shape(*vector_shape);
  }
  if (const auto* vector_mask = source.vector_mask(); vector_mask != nullptr) {
    target.set_vector_mask(*vector_mask);
  }
  if (const auto& artboard = source.artboard(); artboard.has_value() && target.kind() == LayerKind::Group) {
    target.set_artboard(*artboard);
  }
}

std::vector<Layer> build_group_hierarchy(std::vector<DecodedLayer> flat_layers) {
  struct GroupFrame {
    std::vector<Layer> children;
    std::vector<std::uint8_t> boundary_blending_ranges;
  };

  // Photoshop nests groups at most ten deep. Every walk over the finished tree (cloning,
  // the vector/smart-object finalizers, the Layer destructor) recurses once per level, so a
  // file that opens boundary records without end would overflow the loader thread's stack
  // long before it ran out of bytes. Groups past the cap are flattened into the deepest
  // kept group; their folder records are dropped.
  constexpr std::size_t kMaxGroupDepth = 64;
  std::size_t dropped_boundaries = 0;

  std::vector<GroupFrame> stack;
  stack.emplace_back();

  for (auto& decoded : flat_layers) {
    if (is_section_divider_boundary(decoded.section_divider_type)) {
      if (stack.size() > kMaxGroupDepth) {
        ++dropped_boundaries;
        continue;
      }
      stack.push_back(GroupFrame{{}, std::as_const(decoded.layer).raw_psd_blending_ranges()});
      continue;
    }

    if (is_section_divider_folder(decoded.section_divider_type)) {
      if (dropped_boundaries > 0) {
        --dropped_boundaries;
        continue;
      }
      std::vector<Layer> children;
      std::vector<std::uint8_t> boundary_blending_ranges;
      if (stack.size() > 1U) {
        children = std::move(stack.back().children);
        boundary_blending_ranges = std::move(stack.back().boundary_blending_ranges);
        stack.pop_back();
      }

      Layer group(0, decoded.layer.name(), LayerKind::Group);
      copy_layer_state(group, decoded.layer);
      group.raw_psd_group_boundary_blending_ranges() = std::move(boundary_blending_ranges);
      // An artboard is a top-level folder carrying an 'artb' record (docs/artboards.md); the
      // block itself stays preserved so an unedited artboard writes back byte for byte.
      // A record on a nested folder is ignored, and the writer drops it: artboards never nest.
      if (stack.size() == 1U) {
        for (const auto& block : std::as_const(group).unknown_psd_blocks()) {
          if (is_artboard_block_key(block.key)) {
            if (auto artboard = parse_artboard_block(block.payload); artboard.has_value()) {
              group.set_artboard(std::move(*artboard));
              break;
            }
          }
        }
      }
      set_layer_group_expanded(group, decoded.section_divider_type == 1U);
      group.children() = std::move(children);
      stack.back().children.push_back(std::move(group));
      continue;
    }

    stack.back().children.push_back(std::move(decoded.layer));
  }

  while (stack.size() > 1U) {
    auto orphaned_children = std::move(stack.back().children);
    stack.pop_back();
    stack.back().children.insert(stack.back().children.end(), std::make_move_iterator(orphaned_children.begin()),
                                 std::make_move_iterator(orphaned_children.end()));
  }

  return std::move(stack.front().children);
}

Layer clone_layer_with_document_ids(Document& document, const Layer& source) {
  Layer cloned = source.kind() == LayerKind::Pixel
                     ? Layer(document.allocate_layer_id(), source.name(), source.pixels())
                     : Layer(document.allocate_layer_id(), source.name(), source.kind());
  copy_layer_state(cloned, source);
  if (source.layer_style().uses_global_light()) cloned.layer_style().source_global_light = document.metadata().global_light;
  if (source.kind() == LayerKind::Group) {
    for (const auto& child : source.children()) {
      cloned.add_child(clone_layer_with_document_ids(document, child));
    }
  }
  return cloned;
}

// Area frames live after the layer records. Inspect that directory before any
// placeholder/effect-matte regeneration, which cannot compose an area boundary.
struct ImportedTextFrames {
  bool present{false};
  std::vector<TextFrameGeometry> frames;
  // The block is the old named-key engine (text_engine_block_is_named_key_engine).
  bool named_key_engine{false};
  bool preserve_raster(const LayerRecord& record) const {
    if (!present || !record.text_geometry) return false;
    const auto index = record.text_geometry->text_index;
    // Patchy's old-text fallback deliberately uses an unaddressed object index;
    // in that case the TySh is the authority, not an unknown native frame.
    if (index >= kRegeneratedTextIndexBase && static_cast<std::size_t>(index) >= frames.size()) return false;
    const auto kind = index >= 0 && static_cast<std::size_t>(index) < frames.size()
                                          ? frames[static_cast<std::size_t>(index)].kind
                                          : TextFrameGeometry::Kind::Unsupported;
    return kind == TextFrameGeometry::Kind::Area || kind == TextFrameGeometry::Kind::Path ||
           kind == TextFrameGeometry::Kind::Unsupported;
  }
};

ImportedTextFrames inspect_text_frames(std::span<const std::uint8_t> section, bool large_document) {
  BigEndianReader reader(section);
  if (reader.remaining() < (large_document ? 8U : 4U)) return {};
  const auto layer_size = large_document ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32());
  if (layer_size > reader.remaining()) return {};
  reader.skip(static_cast<std::size_t>(layer_size));
  if ((layer_size % 2U) && reader.remaining()) reader.skip(1);
  if (reader.remaining() < 4U) return {};
  const auto mask_size = reader.read_u32();
  if (mask_size > reader.remaining()) return {};
  reader.skip(mask_size);
  while (reader.remaining() >= 12U) {
    const auto signature = read_signature(reader);
    if (signature != std::array<char,4>{'8','B','I','M'} && signature != std::array<char,4>{'8','B','6','4'}) break;
    const auto raw_key = read_signature(reader);
    const std::string key(raw_key.begin(), raw_key.end());
    const bool wide = signature == std::array<char,4>{'8','B','6','4'} ||
                      (large_document && tagged_block_length_is_u64(key));
    if (wide && reader.remaining() < 8U) break;
    const auto size = wide ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32());
    if (size > reader.remaining()) break;
    if (key == "Txt2") {
      const auto payload = reader.read_bytes(static_cast<std::size_t>(size));
      auto frames = read_text_frame_geometries(payload);
      // A numbered block yields one geometry per object; only a block that is not one is asked.
      const bool numbered = TextEngineBlock::parse(payload).has_value();
      return {true, std::move(frames), !numbered && text_engine_block_is_named_key_engine(payload)};
    }
    reader.skip(static_cast<std::size_t>(size));
    reader.skip(std::min<std::size_t>((4U - size % 4U) % 4U, reader.remaining()));
  }
  return {};
}

// Decodes a layer-info payload starting at the layer-count i16. This is the body of
// the standard layer info section, and byte-identical inside the Lr16/Lr32/Layr
// global tagged blocks that carry the layers of 16/32-bit files.
std::vector<Layer> read_layer_info_records(BigEndianReader& layer_reader, std::int32_t canvas_width,
                                           std::int32_t canvas_height, std::uint16_t source_color_mode,
                                           std::uint16_t depth, bool large_document,
                                           const CmykColorConverter& source_colors,
                                           bool& has_merged_transparency,
                                           std::vector<std::string>* notices,
                                           std::size_t* damaged_rows, bool keep_depth,
                                           const ImportedTextFrames& text_frames) {
  has_merged_transparency = false;
  bool has_adjustment_placeholders = false;
  // A deep file kept at its depth: color, transparency and mask planes are stored at
  // the file's depth here. 16-bit CMYK, Lab and profiled gray convert at depth too.
  const bool native_depth = keep_depth && (depth == 16 || depth == 32);
  const auto native_bit_depth = depth == 32 ? BitDepth::Float32 : BitDepth::UInt16;
  const auto layer_count_raw = static_cast<std::int16_t>(layer_reader.read_u16());
  has_merged_transparency = layer_count_raw < 0;
  const auto layer_count = static_cast<std::uint16_t>(
      layer_count_raw < 0 ? -static_cast<std::int32_t>(layer_count_raw)
                          : static_cast<std::int32_t>(layer_count_raw));
  const CmykColorConverter& cmyk_converter = source_colors;
  std::vector<LayerRecord> records;
  records.reserve(layer_count);
  // A record with no name: Photoshop shows "Layer N", N counting the ordinary
  // (non-folder) layers from the bottom, 1-based. Its layer manifest for psd-tools'
  // stroke-color-descriptors-hsb-with-rgb-mode.psd (eight unnamed layers: Layer 1..8)
  // and issue397.psd (Background, then an unnamed layer inside a folder: Layer 2).
  // Using the same name keeps a resave recognizably the same layer.
  int ordinary_layer_number = 0;
  for (std::uint16_t i = 0; i < layer_count; ++i) {
    records.push_back(read_layer_record(layer_reader, large_document, cmyk_converter,
                                        text_frames.frames, text_frames.present, text_frames.named_key_engine));
    auto& record = records.back();
    if (record.section_divider_type == 0U) {
      ++ordinary_layer_number;
    }
    if (record.name.empty()) {
      // An unnamed bottom record without a transparency channel (id 0xFFFF) is the
      // background layer of a legacy file; Photoshop lists it as "Background" (the
      // local Title02.psd fixture, which also holds a real "Layer 1").
      const bool has_transparency =
          std::any_of(record.channels.begin(), record.channels.end(),
                      [](const LayerChannelInfo& channel) { return channel.id == 0xFFFFU; });
      if (i == 0 && record.section_divider_type == 0U && !has_transparency) {
        record.name = "Background";
      } else {
        record.name =
            record.section_divider_type == 0U ? "Layer " + std::to_string(ordinary_layer_number) : "Layer";
      }
    }
  }

  std::vector<DecodedLayer> decoded_layers;
  decoded_layers.reserve(layer_count);
  // Layer planes are allocated from record rectangles before any channel data is read, so
  // each one must be something its own channel data can describe (docs/psd-reader-hardening.md,
  // "Decode budget"). Rectangles with no data behind them (old empty layers write zero-length
  // channels) share one allowance across the whole layer section.
  const auto sample_bytes = std::max<std::size_t>(1U, static_cast<std::size_t>(depth / 8U));
  const auto channel_describes = [sample_bytes](std::int32_t plane_width, std::int32_t plane_height,
                                                std::uint64_t payload_bytes) {
    return checked_decode_bytes(plane_width, plane_height, sample_bytes, payload_bytes, kMaxDecodeExpansion,
                                /*allowance*/ 0U)
        .has_value();
  };
  DecodeAllowance unbacked_planes;
  for (const auto& record : records) {
    const auto width = std::max(0, record.bounds.width);
    const auto height = std::max(0, record.bounds.height);
    const auto source_is_cmyk = is_cmyk_color_mode(source_color_mode);
    const auto source_is_gray = is_grayscale_color_mode(source_color_mode);
    const auto plane_bytes = checked_decode_bytes(width, height, sample_bytes, 0U, kMaxDecodeExpansion,
                                                  std::numeric_limits<std::uint64_t>::max());
    // Declared lengths are only evidence when the file holds them (the channel loop below
    // rejects the same files later, but after the planes are allocated).
    std::uint64_t declared_bytes = 0;
    for (const auto channel : record.channels) {
      declared_bytes += std::min<std::uint64_t>(channel.length, std::uint64_t{1} << 62U);
      if (declared_bytes > layer_reader.remaining()) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
    }
    const bool backed = std::any_of(record.channels.begin(), record.channels.end(), [&](LayerChannelInfo channel) {
      return channel.id != kChannelUserMask && channel.id != kChannelRealUserMask && channel.length >= 2U &&
             channel_describes(width, height, channel.length - 2U);
    });
    if (!plane_bytes.has_value() || (!backed && !unbacked_planes.charge(*plane_bytes))) {
      // The data for this rectangle is not in the file: the same message as a short channel.
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
    }
    const auto pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const auto has_color = std::any_of(record.channels.begin(), record.channels.end(), [source_color_mode](LayerChannelInfo channel) {
      return is_source_color_channel(channel.id, source_color_mode);
    });
    const auto has_alpha = std::any_of(record.channels.begin(), record.channels.end(), [](LayerChannelInfo channel) {
      return channel.id == kChannelTransparency;
    });
    PixelBuffer pixels(width, height, (has_alpha || !has_color) ? PixelFormat::rgba8() : PixelFormat::rgb8());
    const bool native_color = native_depth && (depth == 16 || source_color_mode == kColorModeRgb ||
                                               (source_is_gray && source_colors.gray_icc == nullptr));
    const bool convert_native_color = native_color && depth == 16 &&
        (source_is_cmyk || is_lab_color_mode(source_color_mode) || (source_is_gray && source_colors.gray_icc != nullptr));
    const bool preserve_native_color = (depth == 8 || (native_color && depth == 16)) &&
        (source_is_cmyk || is_lab_color_mode(source_color_mode) || source_color_mode == kColorModeGrayscale || source_color_mode == kColorModeDuotone);
    std::array<std::vector<std::uint8_t>, 4> native_color_planes;
    PixelBuffer native_pixels;
    if (native_color) {
      native_pixels = PixelBuffer(width, height, with_bit_depth(pixels.format(), native_bit_depth));
      if (has_alpha) {
        const std::vector<float> opaque(static_cast<std::size_t>(width) * 4U, 255.0F);
        for (std::int32_t y = 0; y < height; ++y) {
          store_rgba_row(native_pixels, y, 0, width, deep_domain_for(native_bit_depth), opaque);
        }
      }
    }
    if (has_alpha) {
      for (std::int32_t y = 0; y < height; ++y) {
        for (std::int32_t x = 0; x < width; ++x) {
          pixels.pixel(x, y)[3] = 255;
        }
      }
    }
    std::array<std::vector<std::uint8_t>, 4> cmyk_channels;
    if (source_is_cmyk) {
      for (auto& component : cmyk_channels) {
        component.resize(pixel_count, 0);
      }
    }
    std::vector<std::uint8_t> gray_plane;

    std::optional<LayerMask> decoded_mask;
    std::optional<LayerMask> decoded_real_user_mask;
    for (const auto channel : record.channels) {
      if (channel.length == 0) {
        // Old Photoshop writes zero-length channel data (no compression marker at
        // all) for empty layers; treat it as an empty channel.
        continue;
      }
      if (channel.length < 2) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid PSD layer channel length"));
      }
      if (channel.length > layer_reader.remaining()) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
      BigEndianReader channel_reader(layer_reader.read_span(static_cast<std::size_t>(channel.length)));
      const auto compression = channel_reader.read_u16();
      const auto payload_length = channel.length - 2;
      const bool real_user_mask_channel = channel.id == kChannelRealUserMask;
      if (real_user_mask_channel && !(record.mask.has_value() && record.mask->real_user_mask.has_value())) {
        // A -3 plane without the real-mask rect that sizes it cannot be
        // decoded; skip its declared bytes exactly.
        continue;
      }
      if (compression != kCompressionRaw && compression != kCompressionRle &&
          compression != kCompressionZip && compression != kCompressionZipPrediction) {
        continue;
      }
      const auto channel_width = real_user_mask_channel
                                     ? std::max(0, record.mask->real_user_mask->bounds.width)
                                 : channel.id == kChannelUserMask && record.mask.has_value()
                                     ? std::max(0, record.mask->bounds.width)
                                     : width;
      const auto channel_height = real_user_mask_channel
                                      ? std::max(0, record.mask->real_user_mask->bounds.height)
                                  : channel.id == kChannelUserMask && record.mask.has_value()
                                      ? std::max(0, record.mask->bounds.height)
                                      : height;
      if (!channel_describes(channel_width, channel_height, payload_length)) {
        // No encoder writes this little data for this plane; decoding it would only size
        // a buffer from the rectangle. Skip it like any other undecodable channel.
        if (damaged_rows != nullptr) {
          *damaged_rows += static_cast<std::size_t>(channel_height);
        }
        continue;
      }
      const auto channel_pixel_count =
          static_cast<std::size_t>(channel_width) * static_cast<std::size_t>(channel_height);
      if (compression == kCompressionRaw && payload_length < channel_pixel_count * sample_bytes) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD layer channel data is truncated"));
      }
      std::vector<std::uint8_t> channel_data;
      std::vector<std::uint8_t> native_samples;
      try {
        const ChannelDecodeInfo decode_info{depth, is_source_color_channel(channel.id, source_color_mode),
                                            payload_length};
        if (native_depth) {
          native_samples = read_channel_samples(channel_reader, compression, channel_width, channel_height,
                                                large_document, decode_info, damaged_rows);
          channel_data = convert_channel_to_8bit(std::vector<std::uint8_t>(native_samples), depth,
                                                 decode_info.color_channel);
        } else {
          channel_data = read_channel_data(channel_reader, compression, channel_width, channel_height,
                                           large_document, decode_info, damaged_rows);
        }
      } catch (const std::runtime_error&) {
        if (damaged_rows != nullptr) {
          *damaged_rows += static_cast<std::size_t>(channel_height);
        }
        continue;  // the next channel starts at its declared boundary
      }
      if (channel.id == kChannelUserMask && record.mask.has_value()) {
        PixelBuffer mask_pixels(channel_width, channel_height, PixelFormat::gray8());
        std::copy(channel_data.begin(), channel_data.end(), mask_pixels.data().begin());
        if (native_depth) {
          mask_pixels = PixelBuffer(channel_width, channel_height, with_bit_depth(PixelFormat::gray8(), native_bit_depth));
          store_native_plane(mask_pixels, 0, native_samples, depth);
        }
        decoded_mask = LayerMask{record.mask->bounds, std::move(mask_pixels), record.mask->default_color,
                                 record.mask->disabled};
      }
      if (real_user_mask_channel) {
        // The raster mask the user painted, stored beside the combined
        // rendered -2 plane when the layer also has a parameterized vector
        // mask. It never feeds the color planes below.
        // A zero-area real mask still exists: its default color supplies all
        // coverage (for example a Photoshop Reveal All mask with no paint).
        if (channel_data.size() >= channel_pixel_count) {
          const auto& real = *record.mask->real_user_mask;
          PixelBuffer mask_pixels(channel_width, channel_height, PixelFormat::gray8());
          std::copy_n(channel_data.begin(), channel_pixel_count, mask_pixels.data().begin());
          if (native_depth) {
            mask_pixels =
                PixelBuffer(channel_width, channel_height, with_bit_depth(PixelFormat::gray8(), native_bit_depth));
            store_native_plane(mask_pixels, 0, native_samples, depth);
          }
          decoded_real_user_mask = LayerMask{real.bounds, std::move(mask_pixels), real.default_color, real.disabled};
        }
        continue;
      }
      const auto target_channel = channel.id == kChannelRed      ? 0
                                  : channel.id == kChannelGreen  ? 1
                                  : channel.id == kChannelBlue   ? 2
                                  : channel.id == kChannelTransparency ? 3
                                                                       : -1;
      if (native_color && native_samples.size() >= channel_pixel_count * sample_bytes) {
        if (source_is_gray && channel.id == kChannelGray) {
          for (std::size_t c = 0; c < 3U; ++c) {
            store_native_plane(native_pixels, c, native_samples, depth);
          }
        } else if (target_channel >= 0 && target_channel < native_pixels.format().channels &&
                   (!source_is_gray || target_channel == 3)) {
          store_native_plane(native_pixels, static_cast<std::size_t>(target_channel), native_samples, depth);
        }
        if ((convert_native_color || preserve_native_color) && is_source_color_channel(channel.id, source_color_mode) &&
            channel.id < native_color_planes.size()) {
          native_color_planes[channel.id] = std::move(native_samples);
        }
      }
      if (preserve_native_color && depth == 8 && is_source_color_channel(channel.id, source_color_mode) &&
          channel.id < native_color_planes.size()) {
        native_color_planes[channel.id] = channel_data;
      }
      if (source_is_cmyk) {
        if (channel.id <= kChannelBlack && channel_data.size() == pixel_count) {
          cmyk_channels[channel.id] = channel_data;
        } else if (target_channel == 3) {
          for (std::size_t i = 0; i < channel_data.size(); ++i) {
            pixels.data()[i * pixels.format().channels + 3U] = channel_data[i];
          }
        }
      } else if (source_is_gray) {
        if (channel.id == kChannelGray && channel_data.size() == pixel_count) {
          gray_plane = std::move(channel_data);
        } else if (target_channel == 3) {
          for (std::size_t i = 0; i < channel_data.size(); ++i) {
            pixels.data()[i * pixels.format().channels + 3U] = channel_data[i];
          }
        }
      } else {
        for (std::size_t i = 0; i < channel_data.size(); ++i) {
          if (target_channel >= 0 && target_channel < pixels.format().channels) {
            pixels.data()[i * pixels.format().channels + static_cast<std::size_t>(target_channel)] = channel_data[i];
          }
        }
      }
    }
    if (source_is_cmyk) {
      convert_cmyk_planes_to_rgb(pixels, cmyk_channels[0].data(), cmyk_channels[1].data(),
                                 cmyk_channels[2].data(), cmyk_channels[3].data(), pixel_count,
                                 source_colors.icc);
    } else if (source_is_gray && gray_plane.size() == pixel_count) {
      convert_gray_plane_to_rgb(pixels, gray_plane.data(), pixel_count, source_colors.gray_icc);
      if (source_colors.duotone_colors) {
        auto data = pixels.data();
        for (std::size_t i = 0; i < pixel_count; ++i) {
          const auto color = (*source_colors.duotone_colors)[gray_plane[i]];
          auto* px = data.data() + i * pixels.format().channels;
          px[0] = color.red; px[1] = color.green; px[2] = color.blue;
        }
      }
    } else if (is_lab_color_mode(source_color_mode) && has_color) {
      convert_lab_pixels_to_rgb(pixels);
    }

    bool text_placeholder_rendered = false;
    bool text_regenerated_rendered = false;
    const bool preserve_text_raster = text_frames.preserve_raster(record);
    if (!preserve_text_raster && record.text.has_value() && !has_visible_alpha(pixels)) {
      pixels = render_placeholder_text(*record.text, width, height);
      text_placeholder_rendered = true;
    } else if (!preserve_text_raster && should_regenerate_imported_text_preview(record, pixels)) {
      if (auto regenerated = render_regenerated_imported_text_pixels(record, width, height);
          regenerated.has_value() && has_visible_alpha(*regenerated)) {
        pixels = std::move(*regenerated);
        text_regenerated_rendered = true;
      }
    }
    if (native_color && !text_placeholder_rendered && !text_regenerated_rendered) {
      if (convert_native_color) {
        convert_16_bit_color_planes_to_rgb(native_pixels, native_color_planes, source_color_mode, source_colors);
      }
      // The 8-bit planes above still drove every decision (empty-text detection,
      // adjustment parsing); the layer itself keeps the file's samples.
      pixels = std::move(native_pixels);
    }

    std::optional<AdjustmentSettings> native_adjustment_settings;
    std::optional<AdjustmentSettings> native_curves_settings;
    std::optional<AdjustmentSettings> patchy_adjustment_settings;
    std::optional<AdjustmentSettings> brit_adjustment_settings;
    bool brit_lightness_only = false;
    std::optional<BrightnessContrastDescriptorParse> cged_adjustment;
    bool has_native_curves = false;
    std::optional<ParsedVectorMaskBlock> vector_mask_block;
    std::optional<VectorFill> vector_fill;
    std::optional<VectorStroke> vector_stroke;
    std::optional<std::vector<LiveShapeParams>> vector_origination;
    bool vector_parse_failed = false;
    bool has_legacy_vscg = false;
    bool vector_stroke_has_content = false;
    // Legacy 'vscg' carries fill paint when vstk enables filling, or the
    // fallback stroke paint for a stroke-only shape. Its payload starts with
    // the content key (SoCo/GdFl/PtFl), then descriptorVersion and paint.
    std::optional<VectorFill> legacy_vector_content;
    bool drop_partial_origination_blocks = false;
    for (const auto& block : record.additional_blocks) {
      if (block.key == "vmsk" || block.key == "vsms") {
        // PS 27.8 writes vmsk; vsms is the legacy alternate with the same
        // payload. First parseable block wins (vmsk sorts first in practice).
        if (!vector_mask_block.has_value()) {
          if (auto parsed = parse_vector_mask_block(block.payload, canvas_width, canvas_height);
              parsed.has_value()) {
            vector_mask_block = std::move(*parsed);
          } else {
            vector_parse_failed = true;
          }
        }
      } else if (block.key == "SoCo" || block.key == "GdFl" || block.key == "PtFl") {
        if (auto fill = parse_vector_fill_block(block.key, block.payload, cmyk_converter); fill.has_value()) {
          vector_fill = std::move(*fill);
        } else {
          vector_parse_failed = true;
        }
      } else if (block.key == "vstk") {
        if (auto stroke = parse_vector_stroke_block(block.payload, cmyk_converter, &vector_stroke_has_content);
            stroke.has_value()) {
          vector_stroke = std::move(*stroke);
        } else {
          vector_parse_failed = true;
        }
      } else if (block.key == "vogk") {
        // A corrupt origination block is not fatal: the path is the render
        // source of truth and the raw bytes stay preserved.
        vector_origination = parse_vector_origination_block(block.payload);
      } else if (block.key == "vscg") {
        has_legacy_vscg = true;
        if (block.payload.size() > 8U) {
          const std::string content_key(block.payload.begin(), block.payload.begin() + 4);
          legacy_vector_content = parse_vector_fill_block(content_key, block.payload, cmyk_converter);
        }
      }
      if (block.key == "levl") {
        native_adjustment_settings = parse_photoshop_levels_adjustment(block.payload);
      } else if (block.key == "hue2") {
        if (auto parsed = parse_photoshop_hue2_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "curv") {
        has_native_curves = true;
        if (auto parsed = parse_photoshop_curves_adjustment(block.payload); parsed.has_value()) {
          native_curves_settings = parsed;
        }
      } else if (block.key == "nvrt") {
        // Invert has no settings; Photoshop writes the block with an empty
        // payload, so any payload length is accepted.
        AdjustmentSettings invert_settings;
        invert_settings.kind = AdjustmentKind::Invert;
        native_adjustment_settings = invert_settings;
      } else if (block.key == "post") {
        if (auto parsed = parse_photoshop_posterize_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "thrs") {
        if (auto parsed = parse_photoshop_threshold_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "expA") {
        if (auto parsed = parse_photoshop_exposure_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "blnc") {
        if (auto parsed = parse_photoshop_color_balance_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "mixr") {
        if (auto parsed = parse_photoshop_channel_mixer_adjustment(block.payload, source_is_cmyk); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "phfl") {
        if (auto parsed = parse_photoshop_photo_filter_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "selc") {
        if (auto parsed = parse_photoshop_selective_color_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "vibA") {
        if (auto parsed = parse_photoshop_vibrance_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "clrL") {
        if (auto parsed = parse_photoshop_color_lookup_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "blwh") {
        if (auto parsed = parse_photoshop_black_white_adjustment(block.payload); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "grdm") {
        if (auto parsed = parse_photoshop_gradient_map_adjustment(block.payload, source_colors, source_color_mode); parsed.has_value()) {
          native_adjustment_settings = parsed;
        }
      } else if (block.key == "brit") {
        brit_adjustment_settings = parse_photoshop_brightness_contrast_adjustment(block.payload);
        brit_lightness_only = block.payload.size() >= 7U && block.payload[6] != 0;
      } else if (block.key == "CgEd") {
        if (auto parsed = parse_photoshop_brightness_contrast_descriptor(block.payload); parsed.has_value()) {
          cged_adjustment = std::move(parsed);
        }
      } else if (block.key == "plAD") {
        patchy_adjustment_settings = parse_patchy_adjustment(block.payload);
      }
    }
    // Brightness/Contrast resolution is order-independent: a parseable CgEd
    // descriptor (modern PS writes an all-zero compatibility 'brit' beside it)
    // is authoritative; legacy-mode files carry 'brit' only.
    if (cged_adjustment.has_value()) {
      native_adjustment_settings = cged_adjustment->settings;
    } else if (brit_adjustment_settings.has_value()) {
      native_adjustment_settings = brit_adjustment_settings;
    }
    // Native Photoshop adjustment data is authoritative over Patchy's private
    // fallback. A valid curv block is editable; an unrecognized one deliberately
    // stays on the opaque regular-layer path so a stale plAD can never shadow it.
    auto adjustment_settings = has_native_curves
                                   ? native_curves_settings
                                   : (native_adjustment_settings.has_value() ? native_adjustment_settings
                                                                             : patchy_adjustment_settings);
    if (adjustment_settings.has_value() && native_adjustment_settings.has_value() &&
        patchy_adjustment_settings.has_value() && adjustment_settings->kind == AdjustmentKind::Levels &&
        patchy_adjustment_settings->kind == AdjustmentKind::Levels) {
      adjustment_settings->levels.channel = patchy_adjustment_settings->levels.channel;
    }

    if (adjustment_settings.has_value()) {
      // An adjustment layer of a CMYK document acts on the inks (see InkSpace).
      adjustment_settings->ink_space = source_colors.ink_space;
      if (is_grayscale_color_mode(source_color_mode)) {
        // A one-plane document has one channel, and its Levels record and curve sit in
        // the slot an RGB document calls red (index 1; index 0, the composite, stays at
        // the identity). The plane became R = G = B on read, so the record applies to all
        // three; left on red alone it tinted the picture cyan or red.
        adjustment_settings->levels.green = adjustment_settings->levels.red;
        adjustment_settings->levels.blue = adjustment_settings->levels.red;
        adjustment_settings->curves.green = adjustment_settings->curves.red;
        adjustment_settings->curves.blue = adjustment_settings->curves.red;
      }
    }
    Layer layer = adjustment_settings.has_value() ? Layer(0, record.name, LayerKind::Adjustment)
                                                  : Layer(0, record.name, std::move(pixels));
    if (adjustment_settings.has_value()) {
      configure_adjustment_layer(layer, *adjustment_settings);
    } else {
      // A Photoshop adjustment kind Patchy cannot apply yet: an empty placeholder that keeps
      // its native block (written back unchanged) and says what it is in the Layers panel.
      for (const auto& block : record.additional_blocks) {
        if (const auto* kind = photoshop_placeholder_adjustment_kind(block.key); kind != nullptr) {
          layer.metadata()[kLayerMetadataAdjustmentPlaceholderKind] =
              block.key == "vibA" && photoshop_vibrance_block_is_color_and_vibrance(block.payload) ? "color_vibrance"
                                                                                                   : kind;
          has_adjustment_placeholders = true;
          break;
        }
      }
    }
    if (adjustment_settings.has_value()) {
      // Photoshop writes adjustment layer records with an empty rect; Patchy's
      // convention (matching its own authored adjustment layers) is canvas-sized
      // bounds. Empty bounds render fine (the compositor treats them as
      // unbounded) but starve rect-based invalidation - the canvas and the undo
      // render diff would repaint nothing for an adjustment-only change.
      layer.set_bounds(Rect::from_size(canvas_width, canvas_height));
    } else {
      const auto layer_width = std::max(width, layer.pixels().width());
      const auto layer_height = std::max(height, layer.pixels().height());
      // Keep the recorded origin: layers legitimately sit far outside the
      // canvas and Photoshop composites the off-canvas slice in place. The
      // old [-canvas, 2*canvas] clamp silently SHIFTED such content (a frame
      // layer at top -780 on a 240-tall canvas rendered a slice 540 px off,
      // and a resave would have baked the shift in). Only guard against
      // corrupt coordinates that could overflow later rect math.
      constexpr std::int32_t kMaxLayerOffset = 1 << 23;
      layer.set_bounds(Rect{std::clamp(record.bounds.x, -kMaxLayerOffset, kMaxLayerOffset),
                            std::clamp(record.bounds.y, -kMaxLayerOffset, kMaxLayerOffset), layer_width,
                            layer_height});
    }
    layer.set_blend_mode(record.blend_mode);
    layer.set_opacity(static_cast<float>(record.opacity) / 255.0F);
    layer.set_fill_opacity(static_cast<float>(record.fill_opacity.value_or(255U)) / 255.0F);
    layer.set_visible(record.visible);
    layer.set_blend_if_payload(record.blending_ranges, source_color_mode == kColorModeRgb);
    if (record.channel_restrictions.has_value() || record.channel_restrictions_malformed) {
      const bool rgb_indices =
          record.channel_restrictions.has_value() &&
          std::all_of(record.channel_restrictions->begin(), record.channel_restrictions->end(),
                      [](std::uint32_t index) { return index <= 2U; });
      if (!record.channel_restrictions_malformed && rgb_indices && source_color_mode == kColorModeRgb) {
        std::uint8_t restricted = 0;
        for (const auto index : *record.channel_restrictions) {
          restricted |= static_cast<std::uint8_t>(1U << index);
        }
        layer.set_restricted_channels(restricted);
      } else {
        // Non-RGB channel indices (or an unknown payload shape) cannot map onto
        // the RGB model: keep the preserved raw block authoritative.
        layer.set_channel_restriction_unsupported();
      }
    }
    if (record.section_divider_type == 0U) {
      // Divider/folder records never carry the clipping flag into the model, so
      // groups always build unclipped even from stray bytes.
      layer.set_clipped(record.clipping);
    }
    layer.layer_style() = record.layer_style;
    layer.layer_style().layer_mask_hides_effects = record.layer_mask_hides_effects;
    layer.layer_style().vector_mask_hides_effects = record.vector_mask_hides_effects;
    layer.layer_style().blend_interior_elements = record.blend_interior_elements;
    layer.layer_style().blend_clipped_elements = record.blend_clipped_elements;
    set_layer_lock_flags(layer, layer_locks_from_psd_protection(record.protection_flags));
    if (record.protection_flags != 0U) {
      layer.metadata()[kLayerMetadataPsdProtectionFlags] = std::to_string(record.protection_flags);
    }
    layer.set_color_label(record.color_label);
    // Flags bit 5: the Layers panel shows the rows under the layer (issue 361). Recorded as
    // closed only where there are rows to close, so other layers carry no state.
    if (record.fx_expanded) {
      layer.metadata()[kLayerMetadataFxExpanded] = "true";
    } else if (record.layer_style.effect_count() > 0 ||
               (record.placed.has_value() && record.placed->smart_filters.has_value())) {
      layer.metadata()[kLayerMetadataFxExpanded] = "false";
    }
    if (!vector_parse_failed && has_legacy_vscg && !vector_fill.has_value() && vector_mask_block.has_value() &&
        vector_stroke.has_value()) {
      if (vector_stroke->fill_enabled) {
        // The cartridge-template gradients store their fill in vscg, with
        // independent stroke paint in vstk. Do not turn them into Fill: None.
        vector_fill = legacy_vector_content;
      } else {
        VectorFill none;
        none.kind = VectorFillKind::None;
        vector_fill = std::move(none);
        if (!vector_stroke_has_content && legacy_vector_content.has_value()) {
          vector_stroke->content = *legacy_vector_content;
        }
        if (vector_stroke->enabled && !vector_stroke_has_content && !legacy_vector_content.has_value()) {
          vector_parse_failed = true;
        }
      }
    }
    if (vector_parse_failed || (has_legacy_vscg && !vector_fill.has_value())) {
      // A vector block failed to parse (or a legacy vscg carries paint with no
      // vstk/vmsk pair to build a shape from): everything stays byte-preserved
      // and the layer locks, mirroring the preview-locked smart-object pattern.
      layer.metadata()[kLayerMetadataVectorLock] = "unparsed";
    } else if (vector_fill.has_value()) {
      // Shape/fill layer: fill content block, optional path, stroke, and
      // origination assemble into the editable model. Rasterization happens in
      // finalize_vector_layers once global pattern blocks have decoded.
      VectorShapeContent content;
      content.fill = std::move(*vector_fill);
      if (vector_stroke.has_value()) {
        content.stroke = std::move(*vector_stroke);
      }
      if (vector_mask_block.has_value()) {
        content.path = std::move(vector_mask_block->path);
        content.path_disabled = vector_mask_block->disabled;
        content.path_inverted = vector_mask_block->inverted;
      }
      if (record.mask.has_value()) {
        // The shape's own path carries the vector-mask parameters too
        // (photoshop-shape-feather.psd); Photoshop's baked bit-3 plane is
        // plain coverage and never becomes a raster mask on the shape.
        if (record.mask->vector_density.has_value()) {
          content.density = *record.mask->vector_density;
        }
        if (const auto feather = record.mask->vector_feather.value_or(0.0);
            feather > 0.0 && feather <= 1000.0) {
          content.feather = feather;
        }
        if (record.mask->from_rendering) {
          // Photoshop CS and ImageReady 8 store the fill over the whole layer and leave the
          // shape to this plane (GitHub #783): such pixels are cut by it here, before they
          // can stand in as Photoshop's render. A stroke block (CS6 and later) means the
          // pixels are the finished shape, stroke included, and a plane with mask parameters
          // or a painted mask beside it is not plain path coverage, so those stay as read.
          const bool plain_coverage_plane =
              !record.mask->real_user_mask.has_value() && !record.mask->vector_density.has_value() &&
              !record.mask->vector_feather.has_value() && !record.mask->user_density.has_value() &&
              !record.mask->user_feather.has_value() && !record.mask->disabled;
          if (plain_coverage_plane && !vector_stroke.has_value() && vector_mask_block.has_value() &&
              !vector_mask_block->disabled) {
            const auto solid_fill = content.fill.kind == VectorFillKind::Solid
                                        ? std::optional<RgbColor>(content.fill.color)
                                        : std::nullopt;
            if (decoded_mask.has_value()) {
              cut_uncut_shape_pixels_to_baked_plane(layer, *decoded_mask, solid_fill);
            } else if (record.mask->bounds.empty()) {
              // A zero-area plane: its default color is the coverage everywhere.
              cut_uncut_shape_pixels_to_baked_plane(
                  layer, LayerMask{record.mask->bounds, PixelBuffer(), record.mask->default_color, false},
                  solid_fill);
            }
          }
          decoded_mask.reset();
        }
      }
      if (vector_origination.has_value()) {
        content.origination = std::move(*vector_origination);
      }
      // Photoshop's own polygon record (keyOriginType 8, GitHub #797) makes a live polygon
      // when the group's stored path is what that polygon generates; anything else (a
      // stretched or turned form Patchy does not model, a star) stays Custom as read.
      for (auto& params : content.origination) {
        if (params.kind != LiveShapeKind::Custom || params.raw_descriptor.empty()) {
          continue;
        }
        if (auto polygon = live_polygon_from_photoshop_record(params.raw_descriptor);
            polygon.has_value() && live_polygon_matches_group(content.path, *polygon)) {
          params = std::move(*polygon);
        }
      }
      if (!content.origination.empty() &&
          !origination_covers_path_groups(content.path, content.origination)) {
        // A keyDescriptorList covering only some subpath groups can only come
        // from a damaged file — Photoshop refuses to open one. Keep the raw
        // vogk/vowv out of unknown_psd_blocks below so the untouched-layer
        // re-emission cannot write the partial vogk back out; the parsed
        // origination stays in the model for this session's live editing,
        // and the writer's coverage gate keeps it out of regenerated saves.
        drop_partial_origination_blocks = true;
      }
      // Polygons are written without origination (Photoshop's polygon record is only
      // partly probed), so a single-outline regular polygon or star gets its live
      // parameters back here (GitHub #643). Model only: the layer's blocks stay as read.
      if (content.origination.empty() && content.parts.empty()) {
        if (auto polygon = recognize_live_polygon(content.path)) {
          content.origination.push_back(std::move(*polygon));
        }
      }
      // A gradient paint without transparency stops can only come from a Patchy build that
      // wrote an empty Trns list (before September 2026): Photoshop treats that as unknown
      // data and drops the layer on open. Mark the blocks dirty so the next save regenerates
      // them with the writer's opaque default stops instead of re-emitting the preserved bytes.
      // A NOISE gradient has no stop lists at all, so it is never "healed": regenerating
      // one as a stop gradient wrote an empty color list, and Photoshop then dropped the
      // fill layer (psd-tools' noise-gradient-*.psd, October 2026).
      const auto lacks_stops = [](const LayerStyleGradient& gradient) {
        return gradient.form != GradientDefinitionForm::Noise && gradient.alpha_stops.empty();
      };
      const bool heals_gradient_stops =
          (content.fill.kind == VectorFillKind::Gradient && lacks_stops(content.fill.gradient)) ||
          (content.stroke.enabled && content.stroke.content.kind == VectorFillKind::Gradient &&
           lacks_stops(content.stroke.content.gradient));
      layer.set_vector_shape(std::move(content));
      layer.metadata()[kLayerMetadataVectorShape] = "1";
      layer.metadata()[kLayerMetadataVectorRasterStatus] = kVectorRasterStatusPhotoshop;
      if (heals_gradient_stops) {
        mark_layer_vector_block_dirty(layer);
      }
    } else if (vector_mask_block.has_value()) {
      // Vector mask on an ordinary layer. When Photoshop baked a derived plane
      // (density/feather set: mask-data flags bit 3), that plane seeds the
      // coverage cache instead of becoming a raster user mask.
      LayerVectorMask vector_mask;
      vector_mask.path = std::move(vector_mask_block->path);
      vector_mask.disabled = vector_mask_block->disabled;
      vector_mask.inverted = vector_mask_block->inverted;
      vector_mask.unlinked = vector_mask_block->unlinked;
      if (record.mask.has_value()) {
        if (record.mask->vector_density.has_value()) {
          vector_mask.density = *record.mask->vector_density;
        }
        if (record.mask->vector_feather.has_value()) {
          vector_mask.feather = *record.mask->vector_feather;
        }
        if (record.mask->from_rendering) {
          // Photoshop's baked bit-3 plane holds the UNFEATHERED path coverage
          // (the both-masks fixture proves the feather applies at render
          // time), so it never becomes a raster user mask and Patchy
          // re-derives its own feathered cache in finalize_vector_layers.
          decoded_mask.reset();
        }
      }
      layer.set_vector_mask(std::move(vector_mask));
    }
    bool mask_linked = !record.mask.has_value() || record.mask->linked;
    if (decoded_real_user_mask.has_value()) {
      // Raster mask + parameterized vector mask: channel -3 is the mask the
      // user painted and -2 only Photoshop's combined render of both, so the
      // real plane (with its own link/disable flags) is the layer's mask.
      decoded_mask = std::move(decoded_real_user_mask);
      mask_linked = record.mask->real_user_mask->linked;
    } else if (decoded_mask.has_value() && record.mask->from_rendering && decoded_mask->bounds.empty() &&
               decoded_mask->default_color == 255U && !record.mask->user_density.has_value() &&
               !record.mask->user_feather.has_value() &&
               (adjustment_settings.has_value() || has_adjustment_block(record.additional_blocks))) {
      // The empty rendered mask Photoshop (and Patchy) writes on an adjustment layer that has
      // none. Photoshop shows no mask for it (hasUserMask false, 2027).
      decoded_mask.reset();
    }
    if (decoded_mask.has_value()) {
      // Raster mask density/feather (mask parameter bits 0/1). The plane is the
      // unmodified painted mask; both apply at render time. A NaN or negative
      // feather from a damaged file stays at the hard-edged default.
      decoded_mask->density = record.mask->user_density.value_or(255);
      if (const auto feather = record.mask->user_feather.value_or(0.0); feather > 0.0 && feather <= 1000.0) {
        decoded_mask->feather = feather;
      }
      layer.set_mask(std::move(*decoded_mask));
      if (!mask_linked) {
        set_layer_mask_linked(layer, false);
      }
    }
    for (auto& block : record.additional_blocks) {
      if (drop_partial_origination_blocks && (block.key == "vogk" || block.key == "vowv")) {
        continue;
      }
      layer.unknown_psd_blocks().push_back(std::move(block));
    }
    if (record.placed.has_value()) {
      set_layer_smart_object_metadata(layer, record.placed->placement, record.placed->placed_uuid,
                                      record.placed_source_block, record.placed->lock_reason,
                                      kSmartObjectRasterStatusPhotoshop);
      if (record.placed->smart_filters.has_value()) {
        layer.set_smart_filter_stack(*record.placed->smart_filters);
      }
      if (record.placed->warp.has_value() && record.placed->lock_reason.empty()) {
        // A supported (re-renderable) warp rides layer metadata so every re-render
        // and regeneration path sees it.
        layer.metadata()[kLayerMetadataSmartObjectWarp] = serialize_smart_object_warp(*record.placed->warp);
      }
    } else if (record.placed_parse_failed) {
      // An unreadable SoLd (e.g. Photoshop's ObAr warp-mesh values): the layer still
      // gets the smart-object badge and edit/move protection ("unparsed", empty
      // uuid), so its pixels can never drift from the verbatim blobs PS re-renders.
      layer.metadata()[kLayerMetadataSmartObject] = "";
      layer.metadata()[kLayerMetadataSmartObjectLock] = "unparsed";
      layer.metadata()[kLayerMetadataSmartObjectRasterStatus] = kSmartObjectRasterStatusPhotoshop;
    }
    if (record.text.has_value()) {
      layer.metadata()[kLayerMetadataText] = *record.text;
      if (record.text_html.has_value()) {
        layer.metadata()[kLayerMetadataTextHtml] = *record.text_html;
      }
      if (record.text_runs.has_value()) {
        layer.metadata()[kLayerMetadataTextRuns] = *record.text_runs;
      }
      if (record.text_paragraph_runs.has_value()) {
        layer.metadata()[kLayerMetadataTextParagraphRuns] = *record.text_paragraph_runs;
      }
      const auto text_box_width = record.text_box.has_value() ? std::max(1, record.text_box->width)
                                                              : std::max(1, layer.bounds().width);
      const auto text_box_height = record.text_box.has_value() ? std::max(1, record.text_box->height)
                                                               : std::max(1, layer.bounds().height);
      layer.metadata()[kLayerMetadataTextFlow] = record.text_box.has_value() ? "box" : "point";
      layer.metadata()[kLayerMetadataTextBoxWidth] = std::to_string(text_box_width);
      layer.metadata()[kLayerMetadataTextBoxHeight] = std::to_string(text_box_height);
      layer.metadata()[kLayerMetadataTextFont] = record.text_font.value_or(std::string("PSD Text"));
      layer.metadata()[kLayerMetadataTextSize] =
          std::to_string(record.text_size.value_or(estimate_text_size_from_alpha(layer.pixels())));
      layer.metadata()[kLayerMetadataTextColor] =
          record.text_color.has_value() ? rgb_hex_color(*record.text_color) : "#000000";
      if (record.text_bold.has_value()) {
        layer.metadata()[kLayerMetadataTextBold] = *record.text_bold ? "true" : "false";
      }
      if (record.text_italic.has_value()) {
        layer.metadata()[kLayerMetadataTextItalic] = *record.text_italic ? "true" : "false";
      }
      if (record.text_anti_alias.has_value()) {
        layer.metadata()[kLayerMetadataTextAntiAlias] = std::to_string(*record.text_anti_alias);
      }
      if (record.text_source_block.has_value()) {
        layer.metadata()[kLayerMetadataTextSourceBlock] = *record.text_source_block;
        layer.metadata()[kLayerMetadataTextRasterStatus] = text_regenerated_rendered ||
                                                                  record.text_patchy_generated_type_block
                                                              ? "patchy_raster"
                                                          : text_placeholder_rendered ? "placeholder"
                                                                                      : "psd_raster_preview";
        // Photoshop-authored type layers re-render with the Photoshop leading model; Patchy's
        // own exported type blocks keep native layout (see kLayerMetadataTextLayoutMode) --
        // EXCEPT a Photoshop-layout layer Patchy saved: its block carries the layout mark
        // (GitHub issue 683), and older saves still have the fixed leading/tracking only a
        // Photoshop import can produce.
        if (record.text_runs.has_value() &&
            (!record.text_patchy_generated_type_block || record.text_patchy_photoshop_layout ||
             serialized_runs_have_photoshop_leading_signals(*record.text_runs))) {
          layer.metadata()[kLayerMetadataTextLayoutMode] = kTextLayoutModePhotoshop;
        }
      }
      if (record.text_geometry.has_value()) {
        layer.metadata()[kLayerMetadataTextTransform] = serialize_double_array(record.text_geometry->transform);
        layer.metadata()[kLayerMetadataPsdTextTransform] = serialize_double_array(record.text_geometry->transform);
        layer.metadata()[kLayerMetadataPsdTextBounds] = serialize_text_bounds(record.text_geometry->bounds);
        layer.metadata()[kLayerMetadataPsdTextBoundingBox] = serialize_text_bounds(record.text_geometry->bounding_box);
        layer.metadata()[kLayerMetadataPsdTextBoxBounds] = serialize_text_bounds(record.text_geometry->box_bounds);
        layer.metadata()[kLayerMetadataPsdTextTailBounds] = serialize_int_array(record.text_geometry->tail_bounds);
        // A PS 5.x 'tySh' record has no TextIndex. Storing its default 0 would make every
        // edited legacy layer claim object 0 of the rebuilt 'Txt2' block (build_text_engine_block
        // replaces a stored index in place), so the second edited layer's text would overwrite
        // the first's; with no stored index each one appends its own object.
        if (record.text_source_block != "tySh") {
          layer.metadata()[kLayerMetadataPsdTextIndex] = std::to_string(record.text_geometry->text_index);
        }
        if (record.text_box_baseline_inset.has_value()) {
          layer.metadata()[kLayerMetadataTextBoxBaselineInset] = serialize_paragraph_metric(*record.text_box_baseline_inset);
        }
        if (record.text_geometry->vertical) {
          layer.metadata()[kLayerMetadataTextOrientation] = kTextOrientationVertical;
        }
        if (record.text_geometry->warp.has_value()) {
          layer.metadata()[kLayerMetadataTextWarp] = serialize_text_warp(*record.text_geometry->warp);
        }
      }
    }
    if (preserve_native_color && !text_placeholder_rendered && !text_regenerated_rendered) {
      auto colors = std::make_shared<PsdNativeLayerColors>();
      colors->width = width;
      colors->height = height;
      colors->planes = std::move(native_color_planes);
      if (adjustment_settings) colors->gradient_map = adjustment_settings->native_gradient_map;
      colors->brightness_contrast_lightness_only = cged_adjustment ? cged_adjustment->lab_lightness_only :
                                                                     brit_lightness_only;
      layer.set_psd_native_colors(std::move(colors));
    }
    decoded_layers.push_back(DecodedLayer{std::move(layer), record.section_divider_type});
  }

  if (has_adjustment_placeholders && notices != nullptr) {
    notices->push_back(PATCHY_TRANSLATE_NOOP(
        "QObject",
        "Some adjustment layers use kinds Patchy cannot apply yet (such as Photoshop's Color and "
        "Vibrance, Clarity and Dehaze, or Grain). They have no effect here and are saved unchanged."));
  }
  return build_group_hierarchy(std::move(decoded_layers));
}

std::vector<Layer> read_layers(BigEndianReader& layer_reader, std::int32_t canvas_width, std::int32_t canvas_height,
                               std::uint16_t source_color_mode, std::uint16_t depth, bool large_document,
                               const CmykColorConverter& source_colors,
                               bool& has_merged_transparency,
                               std::vector<std::string>* notices,
                               std::size_t* damaged_rows, bool keep_depth,
                               const ImportedTextFrames& text_frames) {
  has_merged_transparency = false;
  const auto layer_info_length = large_document
                                     ? read_section_length_u64(layer_reader, "layer info")
                                     : static_cast<std::uint64_t>(read_section_length(layer_reader, "layer info"));
  if (layer_info_length == 0) {
    return {};
  }

  const auto layer_info_end = layer_reader.position() + static_cast<std::size_t>(layer_info_length);
  auto layers = read_layer_info_records(layer_reader, canvas_width, canvas_height, source_color_mode, depth,
                                        large_document, source_colors,
                                        has_merged_transparency, notices, damaged_rows, keep_depth, text_frames);
  if (layer_reader.position() < layer_info_end) {
    layer_reader.skip(layer_info_end - layer_reader.position());
  }
  if ((layer_info_length % 2U) != 0 && layer_reader.remaining() > 0) {
    layer_reader.skip(1);
  }
  return layers;
}

bool read_merged_transparency_flag_and_skip_layer_mask(BigEndianReader& reader,
                                                        std::uint64_t layer_mask_length,
                                                        const Header& header) {
  if (layer_mask_length > reader.remaining()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid PSD layer and mask information length"));
  }
  if (layer_mask_length == 0U) {
    return false;
  }
  const auto prefix_size = header.large_document ? 8U : 4U;
  if (layer_mask_length < prefix_size) {
    reader.skip(static_cast<std::size_t>(layer_mask_length));
    return false;
  }
  const auto section_end = reader.position() + static_cast<std::size_t>(layer_mask_length);
  const auto layer_info_length =
      header.large_document ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32());
  bool has_merged_transparency = false;
  if (layer_info_length >= 2U && section_end - reader.position() >= 2U) {
    has_merged_transparency = static_cast<std::int16_t>(reader.read_u16()) < 0;
  } else if (header.depth != 8 && layer_info_length == 0U) {
    // 16/32-bit files keep an empty standard layer info section; the layer count
    // whose sign carries the merged-transparency flag lives in the Lr16/Lr32
    // global tagged block, so walk past the global mask info to find it.
    const std::string deep_key = header.depth == 16 ? "Lr16" : "Lr32";
    if (section_end - reader.position() >= 4U) {
      const auto global_mask_length = reader.read_u32();
      reader.skip(std::min<std::size_t>(global_mask_length, section_end - reader.position()));
      while (section_end - reader.position() >= 12U) {
        const auto block_signature = read_signature(reader);
        if (block_signature != std::array<char, 4>{'8', 'B', 'I', 'M'} &&
            block_signature != std::array<char, 4>{'8', 'B', '6', '4'}) {
          break;
        }
        const auto block_key = read_signature(reader);
        const auto key = std::string(block_key.begin(), block_key.end());
        const bool wide_length = block_signature == std::array<char, 4>{'8', 'B', '6', '4'} ||
                                 (header.large_document && tagged_block_length_is_u64(key));
        if (wide_length && section_end - reader.position() < 8U) {
          break;
        }
        const auto block_length =
            wide_length ? reader.read_u64() : static_cast<std::uint64_t>(reader.read_u32());
        if (block_length > section_end - reader.position()) {
          break;
        }
        if (key == deep_key) {
          if (block_length >= 2U) {
            has_merged_transparency = static_cast<std::int16_t>(reader.read_u16()) < 0;
          }
          break;
        }
        const auto padding = (4U - (block_length % 4U)) % 4U;
        reader.skip(std::min<std::size_t>(
            static_cast<std::size_t>(block_length) + static_cast<std::size_t>(padding),
            section_end - reader.position()));
      }
    }
  }
  reader.skip(section_end - reader.position());
  return has_merged_transparency;
}

// Version Info (resource 1057) starts with a u32 version and a hasRealMergedData byte.
// Photoshop writes 0 there when Maximize Compatibility is off, and the composite is then
// an all-white placeholder: only the layers hold the image.
bool composite_is_placeholder(std::span<const std::uint8_t> image_resources) {
  const auto version_info = find_image_resource_payload(image_resources, kImageResourceVersionInfo);
  return version_info.has_value() && version_info->size() >= 5U && (*version_info)[4] == 0U;
}

}  // namespace

bool DocumentIo::can_read(std::span<const std::uint8_t> bytes) noexcept {
  return bytes.size() >= 4 && bytes[0] == '8' && bytes[1] == 'B' && bytes[2] == 'P' && bytes[3] == 'S';
}

namespace {

Document read_document(std::span<const std::uint8_t> bytes, ReadOptions options) {
  BigEndianReader reader(bytes);
  const auto header = read_header(reader);
  {
    // Validate the canvas before anything sizes a buffer from it: the flat composite and every
    // layer plane allocate width x height up front, and a damaged header would request
    // terabytes (a bad_alloc at best, an OOM kill on overcommitting systems).
    const auto limit = static_cast<std::uint32_t>(header.large_document ? kMaxPsbDimension : kMaxPsdDimension);
    if (header.width == 0 || header.height == 0 || header.width > limit || header.height > limit) {
      throw std::runtime_error(header.large_document ? "Invalid PSB canvas size" : "Invalid PSD canvas size");
    }
  }
  const auto format = format_from_header(header);
  // A 16 or 32-bit file keeps its depth when deep editing is on (docs/high-bit-depth-formats.md).
  const bool keep_depth = (header.depth == 16 || header.depth == 32) && header.color_mode != kColorModeBitmap &&
                          options.keep_bit_depth.value_or(deep_editing_enabled());
  const auto kept_depth = header.depth == 32 ? BitDepth::Float32 : BitDepth::UInt16;
  const bool retain_source_color = (header.depth == 8 || (keep_depth && header.depth == 16)) && options.preserve_unknown_blocks &&
      !options.prefer_flat_composite &&
      (header.color_mode == kColorModeCmyk || header.color_mode == kColorModeGrayscale ||
       header.color_mode == kColorModeLab || header.color_mode == kColorModeDuotone);
  // The depth conversion is permanent data loss once the document is saved (every writer
  // emits 8-bit), so the UI forces the Import Notes popup for these two notes regardless of
  // the popup preference; it recognizes them through the "psd.depth" metadata value below.
  if (keep_depth) {
    // Nothing is converted, so there is nothing to warn about.
  } else if (header.depth == 32 && options.notices != nullptr) {
    options.notices->push_back(PATCHY_TRANSLATE_NOOP(
        "QObject",
        "This file is 32-bit per channel (HDR). Patchy converted it to 8-bit for editing: precision and "
        "dynamic range beyond 8-bit were lost, and saving writes an 8-bit file. Keep the original if you "
        "need the 32-bit data."));
  } else if (header.depth == 16 && options.notices != nullptr) {
    options.notices->push_back(PATCHY_TRANSLATE_NOOP(
        "QObject",
        "This file is 16-bit per channel. Patchy converted it to 8-bit for editing: some precision was "
        "lost, and saving writes an 8-bit file. Keep the original if you need the 16-bit data."));
  }

  // Indexed documents keep their 256-color table here (768 bytes). Duotone keeps
  // its ink curves for native saves; resource 1066 supplies its display colors.
  const auto color_mode_data = read_length_block(reader, "color mode data");
  // Like the depth conversion above, this is permanent once the document is saved, so the
  // UI forces the Import Notes popup for it ("psd.color_mode" below tells it which).
  if (header.color_mode != kColorModeRgb && header.color_mode != kColorModeCmyk &&
      header.color_mode != kColorModeGrayscale && !retain_source_color && options.notices != nullptr) {
    options.notices->push_back(PATCHY_TRANSLATE_NOOP(
        "QObject",
        "This file uses a color mode Patchy does not edit in (Bitmap, Indexed, Duotone, Lab or "
        "Multichannel). Patchy converted it to RGB for editing, and saving writes an RGB file. Keep the "
        "original if you need its color mode."));
  }
  auto image_resources = read_length_block(reader, "image resources");
  const auto channel_resources = parse_composite_channel_resources(image_resources);

  Document document(static_cast<std::int32_t>(header.width), static_cast<std::int32_t>(header.height), format);
  document.metadata().raw_psd_image_resources = image_resources;
  if ((keep_depth && header.depth == 32) || header.color_mode == kColorModeDuotone) {
    document.metadata().raw_psd_color_mode_data = color_mode_data;
  }
  // Source bits per channel ("8", "16", "32"). Set here so both the flat-composite and the
  // layered paths carry it; the flat path moves metadata() across its document swap.
  document.metadata().values["psd.depth"] = std::to_string(header.depth);
  if (auto icc_profile = find_image_resource_payload(image_resources, kImageResourceIccProfile);
      header.color_mode == kColorModeRgb && icc_profile.has_value()) {
    document.color_state().embedded_icc_profile = std::move(*icc_profile);
  }
  // CMYK sources convert through the file's embedded ICC profile when one is usable,
  // matching Photoshop; otherwise the naive ink mix is the fallback. The CMYK profile is
  // deliberately NOT promoted into color_state() (it does not describe the converted RGB
  // pixels and is stripped from RGB re-exports).
  std::optional<CmykToRgbTransform> cmyk_icc_transform;
  if (is_cmyk_color_mode(header.color_mode)) {
    if (auto icc_profile = find_image_resource_payload(image_resources, kImageResourceIccProfile);
        icc_profile.has_value()) {
      cmyk_icc_transform = CmykToRgbTransform::from_icc_profile(*icc_profile);
      if (options.notices != nullptr) {
        if (cmyk_icc_transform.has_value()) {
          const auto& description = cmyk_icc_transform->profile_description();
          options.notices->push_back(std::string(kCmykEmbeddedProfileNoticePrefix) +
                                     (description.empty() ? std::string(".") : " '" + description + "'."));
        } else {
          options.notices->push_back(
              "The document's embedded CMYK color profile could not be used; colors were "
              "converted with a basic CMYK-to-RGB formula.");
        }
      }
    } else {
      cmyk_icc_transform = CmykToRgbTransform::from_icc_profile(default_cmyk_profile());
    }
  }
  // Grayscale sources convert through their embedded gray profile the same way (Dot Gain
  // 20%, Photoshop's default gray working space, lifts a 128 to sRGB 149). An untagged
  // 8/16-bit grayscale file reads through Patchy's model of that default. An untagged
  // 32-bit file is linear grayscale in Photoshop, including negative and HDR samples.
  // An unusable profile copies the gray values unchanged. As with
  // CMYK, the profile is not promoted into color_state(): it does not describe the
  // converted RGB pixels, and an untagged file stays untagged.
  std::optional<GrayToRgbTransform> gray_icc_transform;
  std::optional<std::vector<std::uint8_t>> gray_profile_bytes;
  if (header.color_mode == kColorModeGrayscale || header.color_mode == kColorModeDuotone) {
    gray_profile_bytes = find_image_resource_payload(image_resources, kImageResourceIccProfile);
    if (!gray_profile_bytes.has_value() && header.depth != 32 && header.color_mode == kColorModeGrayscale &&
        !assumed_gray_profile().empty()) {
      gray_profile_bytes = assumed_gray_profile();
      gray_icc_transform = GrayToRgbTransform::from_icc_profile(*gray_profile_bytes);
    } else if (auto icc_profile = gray_profile_bytes; icc_profile.has_value()) {
      gray_icc_transform = GrayToRgbTransform::from_icc_profile(*icc_profile);
      if (options.notices != nullptr) {
        if (gray_icc_transform.has_value()) {
          const auto& description = gray_icc_transform->profile_description();
          options.notices->push_back(
              "Converted grayscale values to RGB using the document's embedded color profile" +
              (description.empty() ? std::string(".") : " '" + description + "'."));
        } else {
          options.notices->push_back(
              "The document's embedded grayscale color profile could not be used; gray values "
              "were copied to RGB unchanged.");
        }
      }
    }
  }
  // The same profile, sampled both ways, for the document's adjustment layers. Keyed by
  // a hash of the profile so reopening the file finds the tables already built.
  std::shared_ptr<const InkSpace> ink_space;
  if (cmyk_icc_transform.has_value()) {
    auto icc_profile = find_image_resource_payload(image_resources, kImageResourceIccProfile);
    if (!icc_profile) icc_profile = default_cmyk_profile();
    if (!icc_profile->empty()) {
      std::uint64_t hash = 1469598103934665603ULL;  // FNV-1a
      for (const auto byte : *icc_profile) {
        hash = (hash ^ byte) * 1099511628211ULL;
      }
      const auto id = "cmyk-" + std::to_string(icc_profile->size()) + "-" + std::to_string(hash);
      ink_space = find_ink_space(id);
      if (ink_space == nullptr) {
        ink_space = build_cmyk_ink_space(*icc_profile, id);
        register_ink_space(ink_space);
      }
    }
  }
  // A grayscale document with a usable gray profile gets the one-channel form.
  if (gray_icc_transform.has_value()) {
    if (const auto& icc_profile = gray_profile_bytes; icc_profile.has_value()) {
      std::uint64_t hash = 1469598103934665603ULL;  // FNV-1a
      for (const auto byte : *icc_profile) {
        hash = (hash ^ byte) * 1099511628211ULL;
      }
      const auto id = "gray-" + std::to_string(icc_profile->size()) + "-" + std::to_string(hash);
      ink_space = find_ink_space(id);
      if (ink_space == nullptr) {
        ink_space = build_gray_ink_space(*icc_profile, id);
        register_ink_space(ink_space);
      }
    }
  }
  std::shared_ptr<std::array<RgbColor, 256>> duotone_colors;
  if (header.color_mode == kColorModeDuotone && header.depth == 8) {
    if (const auto table = find_image_resource_payload(image_resources, 1066); table && table->size() >= 6U) {
      BigEndianReader colors(*table);
      const auto version = colors.read_u16();
      const auto inks = colors.read_u16();
      if (version == 1 && inks >= 1 && inks <= 4 && table->size() == 6U + inks * 10U + 768U) {
        static_cast<void>(colors.read_span(inks * 10U));
        if (colors.read_u16() == 256) {
          const auto lab = colors.read_span(768U);
          if (const auto transform = LabToRgbTransform::create()) {
            std::array<std::uint16_t, 768> encoded{};
            std::array<std::uint8_t, 768> rgb{};
            for (std::size_t i = 0; i < encoded.size(); ++i) encoded[i] = static_cast<std::uint16_t>(lab[i] * 257U);
            transform->convert(encoded.data(), rgb.data(), 256U);
            duotone_colors = std::make_shared<std::array<RgbColor, 256>>();
            for (std::size_t i = 0; i < 256U; ++i)
              (*duotone_colors)[i] = {rgb[i * 3U], rgb[i * 3U + 1U], rgb[i * 3U + 2U]};
          }
        }
      }
    }
  }
  std::shared_ptr<std::array<RgbColor, 256>> gray_display;
  if (header.color_mode == kColorModeGrayscale) {
    gray_display = std::make_shared<std::array<RgbColor, 256>>();
    for (std::size_t value = 0; value < gray_display->size(); ++value) {
      const auto gray = static_cast<std::uint8_t>(value);
      (*gray_display)[value] = gray_icc_transform.has_value() ? gray_icc_transform->convert_single(gray)
                                                              : RgbColor{gray, gray, gray};
    }
  }
  const CmykColorConverter source_colors{
      cmyk_icc_transform.has_value() ? &*cmyk_icc_transform : nullptr,
      gray_icc_transform.has_value() ? &*gray_icc_transform : nullptr,
      header.color_mode == kColorModeIndexed && color_mode_data.size() >= 768U ? color_mode_data.data() : nullptr,
      ink_space,
      header.depth == 32, CmykColorConverter::InkView::Display, duotone_colors.get(), gray_display};
  const auto* cmyk_icc = source_colors.icc;
  if (auto resolution = find_image_resource_payload(image_resources, kImageResourceResolutionInfo);
      resolution.has_value()) {
    if (auto print_settings = print_settings_from_resolution_resource(*resolution); print_settings.has_value()) {
      document.print_settings() = *print_settings;
    }
  } else {
    // No ResolutionInfo (writer-made files): Photoshop opens these at 72 PPI, the
    // untagged-import rule (docs/resolution-units.md); type sizes read in points from it
    // (GitHub issue 272: 12 px text showed as 2.88 pt at the 300 PPI default).
    document.print_settings().horizontal_ppi = 72.0;
    document.print_settings().vertical_ppi = 72.0;
  }
  if (auto grid_guides = find_image_resource_payload(image_resources, kImageResourceGridAndGuidesInfo);
      grid_guides.has_value()) {
    if (auto parsed_grid_guides = grid_guides_from_resource(*grid_guides); parsed_grid_guides.has_value()) {
      document.grid_settings() = parsed_grid_guides->first;
      document.guides() = std::move(parsed_grid_guides->second);
    }
  }
  // Document-wide light direction for effects marked "use global light" (signed degrees).
  if (auto angle = find_image_resource_payload(image_resources, kImageResourceGlobalLightAngle);
      angle.has_value() && angle->size() >= 4U) {
    document.metadata().global_light.angle = static_cast<std::int32_t>(BigEndianReader(*angle).read_u32());
  }
  if (auto altitude = find_image_resource_payload(image_resources, kImageResourceGlobalLightAltitude);
      altitude.has_value() && altitude->size() >= 4U) {
    document.metadata().global_light.altitude = static_cast<std::int32_t>(BigEndianReader(*altitude).read_u32());
  }
  const auto layer_mask_length =
      header.large_document
          ? read_section_length_u64(reader, "layer and mask information")
          : static_cast<std::uint64_t>(read_section_length(reader, "layer and mask information"));
  bool has_merged_transparency = false;
  // Counts scanlines this file could not decode cleanly, across layers and the composite,
  // so one recovery notice covers the whole document.
  std::size_t damaged_rows = 0;
  // A placeholder composite is never the image: read the layers instead (a file with no
  // layers still gets its composite from the layered path).
  if (options.prefer_flat_composite && !composite_is_placeholder(image_resources)) {
    has_merged_transparency =
        read_merged_transparency_flag_and_skip_layer_mask(reader, layer_mask_length, header);

    auto metadata = std::move(document.metadata());
    auto color_state = std::move(document.color_state());
    auto print_settings = document.print_settings();
    auto grid_settings = document.grid_settings();
    auto guides = std::move(document.guides());
    document = read_flat_composite(reader, header, source_colors, channel_resources,
                                   has_merged_transparency, &damaged_rows, keep_depth);
    document.metadata() = std::move(metadata);
    document.color_state().embedded_icc_profile = std::move(color_state.embedded_icc_profile);
    document.color_state().ocio_view = std::move(color_state.ocio_view);
    document.print_settings() = print_settings;
    document.grid_settings() = grid_settings;
    document.guides() = std::move(guides);
    document.metadata().values["psd.version"] = header.large_document ? "PSB" : "PSD";
    document.metadata().values["psd.color_mode"] = color_mode_name(header.color_mode);
    if (auto palette = find_image_resource_payload(image_resources, kImageResourcePatchyPalette);
        palette.has_value()) {
      apply_patchy_palette_resource(document, *palette);
    }
    append_damaged_row_notice(damaged_rows, options.notices);
    if (keep_depth) {
      convert_document_depth(document, kept_depth);
    }
    return document;
  }

  if (layer_mask_length > 0) {
    auto layer_mask_payload = reader.read_bytes(static_cast<std::size_t>(layer_mask_length));
    const auto text_frames = inspect_text_frames(layer_mask_payload, header.large_document);
    BigEndianReader layer_reader(layer_mask_payload);
    auto layers = read_layers(layer_reader, document.width(), document.height(), header.color_mode,
                              header.depth, header.large_document,
                              source_colors, has_merged_transparency, options.notices, &damaged_rows, keep_depth,
                              text_frames);
    const auto add_layer = [&document](const Layer& source) {
      document.add_layer(clone_layer_with_document_ids(document, source));
    };

    // Photoshop stores layer records bottom-to-top. Older Patchy builds wrote
    // them top-to-bottom, which is detectable when a full Background record is last.
    if (records_look_like_legacy_top_to_bottom(layers, document.width(), document.height())) {
      for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
        add_layer(*it);
      }
    } else {
      for (const auto& source : layers) {
        add_layer(source);
      }
    }
    adopt_photoshop_background(document);

    // Preserve what follows the layer info: the global layer mask info and the
    // document-global tagged blocks. Dropping these orphans smart-object layers —
    // their 'PlLd'/'SoLd' blocks reference embedded sources stored in the global
    // 'lnk2' block, and Photoshop can open but no longer save a file where those
    // references dangle.
    if (layer_reader.remaining() >= 4U) {
      const auto global_mask_length = layer_reader.read_u32();
      if (global_mask_length <= layer_reader.remaining()) {
        document.metadata().raw_psd_global_layer_mask_info = layer_reader.read_bytes(global_mask_length);
      }
    }
    std::size_t global_block_index = 0;
    while (layer_reader.remaining() >= 12U) {
      const auto block_signature = read_signature(layer_reader);
      if (block_signature != std::array<char, 4>{'8', 'B', 'I', 'M'} &&
          block_signature != std::array<char, 4>{'8', 'B', '6', '4'}) {
        break;
      }
      const auto block_key = read_signature(layer_reader);
      const auto key = std::string(block_key.begin(), block_key.end());
      // Same width rule as the per-layer walk: '8B64' signature OR (PSB and the key
      // is in the documented 8-byte set). PS 2023 writes 'lnk2' as '8BIM' + u64.
      const bool wide_length = block_signature == std::array<char, 4>{'8', 'B', '6', '4'} ||
                               (header.large_document && tagged_block_length_is_u64(key));
      if (wide_length && layer_reader.remaining() < 8U) {
        break;
      }
      const auto block_length =
          wide_length ? layer_reader.read_u64() : static_cast<std::uint64_t>(layer_reader.read_u32());
      if (block_length > layer_reader.remaining()) {
        break;
      }
      auto payload = layer_reader.read_bytes(static_cast<std::size_t>(block_length));
      const auto* layer_info_key = header.depth == 16   ? "Lr16"
                                   : header.depth == 32 ? "Lr32"
                                                        : "Layr";
      if (key == layer_info_key && document.layers().empty() && payload.size() >= 2U) {
        // 16/32-bit files store their layers here instead of the (empty) standard
        // layer info section ('Layr' is the same structure for 8-bit files). The
        // layers convert to 8-bit, so the block is consumed and deliberately NOT
        // preserved: re-emitting a stale deep layer block from an 8-bit re-save
        // would mislead Photoshop.
        BigEndianReader block_reader(payload);
        auto deep_layers = read_layer_info_records(
            block_reader, document.width(), document.height(), header.color_mode, header.depth,
            header.large_document, source_colors,
            has_merged_transparency, options.notices, &damaged_rows, keep_depth, text_frames);
        // Always Photoshop's bottom-to-top order: legacy Patchy never wrote these
        // blocks, so the legacy-order heuristic used for the standard section
        // could only misfire here.
        for (const auto& source : deep_layers) {
          add_layer(source);
        }
      } else if ((key == "Mt16" && header.depth == 16) || (key == "Mt32" && header.depth == 32)) {
        // Deep merged-transparency planes have no place in the converted 8-bit
        // document; drop them rather than re-emit them from an 8-bit save.
      } else if (key.rfind("lnk", 0) == 0 || key.rfind("Lnk", 0) == 0) {
        // Smart-object source blocks parse into the store (payloads shared_ptr-held so
        // undo snapshots stop duplicating embedded files); unparseable ones stay opaque.
        SmartObjectLinkBlock link_block;
        link_block.key = key;
        link_block.long_length = wide_length;
        link_block.original_global_index = global_block_index;
        link_block.original_payload = std::make_shared<const std::vector<std::uint8_t>>(payload);
        if (auto sources = parse_linked_layer_block(payload); sources.has_value()) {
          link_block.sources = std::move(*sources);
        } else {
          link_block.opaque = true;
        }
        document.metadata().smart_objects.blocks.push_back(std::move(link_block));
      } else if (key == "FEid" || key == "FXid") {
        // Native Smart Filter caches are per placed-layer INSTANCE (SoLd
        // `placed`), not per shared embedded source (`Idnt`). Keep each record's
        // large byte ranges shared across undo snapshots and preserve opaque
        // variants verbatim.
        auto shared_payload =
            std::make_shared<const std::vector<std::uint8_t>>(std::move(payload));
        auto filter_block = parse_filter_effects_block(key, std::move(shared_payload), wide_length, global_block_index);
        filter_block.source_document_depth = header.depth;
        document.metadata().smart_filter_effects.add_block(std::move(filter_block));
      } else if (key == "Patt" || key == "Pat2" || key == "Pat3") {
        // Pattern pixel data: decode into the store so pattern overlays / bevel
        // textures can render, AND keep the raw block preserved verbatim (Patchy
        // never rewrites imported pattern blocks). Decode into a local before the
        // payload moves — the argument-evaluation-order rule.
        auto decoded = parse_patterns_block(payload, cmyk_icc);
        for (auto& resource : decoded) {
          document.metadata().patterns.adopt(resource);
        }
        document.metadata().unknown_psd_resources.push_back(
            UnknownPsdBlock{key, std::move(payload), wide_length, global_block_index});
      } else {
        if (key == "artd") {
          // Document-wide artboard settings: modeled, and the bytes kept for a verbatim write.
          if (const auto parsed = parse_document_artboard_block(payload); parsed.has_value()) {
            document.metadata().artboard_settings = parsed->settings;
          }
        }
        document.metadata().unknown_psd_resources.push_back(
            UnknownPsdBlock{key, std::move(payload), wide_length, global_block_index});
      }
      ++global_block_index;
      // Global tagged blocks are padded to 4-byte boundaries.
      const auto padding = (4U - (block_length % 4U)) % 4U;
      layer_reader.skip(std::min<std::size_t>(static_cast<std::size_t>(padding), layer_reader.remaining()));
    }
  }

  if (document.layers().empty()) {
    auto metadata = std::move(document.metadata());
    auto color_state = std::move(document.color_state());
    auto print_settings = document.print_settings();
    auto grid_settings = document.grid_settings();
    auto guides = std::move(document.guides());
    document = read_flat_composite(reader, header, source_colors, channel_resources,
                                   has_merged_transparency, &damaged_rows, keep_depth,
                                   retain_source_color && is_cmyk_color_mode(header.color_mode));
    document.metadata() = std::move(metadata);
    document.color_state().embedded_icc_profile = std::move(color_state.embedded_icc_profile);
    document.color_state().ocio_view = std::move(color_state.ocio_view);
    document.print_settings() = print_settings;
    document.grid_settings() = grid_settings;
    document.guides() = std::move(guides);
  } else {
    // The editable layer data is authoritative. Decode RGB only for the optional
    // first-paint cache; when only saved channels are needed, raw color planes and
    // encoded RLE rows are skipped without allocating a base composite.
    const auto color_channel_count = composite_color_channel_count(header.color_mode);
    const auto first_saved_channel = static_cast<std::uint16_t>(
        color_channel_count + (has_merged_transparency ? 1U : 0U));
    if (first_saved_channel > header.channels) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD merged transparency flag has no matching composite channel"));
    }
    const auto saved_channel_count = static_cast<std::size_t>(header.channels - first_saved_channel);
    if (options.retain_flat_composite) {
      try {
        auto flat_composite = read_flat_composite(reader, header, source_colors, channel_resources,
                                                  has_merged_transparency, &damaged_rows, keep_depth);
        if (!flat_composite.layers().empty() && flat_composite.layers().front().kind() == LayerKind::Pixel) {
          document.metadata().psd_flat_composite =
              std::as_const(flat_composite).layers().front().pixels();
          for (auto& channel : flat_composite.channels()) {
            document.add_channel(std::move(channel));
          }
        }
      } catch (const std::exception&) {
        document.metadata().psd_flat_composite.reset();
        if (saved_channel_count != 0U) {
          throw;
        }
      }
    } else if (saved_channel_count != 0U) {
      if (reader.remaining() < 2U) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD composite image data is missing"));
      }
      const auto compression = reader.read_u16();
      if (keep_depth) {
        const auto native = read_flat_image_channels_from(reader, header, compression, first_saved_channel,
                                                          &damaged_rows, true);
        std::vector<std::vector<std::uint8_t>> saved_channels;
        for (const auto& plane : native) {
          saved_channels.push_back(convert_channel_to_8bit(std::vector<std::uint8_t>(plane), header.depth, false));
        }
        const auto first_index = document.channels().size();
        add_saved_composite_channels(document, std::move(saved_channels), first_saved_channel, header,
                                     channel_resources);
        keep_native_saved_channels(document, first_index, native, header.depth);
      } else {
        auto saved_channels = read_flat_image_channels_from(reader, header, compression,
                                                            first_saved_channel, &damaged_rows);
        add_saved_composite_channels(document, std::move(saved_channels), first_saved_channel, header,
                                     channel_resources);
      }
    }
  }

  append_damaged_row_notice(damaged_rows, options.notices);
  finalize_smart_filter_layers(document.layers(), document.metadata().smart_filter_effects,
                               header.color_mode == kColorModeRgb && (header.depth == 8 || header.depth == 16));
  SmartObjectImportCounts smart_object_counts;
  // Layer links map onto the records as read, before compound vector folders collapse.
  if (const auto links = find_image_resource_payload(image_resources, kImageResourceLayerGroupInfo)) {
    apply_layer_link_resource(document.layers(), *links);
  }
  finalize_smart_object_layers(document.layers(), document.metadata().smart_objects, smart_object_counts);
  append_smart_object_notices(smart_object_counts, options.notices);
  // Vector shape layers rasterize here (after the pattern blocks decoded so
  // pattern fills resolve); saved/work/clipping paths parse from the preserved
  // image resources.
  // A star with an Inner radius or curved sides takes its live parameters from Patchy's own
  // resource (GitHub #820) while its path is still what they generate.
  if (const auto stars = find_image_resource_payload(image_resources, kImageResourcePatchyStarShapes)) {
    apply_star_shape_resource(document, *stars);
  }
  finalize_vector_layers(document);
  if (const auto compound = find_image_resource_payload(image_resources, kImageResourcePatchyCompoundVectors)) {
    apply_compound_vector_resource(document, *compound);
  }
  if (const auto long_shadows = find_image_resource_payload(image_resources, kImageResourcePatchyLongShadows)) {
    apply_long_shadow_resource(document, *long_shadows);
  }
  if (const auto recognized = find_image_resource_payload(image_resources, kImageResourcePatchyRecognizedText)) {
    apply_recognized_text_resource(document, *recognized);
  }
  collapse_compound_vector_groups(document);
  parse_document_path_resources(document, image_resources);
  import_text_frame_geometry(document);

  document.metadata().values["psd.version"] = header.large_document ? "PSB" : "PSD";
  document.metadata().values["psd.color_mode"] = color_mode_name(header.color_mode);
  // Ink adjustments change meaning on RGB saves. Native-color candidates get
  // the conditional preservation notice below; other imports keep the RGB warning.
  // The UI forces the Import Notes popup via "psd.ink_adjustments" in either case.
  if (ink_space != nullptr) {
    int ink_adjustments = 0;
    const std::function<void(const std::vector<Layer>&)> count_ink_adjustments =
        [&](const std::vector<Layer>& layers) {
          for (const auto& layer : layers) {
            if (const auto settings = adjustment_settings_from_layer(layer);
                settings.has_value() && adjustment_depends_on_source_color_mode(*settings)) {
              ++ink_adjustments;
            }
            count_ink_adjustments(layer.children());
          }
        };
    count_ink_adjustments(std::as_const(document).layers());
    if (ink_adjustments > 0) {
      document.metadata().values["psd.ink_adjustments"] = std::to_string(ink_adjustments);
      if (options.notices != nullptr && !retain_source_color) {
        options.notices->push_back(
            ink_space->is_gray()
                ? PATCHY_TRANSLATE_NOOP(
                      "QObject",
                      "This grayscale file has adjustment layers that act on its gray channel. Patchy shows "
                      "them that way, but it saves RGB files: in a saved file those layers are applied to RGB "
                      "and the tones will look different. Keep the original, or merge those layers before "
                      "saving.")
                : PATCHY_TRANSLATE_NOOP(
                      "QObject",
                      "This CMYK file has adjustment layers that act on its CMYK inks. Patchy shows them that "
                      "way, but it saves RGB files: in a saved file those layers are applied to RGB and the "
                      "colors will look different. Keep the original, or merge those layers before saving."));
      }
    }
  }
  if (auto palette = find_image_resource_payload(image_resources, kImageResourcePatchyPalette);
      palette.has_value()) {
    apply_patchy_palette_resource(document, *palette);
  }
  if (keep_depth) {
    // Rasters regenerated by 8-bit paths above widen to the file's depth.
    convert_document_depth(document, kept_depth);
  }
  if (retain_source_color) {
    // Not for CMYK: the file opens in CMYK Proof, whose own notes say which saves write CMYK
    // (docs/cmyk.md, "Opening").
    if (options.notices != nullptr && !is_cmyk_color_mode(header.color_mode)) {
      options.notices->push_back(PATCHY_TRANSLATE_NOOP(
          "QObject", "Patchy edits this file in RGB. Unchanged supported layers can be saved in the original "
          "color mode. Content edits or unsupported layers require RGB saving, which can change gradients and adjustments."));
    }
    auto space = std::make_shared<PsdNativeColorSpace>();
    space->mode = header.color_mode;
    space->duotone_colors = duotone_colors;
    space->depth = header.depth == 8 ? BitDepth::UInt8 : BitDepth::UInt16;
    if (const auto profile = find_image_resource_payload(image_resources, kImageResourceIccProfile)) {
      space->profile = *profile;
    }
    document.metadata().psd_native_color_space = space;
    for (auto& block : document.metadata().smart_filter_effects.blocks)
      for (auto& record : block.records) record.native_color_space = space;
    const auto seal = [&space, &document](auto& self, std::vector<Layer>& layers) -> void {
      for (auto& layer : layers) {
        self(self, layer.children());
        if (const auto& source = layer.psd_native_colors()) {
          auto colors = std::make_shared<PsdNativeLayerColors>(*source);
          colors->space = space;
          colors->content_revision = layer.content_revision();
          if (layer_is_smart_object(layer)) {
            if (const auto* placed = std::as_const(document).metadata().smart_objects.find(
                    smart_object_source_uuid(layer))) {
              colors->smart_object_source = std::make_shared<SmartObjectSource>(*placed);
            }
          }
          auto imported = std::make_shared<Layer>(layer);
          imported->set_psd_native_colors(nullptr);
          imported->children().clear();
          colors->imported = std::move(imported);
          layer.set_psd_native_colors(std::move(colors));
        }
      }
    };
    seal(seal, document.layers());
  }
  lift_file_info_resources(document, header.color_mode, header.large_document);
  return document;
}

}  // namespace

Document DocumentIo::read(std::span<const std::uint8_t> bytes, ReadOptions options) {
  try {
    return read_document(bytes, std::move(options));
  } catch (const std::bad_alloc&) {
    // Running out of memory is not damage: report it instead of a decoder's bare
    // "bad allocation" (the size checks above make this a genuinely large file).
    throw std::runtime_error(
        PATCHY_TRANSLATE_NOOP("QObject", "There is not enough memory available to open this file."));
  }
}

Document DocumentIo::read_file(const std::filesystem::path& path, ReadOptions options) {
  const auto bytes = read_file_bytes(path);
  return read(bytes, options);
}

std::vector<std::uint8_t> DocumentIo::source_icc_profile(const Document& document) {
  return find_image_resource_payload(document.metadata().raw_psd_image_resources, kImageResourceIccProfile)
      .value_or(std::vector<std::uint8_t>{});
}

namespace {

// Merged transparency or a saved alpha channel, then every document channel, at `depth`.
std::vector<std::vector<std::uint8_t>> deep_extra_planes(const Document& document,
                                                         const DeepDocumentComposite& composite, BitDepth depth) {
  std::vector<std::vector<std::uint8_t>> planes;
  if (!composite.channel_name.empty()) {
    planes.push_back(big_endian_plane(composite.alpha, 0));
  }
  for (const auto& channel : document.channels()) {
    planes.push_back(
        big_endian_plane(convert_pixel_buffer_depth(channel.pixels(), depth, SampleKind::Coverage), 0));
  }
  return planes;
}

// The color mode data of a 32-bit file: the document's own HDR toning record, else the
// one Photoshop 2026 (27.10) writes in a new 32-bit document. Photoshop refuses a 32-bit
// file whose section is empty ("Cannot open the file because the open options are
// incorrect"; COM splices of the deep fixture corpus, October 2026). Empty below 32 bits.
void write_color_mode_data(BigEndianWriter& writer, const Document& document, BitDepth depth) {
  static constexpr std::uint8_t kDefaultHdrToning[] = {
    0x68, 0x64, 0x72, 0x74, 0x00, 0x00, 0x00, 0x03, 0x3E, 0x6B, 0x85, 0x1F,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x07, 0x00, 0x4C, 0x00, 0x69,
    0x00, 0x6E, 0x00, 0x65, 0x00, 0x61, 0x00, 0x72, 0x00, 0x00, 0x00, 0x02,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x80, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x3F, 0x80, 0x00, 0x00,
    0x68, 0x64, 0x72, 0x61, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00,
    0x41, 0xA0, 0x00, 0x00, 0x41, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x3F, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00,
  };
  if (depth != BitDepth::Float32) {
    writer.write_u32(0);
    return;
  }
  const auto& kept = document.metadata().raw_psd_color_mode_data;
  if (!kept.empty()) {
    write_length_prefixed_block(writer, kept);
  } else {
    write_length_prefixed_block(writer, std::vector<std::uint8_t>(std::begin(kDefaultHdrToning),
                                                                  std::end(kDefaultHdrToning)));
  }
}

std::uint16_t header_depth(BitDepth depth) noexcept {
  return depth == BitDepth::Float32 ? 32 : depth == BitDepth::UInt16 ? 16 : 8;
}

bool native_smart_preview_unchanged(const Layer& layer, const SmartObjectStore& store) {
  const auto& source = layer.psd_native_colors();
  const auto* placed = store.find(smart_object_source_uuid(layer));
  if (!source || !source->imported || !placed || !source->smart_object_source ||
      placed->dirty || *placed != *source->smart_object_source || layer_smart_object_block_dirty(layer)) return false;
  const auto& before = source->imported->pixels();
  const auto& after = layer.pixels();
  return before.width() == after.width() && before.height() == after.height() &&
      before.format() == after.format() &&
      (before.data().data() == after.data().data() || std::ranges::equal(before.data(), after.data()));
}

// Only differences produced by editing this native adjustment's represented settings
// are allowed. Rebuild those fields on the snapshot so unrelated metadata still matches.
bool native_lab_adjustment_metadata(const Layer& layer, const Layer& imported,
                                    const PsdNativeColorSpace& space) {
  if (space.mode != kColorModeLab || layer.kind() != LayerKind::Adjustment) return false;
  const auto value = adjustment_settings_from_layer(layer);
  auto previous = adjustment_settings_from_layer(imported);
  if (!value || !previous || value->kind != previous->kind) return false;
  std::string_view key;
  if (value->kind == AdjustmentKind::Posterize) {
    key = "post";
    previous->posterize = value->posterize;
  } else if (value->kind == AdjustmentKind::Threshold) {
    key = "thrs";
    previous->threshold = value->threshold;
  } else if (value->kind == AdjustmentKind::BrightnessContrast &&
             value->brightness_contrast.use_legacy == previous->brightness_contrast.use_legacy) {
    key = value->brightness_contrast.use_legacy ? "brit" : "CgEd";
    previous->brightness_contrast = value->brightness_contrast;
  } else if (value->kind == AdjustmentKind::Levels && value->levels.black_ink == previous->levels.black_ink) {
    key = "levl";
    previous->levels = value->levels;
  } else if (value->kind == AdjustmentKind::Curves && value->curves.black_ink == CurvesAdjustment{}.black_ink &&
             value->curves.black_ink == previous->curves.black_ink) {
    key = "curv";
    previous->curves = value->curves;
  } else return false;
  if (!std::any_of(imported.unknown_psd_blocks().begin(), imported.unknown_psd_blocks().end(),
                   [key](const auto& block) { return block.key == key; })) return false;
  auto expected = imported;
  configure_adjustment_layer(expected, *previous);
  return std::as_const(expected).metadata() == layer.metadata();
}

// One layer's own record (not its children) still matches its imported native content, so
// its retained planes and native blocks are written unchanged.
bool native_layer_unchanged(const Layer& layer, const std::shared_ptr<const PsdNativeColorSpace>& space,
                            const SmartObjectStore& smart_objects) {
  const auto& source = layer.psd_native_colors();
  const bool preserved_style = std::any_of(layer.unknown_psd_blocks().begin(), layer.unknown_psd_blocks().end(),
      [](const UnknownPsdBlock& block) { return block.key == "lfx2" || block.key == "lfxs" || block.key == "lrFX" || block.key == "lmfx"; });
  if (!source || source->space != space || !source->imported ||
      layer_vector_block_dirty(layer) || layer_is_text(layer) ||
      ((!layer.layer_style().empty() || !layer.layer_style().satins.empty()) &&
       !preserved_style)) {
    return false;
  }
  const auto& imported = *source->imported;
  if (layer_is_smart_object(layer)) {
    const auto* placed = smart_objects.find(smart_object_source_uuid(layer));
    // CMYK previews can be regenerated independently of the unchanged native
    // layers. The save path validates/converts each Smart Filter cache too.
    if (space->mode == kColorModeCmyk && placed && layer.kind() == LayerKind::Pixel &&
        !layer.vector_shape() && !layer.pixels().empty() &&
        layer.pixels().format().color_mode == ColorMode::RGB &&
        layer.pixels().format().bit_depth == space->depth &&
        (layer.pixels().format().channels == 3 || layer.pixels().format().channels == 4) &&
        photoshop_lfx2_layer_style_payload(layer.layer_style()) ==
            photoshop_lfx2_layer_style_payload(imported.layer_style())) return true;
    if (layer_smart_object_block_dirty(layer) || layer.smart_filter_stack() ||
        !placed || !source->smart_object_source || placed->dirty ||
        *placed != *source->smart_object_source) return false;
  }
  if (layer.kind() != imported.kind() || layer.vector_shape() != imported.vector_shape() ||
      layer.vector_mask() != imported.vector_mask() ||
      (layer.metadata() != imported.metadata() && !native_lab_adjustment_metadata(layer, imported, *space))) return false;
  const auto& blocks = layer.unknown_psd_blocks();
  const auto& original_blocks = imported.unknown_psd_blocks();
  if (layer.kind() == LayerKind::Adjustment &&
      !std::any_of(blocks.begin(), blocks.end(), [&](const auto& block) {
        return block.key == "levl" || block.key == "curv" || block.key == "hue2" || block.key == "nvrt" ||
               block.key == "post" || block.key == "thrs" || block.key == "brit" || block.key == "blnc" ||
               block.key == "expA" || block.key == "grdm" ||
               (block.key == "mixr" && space->mode == kColorModeCmyk &&
                layer.metadata().contains(kLayerMetadataAdjustmentChannelMixerInks));
      })) return false;  // Legacy private adjustments need the RGB/native-block emitter.
  if (blocks.size() != original_blocks.size() ||
      !std::equal(blocks.begin(), blocks.end(), original_blocks.begin(), [](const auto& a, const auto& b) {
        return a.key == b.key && a.payload == b.payload && a.long_length == b.long_length;
      })) return false;
  // Mutable reads in import/UI preparation can bump revisions. Compare real
  // content before discarding source samples; no pixel work runs during repaint.
  if (source->content_revision != layer.content_revision() &&
      photoshop_lfx2_layer_style_payload(layer.layer_style()) !=
          photoshop_lfx2_layer_style_payload(imported.layer_style())) return false;
  if (layer.kind() == LayerKind::Pixel && !layer_is_vector_shape(layer)) {
    if (source->width != layer.pixels().width() || source->height != layer.pixels().height()) return false;
    const auto pixels = layer.pixels().data();
    const auto original_pixels = imported.pixels().data();
    if (layer.pixels().format() != imported.pixels().format() ||
        (pixels.data() != original_pixels.data() && !std::ranges::equal(pixels, original_pixels))) return false;
    const auto plane_size = static_cast<std::size_t>(source->width) * source->height *
                            (space->depth == BitDepth::UInt8 ? 1U : 2U);
    for (std::size_t channel = 0; channel < composite_color_channel_count(space->mode); ++channel) {
      if (source->planes[channel].size() != plane_size) return false;
    }
  }
  return true;
}

bool native_layer_colors_unchanged(const std::vector<Layer>& layers,
                                  const std::shared_ptr<const PsdNativeColorSpace>& space,
                                  const SmartObjectStore& smart_objects) {
  return std::all_of(layers.begin(), layers.end(), [&](const Layer& layer) {
    return native_layer_unchanged(layer, space, smart_objects) &&
           native_layer_colors_unchanged(layer.children(), space, smart_objects);
  });
}

bool native_color_save_eligible(const Document& document, const WriteOptions& options) {
  const auto& space = document.metadata().psd_native_color_space;
  if (!options.preserve_source_color_mode || !space || document_bit_depth(document) != space->depth ||
      !document.color_state().embedded_icc_profile.empty() ||
      !native_layer_colors_unchanged(document.layers(), space, document.metadata().smart_objects)) return false;
  const auto profile = find_image_resource_payload(document.metadata().raw_psd_image_resources,
                                                   kImageResourceIccProfile);
  return profile.value_or(std::vector<std::uint8_t>{}) == space->profile;
}

std::optional<PixelBuffer> native_color_composite(const Document& document, const PixelBuffer& rgb,
                                                 const WriteOptions& options) {
  if (!native_color_save_eligible(document, options)) return std::nullopt;
  const auto& space = document.metadata().psd_native_color_space;
  if (space->mode == kColorModeLab) {
    if (auto plates = render_native_lab_adjustments(document, Rect::from_size(document.width(), document.height()),
                                                    space->depth, nullptr, LabRenderOutput::NativeLab)) return plates;
  }
  if (space->mode == kColorModeDuotone) {
    const auto gray = render_native_duotone8(document, Rect::from_size(document.width(), document.height()),
                                             nullptr, /*display_colors=*/false);
    if (!gray) return std::nullopt;
    PixelBuffer native(gray->width(), gray->height(), PixelFormat::gray8());
    for (int y = 0; y < gray->height(); ++y)
      for (int x = 0; x < gray->width(); ++x) native.pixel(x, y)[0] = gray->pixel(x, y)[0];
    return native;
  }
  const auto color_mode = space->mode == kColorModeCmyk ? ColorMode::CMYK
                          : space->mode == kColorModeLab ? ColorMode::Lab : ColorMode::Grayscale;
  const auto& conversion_profile = !space->profile.empty() ? space->profile
      : color_mode == ColorMode::CMYK ? default_cmyk_profile()
      : color_mode == ColorMode::Grayscale ? assumed_gray_profile() : space->profile;
  return rgb_to_native_color_space(rgb, color_mode, conversion_profile);
}

// One encoded record's color channels become its retained native planes (or, for a
// regenerated Smart Object preview, its pixels converted back through the source profile).
void restore_native_layer_color_channels(EncodedLayer& encoded, std::uint16_t count, bool large_document,
                                         const SmartObjectStore& smart_objects) {
  encoded.preserve_native_color_blocks = true;
  if (encoded.kind != EncodedLayerKind::Pixel) return;
  const auto& source = *encoded.layer->psd_native_colors();
  std::erase_if(encoded.channels, [](const EncodedChannel& channel) { return channel.id <= kChannelBlack; });
  const bool vector = layer_is_vector_shape(*encoded.layer);
  std::optional<PixelBuffer> regenerated;
  if (layer_is_smart_object(*encoded.layer) && !native_smart_preview_unchanged(*encoded.layer, smart_objects)) {
    const auto& pixels = encoded.layer->pixels();
    PixelBuffer rgb(pixels.width(), pixels.height(), with_bit_depth(PixelFormat::rgb8(), source.space->depth));
    const auto bytes = source.space->depth == BitDepth::UInt8 ? 1U : 2U;
    for (int y = 0; y < pixels.height(); ++y)
      for (int x = 0; x < pixels.width(); ++x) std::copy_n(pixels.pixel(x, y), 3U * bytes, rgb.pixel(x, y));
    const auto& profile = source.space->profile.empty() ? default_cmyk_profile() : source.space->profile;
    regenerated = rgb_to_native_color_space(rgb, ColorMode::CMYK, profile);
  }
  for (std::uint16_t channel = 0; channel < count; ++channel) {
    if (regenerated) {
      encoded.channels.push_back(encode_channel_at_depth(channel, regenerated->width(), regenerated->height(),
          big_endian_plane(*regenerated, channel), source.space->depth, large_document));
      continue;
    }
    encoded.channels.push_back(vector ? EncodedChannel{channel, 0, 0, kCompressionRaw, {}}
        : encode_channel_at_depth(channel, source.width, source.height, source.planes[channel],
                                   source.space->depth, large_document));
  }
}

void restore_native_layer_colors(std::vector<EncodedLayer>& layers, std::uint16_t mode, bool large_document,
                                 const SmartObjectStore& smart_objects) {
  const auto count = composite_color_channel_count(mode);
  for (auto& encoded : layers) restore_native_layer_color_channels(encoded, count, large_document, smart_objects);
}

// CMYK Proof saves (docs/cmyk.md): an RGB-born or edited document written as a CMYK file
// with its layers. Raster pixels separate through one CMYK profile; layers of an imported
// CMYK file that are still unchanged keep their own planes and blocks.
struct CmykProofPlan {
  // What RGB separates through. Empty only for an untagged CMYK source on a machine without
  // the fallback profile (the profile-free inverse, as its preview used).
  std::vector<std::uint8_t> separation_profile;
  // Resource 1039. Empty writes none: an untagged CMYK source stays untagged.
  std::vector<std::uint8_t> embedded_profile;
  RenderingIntent intent{RenderingIntent::RelativeColorimetric};
  bool black_point_compensation{true};
  // The imported CMYK file's space while its unchanged layers can keep their planes.
  std::shared_ptr<const PsdNativeColorSpace> native_space;
  // Smart Filter caches, converted to CMYK.
  SmartFilterEffectsStore filters;
};

// What write_layered_rgb8 writes, decided once for the writer and the save predicate.
struct LayeredSaveColorPlan {
  enum class Kind { Rgb, SourceMode, CmykProof };
  Kind kind{Kind::Rgb};
  // SourceMode: the imported mode's converted Smart Filter caches.
  SmartFilterEffectsStore source_filters;
  std::optional<CmykProofPlan> cmyk;
  // CMYK Proof was asked for but the file is RGB: why (a "QObject" source string).
  const char* rgb_reason{nullptr};
};

// Kinds the Photoshop acceptance (docs/cmyk.md, "CMYK Proof PSD saves") found would change
// in a CMYK file: Photoshop evaluates them on the inks, or rebuilds them from RGB colors.
constexpr const char* kCmykProofAdjustmentReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "In a CMYK file its adjustment layers would act on the inks and change the colors.");
constexpr const char* kCmykProofBlendModeReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "In a CMYK file its layer blend modes would mix the inks and change the colors.");
constexpr const char* kCmykProofShapeReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "Patchy can save shape and fill layers only in an RGB PSD.");
constexpr const char* kCmykProofSmartFilterReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "Its Smart Filter previews cannot be converted to CMYK.");
constexpr const char* kCmykProofStyleReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "Patchy can save layer styles only in an RGB PSD.");
constexpr const char* kCmykProofBlendIfReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "Its Blend If or channel blending settings refer to RGB channels.");
constexpr const char* kCmykProofDeepReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "32-bit documents are saved in RGB.");
constexpr const char* kCmykProofChannelsReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "It has too many saved channels for a CMYK file.");
constexpr const char* kCmykProofProfileReason = PATCHY_TRANSLATE_NOOP(
    "QObject", "Its CMYK color profile cannot convert colors.");

// An RGB(A) buffer's color channels at `depth`, separated through the plan's profile: four
// PSD-convention ink planes (255 = no ink).
std::optional<PixelBuffer> separate_for_cmyk_proof(const PixelBuffer& pixels, BitDepth depth,
                                                   const CmykProofPlan& plan) {
  const auto at_depth = pixels.format().bit_depth == depth
                            ? pixels
                            : convert_pixel_buffer_depth(pixels, depth, SampleKind::Color);
  const auto channels = static_cast<std::size_t>(at_depth.format().channels);
  if (channels < 3) return std::nullopt;
  PixelBuffer rgb(at_depth.width(), at_depth.height(), with_bit_depth(PixelFormat::rgb8(), depth));
  const auto bytes = depth == BitDepth::UInt8 ? 1U : 2U;
  for (int y = 0; y < at_depth.height(); ++y) {
    const auto* in = at_depth.row(y).data();
    auto* out = rgb.row(y).data();
    for (int x = 0; x < at_depth.width(); ++x) {
      std::memcpy(out + static_cast<std::size_t>(x) * 3U * bytes,
                  in + static_cast<std::size_t>(x) * channels * bytes, 3U * bytes);
    }
  }
  return rgb_to_native_color_space(rgb, ColorMode::CMYK, plan.separation_profile, plan.intent,
                                   plan.black_point_compensation);
}

// The first layer a CMYK Proof save cannot write in CMYK, as its reason; null when all can.
const char* cmyk_proof_layer_refusal(const std::vector<Layer>& layers, const CmykProofPlan& plan,
                                     const SmartObjectStore& smart_objects) {
  for (const auto& layer : layers) {
    // Raster, text and Smart Object layers write their separated pixels, which Photoshop
    // shows as they are (text keeps its RGB EngineData colors; Photoshop accepts them).
    if (!plan.native_space || !native_layer_unchanged(layer, plan.native_space, smart_objects)) {
      if (layer.kind() == LayerKind::Adjustment) return kCmykProofAdjustmentReason;
      if (layer_is_vector_shape(layer) || layer.vector_shape() != nullptr) return kCmykProofShapeReason;
      if (layer.blend_mode() != BlendMode::Normal && layer.blend_mode() != BlendMode::PassThrough) {
        return kCmykProofBlendModeReason;
      }
      if (!layer.layer_style().empty() || !layer.layer_style().satins.empty()) return kCmykProofStyleReason;
      if (blend_if_payload_has_non_identity_or_unsupported(layer.raw_psd_blending_ranges()) ||
          layer.restricted_channels() != 0U) {
        return kCmykProofBlendIfReason;
      }
    }
    if (const auto* reason = cmyk_proof_layer_refusal(layer.children(), plan, smart_objects)) return reason;
  }
  return nullptr;
}

LayeredSaveColorPlan layered_save_color_plan(const Document& document, const WriteOptions& options) {
  LayeredSaveColorPlan result;
  const auto& source = document.metadata().psd_native_color_space;
  const auto channel_room = [&document](std::uint16_t mode) {
    // Counts a merged transparency channel whether or not the composite needs one.
    return composite_color_channel_count(mode) + document.channels().size() + 1U <= kMaximumPhotoshopChannelCount;
  };
  if (!document.layers().empty() && native_color_save_eligible(document, options) && channel_room(source->mode)) {
    result.source_filters = document.metadata().smart_filter_effects;
    bool converted_all = true;
    for (auto& block : result.source_filters.blocks) {
      for (auto& record : block.records) {
        auto converted = native_filter_effects_cache(record, source);
        if (!converted) {
          converted_all = false;
          break;
        }
        if (converted->raw_storage != record.raw_storage) block.original_payload.reset();
        record = std::move(*converted);
      }
      if (!converted_all) break;
    }
    if (converted_all) {
      result.kind = LayeredSaveColorPlan::Kind::SourceMode;
      return result;
    }
    result.source_filters = {};
  }
  const auto& working = options.cmyk_proof;
  if (!working || !working->has_profile() || !options.preserve_source_color_mode) return result;
  const auto depth = document_bit_depth(document);
  if (depth == BitDepth::Float32) {
    result.rgb_reason = kCmykProofDeepReason;
    return result;
  }
  CmykProofPlan plan;
  plan.intent = working->intent();
  plan.black_point_compensation = working->black_point_compensation();
  std::shared_ptr<const PsdNativeColorSpace> filter_space;
  if (source && source->mode == kColorModeCmyk) {
    // A CMYK file keeps its own profile (or stays untagged), so its unchanged planes and the
    // separated layers share one meaning.
    plan.embedded_profile = source->profile;
    plan.separation_profile = source->profile.empty() ? default_cmyk_profile() : source->profile;
    const auto stored = find_image_resource_payload(document.metadata().raw_psd_image_resources,
                                                    kImageResourceIccProfile);
    if (depth == source->depth && document.color_state().embedded_icc_profile.empty() &&
        stored.value_or(std::vector<std::uint8_t>{}) == source->profile) {
      plan.native_space = source;
    }
    filter_space = source;
  } else {
    plan.embedded_profile = working->profile_bytes();
    plan.separation_profile = working->profile_bytes();
    auto space = std::make_shared<PsdNativeColorSpace>();
    space->mode = kColorModeCmyk;
    space->depth = depth;
    space->profile = plan.embedded_profile;
    filter_space = std::move(space);
  }
  if (const auto* reason = cmyk_proof_layer_refusal(document.layers(), plan, document.metadata().smart_objects)) {
    result.rgb_reason = reason;
    return result;
  }
  plan.filters = document.metadata().smart_filter_effects;
  for (auto& block : plan.filters.blocks) {
    for (auto& record : block.records) {
      auto converted = native_filter_effects_cache(record, filter_space);
      // Photoshop shows a converted 8-bit cache wrongly in a 16-bit document (two plates
      // off in the acceptance run); a cache the CMYK file already had is fine.
      const bool rebuilt = converted && converted->raw_storage != record.raw_storage;
      if (!converted || (rebuilt && depth != BitDepth::UInt8)) {
        result.rgb_reason = kCmykProofSmartFilterReason;
        return result;
      }
      if (rebuilt) block.original_payload.reset();
      record = std::move(*converted);
    }
  }
  if (!channel_room(kColorModeCmyk)) {
    result.rgb_reason = kCmykProofChannelsReason;
    return result;
  }
  if (!separate_for_cmyk_proof(PixelBuffer(1, 1, with_bit_depth(PixelFormat::rgb8(), depth)), depth, plan)) {
    result.rgb_reason = kCmykProofProfileReason;
    return result;
  }
  result.kind = LayeredSaveColorPlan::Kind::CmykProof;
  result.cmyk = std::move(plan);
  return result;
}

// A CMYK Proof save's layer records: unchanged layers of the imported CMYK file restore their
// planes and native blocks; every other pixel record's RGB channels become separated inks.
void apply_cmyk_proof_layer_colors(std::vector<EncodedLayer>& layers, const CmykProofPlan& plan, BitDepth depth,
                                   bool large_document, const SmartObjectStore& smart_objects) {
  for (auto& encoded : layers) {
    if (encoded.layer != nullptr && plan.native_space &&
        native_layer_unchanged(*encoded.layer, plan.native_space, smart_objects)) {
      restore_native_layer_color_channels(encoded, 4, large_document, smart_objects);
      continue;
    }
    if (encoded.layer != nullptr && encoded.blending_ranges == &encoded.layer->raw_psd_blending_ranges()) {
      // The (identity, cmyk_proof_layer_refusal checked) ranges of an RGB record count RGB
      // channels; a record without ranges means the same in any mode.
      encoded.blending_ranges = nullptr;
    }
    if (encoded.kind != EncodedLayerKind::Pixel) continue;
    std::erase_if(encoded.channels, [](const EncodedChannel& channel) { return channel.id <= kChannelBlack; });
    if (layer_is_vector_shape(*encoded.layer)) {
      for (std::uint16_t channel = 0; channel < 4; ++channel) {
        encoded.channels.push_back(EncodedChannel{channel, 0, 0, kCompressionRaw, {}});
      }
      continue;
    }
    const auto inks = separate_for_cmyk_proof(encoded.layer->pixels(), depth, plan);
    if (!inks) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The CMYK profile could not separate a layer"));
    }
    for (std::uint16_t channel = 0; channel < 4; ++channel) {
      encoded.channels.push_back(encode_channel_at_depth(channel, inks->width(), inks->height(),
                                                         big_endian_plane(*inks, channel), depth, large_document));
    }
  }
}

}  // namespace

std::vector<std::uint8_t> DocumentIo::write_flat_rgb8(const Document& document, WriteOptions options) {
  check_write_dimensions(document, options.large_document);
  const auto depth = document_bit_depth(document);
  if (depth != BitDepth::UInt8) {
    // The flat file's composite at the document's depth; everything else is the 8-bit
    // writer's layout.
    auto composite = deep_document_alpha_composite(document, depth);
    if (!composite.has_value()) {
      composite = deep_merged_flatten_composite(document, depth);
      if (!composite->channel_name.empty()) {
        composite->channel_name = "Alpha 1";
      }
    }
    std::vector<std::span<const std::uint8_t>> unused_planes;
    std::vector<CompositeChannelInfo> channel_info;
    if (!composite->channel_name.empty()) {
      unused_planes.emplace_back(composite->alpha8);
      channel_info.push_back(CompositeChannelInfo{composite->channel_name, false, std::nullopt,
                                                  DocumentChannelDisplayInfo{}, {}});
    }
    append_document_channels_for_write(document, unused_planes, channel_info);
    check_composite_channel_limit(unused_planes.size());
    const auto extra = deep_extra_planes(document, *composite, depth);
    BigEndianWriter writer;
    write_header(writer, Header{options.large_document, static_cast<std::uint16_t>(3U + extra.size()),
                                static_cast<std::uint32_t>(document.height()),
                                static_cast<std::uint32_t>(document.width()), header_depth(depth),
                                kColorModeRgb});
    write_color_mode_data(writer, document, depth);
    write_length_prefixed_block(writer, image_resources_for_document(document, channel_info));
    if (options.large_document) {
      writer.write_u64(0);
    } else {
      writer.write_u32(0);
    }
    write_deep_image_data(writer, composite->rgb, extra, depth, options.large_document);
    return writer.bytes();
  }

  auto composite = document_alpha_composite(document);
  if (!composite.has_value()) {
    composite = merged_flatten_composite(document);
    // A flat file has no layer section to carry the spec's negative-layer-count
    // "merged transparency" flag, so its alpha exports under the saved-channel
    // convention instead; the flat reader imports "Alpha 1" as a DocumentChannel.
    if (!composite->channel_name.empty()) {
      composite->channel_name = "Alpha 1";
    }
  }

  std::vector<std::span<const std::uint8_t>> extra_channels;
  std::vector<CompositeChannelInfo> channel_info;
  if (!composite->channel_name.empty()) {
    extra_channels.emplace_back(composite->alpha);
    channel_info.push_back(CompositeChannelInfo{composite->channel_name, false, std::nullopt,
                                                DocumentChannelDisplayInfo{}, {}});
  }
  append_document_channels_for_write(document, extra_channels, channel_info);
  check_composite_channel_limit(extra_channels.size());

  BigEndianWriter writer;
  write_header(writer, Header{options.large_document,
                              static_cast<std::uint16_t>(3U + extra_channels.size()),
                              static_cast<std::uint32_t>(composite->rgb.height()),
                              static_cast<std::uint32_t>(composite->rgb.width()),
                              8,
                              kColorModeRgb});

  writer.write_u32(0);  // Color mode data section.
  write_length_prefixed_block(writer, image_resources_for_document(document, channel_info));
  if (options.large_document) {
    writer.write_u64(0);  // Layer and mask information section.
  } else {
    writer.write_u32(0);  // Layer and mask information section.
  }
  if (!extra_channels.empty()) {
    write_rgb8_image_data_with_extra_channels(writer, composite->rgb, extra_channels,
                                              options.large_document);
  } else {
    write_rgb8_image_data(writer, composite->rgb, options.large_document);
  }

  return writer.bytes();
}

void DocumentIo::write_flat_rgb8_file(const Document& document, const std::filesystem::path& path,
                                      WriteOptions options) {
  const auto bytes = write_flat_rgb8(document, options);
  write_file_bytes(path, bytes);
}

LayeredSaveColorMode DocumentIo::layered_save_color_mode(const Document& document, WriteOptions options) {
  // The decision write_layered_rgb8 makes before it writes its composite.
  if (auto prepared = prepare_compound_vector_psd(document)) {
    return layered_save_color_mode(*prepared, options);
  }
  const auto plan = layered_save_color_plan(document, options);
  switch (plan.kind) {
    case LayeredSaveColorPlan::Kind::SourceMode:
      return {document.metadata().psd_native_color_space->mode, nullptr};
    case LayeredSaveColorPlan::Kind::CmykProof:
      return {kColorModeCmyk, nullptr};
    case LayeredSaveColorPlan::Kind::Rgb:
      break;
  }
  return {kColorModeRgb, plan.rgb_reason};
}

bool DocumentIo::layered_save_keeps_source_color_mode(const Document& document, WriteOptions options) {
  return layered_save_color_mode(document, std::move(options)).mode != kColorModeRgb;
}

std::vector<std::uint8_t> DocumentIo::write_layered_rgb8(const Document& document, WriteOptions options) {
  check_write_dimensions(document, options.large_document);
  if (document_bit_depth(document) == BitDepth::Float32 && !document.metadata().smart_filter_effects.empty()) {
    // Photoshop rasterizes integer Smart Filters when converting to 32 bits.
    // Bake only those placed layers in the export copy. Original native-float
    // records and the editable stack in the live document stay intact.
    std::set<std::string> bake;
    for (const auto& block : document.metadata().smart_filter_effects.blocks) {
      for (const auto& record : block.records) {
        if (record.cache_depth != 32U && !(block.source_document_depth == 32U && block.original_payload)) {
          bake.insert(record.placed_uuid);
        }
      }
    }
    if (!bake.empty()) {
      auto writable = document;
      const auto rasterize = [&](auto&& self, std::vector<Layer>& layers) -> void {
        for (auto& layer : layers) {
          if (layer_is_smart_object(std::as_const(layer)) && bake.contains(smart_object_placed_uuid(std::as_const(layer)))) {
            strip_layer_smart_object_data(writable, layer);
          }
          if (!std::as_const(layer).children().empty()) self(self, layer.children());
        }
      };
      rasterize(rasterize, writable.layers());
      // A duplicate or missing placed id cannot be safely removed by association.
      for (const auto& block : std::as_const(writable).metadata().smart_filter_effects.blocks) {
        for (const auto& record : block.records) {
          if (bake.contains(record.placed_uuid))
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "PSD filter-effects block cannot be regenerated"));
        }
      }
      return write_layered_rgb8(writable, options);
    }
  }
  if (auto standard = standardize_aseprite_cels_for_photoshop(document)) {
    return write_layered_rgb8(*standard, options);
  }
  if (auto prepared = prepare_compound_vector_psd(document)) {
    return write_layered_rgb8(*prepared, options);
  }
  if (document.layers().empty()) {
    // The signed record count carries merged transparency. Supply one empty
    // record in the file without inventing a layer in the live document.
    auto writable = document;
    writable.add_layer(Layer(writable.allocate_layer_id(), "Layer", PixelBuffer(1, 1, PixelFormat::rgba8())));
    return write_layered_rgb8(writable, options);
  }
  std::size_t record_count = 0;
  const auto count_records = [&](auto&& self, const std::vector<Layer>& layers) -> void {
    for (const auto& layer : layers) {
      record_count += layer.kind() == LayerKind::Group ? 2U : 1U;
      // The format's signed count holds more, but Photoshop rejects 8001
      // records with a composite-only fallback. Folder boundaries count too.
      if (record_count > 8000U) {
        throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Photoshop supports at most 8000 layer records, including group boundaries"));
      }
      self(self, layer.children());
    }
  };
  count_records(count_records, document.layers());
  const auto progress_total = static_cast<int>(document.layers().size()) + 1;
  if (options.progress) {
    options.progress(0, progress_total, {});
  }

  // 16 and 32-bit documents (docs/high-bit-depth-formats.md): channels at the document's depth,
  // the layer records in the Lr16/Lr32 block, descriptor colors linear for 32 bits.
  const auto depth = document_bit_depth(document);
  const bool deep = depth != BitDepth::UInt8;
  const ScopedLinearDescriptorColors linear_colors(depth == BitDepth::Float32);
  // A deep document's composite comes from the deep compositor; `composite` then only
  // carries its narrowed alpha and channel name for the bookkeeping below.
  std::optional<DeepDocumentComposite> deep_composite;
  DocumentAlphaComposite composite;
  if (deep) {
    deep_composite = deep_merged_flatten_composite(document, depth);
    composite.alpha = deep_composite->alpha8;
    composite.channel_name = deep_composite->channel_name;
  } else {
    composite = merged_flatten_composite(document);
  }

  // The color form (docs/psd-native-color.md, docs/cmyk.md): the imported mode while its content
  // is unchanged, CMYK in CMYK Proof, RGB otherwise.
  const auto color_plan = layered_save_color_plan(document, options);
  const auto& composite_rgb = deep ? deep_composite->rgb : composite.rgb;
  std::optional<PixelBuffer> native_composite;
  if (color_plan.kind == LayeredSaveColorPlan::Kind::SourceMode) {
    native_composite = native_color_composite(document, composite_rgb, options);
  } else if (color_plan.kind == LayeredSaveColorPlan::Kind::CmykProof) {
    native_composite = separate_for_cmyk_proof(composite_rgb, depth, *color_plan.cmyk);
    if (!native_composite) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The CMYK profile could not separate the image"));
    }
  }
  // A source profile that cannot convert the composite falls back to RGB, as it always has.
  const auto source_mode = color_plan.kind == LayeredSaveColorPlan::Kind::SourceMode && native_composite;
  const auto output_mode = source_mode ? document.metadata().psd_native_color_space->mode
                           : color_plan.kind == LayeredSaveColorPlan::Kind::CmykProof ? kColorModeCmyk
                                                                                       : kColorModeRgb;
  const auto color_channels = composite_color_channel_count(output_mode);

  const bool merged_transparency_channel = composite.channel_name == "Transparency";
  std::vector<std::span<const std::uint8_t>> extra_channels;
  std::vector<CompositeChannelInfo> channel_info;
  if (!composite.channel_name.empty()) {
    DocumentChannelDisplayInfo display_info;
    if (merged_transparency_channel) {
      display_info.opacity = 1.0F;
    }
    extra_channels.emplace_back(composite.alpha);
    channel_info.push_back(CompositeChannelInfo{composite.channel_name, merged_transparency_channel, std::nullopt,
                                                display_info, {}});
  }
  append_document_channels_for_write(document, extra_channels, channel_info);
  check_composite_channel_limit(extra_channels.size(), color_channels);

  std::vector<EncodedLayer> encoded_layers;
  encoded_layers.reserve(document.layers().size());
  // Photoshop stores layer records in stack order from bottom to top. Patchy's
  // document model uses the same order, so write it directly instead of reversing.
  int progress_done = 0;
  for (const auto& layer : document.layers()) {
    if (options.progress) {
      options.progress(++progress_done, progress_total, layer.name());
    }
    append_encoded_layers(layer, encoded_layers, options.large_document,
                          Rect::from_size(document.width(), document.height()), depth);
  }
  if (options.progress) {
    options.progress(progress_total, progress_total, {});
  }
  if (source_mode) {
    restore_native_layer_colors(encoded_layers, output_mode, options.large_document,
                                document.metadata().smart_objects);
  } else if (color_plan.kind == LayeredSaveColorPlan::Kind::CmykProof) {
    apply_cmyk_proof_layer_colors(encoded_layers, *color_plan.cmyk, depth, options.large_document,
                                  document.metadata().smart_objects);
  }
  add_empty_record_channels(encoded_layers, color_channels);

  BigEndianWriter layer_info;
  // A NEGATIVE layer count is the spec's "first alpha channel contains the merged
  // transparency" flag: without it Photoshop surfaces the composite's 4th channel as
  // a phantom saved channel named "Transparency" in the Channels panel (PS's own
  // transparent-canvas files write the negative form, verified July 2026 via COM
  // channel counts). Saved document channels follow this derived plane.
  const auto layer_count = static_cast<std::int16_t>(encoded_layers.size());
  if (merged_transparency_channel && layer_count == 0) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "A layered PSD needs a layer record to identify merged transparency"));
  }
  layer_info.write_u16(static_cast<std::uint16_t>(merged_transparency_channel ? -layer_count : layer_count));
  const auto& global_blocks = document.metadata().unknown_psd_resources;
  const auto has_smart_object_sources =
      !document.metadata().smart_objects.blocks.empty() ||
      std::any_of(global_blocks.begin(), global_blocks.end(), [](const UnknownPsdBlock& block) {
        return block.key.rfind("lnk", 0) == 0 || block.key.rfind("Lnk", 0) == 0;
      });
  // Smart-object layers must carry a 'lyid' layer id or Photoshop rejects the
  // file once a Smart Filter cache is present (see write_layer_record). Fresh
  // ids continue above the largest preserved one; assignment follows record
  // order so repeated saves stay deterministic.
  auto next_layer_id = next_photoshop_layer_id(document.layers());
  // Photoshop's document-level text engine block ('Txt2') holds one text object per type layer,
  // addressed by the layer's TextIndex, and Photoshop trusts it over the layer's TySh: a layer
  // Patchy had retyped in Bahnschrift Light read back as Bahnschrift Bold, silently, through the
  // stale object its index pointed at (September 2026 COM captures). The block is rebuilt here
  // (docs/txt2.md): every regenerated type layer gets an authored object at its index, untouched
  // imported layers keep theirs, and a document without a block starts from the Photoshop 2026
  // template, so Photoshop reads every layer as native text. When the preserved block cannot be
  // parsed, a regenerated TySh falls back to an index no object has, which makes Photoshop read
  // that one layer from its TySh (its old-text path) instead of the stale object.
  const auto text_engine_payload = build_text_engine_block(encoded_layers, global_blocks);
  if (!text_engine_payload.has_value() &&
      std::any_of(global_blocks.begin(), global_blocks.end(),
                  [](const UnknownPsdBlock& block) { return block.key == "Txt2"; })) {
    std::int32_t next_text_index = kRegeneratedTextIndexBase;
    for (auto& encoded : encoded_layers) {
      if (should_write_generated_text_block(encoded)) {
        encoded.text_index_override = next_text_index++;
      }
    }
  }
  for (const auto& encoded : encoded_layers) {
    const bool needs_layer_id = has_smart_object_sources && encoded.layer != nullptr &&
                                layer_is_smart_object(*encoded.layer) &&
                                !photoshop_layer_id(*encoded.layer).has_value();
    write_layer_record(layer_info, encoded, !has_smart_object_sources, options.large_document,
                       needs_layer_id ? next_layer_id++ : 0U,
                       Rect::from_size(document.width(), document.height()), document.metadata().global_light);
  }
  for (const auto& encoded : encoded_layers) {
    for (const auto& channel : encoded.channels) {
      layer_info.write_u16(channel.compression);
      layer_info.write_bytes(channel.data);
    }
  }
  // The layer info section is rounded up to an even length; Photoshop's own PSB output
  // pads to 2 as well (verified against a PS 2026 PSB), not to 4.
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  BigEndianWriter layer_mask;
  if (deep) {
    // Deep files keep the standard layer info empty; the records follow as 'Lr16'/'Lr32'.
    if (options.large_document) {
      layer_mask.write_u64(0);
    } else {
      layer_mask.write_u32(0);
    }
  } else if (options.large_document) {
    layer_mask.write_u64(layer_info.bytes().size());
    layer_mask.write_bytes(layer_info.bytes());
  } else {
    write_length_prefixed_block(layer_mask, layer_info.bytes());
  }
  write_length_prefixed_block(layer_mask, document.metadata().raw_psd_global_layer_mask_info);
  // Re-interleave the smart-object source blocks (parsed into the store on read) with
  // the preserved unknown blocks in their original file order; authored store blocks
  // (original_global_index == SIZE_MAX) land after everything else.
  const auto emit_global_payload = [&layer_mask, &options](std::string_view key_text,
                                                           std::span<const std::uint8_t> payload,
                                                           bool long_length) {
    const auto key = block_key_from_string(key_text);
    if (!key.has_value()) {
      return;
    }
    // Global blocks 4-align outside the declared length below, so the per-layer
    // even-padding must stay off here or the alignment math shifts by one byte.
    write_additional_layer_block(layer_mask, *key, payload, options.large_document, long_length,
                                 /*pad_payload_to_even=*/false);
    // Global tagged blocks are padded to 4-byte boundaries.
    const auto padding = (4U - (payload.size() % 4U)) % 4U;
    for (std::size_t i = 0; i < padding; ++i) {
      layer_mask.write_u8(0);
    }
  };
  if (deep) {
    emit_global_payload(depth == BitDepth::Float32 ? "Lr32" : "Lr16", layer_info.bytes(), false);
  }
  {
    const auto& store = document.metadata().smart_objects;
    const auto& filter_store = source_mode ? color_plan.source_filters
                               : color_plan.kind == LayeredSaveColorPlan::Kind::CmykProof ? color_plan.cmyk->filters
                                                                                          : document.metadata().smart_filter_effects;
    // Photoshop 2026 refuses to open a file whose link block carries an element no
    // layer references ("program error"), whether Patchy or Photoshop wrote the
    // element, for embedded (lnk2) and linked (lnkE) elements alike, and drops
    // such elements itself when it saves (September 2026 probes,
    // docs/smart-objects.md). Rasterize, Delete, and Convert to Layers leave them
    // in the store (Undo needs them), so the writer leaves them out: a block with
    // an orphan regenerates from its remaining elements (each keeps its own
    // verbatim bytes), and an emptied block is not written at all. Fully
    // referenced blocks stay verbatim. Any placed layer whose source is unknown
    // (an unparsed SoLd, or a placed block that never became metadata) turns the
    // pruning off, since it might reference any element. A smart object layer with no
    // placed block writes no reference, so its source is an orphan too (GitHub #828:
    // the PDF import made such layers, and their saves would not open).
    std::set<std::string> referenced_sources;
    bool sources_fully_known = true;
    const auto collect_sources = [&](const std::vector<Layer>& layers, const auto& recurse) -> void {
      for (const auto& layer : layers) {
        const bool placed_block =
            std::any_of(layer.unknown_psd_blocks().begin(), layer.unknown_psd_blocks().end(),
                        [](const UnknownPsdBlock& block) {
                          return block.key == "SoLd" || block.key == "SoLE" || block.key == "PlLd" ||
                                 block.key == "plLd";
                        });
        if (layer_is_smart_object(layer)) {
          auto uuid = smart_object_source_uuid(layer);
          if (!placed_block) {
            // Nothing in the file will point at its source.
          } else if (uuid.empty()) {
            sources_fully_known = false;
          } else {
            referenced_sources.insert(std::move(uuid));
          }
        } else if (placed_block) {
          sources_fully_known = false;
        }
        recurse(layer.children(), recurse);
      }
    };
    collect_sources(document.layers(), collect_sources);
    std::vector<bool> link_block_written(store.blocks.size(), true);
    std::vector<std::vector<std::uint8_t>> link_payloads(store.blocks.size());
    for (std::size_t i = 0; i < store.blocks.size(); ++i) {
      const auto& block = store.blocks[i];
      const bool link_block =
          block.key == "lnk2" || block.key == "lnkD" || block.key == "lnk3" || block.key == "lnkE";
      const auto orphan = [&referenced_sources](const SmartObjectSource& source) {
        return !referenced_sources.contains(source.uuid);
      };
      if (sources_fully_known && link_block && !block.opaque &&
          std::any_of(block.sources.begin(), block.sources.end(), orphan)) {
        auto pruned = block;
        pruned.original_payload.reset();  // the element list changed; regenerate
        std::erase_if(pruned.sources, orphan);
        if (pruned.sources.empty()) {
          link_block_written[i] = false;
          continue;
        }
        link_payloads[i] = serialize_linked_layer_block(pruned);
        continue;
      }
      link_payloads[i] = serialize_linked_layer_block(block);
    }
    std::vector<std::vector<std::uint8_t>> filter_payloads(filter_store.blocks.size());
    for (std::size_t i = 0; i < filter_store.blocks.size(); ++i) {
      filter_payloads[i] = serialize_filter_effects_block(filter_store.blocks[i], depth);
    }
    enum class GlobalEmissionKind { Unknown, Link, Filter };
    struct GlobalEmission {
      std::size_t original_index;
      GlobalEmissionKind kind;
      std::size_t item_index;
    };
    std::vector<GlobalEmission> emissions;
    emissions.reserve(global_blocks.size() + store.blocks.size() + filter_store.blocks.size());
    // The insertion order below intentionally matches the old authored-block
    // behavior for SIZE_MAX entries: unknown globals, then links, then filters.
    for (std::size_t i = 0; i < global_blocks.size(); ++i) {
      emissions.push_back(
          {global_blocks[i].original_global_index, GlobalEmissionKind::Unknown, i});
    }
    for (std::size_t i = 0; i < store.blocks.size(); ++i) {
      if (link_block_written[i]) {
        emissions.push_back(
            {store.blocks[i].original_global_index, GlobalEmissionKind::Link, i});
      }
    }
    for (std::size_t i = 0; i < filter_store.blocks.size(); ++i) {
      emissions.push_back({filter_store.blocks[i].original_global_index,
                           GlobalEmissionKind::Filter, i});
    }
    std::stable_sort(emissions.begin(), emissions.end(),
                     [](const GlobalEmission& lhs, const GlobalEmission& rhs) {
                       return lhs.original_index < rhs.original_index;
                     });
    bool text_engine_emitted = false;
    const auto artboard_count = static_cast<std::int32_t>(
        std::count_if(document.layers().begin(), document.layers().end(), [](const Layer& layer) {
          return layer.kind() == LayerKind::Group && layer.artboard().has_value();
        }));
    const auto artboard_settings = document.metadata().artboard_settings.value_or(DocumentArtboardSettings{});
    bool artboard_settings_emitted = false;
    for (const auto& emission : emissions) {
      switch (emission.kind) {
        case GlobalEmissionKind::Unknown: {
          const auto& block = global_blocks[emission.item_index];
          if (block.key == "artd") {
            if (artboard_count == 0 || artboard_settings_emitted) {
              break;  // no artboards left: Photoshop documents without them have no 'artd'
            }
            const auto preserved = parse_document_artboard_block(block.payload);
            if (preserved.has_value() && preserved->count == artboard_count && preserved->settings == artboard_settings) {
              emit_global_payload(block.key, block.payload, block.long_length);
            } else {
              emit_global_payload("artd", document_artboard_block_payload(artboard_settings, artboard_count),
                                  block.long_length);
            }
            artboard_settings_emitted = true;
          } else if (block.key == "Txt2" && text_engine_payload.has_value()) {
            emit_global_payload(block.key, *text_engine_payload, block.long_length);
            text_engine_emitted = true;
          } else if (block.key == "Patt" || block.key == "Pat2" || block.key == "Pat3") {
            const auto repaired = repair_multichannel_patterns(block.payload);
            const auto& repaired_payload = repaired.has_value() ? *repaired : block.payload;
            // A placeholder an earlier save wrote gives way to the tile the document has now.
            const auto healed = replace_placeholder_patterns(repaired_payload, document.metadata().patterns);
            emit_global_payload(block.key, healed.has_value() ? *healed : repaired_payload, block.long_length);
          } else {
            emit_global_payload(block.key, block.payload, block.long_length);
          }
          break;
        }
        case GlobalEmissionKind::Link: {
          const auto& block = store.blocks[emission.item_index];
          emit_global_payload(block.key, link_payloads[emission.item_index], block.long_length);
          break;
        }
        case GlobalEmissionKind::Filter: {
          const auto& block = filter_store.blocks[emission.item_index];
          emit_global_payload(block.key, filter_payloads[emission.item_index], block.long_length);
          break;
        }
      }
    }
    if (text_engine_payload.has_value() && !text_engine_emitted) {
      // A document that never had a block (Patchy-born) gets its authored one after the others.
      emit_global_payload("Txt2", *text_engine_payload, false);
    }
    if (artboard_count > 0 && !artboard_settings_emitted) {
      emit_global_payload("artd", document_artboard_block_payload(artboard_settings, artboard_count), false);
    }
  }
  {
    // Patchy-authored pattern tiles: embed every pattern referenced by some
    // layer — its style (enabled or not, matching Photoshop) plus its vector
    // fill/stroke content — that the preserved raw pattern blocks do not
    // already cover. The raw-block id scan is the authority — a cross-document
    // adoption may claim ImportedRaw provenance this document's blocks never
    // contained. Unreferenced store entries are simply not written (orphans
    // prune at save).
    std::vector<std::string> referenced_ids;
    const auto collect_layer_ids = [&referenced_ids](const Layer& layer, const auto& recurse) -> void {
      collect_referenced_pattern_ids(layer, referenced_ids);
      for (const auto& child : layer.children()) {
        recurse(child, recurse);
      }
    };
    for (const auto& layer : document.layers()) {
      collect_layer_ids(layer, collect_layer_ids);
    }
    if (!referenced_ids.empty()) {
      std::vector<std::string> covered_ids;
      for (const auto& block : global_blocks) {
        if (block.key == "Patt" || block.key == "Pat2" || block.key == "Pat3") {
          auto ids = pattern_ids_in_block(block.payload);
          covered_ids.insert(covered_ids.end(), ids.begin(), ids.end());
        }
      }
      std::vector<PatternResource> patterns_to_write;
      for (const auto& id : referenced_ids) {
        if (std::find(covered_ids.begin(), covered_ids.end(), id) != covered_ids.end()) {
          continue;
        }
        const auto* resource = document.metadata().patterns.find(id);
        if (resource != nullptr && !pattern_tile_is_unrenderable(resource->tile)) {
          patterns_to_write.push_back(*resource);
          continue;
        }
        // No usable tile anywhere for this id (a damaged import or a poisoned
        // store entry). Photoshop hard-refuses to open a file whose pattern
        // reference resolves nowhere ("program error", July 2026 bisection),
        // so the reference must never dangle: embed a 1x1 fully transparent
        // placeholder. It renders as no paint — exactly Patchy's
        // missing-pattern render — and PatternStore::adopt treats it as
        // heal-able if the real pattern is ever re-applied.
        PatternResource placeholder;
        placeholder.id = id;
        placeholder.name = resource != nullptr && !resource->name.empty() ? resource->name : id;
        placeholder.tile = PixelBuffer(1, 1, PixelFormat::rgba8());
        placeholder.provenance = PatternProvenance::Authored;
        patterns_to_write.push_back(std::move(placeholder));
      }
      if (!patterns_to_write.empty()) {
        std::sort(patterns_to_write.begin(), patterns_to_write.end(),
                  [](const PatternResource& lhs, const PatternResource& rhs) { return lhs.id < rhs.id; });
        const auto payload = serialize_patterns_block(patterns_to_write);
        if (!payload.empty()) {
          emit_global_payload("Patt", payload, false);
        }
      }
    }
  }

  BigEndianWriter writer;
  write_header(writer, Header{options.large_document,
                              static_cast<std::uint16_t>(color_channels + extra_channels.size()),
                              static_cast<std::uint32_t>(document.height()),
                              static_cast<std::uint32_t>(document.width()),
                              header_depth(depth),
                              output_mode});
  if (output_mode == kColorModeDuotone)
    write_length_prefixed_block(writer, document.metadata().raw_psd_color_mode_data);
  else
    write_color_mode_data(writer, document, depth);
  // The thumbnail shows the composite as saved, from the RGB form (docs/file-info-save-stamp.md, "Thumbnails").
  std::optional<std::vector<std::uint8_t>> thumbnail;
  if (options.encode_thumbnail) {
    const auto pixels = thumbnail_pixels(composite_rgb, merged_transparency_channel
                                                            ? std::span<const std::uint8_t>(composite.alpha)
                                                            : std::span<const std::uint8_t>{});
    const auto jfif = pixels.empty() ? std::vector<std::uint8_t>{} : options.encode_thumbnail(pixels);
    thumbnail = jfif.empty() ? std::vector<std::uint8_t>{} : thumbnail_resource(pixels.width(), pixels.height(), jfif);
  }
  write_length_prefixed_block(writer, image_resources_for_document(document, channel_info, output_mode,
                                                                   color_plan.cmyk ? &color_plan.cmyk->embedded_profile
                                                                                   : nullptr,
                                                                   thumbnail ? &*thumbnail : nullptr,
                                                                   /*layered*/ true));
  if (options.large_document) {
    writer.write_u64(layer_mask.bytes().size());
    writer.write_bytes(layer_mask.bytes());
  } else {
    write_length_prefixed_block(writer, layer_mask.bytes());
  }
  if (deep) {
    write_deep_image_data(writer, native_composite ? *native_composite : deep_composite->rgb,
                          deep_extra_planes(document, *deep_composite, depth), depth,
                          options.large_document);
  } else if (native_composite || !extra_channels.empty()) {
    write_rgb8_image_data_with_extra_channels(writer, native_composite ? *native_composite : composite.rgb, extra_channels,
                                              options.large_document);
  } else {
    write_rgb8_image_data(writer, composite.rgb, options.large_document);
  }
  return writer.bytes();
}

bool is_native_adjustment_block_key(std::string_view key) noexcept {
  // Keep in step with the reader's native adjustment parse in read() (every key there
  // except the Brightness/Contrast descriptor CgEd, which the writer handles apart).
  static constexpr std::array<std::string_view, 16> kKeys{"levl", "curv", "hue2", "nvrt", "post", "thrs",
                                                          "brit", "blnc", "expA", "mixr", "phfl", "grdm",
                                                          "blwh", "clrL", "selc", "vibA"};
  return std::find(kKeys.begin(), kKeys.end(), key) != kKeys.end();
}

bool is_understood_layer_block_key(std::string_view key) noexcept {
  if (is_native_adjustment_block_key(key) || is_vector_content_block_key(key) || is_artboard_block_key(key)) {
    return true;
  }
  static constexpr std::array<std::string_view, 40> kKeys{
      // Photoshop 27's Clarity and Dehaze and Grain adjustments: named placeholders kept byte
      // for byte (photoshop_placeholder_adjustment_kind; GitHub issue 802).
      "clrd", "grnA",
      // Parsed into the layer model (psd_layer_records.cpp, the read loop above, render/layer_knockout.hpp).
      "luni", "iOpa", "lspf", "lclr", "lmgm", "vmgm", "infx", "clbl", "knko", "tsly", "brst", "lsct", "lsdk",
      "lfx2", "lfxs", "lmfx", "lrFX", "TySh", "tySh", "SoLd", "SoLE", "PlLd", "plLd", "vowv", "CgEd", "sn2P",
      // Patchy's own blocks (plFX/plAD written by older builds, pvcl/pvfi read-only compound markers).
      "plFX", "plAD", "pvcl", "pvfi",
      // Photoshop bookkeeping kept byte for byte: layer id, name source, layer version, metadata
      // setting, effects reference point, foreign effect id, compositor info, and the
      // Photoshop 6 pattern list ('shpa': old files carry an empty one on every record,
      // groups included; GitHub issue 768).
      "lyid", "lnsr", "lyvr", "shmd", "fxrp", "ffxi", "cinf", "shpa"};
  return std::find(kKeys.begin(), kKeys.end(), key) != kKeys.end();
}

bool is_understood_global_block_key(std::string_view key) noexcept {
  static constexpr std::array<std::string_view, 12> kKeys{"Txt2", "Patt", "Pat2", "Pat3", "FMsk", "LMsk",
                                                          "Mtrn", "Mt16", "Mt32", "Alph", "artd", "Anno"};
  return std::find(kKeys.begin(), kKeys.end(), key) != kKeys.end();
}

void DocumentIo::write_layered_rgb8_file(const Document& document, const std::filesystem::path& path,
                                         WriteOptions options) {
  const auto bytes = write_layered_rgb8(document, options);
  write_file_bytes(path, bytes);
}

}  // namespace patchy::psd
