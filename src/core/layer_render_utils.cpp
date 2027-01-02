#include "core/layer_render_utils.hpp"

#include "core/blend_math.hpp"
#include "core/layer_metadata.hpp"
#include "core/line_chunks.hpp"
#include "core/pixel_buffer.hpp"
#include "core/pixel_depth.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <list>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace patchy {

namespace {

constexpr int kExpensiveStylePadding = 96;

class VisibleAlphaBoundsCache {
public:
  [[nodiscard]] std::optional<Rect> fetch_or_compute(const Layer& layer) {
    const auto revision = layer.pixel_revision();
    {
      std::unique_lock lock(mutex_);
      while (true) {
        if (const auto found = index_.find(revision); found != index_.end()) {
          entries_.splice(entries_.begin(), entries_, found->second);
          return found->second->bounds;
        }
        if (in_flight_.insert(revision).second) {
          break;
        }
        in_flight_done_.wait(lock);
      }
    }

    std::optional<Rect> result;
    try {
      result = visible_alpha_local_bounds(layer.pixels());
    } catch (...) {
      {
        const std::lock_guard lock(mutex_);
        in_flight_.erase(revision);
      }
      in_flight_done_.notify_all();
      throw;
    }

    {
      const std::lock_guard lock(mutex_);
      in_flight_.erase(revision);
      constexpr std::size_t kMaxEntries = 4096U;
      if (entries_.size() >= kMaxEntries) {
        index_.erase(entries_.back().revision);
        entries_.pop_back();
      }
      entries_.push_front(Node{revision, result});
      index_[revision] = entries_.begin();
    }
    in_flight_done_.notify_all();
    return result;
  }

private:
  struct Node {
    std::uint64_t revision{0};
    std::optional<Rect> bounds;
  };

  std::mutex mutex_;
  std::condition_variable in_flight_done_;
  std::list<Node> entries_;
  std::unordered_map<std::uint64_t, std::list<Node>::iterator> index_;
  std::unordered_set<std::uint64_t> in_flight_;
};

VisibleAlphaBoundsCache& visible_alpha_bounds_cache() {
  static VisibleAlphaBoundsCache cache;
  return cache;
}

}  // namespace

// Three box radii whose stacked variance approximates a gaussian of `sigma`
// (the "boxes for gauss" split: m passes of the lower odd width, the rest two
// wider). sqrt/floor on doubles only, so the radii are toolchain-stable.
std::array<std::int32_t, 3> mask_feather_box_radii(double sigma) noexcept {
  constexpr double kPasses = 3.0;
  const auto ideal_width = std::sqrt(12.0 * sigma * sigma / kPasses + 1.0);
  auto lower = static_cast<std::int32_t>(std::floor(ideal_width));
  if (lower % 2 == 0) {
    --lower;
  }
  lower = std::max(lower, 1);
  const auto lower_d = static_cast<double>(lower);
  const auto narrow = (12.0 * sigma * sigma - kPasses * lower_d * lower_d - 4.0 * kPasses * lower_d - 3.0 * kPasses) /
                      (-4.0 * lower_d - 4.0);
  const auto narrow_passes = std::clamp(static_cast<std::int32_t>(std::floor(narrow + 0.5)), 0, 3);
  std::array<std::int32_t, 3> radii{};
  for (std::int32_t pass = 0; pass < 3; ++pass) {
    radii[static_cast<std::size_t>(pass)] = ((pass < narrow_passes ? lower : lower + 2) - 1) / 2;
  }
  return radii;
}

namespace {

// One edge-clamped box pass along rows (horizontal) or columns, 16-bit
// samples, integer accumulation with round-to-nearest.
void feather_box_pass(std::vector<std::uint16_t>& plane, std::vector<std::uint16_t>& scratch, std::int32_t width,
                      std::int32_t height, std::int32_t radius, bool horizontal) {
  const auto length = horizontal ? width : height;
  const auto lines = horizontal ? height : width;
  const auto step = horizontal ? std::size_t{1} : static_cast<std::size_t>(width);
  const std::int64_t window = 2 * static_cast<std::int64_t>(radius) + 1;
  for (std::int32_t line = 0; line < lines; ++line) {
    const auto base = horizontal ? static_cast<std::size_t>(line) * static_cast<std::size_t>(width)
                                 : static_cast<std::size_t>(line);
    const auto at = [&](std::int32_t index) -> std::int64_t {
      return plane[base + static_cast<std::size_t>(std::clamp(index, 0, length - 1)) * step];
    };
    std::int64_t sum = 0;
    for (std::int32_t index = -radius; index <= radius; ++index) {
      sum += at(index);
    }
    for (std::int32_t index = 0; index < length; ++index) {
      scratch[base + static_cast<std::size_t>(index) * step] =
          static_cast<std::uint16_t>((sum + window / 2) / window);
      sum += at(index + radius + 1) - at(index - radius);
    }
  }
  plane.swap(scratch);
}

}  // namespace

void mask_feather_blur(std::vector<std::uint16_t>& plane, std::int32_t width, std::int32_t height,
                       const std::array<std::int32_t, 3>& radii) {
  std::vector<std::uint16_t> scratch(plane.size());
  for (const auto radius : radii) {
    if (radius > 0) {
      feather_box_pass(plane, scratch, width, height, radius, true);
      feather_box_pass(plane, scratch, width, height, radius, false);
    }
  }
}

