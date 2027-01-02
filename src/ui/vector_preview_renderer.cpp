#include "core/vector_compound.hpp"
#include "ui/vector_preview_renderer.hpp"

#include "core/artboard.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pattern_sampler.hpp"
#include "core/smart_object.hpp"
#include "core/vector_raster.hpp"
#include "render/raster_view_context.hpp"
#include "render/layer_render_facade.hpp"
#include "render/light_render.hpp"
#include "ui/image_document_io.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace patchy::ui {
namespace {

constexpr double kCoordinateLimit = 1'000'000.0;

bool safe_number(double value) { return std::isfinite(value) && std::abs(value) <= kCoordinateLimit; }

double stroke_padding(const VectorStroke& stroke) {
  return stroke.enabled ? stroke.width * (stroke.join == VectorStrokeJoin::Miter
      ? std::max(2.0, stroke.miter_limit) : 2.0) : 0.0;
}

void check_path(const VectorPath& path, double padding = 0.0) {
  if (!safe_number(padding) || padding < 0.0) { throw VectorPreviewFallback::Coordinates; }
  for (const auto& subpath : path.subpaths) {
    for (const auto& a : subpath.anchors) {
      for (const double value : {a.anchor_x, a.anchor_y, a.in_x, a.in_y, a.out_x, a.out_y}) {
        if (!safe_number(value) || std::abs(value) + padding > kCoordinateLimit) {
          throw VectorPreviewFallback::Coordinates;
        }
      }
    }
  }
}

Layer copy_render_properties(const Layer& source) {
  Layer layer(source.id(), {}, source.kind());
  if (source.kind() == LayerKind::Pixel) { layer.set_pixels(source.pixels()); }
  layer.set_bounds(source.bounds());
  layer.set_visible(source.visible());
  layer.set_clipped(source.clipped());
  layer.set_opacity(source.opacity());
  layer.set_fill_opacity(source.fill_opacity());
  layer.set_blend_mode(source.blend_mode());
  layer.set_blend_if_payload(source.raw_psd_blending_ranges(), source.blend_if_rgb_compatible());
  if (source.channel_restriction_supported()) { layer.set_restricted_channels(source.restricted_channels()); }
  else { layer.set_channel_restriction_unsupported(); }
  layer.layer_style() = source.layer_style();
  // Adjustment definitions and pattern reference points are render inputs.
  // PSD tagged blocks and Smart Object payloads are deliberately not copied.
  layer.metadata() = source.metadata();
  const auto reference = layer_effects_reference_point(source);
  set_layer_effects_reference_point(layer, reference[0], reference[1]);
  if (source.mask()) { layer.set_mask(*source.mask()); }
  if (const auto* mask = source.vector_mask()) { layer.set_vector_mask(*mask); }
  if (source.kind() == LayerKind::Group && source.artboard().has_value()) { layer.set_artboard(*source.artboard()); }
  return layer;
}

void copy_nodes(const std::vector<Layer>& layers, std::vector<VectorPreviewNode>& out, bool& has_vectors,
                Document& ids) {
  for (const auto& source : layers) {
    VectorPreviewNode node;
    node.layer = copy_render_properties(source);
    node.source_bounds = source.kind() == LayerKind::Group ? layer_render_bounds(source) : layer_pixel_bounds(source);
    node.fill_bounds = node.stroke_bounds = node.source_bounds;
    if (source.visible() && source.opacity() > 0.0F) {
      if (layer_is_compound_vector(source) && source.smart_filter_stack() == nullptr) {
        auto content_layer = source;
        content_layer.set_fill_opacity(1.0F); // The original outer pixel layer applies Fill once.
        auto expanded = expand_compound_vector_layer(content_layer);
        for (auto& part : expanded.children()) {
          const auto id = ids.allocate_layer_id();
          part = part.clone_with_id(id);
        }
        node.compound = true;
        copy_nodes(std::as_const(expanded).children(), node.children, has_vectors, ids);
      } else if (source.kind() == LayerKind::Group) {
        copy_nodes(source.children(), node.children, has_vectors, ids);
      } else if (const auto* shape = source.vector_shape(); shape && !layer_is_text(source) &&
                 !layer_is_smart_object(source) && vector_lock_reason(source).empty() &&
                 source.smart_filter_stack() == nullptr) {
        node.shape.emplace();
        node.shape->path = shape->path;
        node.shape->path_disabled = shape->path_disabled;
        node.shape->path_inverted = shape->path_inverted;
        node.shape->fill = shape->fill;
        node.shape->stroke = shape->stroke;
        // The Edge values (local-051 follow-up 2): without them the sharp view drew the
        // shape unfeathered and without its Density tint.
        node.shape->feather = shape->feather;
        node.shape->density = shape->density;
        // Split source planes are shared until the worker determines paint
        // bounds. They never become the enlarged shape's raster cache.
        node.shape->fill_cache = shape->fill_cache;
        node.shape->stroke_cache = shape->stroke_cache;
        node.shape->effect_matte_cache = shape->effect_matte_cache;
        const auto bounds = shape->path.bounds();
        const bool complement = shape->path_disabled || shape->path_inverted ||
            (!shape->path.subpaths.empty() && shape->path.subpaths.front().op == PathCombineOp::Subtract);
        // Density below 100% shows the fill, or with a stroke the stroke's paint, over the
        // whole canvas.
        const bool tinted = vector_shape_density_spreads(*shape);
        if (bounds && !complement && !tinted) {
          const double padding = stroke_padding(shape->stroke);
          node.bounds = QRectF(QPointF(bounds->left - padding, bounds->top - padding),
                               QPointF(bounds->right + padding, bounds->bottom + padding));
        }
        has_vectors = true;
      }
      if (const auto* mask = source.vector_mask(); mask && !mask->disabled) { has_vectors = true; }
    }
    // Hidden/empty clip bases still delimit clipping runs in the compositor.
    out.push_back(std::move(node));
  }
}

// How far smooth sampling carries a layer past its mapped bounds, in device pixels: the
// bilinear falloff ends half a document pixel outside the last source pixel.
double smooth_sample_reach(const VectorPreviewView& view) { return view.scale * 0.5; }

// How far a shape's feather of `sigma` view pixels spreads its paint: the three box radii
// rasterize_vector_shape blurs with.
int feather_reach(double sigma) {
  if (!(sigma > 0.05)) { return 0; }
  if (!safe_number(sigma)) { throw VectorPreviewFallback::Coordinates; }
  const auto radii = mask_feather_box_radii(sigma);
  return radii[0] + radii[1] + radii[2];
}

QRectF mapped_rect(Rect bounds, const VectorPreviewView& view) {
  return {QPointF(bounds.x, bounds.y) * view.scale + view.offset,
          QSizeF(bounds.width, bounds.height) * view.scale};
}

Rect checked_rect(QRectF rect) {
  if (!safe_number(rect.left()) || !safe_number(rect.top()) ||
      !safe_number(rect.right()) || !safe_number(rect.bottom())) { throw VectorPreviewFallback::Coordinates; }
  const auto r = rect.toAlignedRect();
  return {r.x(), r.y(), r.width(), r.height()};
}

template <typename T>
void scale_value(T& value, double scale) {
  const double scaled = static_cast<double>(value) * scale;
  if (!safe_number(scaled)) { throw VectorPreviewFallback::Coordinates; }
  value = static_cast<T>(scaled);
}

template <typename T>
void transform_pattern(T& scale, T& phase_x, T& phase_y, bool linked, const VectorPreviewView& view,
                       double angle_degrees = 0.0) {
  scale_value(scale, view.scale);
  scale_value(phase_x, view.scale);
  scale_value(phase_y, view.scale);
  if (!linked) {
    phase_x += static_cast<T>(view.offset.x());
    phase_y += static_cast<T>(view.offset.y());
  }
  // PatternTileSampler interpolates a magnified (or rotated) tile at whole pixel indices,
  // src = (x - anchor) / scale. A view pixel's index is not its document position times
  // the zoom: its center sits at (index + 0.5) / zoom - 0.5 document pixels. Without this
  // half-pixel term the pattern sat up to half a document pixel off the document render
  // (local-051 follow-up 2). The nearest and box-filter paths already work on pixel edges.
  if (static_cast<double>(scale) > 1.0 + 1e-6 || std::abs(angle_degrees) > 1e-9) {
    const auto shift = static_cast<T>((view.scale - 1.0) / 2.0);
    phase_x += shift;
    phase_y += shift;
  }
  if (!safe_number(phase_x) || !safe_number(phase_y)) { throw VectorPreviewFallback::Coordinates; }
}

// A magnified view draws a pattern paint the way it draws pixel layers: the pattern as the
// document render samples it at document pixels, enlarged by the display rule. So the paint
// is kept as the document holds it (`out`, for add_view_pattern) and pointed at a per-tile
// pattern that the samplers read one texel per view pixel: 100%, unrotated, unlinked, no
// phase. Scaling the paint with the view instead (transform_pattern) samples the tile at
// view resolution, which interpolates between the texels of a small pattern where the
// pixel view shows blocks. False, with the paint left alone, when the document has no
// such pattern (it paints nothing).
template <typename Scale, typename Angle, typename Phase>
bool defer_pattern(std::vector<VectorPreviewPattern>& out, LayerId layer, const std::string& slot, bool shape_paint,
                   const PatternStore& patterns, std::string& id, Scale& scale, Angle& angle_degrees, bool& linked,
                   Phase& phase_x, Phase& phase_y) {
  const auto* resource = patterns.find(id);
  if (resource == nullptr || resource->tile.empty() || resource->tile.format().bit_depth != BitDepth::UInt8 ||
      resource->tile.format().channels < 3) { return false; }
  VectorPreviewPattern pattern;
  pattern.id = "patchy-view-pattern:" + std::to_string(layer) + ":" + slot;
  pattern.source_id = id;
  pattern.scale = static_cast<float>(scale);
  pattern.angle_degrees = static_cast<float>(angle_degrees);
  pattern.linked = linked;
  pattern.phase_x = static_cast<float>(phase_x);
  pattern.phase_y = static_cast<float>(phase_y);
  pattern.shape_paint = shape_paint;
  id = pattern.id;
  scale = 1;
  angle_degrees = 0;
  linked = false;
  phase_x = 0;
  phase_y = 0;
  out.push_back(std::move(pattern));
  return true;
}

// `deferred` is null where the pattern scales with the view instead: at 100% and below,
// where the two are the same picture or the canvas shows its pixel view anyway.
void transform_paint(VectorFill& fill, const VectorPreviewView& view, std::vector<VectorPreviewPattern>* deferred,
                     LayerId layer, const char* slot, const PatternStore& patterns) {
  if (fill.kind != VectorFillKind::Pattern) { return; }
  if (deferred != nullptr &&
      defer_pattern(*deferred, layer, slot, true, patterns, fill.pattern_id, fill.pattern_scale,
                    fill.pattern_angle_degrees, fill.pattern_linked, fill.pattern_phase_x, fill.pattern_phase_y)) {
    return;
  }
  transform_pattern(fill.pattern_scale, fill.pattern_phase_x, fill.pattern_phase_y, fill.pattern_linked, view,
                    fill.pattern_angle_degrees);
}

int transform_style(LayerStyle& style, const VectorPreviewView& view, std::vector<VectorPreviewPattern>* deferred,
                    LayerId layer, const PatternStore& patterns) {
  if (!style.effects_visible) { return 0; }
  double reach = 0.0;
  const auto soft = [&](auto& effect) {
    if (!effect.enabled) { return; }
    scale_value(effect.distance, view.scale);
    scale_value(effect.size, view.scale);
    if (effect.enabled) { reach = std::max(reach, std::abs(effect.distance) + 2.0 * effect.size + 4.0); }
  };
  for (auto& effect : style.drop_shadows) { soft(effect); }
  for (auto& effect : style.inner_shadows) { soft(effect); }
  for (auto& effect : style.satins) { soft(effect); }
  const auto glow = [&](auto& effect) {
    if (!effect.enabled) { return; }
    scale_value(effect.size, view.scale);
    if (effect.enabled) { reach = std::max(reach, 2.0 * effect.size + 4.0); }
  };
  for (auto& effect : style.outer_glows) { glow(effect); }
  for (auto& effect : style.inner_glows) { glow(effect); }
  for (auto& effect : style.strokes) { glow(effect); }
  for (auto& effect : style.bevels) {
    if (!effect.enabled) { continue; }
    scale_value(effect.size, view.scale);
    scale_value(effect.soften, view.scale);
    if (effect.enabled) { reach = std::max(reach, 2.0 * (effect.size + effect.soften) + 4.0); }
    // The texture is a height field, not a paint: its shading comes from the slope between
    // neighboring pixels, so it keeps scaling with the view. Enlarged as blocks it would be
    // flat inside each texel with a ridge around it.
    // Its stored phase is not drawn, so the view's own offset is all that places it.
    auto& texture = effect.texture;
    transform_pattern(texture.scale, texture.view_offset_x, texture.view_offset_y, texture.link_with_layer, view);
  }
  int overlay_index = 0;
  for (auto& pattern : style.pattern_overlays) {
    const int index = overlay_index++;
    if (!pattern.enabled) { continue; }
    if (deferred != nullptr &&
        defer_pattern(*deferred, layer, "overlay" + std::to_string(index), false, patterns, pattern.pattern_id,
                      pattern.scale, pattern.angle_degrees, pattern.link_with_layer, pattern.phase_x, pattern.phase_y)) {
      continue;
    }
    transform_pattern(pattern.scale, pattern.phase_x, pattern.phase_y, pattern.link_with_layer, view,
                      pattern.angle_degrees);
  }
  if (!safe_number(reach)) { throw VectorPreviewFallback::Coordinates; }
  return style.effects_visible ? static_cast<int>(std::ceil(reach)) : 0;
}

struct RasterBudget {
  std::uint64_t retained{};
  std::uint64_t peak{};
  std::uint64_t workspace{};
  void check(std::uint64_t temporary) {
    if (retained > kVectorPreviewRasterBudget || temporary > kVectorPreviewRasterBudget - retained) {
      throw VectorPreviewFallback::Memory;
    }
    peak = std::max(peak, retained + temporary);
  }
  void check_area(Rect area, std::uint64_t bytes_per_pixel) {
    const auto pixels = static_cast<std::uint64_t>(area.width) * area.height;
    if (bytes_per_pixel > kVectorPreviewRasterBudget ||
        pixels > kVectorPreviewRasterBudget / bytes_per_pixel) { throw VectorPreviewFallback::Memory; }
    check(pixels * bytes_per_pixel);
  }
  void check_workspace(std::uint64_t temporary) {
    workspace = std::max(workspace, temporary);
    check(workspace);
  }
  void keep(const PixelBuffer& pixels) {
    check(pixels.byte_size());
    retained += pixels.byte_size();
    check(workspace);
  }
};

std::uint64_t compositor_workspace_per_pixel(const LayerStyle& style) {
  if (!style.effects_visible || style.empty()) { return 64U; }
  const auto effects = style.drop_shadows.size() + style.inner_shadows.size() + style.outer_glows.size() +
      style.inner_glows.size() + style.strokes.size() + style.bevels.size() + style.satins.size();
  return 256U + 64U * effects;
}

Layer native_group_tree(const VectorPreviewNode& node, std::uint64_t& workspace) {
  auto layer = node.layer;
  if (node.compound) {
    workspace = compositor_workspace_per_pixel(layer.layer_style());
    return layer; // Its original combined pixels already provide the silhouette.
  }
  if (node.shape) { layer.set_vector_shape(*node.shape); }
  std::uint64_t children_workspace = 0;
  for (const auto& child : node.children) {
    std::uint64_t child_workspace = 0;
    layer.children().push_back(native_group_tree(child, child_workspace));
    children_workspace = std::max(children_workspace, child_workspace);
  }
  workspace = compositor_workspace_per_pixel(std::as_const(layer).layer_style()) + children_workspace;
  return layer;
}

// The box a layer-aligned gradient spans in the document render: the bounds of the fill's
// (or stroke's) coverage as the document bake draws it, inside the bake's own clip. That
// clip holds a shape that reaches past the canvas and the feather's reach (local-051
// follow-up 2: the ramp ran over the path's box cut at the canvas, so a gradient on a shape
// hanging past the canvas edge was a different gradient in the sharp view). Density below
// 100% spreads the fill over the whole clip but leaves the gradient on the shape, as
// Photoshop does (rasterize_vector_shape's fill_alignment_bounds).
Rect native_gradient_bounds(const VectorShapeContent& shape, Rect canvas, bool stroke, RasterBudget& budget) {
  if (!safe_number(shape.feather)) { throw VectorPreviewFallback::Coordinates; }
  const Rect domain = vector_shape_coverage_domain(shape, canvas);
  if (!stroke && (shape.path_disabled || shape.path.empty())) { return domain; }
  check_path(shape.path, stroke ? stroke_padding(shape.stroke) : 0.0);
  const bool complement = shape.path_disabled || shape.path_inverted || shape.path.empty() ||
      shape.path.subpaths.front().op == PathCombineOp::Subtract;
  Rect reservation = domain;
  if (!complement) {
    if (const auto bounds = shape.path.bounds()) {
      const double padding = stroke ? stroke_padding(shape.stroke) + 2.0 : 2.0;
      reservation = intersect_rect(domain, checked_rect(QRectF(
          QPointF(bounds->left - padding, bounds->top - padding),
          QPointF(bounds->right + padding, bounds->bottom + padding))));
    }
  }
  if (reservation.empty()) { return {}; }
  budget.check_area(reservation, stroke ? 64U : 16U);
  if (stroke) { return rasterize_vector_stroke(shape.path, shape.stroke, {domain}).bounds; }
  if (shape.path_inverted) {
    LayerVectorMask mask;
    mask.path = shape.path; mask.inverted = true;
    return rasterize_vector_mask_coverage(mask, domain).bounds;
  }
  return rasterize_vector_path(shape.path, {domain}).bounds;
}

int transform_nodes(std::vector<VectorPreviewNode>& nodes, const VectorPreviewView& view, Rect native_canvas,
                    render_detail::RasterViewContext& context, RasterBudget& budget, const PatternStore& patterns,
                    int inherited_padding = 0) {
  int padding = inherited_padding;
  for (auto& node : nodes) {
    const auto& source = std::as_const(node.layer);
    if (!source.visible() || source.opacity() <= 0.0F) { continue; }
    const auto original_style = source.layer_style();
    const bool aligned_paint = original_style.effects_visible && (
        std::any_of(original_style.gradient_fills.begin(), original_style.gradient_fills.end(),
                    [](const auto& fill) { return fill.enabled && fill.gradient.align_with_layer; }) ||
        std::any_of(original_style.strokes.begin(), original_style.strokes.end(),
                    [](const auto& stroke) { return stroke.enabled && stroke.uses_gradient && stroke.gradient.align_with_layer; }));
    Rect native_visible = node.source_bounds;
    if (aligned_paint && source.kind() == LayerKind::Group && !node.source_bounds.empty()) {
      std::uint64_t workspace = 0;
      const auto native_group = native_group_tree(node, workspace);
      budget.check_area(node.source_bounds, workspace);
      native_visible = group_visible_alpha_bounds(native_group, node.source_bounds, patterns);
    } else if (aligned_paint && source.kind() == LayerKind::Pixel) {
      // A shape with its own effect silhouette is "visible" over its whole bake, as in
      // the document render (layer_visible_alpha_bounds on the silhouette plane).
      const auto* source_shape = source.vector_shape();
      native_visible = source_shape != nullptr && !source_shape->effect_matte_cache.empty()
                           ? node.source_bounds
                           : layer_visible_alpha_bounds(source, node.source_bounds).value_or(node.source_bounds);
    }
    const auto reference = layer_effects_reference_point(source);
    const double reference_x = reference[0] * view.scale + view.offset.x();
    const double reference_y = reference[1] * view.scale + view.offset.y();
    if (!safe_number(reference_x) || !safe_number(reference_y)) { throw VectorPreviewFallback::Coordinates; }
    set_layer_effects_reference_point(node.layer, reference_x, reference_y);
    // Magnified, a pattern paint follows the display rule of pixel layers (defer_pattern)
    // on the layers whose paint is read inside the tile being drawn.
    node.pattern_reference = reference;
    auto* const deferred = view.scale > 1.0 && (source.kind() == LayerKind::Pixel || source.kind() == LayerKind::Group)
                               ? &node.view_patterns : nullptr;
    int own_padding = transform_style(node.layer.layer_style(), view, deferred, source.id(), patterns);
    if (const auto* mask = source.vector_mask(); mask && !mask->disabled) {
      auto updated = *mask;
      transform_vector_path(updated.path, {view.scale, 0, 0, view.scale, view.offset.x(), view.offset.y()});
      scale_value(updated.feather, view.scale);
      check_path(updated.path);
      own_padding += static_cast<int>(std::ceil(updated.feather * 6.0)) + 2;
      updated.cache = {};
      node.layer.set_vector_mask(std::move(updated));
    }
    const int combined_padding = inherited_padding + own_padding;
    if (combined_padding > kCoordinateLimit) { throw VectorPreviewFallback::Coordinates; }
    padding = std::max(padding, combined_padding);
    // A shape's own Feather, in view pixels. Past kVectorPreviewNativeFeatherReach the
    // layer's document pixels stand in for it.
    const int shape_feather_reach = node.shape ? feather_reach(node.shape->feather * view.scale) : 0;
    node.sampled = shape_feather_reach > kVectorPreviewNativeFeatherReach && !source.pixels().empty();
    if (node.sampled) {
      node.bounds = mapped_rect(node.source_bounds, view);
      const double reach = smooth_sample_reach(view);
      node.bounds->adjust(-reach, -reach, reach, reach);
    } else if (node.bounds) {
      *node.bounds = QRectF(node.bounds->topLeft() * view.scale + view.offset, node.bounds->size() * view.scale);
      // The feather's halo reaches past the path's box.
      node.bounds->adjust(-shape_feather_reach, -shape_feather_reach, shape_feather_reach, shape_feather_reach);
    } else if (!node.shape && !node.compound && source.kind() != LayerKind::Group && source.kind() != LayerKind::Adjustment) {
      node.bounds = mapped_rect(node.source_bounds, view);
      if (view.smooth_pixels && !node.source_bounds.empty()) {
        const double reach = smooth_sample_reach(view);
        node.bounds->adjust(-reach, -reach, reach, reach);
      }
    }
    if (node.bounds && !node.bounds->adjusted(-combined_padding - 2, -combined_padding - 2,
                                             combined_padding + 2, combined_padding + 2)
                           .intersects(QRectF(QPointF(), QSizeF(view.pixels)))) {
      node.layer.set_visible(false);
      continue;
    }
    if (const auto& artboard = source.artboard(); artboard.has_value()) {
      // The artboard's rect maps with its content, so the compositor clips the children
      // and paints the paper at view resolution, edges rounded like the canvas outline.
      auto mapped = *artboard;
      const auto rect = mapped_rect(artboard->rect, view);
      if (!safe_number(rect.left()) || !safe_number(rect.top()) || !safe_number(rect.right()) ||
          !safe_number(rect.bottom())) { throw VectorPreviewFallback::Coordinates; }
      const auto left = static_cast<std::int32_t>(std::lround(rect.left()));
      const auto top = static_cast<std::int32_t>(std::lround(rect.top()));
      mapped.rect = Rect{left, top, std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(rect.right())) - left),
                         std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(rect.bottom())) - top)};
      node.layer.set_artboard(std::move(mapped));
    }
    const auto full = checked_rect(mapped_rect(node.source_bounds, view));
    const auto visible = checked_rect(mapped_rect(native_visible, view));
    context.appearance.emplace(source.id(), render_detail::RasterViewAppearance{
        full, visible, {}});
    if (source.kind() == LayerKind::Group || node.compound) {
      padding = std::max(padding, transform_nodes(node.children, view, native_canvas, context, budget, patterns, combined_padding));
    }
    if (node.shape && node.sampled) {
      // Read from the document's own bake: the paint planes stay at document resolution
      // and the fill's visible bounds come from them, as for a native shape.
      auto& shape = *node.shape;
      if (!shape.fill_cache.empty()) {
        node.fill_bounds = layer_visible_alpha_bounds(shape.fill_cache, node.source_bounds).value_or(node.source_bounds);
      }
      context.appearance.at(source.id()).fill_visible_bounds = checked_rect(mapped_rect(node.fill_bounds, view));
      scale_value(shape.stroke.width, view.scale);
    } else if (node.shape) {
      auto& shape = *node.shape;
      if (!shape.fill_cache.empty()) {
        node.fill_bounds = layer_visible_alpha_bounds(shape.fill_cache, node.source_bounds).value_or(node.source_bounds);
      }
      if (!shape.stroke_cache.empty()) {
        node.stroke_bounds = layer_visible_alpha_bounds(shape.stroke_cache, node.source_bounds).value_or(node.source_bounds);
      }
      context.appearance.at(source.id()).fill_visible_bounds = checked_rect(mapped_rect(node.fill_bounds, view));
      // Paint transparency must not shrink a gradient's geometry. The native fill/stroke ramp
      // uses the unpainted coverage bounds of the document-resolution bake.
      if (shape.fill.kind == VectorFillKind::Gradient && shape.fill.gradient.align_with_layer) {
        node.fill_bounds = native_gradient_bounds(shape, native_canvas, false, budget);
      }
      if (shape.stroke.enabled && shape.stroke.content.kind == VectorFillKind::Gradient &&
          shape.stroke.content.gradient.align_with_layer) {
        node.stroke_bounds = native_gradient_bounds(shape, native_canvas, true, budget);
      }
      node.fill_bounds = checked_rect(mapped_rect(node.fill_bounds, view));
      node.stroke_bounds = checked_rect(mapped_rect(node.stroke_bounds, view));
      shape.fill_cache = {}; shape.stroke_cache = {}; shape.effect_matte_cache = {};
      transform_vector_path(shape.path, {view.scale, 0, 0, view.scale, view.offset.x(), view.offset.y()});
      scale_value(shape.stroke.width, view.scale);
      scale_value(shape.feather, view.scale);
      if (!safe_number(shape.stroke.dash_offset * shape.stroke.width) ||
          std::any_of(shape.stroke.dashes.begin(), shape.stroke.dashes.end(), [&](double dash) {
            return !safe_number(dash * shape.stroke.width);
          })) { throw VectorPreviewFallback::Coordinates; }
      check_path(shape.path, stroke_padding(shape.stroke));
      transform_paint(shape.fill, view, deferred, source.id(), "fill", patterns);
      transform_paint(shape.stroke.content, view, deferred, source.id(), "stroke", patterns);
    }
  }
  return padding;
}


