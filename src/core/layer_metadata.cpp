#include "core/layer_metadata.hpp"

#include "core/smart_object.hpp"
#include "core/text_warp.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

namespace patchy {

namespace {

bool has_all_flags(LayerLockFlags value, LayerLockFlags flags) {
  return flags != kLayerLockNone && (value & flags) == flags;
}

bool has_any_flags(LayerLockFlags value, LayerLockFlags flags) {
  return (value & flags) != kLayerLockNone;
}

std::int16_t read_i16_be(const std::vector<std::uint8_t>& bytes, std::size_t offset) noexcept {
  return static_cast<std::int16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8U) |
                                  static_cast<std::uint16_t>(bytes[offset + 1U]));
}

std::int32_t read_i32_be(const std::vector<std::uint8_t>& bytes, std::size_t offset) noexcept {
  return static_cast<std::int32_t>((static_cast<std::uint32_t>(bytes[offset]) << 24U) |
                                  (static_cast<std::uint32_t>(bytes[offset + 1U]) << 16U) |
                                  (static_cast<std::uint32_t>(bytes[offset + 2U]) << 8U) |
                                  static_cast<std::uint32_t>(bytes[offset + 3U]));
}

void write_i32_be(std::vector<std::uint8_t>& bytes, std::size_t offset, std::int32_t value) noexcept {
  const auto raw = static_cast<std::uint32_t>(value);
  bytes[offset] = static_cast<std::uint8_t>((raw >> 24U) & 0xffU);
  bytes[offset + 1U] = static_cast<std::uint8_t>((raw >> 16U) & 0xffU);
  bytes[offset + 2U] = static_cast<std::uint8_t>((raw >> 8U) & 0xffU);
  bytes[offset + 3U] = static_cast<std::uint8_t>(raw & 0xffU);
}

std::int32_t fixed_path_delta(std::int32_t delta, std::int32_t extent) noexcept {
  if (delta == 0 || extent <= 0) {
    return 0;
  }
  constexpr double kPathFixedScale = 16777216.0;
  const auto scaled = std::llround((static_cast<double>(delta) * kPathFixedScale) / static_cast<double>(extent));
  return static_cast<std::int32_t>(
      std::clamp(scaled, static_cast<long long>(std::numeric_limits<std::int32_t>::min()),
                 static_cast<long long>(std::numeric_limits<std::int32_t>::max())));
}

std::int32_t add_i32_saturated(std::int32_t value, std::int32_t delta) noexcept {
  const auto sum = static_cast<long long>(value) + static_cast<long long>(delta);
  return static_cast<std::int32_t>(
      std::clamp(sum, static_cast<long long>(std::numeric_limits<std::int32_t>::min()),
                 static_cast<long long>(std::numeric_limits<std::int32_t>::max())));
}

bool is_photoshop_vector_mask_block(std::string_view key) noexcept {
  return key == "vmsk" || key == "vsms";
}

void translate_vector_mask_coordinate(std::vector<std::uint8_t>& payload, std::size_t offset,
                                      std::int32_t delta) noexcept {
  if (delta == 0) {
    return;
  }
  write_i32_be(payload, offset, add_i32_saturated(read_i32_be(payload, offset), delta));
}

void translate_vector_mask_payload(std::vector<std::uint8_t>& payload, std::int32_t dx, std::int32_t dy,
                                   std::int32_t document_width, std::int32_t document_height) noexcept {
  if (payload.size() < 8U) {
    return;
  }

  const auto fixed_dx = fixed_path_delta(dx, document_width);
  const auto fixed_dy = fixed_path_delta(dy, document_height);
  if (fixed_dx == 0 && fixed_dy == 0) {
    return;
  }

  constexpr std::size_t kPathRecordSize = 26U;
  for (std::size_t record = 8U; record + kPathRecordSize <= payload.size(); record += kPathRecordSize) {
    const auto selector = read_i16_be(payload, record);
    if (selector != 1 && selector != 2 && selector != 4 && selector != 5) {
      continue;
    }

    translate_vector_mask_coordinate(payload, record + 2U, fixed_dy);
    translate_vector_mask_coordinate(payload, record + 6U, fixed_dx);
    translate_vector_mask_coordinate(payload, record + 10U, fixed_dy);
    translate_vector_mask_coordinate(payload, record + 14U, fixed_dx);
    translate_vector_mask_coordinate(payload, record + 18U, fixed_dy);
    translate_vector_mask_coordinate(payload, record + 22U, fixed_dx);
  }
}

}  // namespace