namespace {

std::shared_ptr<const FeatheredLayerMask> compute_feathered_layer_mask(const LayerMask& mask) {
  const auto radii = mask_feather_box_radii(mask.feather);
  const auto reach = radii[0] + radii[1] + radii[2];
  if (reach <= 0) {
    return nullptr;
  }
  // The blur needs `reach` pixels of default color around the painted plane;
  // at the canvas it clamps to the edge row/column instead, as Photoshop does.
  auto domain = outset_rect(mask.bounds, reach);
  if (!mask.feather_canvas.empty()) {
    domain = intersect_rect(domain, mask.feather_canvas);
  }
  if (domain.empty()) {
    return nullptr;
  }
  const auto width = domain.width;
  const auto height = domain.height;
  const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  std::vector<std::uint16_t> plane(count, static_cast<std::uint16_t>(mask.default_color * 257U));
  const auto inside = intersect_rect(
      domain, Rect{mask.bounds.x, mask.bounds.y, std::min(mask.bounds.width, mask.pixels.width()),
                   std::min(mask.bounds.height, mask.pixels.height())});
  const bool deep = mask.pixels.format().bit_depth != BitDepth::UInt8;
  for (std::int32_t y = inside.y; y < inside.y + inside.height; ++y) {
    auto* out = plane.data() + static_cast<std::size_t>(y - domain.y) * static_cast<std::size_t>(width) +
                static_cast<std::size_t>(inside.x - domain.x);
    if (deep) {
      for (std::int32_t x = 0; x < inside.width; ++x) {
        out[x] = static_cast<std::uint16_t>(std::lround(
            coverage_at(mask.pixels, inside.x - mask.bounds.x + x, y - mask.bounds.y) * 65535.0F));
      }
      continue;
    }
    const auto* source = mask.pixels.row(y - mask.bounds.y).data() + (inside.x - mask.bounds.x);
    for (std::int32_t x = 0; x < inside.width; ++x) {
      out[x] = static_cast<std::uint16_t>(source[x] * 257U);
    }
  }
  mask_feather_blur(plane, width, height, radii);
  auto result = std::make_shared<FeatheredLayerMask>();
  result->offset_x = domain.x - mask.bounds.x;
  result->offset_y = domain.y - mask.bounds.y;
  if (deep) {
    // A 16/32-bit mask keeps the blur's 16-bit result (docs/high-bit-depth.md).
    result->pixels = PixelBuffer(width, height, with_bit_depth(PixelFormat::gray8(), BitDepth::UInt16));
    std::memcpy(result->pixels.data().data(), plane.data(), plane.size() * sizeof(std::uint16_t));
    return result;
  }
  result->pixels = PixelBuffer(width, height, PixelFormat::gray8());
  for (std::int32_t y = 0; y < height; ++y) {
    auto* out = result->pixels.row(y).data();
    const auto* in = plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
    for (std::int32_t x = 0; x < width; ++x) {
      out[x] = static_cast<std::uint8_t>((in[x] + 128U) / 257U);
    }
  }
  return result;
}

// content_revision changes on every mask edit; the geometry fields cover the
// render-revision-only translate_linked_mask, which moves the plane against
// the clamp canvas without touching content.
struct FeatheredMaskKey {
  std::uint64_t revision{0};
  double feather{0.0};
  Rect bounds{};
  Rect canvas{};

  [[nodiscard]] bool operator==(const FeatheredMaskKey& other) const noexcept {
    const auto same_rect = [](Rect lhs, Rect rhs) {
      return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width && lhs.height == rhs.height;
    };
    return revision == other.revision && feather == other.feather && same_rect(bounds, other.bounds) &&
           same_rect(canvas, other.canvas);
  }
};

class FeatheredMaskCache {
public:
  [[nodiscard]] std::shared_ptr<const FeatheredLayerMask> fetch_or_compute(const FeatheredMaskKey& key,
                                                                          const LayerMask& mask) {
    // Per-pixel callers hit the same layer repeatedly; skip the lock for them.
    thread_local FeatheredMaskKey last_key;
    thread_local std::shared_ptr<const FeatheredLayerMask> last_value;
    if (last_value != nullptr && last_key == key) {
      return last_value;
    }
    {
      const std::lock_guard lock(mutex_);
      for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
        if (entry->key == key) {
          entries_.splice(entries_.begin(), entries_, entry);
          last_key = key;
          last_value = entries_.front().value;
          return last_value;
        }
      }
    }
    // Computed outside the lock: two threads racing on a fresh key both blur
    // and produce identical planes, so a duplicate entry is harmless.
    auto value = compute_feathered_layer_mask(mask);
    if (value == nullptr) {
      return nullptr;
    }
    const std::lock_guard lock(mutex_);
    constexpr std::size_t kMaxEntries = 32U;
    if (entries_.size() >= kMaxEntries) {
      entries_.pop_back();
    }
    entries_.push_front(Node{key, value});
    last_key = key;
    last_value = value;
    return value;
  }

private:
  struct Node {
    FeatheredMaskKey key;
    std::shared_ptr<const FeatheredLayerMask> value;
  };

  std::mutex mutex_;
  std::list<Node> entries_;
};

FeatheredMaskCache& feathered_mask_cache() {
  static FeatheredMaskCache cache;
  return cache;
}

int layer_style_falloff_radius(float size) noexcept {
  return std::max(0, static_cast<int>(std::ceil(std::max(0.0F, size))));
}

}  // namespace

std::optional<PixelBuffer> document_alpha_rgba8(const Document& document) {
  if (document.layers().size() != 1) {
    return std::nullopt;
  }
  const Layer& layer = document.layers().front();
  if (layer.kind() != LayerKind::Pixel || !layer.children().empty() || !layer_mask_is_document_alpha(layer) ||
      layer_has_enabled_vector_mask(layer)) {
    return std::nullopt;
  }
  const auto& mask = layer.mask();
  if (!mask.has_value() || mask->disabled || mask->pixels.empty() ||
      mask->pixels.format() != PixelFormat::gray8()) {
    return std::nullopt;
  }
  if (mask->density != 255 || mask->feather > 0.0) {
    // The painted plane is not what renders; let the caller flatten instead.
    return std::nullopt;
  }
  const auto width = document.width();
  const auto height = document.height();
  const PixelBuffer& source = layer.pixels();
  if (source.width() != width || source.height() != height) {
    return std::nullopt;
  }
  const auto source_format = source.format();
  if (source_format.bit_depth != BitDepth::UInt8 ||
      (source_format != PixelFormat::rgb8() && source_format != PixelFormat::rgba8())) {
    return std::nullopt;
  }

  PixelBuffer output(width, height, PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const std::uint8_t* src = source.pixel(x, y);
      std::uint8_t* dst = output.pixel(x, y);
      dst[0] = src[0];
      dst[1] = src[1];
      dst[2] = src[2];
      dst[3] = mask->default_color;
    }
  }

  const LayerMask& layer_mask = *mask;
  for (std::int32_t my = 0; my < layer_mask.pixels.height(); ++my) {
    const std::int32_t doc_y = layer_mask.bounds.y + my;
    if (doc_y < 0 || doc_y >= height) {
      continue;
    }
    for (std::int32_t mx = 0; mx < layer_mask.pixels.width(); ++mx) {
      const std::int32_t doc_x = layer_mask.bounds.x + mx;
      if (doc_x < 0 || doc_x >= width) {
        continue;
      }
      output.pixel(doc_x, doc_y)[3] = layer_mask.pixels.pixel(mx, my)[0];
    }
  }
  return output;
}

Rect outset_rect(Rect rect, int amount) noexcept {
  return Rect{rect.x - amount, rect.y - amount, rect.width + amount * 2, rect.height + amount * 2};
}

Rect clipped_mask_bounds(Rect full_bounds, Rect draw_rect, int sample_padding) noexcept {
  return intersect_rect(full_bounds, outset_rect(draw_rect, std::max(0, sample_padding)));
}

Rect layer_pixel_bounds(const Layer& layer) {
  const auto& source = layer.pixels();
  return layer.bounds().empty() ? Rect::from_size(source.width(), source.height()) : layer.bounds();
}

