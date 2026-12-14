#include "core/vector_compound.hpp"
#include "ui/pdf_export.hpp"

#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pattern_resource.hpp"
#include "core/vector_shape.hpp"
#include "core/worker_budget.hpp"
#include "formats/document_flatten.hpp"
#include "formats/pdf_text_merge.hpp"
#include "formats/pdf_transparency_groups.hpp"
#include "formats/vector_export_plan.hpp"
#include "ui/background_workers.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_layer_painter.hpp"
#include "ui/ui_profile.hpp"

#include <cstring>
#include <deque>
#include <future>
#include <thread>
#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QLinearGradient>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QPen>
#include <QRadialGradient>
#include <QTransform>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Editable PDF export: the layer stack walked bottom-up through QPainter on QPdfWriter,
// keeping what Qt's PDF engine can express per object (paths with fills, strokes, and
// clips; linear/radial gradients; tiled pattern fills; images with soft masks; real text
// with embedded fonts; constant opacity) and flattening the rest through the real
// compositor into image chunks, each loss reported as a notice. The walk, the barrier
// rule, and the shape representability checks are the shared vector export plan
// (formats/vector_export_plan.hpp) that SVG export uses too.
//
// Qt's PDF engine writes no blend modes, transparency groups, or soft masks. A layer or
// folder that needs one (a blend mode PDF has, a folder's opacity, a layer mask on a
// shape, text or folder) is therefore painted on a page of its own, with a marker left
// where it belongs, and formats/pdf_transparency_groups turns that page into a
// transparency group afterwards (EditablePdfGroups). Without groups (the fallback when
// that pass cannot read Qt's file) every non-Normal blend is a barrier, a group with
// opacity rasterizes whole, and a raster mask on a vector or text layer sends the layer
// through the compositor.
//
// Ordering: Patchy's layers()[0] is the bottom layer and PDF paints first-drawn first, so
// the walk is forward with no reversal.
namespace patchy::ui::pdf_detail {
namespace {

// flatten_document_rgba8_rect over `area` in horizontal bands on workers (each band its own
// buffer; the layers are only read), then stitched: a 365 Mpx page grid's background took
// 14 s as one band. The compositor's clip makes the bands match one flatten. The band count is
// a blocking fan-out (this thread waits on every band), so it goes through
// max_blocking_fanout_workers like pdf_export.cpp: the save runs on the wasm main thread, where
// an uncapped fan-out past the idle pthread pool never starts and the join freezes the tab.
PixelBuffer flatten_area_in_bands(const Document& scratch, Rect area) {
  constexpr std::int64_t kBandPixels = 4'000'000;
  const auto total = static_cast<std::int64_t>(area.width) * area.height;
  const int workers =
      kBackgroundWorkRunsInline ? 1 : std::max(1, max_blocking_fanout_workers(hardware_worker_threads()));
  const int bands = static_cast<int>(std::clamp<std::int64_t>(total / kBandPixels, 1, std::min(workers, area.height)));
  if (bands <= 1) {
    return flatten_document_rgba8_rect(scratch, area);
  }
  std::vector<std::future<PixelBuffer>> parts;
  std::vector<Rect> rects;
  for (int band = 0; band < bands; ++band) {
    const int top = area.y + static_cast<int>(static_cast<std::int64_t>(area.height) * band / bands);
    const int bottom = area.y + static_cast<int>(static_cast<std::int64_t>(area.height) * (band + 1) / bands);
    rects.push_back(Rect{area.x, top, area.width, bottom - top});
    parts.push_back(launch_async([&scratch, rect = rects.back()] { return flatten_document_rgba8_rect(scratch, rect); }));
  }
  PixelBuffer stitched(area.width, area.height, PixelFormat::rgba8());
  const auto row_bytes = static_cast<std::size_t>(area.width) * 4U;
  for (std::size_t index = 0; index < parts.size(); ++index) {
    const auto part = parts[index].get();
    for (int y = 0; y < part.height(); ++y) {
      std::memcpy(stitched.row(rects[index].y - area.y + y).data(), std::as_const(part).row(y).data(), row_bytes);
    }
  }
  return stitched;
}


using vector_export::Unit;

constexpr double kEpsilon = 1e-10;

bool straight_segment(const PathAnchor& from, const PathAnchor& to) noexcept {
  return std::abs(from.out_x - from.anchor_x) < kEpsilon && std::abs(from.out_y - from.anchor_y) < kEpsilon &&
         std::abs(to.in_x - to.anchor_x) < kEpsilon && std::abs(to.in_y - to.anchor_y) < kEpsilon;
}

// Even-odd within a path is Patchy's exact within-group rule (docs/vector-psd-encodings.md).
QPainterPath painter_path(const VectorPath& path) {
  QPainterPath result;
  result.setFillRule(Qt::OddEvenFill);
  for (const auto& subpath : path.subpaths) {
    if (subpath.anchors.empty()) {
      continue;
    }
    const auto segment = [&result](const PathAnchor& from, const PathAnchor& to) {
      if (straight_segment(from, to)) {
        result.lineTo(to.anchor_x, to.anchor_y);
      } else {
        result.cubicTo(from.out_x, from.out_y, to.in_x, to.in_y, to.anchor_x, to.anchor_y);
      }
    };
    result.moveTo(subpath.anchors.front().anchor_x, subpath.anchors.front().anchor_y);
    for (std::size_t i = 1; i < subpath.anchors.size(); ++i) {
      segment(subpath.anchors[i - 1], subpath.anchors[i]);
    }
    if (subpath.closed && subpath.anchors.size() > 1) {
      if (!straight_segment(subpath.anchors.back(), subpath.anchors.front())) {
        segment(subpath.anchors.back(), subpath.anchors.front());
      }
      result.closeSubpath();
    }
  }
  return result;
}

QColor qcolor(RgbColor color, float opacity = 1.0F) {
  return QColor(color.red, color.green, color.blue, std::clamp(static_cast<int>(std::lround(opacity * 255.0F)), 0, 255));
}

bool opacity_is_full(double value) { return std::abs(value - 1.0) < 0.0001; }

// The blend modes PDF has (ISO 32000-1 clause 11.3.5), by the names the import reads
// back (pdf_content.cpp, blend_mode_from_name). Null for a mode PDF lacks.
const char* pdf_blend_mode_name(BlendMode mode) noexcept {
  switch (mode) {
    case BlendMode::Normal:
      return "Normal";
    case BlendMode::Multiply:
      return "Multiply";
    case BlendMode::Screen:
      return "Screen";
    case BlendMode::Overlay:
      return "Overlay";
    case BlendMode::Darken:
      return "Darken";
    case BlendMode::Lighten:
      return "Lighten";
    case BlendMode::ColorDodge:
      return "ColorDodge";
    case BlendMode::ColorBurn:
      return "ColorBurn";
    case BlendMode::HardLight:
      return "HardLight";
    case BlendMode::SoftLight:
      return "SoftLight";
    case BlendMode::Difference:
      return "Difference";
    case BlendMode::Exclusion:
      return "Exclusion";
    case BlendMode::Hue:
      return "Hue";
    case BlendMode::Saturation:
      return "Saturation";
    case BlendMode::Color:
      return "Color";
    case BlendMode::Luminosity:
      return "Luminosity";
    default:
      return nullptr;
  }
}

// A visible layer below `layer` that blends in a mode of its own. Inside a folder that is
// not Pass Through such a layer must blend with the folder's content only.
bool has_blended_descendant(const Layer& layer) {
  for (const auto& child : layer.children()) {
    if (!child.visible()) {
      continue;
    }
    if ((child.blend_mode() != BlendMode::Normal && child.blend_mode() != BlendMode::PassThrough) ||
        has_blended_descendant(child)) {
      return true;
    }
  }
  return false;
}

struct Writer {
  const Document& document;
  std::vector<std::string>* notices{};
  QPainter& painter;
  const PdfExportOptions& options;
  // Null: no transparency groups, the flatten rules of Qt's engine alone.
  EditablePdfGroups* groups{};
  // Set once a layer goes out as real text: only then is the glyph-run merge worth running.
  bool text_drawn{false};
  // Units waiting for the page each is painted on (paint_deferred_groups).
  struct DeferredGroup {
    std::uint32_t id{0};
    std::vector<Layer> run;
  };
  std::deque<DeferredGroup> deferred;