bool layer_locks_transparent_pixels(const Layer& layer) {
  return has_all_flags(layer.lock_flags(), kLayerLockTransparentPixels);
}

void set_layer_locks_transparent_pixels(Layer& layer, bool locked) {
  set_layer_lock_flag(layer, kLayerLockTransparentPixels, locked);
}

bool layer_locks_image_pixels(const Layer& layer) {
  return has_all_flags(layer.lock_flags(), kLayerLockImagePixels);
}

void set_layer_locks_image_pixels(Layer& layer, bool locked) {
  set_layer_lock_flag(layer, kLayerLockImagePixels, locked);
}

bool layer_locks_position(const Layer& layer) {
  return has_all_flags(layer.lock_flags(), kLayerLockPosition);
}

void set_layer_locks_position(Layer& layer, bool locked) {
  set_layer_lock_flag(layer, kLayerLockPosition, locked);
}

bool layer_locks_all(const Layer& layer) {
  return (layer.lock_flags() & kLayerLockAll) == kLayerLockAll;
}

void set_layer_locks_all(Layer& layer, bool locked) {
  // Lock All covers the editing locks; Prevent Auto-Nesting keeps its own state.
  set_layer_lock_flags(layer, (layer.lock_flags() & kLayerLockArtboardAutonest) | (locked ? kLayerLockAll : kLayerLockNone));
}

bool layer_prevents_auto_nesting(const Layer& layer) {
  return has_all_flags(layer.lock_flags(), kLayerLockArtboardAutonest);
}

void set_layer_prevents_auto_nesting(Layer& layer, bool prevented) {
  set_layer_lock_flag(layer, kLayerLockArtboardAutonest, prevented);
}

LayerLockFlags layer_lock_flags(const Layer& layer) {
  return layer.lock_flags();
}

void set_layer_lock_flags(Layer& layer, LayerLockFlags flags) {
  layer.set_lock_flags(flags);
}

void set_layer_lock_flag(Layer& layer, LayerLockFlags flag, bool locked) {
  auto flags = layer.lock_flags();
  if (locked) {
    flags |= flag;
  } else {
    flags &= ~flag;
  }
  set_layer_lock_flags(layer, flags);
}

bool layer_is_locked(const Layer& layer) {
  return layer_locks_all(layer);
}

void set_layer_locked(Layer& layer, bool locked) {
  set_layer_locks_all(layer, locked);
}

namespace {

struct LayerLockSearchResult {
  bool found{false};
  LayerLockFlags flags{kLayerLockNone};
  LayerLockFlags ancestor_flags{kLayerLockNone};
};

LayerLockSearchResult find_effective_lock(const std::vector<Layer>& layers, LayerId layer_id,
                                          LayerLockFlags ancestor_flags) {
  for (const auto& layer : layers) {
    const auto effective_flags = ancestor_flags | layer.lock_flags();
    if (layer.id() == layer_id) {
      return LayerLockSearchResult{true, effective_flags, ancestor_flags};
    }
    if (layer.kind() == LayerKind::Group) {
      if (auto found = find_effective_lock(layer.children(), layer_id, effective_flags); found.found) {
        return found;
      }
    }
  }
  return {};
}

}  // namespace

LayerLockFlags layer_effective_lock_flags(const std::vector<Layer>& layers, LayerId layer_id) {
  return find_effective_lock(layers, layer_id, kLayerLockNone).flags & kLayerLockAll;
}

LayerLockFlags layer_ancestor_lock_flags(const std::vector<Layer>& layers, LayerId layer_id) {
  return find_effective_lock(layers, layer_id, kLayerLockNone).ancestor_flags & kLayerLockAll;
}

bool layer_effectively_locks_transparent_pixels(const std::vector<Layer>& layers, LayerId layer_id) {
  return has_any_flags(layer_effective_lock_flags(layers, layer_id), kLayerLockTransparentPixels);
}