std::optional<Rect> visible_alpha_local_bounds(const PixelBuffer& pixels) {
  if (pixels.empty()) {
    return std::nullopt;
  }
  if (pixels.format().channels < 4) {
    return Rect::from_size(pixels.width(), pixels.height());
  }
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    // 16/32-bit layers (docs/high-bit-depth.md): any nonzero alpha. Each row is
    // read from both ends up to its first visible pixel, like the 8-bit scan
    // below, not every pixel: the Layers panel's content-zoomed thumbnail runs
    // this on the GUI thread whenever a dialog preview lands (GitHub #601).
    std::int32_t min_x = pixels.width();
    std::int32_t min_y = pixels.height();
    std::int32_t max_x = -1;
    std::int32_t max_y = -1;
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      std::int32_t first = -1;
      for (std::int32_t x = 0; x < pixels.width(); ++x) {
        if (pixel_alpha_at(pixels, x, y) > 0.0F) {
          first = x;
          break;
        }
      }
      if (first < 0) {
        continue;
      }
      auto last = first;
      for (std::int32_t x = pixels.width() - 1; x > first; --x) {
        if (pixel_alpha_at(pixels, x, y) > 0.0F) {
          last = x;
          break;
        }
      }
      min_x = std::min(min_x, first);
      max_x = std::max(max_x, last);
      min_y = std::min(min_y, y);
      max_y = y;
    }
    if (max_x < min_x || max_y < min_y) {
      return std::nullopt;
    }
    return Rect{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
  }

  const auto width = pixels.width();
  const auto height = pixels.height();
  std::int32_t min_x = width;
  std::int32_t min_y = height;
  std::int32_t max_x = -1;
  std::int32_t max_y = -1;
  const auto* bytes = pixels.data().data();
  const auto stride = pixels.stride_bytes();
  const auto channels = pixels.format().channels;
  for (std::int32_t y = 0; y < height; ++y) {
    const auto* alpha_row = bytes + static_cast<std::size_t>(y) * stride + 3U;
    std::int32_t first = -1;
    for (std::int32_t x = 0; x < width; ++x) {
      if (alpha_row[static_cast<std::size_t>(x) * channels] != 0U) {
        first = x;
        break;
      }
    }
    if (first < 0) {
      continue;
    }
    auto last = first;
    for (std::int32_t x = width - 1; x > first; --x) {
      if (alpha_row[static_cast<std::size_t>(x) * channels] != 0U) {
        last = x;
        break;
      }
    }
    min_x = std::min(min_x, first);
    min_y = std::min(min_y, y);
    max_x = std::max(max_x, last);
    max_y = y;
  }
  if (max_x < min_x || max_y < min_y) {
    return std::nullopt;
  }
  return Rect{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
}

std::optional<Rect> visible_alpha_local_bounds(const Layer& layer) {
  // This scan is reachable from painting through layer effects. Cache the local
  // result by the app-globally-unique pixel revision so moves and style edits
  // can reuse it while pixel edits and undo snapshots cannot serve stale bounds.
  // The per-revision in-flight latch prevents parallel render strips from
  // repeating a cold scan without blocking hits or scans for unrelated layers.
  return visible_alpha_bounds_cache().fetch_or_compute(layer);
}

std::optional<Rect> layer_visible_alpha_bounds(const PixelBuffer& pixels, Rect bounds) {
  const auto local_bounds = visible_alpha_local_bounds(pixels);
  if (!local_bounds.has_value()) {
    return std::nullopt;
  }
  return Rect{bounds.x + local_bounds->x, bounds.y + local_bounds->y, local_bounds->width, local_bounds->height};
}

std::optional<Rect> layer_visible_alpha_bounds(const Layer& layer, Rect bounds) {
  const auto local_bounds = visible_alpha_local_bounds(layer);
  if (!local_bounds.has_value()) {
    return std::nullopt;
  }
  return Rect{bounds.x + local_bounds->x, bounds.y + local_bounds->y, local_bounds->width, local_bounds->height};
}

std::optional<Rect> layer_visible_alpha_bounds(const Layer& layer, const PixelBuffer& pixels, Rect bounds) {
  // Bounds overrides can supply a transient pixel buffer. Only the layer's own
  // pixels are safe to look up by its pixel revision.
  if (&pixels == &layer.pixels()) {
    return layer_visible_alpha_bounds(layer, bounds);
  }
  // A shape layer's effect silhouette spans the layer's bounds by construction; the
  // bounds themselves are the answer, with no per-render scan of the plane.
  if (const auto* shape = layer.vector_shape(); shape != nullptr && &pixels == &shape->effect_matte_cache) {
    return bounds;
  }
  return layer_visible_alpha_bounds(pixels, bounds);
}

int layer_style_effect_padding(const LayerStyle& style) noexcept {
  if (!style.effects_visible || style.empty()) {
    return 0;
  }

  int padding = 0;
  constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;
  for (const auto& shadow : style.drop_shadows) {
    if (!shadow.enabled || shadow.opacity <= 0.0F) {
      continue;
    }
    const auto radians = (180.0 - static_cast<double>(shadow.angle_degrees)) * kRadiansPerDegree;
    const auto offset_x = static_cast<int>(std::lround(std::cos(radians) * shadow.distance));
    const auto offset_y = static_cast<int>(std::lround(std::sin(radians) * shadow.distance));
    padding = std::max(padding, std::abs(offset_x) + std::abs(offset_y) + layer_style_falloff_radius(shadow.size) + 2);
  }
  for (const auto& glow : style.outer_glows) {
    if (!glow.enabled || glow.opacity <= 0.0F || glow.size <= 0.0F) {
      continue;
    }
    padding = std::max(padding, layer_style_falloff_radius(glow.size) + 2);
  }
  for (const auto& satin : style.satins) {
    if (satin.enabled && satin.opacity > 0.0F && satin.size > 0.0F) {
      padding = std::max(padding, std::max(1, static_cast<int>(std::ceil(satin.size))) + 1);
    }
  }
  for (const auto& stroke : style.strokes) {
    if (stroke.enabled && stroke.opacity > 0.0F && stroke.size > 0.0F) {
      padding = std::max(padding, std::max(1, static_cast<int>(std::ceil(stroke.size))) + 1);
    }
  }
  for (const auto& bevel : style.bevels) {
    if (!bevel.enabled || bevel.size <= 0.0F ||
        (bevel.highlight_opacity <= 0.0F && bevel.shadow_opacity <= 0.0F)) {
      continue;
    }
    if (bevel.style == BevelEmbossStyleKind::OuterBevel || bevel.style == BevelEmbossStyleKind::Emboss ||
        bevel.style == BevelEmbossStyleKind::PillowEmboss) {
      padding = std::max(padding, layer_style_falloff_radius(bevel.size + bevel.soften) + 2);
    }
  }
  return padding;
}

