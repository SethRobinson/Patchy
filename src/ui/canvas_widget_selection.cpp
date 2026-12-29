// CanvasWidget's selection implementation, split out of canvas_widget.cpp: the
// per-tool combine-mode machinery and marquee/feather/antialias options, the
// Select-menu commands (select all/invert/clear/reselect) and Quick Mask
// enter/exit/fill, the selection region operations (expand/contract/border/
// grow/similar, layer-opaque and layer-mask selects, grayscale round-trips),
// the marching-ants outline cache and selection overlay, the marquee/lasso
// mask builders, and the selection combine/snapshot/history plumbing. Pure
// function moves from canvas_widget.cpp; behavior must stay identical.

#include "ui/canvas_widget.hpp"
#include "ui/quick_mask_trace.hpp"

#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "core/pixel_depth.hpp"
#include "core/pixel_tools.hpp"
#include "core/selection_modify.hpp"
#include "core/smart_object.hpp"
#include "ui/canvas_brush_panel.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/selection_mask_ops.hpp"
#include "ui/tool_modifier_style.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/selection_outline.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPoint>
#include <QPointF>
#include <QPolygon>
#include <QPolygonF>
#include <QRect>
#include <QRectF>
#include <QRegion>
#include <QRgb>
#include <QSize>
#include <QString>
#include <Qt>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

QRect rect_from_anchor_and_size(QPoint anchor, int signed_width, int signed_height) {
  const auto width = std::max(1, std::abs(signed_width));
  const auto height = std::max(1, std::abs(signed_height));
  const auto x = signed_width < 0 ? anchor.x() - width : anchor.x();
  const auto y = signed_height < 0 ? anchor.y() - height : anchor.y();
  return QRect(x, y, width, height);
}

QPoint edge_clamped_document_point(const Document& document, QPoint point) {
  return QPoint(std::clamp(point.x(), 0, std::max(0, document.width())),
                std::clamp(point.y(), 0, std::max(0, document.height())));
}

QImage alpha_from_painted_image(const QImage& painted) {
  QImage alpha(painted.size(), QImage::Format_Grayscale8);
  alpha.fill(0);
  const auto source = painted.convertToFormat(QImage::Format_ARGB32);
  for (int y = 0; y < source.height(); ++y) {
    const auto* src = reinterpret_cast<const QRgb*>(source.constScanLine(y));
    auto* dst = alpha.scanLine(y);
    for (int x = 0; x < source.width(); ++x) {
      dst[x] = static_cast<std::uint8_t>(qAlpha(src[x]));
    }
  }
  return alpha;
}

QImage shape_mask_from_path(const QPainterPath& path, QRect bounds, int feather_radius, bool antialias) {
  bounds = bounds.normalized();
  if (bounds.isEmpty()) {
    return {};
  }

  QImage painted(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  painted.fill(Qt::transparent);
  QPainter painter(&painted);
  painter.setRenderHint(QPainter::Antialiasing, antialias);
  painter.translate(-bounds.topLeft());
  painter.fillPath(path, Qt::white);
  painter.end();

  auto mask = alpha_from_painted_image(painted);
  if (feather_radius > 0) {
    mask = feather_blur_mask(std::move(mask), feather_radius);
  }
  return mask;
}

QImage rectangle_selection_mask(QRect rect, QRect bounds, int feather_radius) {
  bounds = bounds.normalized();
  rect = rect.normalized();
  if (rect.isEmpty() || bounds.isEmpty()) {
    return {};
  }

  QPainterPath path;
  path.addRect(QRectF(rect));
  return shape_mask_from_path(path, bounds, feather_radius, feather_radius > 0);
}

}  // namespace

QRegion CanvasWidget::selection_region_from_mask(const QImage& mask, QRect bounds,
                                                 std::uint8_t minimum_alpha) const {
  return selection_fast_paths_ ? region_from_alpha_mask(mask, bounds, minimum_alpha)
                               : region_from_alpha_mask_reference(mask, bounds, minimum_alpha);
}

bool CanvasWidget::selection_mask_has_partial_alpha(const QImage& mask) const {
  return selection_fast_paths_ ? mask_has_partial_alpha(mask) : mask_has_partial_alpha_reference(mask);
}

int CanvasWidget::selection_tool_index(CanvasTool tool) noexcept {
  switch (tool) {
    case CanvasTool::Marquee:
      return 0;
    case CanvasTool::EllipticalMarquee:
      return 1;
    case CanvasTool::Lasso:
      return 2;
    case CanvasTool::MagneticLasso:
      return 3;
    case CanvasTool::MagicWand:
      return 4;
    case CanvasTool::QuickSelect:
      return 5;
    case CanvasTool::PatchTool:
      return 6;
    case CanvasTool::ObjectSelect:
      return 7;
    case CanvasTool::PolygonLasso:
      return 8;
    case CanvasTool::ContentAwareMove:
      return 9;
    case CanvasTool::SelectionBrush:
      return 10;
    default:
      return -1;
  }
}

void CanvasWidget::set_selection_mode(SelectionMode mode) noexcept {
  selection_mode_ = mode;
  if (const auto index = selection_tool_index(tool_); index >= 0) {
    selection_modes_per_tool_[static_cast<std::size_t>(index)] = mode;
  }
  // Reflect the new combine mode in the cursor badge right away.
  update_tool_cursor();
  notify_selection_mode_changed();
}

CanvasWidget::SelectionMode CanvasWidget::selection_mode() const noexcept {
  return selection_mode_;
}

CanvasWidget::SelectionMode CanvasWidget::effective_selection_mode() const noexcept {
  return selection_operation(QApplication::keyboardModifiers());
}

CanvasWidget::SelectionMode CanvasWidget::selection_mode_for_tool(CanvasTool tool) const noexcept {
  const auto index = selection_tool_index(tool);
  return index >= 0 ? selection_modes_per_tool_[static_cast<std::size_t>(index)] : SelectionMode::Replace;
}

void CanvasWidget::set_selection_mode_for_tool(CanvasTool tool, SelectionMode mode) noexcept {
  const auto index = selection_tool_index(tool);
  if (index < 0) {
    return;
  }
  selection_modes_per_tool_[static_cast<std::size_t>(index)] = mode;
  if (tool_ == tool) {
    selection_mode_ = mode;
    update_tool_cursor();
    notify_selection_mode_changed();
  }
}

void CanvasWidget::notify_selection_mode_changed() {
  // Reports the tool's stored combine mode (tool switch / explicit mode choice).
  // The live Shift/Alt override is reported separately from the key event filter,
  // so a stale global modifier state can never mask an explicit choice.
  if (selection_mode_changed_callback_) {
    selection_mode_changed_callback_(selection_mode_);
  }
}

void CanvasWidget::set_marquee_style(MarqueeStyle style) noexcept {
  marquee_style_ = style;
}

CanvasWidget::MarqueeStyle CanvasWidget::marquee_style() const noexcept {
  return marquee_style_;
}

void CanvasWidget::set_marquee_fixed_size(int width, int height) noexcept {
  marquee_fixed_size_ = QSize(std::clamp(width, 1, 30000), std::clamp(height, 1, 30000));
}

QSize CanvasWidget::marquee_fixed_size() const noexcept {
  return marquee_fixed_size_;
}

void CanvasWidget::set_marquee_corner_radius(int pixels) noexcept {
  marquee_corner_radius_ = std::clamp(pixels, 0, 512);
}

int CanvasWidget::marquee_corner_radius() const noexcept {
  return marquee_corner_radius_;
}

void CanvasWidget::set_selection_feather_radius(int pixels) noexcept {
  selection_feather_radius_ = std::clamp(pixels, 0, kMaxSelectionFeatherRadius);
}

int CanvasWidget::selection_feather_radius() const noexcept {
  return selection_feather_radius_;
}

void CanvasWidget::set_selection_antialias(bool enabled) noexcept {
  selection_antialias_ = enabled;
}

bool CanvasWidget::selection_antialias() const noexcept {
  return selection_antialias_;
}

void CanvasWidget::select_all() {
  if (document_ == nullptr) {
    return;
  }
  // With the active layer on an artboard, All is that artboard (Photoshop; docs/artboards.md,
  // "Feature interactions").
  QRect all(0, 0, document_->width(), document_->height());
  if (const auto active = document_->active_layer_id(); active.has_value()) {
    if (const auto* artboard = artboard_owning_layer(std::as_const(*document_), *active); artboard != nullptr) {
      const auto rect = artboard->artboard()->rect;
      all = all.intersected(QRect(rect.x, rect.y, rect.width, rect.height));
    }
  }
  set_selection_from_region(QRegion(all));
  selection_edges_visible_ = true;
  update();
}

void CanvasWidget::invert_selection() {
  if (document_ == nullptr) {
    return;
  }
  if (quick_mask_active_) {
    invert_coverage(quick_mask_pixels_);
    ++quick_mask_revision_;
    refresh_mask_display_image(
        QRegion(QRect(0, 0, document_->width(), document_->height())));
    if (quick_mask_changed_callback_) {
      quick_mask_changed_callback_();
    }
    if (status_callback_) {
      status_callback_(tr("Inverted Quick Mask"));
    }
    update();
    return;
  }
  if (!selection_mask_alpha_.isNull()) {
    // A soft selection (feather, anti-aliased or Object Selection edge) inverts per pixel,
    // 255 - alpha, so the soft edge carries over (GitHub issue 430). Subtracting the region
    // dropped the alpha and left the whole partly selected band unselected.
    auto pixels = selection_as_grayscale();
    invert_coverage(pixels);
    apply_grayscale_to_selection(pixels);
  } else {
    const QRegion canvas_region(QRect(0, 0, document_->width(), document_->height()));
    set_selection_from_region(canvas_region.subtracted(selection_));
  }
  if (status_callback_) {
    status_callback_(tr("Inverted selection"));
  }
  update();
}

void CanvasWidget::clear_selection() {
  if (!selection_.isEmpty()) {
    last_cleared_selection_ = selection_;
    last_cleared_selection_display_region_ = selection_display_region_;
    last_cleared_selection_mask_bounds_ = selection_mask_bounds_;
    last_cleared_selection_mask_alpha_ = selection_mask_alpha_;
    last_cleared_marquee_shape_ = marquee_shape_;
  }
  set_selection_from_region(QRegion());
  selection_edges_visible_ = true;
  update();
}

void CanvasWidget::reselect() {
  if (document_ == nullptr || last_cleared_selection_.isEmpty()) {
    return;
  }
  invalidate_selection_outline();
  selection_ = last_cleared_selection_.intersected(QRect(0, 0, document_->width(), document_->height()));
  selection_display_region_ =
      last_cleared_selection_display_region_.intersected(QRect(0, 0, document_->width(), document_->height()));
  if (selection_display_region_.isEmpty() && !selection_.isEmpty()) {
    selection_display_region_ = selection_;
  }
  selection_mask_bounds_ = last_cleared_selection_mask_bounds_.intersected(QRect(0, 0, document_->width(), document_->height()));
  selection_mask_alpha_ = last_cleared_selection_mask_alpha_;
  marquee_shape_ = last_cleared_marquee_shape_;
  refresh_info_display();
  refresh_after_selection_change();
  if (status_callback_) {
    status_callback_(tr("Reselected previous selection"));
  }
  update();
}

bool CanvasWidget::quick_mask_active() const noexcept {
  return quick_mask_active_;
}

void CanvasWidget::invalidate_quick_mask_display() noexcept {
  mask_display_image_ = QImage();
  mask_display_image_layer_ = 0;
  mask_display_image_channel_ = 0;
  mask_display_image_revision_ = 0;
}

void CanvasWidget::set_quick_mask_selected_areas(bool selected) {
  if (quick_mask_selected_areas_ == selected) {
    return;
  }
  if (quick_mask_active_) {
    commit_pending_pixel_shape();
    finish_quick_mask_edit();
    invert_coverage(quick_mask_pixels_);
    ++quick_mask_revision_;
    invalidate_quick_mask_display();
  }
  quick_mask_selected_areas_ = selected;
  if (quick_mask_active_) {
    update();
    if (quick_mask_changed_callback_) {
      quick_mask_changed_callback_();
    }
  }
}