PixelBuffer sample_pixels(const PixelBuffer& source, Rect bounds, Rect clip, const VectorPreviewView& view,
                          RasterBudget& budget, bool mask = false, std::uint8_t default_color = 0) {
  const auto channels = mask ? 1U : 4U;
  budget.check_workspace(static_cast<std::uint64_t>(clip.width) * clip.height * channels);
  PixelBuffer output(clip.width, clip.height, mask ? PixelFormat::gray8() : PixelFormat::rgba8());
  for (int y = 0; y < clip.height; ++y) {
    auto row = output.row(y);
    const double sy = std::floor((clip.y + y + 0.5 - view.offset.y()) / view.scale) - bounds.y;
    for (int x = 0; x < clip.width; ++x) {
      const double sx = std::floor((clip.x + x + 0.5 - view.offset.x()) / view.scale) - bounds.x;
      auto* pixel = row.data() + x * channels;
      if (sx < 0 || sy < 0 || sx >= source.width() || sy >= source.height() || source.empty()) {
        if (mask) { pixel[0] = default_color; }
        continue;
      }
      const auto* sample = source.pixel(static_cast<int>(sx), static_cast<int>(sy));
      if (mask) { pixel[0] = sample[0]; }
      else if (source.format().bit_depth == BitDepth::UInt8 && source.format().channels >= 3) {
        std::memcpy(pixel, sample, 3);
        pixel[3] = source.format().channels >= 4 ? sample[3] : 255;
      }
    }
  }
  budget.keep(output);
  return output;
}