int layer_effect_padding(const Layer& layer) noexcept {
  int padding = 0;
  if (layer.kind() == LayerKind::Group) {
    for (const auto& child : layer.children()) {
      padding = std::max(padding, layer_effect_padding(child));
    }
    // The group's OWN style pads too (rendered since July 2026); zero for
    // style-less groups, so existing documents keep their exact rects.
    return std::max(padding, layer_style_effect_padding(layer.layer_style()));
  }
  return layer_style_effect_padding(layer.layer_style());
}

int document_effect_padding(const Document& document) noexcept {
  int padding = 0;
  for (const auto& layer : document.layers()) {
    padding = std::max(padding, layer_effect_padding(layer));
  }
  return padding;
}

Rect layer_bounds_with_effects(const Layer& layer, Rect bounds) noexcept {
  const auto padding = layer_effect_padding(layer);
  return bounds.empty() || padding <= 0 ? bounds : outset_rect(bounds, padding);
}

Rect layer_render_bounds(const Layer& layer) noexcept {
  if (layer.kind() == LayerKind::Group && layer.artboard().has_value()) {
    // An artboard paints its whole rect (its background) and nothing outside it: the
    // children clip to it (docs/artboards.md).
    const auto own_padding = layer_style_effect_padding(layer.layer_style());
    const auto rect = layer.artboard()->rect;
    return rect.empty() || own_padding <= 0 ? rect : outset_rect(rect, own_padding);
  }
  if (layer.kind() == LayerKind::Group) {
    Rect bounds;
    for (const auto& child : layer.children()) {
      bounds = unite_rect(bounds, layer_render_bounds(child));
    }
    // The group's own effects (shadows/glows) extend past the children;
    // style-less groups keep their exact historical rects (padding 0).
    const auto own_padding = layer_style_effect_padding(layer.layer_style());
    return bounds.empty() || own_padding <= 0 ? bounds : outset_rect(bounds, own_padding);
  }
  return layer_bounds_with_effects(layer, layer.bounds());
}

bool group_style_renders(const Layer& layer) noexcept {
  // A group whose style should render (July 2026: group layer effects render;
  // COM-calibrated rules in docs/ps-compat.md). Style-less groups take the
  // exact historical composite paths.
  return layer.kind() == LayerKind::Group && layer.layer_style().effects_visible &&
         !layer.layer_style().empty();
}

namespace {

void collect_ancestor_group_style_info_recursive(const std::vector<Layer>& layers, int inherited_padding,
                                                 bool inherited_styled,
                                                 std::unordered_map<LayerId, AncestorGroupStyleInfo>& info) {
  for (const auto& layer : layers) {
    if (layer.kind() == LayerKind::Group) {
      const auto styled = group_style_renders(layer);
      const auto padding = inherited_padding + (styled ? layer_style_effect_padding(layer.layer_style()) : 0);
      collect_ancestor_group_style_info_recursive(layer.children(), padding, inherited_styled || styled, info);
      continue;
    }
    if (inherited_styled) {
      info.emplace(layer.id(), AncestorGroupStyleInfo{inherited_padding, true});
    }
  }
}

}  // namespace

std::unordered_map<LayerId, AncestorGroupStyleInfo> collect_ancestor_group_style_info(
    const std::vector<Layer>& layers) {
  std::unordered_map<LayerId, AncestorGroupStyleInfo> info;
  collect_ancestor_group_style_info_recursive(layers, 0, false, info);
  return info;
}

std::int32_t preview_scaled_dimension(std::int32_t value, int level) noexcept {
  for (int i = 0; i < level && value > 1; ++i) {
    value = (value + 1) / 2;
  }
  return value;
}

namespace {

// The 16 and 32-bit form of box_halve_pixel_buffer below: the same 2x2 average (alpha
// weighted for color with alpha) on typed samples, read and written through load_pixel /
// store_pixel so every depth keeps its own pixel size (docs/high-bit-depth.md, "Typed
// access only"). 32-bit color averages linear values, HDR values above 1.0 included.
[[nodiscard]] PixelBuffer box_halve_deep_pixel_buffer(const PixelBuffer& source) {
  const auto width = source.width();
  const auto height = source.height();
  const auto out_width = std::max(1, (width + 1) / 2);
  const auto out_height = std::max(1, (height + 1) / 2);
  const auto format = source.format();
  const auto pixel_bytes = bytes_per_pixel(format);
  const bool has_alpha = format.channels == 4;
  PixelBuffer output(out_width, out_height, format);
  for (std::int32_t y = 0; y < out_height; ++y) {
    const auto y0 = std::min(2 * y, height - 1);
    const auto y1 = std::min(2 * y + 1, height - 1);
    const auto row0 = source.row(y0);
    const auto row1 = source.row(y1);
    auto out_row = output.row(y);
    for (std::int32_t x = 0; x < out_width; ++x) {
      const auto x0 = static_cast<std::size_t>(std::min(2 * x, width - 1));
      const auto x1 = static_cast<std::size_t>(std::min(2 * x + 1, width - 1));
      const std::array<std::array<float, 4>, 4> samples = {
          load_pixel(format, row0.data() + x0 * pixel_bytes), load_pixel(format, row0.data() + x1 * pixel_bytes),
          load_pixel(format, row1.data() + x0 * pixel_bytes), load_pixel(format, row1.data() + x1 * pixel_bytes)};
      std::array<float, 4> out{};
      const float alpha_sum = samples[0][3] + samples[1][3] + samples[2][3] + samples[3][3];
      if (has_alpha && alpha_sum > 0.0F) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
          float weighted = 0.0F;
          for (const auto& sample : samples) {
            weighted += sample[channel] * sample[3];
          }
          out[channel] = weighted / alpha_sum;
        }
      } else {
        for (std::size_t channel = 0; channel < 3; ++channel) {
          out[channel] = (samples[0][channel] + samples[1][channel] + samples[2][channel] + samples[3][channel]) / 4.0F;
        }
      }
      out[3] = alpha_sum / 4.0F;
      store_pixel(format, out_row.data() + static_cast<std::size_t>(x) * pixel_bytes, out);
    }
  }
  return output;
}