  void notice(std::string value) {
    if (notices != nullptr && std::find(notices->begin(), notices->end(), value) == notices->end()) {
      notices->push_back(std::move(value));
    }
  }

  // --- paint ---

  QBrush gradient_brush(const LayerStyleGradient& gradient, const VectorPath& path, double opacity_scale) const {
    const auto geometry = vector_export::gradient_export_geometry(gradient, path, document.width(), document.height());
    const auto stops = vector_export::gradient_export_stops(gradient);
    const auto apply_stops = [&stops, opacity_scale](QGradient& target) {
      for (const auto& stop : stops) {
        target.setColorAt(stop.offset, qcolor(stop.color, static_cast<float>(stop.opacity * opacity_scale)));
      }
    };
    if (gradient.type == LayerStyleGradientType::Radial) {
      QRadialGradient radial(geometry.center_x, geometry.center_y, geometry.radius);
      apply_stops(radial);
      return QBrush(radial);
    }
    QLinearGradient linear(geometry.x1, geometry.y1, geometry.x2, geometry.y2);
    if (geometry.reflected) {
      linear.setSpread(QGradient::ReflectSpread);
    }
    apply_stops(linear);
    return QBrush(linear);
  }

  // A texture brush tiles the image at its pixel size in the painter's logical space;
  // the fill's scale, angle, and phase ride the brush transform (the same anchoring SVG
  // export uses: document origin, layer-linked placement approximated). A positive
  // pattern angle turns the tile counterclockwise (the Photoshop dial,
  // PatternTileSampler); QTransform::rotate() is clockwise on the y-down page.
  QBrush pattern_brush(const VectorFill& fill) {
    const auto* resource = document.metadata().patterns.find(fill.pattern_id);
    if (resource == nullptr || resource->tile.empty() || pattern_tile_is_unrenderable(resource->tile)) {
      notice("A pattern fill's tile was missing and exported as gray");
      return QBrush(QColor(128, 128, 128));
    }
    if (fill.pattern_linked) {
      notice("A layer-linked pattern fill was exported anchored to the document origin");
    }
    QBrush brush(qimage_from_pixel_buffer(resource->tile));
    QTransform transform;
    transform.translate(fill.pattern_phase_x, fill.pattern_phase_y);
    transform.rotate(-fill.pattern_angle_degrees);
    const double scale = std::clamp(fill.pattern_scale, 0.01, 100.0);
    transform.scale(scale, scale);
    brush.setTransform(transform);
    return brush;
  }