const Layer* background_layer(const std::vector<Layer>& layers, std::int32_t canvas_width,
                              std::int32_t canvas_height) {
  if (layers.empty()) {
    return nullptr;
  }
  const auto& bottom = layers.front();
  if (bottom.kind() != LayerKind::Pixel || layer_is_text(bottom) || layer_is_smart_object(bottom) ||
      layer_is_vector_shape(bottom) || bottom.pixels().format().channels != 3U ||
      !has_any_flags(bottom.lock_flags(), kLayerLockPosition) ||
      bottom.bounds() != Rect{0, 0, canvas_width, canvas_height}) {
    return nullptr;
  }
  return &bottom;
}

void clear_background_locks(Layer& layer) {
  set_layer_lock_flags(
      layer, layer_lock_flags(layer) & ~(kLayerLockPosition | kLayerLockTransparentPixels | kLayerLockArtboardAutonest));
}

void release_background(Layer& layer, std::string_view name) {
  clear_background_locks(layer);
  if (!name.empty()) {
    layer.set_name(std::string(name));
  }
}

void clear_background_locks_if_copy_of_background(Layer& copy, LayerId source_id, const std::vector<Layer>& layers,
                                                  std::int32_t canvas_width, std::int32_t canvas_height) {
  const auto* background = background_layer(layers, canvas_width, canvas_height);
  if (background != nullptr && background->id() == source_id) {
    clear_background_locks(copy);
  }
}

bool layer_stack_keeps_background(const std::vector<Layer>& before, const std::vector<Layer>& after,
                                  std::int32_t canvas_width, std::int32_t canvas_height) {
  const auto* background = background_layer(before, canvas_width, canvas_height);
  return background == nullptr || (!after.empty() && after.front().id() == background->id());
}

bool layer_effectively_locks_image_pixels(const std::vector<Layer>& layers, LayerId layer_id) {
  return has_any_flags(layer_effective_lock_flags(layers, layer_id), kLayerLockImagePixels);
}

bool layer_effectively_locks_position(const std::vector<Layer>& layers, LayerId layer_id) {
  return has_any_flags(layer_effective_lock_flags(layers, layer_id), kLayerLockPosition);
}

bool layer_is_effectively_locked(const std::vector<Layer>& layers, LayerId layer_id) {
  return (layer_effective_lock_flags(layers, layer_id) & kLayerLockAll) == kLayerLockAll;
}

bool layer_has_locked_ancestor(const std::vector<Layer>& layers, LayerId layer_id) {
  return layer_ancestor_lock_flags(layers, layer_id) != kLayerLockNone;
}

bool layer_mask_linked(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataMaskLinked);
  return found == layer.metadata().end() || found->second != "false";
}

void set_layer_mask_linked(Layer& layer, bool linked) {
  if (linked) {
    layer.metadata().erase(kLayerMetadataMaskLinked);
  } else {
    layer.metadata()[kLayerMetadataMaskLinked] = "false";
  }
}

bool layer_mask_is_document_alpha(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataDocumentAlpha);
  return found != layer.metadata().end() && found->second == "true";
}

void set_layer_mask_is_document_alpha(Layer& layer, bool document_alpha) {
  if (document_alpha) {
    layer.metadata()[kLayerMetadataDocumentAlpha] = "true";
  } else {
    layer.metadata().erase(kLayerMetadataDocumentAlpha);
  }
}

bool layer_group_expanded(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataGroupExpanded);
  return found == layer.metadata().end() || found->second != "false";
}

void set_layer_group_expanded(Layer& layer, bool expanded) {
  if (expanded) {
    layer.metadata()[kLayerMetadataGroupExpanded] = "true";
  } else {
    layer.metadata()[kLayerMetadataGroupExpanded] = "false";
  }
}

std::optional<bool> layer_fx_expanded(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataFxExpanded);
  if (found == layer.metadata().end()) {
    return std::nullopt;
  }
  return found->second == "true";
}

bool layer_is_text(const Layer& layer) {
  return layer.metadata().contains(kLayerMetadataText);
}

bool layer_is_recognized_text_group(const Layer& layer) {
  return layer.kind() == LayerKind::Group && layer.metadata().contains(kLayerMetadataOcrGroup);
}

std::optional<LayerAffineTransform> parse_layer_affine_transform(std::string_view text) {
  std::istringstream stream{std::string(text)};
  LayerAffineTransform transform{};
  for (auto& value : transform) {
    if (!(stream >> value) || !std::isfinite(value)) {
      return std::nullopt;
    }
  }
  return transform;
}