[[nodiscard]] PixelBuffer box_halve_pixel_buffer(const PixelBuffer& source) {
  if (source.format().bit_depth != BitDepth::UInt8) {
    return box_halve_deep_pixel_buffer(source);
  }
  const auto width = source.width();
  const auto height = source.height();
  const auto out_width = std::max(1, (width + 1) / 2);
  const auto out_height = std::max(1, (height + 1) / 2);
  const auto channels = static_cast<int>(source.format().channels);
  PixelBuffer output(out_width, out_height, source.format());
  const bool has_alpha = channels == 4;
  for (std::int32_t y = 0; y < out_height; ++y) {
    const auto y0 = std::min(2 * y, height - 1);
    const auto y1 = std::min(2 * y + 1, height - 1);
    const auto row0 = source.row(y0);
    const auto row1 = source.row(y1);
    auto out_row = output.row(y);
    for (std::int32_t x = 0; x < out_width; ++x) {
      const auto x0 = std::min(2 * x, width - 1);
      const auto x1 = std::min(2 * x + 1, width - 1);
      const std::uint8_t* samples[4] = {row0.data() + static_cast<std::size_t>(x0) * channels,
                                        row0.data() + static_cast<std::size_t>(x1) * channels,
                                        row1.data() + static_cast<std::size_t>(x0) * channels,
                                        row1.data() + static_cast<std::size_t>(x1) * channels};
      auto* out = out_row.data() + static_cast<std::size_t>(x) * channels;
      if (has_alpha) {
        // Alpha-weighted color average: plain channel averaging bleeds the
        // (often black) color of fully transparent texels into edges.
        const int alpha_sum = samples[0][3] + samples[1][3] + samples[2][3] + samples[3][3];
        for (int channel = 0; channel < 3; ++channel) {
          if (alpha_sum > 0) {
            int weighted = 0;
            for (const auto* sample : samples) {
              weighted += sample[channel] * sample[3];
            }
            out[channel] = static_cast<std::uint8_t>((weighted + alpha_sum / 2) / alpha_sum);
          } else {
            out[channel] = static_cast<std::uint8_t>(
                (samples[0][channel] + samples[1][channel] + samples[2][channel] + samples[3][channel] + 2) / 4);
          }
        }
        out[3] = static_cast<std::uint8_t>((alpha_sum + 2) / 4);
      } else {
        for (int channel = 0; channel < channels; ++channel) {
          out[channel] = static_cast<std::uint8_t>(
              (samples[0][channel] + samples[1][channel] + samples[2][channel] + samples[3][channel] + 2) / 4);
        }
      }
    }
  }
  return output;
}

[[nodiscard]] std::int32_t preview_scaled_position(std::int32_t value, int level) noexcept {
  // Floor division that stays a floor for negative coordinates (layers can
  // hang off the canvas).
  const auto scale = std::int32_t{1} << level;
  return value >= 0 ? value / scale : -((-value + scale - 1) / scale);
}

[[nodiscard]] Rect preview_scaled_bounds_endpoints(Rect bounds, int level) noexcept {
  if (bounds.empty()) {
    return bounds;
  }
  const auto scale = std::int32_t{1} << level;
  const auto x0 = preview_scaled_position(bounds.x, level);
  const auto y0 = preview_scaled_position(bounds.y, level);
  const auto x1 = preview_scaled_position(bounds.x + bounds.width + scale - 1, level);
  const auto y1 = preview_scaled_position(bounds.y + bounds.height + scale - 1, level);
  return Rect{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
}

PixelBuffer cached_preview_surface(const PixelBuffer& source, int level, PreviewScaleCache* cache,
                                   LayerId id, std::size_t surface) {
  if (cache == nullptr) return downscale_pixel_buffer_by_level(source, level);
  auto& entry = cache->layers[id][surface];
  if (std::as_const(entry.source).data().data() != source.data().data() ||
      entry.source.width() != source.width() || entry.source.height() != source.height() ||
      entry.source.format() != source.format()) {
    entry.scaled = downscale_pixel_buffer_by_level(source, level);
    entry.source = source;
  }
  return entry.scaled;
}

void shrink_layer_for_preview(Layer& layer, int level, PreviewScaleCache* cache) {
  const auto& original = std::as_const(layer);
  if (layer.kind() == LayerKind::Group) {
    for (auto& child : layer.children()) {
      shrink_layer_for_preview(child, level, cache);
    }
    layer.set_bounds(preview_scaled_bounds_endpoints(layer.bounds(), level));
    if (const auto& artboard = original.artboard(); artboard.has_value()) {
      // The artboard's clip and paper live in document coordinates too.
      auto scaled = *artboard;
      scaled.rect = preview_scaled_bounds_endpoints(artboard->rect, level);
      layer.set_artboard(std::move(scaled));
    }
  } else if (!original.pixels().empty()) {
    auto buffer = cached_preview_surface(original.pixels(), level, cache, layer.id(), 0);
    const auto bounds = layer.bounds();
    const Rect scaled_bounds{preview_scaled_position(bounds.x, level), preview_scaled_position(bounds.y, level),
                             buffer.width(), buffer.height()};
    layer.set_pixels(std::move(buffer));
    layer.set_bounds(scaled_bounds);
  } else {
    layer.set_bounds(preview_scaled_bounds_endpoints(layer.bounds(), level));
  }

  if (original.mask().has_value()) {
    auto mask = *original.mask();
    if (!mask.pixels.empty()) {
      mask.pixels = cached_preview_surface(mask.pixels, level, cache, layer.id(), 1);
      mask.bounds = Rect{preview_scaled_position(mask.bounds.x, level),
                         preview_scaled_position(mask.bounds.y, level), mask.pixels.width(), mask.pixels.height()};
    } else {
      mask.bounds = preview_scaled_bounds_endpoints(mask.bounds, level);
    }
    mask.feather /= static_cast<double>(std::int32_t{1} << level);
    mask.feather_canvas = preview_scaled_bounds_endpoints(mask.feather_canvas, level);
    layer.set_mask(std::move(mask));
  }
  if (const auto* vector_mask = layer.vector_mask(); vector_mask != nullptr) {
    auto updated = *vector_mask;
    if (!updated.cache.empty()) {
      updated.cache = cached_preview_surface(updated.cache, level, cache, layer.id(), 2);
      updated.cache_bounds =
          Rect{preview_scaled_position(updated.cache_bounds.x, level),
               preview_scaled_position(updated.cache_bounds.y, level), updated.cache.width(), updated.cache.height()};
    } else {
      updated.cache_bounds = preview_scaled_bounds_endpoints(updated.cache_bounds, level);
    }
    updated.feather /= static_cast<double>(std::int32_t{1} << level);
    layer.set_vector_mask(std::move(updated));
  }

  auto& style = layer.layer_style();
  const auto scale = static_cast<float>(std::int32_t{1} << level);
  for (auto& shadow : style.drop_shadows) {
    shadow.distance /= scale;
    shadow.size /= scale;
  }
  for (auto& shadow : style.inner_shadows) {
    shadow.distance /= scale;
    shadow.size /= scale;
  }
  for (auto& glow : style.outer_glows) {
    glow.size /= scale;
  }
  for (auto& glow : style.inner_glows) {
    glow.size /= scale;
  }
  for (auto& satin : style.satins) {
    satin.distance /= scale;
    satin.size /= scale;
  }
  for (auto& stroke : style.strokes) {
    stroke.size /= scale;
  }
  for (auto& bevel : style.bevels) {
    bevel.size /= scale;
    bevel.soften /= scale;
  }
}

}  // namespace