  QBrush brush_for(const VectorFill& fill, const VectorPath& path, double opacity_scale = 1.0) {
    switch (fill.kind) {
      case VectorFillKind::None:
        return QBrush(Qt::NoBrush);
      case VectorFillKind::Solid:
        return QBrush(qcolor(fill.color, static_cast<float>(opacity_scale)));
      case VectorFillKind::Gradient:
        return gradient_brush(fill.gradient, path, opacity_scale);
      case VectorFillKind::Pattern:
        return pattern_brush(fill);
    }
    return QBrush(Qt::NoBrush);
  }

  // `width_multiplier` is 2 for the inside/outside alignments, which render a
  // double-width stroke clipped or under-filled back to one half. Dash entries are
  // stored in width multiples and QPen measures its pattern in pen widths, so a doubled
  // pen halves them.
  QPen pen_for(const VectorStroke& stroke, const VectorPath& path, double width_multiplier) {
    QPen pen(brush_for(stroke.content, path, stroke.opacity), stroke.width * width_multiplier);
    pen.setCapStyle(stroke.cap == VectorStrokeCap::Round    ? Qt::RoundCap
                    : stroke.cap == VectorStrokeCap::Square ? Qt::SquareCap
                                                            : Qt::FlatCap);
    pen.setJoinStyle(stroke.join == VectorStrokeJoin::Round   ? Qt::RoundJoin
                     : stroke.join == VectorStrokeJoin::Bevel ? Qt::BevelJoin
                                                              : Qt::MiterJoin);
    // Patchy (like SVG) limits the miter by tip distance over HALF the width; Qt measures
    // it in whole pen widths.
    pen.setMiterLimit(std::max(stroke.miter_limit, 1.0) / 2.0);
    if (!stroke.dashes.empty()) {
      QList<qreal> pattern;
      for (const double dash : stroke.dashes) {
        pattern.push_back(std::max(0.0, dash) / width_multiplier);
      }
      if (pattern.size() % 2 != 0) {
        pattern.append(pattern);  // an odd list repeats, the SVG rule
      }
      pen.setDashPattern(pattern);
      pen.setDashOffset(stroke.dash_offset / width_multiplier);
    }
    return pen;
  }

  // --- clips ---

  QPainterPath canvas_path() const {
    QPainterPath canvas;
    canvas.addRect(0.0, 0.0, static_cast<qreal>(document.width()), static_cast<qreal>(document.height()));
    return canvas;
  }

  // The area a vector mask keeps, by the rasterizer's own rule (rasterize_vector_path,
  // core/vector_raster.cpp): consecutive subpaths of one shape group fill even-odd, and the
  // groups combine in order by the op of each group's first subpath, a Subtract first
  // starting from the whole canvas. One group is one even-odd path, exact; several go through
  // QPainterPath's boolean operations. A PDF import makes nested clips Intersect groups,
  // which one even-odd path of every subpath turned into a 1 px ring or nothing (#831).
  QPainterPath combined_mask_path(const VectorPath& path) const {
    std::vector<std::pair<std::size_t, std::size_t>> runs;
    for (std::size_t i = 0; i < path.subpaths.size();) {
      std::size_t j = i + 1;
      while (j < path.subpaths.size() && path.subpaths[j].shape_group == path.subpaths[i].shape_group) {
        ++j;
      }
      runs.emplace_back(i, j);
      i = j;
    }
    const auto run_path = [&path](std::pair<std::size_t, std::size_t> run) {
      VectorPath group;
      group.subpaths.assign(path.subpaths.begin() + static_cast<std::ptrdiff_t>(run.first),
                            path.subpaths.begin() + static_cast<std::ptrdiff_t>(run.second));
      return painter_path(group);
    };
    if (runs.size() <= 1 && (runs.empty() || path.subpaths.front().op != PathCombineOp::Subtract)) {
      return painter_path(path);
    }
    QPainterPath result;
    for (std::size_t index = 0; index < runs.size(); ++index) {
      const QPainterPath group = run_path(runs[index]);
      const auto op = path.subpaths[runs[index].first].op;
      if (index == 0) {
        result = op == PathCombineOp::Subtract ? canvas_path().subtracted(group) : group;
        continue;
      }
      switch (op) {
        case PathCombineOp::Add:
          result = result.united(group);
          break;
        case PathCombineOp::Subtract:
          result = result.subtracted(group);
          break;
        case PathCombineOp::Intersect:
          result = result.intersected(group);
          break;
        case PathCombineOp::Xor:
          result = result.subtracted(group).united(group.subtracted(result));
          break;
      }
    }
    return result;
  }