void CanvasWidget::set_quick_mask_overlay(QColor color, int opacity_percent) {
  if (!color.isValid()) {
    color = quick_mask_overlay_color_;
  }
  color.setAlpha(255);
  const int opacity = std::clamp(opacity_percent, 0, 100);
  if (quick_mask_overlay_color_ == color && quick_mask_overlay_opacity_ == opacity) {
    return;
  }
  quick_mask_overlay_color_ = color;
  quick_mask_overlay_opacity_ = opacity;
  if (quick_mask_active_) {
    // Only the cached overlay depends on these: the mask and its history stay as they are.
    invalidate_quick_mask_display();
    update();
  }
}

QColor CanvasWidget::quick_mask_overlay_color() const noexcept {
  return quick_mask_overlay_color_;
}

int CanvasWidget::quick_mask_overlay_opacity() const noexcept {
  return quick_mask_overlay_opacity_;
}

void CanvasWidget::set_quick_mask_active(bool active) {
  if (quick_mask_active_ == active || document_ == nullptr) {
    return;
  }
  commit_pending_pixel_shape();  // into the target it was drawn for
  if (active) {
    if (layer_edit_target_ == LayerEditTarget::SmartFilterMask) {
      clear_smart_filter_mask_edit_target();
    }
    quick_mask_pixels_ = selection_as_grayscale();
    if (quick_mask_selected_areas_) {
      invert_coverage(quick_mask_pixels_);
    }
    quick_mask_saved_primary_ = primary_color_;
    quick_mask_saved_secondary_ = secondary_color_;
    primary_color_ = Qt::black;
    secondary_color_ = Qt::white;
    quick_mask_active_ = true;
    ++quick_mask_revision_;
    quick_mask_edit_before_.reset();
    quick_mask_edit_label_.clear();
    quick_mask_edit_dirty_ = QRegion();
    // A temporary selection channel is exclusive with saved/component channel
    // viewing. Layer content becomes the target again when Quick Mask exits.
    layer_edit_target_ = LayerEditTarget::Content;
    active_document_channel_id_ = 0;
    mask_display_mode_ = MaskDisplayMode::None;
  } else {
    finish_quick_mask_edit();
    apply_grayscale_to_selection(selection_as_grayscale());
    quick_mask_active_ = false;
    quick_mask_pixels_ = {};
    primary_color_ = quick_mask_saved_primary_;
    secondary_color_ = quick_mask_saved_secondary_;
    quick_mask_edit_before_.reset();
    quick_mask_edit_label_.clear();
    quick_mask_edit_dirty_ = QRegion();
  }
  quick_mask_trace(active ? QStringLiteral("Quick Mask on") : QStringLiteral("Quick Mask off"));
  invalidate_quick_mask_display();
  invalidate_selection_outline();
  refresh_info_display();
  update_tool_cursor();
  update();
  if (quick_mask_changed_callback_) {
    quick_mask_changed_callback_();
  }
}

const PixelBuffer& CanvasWidget::quick_mask_pixels() const noexcept {
  return quick_mask_pixels_;
}

std::uint64_t CanvasWidget::quick_mask_revision() const noexcept {
  return quick_mask_revision_;
}

QRect CanvasWidget::fill_quick_mask(QColor color, QString history_label) {
  if (!quick_mask_active_ || document_ == nullptr ||
      !begin_edit(std::move(history_label))) {
    return {};
  }
  const auto dirty = fill_active_layer_mask(color);
  active_edit_target_changed_impl(QRegion(dirty),
                                  DocumentChangeReason::Immediate);
  return dirty;
}

void CanvasWidget::expand_selection(int pixels) {
  if (document_ == nullptr || selection_.isEmpty() || pixels <= 0) {
    return;
  }
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  set_selection_from_region(expanded_region(selection_, pixels, canvas_rect));
  if (status_callback_) {
    status_callback_(tr("Expanded selection by %1 px").arg(pixels));
  }
  update();
}

void CanvasWidget::contract_selection(int pixels) {
  if (document_ == nullptr || selection_.isEmpty() || pixels <= 0) {
    return;
  }
  pixels = std::clamp(pixels, 0, kMaxSelectionModifyRadius);
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const QRegion canvas_region(canvas_rect);
  const auto padded_canvas_rect = canvas_rect.adjusted(-pixels, -pixels, pixels, pixels);
  const auto outside = QRegion(padded_canvas_rect).subtracted(selection_);
  set_selection_from_region(canvas_region.subtracted(expanded_region(outside, pixels, padded_canvas_rect)));
  if (status_callback_) {
    status_callback_(tr("Contracted selection by %1 px").arg(pixels));
  }
  update();
}

void CanvasWidget::border_selection(int pixels) {
  if (document_ == nullptr || selection_.isEmpty() || pixels <= 0) {
    return;
  }
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const QRegion canvas_region(canvas_rect);
  const auto outside = expanded_region(selection_, pixels, canvas_rect);
  const auto outside_of_selection = canvas_region.subtracted(selection_);
  const auto inside = canvas_region.subtracted(expanded_region(outside_of_selection, pixels, canvas_rect));
  set_selection_from_region(outside.subtracted(inside));
  if (status_callback_) {
    status_callback_(tr("Selected %1 px border").arg(pixels));
  }
  update();
}

// Select > Smooth (GitHub issue 614): a majority vote over a square window on the coverage,
// docs/selection-modify.md. Soft selections go in with their coverage.
void CanvasWidget::smooth_selection(int radius) {
  if (document_ == nullptr || selection_.isEmpty() || radius <= 0) {
    return;
  }
  radius = std::clamp(radius, kMinSelectionSmoothRadius, kMaxSelectionSmoothRadius);
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const auto area = selection_.boundingRect().adjusted(-radius, -radius, radius, radius).intersected(canvas_rect);
  if (area.isEmpty()) {
    return;
  }
  const auto coverage = selection_coverage_buffer(area);
  const auto smoothed =
      smooth_selection_mask(coverage, to_core_rect(area), document_->width(), document_->height(), radius);
  set_selection_from_coverage(area, smoothed);
  if (status_callback_) {
    status_callback_(selection_.isEmpty() ? tr("Smoothing removed the whole selection")
                                          : tr("Smoothed selection by %1 px").arg(radius));
  }
  update();
}

// Select > Feather (GitHub issue 614): the selection's edge softened by `radius` px (decimal).
void CanvasWidget::feather_selection(double radius) {
  if (document_ == nullptr || selection_.isEmpty() || !(radius > 0.0)) {
    return;
  }
  radius = std::clamp(radius, kMinSelectionFeatherCommandRadius, kMaxSelectionFeatherCommandRadius);
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const auto padding = selection_feather_padding(radius);
  const auto area = selection_.boundingRect().adjusted(-padding, -padding, padding, padding).intersected(canvas_rect);
  if (area.isEmpty()) {
    return;
  }
  auto coverage = selection_coverage_buffer(area);
  feather_selection_mask(coverage, radius);
  set_selection_from_coverage(area, coverage);
  if (status_callback_) {
    status_callback_(tr("Feathered selection by %1 px").arg(QLocale().toString(radius, 'g', 6)));
  }
  update();
}

void CanvasWidget::select_layer_opaque_pixels(LayerId layer_id) {
  if (document_ == nullptr) {
    return;
  }
  const auto* layer = document_->find_layer(layer_id);
  if (layer == nullptr || layer->kind() != LayerKind::Pixel) {
    report_status_error(tr("Select a pixel layer first"));
    return;
  }

  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const auto& pixels = layer->pixels();
  const auto layer_bounds = to_qrect(layer->bounds());
  const auto selection_bounds = layer_bounds.intersected(canvas_rect);
  if (selection_bounds.isEmpty() || pixels.empty()) {
    set_selection_from_region({});
  } else {
    QImage alpha(selection_bounds.size(), QImage::Format_Grayscale8);
    const auto channels = static_cast<std::size_t>(pixels.format().channels);
    for (int y = 0; y < selection_bounds.height(); ++y) {
      auto* destination = alpha.scanLine(y);
      const auto source_y = selection_bounds.y() + y - layer_bounds.y();
      const auto source_x = selection_bounds.x() - layer_bounds.x();
      const auto source = pixels.row(source_y);
      if (channels >= 4U && pixels.format().bit_depth != BitDepth::UInt8) {
        // 16/32-bit layers: their alpha at the selection's 8 bits.
        for (int x = 0; x < selection_bounds.width(); ++x) {
          destination[x] = static_cast<std::uint8_t>(std::lround(pixel_alpha_at(pixels, source_x + x, source_y) * 255.0F));
        }
      } else if (channels >= 4U) {
        for (int x = 0; x < selection_bounds.width(); ++x) {
          destination[x] = source[(static_cast<std::size_t>(source_x + x) * channels) + 3U];
        }
      } else {
        std::fill_n(destination, selection_bounds.width(), std::uint8_t{255});
      }
    }
    auto layer_region = selection_region_from_mask(alpha, selection_bounds);
    set_selection_from_mask(std::move(layer_region), selection_bounds, std::move(alpha));
  }
  selection_edges_visible_ = true;
  if (status_callback_) {
    status_callback_(selection_.isEmpty() ? tr("Layer has no opaque pixels") : tr("Selected layer opacity"));
  }
  update();
}

void CanvasWidget::select_layer_mask_pixels(LayerId layer_id) {
  if (document_ == nullptr) {
    return;
  }
  const auto* layer = document_->find_layer(layer_id);
  if (layer == nullptr || !layer->mask().has_value()) {
    report_status_error(tr("Layer has no mask"));
    return;
  }

  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  const auto& mask = *layer->mask();
  const auto stored_bounds = to_qrect(mask.bounds);
  const auto selection_bounds =
      mask.default_color != 0U ? canvas_rect : stored_bounds.intersected(canvas_rect);
  if (selection_bounds.isEmpty()) {
    set_selection_from_region({});
  } else {
    QImage alpha(selection_bounds.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < alpha.height(); ++y) {
      std::fill_n(alpha.scanLine(y), alpha.width(), mask.default_color);
    }
    if (!mask.pixels.empty() && mask.pixels.format().channels == 1U &&
        mask.pixels.format().bit_depth != BitDepth::UInt8) {
      // A 16/32-bit mask: its coverage at the selection's 8 bits.
      const auto copy_bounds = stored_bounds.intersected(selection_bounds);
      for (int y = copy_bounds.top(); y <= copy_bounds.bottom(); ++y) {
        auto* destination = alpha.scanLine(y - selection_bounds.y());
        for (int x = copy_bounds.left(); x <= copy_bounds.right(); ++x) {
          destination[x - selection_bounds.x()] = static_cast<std::uint8_t>(
              std::lround(coverage_at(mask.pixels, x - stored_bounds.x(), y - stored_bounds.y()) * 255.0F));
        }
      }
    } else if (!mask.pixels.empty() && mask.pixels.format() == PixelFormat::gray8()) {
      const auto copy_bounds = stored_bounds.intersected(selection_bounds);
      for (int y = copy_bounds.top(); y <= copy_bounds.bottom(); ++y) {
        const auto source = mask.pixels.row(y - stored_bounds.y());
        auto* destination = alpha.scanLine(y - selection_bounds.y());
        const auto source_x = copy_bounds.x() - stored_bounds.x();
        const auto destination_x = copy_bounds.x() - selection_bounds.x();
        std::copy_n(source.begin() + source_x, copy_bounds.width(), destination + destination_x);
      }
    }
    auto mask_region = selection_region_from_mask(alpha, selection_bounds);
    set_selection_from_mask(std::move(mask_region), selection_bounds, std::move(alpha));
  }
  selection_edges_visible_ = true;
  if (status_callback_) {
    status_callback_(selection_.isEmpty() ? tr("Layer mask has no selected pixels") : tr("Selected layer mask"));
  }
  update();
}

void CanvasWidget::select_active_layer_opaque_pixels() {
  if (document_ == nullptr || !document_->active_layer_id().has_value()) {
    return;
  }
  select_layer_opaque_pixels(*document_->active_layer_id());
}