PixelBuffer downscale_pixel_buffer_by_level(const PixelBuffer& source, int level) {
  if (source.empty() || level <= 0) {
    return source;
  }
  auto result = box_halve_pixel_buffer(source);
  for (int i = 1; i < level; ++i) {
    result = box_halve_pixel_buffer(result);
  }
  return result;
}

Document build_preview_scaled_document(const Document& document, int level, PreviewScaleCache* cache) {
  Document scaled(document);
  if (level <= 0) {
    return scaled;
  }
  if (cache != nullptr) {
    if (cache->level != level) cache->layers.clear();
    cache->level = level;
    std::erase_if(cache->layers, [&document](const auto& entry) {
      return document.find_layer(entry.first) == nullptr;
    });
    // Removed surfaces must not retain obsolete full-resolution storage.
    for (auto& [id, surfaces] : cache->layers) {
      const auto* layer = document.find_layer(id);
      if (layer->pixels().empty()) surfaces[0] = {};
      if (!layer->mask() || layer->mask()->pixels.empty()) surfaces[1] = {};
      if (!layer->vector_mask() || layer->vector_mask()->cache.empty()) surfaces[2] = {};
    }
  }
  scaled.resize_canvas(preview_scaled_dimension(document.width(), level),
                       preview_scaled_dimension(document.height(), level));
  scaled.set_preview_reduction({level, document.width(), document.height()});
  for (auto& layer : scaled.layers()) {
    shrink_layer_for_preview(layer, level, cache);
  }
  return scaled;
}

void retarget_preview_scaled_layer_bounds(Layer& scaled, const Layer& real, int level, PreviewScaleCache* cache) {
  if (level <= 0) {
    return;
  }
  // Mirror of shrink_layer_for_preview's coordinate math, sourcing positions
  // from the committed full-res layer. Recompute (not translate-by-scaled-
  // delta): a delta that is not a multiple of 2^level floors differently, and
  // only the recompute matches what a fresh build would produce.
  const auto& const_scaled = std::as_const(scaled);
  const auto real_bounds = real.bounds();
  if (scaled.kind() == LayerKind::Group || const_scaled.pixels().empty()) {
    scaled.set_bounds(preview_scaled_bounds_endpoints(real_bounds, level));
    if (const auto& artboard = real.artboard(); artboard.has_value() && scaled.kind() == LayerKind::Group) {
      auto retargeted = *artboard;
      retargeted.rect = preview_scaled_bounds_endpoints(artboard->rect, level);
      if (const_scaled.artboard() != retargeted) {
        scaled.set_artboard(std::move(retargeted));
      }
    }
  } else {
    scaled.set_bounds(Rect{preview_scaled_position(real_bounds.x, level),
                           preview_scaled_position(real_bounds.y, level), const_scaled.pixels().width(),
                           const_scaled.pixels().height()});
  }

  if (const_scaled.mask().has_value() && real.mask().has_value()) {
    auto mask = *const_scaled.mask();
    const auto& real_mask = *real.mask();
    if (!mask.pixels.empty()) {
      mask.bounds = Rect{preview_scaled_position(real_mask.bounds.x, level),
                         preview_scaled_position(real_mask.bounds.y, level), mask.pixels.width(),
                         mask.pixels.height()};
    } else {
      mask.bounds = preview_scaled_bounds_endpoints(real_mask.bounds, level);
    }
    scaled.set_mask(std::move(mask));
  }

  if (const auto* real_shape = real.vector_shape();
      real_shape != nullptr && const_scaled.vector_shape() != nullptr) {
    scaled.set_vector_shape(*real_shape);
  }
  if (const auto* real_vector_mask = real.vector_mask(); real_vector_mask != nullptr) {
    if (const auto* scaled_vector_mask = const_scaled.vector_mask(); scaled_vector_mask != nullptr) {
      // Keep the downscaled cache buffer and the already-divided feather; take
      // the translated path and recompute the cache position from full-res.
      auto updated = *real_vector_mask;
      if (cache == nullptr || cache->level != level) {
        updated.cache = scaled_vector_mask->cache;
      } else if (!real_vector_mask->cache.empty()) {
        updated.cache = cached_preview_surface(real_vector_mask->cache, level, cache, real.id(), 2);
      }
      updated.feather = scaled_vector_mask->feather;
      if (!updated.cache.empty()) {
        updated.cache_bounds = Rect{preview_scaled_position(real_vector_mask->cache_bounds.x, level),
                                    preview_scaled_position(real_vector_mask->cache_bounds.y, level),
                                    updated.cache.width(), updated.cache.height()};
      } else {
        updated.cache_bounds = preview_scaled_bounds_endpoints(real_vector_mask->cache_bounds, level);
      }
      scaled.set_vector_mask(std::move(updated));
    }
  }
}

void place_moved_layer_masks(Layer& target, const Layer& real, int level, std::int32_t dx, std::int32_t dy,
                             Rect canvas, bool raster_mask) {
  const auto& const_target = std::as_const(target);
  const auto placed_bounds = [level](Rect moved, const PixelBuffer& scaled_pixels) {
    if (level <= 0) {
      return moved;
    }
    if (scaled_pixels.empty()) {
      return preview_scaled_bounds_endpoints(moved, level);
    }
    return Rect{preview_scaled_position(moved.x, level), preview_scaled_position(moved.y, level),
                scaled_pixels.width(), scaled_pixels.height()};
  };
  if (raster_mask && real.mask().has_value() && const_target.mask().has_value() && layer_mask_linked(real)) {
    auto moved = real.mask()->bounds;
    moved.x += dx;
    moved.y += dy;
    const auto placed = placed_bounds(moved, const_target.mask()->pixels);
    const auto current = const_target.mask()->bounds;
    if (placed.x != current.x || placed.y != current.y) {
      target.translate_linked_mask(placed.x - current.x, placed.y - current.y);
    }
  }
  const auto* real_vector = real.vector_mask();
  const auto* target_vector = const_target.vector_mask();
  if (real_vector == nullptr || target_vector == nullptr || real_vector->unlinked) {
    return;
  }
  auto placed = *target_vector;
  if (vector_mask_raster_clipped(*real_vector, canvas)) {
    placed.path = real_vector->path;
    const auto scale = static_cast<double>(std::int32_t{1} << std::max(0, level));
    transform_vector_path(placed.path, {1.0 / scale, 0.0, 0.0, 1.0 / scale, dx / scale, dy / scale});
    target.set_vector_mask(std::move(placed));
    update_vector_mask_raster(target, level <= 0 ? canvas : preview_scaled_bounds_endpoints(canvas, level));
    return;
  }
  auto moved = real_vector->cache_bounds;
  moved.x += dx;
  moved.y += dy;
  placed.cache_bounds = placed_bounds(moved, placed.cache);
  if (placed.cache_bounds != target_vector->cache_bounds) {
    target.set_vector_mask_translated(std::move(placed));
  }
}