  QPainterPath vector_mask_clip(const LayerVectorMask& mask) const {
    QPainterPath clip = combined_mask_path(mask.path);
    if (mask.inverted) {
      if (clip.fillRule() == Qt::OddEvenFill) {
        // One even-odd group: the canvas around it, curves kept exact.
        QPainterPath inverted = canvas_path();
        inverted.setFillRule(Qt::OddEvenFill);
        inverted.addPath(clip);
        return inverted;
      }
      return canvas_path().subtracted(clip);
    }
    return clip;
  }

  void apply_vector_mask(const Layer& layer) {
    if (const auto* mask = layer.vector_mask(); mask != nullptr && !mask->disabled) {
      painter.setClipPath(vector_mask_clip(*mask), Qt::IntersectClip);
    }
  }

  // --- representability (the PDF-only additions to the shared checks) ---

  static bool raster_mask_applies(const Layer& layer) {
    return layer.mask().has_value() && !layer.mask()->disabled && !layer.mask()->pixels.empty();
  }

  // The shape itself can be a path; its raster mask is a separate question.
  bool shape_paintable(const Layer& layer) const {
    if (!vector_export::shape_layer_exportable_as_vector(layer, document.metadata().patterns)) {
      return false;
    }
    const auto& shape = *layer.vector_shape();
    // A pattern pen has no clean opacity/alignment story; bake it.
    return !(shape.stroke.enabled && shape.stroke.content.kind == VectorFillKind::Pattern);
  }

  bool vector_representable(const Layer& layer) const {
    // Drawn inline: Qt's PDF engine writes no soft masks (a group carries one).
    return shape_paintable(layer) && !raster_mask_applies(layer);
  }

  static bool text_paintable(const Layer& layer) {
    if (!layer_is_text(layer) || !layer.layer_style().empty() || !opacity_is_full(layer.fill_opacity())) {
      return false;
    }
    if (const auto* mask = layer.vector_mask();
        mask != nullptr && (mask->disabled || mask->density != 255 || mask->feather > 0.0001)) {
      return false;
    }
    return true;
  }

  static bool text_representable(const Layer& layer) { return text_paintable(layer) && !raster_mask_applies(layer); }

  bool group_representable(const Layer& group) const {
    // Drawn inline, its children straight onto the page: a group's own opacity, blend or
    // mask cannot wrap them there (a transparency group can, see defer_as_group).
    return vector_export::group_exportable(group) && opacity_is_full(group.opacity()) &&
           (group.blend_mode() == BlendMode::Normal || group.blend_mode() == BlendMode::PassThrough) &&
           !raster_mask_applies(group);
  }

  bool blend_expressible(BlendMode mode) const {
    return mode == BlendMode::Normal || (groups != nullptr && pdf_blend_mode_name(mode) != nullptr);
  }

  // --- transparency groups ---