QRect CanvasWidget::fill_active_layer_mask(QColor color) {
  if (document_ == nullptr) {
    return {};
  }
  const auto clip_selection = selection_clips_grayscale_edits();
  auto affected = clip_selection && selected_document_rect().has_value()
                      ? *selected_document_rect()
                      : QRect(0, 0, document_->width(), document_->height());
  affected = affected.intersected(QRect(0, 0, document_->width(), document_->height()));
  if (affected.isEmpty()) {
    return {};
  }
  auto target = active_grayscale_edit_target(affected);
  if (!target.has_value() || target->pixels == nullptr) {
    return {};
  }

  const auto bounds = target->bounds;
  const auto value = mask_value_from_color(color);
  QRect dirty;
  if (clip_selection && !selection_has_partial_alpha()) {
    const auto selected = selection_.intersected(QRegion(affected));
    for (const auto& rect : selected) {
      const auto clipped = rect.intersected(bounds);
      if (clipped.isEmpty()) {
        continue;
      }
      for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
        for (int x = clipped.left(); x <= clipped.right(); ++x) {
          auto* px = target->pixels->pixel(x - bounds.x(), y - bounds.y());
          blend_mask_at(target->pixels->format(), px, value, 1.0F);
        }
        tick_processing_operation();
      }
      dirty = dirty.united(clipped);
    }
    return dirty;
  }

  for (int y = affected.top(); y <= affected.bottom(); ++y) {
    for (int x = affected.left(); x <= affected.right(); ++x) {
      const QPoint document_point(x, y);
      if (!selection_allows(document_point)) {
        continue;
      }
      auto coverage = 1.0F;
      if (clip_selection) {
        coverage = static_cast<float>(selection_alpha_at(document_point)) / 255.0F;
      }
      if (coverage <= 0.0F) {
        continue;
      }
      auto* px = target->pixels->pixel(x - bounds.x(), y - bounds.y());
      blend_mask_at(target->pixels->format(), px, value, coverage);
      dirty = dirty.united(QRect(document_point, QSize(1, 1)));
    }
    tick_processing_operation();
  }
  return dirty;
}

QRect CanvasWidget::clear_active_layer_mask() {
  return fill_active_layer_mask(Qt::black);
}

PixelBuffer CanvasWidget::selection_as_grayscale() const {
  if (document_ == nullptr) {
    return {};
  }
  if (quick_mask_active_ && !quick_mask_pixels_.empty()) {
    auto selection = quick_mask_pixels_;
    if (quick_mask_selected_areas_) {
      invert_coverage(selection);
    }
    return selection;
  }
  PixelBuffer pixels(document_->width(), document_->height(), PixelFormat::gray8());
  pixels.clear(0);
  if (selection_.isEmpty()) {
    return pixels;
  }

  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  if (!selection_mask_alpha_.isNull()) {
    const QRect image_bounds(selection_mask_bounds_.topLeft(), selection_mask_alpha_.size());
    const auto copy_bounds = image_bounds.intersected(canvas_rect);
    for (int y = copy_bounds.top(); y <= copy_bounds.bottom(); ++y) {
      const auto* source = selection_mask_alpha_.constScanLine(y - image_bounds.y());
      auto destination = pixels.row(y);
      const auto source_x = copy_bounds.x() - image_bounds.x();
      std::copy_n(source + source_x, copy_bounds.width(), destination.begin() + copy_bounds.x());
    }
    return pixels;
  }

  for (const auto& rect : selection_.intersected(canvas_rect)) {
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
      auto row = pixels.row(y);
      std::fill(row.begin() + rect.left(), row.begin() + rect.right() + 1, std::uint8_t{255});
    }
  }
  return pixels;
}

PixelBuffer CanvasWidget::selection_coverage_buffer(QRect rect) const {
  if (rect.isEmpty()) {
    return {};
  }
  PixelBuffer coverage(rect.width(), rect.height(), PixelFormat::gray8());
  coverage.clear(0);
  if (selection_.isEmpty()) {
    return coverage;
  }
  if (!selection_mask_alpha_.isNull()) {
    const QRect image_bounds(selection_mask_bounds_.topLeft(), selection_mask_alpha_.size());
    const auto copy_bounds = image_bounds.intersected(rect);
    for (int y = copy_bounds.top(); y <= copy_bounds.bottom(); ++y) {
      const auto* source =
          selection_mask_alpha_.constScanLine(y - image_bounds.y()) + (copy_bounds.x() - image_bounds.x());
      auto destination = coverage.row(y - rect.y());
      std::copy_n(source, copy_bounds.width(), destination.begin() + (copy_bounds.x() - rect.x()));
    }
    return coverage;
  }
  for (const auto& run : selection_.intersected(rect)) {
    for (int y = run.top(); y <= run.bottom(); ++y) {
      auto row = coverage.row(y - rect.y());
      std::fill(row.begin() + (run.left() - rect.x()), row.begin() + (run.right() - rect.x() + 1), std::uint8_t{255});
    }
  }
  return coverage;
}

void CanvasWidget::set_selection_from_coverage(QRect bounds, const PixelBuffer& coverage) {
  if (bounds.isEmpty() || coverage.format() != PixelFormat::gray8() || coverage.width() != bounds.width() ||
      coverage.height() != bounds.height()) {
    set_selection_from_mask(QRegion(), QRect(), QImage());
    return;
  }
  QImage alpha(bounds.size(), QImage::Format_Grayscale8);
  for (int y = 0; y < bounds.height(); ++y) {
    const auto row = coverage.row(y);
    std::copy(row.begin(), row.end(), alpha.scanLine(y));
  }
  auto region = selection_region_from_mask(alpha, bounds);
  set_selection_from_mask(std::move(region), bounds, std::move(alpha));
}

void CanvasWidget::apply_grayscale_to_selection(const PixelBuffer& pixels) {
  if (document_ == nullptr || pixels.format() != PixelFormat::gray8() ||
      pixels.width() != document_->width() || pixels.height() != document_->height()) {
    return;
  }
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  if (selection_fast_paths_) {
    // A row copy, then the spans through the shared scanner (the same rectangles the
    // per-pixel walk below finds).
    auto alpha = selection_alpha_from_gray8(pixels);
    auto region = selection_region_from_mask(alpha, canvas_rect);
    set_selection_from_mask(std::move(region), canvas_rect, std::move(alpha));
    return;
  }
  QImage alpha(document_->width(), document_->height(), QImage::Format_Grayscale8);
  std::vector<QRect> runs;
  for (int y = 0; y < document_->height(); ++y) {
    const auto source = pixels.row(y);
    auto* destination = alpha.scanLine(y);
    std::copy(source.begin(), source.end(), destination);
    int run_start = -1;
    for (int x = 0; x < document_->width(); ++x) {
      if (source[static_cast<std::size_t>(x)] != 0U && run_start < 0) {
        run_start = x;
      }
      if ((source[static_cast<std::size_t>(x)] == 0U || x + 1 == document_->width()) && run_start >= 0) {
        const auto run_end = source[static_cast<std::size_t>(x)] == 0U ? x : x + 1;
        runs.emplace_back(run_start, y, run_end - run_start, 1);
        run_start = -1;
      }
    }
  }
  QRegion region;
  if (!runs.empty()) {
    region.setRects(runs.data(), static_cast<int>(runs.size()));
  }
  set_selection_from_mask(std::move(region), QRect(0, 0, document_->width(), document_->height()),
                          std::move(alpha));
}

void CanvasWidget::replace_selection_from_grayscale(const PixelBuffer& pixels, QString history_label) {
  const auto before = capture_selection_snapshot();
  apply_grayscale_to_selection(pixels);
  record_selection_history(std::move(history_label), before);
  refresh_info_display();
  update();
}

void CanvasWidget::grow_selection() {
  if (document_ == nullptr || selection_.isEmpty()) {
    report_status_error(tr("Make a selection before growing"));
    return;
  }

  wait_for_move_commit_job();  // exact pixels: a deferred Move commit may still be rendering
  ensure_render_cache();
  if (render_cache_.isNull()) {
    return;
  }

  const auto& flattened = render_cache_;
  const auto width = flattened.width();
  const auto height = flattened.height();
  const auto total_pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  const auto pixel = [&flattened](int x, int y) {
    return flattened.constScanLine(y) + static_cast<std::size_t>(x) * 4U;
  };

  std::array<std::int64_t, 4> sum = {0, 0, 0, 0};
  std::int64_t sample_count = 0;
  for (const auto& rect : selection_) {
    const auto clipped = rect.intersected(QRect(0, 0, width, height));
    for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
      for (int x = clipped.left(); x <= clipped.right(); ++x) {
        const auto* color = pixel(x, y);
        sum[0] += color[0];
        sum[1] += color[1];
        sum[2] += color[2];
        sum[3] += color[3];
        ++sample_count;
      }
    }
  }
  if (sample_count <= 0) {
    return;
  }

  const std::array<std::uint8_t, 4> target = {static_cast<std::uint8_t>(sum[0] / sample_count),
                                              static_cast<std::uint8_t>(sum[1] / sample_count),
                                              static_cast<std::uint8_t>(sum[2] / sample_count),
                                              static_cast<std::uint8_t>(sum[3] / sample_count)};
  const auto matches = [&](int x, int y) {
    return patchy::color_within_tolerance(pixel(x, y), target.data(), 4, wand_tolerance_);
  };

  std::vector<std::uint8_t> selected(total_pixels);
  std::vector<int> queue;
  queue.reserve(std::min<std::size_t>(total_pixels, 1'000'000U));
  auto min_x = std::numeric_limits<int>::max();
  auto min_y = std::numeric_limits<int>::max();
  auto max_x = std::numeric_limits<int>::min();
  auto max_y = std::numeric_limits<int>::min();
  int count = 0;
  const auto mark = [&](int x, int y) {
    const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
    if (selected[index] != 0U) {
      return false;
    }
    selected[index] = 1U;
    queue.push_back(y * width + x);
    min_x = std::min(min_x, x);
    min_y = std::min(min_y, y);
    max_x = std::max(max_x, x);
    max_y = std::max(max_y, y);
    ++count;
    return true;
  };

  for (const auto& rect : selection_) {
    const auto clipped = rect.intersected(QRect(0, 0, width, height));
    for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
      for (int x = clipped.left(); x <= clipped.right(); ++x) {
        mark(x, y);
      }
    }
  }

  for (std::size_t offset = 0; offset < queue.size(); ++offset) {
    const auto index_value = queue[offset];
    const auto x = index_value % width;
    const auto y = index_value / width;
    const auto maybe_mark = [&](int nx, int ny) {
      const auto index = static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) + static_cast<std::size_t>(nx);
      if (selected[index] == 0U && matches(nx, ny)) {
        mark(nx, ny);
      }
    };
    if (x + 1 < width) {
      maybe_mark(x + 1, y);
    }
    if (x > 0) {
      maybe_mark(x - 1, y);
    }
    if (y + 1 < height) {
      maybe_mark(x, y + 1);
    }
    if (y > 0) {
      maybe_mark(x, y - 1);
    }
  }

  set_selection_from_region(region_from_mask(selected, width, height, min_x, min_y, max_x, max_y));
  if (status_callback_) {
    status_callback_(tr("Grew selection to %1 px").arg(count));
  }
  update();
}