bool layer_style_preview_is_expensive(const Layer& layer, Rect document_bounds) noexcept {
  const auto padding = layer_effect_padding(layer);
  if (padding <= 0 || document_bounds.empty()) {
    return false;
  }
  if (padding >= kExpensiveStylePadding) {
    return true;
  }

  const auto clipped_bounds = intersect_rect(document_bounds, layer_render_bounds(layer));
  const auto clipped_area = static_cast<std::int64_t>(clipped_bounds.width) * clipped_bounds.height;
  const auto document_area = static_cast<std::int64_t>(document_bounds.width) * document_bounds.height;
  return document_area > 0 && clipped_area * 4 >= document_area;
}

bool layer_has_enabled_vector_mask(const Layer& layer) noexcept {
  return layer.vector_mask() != nullptr && !layer.vector_mask()->disabled;
}

bool layer_vector_mask_hides_effects(const Layer& layer) noexcept {
  return layer.layer_style().vector_mask_hides_effects && layer_has_enabled_vector_mask(layer);
}

LayerMaskParts layer_effect_source_masks(const Layer& layer) noexcept {
  return {!layer.layer_style().layer_mask_hides_effects, !layer.layer_style().vector_mask_hides_effects};
}

LayerMaskParts layer_effect_output_masks(const Layer& layer) noexcept {
  return {layer.layer_style().layer_mask_hides_effects, layer.layer_style().vector_mask_hides_effects};
}

float vector_mask_alpha_at(const Layer& layer, std::int32_t x, std::int32_t y) {
  const auto* vector_mask = layer.vector_mask();
  if (vector_mask == nullptr || vector_mask->disabled) {
    return 1.0F;
  }
  float coverage = 0.0F;
  if (!vector_mask->cache_bounds.empty() && !vector_mask->cache.empty() &&
      vector_mask->cache.format() == PixelFormat::gray8() && vector_mask->cache_bounds.contains(x, y)) {
    const auto local_x = x - vector_mask->cache_bounds.x;
    const auto local_y = y - vector_mask->cache_bounds.y;
    coverage = static_cast<float>(*vector_mask->cache.pixel(local_x, local_y)) / 255.0F;
  } else if (vector_mask->path.empty() && !vector_mask->inverted) {
    coverage = 1.0F;  // reveal-all mask with no baked cache
  }
  // Density lifts the hidden floor (Photoshop's vector mask density): at
  // density 255 the mask applies fully, at 0 it hides nothing.
  const float density = static_cast<float>(vector_mask->density) / 255.0F;
  return coverage * density + (1.0F - density);
}

float layer_mask_alpha_at(const Layer& layer, std::int32_t x, std::int32_t y) {
  return layer_mask_alpha_at(layer, x, y, LayerMaskParts{});
}

float layer_mask_alpha_at(const Layer& layer, std::int32_t x, std::int32_t y, LayerMaskParts parts) {
  const auto& mask = layer.mask();
  if (!parts.raster || !mask.has_value() || mask->disabled) {
    return parts.vector ? vector_mask_alpha_at(layer, x, y) : 1.0F;
  }
  return layer_mask_alpha_at(layer, x, y, mask->bounds, parts);
}

std::shared_ptr<const FeatheredLayerMask> feathered_layer_mask(const Layer& layer) {
  const auto& mask = layer.mask();
  if (!mask.has_value() || !(mask->feather > 0.05) || mask->pixels.empty() ||
      mask->pixels.format().channels != 1) {
    return nullptr;
  }
  return feathered_mask_cache().fetch_or_compute(
      FeatheredMaskKey{layer.content_revision(), mask->feather, mask->bounds, mask->feather_canvas}, *mask);
}

namespace {

[[nodiscard]] bool layer_mask_feather_canvas_stale(const Layer& layer, Rect canvas) {
  const auto& mask = layer.mask();
  if (!mask.has_value() || !(mask->feather > 0.0)) {
    return false;
  }
  const auto current = mask->feather_canvas;
  return current.x != canvas.x || current.y != canvas.y || current.width != canvas.width ||
         current.height != canvas.height;
}

[[nodiscard]] bool subtree_feather_canvas_stale(const Layer& layer, Rect canvas) {
  return layer_mask_feather_canvas_stale(layer, canvas) ||
         std::any_of(layer.children().begin(), layer.children().end(),
                     [canvas](const Layer& child) { return subtree_feather_canvas_stale(child, canvas); });
}

}  // namespace

void sync_layer_mask_feather_canvas(Layer& layer, Rect canvas) {
  // Const probe first: the mutable accessors bump revisions on access.
  if (!subtree_feather_canvas_stale(std::as_const(layer), canvas)) {
    return;
  }
  if (layer_mask_feather_canvas_stale(std::as_const(layer), canvas)) {
    layer.mask()->feather_canvas = canvas;
  }
  for (auto& child : layer.children()) {
    sync_layer_mask_feather_canvas(child, canvas);
  }
}

float layer_mask_alpha_at(const Layer& layer, std::int32_t x, std::int32_t y, Rect mask_bounds) {
  return layer_mask_alpha_at(layer, x, y, mask_bounds, LayerMaskParts{});
}