  // The layer's raster mask as the group's soft mask: density and feather folded in,
  // cropped to the canvas. A mask that is one value everywhere it can show comes back as
  // that value alone.
  struct GroupMask {
    std::optional<pdf::TransparencyGroupMask> mask;
    double constant{1.0};
  };
  GroupMask group_mask(const Layer& layer) const {
    GroupMask result;
    const auto& mask = *layer.mask();
    const LayerMaskParts raster_only{true, false};
    Rect area = mask.bounds;
    if (const auto feathered = feathered_layer_mask(layer); feathered != nullptr) {
      area = Rect{mask.bounds.x + feathered->offset_x, mask.bounds.y + feathered->offset_y, feathered->pixels.width(),
                  feathered->pixels.height()};
    }
    area = intersect_rect(area, Rect::from_size(document.width(), document.height()));
    // Outside its pixels a mask is its default colour, lifted by the density like the rest.
    const float density = static_cast<float>(mask.density) / 255.0F;
    const float outside = static_cast<float>(mask.default_color) / 255.0F * density + (1.0F - density);
    const auto to_byte = [](float value) {
      return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 255.0F)), 0, 255));
    };
    if (area.empty()) {
      result.constant = outside;
      return result;
    }
    pdf::TransparencyGroupMask out;
    out.width = area.width;
    out.height = area.height;
    out.outside = to_byte(outside);
    out.gray.resize(static_cast<std::size_t>(area.width) * static_cast<std::size_t>(area.height));
    auto* cursor = out.gray.data();
    for (std::int32_t y = 0; y < area.height; ++y) {
      for (std::int32_t x = 0; x < area.width; ++x) {
        *cursor++ = to_byte(layer_mask_alpha_at(layer, area.x + x, area.y + y, mask.bounds, raster_only));
      }
    }
    // Image space is the unit square with y up; the top row sits at area.y.
    const QTransform placed =
        QTransform(area.width, 0.0, 0.0, -static_cast<qreal>(area.height), area.x, area.y + area.height) *
        painter.deviceTransform();
    out.device_matrix = {placed.m11(), placed.m12(), placed.m21(), placed.m22(), placed.dx(), placed.dy()};
    result.mask = std::move(out);
    return result;
  }

  // Decides whether the unit is drawn as a transparency group of its own and, when it is,
  // leaves the marker here and queues the unit, stripped of what the group now carries,
  // for a page of its own. False: draw it inline.
  bool defer_as_group(std::span<const Layer> run) {
    if (groups == nullptr) {
      return false;
    }
    const Layer& base = run.front();
    const bool single = run.size() == 1;
    const bool is_group = base.kind() == LayerKind::Group;
    const bool pass_through = is_group && base.blend_mode() == BlendMode::PassThrough;
    const char* blend_name = pass_through ? "Normal" : pdf_blend_mode_name(base.blend_mode());
    if (blend_name == nullptr) {
      return false;  // a barrier; emit_siblings never sends one here
    }
    bool wrap = !pass_through && base.blend_mode() != BlendMode::Normal;
    bool take_mask = false;
    if (single && is_group && vector_export::group_exportable(base)) {
      take_mask = raster_mask_applies(base);
      // A folder that is not Pass Through composites its layers by themselves first; that
      // only shows when one of them blends in a mode of its own.
      wrap = wrap || take_mask || !opacity_is_full(base.opacity()) ||
             (!pass_through && has_blended_descendant(base));
    } else if (single && layer_is_vector_shape(base) && shape_paintable(base)) {
      take_mask = raster_mask_applies(base);
      const auto& shape = *base.vector_shape();
      const bool stroked = shape.stroke.enabled && shape.stroke.width > 0.0;
      const bool filled =
          shape.fill.kind != VectorFillKind::None && !(shape.stroke.enabled && !shape.stroke.fill_enabled);
      // Fill and stroke under one opacity: a group keeps their overlap from showing twice.
      wrap = wrap || take_mask || (stroked && filled && !opacity_is_full(base.opacity()));
    } else if (single && !is_group && text_paintable(base)) {
      take_mask = raster_mask_applies(base);
      wrap = wrap || take_mask;
    }
    if (!wrap) {
      return false;
    }

    pdf::TransparencyGroup group;
    group.id = groups->next_id++;
    group.blend_mode = blend_name;
    group.opacity = std::clamp(static_cast<double>(base.opacity()), 0.0, 1.0);
    // A Pass Through folder's layers blend with what is behind the folder.
    group.isolated = !pass_through;
    DeferredGroup pending;
    pending.id = group.id;
    pending.run.assign(run.begin(), run.end());
    Layer& copy = pending.run.front();
    copy.set_visible(true);
    copy.set_opacity(1.0F);
    if (!pass_through) {
      copy.set_blend_mode(BlendMode::Normal);
    }
    if (take_mask) {
      auto mask = group_mask(base);
      group.opacity *= mask.constant;
      group.mask = std::move(mask.mask);
      copy.clear_mask();
    }
    // The marker: one fill in the colour that names the group. Nothing of it is left in
    // the file; the pass replaces it with the group's Do.
    const auto color = pdf::transparency_marker_color(group.id);
    groups->plan.groups.push_back(std::move(group));
    deferred.push_back(std::move(pending));
    painter.save();
    painter.setOpacity(1.0);
    painter.setPen(Qt::NoPen);
    painter.fillRect(QRectF(0.0, 0.0, 1.0, 1.0), QColor::fromRgba64(color.red, color.green, color.blue, 65535));
    painter.restore();
    return true;
  }

  // Paints every queued unit on a page of its own; a unit may queue more (a masked folder
  // inside a blended one).
  void paint_deferred_groups() {
    while (!deferred.empty()) {
      const DeferredGroup pending = std::move(deferred.front());
      deferred.pop_front();
      if (groups->writer == nullptr || !groups->writer->newPage()) {
        throw std::runtime_error("The PDF file could not start a new page.");
      }
      groups->plan.pages.push_back(pending.id);
      emit_unit_inline(std::span<const Layer>(pending.run.data(), pending.run.size()));
    }
  }

  // --- why a layer became an image (the notes shown after the save) ---

  // A layer style or a fill opacity is the usual reason, whatever the kind of layer.
  static QString common_flatten_reason(const Layer& layer) {
    if (!layer.layer_style().empty()) {
      return QCoreApplication::translate("QObject", "layer style");
    }
    if (!opacity_is_full(layer.fill_opacity())) {
      return QCoreApplication::translate("QObject", "fill opacity");
    }
    return QString();
  }

  QString group_flatten_reason(const Layer& group) const {
    if (const auto reason = common_flatten_reason(group); !reason.isEmpty()) {
      return reason;
    }
    if (!vector_export::group_exportable(group)) {
      return QCoreApplication::translate("QObject", "mask settings");
    }
    // Only without transparency groups: with them a folder's opacity, blend and mask stay.
    return QCoreApplication::translate("QObject", "opacity, blend mode or layer mask");
  }

  QString shape_flatten_reason(const Layer& layer) const {
    if (const auto reason = common_flatten_reason(layer); !reason.isEmpty()) {
      return reason;
    }
    if (shape_paintable(layer)) {
      return QCoreApplication::translate("QObject", "opacity, blend mode or layer mask");
    }
    return QCoreApplication::translate("QObject", "shape features PDF export cannot keep as a path");
  }

  static QString text_flatten_reason(const Layer& layer, const std::string& note) {
    if (!note.empty()) {
      return QString::fromStdString(note);
    }
    if (const auto reason = common_flatten_reason(layer); !reason.isEmpty()) {
      return reason;
    }
    if (text_paintable(layer)) {
      return QCoreApplication::translate("QObject", "opacity, blend mode or layer mask");
    }
    return QCoreApplication::translate("QObject", "text features PDF export cannot keep as text");
  }

  // --- emission ---

  void emit_vector_layer(const Layer& layer) {
    const auto& shape = *layer.vector_shape();
    painter.save();
    painter.setOpacity(layer.opacity());
    apply_vector_mask(layer);

    std::vector<QPainterPath> paths;
    if (shape.path.empty()) {
      // Fill layer: the empty path covers the whole canvas.
      QPainterPath canvas;
      canvas.addRect(0.0, 0.0, static_cast<qreal>(document.width()), static_cast<qreal>(document.height()));
      paths.push_back(canvas);
    } else if (vector_export::classify_combine(shape.path) == vector_export::CombineExport::SeparatePaths) {
      // Overlapping Add groups: one path per group, exact because the paint is opaque.
      for (const auto& group : vector_export::split_shape_groups(shape.path)) {
        paths.push_back(painter_path(group));
      }
    } else {
      paths.push_back(painter_path(shape.path));
    }

    const QBrush fill =
        shape.stroke.enabled && !shape.stroke.fill_enabled ? QBrush(Qt::NoBrush) : brush_for(shape.fill, shape.path);
    const bool stroked = shape.stroke.enabled && shape.stroke.width > 0.0;
    for (const auto& path : paths) {
      if (stroked && shape.stroke.alignment == VectorStrokeAlignment::Outside) {
        // The outside half: a double-width stroke under an opaque fill (representability
        // guarantees the fill covers the inner half).
        painter.strokePath(path, pen_for(shape.stroke, shape.path, 2.0));
      }
      if (fill.style() != Qt::NoBrush) {
        painter.fillPath(path, fill);
      }
      if (stroked && shape.stroke.alignment == VectorStrokeAlignment::Center) {
        painter.strokePath(path, pen_for(shape.stroke, shape.path, 1.0));
      } else if (stroked && shape.stroke.alignment == VectorStrokeAlignment::Inside) {
        painter.save();
        painter.setClipPath(path, Qt::IntersectClip);
        painter.strokePath(path, pen_for(shape.stroke, shape.path, 2.0));
        painter.restore();
      }
    }
    painter.restore();
  }

  // Draws the layer as real text. `note` receives why it could not be (the caller names it
  // in the flatten notice) or, after a draw in a substitute face, the substitution to report.
  bool emit_text_layer(const Layer& layer, std::string& note) {
    painter.save();
    painter.setOpacity(layer.opacity());
    apply_vector_mask(layer);
    const bool drawn = draw_text_layer_to_painter(layer, painter, options.missing_fonts_as_images, &note);
    painter.restore();
    text_drawn = text_drawn || drawn;
    return drawn;
  }

  // Flattens `layers` (bottom..top slice of one sibling list) through the real
  // compositor into one cropped image drawn at `opacity`.
  void emit_raster_chunk(std::vector<Layer> layers, double opacity) {
    Document scratch(document.width(), document.height(), PixelFormat::rgba8());
    scratch.metadata().patterns = document.metadata().patterns;
    scratch.set_global_light(document.metadata().global_light);
    // Only the chunk's own render area composites: a canvas-sized flatten per layer cost
    // over a second each on a grid of scanned pages (docs/pdf-performance.md).
    Rect area;
    for (auto& layer : layers) {
      area = unite_rect(area, layer_render_bounds(std::as_const(layer)));
      scratch.add_layer(std::move(layer));
    }
    const auto flatten_started = std::chrono::steady_clock::now();
    area = intersect_rect(area, Rect::from_size(document.width(), document.height()));
    if (area.empty()) {
      return;
    }
    const auto pixels = flatten_area_in_bands(scratch, area);
    auto bounds = vector_export::opaque_bounds(pixels);
    if (!bounds.has_value()) {
      return;  // nothing visible, nothing to embed
    }
    QImage image = display_qimage_from_pixel_buffer(vector_export::crop_pixels(pixels, *bounds));
    // Downsampling: Qt's engine embeds the image at its own pixel size, drawn into the
    // same rectangle of the page.
    if (const QSize resampled = pdf_detail::downsampled_size(image.width(), image.height(),
                                                             pdf_detail::document_page_pixels_per_inch(document),
                                                             options.downsample_ppi);
        resampled != image.size()) {
      image = pdf_detail::resampled_page_image(image, resampled);
    }
    bounds->x += area.x;
    bounds->y += area.y;
    log_ui_profile("pdf_export.raster_chunk_flatten",
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - flatten_started).count());
    const UiProfileScope profile_scope("pdf_export.raster_chunk_draw");
    painter.save();
    painter.setOpacity(opacity);
    painter.drawImage(QRectF(bounds->x, bounds->y, bounds->width, bounds->height), image);
    painter.restore();
  }

  // One layer (or clip run) rasterized on its own: bake with Normal/full opacity, then
  // reapply the opacity on the image so it still composites correctly against what's
  // below. `why` names the feature that forced the bake (empty for plain pixel layers,
  // whose image form loses nothing).
  void emit_raster_unit(std::span<const Layer> run, const QString& why) {
    const Layer& base = run.front();
    std::vector<Layer> copies;
    copies.reserve(run.size());
    for (const auto& member : run) {
      copies.push_back(member);
    }
    copies.front().set_visible(true);
    copies.front().set_opacity(1.0F);
    copies.front().set_blend_mode(BlendMode::Normal);
    if (!why.isEmpty()) {
      notice(QCoreApplication::translate("QObject", "'%1' was flattened to an image for PDF export (%2)")
                 .arg(QString::fromStdString(base.name()), why)
                 .toStdString());
    }
    emit_raster_chunk(std::move(copies), base.opacity());
  }

  void emit_group(const Layer& group) {
    if (!group_representable(group)) {
      emit_raster_unit(std::span<const Layer>(&group, 1), group_flatten_reason(group));
      return;
    }
    painter.save();
    apply_vector_mask(group);
    emit_siblings(group.children());
    painter.restore();
  }

  // Hidden layers have no PDF form: drop them (and the clipped run a hidden base owns)
  // before the walk so they neither paint nor count as barriers.
  static std::vector<Layer> visible_siblings(const std::vector<Layer>& siblings) {
    std::vector<Layer> visible;
    visible.reserve(siblings.size());
    bool skipping_clipped_run = false;
    for (const auto& layer : siblings) {
      if (layer.clipped()) {
        if (!skipping_clipped_run && layer.visible()) {
          visible.push_back(layer);
        }
        continue;
      }
      skipping_clipped_run = !layer.visible();
      if (layer.visible()) {
        visible.push_back(layer);
      }
    }
    return visible;
  }

  void emit_siblings(const std::vector<Layer>& all_siblings) {
    const bool all_visible = std::all_of(all_siblings.begin(), all_siblings.end(),
                                         [](const Layer& layer) { return layer.visible(); });
    const std::vector<Layer> filtered = all_visible ? std::vector<Layer>{} : visible_siblings(all_siblings);
    const std::vector<Layer>& siblings = all_visible ? all_siblings : filtered;

    const auto units = vector_export::build_units(siblings);
    std::size_t barrier_end = 0;
    for (std::size_t i = 0; i < units.size(); ++i) {
      if (vector_export::unit_is_barrier(siblings, units[i],
                                         [this](BlendMode mode) { return blend_expressible(mode); })) {
        barrier_end = i + 1;
      }
    }
    std::size_t resume_at = 0;
    if (barrier_end > 0) {
      std::vector<Layer> chunk(siblings.begin(),
                               siblings.begin() + static_cast<std::ptrdiff_t>(units[barrier_end - 1].end));
      std::string names;
      for (const auto& layer : chunk) {
        if (!names.empty()) {
          names += ", ";
        }
        names += layer.name();
      }
      notice(QCoreApplication::translate("QObject", "Merged into one flattened image for PDF export (%1): %2")
                 .arg(QCoreApplication::translate("QObject", "adjustment layers, or blend modes PDF does not have"),
                      QString::fromStdString(names))
                 .toStdString());
      emit_raster_chunk(std::move(chunk), 1.0);
      resume_at = barrier_end;
    }
    for (std::size_t i = resume_at; i < units.size(); ++i) {
      const auto& unit = units[i];
      const std::span<const Layer> run(siblings.data() + unit.begin, unit.end - unit.begin);
      if (!defer_as_group(run)) {
        emit_unit_inline(run);
      }
    }
  }

  // One unit drawn where the painter is, as itself.
  void emit_unit_inline(std::span<const Layer> run) {
    const Layer& base = run.front();
    if (run.size() > 1) {
      emit_raster_unit(run, QCoreApplication::translate("QObject", "clipping mask"));
      return;
    }
    if (base.kind() == LayerKind::Group) {
      emit_group(base);
      return;
    }
    if (layer_is_vector_shape(base)) {
      if (vector_representable(base)) {
        emit_vector_layer(base);
      } else {
        emit_raster_unit(run, shape_flatten_reason(base));
      }
      return;
    }
    if (layer_is_text(base)) {
      std::string note;
      if (text_representable(base) && emit_text_layer(base, note)) {
        if (!note.empty()) {
          notice("'" + base.name() + "' " + note);
        }
        return;
      }
      emit_raster_unit(run, text_flatten_reason(base, note));
      return;
    }
    // Pixel, smart-object, and everything else: an image is their natural PDF form.
    // Styles and masks bake in silently; the pixels were never anything else.
    emit_raster_unit(run, QString());
  }

  void run() {
    emit_siblings(document.layers());
    if (groups != nullptr) {
      paint_deferred_groups();
    }
  }
};

}  // namespace