void CanvasWidget::select_similar_to_selection() {
  if (document_ == nullptr || selection_.isEmpty()) {
    report_status_error(tr("Make a selection before selecting similar pixels"));
    return;
  }

  wait_for_move_commit_job();  // exact pixels: a deferred Move commit may still be rendering
  ensure_render_cache();
  if (render_cache_.isNull()) {
    return;
  }

  const auto& flattened = render_cache_;
  const auto width = flattened.width();
  const auto height = flattened.height();
  const auto total_pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  const auto pixel = [&flattened](int x, int y) {
    return flattened.constScanLine(y) + static_cast<std::size_t>(x) * 4U;
  };

  std::array<std::int64_t, 4> sum = {0, 0, 0, 0};
  std::int64_t sample_count = 0;
  for (const auto& rect : selection_) {
    const auto clipped = rect.intersected(QRect(0, 0, width, height));
    for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
      for (int x = clipped.left(); x <= clipped.right(); ++x) {
        const auto* color = pixel(x, y);
        sum[0] += color[0];
        sum[1] += color[1];
        sum[2] += color[2];
        sum[3] += color[3];
        ++sample_count;
      }
    }
  }
  if (sample_count <= 0) {
    return;
  }

  const std::array<std::uint8_t, 4> target = {static_cast<std::uint8_t>(sum[0] / sample_count),
                                              static_cast<std::uint8_t>(sum[1] / sample_count),
                                              static_cast<std::uint8_t>(sum[2] / sample_count),
                                              static_cast<std::uint8_t>(sum[3] / sample_count)};
  std::vector<std::uint8_t> selected(total_pixels);
  auto min_x = std::numeric_limits<int>::max();
  auto min_y = std::numeric_limits<int>::max();
  auto max_x = std::numeric_limits<int>::min();
  auto max_y = std::numeric_limits<int>::min();
  int count = 0;

  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      if (!patchy::color_within_tolerance(pixel(x, y), target.data(), 4, wand_tolerance_)) {
        continue;
      }
      selected[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = 1U;
      min_x = std::min(min_x, x);
      min_y = std::min(min_y, y);
      max_x = std::max(max_x, x);
      max_y = std::max(max_y, y);
      ++count;
    }
  }

  set_selection_from_region(region_from_mask(selected, width, height, min_x, min_y, max_x, max_y));
  if (status_callback_) {
    status_callback_(tr("Selected %1 similar px").arg(count));
  }
  update();
}

std::optional<QRect> CanvasWidget::selected_document_rect() const noexcept {
  if (selection_.isEmpty()) {
    return std::nullopt;
  }
  return selection_.boundingRect();
}

std::optional<QRect> CanvasWidget::selection_readout_rect() const {
  if (document_ == nullptr) {
    return std::nullopt;
  }
  const QRect canvas(0, 0, document_->width(), document_->height());
  QRect live;
  if (selecting_) {
    live = current_marquee_shape(marquee_selection_rect(selection_start_, selection_current_)).rect;
  } else if (lassoing_) {
    live = lasso_points_.boundingRect();
  } else if (polygon_lassoing_) {
    live = polygon_lasso_points_.boundingRect().united(QRect(polygon_lasso_cursor_, QSize(1, 1)));
  } else if (magnetic_lassoing_) {
    live = magnetic_committed_path_.boundingRect().united(magnetic_live_path_.boundingRect());
  } else {
    return selected_document_rect();
  }
  live = live.intersected(canvas);
  if (live.isEmpty()) {
    return std::nullopt;
  }
  return live;
}

const QRegion& CanvasWidget::selected_document_region() const noexcept {
  return selection_;
}

std::uint8_t CanvasWidget::selection_alpha_at(QPoint point) const noexcept {
  if (selection_.isEmpty()) {
    return 0;
  }
  if (!selection_mask_alpha_.isNull()) {
    return selection_mask_alpha_at(selection_mask_alpha_, selection_mask_bounds_, point);
  }
  // QRegion::contains checks every rectangle of the region in turn (a single
  // rectangle and the region's inner rectangle are its only shortcuts), so a
  // region with more than a handful of spans answers through the rasterized
  // lookup instead: a wand selection of a background around a subject holds
  // thousands of row spans, and filling it pixel by pixel through contains()
  // took about 45 s for 1.5 Mpx (GitHub issue 34).
  constexpr int kMaxRectsForDirectContains = 4;
  if (selection_.rectCount() <= kMaxRectsForDirectContains) {
    return selection_.contains(point) ? 255 : 0;
  }
  return selection_lookup_contains(point) ? 255 : 0;
}

void CanvasWidget::invalidate_selection_lookup() noexcept {
  if (!committing_selection_brush_) {
    selection_brush_tiles_.clear();
  }
  selection_lookup_valid_.store(false, std::memory_order_release);
  std::vector<std::uint8_t>().swap(selection_lookup_bits_);
  selection_lookup_bounds_ = QRect();
}

void CanvasWidget::build_selection_lookup() const {
  const std::lock_guard<std::mutex> lock(selection_lookup_mutex_);
  if (selection_lookup_valid_.load(std::memory_order_acquire)) {
    return;
  }
  const auto bounds = selection_.boundingRect();
  const auto width = bounds.width();
  const auto height = bounds.height();
  const auto stride = static_cast<std::size_t>((width + 7) / 8);
  std::vector<std::uint8_t> bits;
  try {
    bits.assign(stride * static_cast<std::size_t>(height), 0U);
  } catch (const std::bad_alloc&) {
    // An empty lookup makes selection_lookup_contains fall back to QRegion::contains.
    bits.clear();
  }
  if (!bits.empty()) {
    for (const auto& rect : selection_) {
      const auto first_x = rect.left() - bounds.left();
      const auto last_x = rect.right() - bounds.left();
      if (first_x < 0 || last_x < first_x || last_x >= width) {
        continue;
      }
      const auto first_byte = static_cast<std::size_t>(first_x >> 3);
      const auto last_byte = static_cast<std::size_t>(last_x >> 3);
      const auto first_mask = static_cast<std::uint8_t>(0xFFU << (first_x & 7));
      const auto last_mask = static_cast<std::uint8_t>(0xFFU >> (7 - (last_x & 7)));
      for (int y = rect.top(); y <= rect.bottom(); ++y) {
        const auto local_y = y - bounds.top();
        if (local_y < 0 || local_y >= height) {
          continue;
        }
        auto* row = bits.data() + static_cast<std::size_t>(local_y) * stride;
        if (first_byte == last_byte) {
          row[first_byte] |= static_cast<std::uint8_t>(first_mask & last_mask);
          continue;
        }
        row[first_byte] |= first_mask;
        if (last_byte > first_byte + 1) {
          std::memset(row + first_byte + 1, 0xFF, last_byte - first_byte - 1);
        }
        row[last_byte] |= last_mask;
      }
    }
  }
  selection_lookup_bounds_ = bounds;
  selection_lookup_bits_ = std::move(bits);
  selection_lookup_valid_.store(true, std::memory_order_release);
}

bool CanvasWidget::selection_lookup_contains(QPoint point) const noexcept {
  if (!selection_lookup_valid_.load(std::memory_order_acquire)) {
    try {
      build_selection_lookup();
    } catch (...) {
      return selection_.contains(point);
    }
  }
  if (selection_lookup_bits_.empty()) {
    return selection_.contains(point);
  }
  if (!selection_lookup_bounds_.contains(point)) {
    return false;
  }
  const auto local_x = point.x() - selection_lookup_bounds_.left();
  const auto local_y = point.y() - selection_lookup_bounds_.top();
  const auto stride = static_cast<std::size_t>((selection_lookup_bounds_.width() + 7) / 8);
  const auto byte = selection_lookup_bits_[static_cast<std::size_t>(local_y) * stride +
                                           static_cast<std::size_t>(local_x >> 3)];
  return ((byte >> (local_x & 7)) & 1U) != 0U;
}

bool CanvasWidget::selection_has_partial_alpha() const noexcept {
  return !selection_mask_alpha_.isNull();
}

bool CanvasWidget::has_selection() const noexcept {
  return !selection_.isEmpty();
}

bool CanvasWidget::selection_contains(QPoint point) const noexcept {
  return selection_.isEmpty() || selection_alpha_at(point) != 0U;
}

namespace {

// The classic Photoshop ants: alternating black/white dashes that crawl along
// the path as the offset advances. The black pass is drawn solid underneath
// the animated white dashes rather than as the complementary dash: both render
// identical pixels along the stroke (the visible black runs are exactly the
// gaps of the white pattern, so they appear to march too), and the solid
// underlay keeps the dark outline continuous however the dash phase lands on
// short subpaths.
void stroke_marching_ants(QPainter& painter, const QPainterPath& path, int dash_offset,
                          double dash_length = 4.0) {
  QPen black(QColor(18, 20, 24), 1.0);
  black.setCosmetic(true);
  QPen white(QColor(248, 250, 253), 1.0);
  white.setDashPattern({dash_length, dash_length});
  white.setDashOffset(dash_offset);
  white.setCosmetic(true);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(black);
  painter.drawPath(path);
  painter.setPen(white);
  painter.drawPath(path);
}

void stroke_marching_ants(QPainter& painter, const QPolygon& polyline, int dash_offset) {
  QPainterPath path;
  path.addPolygon(QPolygonF(polyline));
  stroke_marching_ants(painter, path, dash_offset);
}

}  // namespace

void CanvasWidget::invalidate_selection_outline() noexcept {
  ++selection_outline_generation_;
  selection_outline_tracing_ = false;
  selection_outline_dirty_ = true;
  selection_outline_screen_valid_ = false;
  selection_outline_offset_ = {};
  selection_outline_device_valid_ = false;
  selection_outline_device_loops_.clear();
  selection_outline_device_offset_ = {};
  invalidate_selection_lookup();
}

void CanvasWidget::shift_selection_outline(QPoint step) noexcept {
  ++selection_outline_generation_;
  selection_outline_tracing_ = false;
  selection_outline_offset_ += step;
  selection_outline_device_offset_ += step;
  selection_outline_screen_valid_ = false;
  invalidate_selection_lookup();
}

void CanvasWidget::ensure_selection_outline_screen_path() const {
  const auto viewport = rect();
  if (selection_outline_screen_valid_ && selection_outline_screen_zoom_ == zoom_ &&
      selection_outline_screen_pan_ == pan_ && selection_outline_screen_angle_ == view_rotation_degrees_ &&
      selection_outline_screen_flips_ == view_flip_key() && selection_outline_screen_viewport_ == viewport) {
    return;
  }
  const auto& outline_region = selection_display_region_.isEmpty() ? selection_ : selection_display_region_;
  const auto padded_viewport = QRectF(viewport).adjusted(-2.0, -2.0, 2.0, 2.0);
  if (!view_axis_aligned()) {
    // A rotated or flipped view maps the document-space loops (the device-resolution trace
    // below is axis-aligned by construction).
    if (selection_outline_dirty_) {
      selection_outline_loops_ = trace_selection_outlines(outline_region);
      ++selection_outline_trace_count_;
      selection_outline_dirty_ = false;
      selection_outline_offset_ = {};
    }
    QTransform map;
    map.translate(selection_outline_offset_.x(), selection_outline_offset_.y());
    selection_outline_screen_paths_ =
        build_selection_outline_screen_paths(selection_outline_loops_, map * view_transform().to_widget(),
                                             padded_viewport);
  } else if (zoom_ < 1.0) {
    // Below 100% the outline is resolved at device resolution like the artwork
    // itself, so it is retraced whenever zoom/pan/viewport change and the
    // document-space loop cache stays untouched (and stays dirty). The one
    // exception is a selection drag (GitHub issue 603): a trace that covered
    // the whole selection moves with it while zoom and pan hold.
    if (selection_outline_device_valid_ && selection_outline_device_zoom_ == zoom_ &&
        selection_outline_device_pan_ == pan_) {
      const QPointF shift(selection_outline_device_offset_.x() * zoom_, selection_outline_device_offset_.y() * zoom_);
      selection_outline_screen_paths_ =
          build_selection_outline_screen_paths(selection_outline_device_loops_, 1.0, shift, padded_viewport);
    } else {
      auto device_loops = trace_device_selection_outlines(outline_region, zoom_, pan_, padded_viewport);
      ++selection_outline_trace_count_;
      selection_outline_screen_paths_ =
          build_selection_outline_screen_paths(device_loops, 1.0, QPointF(0.0, 0.0), padded_viewport);
      const auto bounds = outline_region.boundingRect();
      const QRectF device_bounds(pan_.x() + bounds.x() * zoom_, pan_.y() + bounds.y() * zoom_,
                                 bounds.width() * zoom_, bounds.height() * zoom_);
      selection_outline_device_valid_ = padded_viewport.contains(device_bounds);
      selection_outline_device_loops_ =
          selection_outline_device_valid_ ? std::move(device_loops) : std::vector<OutlineLoop>{};
      selection_outline_device_zoom_ = zoom_;
      selection_outline_device_pan_ = pan_;
      selection_outline_device_offset_ = {};
    }
  } else {
    if (selection_outline_dirty_) {
      selection_outline_loops_ = trace_selection_outlines(outline_region);
      ++selection_outline_trace_count_;
      selection_outline_dirty_ = false;
      selection_outline_offset_ = {};
    }
    const QPointF pan(pan_.x() + selection_outline_offset_.x() * zoom_,
                      pan_.y() + selection_outline_offset_.y() * zoom_);
    selection_outline_screen_paths_ =
        build_selection_outline_screen_paths(selection_outline_loops_, zoom_, pan, padded_viewport);
  }
  selection_outline_screen_zoom_ = zoom_;
  selection_outline_screen_pan_ = pan_;
  selection_outline_screen_angle_ = view_rotation_degrees_;
  selection_outline_screen_flips_ = view_flip_key();
  selection_outline_screen_viewport_ = viewport;
  selection_outline_screen_valid_ = true;
}