// One axis of smooth sampling. Per device pixel: the first of two neighboring document
// pixels and the weight of the second, out of 256 (0 reads the first alone).
struct SmoothAxis {
  std::vector<std::int32_t> first;
  std::vector<std::uint16_t> second_weight;
};

SmoothAxis smooth_axis(int start, int count, double offset, double scale, int document_extent) {
  SmoothAxis axis;
  axis.first.resize(static_cast<std::size_t>(count));
  axis.second_weight.resize(static_cast<std::size_t>(count));
  // The composite clamps at the document edge instead of fading into the backdrop, and
  // its pixel-aligned rect can show a device pixel whose center is just past the exact
  // edge. So a device pixel within one device pixel of the document reads clamped.
  const double edge = 1.0 / scale;
  for (int i = 0; i < count; ++i) {
    const double center = (start + i + 0.5 - offset) / scale;
    const auto index = static_cast<std::size_t>(i);
    if (document_extent <= 0 || !(center >= -edge && center <= document_extent + edge)) {
      // Off the document (clipped by the canvas): the pixel under it, as the exact view
      // reads it, so a layer that ends at the document edge keeps that edge.
      axis.first[index] = static_cast<std::int32_t>(std::clamp(std::floor(center), -kCoordinateLimit * 2.0,
                                                               kCoordinateLimit * 2.0));
      continue;
    }
    // Qt's smooth blit of the composite samples at (device + 0.5) / scale - 0.5.
    const double position = std::clamp(center - 0.5, 0.0, document_extent - 1.0);
    const double base = std::floor(position);
    axis.first[index] = static_cast<std::int32_t>(base);
    axis.second_weight[index] = static_cast<std::uint16_t>(std::lround((position - base) * 256.0));
  }
  return axis;
}