void paint_editable_document(QPainter& painter, const Document& document, const PdfExportOptions& options,
                             std::vector<std::string>* notices, bool* text_drawn, EditablePdfGroups* groups) {
  if (document_has_compound_vectors(document)) {
    paint_editable_document(painter, expand_compound_vectors(document, true), options, notices, text_drawn, groups);
    return;
  }
  if (document.width() <= 0 || document.height() <= 0) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  painter.setRenderHint(QPainter::LosslessImageRendering, options.lossless);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.setRenderHint(QPainter::Antialiasing, true);
  // Window = the document's pixel grid, mapped onto the whole page: every layer draws in
  // document coordinates and the page (already sized pixels / PPI) takes care of the
  // physical size, including the 14400 pt cap shrink.
  painter.setWindow(QRect(0, 0, document.width(), document.height()));

  if (groups != nullptr) {
    groups->plan.pages.push_back(std::nullopt);  // the page the caller began
  }
  Writer layer_writer{document, notices, painter, options, groups, false, {}};
  layer_writer.run();
  if (text_drawn != nullptr && layer_writer.text_drawn) {
    *text_drawn = true;
  }
}

void write_editable_pdf_document_file(const Document& document, const QString& path, const PdfExportOptions& options,
                                      std::vector<std::string>* notices) {
  if (document.width() <= 0 || document.height() <= 0) {
    throw std::runtime_error("The document could not be rendered for PDF export.");
  }
  // With transparency groups first; should the pass over Qt's file ever refuse it, once
  // more under the flatten rules, which need no pass.
  for (const bool with_groups : {options.transparency_groups, false}) {
    std::vector<std::string> attempt_notices;
    QtPdfOutput output(path);
    QPdfWriter writer(output.device());
    configure_document_page(writer, document);

    QPainter painter;
    if (!painter.begin(&writer)) {
      throw std::runtime_error("The PDF file could not be opened for writing.");
    }
    bool text_drawn = false;
    EditablePdfGroups groups{&writer};
    paint_editable_document(painter, document, options, &attempt_notices, &text_drawn,
                            with_groups ? &groups : nullptr);
    painter.end();
    // The text pass rewrites glyph runs; a file with no text has none, and reading a large
    // image-only file back just to find that out is slow.
    if (output.commit(text_drawn, with_groups ? &groups.plan : nullptr)) {
      append_export_notices(notices, std::move(attempt_notices));
      return;
    }
  }
  throw std::runtime_error("The PDF file could not be written.");
}