float layer_mask_alpha_at(const Layer& layer, std::int32_t x, std::int32_t y, Rect mask_bounds, LayerMaskParts parts) {
  // A left-out vector mask multiplies by exactly 1, so every selection of
  // parts keeps the float operation order the pinned compositor bytes need.
  const auto vector_alpha = parts.vector ? vector_mask_alpha_at(layer, x, y) : 1.0F;
  const auto& mask = layer.mask();
  if (!parts.raster || !mask.has_value() || mask->disabled) {
    return vector_alpha;
  }
  // Density lifts the hidden floor exactly like the vector mask's. The
  // default-density expression stays as it was: pinned compositor bytes depend
  // on its float operation order.
  const auto masked = [&](std::uint8_t value) {
    if (mask->density == 255) {
      return vector_alpha * static_cast<float>(value) / 255.0F;
    }
    const auto density = static_cast<float>(mask->density) / 255.0F;
    return vector_alpha * (static_cast<float>(value) / 255.0F * density + (1.0F - density));
  };
  if (mask->pixels.empty() || mask->pixels.format().channels != 1) {
    return masked(mask->default_color);
  }
  const auto feathered = feathered_layer_mask(layer);
  const auto& pixels = feathered != nullptr ? feathered->pixels : mask->pixels;
  if (feathered != nullptr) {
    mask_bounds = Rect{mask_bounds.x + feathered->offset_x, mask_bounds.y + feathered->offset_y, pixels.width(),
                       pixels.height()};
  }
  if (!mask_bounds.contains(x, y)) {
    return masked(mask->default_color);
  }

  const auto local_x = x - mask_bounds.x;
  const auto local_y = y - mask_bounds.y;
  if (local_x < 0 || local_y < 0 || local_x >= pixels.width() || local_y >= pixels.height()) {
    return masked(mask->default_color);
  }
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    // A 16/32-bit mask or its 16-bit feather (docs/high-bit-depth.md), at full precision.
    const auto coverage = coverage_at(pixels, local_x, local_y);
    if (mask->density == 255) {
      return vector_alpha * coverage;
    }
    const auto density = static_cast<float>(mask->density) / 255.0F;
    return vector_alpha * (coverage * density + (1.0F - density));
  }
  return masked(*pixels.pixel(local_x, local_y));
}

std::vector<float> layer_alpha_mask(const PixelBuffer& source, const Layer& layer, Rect bounds, Rect mask_bounds,
                                    std::int32_t sample_offset_x, std::int32_t sample_offset_y,
                                    std::optional<Rect> layer_mask_bounds) {
  if (mask_bounds.empty()) {
    return {};
  }

  const auto width = mask_bounds.width;
  const auto height = mask_bounds.height;
  std::vector<float> mask(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0.0F);
  if (source.empty()) {
    return mask;
  }
  // Effect sources: a mask whose "Hides Effects" option is on hides the
  // output instead (layer_effect_output_masks), so it does not shape them.
  const auto parts = layer_effect_source_masks(layer);

  const auto format = source.format();
  const auto source_left = bounds.x - sample_offset_x;
  const auto source_top = bounds.y - sample_offset_y;
  const auto source_right = bounds.x + source.width() - sample_offset_x;
  const auto source_bottom = bounds.y + source.height() - sample_offset_y;
  const auto draw_left = std::max(mask_bounds.x, source_left);
  const auto draw_top = std::max(mask_bounds.y, source_top);
  const auto draw_right = std::min(mask_bounds.x + mask_bounds.width, source_right);
  const auto draw_bottom = std::min(mask_bounds.y + mask_bounds.height, source_bottom);
  if (draw_left >= draw_right || draw_top >= draw_bottom) {
    return mask;
  }
  const int rows = draw_bottom - draw_top;
  const auto plane_pixels = static_cast<std::int64_t>(width) * static_cast<std::int64_t>(height);

  if (format.channels < 4) {
    for_each_mask_line_chunk(rows, plane_pixels, [&](int begin, int end) {
      for (std::int32_t y = draw_top + begin; y < draw_top + end; ++y) {
        auto* output = mask.data() + static_cast<std::size_t>(y - mask_bounds.y) * width + (draw_left - mask_bounds.x);
        for (std::int32_t x = draw_left; x < draw_right; ++x) {
          *output++ = layer_mask_bounds.has_value()
                          ? layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, *layer_mask_bounds,
                                                parts)
                          : layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, parts);
        }
      }
    });
    return mask;
  }

  if (format.bit_depth != BitDepth::UInt8) {
    // 16/32-bit sources (docs/high-bit-depth.md).
    for_each_mask_line_chunk(rows, plane_pixels, [&](int begin, int end) {
      for (std::int32_t y = draw_top + begin; y < draw_top + end; ++y) {
        const auto sy = y + sample_offset_y - bounds.y;
        auto* output = mask.data() + static_cast<std::size_t>(y - mask_bounds.y) * width + (draw_left - mask_bounds.x);
        for (std::int32_t x = draw_left; x < draw_right; ++x) {
          const auto sx = x + sample_offset_x - bounds.x;
          const auto mask_alpha =
              layer_mask_bounds.has_value()
                  ? layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, *layer_mask_bounds, parts)
                  : layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, parts);
          *output++ = pixel_alpha_at(source, sx, sy) * mask_alpha;
        }
      }
    });
    return mask;
  }
  const auto* bytes = source.data().data();
  const auto stride = source.stride_bytes();
  // Without a live mask layer_mask_alpha_at is exactly 1 for every pixel.
  const auto* raster_mask = parts.raster && layer.mask().has_value() ? &*layer.mask() : nullptr;
  const auto* vector_mask = parts.vector ? layer.vector_mask() : nullptr;
  const bool masked =
      (raster_mask != nullptr && !raster_mask->disabled) || (vector_mask != nullptr && !vector_mask->disabled);
  for_each_mask_line_chunk(rows, plane_pixels, [&](int begin, int end) {
    for (std::int32_t y = draw_top + begin; y < draw_top + end; ++y) {
      const auto sy = y + sample_offset_y - bounds.y;
      const auto* source_row = bytes + static_cast<std::size_t>(sy) * stride;
      auto* output = mask.data() + static_cast<std::size_t>(y - mask_bounds.y) * width + (draw_left - mask_bounds.x);
      if (!masked) {
        const auto first = static_cast<std::size_t>(draw_left + sample_offset_x - bounds.x);
        const auto* alpha = source_row + first * format.channels + 3;
        for (std::int32_t x = draw_left; x < draw_right; ++x, alpha += format.channels) {
          *output++ = static_cast<float>(*alpha) / 255.0F;
        }
        continue;
      }
      for (std::int32_t x = draw_left; x < draw_right; ++x) {
        const auto sx = x + sample_offset_x - bounds.x;
        const auto* pixel = source_row + static_cast<std::size_t>(sx) * format.channels;
        const auto mask_alpha =
            layer_mask_bounds.has_value()
                ? layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, *layer_mask_bounds, parts)
                : layer_mask_alpha_at(layer, x + sample_offset_x, y + sample_offset_y, parts);
        *output++ = (static_cast<float>(pixel[3]) / 255.0F) * mask_alpha;
      }
    }
  });
  return mask;
}

std::vector<float> layer_alpha_mask(const Layer& layer, Rect bounds, Rect mask_bounds, std::int32_t sample_offset_x,
                                    std::int32_t sample_offset_y, std::optional<Rect> layer_mask_bounds) {
  return layer_alpha_mask(layer.pixels(), layer, bounds, mask_bounds, sample_offset_x, sample_offset_y,
                          layer_mask_bounds);
}

}  // namespace patchy