// Transform Selection's live ants: the outline traced at the session start, mapped
// through the session map (box, rotation, flips and the corner quad) to the widget.
// The cost is the outline's vertex count, never the selection's pixels.
void CanvasWidget::draw_transform_selection_outline(QPainter& painter) const {
  if (transform_selection_outline_.empty() || !transform_selection_source_is_current()) {
    return;
  }
  const auto map = transform_session_delta() * view_transform().to_widget();
  QPainterPath marching;
  QPainterPath pinpoint;
  for (const auto& loop : transform_selection_outline_) {
    const auto polygon = map.map(loop.points);
    if (polygon.size() < 2) {
      continue;
    }
    double length = 0.0;
    for (qsizetype i = 0; i < polygon.size(); ++i) {
      const auto step = polygon[(i + 1) % polygon.size()] - polygon[i];
      length += std::hypot(step.x(), step.y());
    }
    auto& path = length < 8.0 ? pinpoint : marching;
    path.addPolygon(polygon);
    path.closeSubpath();
  }
  if (!marching.isEmpty()) {
    stroke_marching_ants(painter, marching, selection_dash_offset_);
  }
  if (!pinpoint.isEmpty()) {
    stroke_marching_ants(painter, pinpoint, selection_dash_offset_, 2.0);
  }
}

void CanvasWidget::draw_selection_overlay(QPainter& painter) const {
  // A crop session adopted the selection as its box; the ants would only
  // shadow it (and go stale as the box moves).
  const bool hidden_by_crop = tool_ == CanvasTool::Crop && crop_session_active_ && crop_box_from_selection_;
  // Free Transform of the selected pixels: the box frames them and the outline
  // comes back, moved with them, at commit (or unchanged at cancel).
  // Transform Selection draws the outline through the session map instead.
  const bool hidden_by_transform = free_transform_floats_selection() || free_transform_targets_selection();
  if (free_transform_targets_selection() && selection_edges_drawn()) {
    draw_transform_selection_outline(painter);
  }
  // The Selection Brush draws these over its tint (GitHub issue 823). While a stroke is
  // painted they show the result so far, retraced on a worker at most once a tick (GitHub
  // issue 834 follow-up); until the first retrace lands they stay on the committed selection.
  const auto live_paths = selection_brush_live_outline_paths();
  if (!quick_mask_active_ && (!selection_.isEmpty() || live_paths.has_value()) && selection_edges_drawn() &&
      !hidden_by_crop && !hidden_by_transform && !selection_outline_hidden_for_testing_) {
    // After a Selection Brush release its trace runs on a worker; the ants that were on
    // screen stay until it lands.
    const auto* bridge = live_paths.has_value() ? nullptr : selection_outline_bridge();
    if (!live_paths.has_value() && bridge == nullptr) {
      ensure_selection_outline_screen_path();
    }
    const auto& paths = live_paths.has_value() ? *live_paths
                        : bridge != nullptr    ? *bridge
                                               : selection_outline_screen_paths_;
    if (!paths.marching.isEmpty()) {
      stroke_marching_ants(painter, paths.marching, selection_dash_offset_);
    }
    if (!paths.pinpoint.isEmpty()) {
      // Loops shorter than one 4-4 dash period would spend whole phases fully
      // covered by the white dash and blink out; a finer pattern keeps a dark
      // edge on them at every phase.
      stroke_marching_ants(painter, paths.pinpoint, selection_dash_offset_, 2.0);
    }
  }

  if (lassoing_ && lasso_points_.size() > 1) {
    QPolygon preview;
    preview.reserve(lasso_points_.size());
    for (const auto& point : lasso_points_) {
      preview << widget_position(point);
    }
    stroke_marching_ants(painter, preview, selection_dash_offset_);
  }

  if (magnetic_lassoing_ && magnetic_committed_path_.size() + magnetic_live_path_.size() > 1) {
    // Committed path + live segment as one ant trail; the live path's first
    // point duplicates the last committed point, so skip it.
    QPolygon preview;
    preview.reserve(magnetic_committed_path_.size() + magnetic_live_path_.size());
    for (const auto& point : magnetic_committed_path_) {
      preview << widget_position(point);
    }
    for (int i = 1; i < magnetic_live_path_.size(); ++i) {
      preview << widget_position(magnetic_live_path_[i]);
    }
    stroke_marching_ants(painter, preview, selection_dash_offset_);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    // Photoshop-style fastening boxes: a white square with a dark border, big
    // enough to read as a marker rather than a stray pixel.
    for (const auto& anchor : magnetic_anchors_) {
      const auto p = widget_position(anchor);
      painter.fillRect(QRect(p.x() - 3, p.y() - 3, 7, 7), QColor(20, 24, 28));
      painter.fillRect(QRect(p.x() - 2, p.y() - 2, 5, 5), QColor(245, 247, 250));
    }
    painter.restore();
  }

  if (polygon_lassoing_ && !polygon_lasso_points_.isEmpty()) {
    // The placed outline plus the rubber band to the pointer as one ant trail.
    QPolygon preview;
    preview.reserve(polygon_lasso_points_.size() + 1);
    for (const auto& point : polygon_lasso_points_) {
      preview << widget_position(point);
    }
    if (polygon_lasso_cursor_ != polygon_lasso_points_.last()) {
      preview << widget_position(polygon_lasso_cursor_);
    }
    if (preview.size() > 1) {
      stroke_marching_ants(painter, preview, selection_dash_offset_);
    }
    if (polygon_lasso_start_hit(widget_position(polygon_lasso_cursor_))) {
      // A click here closes the outline: ring the start point (marching-ants
      // ink, which reads on any artwork).
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing, true);
      const auto start = QPointF(widget_position(polygon_lasso_points_.first()));
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(QColor(20, 24, 28), 3.0));
      painter.drawEllipse(start, 5.0, 5.0);
      painter.setPen(QPen(QColor(245, 247, 250), 1.5));
      painter.drawEllipse(start, 5.0, 5.0);
      painter.restore();
    }
  }

  // Add/Subtract/Intersect defer the combine to release (like the Lasso), so the
  // existing selection stays put mid-drag and the candidate shape is shown as its
  // own marching-ants outline. (Replace shows it live as the selection edge.)
  if (selecting_ && selection_operation_ != SelectionMode::Replace &&
      (tool_ == CanvasTool::Marquee || tool_ == CanvasTool::EllipticalMarquee)) {
    // Trace the candidate edge exactly where the committed selection will land:
    // the right/bottom edges sit one document pixel past the inclusive rect, the
    // same convention the marching-ants outline above uses. (Do not route through
    // widget_rect_for_document_rect(QRect) — that inflates the rect by 2px for
    // hover/hit outlines, which would leave the preview sitting proud of the
    // real selection.)
    const auto doc_rect = marquee_selection_rect(selection_start_, selection_current_);
    const QRectF widget_rect(widget_position_f(QPointF(doc_rect.left(), doc_rect.top())),
                             widget_position_f(QPointF(doc_rect.right() + 1, doc_rect.bottom() + 1)));
    QPainterPath preview;
    if (tool_ == CanvasTool::EllipticalMarquee) {
      preview.addEllipse(widget_rect);
    } else if (const auto radius = marquee_effective_corner_radius(doc_rect); radius > 0.0) {
      preview.addRoundedRect(widget_rect, radius * zoom_, radius * zoom_);
    } else {
      preview.addRect(widget_rect);
    }
    if (document_ != nullptr && tool_ == CanvasTool::EllipticalMarquee) {
      // The unclipped ellipse is trimmed where the commit will cut it (issue 307).
      QPainterPath canvas_path;
      canvas_path.addRect(QRectF(widget_position_f(QPointF(0.0, 0.0)),
                                 widget_position_f(QPointF(document_->width(), document_->height()))));
      preview = preview.intersected(canvas_path);
    }
    stroke_marching_ants(painter, preview, selection_dash_offset_);
  }
}

QRect CanvasWidget::marquee_selection_rect(QPoint anchor, QPoint current) const {
  // The ellipse is built from the unclipped drag and the canvas edge cuts the
  // finished shape (marquee_shape_region / marquee_shape_mask clip it), so a
  // circle dragged past the edge stays a circle (GitHub issue 307).
  const bool clip_to_canvas = document_ != nullptr && tool_ != CanvasTool::EllipticalMarquee;
  QRect rect;
  if (marquee_from_center_) {
    // Draw-from-center (Alt with no existing selection, or Alt pressed mid-drag):
    // the press point is the center, so the rectangle grows symmetrically and is
    // twice the drag extent.
    if (marquee_style_ == MarqueeStyle::FixedSize) {
      rect = QRect(anchor - QPoint(marquee_fixed_size_.width() / 2, marquee_fixed_size_.height() / 2),
                   marquee_fixed_size_);
    } else {
      const auto delta = current - anchor;
      auto half_w = std::abs(delta.x());
      auto half_h = std::abs(delta.y());
      if (marquee_style_ == MarqueeStyle::FixedRatio) {
        const auto ratio = std::max(1.0, static_cast<double>(marquee_fixed_size_.width())) /
                           std::max(1.0, static_cast<double>(marquee_fixed_size_.height()));
        if (static_cast<double>(half_w) / std::max(1, half_h) > ratio) {
          half_h = std::max(0, static_cast<int>(std::round(half_w / ratio)));
        } else {
          half_w = std::max(0, static_cast<int>(std::round(half_h * ratio)));
        }
      } else if (selection_square_constrained_) {
        half_w = half_h = std::min(half_w, half_h);
      }
      rect = QRect(anchor.x() - half_w, anchor.y() - half_h, half_w * 2, half_h * 2);
    }
  } else if (marquee_style_ == MarqueeStyle::FixedSize) {
    rect = QRect(anchor, marquee_fixed_size_);
  } else if (marquee_style_ == MarqueeStyle::FixedRatio) {
    const auto ratio =
        std::max(1.0, static_cast<double>(marquee_fixed_size_.width())) /
        std::max(1.0, static_cast<double>(marquee_fixed_size_.height()));
    const auto delta = current - anchor;
    auto width = std::max(1, std::abs(delta.x()));
    auto height = std::max(1, std::abs(delta.y()));
    if (static_cast<double>(width) / static_cast<double>(height) > ratio) {
      width = std::max(1, static_cast<int>(std::round(height * ratio)));
    } else {
      height = std::max(1, static_cast<int>(std::round(width / ratio)));
    }
    const auto signed_width = delta.x() < 0 ? -width : width;
    const auto signed_height = delta.y() < 0 ? -height : height;
    rect = QRect(anchor, anchor + QPoint(signed_width, signed_height)).normalized();
  } else if (selection_square_constrained_) {
    // 1:1 square (circle for the ellipse), sized to the smaller drag axis and
    // anchored at the canvas edge so a drag begun in the grey area starts there.
    const auto square_anchor = clip_to_canvas ? edge_clamped_document_point(*document_, anchor) : anchor;
    const auto delta = current - square_anchor;
    const auto side = std::max(1, std::min(std::abs(delta.x()), std::abs(delta.y())));
    const auto signed_width = delta.x() < 0 ? -side : side;
    const auto signed_height = delta.y() < 0 ? -side : side;
    rect = rect_from_anchor_and_size(square_anchor, signed_width, signed_height);
  } else {
    rect = normalized_rect(anchor, current);
  }
  // Keep at least 1px per axis: QRect::normalized() leaves a 0-size rect when the
  // cursor lands exactly 1px before the anchor, blanking the selection mid-drag.
  if (rect.width() < 1) {
    rect.setWidth(1);
  }
  if (rect.height() < 1) {
    rect.setHeight(1);
  }
  // The marquee never leaves the image: Photoshop clips the live rectangle (and
  // its W x H readout) at the canvas edge, and a drag that begins in the grey
  // area starts at the edge it enters (GitHub issue 143).
  if (clip_to_canvas) {
    const QRect canvas(0, 0, document_->width(), document_->height());
    const auto clipped = rect.intersected(canvas);
    if (!clipped.isEmpty()) {
      rect = clipped;
    } else if (!canvas.isEmpty()) {
      const auto edge = edge_clamped_document_point(*document_, rect.topLeft());
      rect = QRect(std::min(edge.x(), canvas.width() - 1), std::min(edge.y(), canvas.height() - 1), 1, 1);
    }
  }
  return rect;
}