// sample_pixels for a view the canvas smooths: bilinear, with color weighted by alpha so
// a layer's edge does not fringe. Document pixels outside the layer are transparent (a
// mask's are its default color). Each output pixel depends only on its own device
// position, so tiles and a full render agree.
PixelBuffer sample_pixels_smooth(const PixelBuffer& source, Rect bounds, Rect clip, const VectorPreviewView& view,
                                 QSize document, RasterBudget& budget, bool mask = false,
                                 std::uint8_t default_color = 0) {
  const auto channels = mask ? 1U : 4U;
  budget.check_workspace(static_cast<std::uint64_t>(clip.width) * clip.height * channels);
  PixelBuffer output(clip.width, clip.height, mask ? PixelFormat::gray8() : PixelFormat::rgba8());
  const bool readable = !source.empty() &&
      (mask || (source.format().bit_depth == BitDepth::UInt8 && source.format().channels >= 3));
  if (!readable) {
    if (mask) { output.clear(default_color); }
    budget.keep(output);
    return output;
  }
  const auto columns = smooth_axis(clip.x, clip.width, view.offset.x(), view.scale, document.width());
  const auto rows = smooth_axis(clip.y, clip.height, view.offset.y(), view.scale, document.height());
  const auto stride = bytes_per_pixel(source.format());
  const bool has_alpha = !mask && source.format().channels >= 4;
  const auto source_row = [&](std::int32_t y) -> const std::uint8_t* {
    return y >= 0 && y < source.height() ? source.row(y).data() : nullptr;
  };
  for (int y = 0; y < clip.height; ++y) {
    auto* pixel = output.row(y).data();
    const auto y0 = rows.first[static_cast<std::size_t>(y)] - bounds.y;
    const std::uint32_t wy = rows.second_weight[static_cast<std::size_t>(y)];
    const std::uint8_t* const row0 = source_row(y0);
    const std::uint8_t* const row1 = wy != 0 ? source_row(y0 + 1) : nullptr;
    for (int x = 0; x < clip.width; ++x, pixel += channels) {
      const auto x0 = columns.first[static_cast<std::size_t>(x)] - bounds.x;
      const std::uint32_t wx = columns.second_weight[static_cast<std::size_t>(x)];
      const bool in0 = x0 >= 0 && x0 < source.width();
      const bool in1 = wx != 0 && x0 + 1 >= 0 && x0 + 1 < source.width();
      if (!mask && row0 != nullptr && in0 && (wx == 0 || in1) && (wy == 0 || row1 != nullptr)) {
        // Every tap is on the layer. With no alpha in play (the usual photo) the result is a
        // plain weighted sum, the same value the alpha-weighted path below gives.
        const auto* p00 = row0 + static_cast<std::size_t>(x0) * stride;
        const auto* p10 = wx != 0 ? p00 + stride : p00;
        const auto* p01 = wy != 0 ? row1 + static_cast<std::size_t>(x0) * stride : p00;
        const auto* p11 = wy != 0 ? (wx != 0 ? p01 + stride : p01) : p10;
        if (!has_alpha || (p00[3] & p10[3] & p01[3] & p11[3]) == 255) {
          const std::uint32_t w00 = (256U - wx) * (256U - wy);
          const std::uint32_t w10 = wx * (256U - wy);
          const std::uint32_t w01 = (256U - wx) * wy;
          const std::uint32_t w11 = wx * wy;
          for (int channel = 0; channel < 3; ++channel) {
            pixel[channel] = static_cast<std::uint8_t>(
                (w00 * p00[channel] + w10 * p10[channel] + w01 * p01[channel] + w11 * p11[channel] + 32768U) >> 16);
          }
          pixel[3] = 255;
          continue;
        }
      }
      const std::uint8_t* taps[4];
      std::uint32_t weights[4];
      int count = 0;
      const auto add = [&](const std::uint8_t* row, bool inside, std::int32_t column, std::uint32_t weight) {
        if (row != nullptr && inside && weight != 0) {
          taps[count] = row + static_cast<std::size_t>(column) * stride;
          weights[count++] = weight;
        }
      };
      add(row0, in0, x0, (256U - wx) * (256U - wy));
      add(row0, in1, x0 + 1, wx * (256U - wy));
      add(row1, in0, x0, (256U - wx) * wy);
      add(row1, in1, x0 + 1, wx * wy);
      if (mask) {
        std::uint32_t value = 0;
        std::uint32_t covered = 0;
        for (int tap = 0; tap < count; ++tap) {
          value += weights[tap] * taps[tap][0];
          covered += weights[tap];
        }
        pixel[0] = static_cast<std::uint8_t>((value + (65536U - covered) * default_color + 32768U) >> 16);
        continue;
      }
      if (count == 0) { continue; }
      std::uint64_t alpha = 0;
      std::uint64_t color[3] = {0, 0, 0};
      for (int tap = 0; tap < count; ++tap) {
        const std::uint64_t weighted = static_cast<std::uint64_t>(weights[tap]) * (has_alpha ? taps[tap][3] : 255U);
        alpha += weighted;
        color[0] += weighted * taps[tap][0];
        color[1] += weighted * taps[tap][1];
        color[2] += weighted * taps[tap][2];
      }
      const auto out_alpha = static_cast<std::uint8_t>((alpha + 32768U) >> 16);
      if (out_alpha == 0) { continue; }
      pixel[0] = static_cast<std::uint8_t>((color[0] + alpha / 2U) / alpha);
      pixel[1] = static_cast<std::uint8_t>((color[1] + alpha / 2U) / alpha);
      pixel[2] = static_cast<std::uint8_t>((color[2] + alpha / 2U) / alpha);
      pixel[3] = out_alpha;
    }
  }
  budget.keep(output);
  return output;
}