std::string serialize_layer_affine_transform(const LayerAffineTransform& transform) {
  std::ostringstream stream;
  // 17 significant digits round-trip every finite double, the same precision the PSD
  // reader uses for the imported copy (psd_io_internal.hpp), so Photoshop's fractional
  // anchors survive a move or a re-save without drifting.
  stream << std::setprecision(17);
  for (std::size_t i = 0; i < transform.size(); ++i) {
    if (i != 0U) {
      stream << ' ';
    }
    stream << transform[i];
  }
  return stream.str();
}

LayerAffineTransform compose_layer_affine_transform(const LayerAffineTransform& outer,
                                                    const LayerAffineTransform& inner) {
  return LayerAffineTransform{
      outer[0] * inner[0] + outer[2] * inner[1],
      outer[1] * inner[0] + outer[3] * inner[1],
      outer[0] * inner[2] + outer[2] * inner[3],
      outer[1] * inner[2] + outer[3] * inner[3],
      outer[0] * inner[4] + outer[2] * inner[5] + outer[4],
      outer[1] * inner[4] + outer[3] * inner[5] + outer[5],
  };
}

std::optional<UprightScale> upright_scale_of_linear_part(double m11, double m12, double m21, double m22) {
  const double x_length = std::sqrt(m11 * m11 + m12 * m12);
  const double y_length = std::sqrt(m21 * m21 + m22 * m22);
  const double determinant = m11 * m22 - m12 * m21;
  if (!std::isfinite(x_length) || !std::isfinite(y_length) || !std::isfinite(determinant) || !(x_length > 1e-9) ||
      !(y_length > 1e-9) || std::abs(determinant) <= 1e-9 * x_length * y_length) {
    return std::nullopt;
  }
  // About 0.006 degrees: a fifth of a pixel over 2000, and above what files store as rounding.
  constexpr double kLevel = 1e-4;
  const bool x_axis_level = std::abs(m12) <= kLevel * x_length;
  const bool y_axis_plumb = std::abs(m21) <= kLevel * y_length;
  UprightScale result;
  if (x_axis_level || y_axis_plumb) {
    // A plain skew along one axis: the other axis still shows both sizes as they were.
    result.x = m11;
    result.y = m22;
    result.turned = !x_axis_level || !y_axis_plumb || (m11 < 0.0 && m22 < 0.0);
    if (determinant > 0.0) {
      result.x = std::abs(m11);
      result.y = std::abs(m22);
    }
    return result;
  }
  // rotation * horizontal skew * size, which undoes a skew followed by a rotation exactly: the
  // x vector was only rotated, so its length is the width, and the area gives the height.
  result.turned = true;
  result.x = x_length;
  result.y = determinant / x_length;
  // A mirrored map is a flip either way round plus a rotation; take the reading with the smaller
  // rotation, and a left-right flip when both need a quarter turn.
  if (determinant < 0.0 && m11 <= 0.0) {
    result.x = -result.x;
    result.y = -result.y;
  }
  return result;
}