namespace {
// A radius past half the rectangle collapses opposing arcs into each other;
// clamping keeps the shape a stadium/circle instead of a malformed path.
double clamped_corner_radius(int radius, QRect rect) noexcept {
  if (radius <= 0) {
    return 0.0;
  }
  return std::min({static_cast<double>(radius), rect.width() / 2.0, rect.height() / 2.0});
}

double marquee_shape_corner_radius(const CanvasWidget::MarqueeShape& shape) noexcept {
  return shape.ellipse ? 0.0 : clamped_corner_radius(shape.corner_radius, shape.rect);
}
}  // namespace

double CanvasWidget::marquee_effective_corner_radius(QRect rect) const noexcept {
  if (tool_ != CanvasTool::Marquee) {
    return 0.0;
  }
  return clamped_corner_radius(marquee_corner_radius_, rect);
}

CanvasWidget::MarqueeShape CanvasWidget::current_marquee_shape(QRect rect) const {
  MarqueeShape shape;
  shape.rect = rect;
  shape.ellipse = tool_ == CanvasTool::EllipticalMarquee;
  shape.corner_radius = tool_ == CanvasTool::Marquee ? marquee_corner_radius_ : 0;
  shape.feather = selection_feather_radius_;
  shape.antialias = selection_antialias_;
  return shape;
}

QRegion CanvasWidget::marquee_selection_region(QPoint anchor, QPoint current) const {
  return marquee_shape_region(current_marquee_shape(marquee_selection_rect(anchor, current)));
}

QRegion CanvasWidget::marquee_shape_region(const MarqueeShape& shape) const {
  if (document_ == nullptr) {
    return {};
  }

  const auto rect = shape.rect;
  QRegion marquee;
  if (shape.ellipse) {
    marquee = QRegion(rect, QRegion::Ellipse);
  } else if (const auto radius = marquee_shape_corner_radius(shape); radius > 0.0) {
    QPainterPath path;
    path.addRoundedRect(QRectF(rect), radius, radius);
    marquee = QRegion(path.toFillPolygon().toPolygon(), Qt::WindingFill);
  } else {
    marquee = QRegion(rect);
  }
  return marquee.intersected(QRect(0, 0, document_->width(), document_->height()));
}

QImage CanvasWidget::marquee_selection_mask(QPoint anchor, QPoint current, QRect& bounds) const {
  return marquee_shape_mask(current_marquee_shape(marquee_selection_rect(anchor, current)), bounds);
}

QImage CanvasWidget::marquee_shape_mask(const MarqueeShape& shape, QRect& bounds) const {
  bounds = {};
  if (document_ == nullptr) {
    return {};
  }

  const auto canvas_rect = QRect(0, 0, document_->width(), document_->height());
  const auto rect = shape.rect;
  const auto feather = shape.feather;
  const auto padding = feather_mask_padding(feather);
  bounds = rect.adjusted(-padding, -padding, padding, padding).intersected(canvas_rect);
  if (bounds.isEmpty()) {
    return {};
  }

  if (!shape.ellipse) {
    const auto radius = marquee_shape_corner_radius(shape);
    if (radius <= 0.0) {
      return rectangle_selection_mask(rect, bounds, feather);
    }
    QPainterPath path;
    path.addRoundedRect(QRectF(rect), radius, radius);
    return shape_mask_from_path(path, bounds, feather, shape.antialias || feather > 0);
  }

  QPainterPath path;
  path.addEllipse(QRectF(rect));
  return shape_mask_from_path(path, bounds, feather, shape.antialias || feather > 0);
}

void CanvasWidget::apply_marquee_shape(const MarqueeShape& shape) {
  // Same commit split as the drag-out release: soft or rounded edges go through
  // the mask path so they pick up feather and anti-alias, hard shapes stay regions.
  if (shape.feather > 0 || marquee_shape_corner_radius(shape) > 0.0) {
    QRect mask_bounds;
    auto mask = marquee_shape_mask(shape, mask_bounds);
    const auto region = selection_region_from_mask(mask, mask_bounds);
    set_selection_from_mask(region, mask_bounds, std::move(mask));
  } else {
    set_selection_from_region(marquee_shape_region(shape));
  }
  if (!selection_.isEmpty()) {
    marquee_shape_ = shape;
  }
}

std::optional<QRect> CanvasWidget::resizable_marquee_rect() const {
  const bool marquee_tool = tool_ == CanvasTool::Marquee || tool_ == CanvasTool::EllipticalMarquee;
  if (!marquee_tool || !marquee_shape_.has_value() || quick_mask_active_ || selection_.isEmpty() ||
      selecting_ || moving_selection_ || marquee_resize_handle_ != TransformHandle::None || transforming_layer_) {
    return std::nullopt;
  }
  return marquee_shape_->rect;
}

CanvasWidget::TransformHandle CanvasWidget::marquee_resize_handle_at(QPoint widget_point) const {
  widget_point = upright_overlay_point(widget_point);
  const UprightOverlayScope upright(*this);
  const auto rect = resizable_marquee_rect();
  // Unlike the interior move, the handles ignore the combine modifiers: Alt on
  // a handle is the symmetric resize (so the cursor must not promise Subtract)
  // and Shift holds the aspect (GitHub issue 66).
  if (!rect.has_value()) {
    return TransformHandle::None;
  }
  const auto handle = transform_handle_at(widget_point, QRectF(*rect), 0.0);
  // The shared hit-test also reports the rotate stem and the interior; the
  // interior stays the existing move-the-outline gesture.
  if (handle == TransformHandle::Rotate || handle == TransformHandle::Move) {
    return TransformHandle::None;
  }
  return handle;
}

void CanvasWidget::update_marquee_resize_drag(QPoint document_point, Qt::KeyboardModifiers modifiers) {
  if (marquee_resize_handle_ == TransformHandle::None || !marquee_shape_before_edit_.has_value()) {
    return;
  }
  if (spacebar_repositioning_drag_rect_) {
    // Space held mid-drag slides the whole rect (the drag-out rule). The start
    // rect follows so releasing Space resumes the resize where the rect now is.
    const auto raw_delta = document_point - spacebar_reposition_origin_document_position_;
    const auto delta = snapped_rect_delta(spacebar_reposition_start_marquee_rect_, raw_delta);
    marquee_resize_start_rect_ = spacebar_reposition_start_marquee_start_rect_.translated(delta);
    apply_marquee_resize_rect(spacebar_reposition_start_marquee_rect_.translated(delta));
    return;
  }
  // The handles stop at the image edge, as the drag-out does (GitHub issue 143);
  // an ellipse keeps its unclipped bounds and the canvas cuts it (issue 307).
  const bool clip_to_canvas = document_ != nullptr && !marquee_shape_before_edit_->ellipse;
  const auto point = clip_to_canvas
                         ? edge_clamped_document_point(*document_, snapped_document_point(document_point))
                         : snapped_document_point(document_point);
  const auto start = marquee_resize_start_rect_;
  const auto handle = marquee_resize_handle_;
  const auto moves_left = handle == TransformHandle::TopLeft || handle == TransformHandle::Left ||
                          handle == TransformHandle::BottomLeft;
  const auto moves_right = handle == TransformHandle::TopRight || handle == TransformHandle::Right ||
                           handle == TransformHandle::BottomRight;
  const auto moves_top = handle == TransformHandle::TopLeft || handle == TransformHandle::Top ||
                         handle == TransformHandle::TopRight;
  const auto moves_bottom = handle == TransformHandle::BottomLeft || handle == TransformHandle::Bottom ||
                            handle == TransformHandle::BottomRight;
  const auto corner = (moves_left || moves_right) && (moves_top || moves_bottom);

  QRect rect;
  const bool holds_aspect = corner && (modifiers & Qt::ShiftModifier) != 0 && start.height() > 0;
  if ((modifiers & Qt::AltModifier) != 0) {
    // Alt resizes about the center, the opposite side mirroring the dragged one
    // (GitHub issue 66), whether held at the grab or pressed mid-drag.
    rect = center_anchored_handle_rect(start, moves_left || moves_right, moves_top || moves_bottom, point,
                                       holds_aspect ? static_cast<double>(start.width()) / start.height() : 0.0);
  } else if (holds_aspect) {
    // Shift on a corner holds the drag-start aspect (the crop handle rule). The
    // options-bar Style only shapes drag-outs, so it does not bind here.
    const auto target_ratio = static_cast<double>(start.width()) / start.height();
    const auto anchor_x = moves_left ? start.x() + start.width() : start.x();
    const auto anchor_y = moves_top ? start.y() + start.height() : start.y();
    auto width = std::max(1, std::abs(point.x() - anchor_x));
    auto height = std::max(1, std::abs(point.y() - anchor_y));
    if (static_cast<double>(width) / static_cast<double>(height) > target_ratio) {
      width = std::max(1, static_cast<int>(std::round(height * target_ratio)));
    } else {
      height = std::max(1, static_cast<int>(std::round(width / target_ratio)));
    }
    const auto x = point.x() < anchor_x ? anchor_x - width : anchor_x;
    const auto y = point.y() < anchor_y ? anchor_y - height : anchor_y;
    rect = QRect(x, y, width, height);
  } else {
    auto left = start.x();
    auto top = start.y();
    auto right = start.x() + start.width();
    auto bottom = start.y() + start.height();
    if (moves_left) {
      left = point.x();
    }
    if (moves_right) {
      right = point.x();
    }
    if (moves_top) {
      top = point.y();
    }
    if (moves_bottom) {
      bottom = point.y();
    }
    // Dragging through the opposite edge flips cleanly, never below 1 px.
    rect = QRect(std::min(left, right), std::min(top, bottom), std::max(1, std::abs(right - left)),
                 std::max(1, std::abs(bottom - top)));
  }
  if (clip_to_canvas) {
    // Alt's mirrored side can still reach past the edge: clip it too (issue 143).
    const auto clipped = rect.intersected(QRect(0, 0, document_->width(), document_->height()));
    if (!clipped.isEmpty()) {
      rect = clipped;
    }
  }
  apply_marquee_resize_rect(rect);
}

void CanvasWidget::apply_marquee_resize_rect(QRect rect) {
  marquee_resize_current_rect_ = rect;
  auto shape = *marquee_shape_before_edit_;
  shape.rect = rect;
  apply_marquee_shape(shape);
  // A rect dragged fully off the canvas rasterizes to nothing; keep the shape so
  // dragging back on-canvas (or Escape) still knows what it was.
  if (selection_.isEmpty()) {
    marquee_shape_ = shape;
  }
}

void CanvasWidget::draw_marquee_resize_handles(QPainter& painter) const {
  const auto rect = resizable_marquee_rect();
  if (!rect.has_value() || !selection_edges_drawn()) {
    return;
  }
  draw_transform_handle_squares(painter, QRectF(*rect), 0.0, /*include_rotate=*/false);
}