// The per-tile pattern of one deferred paint (defer_pattern): `domain`, in view pixels, of
// the pattern as the pixel view shows it. The document's sampler gives the document pixels
// the domain reads exactly as the document render computes them (its own nearest, linear
// or box filtering for the pattern's document scale and angle), and sample_pixels or
// sample_pixels_smooth enlarges them like any pixel layer. The texels are stored rolled, so
// view pixel (x, y) is texel (x mod width, y mod height): what a sampler at 100% with no
// angle or phase reads, whichever tile is being drawn. Costs the domain, never the layer.
void add_view_pattern(const VectorPreviewPattern& pattern, std::array<double, 2> reference, Rect domain,
                      const VectorPreviewView& view, QSize document, PatternStore& patterns, RasterBudget& budget) {
  if (domain.empty()) { return; }
  const auto* resource = patterns.find(pattern.source_id);
  if (resource == nullptr || resource->tile.empty()) { return; }
  // The document pixel under each view pixel, and one more each way for the smooth reading.
  const double left = std::floor((domain.x + 0.5 - view.offset.x()) / view.scale) - 1.0;
  const double top = std::floor((domain.y + 0.5 - view.offset.y()) / view.scale) - 1.0;
  const double right = std::floor((domain.x + domain.width - 0.5 - view.offset.x()) / view.scale) + 1.0;
  const double bottom = std::floor((domain.y + domain.height - 0.5 - view.offset.y()) / view.scale) + 1.0;
  if (!safe_number(left) || !safe_number(top) || !safe_number(right) || !safe_number(bottom)) {
    throw VectorPreviewFallback::Coordinates;
  }
  const Rect source{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
                    static_cast<std::int32_t>(right - left) + 1, static_cast<std::int32_t>(bottom - top) + 1};
  const auto domain_bytes = static_cast<std::uint64_t>(domain.width) * domain.height * 4U;
  // The document plane, the enlarged pixels and their rolled copy exist together briefly.
  budget.check(static_cast<std::uint64_t>(source.width) * source.height * 4U + 2U * domain_bytes);
  PixelBuffer plane(source.width, source.height, PixelFormat::rgba8());
  {
    Layer anchor;
    if (pattern.linked) { set_layer_effects_reference_point(anchor, reference[0], reference[1]); }
    const PatternTileSampler sampler(resource->tile, anchor, pattern.scale, pattern.angle_degrees, pattern.linked,
                                     pattern.phase_x, pattern.phase_y);
    for (std::int32_t y = 0; y < source.height; ++y) {
      auto* pixel = plane.row(y).data();
      for (std::int32_t x = 0; x < source.width; ++x, pixel += 4) {
        const auto sample = sampler.sample(source.x + x, source.y + y);
        pixel[0] = sample.color.red;
        pixel[1] = sample.color.green;
        pixel[2] = sample.color.blue;
        // The alpha a fully covered pixel of the document's fill gets.
        pixel[3] = static_cast<std::uint8_t>(std::clamp<long>(std::lround(255.0 * sample.alpha), 0L, 255L));
      }
    }
  }
  auto pixels = view.smooth_pixels ? sample_pixels_smooth(plane, source, domain, view, document, budget)
                                   : sample_pixels(plane, source, domain, view, budget);
  const auto shift_x = ((domain.x % domain.width) + domain.width) % domain.width;
  const auto shift_y = ((domain.y % domain.height) + domain.height) % domain.height;
  if (shift_x != 0 || shift_y != 0) {
    PixelBuffer rolled(domain.width, domain.height, PixelFormat::rgba8());
    const auto head = static_cast<std::size_t>(domain.width - shift_x) * 4U;
    const auto tail = static_cast<std::size_t>(shift_x) * 4U;
    for (std::int32_t y = 0; y < domain.height; ++y) {
      const auto* from = std::as_const(pixels).row(y).data();
      auto* to = rolled.row((y + shift_y) % domain.height).data();
      std::memcpy(to + tail, from, head);
      if (tail != 0) { std::memcpy(to, from + head, tail); }
    }
    pixels = std::move(rolled);
  }
  patterns.patterns.push_back({pattern.id, {}, std::move(pixels), PatternProvenance::Authored});
}