void translate_moved_layer_metadata(Layer& layer, std::int32_t dx, std::int32_t dy, std::int32_t document_width,
                                    std::int32_t document_height) {
  if (dx == 0 && dy == 0) {
    return;
  }

  // A pure translation must not bump content revisions: origin-relative
  // content is unchanged, and the style-mask/thumbnail caches keyed on
  // content_revision are designed to survive moves (set_bounds follows the
  // same rule). Everything below goes through the render-only-bump mutators.
  if (layer_mask_linked(layer)) {
    layer.translate_linked_mask(dx, dy);

    // The raw byte-translation of preserved vmsk/vsms payloads remains ONLY
    // for layers without a parsed model (locked/unparsed vector data); parsed
    // paths translate through the model below, and translating both would
    // double-shift.
    const bool model_owns_vector_paths =
        std::as_const(layer).vector_shape() != nullptr || std::as_const(layer).vector_mask() != nullptr;
    const auto has_vector_mask =
        std::any_of(std::as_const(layer).unknown_psd_blocks().begin(), std::as_const(layer).unknown_psd_blocks().end(),
                    [](const UnknownPsdBlock& block) { return is_photoshop_vector_mask_block(block.key); });
    if (has_vector_mask && !model_owns_vector_paths) {
      for (auto& block : layer.unknown_psd_blocks_without_content_bump()) {
        if (is_photoshop_vector_mask_block(block.key)) {
          translate_vector_mask_payload(block.payload, dx, dy, document_width, document_height);
        }
      }
    }
  }

  if (const auto* content = std::as_const(layer).vector_shape(); content != nullptr) {
    auto moved = *content;
    translate_vector_shape_content(moved, dx, dy);
    layer.set_vector_shape_translated(std::move(moved));
    mark_layer_vector_block_dirty(layer);
  }
  if (const auto* vector_mask = std::as_const(layer).vector_mask();
      vector_mask != nullptr && !vector_mask->unlinked) {
    const auto canvas = Rect::from_size(document_width, document_height);
    const bool rebake = !canvas.empty() && vector_mask_raster_clipped(*vector_mask, canvas);
    auto moved = *vector_mask;
    translate_vector_path(moved.path, dx, dy);
    moved.cache_bounds.x += dx;
    moved.cache_bounds.y += dy;
    layer.set_vector_mask_translated(std::move(moved));
    if (rebake) {
      // The shifted bake would show its old canvas edge as a cut.
      update_vector_mask_raster(layer, canvas);
    }
    mark_layer_vector_block_dirty(layer);
  }

  if (layer_is_smart_object(std::as_const(layer))) {
    // Both quads ride the move: the stored nonAffineTransform must stay in
    // step with Trnf or the SoLd writer would emit a stale perspective quad.
    for (const auto* transform_key :
         {kLayerMetadataSmartObjectTransform, kLayerMetadataSmartObjectNonAffineTransform}) {
      const auto& const_metadata = std::as_const(layer).metadata();
      const auto transform_text = const_metadata.find(transform_key);
      if (transform_text == const_metadata.end()) {
        continue;
      }
      if (auto quad = parse_smart_object_transform(transform_text->second); quad.has_value()) {
        for (std::size_t i = 0; i < quad->size(); i += 2) {
          (*quad)[i] += dx;
          (*quad)[i + 1] += dy;
        }
        layer.metadata_without_content_bump()[transform_key] = serialize_smart_object_transform(*quad);
        mark_layer_smart_object_block_dirty(layer);
      }
    }
  }

  if (const auto& stored = std::as_const(layer).metadata(); stored.contains(kLayerMetadataXcfStoredTextBox)) {
    std::istringstream stream(stored.at(kLayerMetadataXcfStoredTextBox));
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::int64_t width = 0;
    std::int64_t height = 0;
    if (stream >> x >> y >> width >> height) {
      layer.metadata_without_content_bump()[kLayerMetadataXcfStoredTextBox] =
          std::to_string(x + dx) + " " + std::to_string(y + dy) + " " + std::to_string(width) + " " +
          std::to_string(height);
    }
  }

  if (!layer_is_text(layer)) {
    return;
  }
  auto& metadata = layer.metadata_without_content_bump();
  auto found = metadata.find(kLayerMetadataTextTransform);
  if (found == metadata.end()) {
    return;
  }
  auto transform = parse_layer_affine_transform(found->second);
  if (!transform.has_value()) {
    return;
  }
  (*transform)[4] += static_cast<double>(dx);
  (*transform)[5] += static_cast<double>(dy);
  found->second = serialize_layer_affine_transform(*transform);
}

bool layer_is_photoshop_dynamic_text(const Layer& layer) {
  return layer_is_text(layer) && layer.metadata().contains(kLayerMetadataPsdTextDynamic);
}

bool layer_dynamic_text_lines_unread(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataPsdTextDynamic);
  return found != layer.metadata().end() &&
         found->second.find(" " + std::string(kPsdTextDynamicLinesUnread) + " ") != std::string::npos;
}