QImage CanvasWidget::lasso_selection_mask(const QPolygon& polygon, QRect& bounds) const {
  return lasso_selection_mask(QPolygonF(polygon), bounds);
}

QImage CanvasWidget::lasso_selection_mask(const QPolygonF& polygon, QRect& bounds) const {
  bounds = {};
  if (document_ == nullptr || polygon.size() < 3) {
    return {};
  }

  const auto canvas_rect = QRect(0, 0, document_->width(), document_->height());
  const auto feather = selection_feather_radius_;
  const auto padding = feather_mask_padding(feather);
  bounds = polygon.boundingRect()
               .toAlignedRect()
               .adjusted(-padding, -padding, padding, padding)
               .intersected(canvas_rect);
  if (bounds.isEmpty()) {
    return {};
  }

  QPainterPath path;
  path.addPolygon(polygon);
  path.closeSubpath();
  return shape_mask_from_path(path, bounds, feather, selection_antialias_ || feather > 0);
}

void CanvasWidget::combine_selection_from_lasso(const QPolygon& outline) {
  combine_selection_from_lasso(outline, QPolygonF(outline));
}

void CanvasWidget::combine_selection_from_lasso(const QPolygon& outline, const QPolygonF& mask_outline) {
  if (document_ == nullptr) {
    return;
  }
  // A lasso outline is mostly diagonal edges: with Anti-alias on it commits
  // through the mask path for partial edge coverage, like the marquee's rounded
  // corners (the QRegion path is hard-edged).
  if (selection_feather_radius_ > 0 || selection_antialias_) {
    QRect mask_bounds;
    auto mask = lasso_selection_mask(mask_outline, mask_bounds);
    combine_selection_from_mask(mask_bounds, std::move(mask));
  } else {
    auto region = QRegion(outline, Qt::WindingFill);
    region = region.intersected(QRegion(QRect(0, 0, document_->width(), document_->height())));
    combine_selection_from_region(region);
  }
}

CanvasWidget::SelectionMode CanvasWidget::selection_operation(Qt::KeyboardModifiers modifiers) const noexcept {
  // With nothing selected there is nothing to add to / subtract from, so Shift
  // and Alt do not switch the combine mode (they act as geometry constraints
  // instead: Shift = square, Alt = draw from center). The badge and Options-bar
  // buttons therefore stay on the tool's own stored mode.
  if (selection_.isEmpty()) {
    return selection_mode_;
  }
  const auto add = modifiers.testFlag(Qt::ShiftModifier);
  // Alt subtracts, or Ctrl in the GIMP-style tool modifiers (GitHub issue 302).
  const auto subtract = tool_modifier_held(ToolModifierRole::SelectionSubtract, tool_, modifiers);
  if (add && subtract) {
    return SelectionMode::Intersect;
  }
  if (add) {
    return SelectionMode::Add;
  }
  if (subtract) {
    return SelectionMode::Subtract;
  }
  return selection_mode_;
}

QRegion CanvasWidget::combine_selection(const QRegion& candidate) const {
  if (candidate.isEmpty()) {
    return selection_before_edit_;
  }

  if (selection_before_edit_.isEmpty()) {
    return selection_operation_ == SelectionMode::Subtract ? QRegion() : candidate;
  }

  switch (selection_operation_) {
    case SelectionMode::Replace:
      return candidate;
    case SelectionMode::Add:
      return selection_before_edit_.united(candidate);
    case SelectionMode::Intersect: {
      return selection_before_edit_.intersected(candidate);
    }
    case SelectionMode::Subtract:
      return selection_before_edit_.subtracted(candidate);
  }
  return candidate;
}

void CanvasWidget::set_selection_from_region(QRegion selection) {
  invalidate_selection_outline();
  if (document_ != nullptr) {
    selection = selection.intersected(QRect(0, 0, document_->width(), document_->height()));
  }
  selection_ = std::move(selection);
  selection_display_region_ = selection_;
  selection_mask_bounds_ = {};
  selection_mask_alpha_ = QImage();
  // Any write through the setters is no longer the plain marquee shape; the
  // marquee commit, resize, and move paths store the shape again afterwards.
  marquee_shape_.reset();
  refresh_info_display();
  follow_selection_into_crop_session();
  refresh_after_selection_change();
}

void CanvasWidget::set_selection_from_mask(QRegion selection, QRect mask_bounds, QImage mask_alpha) {
  invalidate_selection_outline();
  marquee_shape_.reset();
  if (document_ != nullptr) {
    const QRect canvas_rect(0, 0, document_->width(), document_->height());
    selection = selection.intersected(canvas_rect);
    const auto clipped_bounds = mask_bounds.intersected(canvas_rect);
    // Every reader addresses the alpha image from mask_bounds.topLeft(): clipping the bounds
    // without cropping the pixels would shift each soft edge by whatever was cut off the
    // top or left (a feathered selection nudged off the canvas came back misaligned).
    if (clipped_bounds != mask_bounds && !mask_alpha.isNull() && !clipped_bounds.isEmpty()) {
      mask_alpha = mask_alpha.copy(clipped_bounds.translated(-mask_bounds.topLeft()));
    }
    mask_bounds = clipped_bounds;
  }
  selection_ = std::move(selection);
  if (selection_.isEmpty() || mask_alpha.isNull() || !selection_mask_has_partial_alpha(mask_alpha)) {
    selection_display_region_ = selection_;
    selection_mask_bounds_ = {};
    selection_mask_alpha_ = QImage();
    refresh_info_display();
    follow_selection_into_crop_session();
    refresh_after_selection_change();
    return;
  }
  selection_mask_bounds_ = mask_bounds;
  selection_display_region_ = selection_region_from_mask(mask_alpha, mask_bounds, 128U);
  if (selection_display_region_.isEmpty()) {
    selection_display_region_ = selection_;
  }
  selection_mask_alpha_ = std::move(mask_alpha);
  refresh_info_display();
  follow_selection_into_crop_session();
  refresh_after_selection_change();
}

void CanvasWidget::update_selection_square_constraint(Qt::KeyboardModifiers modifiers) {
  const bool shift_now = (modifiers & Qt::ShiftModifier) != 0;
  if (!shift_now) {
    selection_shift_released_since_press_ = true;
  }
  // Shift after the drag starts constrains; Shift held from press is "add", so it
  // only constrains after being released and pressed again.
  selection_square_constrained_ =
      shift_now && (!selection_shift_at_press_ || selection_shift_released_since_press_);
}

void CanvasWidget::update_marquee_from_center(Qt::KeyboardModifiers modifiers) {
  // The subtract key: Alt, or Ctrl in the GIMP-style tool modifiers (GitHub issue 302).
  const bool alt_now = tool_modifier_held(ToolModifierRole::SelectionSubtract, tool_, modifiers);
  if (!alt_now) {
    selection_alt_released_since_press_ = true;
  }
  // Alt after the drag starts draws from the center (GitHub issue 78); Alt held
  // from the press over an existing selection is "subtract", so it only
  // mirrors after being released and pressed again (the Shift rule above).
  marquee_from_center_ = alt_now && (!selection_alt_at_press_ || selection_alt_released_since_press_);
}

void CanvasWidget::refresh_active_marquee_selection() {
  if (!selecting_ || spacebar_repositioning_drag_rect_) {
    return;
  }
  // Only Replace touches the live selection mid-drag; the combine modes defer to
  // release, so a square-constraint toggle just redraws the candidate outline.
  if (selection_operation_ == SelectionMode::Replace) {
    combine_selection_from_region(marquee_selection_region(selection_start_, selection_current_));
  }
  emit_info_for_widget_position(last_mouse_position_);
  update();
}

bool CanvasWidget::can_move_selection_at(QPoint document_point, Qt::KeyboardModifiers modifiers) const {
  // The marquees, lassos and Magic Wand drag an existing selection by grabbing
  // inside it, but only in Replace mode (Shift/Alt/Add/Subtract keep editing the
  // selection's shape instead of moving it), and never while a polygonal or
  // magnetic trace is in progress: its clicks place points (GitHub issue 436).
  const bool selection_tool = tool_ == CanvasTool::Marquee || tool_ == CanvasTool::EllipticalMarquee ||
                              tool_ == CanvasTool::Lasso || tool_ == CanvasTool::PolygonLasso ||
                              tool_ == CanvasTool::MagneticLasso || tool_ == CanvasTool::MagicWand;
  return selection_tool && !polygon_lassoing_ && !magnetic_lassoing_ && !selection_.isEmpty() &&
         !mask_target_refuses_tool(tool_) && selection_operation(modifiers) == SelectionMode::Replace &&
         selection_.contains(document_point);
}

bool CanvasWidget::patch_press_drags_at(QPoint document_point, Qt::KeyboardModifiers modifiers) const {
  // Shift/Alt (a non-Replace combine mode) draws the outline instead, Photoshop style.
  return uses_patch_drag(tool_) && !polygon_lassoing_ && !selection_.isEmpty() && !mask_target_refuses_tool(tool_) &&
         !channel_view_refuses_tool(tool_) && !editing_grayscale_target() &&
         selection_operation(modifiers) == SelectionMode::Replace && selection_.contains(document_point);
}

void CanvasWidget::refresh_after_selection_change() {
  if (brush_panel_ != nullptr) {
    brush_panel_->refresh_commands();
  }
  // What a press does inside the old or the new selection changed, with no mouse move to say
  // so. Gestures set their own cursor, and their release refreshes it.
  if (pointer_inside_ && (tool_ == CanvasTool::Move || tool_has_selection_temporary_move(tool_)) &&
      !pointer_gesture_active() && !polygon_lassoing_ && !magnetic_lassoing_) {
    refresh_tool_cursor();
  }
}

void CanvasWidget::apply_selection_move(QPoint delta) {
  // Translate the snapshot taken at the press by the cumulative delta so dragging
  // partway off-canvas and back is lossless (the setters re-clip to the canvas).
  if (selection_mask_before_edit_alpha_.isNull()) {
    set_selection_from_region(selection_before_edit_.translated(delta));
  } else {
    set_selection_from_mask(selection_before_edit_.translated(delta),
                            selection_mask_before_edit_bounds_.translated(delta),
                            selection_mask_before_edit_alpha_);
  }
  // A moved marquee stays resizable: its handles travel with it.
  if (marquee_shape_before_edit_.has_value() && !selection_.isEmpty()) {
    marquee_shape_ = *marquee_shape_before_edit_;
    marquee_shape_->rect.translate(delta);
  }
}

void CanvasWidget::preview_selection_move(QPoint delta) {
  // GitHub issue 603: rebuilding the display region from a large soft mask and
  // retracing the marching ants on every move made dragging a big Lasso
  // selection crawl. Mid-drag the press-time state is translated instead: the
  // regions shift, the mask image is shared (cropped only where the canvas edge
  // cuts it, as the setter does) and the ants loops move by the step. This
  // builds the same selection as set_selection_from_mask; where the canvas
  // edge cuts it the outline is retraced. Release runs apply_selection_move
  // for the committed result.
  const auto step = delta - selection_move_preview_delta_;
  selection_move_preview_delta_ = delta;
  if (step.isNull()) {
    return;
  }
  auto moved = selection_before_edit_.translated(delta);
  auto display = (selection_display_region_before_edit_.isEmpty() ? selection_before_edit_
                                                                   : selection_display_region_before_edit_)
                     .translated(delta);
  auto mask = selection_mask_before_edit_alpha_;
  auto mask_bounds = mask.isNull() ? QRect() : selection_mask_before_edit_bounds_.translated(delta);
  bool clipped = false;
  if (document_ != nullptr) {
    const QRect canvas_rect(0, 0, document_->width(), document_->height());
    clipped = !canvas_rect.contains(moved.boundingRect()) || (!mask.isNull() && !canvas_rect.contains(mask_bounds));
    if (clipped) {
      moved = moved.intersected(canvas_rect);
      display = display.intersected(canvas_rect);
      if (!mask.isNull()) {
        const auto clipped_bounds = mask_bounds.intersected(canvas_rect);
        if (clipped_bounds.isEmpty()) {
          mask = QImage();
        } else {
          mask = mask.copy(clipped_bounds.translated(-mask_bounds.topLeft()));
          mask_bounds = clipped_bounds;
        }
      }
    }
  }
  // Loops traced from a cut selection would carry the cut along, so moving
  // into or out of the canvas edge retraces.
  if (clipped || selection_move_preview_clipped_) {
    invalidate_selection_outline();
  } else {
    shift_selection_outline(step);
  }
  selection_move_preview_clipped_ = clipped;
  selection_ = std::move(moved);
  if (selection_.isEmpty() || mask.isNull() || (clipped && !selection_mask_has_partial_alpha(mask))) {
    selection_display_region_ = selection_;
    selection_mask_bounds_ = {};
    selection_mask_alpha_ = QImage();
  } else {
    selection_display_region_ = display.isEmpty() ? selection_ : std::move(display);
    selection_mask_bounds_ = mask_bounds;
    selection_mask_alpha_ = std::move(mask);
  }
  marquee_shape_.reset();
  if (marquee_shape_before_edit_.has_value() && !selection_.isEmpty()) {
    marquee_shape_ = *marquee_shape_before_edit_;
    marquee_shape_->rect.translate(delta);
  }
}