// `patterns` is the store of the tile being drawn: the document's patterns, to which each
// node adds the view patterns of its own paints before it is rasterized.
void raster_nodes(const std::vector<VectorPreviewNode>& nodes, std::vector<Layer>& layers, Rect area,
                  const VectorPreviewView& view, QSize document, Rect canvas, PatternStore& patterns,
                  RasterBudget& budget, int depth, const std::atomic_bool* cancelled) {
  const auto area_pixels = static_cast<std::uint64_t>(area.width) * area.height;
  for (const auto& node : nodes) {
    if (cancelled && cancelled->load(std::memory_order_relaxed)) { return; }
    const auto& source = node.layer;
    auto layer = source;
    // Never retain full-size source planes in the compositor's temporary tree.
    if (source.kind() == LayerKind::Pixel) { layer.set_pixels({}); }
    layer.clear_mask();
    layer.clear_vector_mask();
    if (!source.visible() || source.opacity() <= 0.0F ||
        (node.bounds && !node.bounds->adjusted(-2, -2, 2, 2).intersects(QRectF(area.x, area.y, area.width, area.height)))) {
      layers.push_back(std::move(layer));
      continue;
    }
    const bool styled = source.layer_style().effects_visible && !source.layer_style().empty();
    const auto workspace_per_pixel = compositor_workspace_per_pixel(source.layer_style());
    budget.check_workspace(area_pixels * workspace_per_pixel * static_cast<std::uint64_t>(depth + 1));
    if (!node.view_patterns.empty()) {
      // rasterize_vector_shape paints a feathered shape as far past its clip as the blur reaches.
      const int reach = node.shape && !node.sampled && node.shape->feather > 0.05 ? feather_reach(node.shape->feather) : 0;
      for (const auto& pattern : node.view_patterns) {
        add_view_pattern(pattern, node.pattern_reference, outset_rect(area, pattern.shape_paint ? reach : 0), view,
                         document, patterns, budget);
      }
    }
    if (node.compound) {
      // Flatten just this tile's native paints, then apply the real pixel
      // layer's opacity, Fill, effects, masks and clipping in the compositor.
      // A group substitute would ignore Fill and stop acting as a clip base.
      const auto retained = budget.retained;
      const auto pattern_count = patterns.patterns.size();
      PixelBuffer combined;
      {
        Layer parts(0, {}, LayerKind::Group);
        raster_nodes(node.children, parts.children(), area, view, document, canvas, patterns, budget, depth + 1,
                     cancelled);
        // Keep the entire padded area, including silhouettes outside the viewport
        // whose effects reach into it. A document render clips that area to its
        // canvas, leaving a smaller pixel buffer paired with the original bounds.
        combined = render_detail::group_silhouette_rgb8(parts, area, &patterns);
      }
      // The parts' rasters and their view patterns end with the flattening.
      patterns.patterns.erase(patterns.patterns.begin() + static_cast<std::ptrdiff_t>(pattern_count),
                              patterns.patterns.end());
      budget.retained = retained;
      budget.keep(combined);
      layer.set_pixels(std::move(combined));
      layer.set_bounds(area);
    } else if (source.kind() == LayerKind::Group) {
      raster_nodes(node.children, layer.children(), area, view, document, canvas, patterns, budget, depth + 1,
                   cancelled);
    } else if (node.shape && node.sampled) {
      // A feather too wide to blur per tile: the document's bake of the shape, read
      // bilinearly whatever the view's smoothing rule (a blur that wide has no detail a
      // document pixel cannot hold). Its paint planes follow for the layer's effects.
      const double reach = smooth_sample_reach(view);
      const auto clipped = mapped_rect(node.source_bounds, view).adjusted(-reach, -reach, reach, reach)
                               .intersected(QRectF(area.x, area.y, area.width, area.height));
      if (!clipped.isEmpty()) {
        const auto bounds = checked_rect(clipped);
        const auto read = [&](const PixelBuffer& plane) {
          return sample_pixels_smooth(plane, node.source_bounds, bounds, view, document, budget);
        };
        layer.set_pixels(read(source.pixels()));
        layer.set_bounds(bounds);
        const auto& planes = *node.shape;
        if (styled && (!planes.fill_cache.empty() || !planes.stroke_cache.empty() || !planes.effect_matte_cache.empty())) {
          VectorShapeContent shape;
          shape.stroke = planes.stroke;
          if (!planes.fill_cache.empty()) { shape.fill_cache = read(planes.fill_cache); }
          if (!planes.stroke_cache.empty()) { shape.stroke_cache = read(planes.stroke_cache); }
          if (!planes.effect_matte_cache.empty()) { shape.effect_matte_cache = read(planes.effect_matte_cache); }
          layer.set_vector_shape(std::move(shape));
        }
      }
    } else if (node.shape) {
      const VectorPaintBounds paint_bounds{canvas, node.fill_bounds, node.stroke_bounds};
      const auto clip = intersect_rect(area, canvas);
      if (node.shape->feather > 0.05) {
        // rasterize_vector_shape blurs the feather's reach past the clip on every side:
        // four 16-bit planes and the paints over that domain.
        const auto reach = static_cast<std::uint64_t>(feather_reach(node.shape->feather));
        budget.check_workspace((static_cast<std::uint64_t>(clip.width) + 2U * reach) *
                               (static_cast<std::uint64_t>(clip.height) + 2U * reach) * 48U);
      }
      auto raster = rasterize_vector_shape(*node.shape, clip, &patterns, &source, &paint_bounds);
      budget.keep(raster.pixels);
      layer.set_pixels(std::move(raster.pixels));
      layer.set_bounds(raster.bounds);
      // Interior effects tint the fill, then the native vector stroke is
      // stamped above them. Keep the compositor's split-plane contract.
      if (styled && (!raster.fill_pixels.empty() || !raster.stroke_pixels.empty() || !raster.matte_pixels.empty())) {
        budget.keep(raster.fill_pixels); budget.keep(raster.stroke_pixels); budget.keep(raster.matte_pixels);
        VectorShapeContent shape;
        shape.stroke = node.shape->stroke;
        shape.fill_cache = std::move(raster.fill_pixels);
        shape.stroke_cache = std::move(raster.stroke_pixels);
        shape.effect_matte_cache = std::move(raster.matte_pixels);
        layer.set_vector_shape(std::move(shape));
      }
    } else if (source.kind() == LayerKind::Pixel) {
      auto mapped = mapped_rect(node.source_bounds, view);
      if (view.smooth_pixels && !node.source_bounds.empty()) {
        const double reach = smooth_sample_reach(view);
        mapped.adjust(-reach, -reach, reach, reach);
      }
      const auto clipped = mapped.intersected(QRectF(area.x, area.y, area.width, area.height));
      if (!clipped.isEmpty()) {
        const auto bounds = checked_rect(clipped);
        auto pixels = view.smooth_pixels
            ? sample_pixels_smooth(source.pixels(), node.source_bounds, bounds, view, document, budget)
            : sample_pixels(source.pixels(), node.source_bounds, bounds, view, budget);
        layer.set_pixels(std::move(pixels));
        layer.set_bounds(bounds);
      }
    } else {
      layer.set_bounds(checked_rect(mapped_rect(node.source_bounds, view)));
    }
    if (const auto& mask = source.mask(); mask && !mask->disabled) {
      auto pixels = view.smooth_pixels
          ? sample_pixels_smooth(mask->pixels, mask->bounds, area, view, document, budget, true, mask->default_color)
          : sample_pixels(mask->pixels, mask->bounds, area, view, budget, true, mask->default_color);
      LayerMask preview_mask{area, std::move(pixels), mask->default_color, false};
      preview_mask.density = mask->density;
      preview_mask.feather = mask->feather;
      scale_value(preview_mask.feather, view.scale);
      layer.set_mask(std::move(preview_mask));
    }
    if (const auto* mask = source.vector_mask(); mask && !mask->disabled) {
      layer.set_vector_mask(*mask);
      update_vector_mask_raster(layer, area);
      budget.keep(std::as_const(layer).vector_mask()->cache);
    }
    layers.push_back(std::move(layer));
  }
}

}  // namespace

