#include "formats/pdf_shape_content.hpp"

#include "formats/gradient_placement.hpp"
#include "formats/vector_fill_rule.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::pdf {

namespace {

VectorFill fill_from_paint(const Paint& paint) {
  VectorFill fill;
  fill.kind = VectorFillKind::Solid;
  fill.color = paint.color;
  return fill;
}

}  // namespace

bool paint_is_visible(const Paint& paint) {
  return paint.kind != Paint::Kind::None && paint.alpha > 0.004;
}

// An evaluated shading becomes a real gradient fill: stops from the sampled ramp
// (collinear samples pruned so a plain two-colour ramp imports as two stops) and
// geometry through the shared placement kernel against the CANVAS box, because PDF
// pattern space is page-anchored (align_with_layer stays false).
VectorFill gradient_fill_from_shading(const ResolvedShading& shading, Rect canvas) {
  VectorFill fill;
  fill.kind = VectorFillKind::Gradient;
  auto& gradient = fill.gradient;
  gradient.name = "PDF Gradient";
  gradient.form = GradientDefinitionForm::Solid;
  // Straight interpolation between stops in the colours as written, which is what a PDF
  // shading function does: Classic with smoothness 0 (the catmull-rom ease off). Not the
  // Linear method, which blends in linear light and came out too bright in the middle
  // (a red to blue ramp passed through bright magenta instead of purple).
  gradient.smoothness = 0;
  gradient.interpolation = GradientInterpolationMethod::Classic;
  gradient.type = shading.radial ? LayerStyleGradientType::Radial : LayerStyleGradientType::Linear;
  gradient.align_with_layer = false;

  gradient.color_stops.clear();
  gradient.alpha_stops = {GradientAlphaStop{0.0F, 1.0F, 0.5F}, GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  for (std::size_t index = 0; index < shading.stops.size(); ++index) {
    const auto& [location, color] = shading.stops[index];
    if (index > 0 && index + 1 < shading.stops.size()) {
      // Drop a sample that sits on the line between its neighbours; the renderer
      // interpolates linearly, so nothing changes but the stop count.
      const auto& [previous_location, previous_color] = shading.stops[index - 1];
      const auto& [next_location, next_color] = shading.stops[index + 1];
      const double spread = next_location - previous_location;
      const double fraction = spread > 1e-9 ? (location - previous_location) / spread : 0.5;
      const auto lerp = [fraction](std::uint8_t from, std::uint8_t to) {
        return from + fraction * (to - from);
      };
      const bool collinear = std::abs(lerp(previous_color.red, next_color.red) - color.red) <= 1.0 &&
                             std::abs(lerp(previous_color.green, next_color.green) - color.green) <= 1.0 &&
                             std::abs(lerp(previous_color.blue, next_color.blue) - color.blue) <= 1.0;
      if (collinear) {
        continue;
      }
    }
    gradient.color_stops.push_back({static_cast<float>(location), color, 0.5F});
  }
  if (gradient.color_stops.size() < 2) {
    const RgbColor only = gradient.color_stops.empty() ? RgbColor{0, 0, 0} : gradient.color_stops.front().color;
    gradient.color_stops = {GradientColorStop{0.0F, only, 0.5F}, GradientColorStop{1.0F, only, 0.5F}};
  }

  const formats::GradientReferenceBox box{static_cast<double>(canvas.x), static_cast<double>(canvas.y),
                                          static_cast<double>(canvas.width), static_cast<double>(canvas.height)};
  if (shading.radial) {
    // The outer circle carries the ramp's end; a distinct inner circle is a focal
    // form Patchy's radial cannot express and collapses to the plain circle.
    formats::place_radial_gradient(gradient, box, shading.x1, shading.y1, std::max(shading.r1, shading.r0));
  } else {
    formats::place_linear_gradient(gradient, box, shading.x0, shading.y0, shading.x1, shading.y1);
  }
  return fill;
}

std::optional<VectorShapeContent> shape_content_from_painted_path(const PaintedPath& painted, Rect canvas) {
  const bool fill_visible = painted.has_fill && paint_is_visible(painted.fill);
  const bool stroke_visible = painted.has_stroke && paint_is_visible(painted.stroke);
  if (painted.path.subpaths.empty() || (!fill_visible && !stroke_visible)) {
    return std::nullopt;
  }
  VectorShapeContent content;
  content.path = painted.path;
  // The interpreter marks the winding rule but leaves the decomposition to here,
  // because core expresses nonzero as combine ops between shape groups.
  if (painted.fill_even_odd) {
    formats::apply_even_odd(content.path);
  } else {
    formats::decompose_nonzero(content.path);
  }

  if (fill_visible) {
    content.fill = painted.fill.kind == Paint::Kind::Shading && painted.fill.shading != nullptr
                       ? gradient_fill_from_shading(*painted.fill.shading, canvas)
                       : fill_from_paint(painted.fill);
  } else {
    content.fill.kind = VectorFillKind::None;
  }

  if (stroke_visible) {
    content.stroke.enabled = true;
    content.stroke.width = std::max(painted.stroke_style.width, 0.01);
    content.stroke.cap = painted.stroke_style.cap;
    content.stroke.join = painted.stroke_style.join;
    content.stroke.miter_limit = painted.stroke_style.miter_limit;
    // PDF strokes are always centred on the path.
    content.stroke.alignment = VectorStrokeAlignment::Center;
    content.stroke.content = fill_from_paint(painted.stroke);
    // Relative to shape_layer_opacity, which already carries the fill's alpha (or, for a
    // stroke alone, the stroke's): writing the stroke's alpha here as well applied it twice,
    // so a stroke at 50% came in at 25%.
    const double whole = shape_layer_opacity(painted);
    content.stroke.opacity = whole > 0.0 ? std::clamp(painted.stroke.alpha / whole, 0.0, 1.0) : 1.0;
    // Core stores dashes as multiples of the stroke width, matching the PSD
    // descriptor; PDF writes them in user-space units.
    for (const auto dash : painted.stroke_style.dashes) {
      content.stroke.dashes.push_back(dash / std::max(content.stroke.width, 0.01));
    }
    content.stroke.dash_offset = painted.stroke_style.dash_offset / std::max(content.stroke.width, 0.01);
  }
  return content;
}

double shape_layer_opacity(const PaintedPath& painted) {
  const bool fill_visible = painted.has_fill && paint_is_visible(painted.fill);
  return std::clamp(fill_visible ? painted.fill.alpha : painted.stroke.alpha, 0.0, 1.0);
}

VectorShapeContent shape_content_from_shading(const ResolvedShading& shading, const VectorPath& clip, Rect canvas) {
  // `sh` paints the shading across the clip region (the whole page when nothing
  // clips), so the layer's own path IS that region and no separate mask is needed.
  VectorShapeContent content;
  if (!clip.subpaths.empty()) {
    content.path = clip;
  } else {
    PathSubpath page;
    for (const auto& corner :
         {std::pair{0.0, 0.0}, std::pair{static_cast<double>(canvas.width), 0.0},
          std::pair{static_cast<double>(canvas.width), static_cast<double>(canvas.height)},
          std::pair{0.0, static_cast<double>(canvas.height)}}) {
      PathAnchor anchor;
      anchor.anchor_x = corner.first;
      anchor.anchor_y = corner.second;
      anchor.in_x = corner.first;
      anchor.in_y = corner.second;
      anchor.out_x = corner.first;
      anchor.out_y = corner.second;
      page.anchors.push_back(anchor);
    }
    page.closed = true;
    content.path.subpaths.push_back(std::move(page));
  }
  content.fill = gradient_fill_from_shading(shading, canvas);
  return content;
}

}  // namespace patchy::pdf