void CanvasWidget::nudge_selection(QPoint delta) {
  if (selection_.isEmpty()) {
    return;
  }
  const auto before = capture_selection_snapshot();
  if (selection_mask_alpha_.isNull()) {
    set_selection_from_region(selection_.translated(delta));
  } else {
    set_selection_from_mask(selection_.translated(delta), selection_mask_bounds_.translated(delta),
                            selection_mask_alpha_);
  }
  if (before.marquee_shape.has_value() && !selection_.isEmpty()) {
    marquee_shape_ = *before.marquee_shape;
    marquee_shape_->rect.translate(delta);
  }
  emit_info_for_widget_position(last_mouse_position_);
  update();
  // Coalesce consecutive nudges (incl. key auto-repeat) into one undo step that
  // returns to the position before the run started.
  record_selection_history(tr("Move Selection"), before, /*coalesce=*/true);
}

void CanvasWidget::capture_selection_before_edit() {
  selection_before_edit_ = selection_;
  selection_display_region_before_edit_ = selection_display_region_;
  selection_mask_before_edit_bounds_ = selection_mask_bounds_;
  selection_mask_before_edit_alpha_ = selection_mask_alpha_;
  marquee_shape_before_edit_ = marquee_shape_;
}

void CanvasWidget::clear_selection_before_edit() {
  selection_before_edit_ = QRegion();
  selection_display_region_before_edit_ = QRegion();
  selection_mask_before_edit_bounds_ = {};
  selection_mask_before_edit_alpha_ = QImage();
  marquee_shape_before_edit_.reset();
}

void CanvasWidget::restore_selection_before_edit() {
  invalidate_selection_outline();
  selection_ = selection_before_edit_;
  selection_display_region_ = selection_display_region_before_edit_;
  if (selection_display_region_.isEmpty() && !selection_.isEmpty()) {
    selection_display_region_ = selection_;
  }
  selection_mask_bounds_ = selection_mask_before_edit_bounds_;
  selection_mask_alpha_ = selection_mask_before_edit_alpha_;
  marquee_shape_ = marquee_shape_before_edit_;
  refresh_info_display();
}

CanvasWidget::SelectionSnapshot CanvasWidget::capture_selection_snapshot() const {
  return SelectionSnapshot{
      selection_, selection_display_region_, selection_mask_bounds_,
      selection_mask_alpha_, marquee_shape_,
      quick_mask_active_ ? std::optional<PixelBuffer>{quick_mask_pixels_}
                         : std::nullopt, quick_mask_active_ && quick_mask_selected_areas_};
}

void CanvasWidget::apply_selection_snapshot(const SelectionSnapshot& snapshot) {
  invalidate_selection_outline();
  selection_ = snapshot.selection;
  selection_display_region_ = snapshot.display_region;
  if (selection_display_region_.isEmpty() && !selection_.isEmpty()) {
    selection_display_region_ = selection_;
  }
  selection_mask_bounds_ = snapshot.mask_bounds;
  selection_mask_alpha_ = snapshot.mask_alpha;
  marquee_shape_ = snapshot.marquee_shape;
  if (quick_mask_active_) {
    if (snapshot.quick_mask_pixels.has_value()) {
      quick_mask_pixels_ = *snapshot.quick_mask_pixels;
      if (snapshot.quick_mask_selected_areas != quick_mask_selected_areas_) {
        invert_coverage(quick_mask_pixels_);
      }
    } else {
      quick_mask_active_ = false;
      quick_mask_pixels_ = selection_as_grayscale();
      if (quick_mask_selected_areas_) {
        invert_coverage(quick_mask_pixels_);
      }
      quick_mask_active_ = true;
    }
    ++quick_mask_revision_;
    invalidate_quick_mask_display();
    if (quick_mask_changed_callback_) {
      quick_mask_changed_callback_();
    }
  } else if (snapshot.quick_mask_pixels.has_value()) {
    auto selection = *snapshot.quick_mask_pixels;
    if (snapshot.quick_mask_selected_areas) {
      invert_coverage(selection);
    }
    apply_grayscale_to_selection(selection);
  }
  refresh_info_display();
  refresh_after_selection_change();
  update();
}

void CanvasWidget::set_selection_dash_offset_for_testing(int offset) {
  selection_timer_.stop();
  selection_dash_offset_ = ((offset % 8) + 8) % 8;
  update();
}

CanvasWidget::SelectionSnapshot CanvasWidget::selection_snapshot_before_edit() const {
  return SelectionSnapshot{selection_before_edit_, selection_display_region_before_edit_,
                           selection_mask_before_edit_bounds_,
                           selection_mask_before_edit_alpha_, marquee_shape_before_edit_, std::nullopt};
}

namespace {
bool pixel_buffers_equal(const PixelBuffer& a, const PixelBuffer& b) {
  return a.width() == b.width() && a.height() == b.height() &&
         a.format() == b.format() &&
         std::equal(a.data().begin(), a.data().end(), b.data().begin(),
                    b.data().end());
}

bool selection_snapshots_equal(const CanvasWidget::SelectionSnapshot& a,
                               const CanvasWidget::SelectionSnapshot& b) {
  // Compare the committed selection region and any soft-edge mask; the display
  // region is derived from these, so it does not need its own comparison.
  if (a.selection != b.selection || a.mask_bounds != b.mask_bounds ||
      a.mask_alpha != b.mask_alpha || a.marquee_shape != b.marquee_shape ||
      a.quick_mask_pixels.has_value() != b.quick_mask_pixels.has_value()) {
    return false;
  }
  return !a.quick_mask_pixels.has_value() ||
         pixel_buffers_equal(*a.quick_mask_pixels, *b.quick_mask_pixels);
}
}  // namespace

void CanvasWidget::record_selection_history(QString label, const SelectionSnapshot& before, bool coalesce) {
  if (!selection_history_callback_) {
    return;
  }
  if (selection_snapshots_equal(before, capture_selection_snapshot())) {
    return;
  }
  selection_history_callback_(std::move(label), before, coalesce);
}

void CanvasWidget::run_selection_command(QString label, const std::function<void()>& command) {
  const auto before = capture_selection_snapshot();
  command();
  record_selection_history(std::move(label), before);
}

void CanvasWidget::finish_quick_mask_edit() {
  if (!quick_mask_edit_before_.has_value()) {
    return;
  }
  auto before = std::move(*quick_mask_edit_before_);
  auto label = std::move(quick_mask_edit_label_);
  quick_mask_edit_before_.reset();
  quick_mask_edit_label_.clear();
  quick_mask_edit_dirty_ = QRegion();
  record_selection_history(std::move(label), before);
  if (quick_mask_changed_callback_) {
    quick_mask_changed_callback_();
  }
}

void CanvasWidget::apply_selection_mask(QRect bounds, QImage alpha, SelectionMode operation, QString history_label) {
  if (document_ == nullptr) {
    return;
  }
  selection_edges_visible_ = true;
  capture_selection_before_edit();
  const auto previous_operation = selection_operation_;
  selection_operation_ = operation;
  // An empty or all-zero mask is an empty candidate: Replace deselects, the other
  // operations keep or clear the selection as their boolean says.
  combine_selection_from_mask(bounds, std::move(alpha));
  selection_operation_ = previous_operation;
  record_selection_history(std::move(history_label), selection_snapshot_before_edit());
  clear_selection_before_edit();
  refresh_info_display();
  update();
}

void CanvasWidget::combine_selection_from_region(const QRegion& candidate) {
  // Replace ignores the selection before the edit, so a soft one (an
  // anti-aliased Lasso) must not route each marquee drag move through a mask
  // the size of both selections' bounds (GitHub issue 340).
  if (selection_mask_before_edit_alpha_.isNull() ||
      (selection_operation_ == SelectionMode::Replace && !candidate.isEmpty())) {
    set_selection_from_region(combine_selection(candidate));
    return;
  }
  const auto candidate_bounds = candidate.boundingRect();
  combine_selection_from_mask(candidate, candidate_bounds, hard_mask_from_region(candidate, candidate_bounds));
}

void CanvasWidget::combine_selection_from_mask(QRect candidate_bounds, QImage candidate_alpha) {
  auto candidate = selection_region_from_mask(candidate_alpha, candidate_bounds);
  combine_selection_from_mask(std::move(candidate), candidate_bounds, std::move(candidate_alpha));
}

void CanvasWidget::combine_selection_from_mask(QRegion candidate, QRect candidate_bounds, QImage candidate_alpha) {
  if (candidate.isEmpty() || candidate_bounds.isEmpty() || candidate_alpha.isNull()) {
    if (selection_operation_ == SelectionMode::Replace) {
      set_selection_from_region(QRegion());
    } else {
      restore_selection_before_edit();
    }
    return;
  }

  if (selection_operation_ == SelectionMode::Replace) {
    set_selection_from_mask(candidate, candidate_bounds, std::move(candidate_alpha));
    return;
  }

  if (selection_mask_before_edit_alpha_.isNull() && selection_operation_ != SelectionMode::Replace &&
      selection_before_edit_.isEmpty()) {
    set_selection_from_mask(selection_operation_ == SelectionMode::Subtract ? QRegion() : candidate, candidate_bounds,
                            selection_operation_ == SelectionMode::Subtract ? QImage() : std::move(candidate_alpha));
    return;
  }

  QRect bounds = candidate_bounds;
  if (!selection_mask_before_edit_alpha_.isNull()) {
    bounds = bounds.united(selection_mask_before_edit_bounds_);
  } else if (!selection_before_edit_.isEmpty()) {
    bounds = bounds.united(selection_before_edit_.boundingRect());
  }
  if (document_ != nullptr) {
    bounds = bounds.intersected(QRect(0, 0, document_->width(), document_->height()));
  }
  if (bounds.isEmpty()) {
    set_selection_from_region({});
    return;
  }

  // The combine itself is in selection_mask_ops: outside the candidate's rect an Add or a
  // Subtract leaves the selection as it was, so only that rect is combined pixel by pixel and
  // the rest is a row copy (the cost of a small change no longer follows the canvas). The
  // reference twin is the whole-mask walk it replaced; both give the same bytes.
  const SelectionMaskBase base{selection_before_edit_, selection_mask_before_edit_alpha_,
                               selection_mask_before_edit_bounds_};
  QImage combined =
      selection_fast_paths_
          ? combine_selection_alpha(base, candidate_alpha, candidate_bounds, bounds, selection_operation_)
          : combine_selection_alpha_reference(base, candidate_alpha, candidate_bounds, bounds, selection_operation_);

  // Compute the region before the call: as a sibling argument of
  // std::move(combined) it would read the image after the move emptied it
  // (argument evaluation order is unspecified; MSVC goes right-to-left).
  auto combined_region = selection_region_from_mask(combined, bounds);
  set_selection_from_mask(std::move(combined_region), bounds, std::move(combined));
}

}  // namespace patchy::ui