void clear_layer_text_metadata(Layer& layer) {
  static constexpr std::array<const char*, 37> kTextMetadataKeys = {
      kLayerMetadataTextArea,
      kLayerMetadataTextPath,
      kLayerMetadataTextPathRange,
      kLayerMetadataTextGeometryProtected,
      kLayerMetadataText,
      kLayerMetadataTextOrientation,
      kLayerMetadataTextHtml,
      kLayerMetadataTextRuns,
      kLayerMetadataTextParagraphRuns,
      kLayerMetadataTextFlow,
      kLayerMetadataTextBoxWidth,
      kLayerMetadataTextBoxHeight,
      kLayerMetadataTextFont,
      kLayerMetadataTextSize,
      kLayerMetadataTextColor,
      kLayerMetadataTextBold,
      kLayerMetadataTextItalic,
      kLayerMetadataTextAntiAlias,
      kLayerMetadataTextRasterStatus,
      kLayerMetadataTextLayoutMode,
      kLayerMetadataTextFitLines,
      kLayerMetadataTextTransform,
      kLayerMetadataTextWarp,
      kLayerMetadataPsdTextTransform,
      kLayerMetadataPsdTextBounds,
      kLayerMetadataPsdTextBoundingBox,
      kLayerMetadataPsdTextBoxBounds,
      kLayerMetadataPsdTextTailBounds,
      kLayerMetadataPsdTextIndex,
      kLayerMetadataPsdTextDynamic,
      kLayerMetadataTextLineAwareBoxPreview,
      kLayerMetadataTextFirstBaseline,
      kLayerMetadataTextBoxBaselineInset,
      kLayerMetadataTextAutoLeading,
      kLayerMetadataTextRasterTop,
      kLayerMetadataTextVerticalAnchor,
      kLayerMetadataTextVerticalPlace,
  };
  for (const auto* key : kTextMetadataKeys) {
    layer.metadata().erase(key);
  }
  layer.metadata().erase(kLayerMetadataTextSourceBlock);
  // Rasterized, it is no longer recognized TEXT a searchable PDF can write.
  layer.metadata().erase(kLayerMetadataOcrLine);
  auto& blocks = layer.unknown_psd_blocks();
  std::erase_if(blocks, [](const UnknownPsdBlock& block) {
    return block.key == "TySh" || block.key == "tySh";
  });
}

bool layer_has_stored_xcf_text(const Layer& layer) {
  return layer.metadata().contains(kLayerMetadataXcfStoredTextBox);
}

std::optional<Rect> take_stored_xcf_text(Layer& layer) {
  const auto& stored = std::as_const(layer).metadata();
  const auto box = stored.find(kLayerMetadataXcfStoredTextBox);
  if (box == stored.end()) {
    return std::nullopt;
  }
  std::istringstream stream(box->second);
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t width = 0;
  std::int64_t height = 0;
  constexpr std::int64_t kLimit = std::numeric_limits<std::int32_t>::max() / 2;
  if (!(stream >> x >> y >> width >> height) || width <= 0 || height <= 0 || std::abs(x) > kLimit ||
      std::abs(y) > kLimit || width > kLimit || height > kLimit) {
    return std::nullopt;
  }
  const std::string_view prefix(kLayerMetadataXcfStoredTextPrefix);
  std::vector<std::pair<std::string, std::string>> keys;
  for (auto it = stored.lower_bound(std::string(prefix)); it != stored.end() && it->first.starts_with(prefix); ++it) {
    keys.emplace_back(it->first.substr(prefix.size()), it->second);
  }
  if (std::none_of(keys.begin(), keys.end(), [](const auto& entry) { return entry.first == kLayerMetadataText; })) {
    return std::nullopt;
  }
  clear_layer_text_metadata(layer);
  auto& metadata = layer.metadata();
  std::erase_if(metadata, [prefix](const auto& entry) { return entry.first.starts_with(prefix); });
  metadata.erase(kLayerMetadataXcfStoredTextBox);
  for (auto& [key, value] : keys) {
    metadata[key] = std::move(value);
  }
  return Rect{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), static_cast<std::int32_t>(width),
              static_cast<std::int32_t>(height)};
}

void clear_stored_xcf_text(Layer& layer) {
  if (!layer_has_stored_xcf_text(layer)) {
    return;
  }
  const std::string_view prefix(kLayerMetadataXcfStoredTextPrefix);
  auto& metadata = layer.metadata_without_content_bump();
  std::erase_if(metadata, [prefix](const auto& entry) { return entry.first.starts_with(prefix); });
  metadata.erase(kLayerMetadataXcfStoredTextBox);
}

}  // namespace patchy