void append_export_notices(std::vector<std::string>* notices, std::vector<std::string> more) {
  if (notices == nullptr) {
    return;
  }
  for (auto& notice : more) {
    if (std::find(notices->begin(), notices->end(), notice) == notices->end()) {
      notices->push_back(std::move(notice));
    }
  }
}

QtPdfOutput::QtPdfOutput(const QString& path) : replacement_(to_filesystem_path(path)) {
  file_.setFileName(to_qstring(replacement_.temporary_path()));
  if (!file_.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    throw std::runtime_error("The PDF file could not be opened for writing.");
  }
}

bool QtPdfOutput::commit(bool merge_text, const pdf::TransparencyPlan* groups) {
  // QPdfEngine never reports a failed write (a full disk), but QFile records it.
  const bool flushed = file_.flush();
  const bool written = flushed && file_.error() == QFileDevice::NoError;
  file_.close();
  if (!written || file_.error() != QFileDevice::NoError) {
    throw std::runtime_error("The PDF file could not be written.");
  }
  if (!apply_qt_pdf_post_passes(file_.fileName(), merge_text, groups)) {
    return false;
  }
  replacement_.commit("The PDF file could not be written.");
  return true;
}

bool apply_qt_pdf_post_passes(const QString& path, bool merge_text, const pdf::TransparencyPlan* groups) {
  const bool has_groups = groups != nullptr && !groups->empty();
  if (!merge_text && !has_groups) {
    // A plan without groups lists one page per page Qt wrote: nothing to take out.
    return true;
  }
  const UiProfileScope profile_scope("pdf_export.post_passes");
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return !has_groups;
  }
  const QByteArray written = file.readAll();
  file.close();
  std::vector<std::uint8_t> bytes(written.begin(), written.end());
  // Qt wrote every glyph as its own Tj; fold each line of text back into one TJ run so
  // importers see words, not letters (formats/pdf_text_merge.hpp). A file that does not
  // match that pass's expectations is left as Qt wrote it. It runs first: it knows the
  // pages Qt wrote, and the group pages are still pages.
  bool changed = merge_text && pdf::merge_glyph_runs_in_qt_pdf(bytes);
  if (has_groups) {
    // The pages painted for a group become transparency groups
    // (formats/pdf_transparency_groups.hpp). A file left with those pages would be wrong,
    // so a refusal is the caller's to handle.
    if (!pdf::apply_transparency_groups(bytes, *groups)) {
      return false;
    }
    changed = true;
  }
  if (!changed) {
    return true;
  }
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    throw std::runtime_error("The PDF file could not be rewritten after export.");
  }
  const auto size = static_cast<qint64>(bytes.size());
  const bool rewritten = file.write(reinterpret_cast<const char*>(bytes.data()), size) == size && file.flush();
  file.close();
  if (!rewritten || file.error() != QFileDevice::NoError) {
    throw std::runtime_error("The PDF file could not be rewritten after export.");
  }
  return true;
}

}  // namespace patchy::ui::pdf_detail