QString vector_preview_fallback_text(VectorPreviewFallback reason) {
  // One literal translate() call per case so lupdate extracts each message under the
  // VectorPreview context (a helper lambda named tr hides them from it).
  switch (reason) {
    case VectorPreviewFallback::None: return {};
    case VectorPreviewFallback::Content:
    case VectorPreviewFallback::Paint:
    case VectorPreviewFallback::Masks:
    case VectorPreviewFallback::Blending:
    case VectorPreviewFallback::Effects:
      return QCoreApplication::translate("VectorPreview", "Dynamic Vector Preview: using the document's pixel view.");
    case VectorPreviewFallback::Coordinates: return QCoreApplication::translate("VectorPreview", "Pixel view: vector coordinates exceed the preview range at this zoom.");
    case VectorPreviewFallback::Memory: return QCoreApplication::translate("VectorPreview", "Pixel view: Dynamic Vector Preview reached its memory limit.");
    case VectorPreviewFallback::Failed: return QCoreApplication::translate("VectorPreview", "Pixel view: Dynamic Vector Preview could not render this view.");
  }
  return {};
}

VectorPreviewScene build_vector_preview_scene(const Document& document) {
  VectorPreviewScene scene;
  scene.canvas = {document.width(), document.height()};
  // Artboards keep their rect and paper on the copied group (transform_nodes maps the
  // rect), and the CPU compositor clips and paints them as in the document render.
  if (document.palette_editing() || document.format().color_mode != ColorMode::RGB ||
      document.format().bit_depth != BitDepth::UInt8) {
    scene.fallback = VectorPreviewFallback::Content;
  } else {
    scene.patterns = document.metadata().patterns;
    Document ids = document;
    copy_nodes(document.layers(), scene.layers, scene.has_vectors, ids);
    if (light_picture_state(document) != 0) {
      scene.light_source = std::make_shared<const Document>(document);
    }
  }
  return scene;
}

VectorPreviewResult render_vector_preview(const VectorPreviewScene& scene, const VectorPreviewView& view,
                                         std::uint64_t retained_frame_bytes, const std::atomic_bool* cancelled) {
  VectorPreviewResult result;
  const auto start = std::chrono::steady_clock::now();
  RasterBudget budget{retained_frame_bytes, retained_frame_bytes};
  try {
    if (scene.fallback != VectorPreviewFallback::None) { throw scene.fallback; }
    if (view.pixels.isEmpty() || !std::isfinite(view.scale) || view.scale <= 0.0 ||
        !std::isfinite(view.offset.x()) || !std::isfinite(view.offset.y())) { throw VectorPreviewFallback::Coordinates; }
    const auto output_bytes = static_cast<std::uint64_t>(view.pixels.width()) * view.pixels.height() * 4U;
    budget.check(output_bytes);
    budget.retained += output_bytes;
    auto nodes = scene.layers;
    render_detail::RasterViewContext context;
    const int padding = transform_nodes(nodes, view, {0, 0, scene.canvas.width(), scene.canvas.height()},
                                        context, budget, scene.patterns);
    const auto canvas = checked_rect(mapped_rect({0, 0, scene.canvas.width(), scene.canvas.height()}, view));
    context.grain_view = render_detail::RasterViewGrain{view.scale, view.offset.x(), view.offset.y(), view.smooth_pixels,
                                                       scene.canvas.width(), scene.canvas.height()};
    if (scene.light_source != nullptr) {
      context.light_pictures = light_pictures(*scene.light_source);
    }
    const render_detail::ScopedRasterViewContext scope(context);
    QImage image(view.pixels, QImage::Format_RGBA8888);
    if (image.isNull()) { throw VectorPreviewFallback::Memory; }
    image.fill(Qt::transparent);
    for (int y = 0; y < view.pixels.height(); y += kVectorPreviewTileSize) {
      for (int x = 0; x < view.pixels.width(); x += kVectorPreviewTileSize) {
        if (cancelled && cancelled->load(std::memory_order_relaxed)) { return result; }
        const Rect tile{x, y, std::min(kVectorPreviewTileSize, view.pixels.width() - x),
                        std::min(kVectorPreviewTileSize, view.pixels.height() - y)};
        const auto area = outset_rect(tile, padding);
        const auto base_bytes = budget.retained;
        budget.workspace = 0;
        // Surfaces, including effect/feather halos, are checked before
        // rasterization. No enlarged full-document bitmap is allocated.
        budget.check_workspace(static_cast<std::uint64_t>(area.width) * area.height * 64U);
        Document scratch(view.pixels.width(), view.pixels.height(), PixelFormat::rgba8());
        scratch.metadata().patterns = scene.patterns;
        raster_nodes(nodes, scratch.layers(), area, view, scene.canvas, canvas, scratch.metadata().patterns, budget, 0,
                     cancelled);
        if (cancelled && cancelled->load(std::memory_order_relaxed)) { return result; }
        const auto rendered = qimage_from_document_rect(scratch, QRect(x, y, tile.width, tile.height), true);
        if (rendered.isNull()) { throw VectorPreviewFallback::Memory; }
        for (int row = 0; row < tile.height; ++row) {
          std::memcpy(image.scanLine(y + row) + x * 4, rendered.constScanLine(row), static_cast<std::size_t>(tile.width) * 4U);
        }
        budget.retained = base_bytes;
      }
    }
    result.image = std::move(image);
  } catch (VectorPreviewFallback reason) { result.fallback = reason;
  } catch (const std::bad_alloc&) { result.fallback = VectorPreviewFallback::Memory;
  } catch (...) { result.fallback = VectorPreviewFallback::Failed; }
  result.peak_raster_bytes = budget.peak;
  result.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  return result;
}

}  // namespace patchy::ui
