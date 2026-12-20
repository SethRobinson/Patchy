// CanvasWidget's Selection Brush (GitHub issue 801; docs/selection-brush.md): a round brush
// that paints selection coverage. The stroke's coverage lives in core
// (core/selection_brush.hpp); this file owns the stroke lifecycle, the coverage-weighted tint of
// the resulting selection, the brush cursor and the tool's options.
//
// Legal boundary (docs/legal-constraints-selection.md, "Selection Brush"): the stroke paints
// exactly where the pointer goes. It never reads an image pixel, so it has no color or edge
// test, no region growing, no segmentation and no snapping; it shows no icon, pin or other
// clickable marker for a painted selection; and nothing of a stroke is kept once it is
// committed. Keep it that way: a change that makes the stroke follow the image needs a new
// review first.

#include "ui/canvas_widget.hpp"

#include "core/selection_brush.hpp"
#include "ui/background_workers.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/selection_mask_ops.hpp"
#include "ui/selection_outline.hpp"

#include <QApplication>
#include <QMetaObject>
#include <QPointer>
#include <QRegion>

#include <QColor>
#include <QCursor>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QScopedValueRollback>
#include <QRgb>
#include <QTransform>
#include <Qt>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

void CanvasWidget::set_selection_brush_size(int size) {
  const QRect previous_outline =
      brush_hover_position_valid_ && brush_outline_uses_overlay() ? brush_hover_outline_rect() : QRect();
  selection_brush_size_ = std::clamp(size, patchy::kMinSelectionBrushSize, patchy::kMaxSelectionBrushSize);
  update_tool_cursor();
  invalidate_brush_hover_outline(previous_outline);
}

int CanvasWidget::selection_brush_size() const noexcept {
  return selection_brush_size_;
}

void CanvasWidget::set_selection_brush_hardness(int percent) {
  const QRect previous_outline =
      brush_hover_position_valid_ && brush_outline_uses_overlay() ? brush_hover_outline_rect() : QRect();
  selection_brush_hardness_ = std::clamp(percent, 0, 100);
  update_tool_cursor();
  invalidate_brush_hover_outline(previous_outline);
}

int CanvasWidget::selection_brush_hardness() const noexcept {
  return selection_brush_hardness_;
}

void CanvasWidget::set_selection_brush_opacity(int percent) {
  selection_brush_opacity_ = std::clamp(percent, 0, 100);
}

int CanvasWidget::selection_brush_opacity() const noexcept {
  return selection_brush_opacity_;
}

void CanvasWidget::set_selection_brush_overlay(QColor color, int opacity_percent) {
  if (!color.isValid()) {
    color = QColor(255, 0, 0);  // color-literal-ok: Quick Mask's red, the overlay's default
  }
  color.setAlpha(255);
  const int opacity = std::clamp(opacity_percent, 0, 100);
  if (selection_brush_overlay_color_ != color || selection_brush_overlay_opacity_ != opacity) {
    selection_brush_overlay_color_ = color;
    selection_brush_overlay_opacity_ = opacity;
    selection_brush_tiles_.clear();
    if (tool_ == CanvasTool::SelectionBrush) {
      update();
    }
  }
}

QColor CanvasWidget::selection_brush_overlay_color() const noexcept {
  return selection_brush_overlay_color_;
}

int CanvasWidget::selection_brush_overlay_opacity() const noexcept {
  return selection_brush_overlay_opacity_;
}

bool CanvasWidget::selection_brush_stroke_active() const noexcept {
  return selection_brushing_;
}

namespace {
constexpr int kOverlayTileSize = 128;

// The tint is cached in tiles of "tile space": the document scaled by `scale`, which is 1 from
// 100% up (a tile pixel is a document pixel) and the screen's scale below it (a tile pixel is
// a screen pixel that averages a block of document pixels). Tile column k starts at the
// document column block_start(k); the blocks are whole pixels, in order, with no gaps.
[[nodiscard]] int block_start(int tile_coordinate, double scale) {
  return scale >= 1.0 ? tile_coordinate : static_cast<int>(std::floor(static_cast<double>(tile_coordinate) / scale));
}

// The tile column that holds a document column.
[[nodiscard]] int block_of(int document_coordinate, double scale) {
  if (scale >= 1.0) {
    return document_coordinate;
  }
  auto block = static_cast<int>(std::floor(static_cast<double>(document_coordinate) * scale));
  while (block_start(block + 1, scale) <= document_coordinate) {
    ++block;
  }
  while (block > 0 && block_start(block, scale) > document_coordinate) {
    --block;
  }
  return block;
}

[[nodiscard]] QRect tile_space_rect(QRect document_rect, double scale) {
  return QRect(QPoint(block_of(document_rect.left(), scale), block_of(document_rect.top(), scale)),
               QPoint(block_of(document_rect.right(), scale), block_of(document_rect.bottom(), scale)));
}

template <typename Function>
void for_selection_tiles(QRect bounds, Function visit) {
  if (bounds.isEmpty()) {
    return;
  }
  for (int y = bounds.top() / kOverlayTileSize; y <= bounds.bottom() / kOverlayTileSize; ++y) {
    for (int x = bounds.left() / kOverlayTileSize; x <= bounds.right() / kOverlayTileSize; ++x) {
      visit(QPoint(x * kOverlayTileSize, y * kOverlayTileSize));
    }
  }
}
}  // namespace

std::int64_t CanvasWidget::selection_brush_overlay_pixels() const noexcept {
  return static_cast<std::int64_t>(selection_brush_tiles_.size()) * kOverlayTileSize * kOverlayTileSize;
}

void CanvasWidget::begin_selection_brush_stroke(QPoint document_point, Qt::KeyboardModifiers modifiers) {
  if (document_ == nullptr) {
    return;
  }
  capture_selection_before_edit();
  // The tool has Add and Subtract only. Shift adds and the subtract key subtracts, as on the
  // other selection tools; with nothing selected there is nothing to subtract from, so the
  // keys leave the tool's own mode (selection_operation).
  auto operation = selection_operation(modifiers);
  if (operation != SelectionMode::Subtract) {
    operation = SelectionMode::Add;
  }
  selection_operation_ = operation;
  selection_brushing_ = true;
  // The plane starts as a rect around the first dab and grows with the stroke
  // (SelectionBrushStroke), so a press costs the tip's area, not the canvas's.
  selection_brush_stroke_.emplace(document_->width(), document_->height(), selection_brush_size_,
                                  selection_brush_hardness_, selection_brush_opacity_);
  reset_selection_brush_live_outline();
  selection_brush_live_region_ = selection_display_region_.isEmpty() ? selection_ : selection_display_region_;
  selection_brush_last_document_point_ = document_point;
  stamp_selection_brush_segment(document_point, document_point);
}

void CanvasWidget::extend_selection_brush_stroke(QPoint document_point) {
  if (!selection_brushing_ || document_point == selection_brush_last_document_point_) {
    return;
  }
  stamp_selection_brush_segment(selection_brush_last_document_point_, document_point);
  selection_brush_last_document_point_ = document_point;
}

void CanvasWidget::cancel_selection_brush_stroke() {
  if (!selection_brush_stroke_) {
    return;
  }
  const auto shown = to_qrect(selection_brush_stroke_->painted_rect());
  selection_brushing_ = false;
  selection_brush_stroke_.reset();
  reset_selection_brush_live_outline();
  clear_selection_before_edit();
  invalidate_selection_brush_tiles(shown);
  update(widget_rect_for_document_rect(shown));
}

void CanvasWidget::invalidate_selection_brush_tiles(QRect dirty) {
  if (document_ == nullptr || selection_brush_tiles_.isEmpty()) {
    return;
  }
  dirty = dirty.intersected(QRect(0, 0, document_->width(), document_->height()));
  if (dirty.isEmpty()) {
    return;
  }
  for_selection_tiles(tile_space_rect(dirty, selection_brush_tile_scale_),
                      [this](QPoint origin) { selection_brush_tiles_.remove(origin); });
}

void CanvasWidget::stamp_selection_brush_segment(QPoint from, QPoint to) {
  if (!selection_fast_paths_) {
    // The reference (set_selection_fast_paths_for_testing): the capsule pixel by pixel, and
    // every tile its box touches dropped and built again at the next paint.
    const auto dirty = to_qrect(selection_brush_stroke_->stamp_reference(from.x(), from.y(), to.x(), to.y()));
    if (!dirty.isEmpty()) {
      selection_brush_live_pending_ = selection_brush_live_pending_.united(dirty);
      invalidate_selection_brush_tiles(dirty);
      update(widget_rect_for_document_rect(dirty));
    }
    return;
  }
  (void)selection_brush_stroke_->stamp(from.x(), from.y(), to.x(), to.y());
  // A segment mostly runs over coverage the stroke already has. Only what it raised is
  // redrawn: the tiles on screen are patched in place and the repaint covers that rect.
  const auto changed = to_qrect(selection_brush_stroke_->changed_rect());
  if (!changed.isEmpty()) {
    selection_brush_live_pending_ = selection_brush_live_pending_.united(changed);
    patch_selection_brush_tiles();
    update(widget_rect_for_document_rect(changed));
  }
}

// Redraws, in the tiles the cache holds, the tile rows the last stamp changed: per row, the
// columns from its first changed document pixel to its last. A tile that was never painted
// stays out of the cache and is built whole when a paint needs it.
void CanvasWidget::patch_selection_brush_tiles() {
  if (selection_brush_tiles_.isEmpty() || document_ == nullptr || !selection_brush_stroke_) {
    return;
  }
  const auto spans = selection_brush_stroke_->changed_spans();
  const auto changed = to_qrect(selection_brush_stroke_->changed_rect());
  if (spans.empty() || changed.isEmpty()) {
    return;
  }
  const auto scale = selection_brush_tile_scale_;
  const QRect canvas(0, 0, document_->width(), document_->height());
  // The selection under every block the change touches, fetched once.
  const auto tiles = tile_space_rect(changed, scale);
  const QRect base_rect =
      QRect(QPoint(block_start(tiles.left(), scale), block_start(tiles.top(), scale)),
            QPoint(block_start(tiles.right() + 1, scale) - 1, block_start(tiles.bottom() + 1, scale) - 1))
          .intersected(canvas);
  const auto base = selection_coverage_buffer(base_rect);
  const auto colors = selection_brush_overlay_colors();
  std::size_t index = 0;
  while (index < spans.size()) {
    const auto row = block_of(spans[index].y, scale);
    const auto next_row_start = block_start(row + 1, scale);
    auto left = spans[index].left;
    auto right = spans[index].right;
    for (++index; index < spans.size() && spans[index].y < next_row_start; ++index) {
      left = std::min(left, spans[index].left);
      right = std::max(right, spans[index].right);
    }
    const auto first = block_of(left, scale);
    const auto last = block_of(right - 1, scale);
    const auto tile_y = row / kOverlayTileSize * kOverlayTileSize;
    for (auto tile_x = first / kOverlayTileSize * kOverlayTileSize; tile_x <= last; tile_x += kOverlayTileSize) {
      const auto found = selection_brush_tiles_.find(QPoint(tile_x, tile_y));
      if (found == selection_brush_tiles_.end()) {
        continue;
      }
      const QRect area(QPoint(std::max(first, tile_x), row),
                       QPoint(std::min(last, tile_x + kOverlayTileSize - 1), row));
      render_selection_brush_tint(found.value(), QPoint(tile_x, tile_y), area, colors, base, base_rect);
      ++selection_brush_tile_patches_;
    }
  }
}

// The release: the stroke's coverage joins the selection by the plain boolean, as one undo
// step named after the tool. Nothing of the stroke is kept afterward.
void CanvasWidget::finish_selection_brush_stroke() {
  if (!selection_brushing_) {
    return;
  }
  // The ants on screen now: the stroke's live ones, else the committed selection's when the
  // paint traced them for this view. They stay up until the result's trace lands.
  std::optional<SelectionOutlineScreenPaths> bridge = selection_brush_live_outline_paths();
  selection_brushing_ = false;
  if (!bridge.has_value() && selection_outline_screen_valid_ && selection_outline_screen_zoom_ == zoom_ &&
      selection_outline_screen_pan_ == pan_ && selection_outline_screen_angle_ == view_rotation_degrees_ &&
      selection_outline_screen_flipped_ == view_flipped_ && selection_outline_screen_viewport_ == rect()) {
    bridge = selection_outline_screen_paths_;
  }
  auto stroke = std::move(selection_brush_stroke_);
  selection_brush_stroke_.reset();
  reset_selection_brush_live_outline();
  if (document_ == nullptr || !stroke.has_value() || stroke->empty()) {
    restore_selection_before_edit();
    clear_selection_before_edit();
    update();
    return;
  }

  const auto bounds = to_qrect(stroke->painted_rect());
  const auto coverage = stroke->painted_coverage();
  QImage mask(bounds.size(), QImage::Format_Grayscale8);
  for (int y = 0; y < bounds.height(); ++y) {
    std::memcpy(mask.scanLine(y),
                coverage.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(bounds.width()),
                static_cast<std::size_t>(bounds.width()));
  }
  const bool subtract = selection_operation_ == SelectionMode::Subtract;
  // Other selection edits invalidate the whole display. Here every pixel outside the stroke
  // is identical, and the tiles under it already show the result: they were drawn by the
  // combine the commit uses (render_selection_brush_tint). They stay, so the release's
  // repaint rebuilds nothing. The reference drops them and rebuilds them from the commit.
  if (!selection_fast_paths_) {
    invalidate_selection_brush_tiles(bounds);
  }
  {
    const QScopedValueRollback<bool> committing(committing_selection_brush_, true);
    combine_selection_from_mask(bounds, std::move(mask));
  }
  if (status_callback_) {
    status_callback_(subtract ? tr("Selection Brush subtracted from the selection")
                              : tr("Selection Brush added to the selection"));
  }
  record_selection_history(tr("Selection Brush"), selection_snapshot_before_edit());
  clear_selection_before_edit();
  refresh_info_display();
  if (selection_fast_paths_ && !selection_.isEmpty()) {
    trace_selection_outline_in_background(bridge.value_or(SelectionOutlineScreenPaths{}));
  }
  update(widget_rect_for_document_rect(bounds));
}

QRect CanvasWidget::selection_brush_stroke_plane_for_testing() const {
  return selection_brush_stroke_ ? to_qrect(selection_brush_stroke_->plane_rect()) : QRect();
}

namespace {
// The view the live ants are traced for, captured on the GUI thread.
struct LiveOutlineView {
  double zoom{1.0};
  QPointF pan;
  bool axis_aligned{true};
  QTransform to_widget;
  QRect viewport;
};

// A trace of the ants for one view: the loops (device space below 100% on an upright view,
// document space otherwise) and the paths drawn from them.
struct OutlineTrace {
  std::vector<OutlineLoop> loops;
  bool device{false};
  bool device_covers_selection{false};  // the device trace held the whole selection
  SelectionOutlineScreenPaths paths;
};

// The ants of `region` for `view`, traced exactly as ensure_selection_outline_screen_path traces
// the committed selection. Pure, so it runs on a worker.
[[nodiscard]] OutlineTrace trace_outline_for_view(const QRegion& region, const LiveOutlineView& view) {
  OutlineTrace trace;
  const auto padded_viewport = QRectF(view.viewport).adjusted(-2.0, -2.0, 2.0, 2.0);
  if (view.axis_aligned && view.zoom < 1.0) {
    trace.device = true;
    trace.loops = trace_device_selection_outlines(region, view.zoom, view.pan, padded_viewport);
    trace.paths = build_selection_outline_screen_paths(trace.loops, 1.0, QPointF(0.0, 0.0), padded_viewport);
    const auto bounds = region.boundingRect();
    trace.device_covers_selection =
        padded_viewport.contains(QRectF(view.pan.x() + bounds.x() * view.zoom, view.pan.y() + bounds.y() * view.zoom,
                                        bounds.width() * view.zoom, bounds.height() * view.zoom));
    return trace;
  }
  trace.loops = trace_selection_outlines(region);
  trace.paths = view.axis_aligned
                    ? build_selection_outline_screen_paths(trace.loops, view.zoom, view.pan, padded_viewport)
                    : build_selection_outline_screen_paths(trace.loops, view.to_widget, padded_viewport);
  return trace;
}
}  // namespace

// After a release the committed selection's ants are traced on a worker too, so the release's
// first repaint (and a new stroke pressed right after it) never waits for the trace. Until the
// trace lands the paint keeps `bridge`, the ants that were on screen, and the result goes into
// the outline caches as if the paint had traced it. Anything that changes the selection or its
// outline before then (invalidate_selection_outline) drops the job, and the paint traces as before.
void CanvasWidget::trace_selection_outline_in_background(SelectionOutlineScreenPaths bridge) {
  LiveOutlineView view{zoom_, pan_, view_axis_aligned(), view_transform().to_widget(), rect()};
  selection_outline_bridge_paths_ = std::move(bridge);
  selection_outline_bridge_map_ = view.to_widget;
  selection_outline_tracing_ = true;
  auto* app = QApplication::instance();
  QPointer<CanvasWidget> widget(this);
  run_tracked_background_worker([app, widget, generation = selection_outline_generation_,
                                 region = selection_display_region_.isEmpty() ? selection_ : selection_display_region_,
                                 view]() {
    auto trace = trace_outline_for_view(region, view);
    QMetaObject::invokeMethod(
        app,
        [widget, generation, trace = std::move(trace), view]() mutable {
          if (widget == nullptr || !widget->selection_outline_tracing_ ||
              generation != widget->selection_outline_generation_) {
            return;
          }
          auto& canvas = *widget;
          canvas.selection_outline_tracing_ = false;
          canvas.selection_outline_bridge_paths_ = {};
          canvas.update();
          if (canvas.view_transform().to_widget() != view.to_widget || canvas.rect() != view.viewport) {
            return;  // the view moved: the next paint traces for it
          }
          if (trace.device) {
            canvas.selection_outline_device_valid_ = trace.device_covers_selection;
            canvas.selection_outline_device_loops_ =
                trace.device_covers_selection ? std::move(trace.loops) : std::vector<OutlineLoop>{};
            canvas.selection_outline_device_zoom_ = canvas.zoom_;
            canvas.selection_outline_device_pan_ = canvas.pan_;
            canvas.selection_outline_device_offset_ = {};
          } else {
            canvas.selection_outline_loops_ = std::move(trace.loops);
            canvas.selection_outline_dirty_ = false;
            canvas.selection_outline_offset_ = {};
          }
          canvas.selection_outline_screen_paths_ = std::move(trace.paths);
          canvas.selection_outline_screen_zoom_ = canvas.zoom_;
          canvas.selection_outline_screen_pan_ = canvas.pan_;
          canvas.selection_outline_screen_angle_ = canvas.view_rotation_degrees_;
          canvas.selection_outline_screen_flipped_ = canvas.view_flipped_;
          canvas.selection_outline_screen_viewport_ = view.viewport;
          canvas.selection_outline_screen_valid_ = true;
          ++canvas.selection_outline_trace_count_;
          ++canvas.selection_outline_background_traces_;
        },
        Qt::QueuedConnection);
  });
}

// The ants that stay on screen while the release's trace runs, when they fit the view.
const SelectionOutlineScreenPaths* CanvasWidget::selection_outline_bridge() const {
  if (!selection_outline_tracing_ || view_transform().to_widget() != selection_outline_bridge_map_) {
    return nullptr;
  }
  return &selection_outline_bridge_paths_;
}

void CanvasWidget::reset_selection_brush_live_outline() {
  ++selection_brush_live_generation_;  // a job still running belongs to the stroke before
  selection_brush_live_in_flight_ = false;
  selection_brush_live_region_ = QRegion();
  selection_brush_live_pending_ = QRect();
  selection_brush_live_paths_ = {};
  selection_brush_live_paths_valid_ = false;
}

// Called from the marching-ants tick (every 120 ms) during a stroke: at most one job runs at a
// time, so the ants retrace at most once a tick and never on the paint path. The GUI thread
// copies only what the stroke painted since the last job (its rect of the plane); the worker
// combines it with the committed selection as a release would, takes the half-covered pixels
// as the ants do (selection_display_region_), puts them in place of that rect in the live
// region and traces the result. Its cost is the stroke's new area plus the outline, and it
// leaves the moves and the repaints alone.
void CanvasWidget::schedule_selection_brush_live_outline() {
  if (!selection_brushing_ || !selection_brush_stroke_ || selection_brush_live_in_flight_ || document_ == nullptr ||
      !selection_edges_drawn()) {
    return;
  }
  LiveOutlineView view{zoom_, pan_, view_axis_aligned(), view_transform().to_widget(), rect()};
  const bool view_moved = selection_brush_live_paths_valid_ && (selection_brush_live_paths_map_ != view.to_widget ||
                                                                selection_brush_live_paths_viewport_ != view.viewport);
  const auto plane = to_qrect(selection_brush_stroke_->plane_rect());
  const auto pending = selection_brush_live_pending_.intersected(plane);
  if (pending.isEmpty() && !view_moved) {
    return;
  }
  QImage candidate;
  if (!pending.isEmpty()) {
    candidate = QImage(pending.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < pending.height(); ++y) {
      const auto row = selection_brush_stroke_->plane_row(pending.top() + y);
      std::memcpy(candidate.scanLine(y), row.data() + (pending.left() - plane.x()),
                  static_cast<std::size_t>(pending.width()));
    }
  }
  selection_brush_live_pending_ = QRect();
  selection_brush_live_in_flight_ = true;
  auto* app = QApplication::instance();
  QPointer<CanvasWidget> widget(this);
  run_tracked_background_worker([app, widget, generation = selection_brush_live_generation_,
                                 live = selection_brush_live_region_, base_region = selection_,
                                 base_alpha = selection_mask_alpha_, base_bounds = selection_mask_bounds_,
                                 candidate = std::move(candidate), pending, operation = selection_operation_,
                                 view]() mutable {
    if (!pending.isEmpty()) {
      // On an empty selection a commit takes the stroke itself (Add) or nothing (Subtract).
      const bool empty_base = base_alpha.isNull() && base_region.isEmpty();
      const SelectionMaskBase base{base_region, base_alpha, base_bounds};
      const auto combined = empty_base ? (operation == SelectionMode::Subtract ? QImage() : candidate)
                                       : combine_selection_alpha(base, candidate, pending, pending, operation);
      live = live.subtracted(QRegion(pending));
      if (!combined.isNull()) {
        live = live.united(region_from_alpha_mask(combined, pending, 128U));
      }
    }
    auto paths = trace_outline_for_view(live, view).paths;
    QMetaObject::invokeMethod(
        app,
        [widget, generation, live = std::move(live), paths = std::move(paths), view]() mutable {
          if (widget == nullptr || generation != widget->selection_brush_live_generation_) {
            return;
          }
          widget->selection_brush_live_in_flight_ = false;
          if (!widget->selection_brushing_) {
            return;
          }
          widget->selection_brush_live_region_ = std::move(live);
          widget->selection_brush_live_paths_ = std::move(paths);
          widget->selection_brush_live_paths_map_ = view.to_widget;
          widget->selection_brush_live_paths_viewport_ = view.viewport;
          widget->selection_brush_live_paths_valid_ = true;
          ++widget->selection_brush_live_traces_;
          widget->update();
        },
        Qt::QueuedConnection);
  });
}

// The live ants for the paint, mapped to the view when it changed since they were traced
// (a wheel zoom or an edge scroll mid-stroke; the next job retraces them for it).
std::optional<SelectionOutlineScreenPaths> CanvasWidget::selection_brush_live_outline_paths() const {
  if (!selection_brushing_ || !selection_brush_live_paths_valid_) {
    return std::nullopt;
  }
  const auto to_widget = view_transform().to_widget();
  if (to_widget == selection_brush_live_paths_map_) {
    return selection_brush_live_paths_;
  }
  bool invertible = false;
  const auto back = selection_brush_live_paths_map_.inverted(&invertible);
  if (!invertible) {
    return std::nullopt;
  }
  const auto remap = back * to_widget;
  return SelectionOutlineScreenPaths{remap.map(selection_brush_live_paths_.marching),
                                     remap.map(selection_brush_live_paths_.pinpoint)};
}

// The scale of tile space: screen pixels below 100% (so a tile is drawn as it is, with no
// scaling, and a repaint costs the screen area whatever the document's size), document pixels
// from 100% up.
double CanvasWidget::selection_brush_overlay_scale() const {
  if (!selection_fast_paths_) {
    return 1.0;  // the reference: document pixels at every zoom, scaled when they are drawn
  }
  return std::min(1.0, zoom_ * devicePixelRatioF());
}

std::array<QRgb, 256> CanvasWidget::selection_brush_overlay_colors() const {
  std::array<QRgb, 256> colors;
  for (int value = 0; value < 256; ++value) {
    const int alpha = (value * selection_brush_overlay_opacity_ + 50) / 100;
    colors[static_cast<std::size_t>(value)] =
        qPremultiply(qRgba(selection_brush_overlay_color_.red(), selection_brush_overlay_color_.green(),
                           selection_brush_overlay_color_.blue(), alpha));
  }
  return colors;
}

// Draws `area` (tile space, inside the tile at `tile_origin`) from the selection coverage in
// `base` (document rect `base_rect`, which holds every block of the area) and the stroke
// being painted. It uses the same combine a commit does, so a tile painted during a stroke
// equals the one built from the committed selection afterward. Below 100% a tile pixel is
// the mean of its block of document pixels.
void CanvasWidget::render_selection_brush_tint(QImage& tile, QPoint tile_origin, QRect area,
                                               const std::array<QRgb, 256>& colors, const PixelBuffer& base,
                                               QRect base_rect) const {
  if (document_ == nullptr || area.isEmpty() || base_rect.isEmpty() || tile.isNull()) {
    return;
  }
  const auto scale = selection_brush_tile_scale_;
  // Scratch kept between calls: a stroke's move patches a few hundred tile rows.
  thread_local std::vector<int> columns;
  thread_local std::vector<int> rows;
  thread_local std::vector<std::uint8_t> line;
  thread_local std::vector<std::uint32_t> sums;
  // Where each tile column and row of the area starts in the document, clipped to what
  // `base` holds (the canvas edge cuts the last block short).
  columns.resize(static_cast<std::size_t>(area.width()) + 1U);
  for (std::size_t index = 0; index < columns.size(); ++index) {
    columns[index] = std::clamp(block_start(area.left() + static_cast<int>(index), scale), base_rect.left(),
                                base_rect.right() + 1);
  }
  rows.resize(static_cast<std::size_t>(area.height()) + 1U);
  for (std::size_t index = 0; index < rows.size(); ++index) {
    rows[index] = std::clamp(block_start(area.top() + static_cast<int>(index), scale), base_rect.top(),
                             base_rect.bottom() + 1);
  }
  const auto first_column = columns.front();
  const auto column_count = columns.back() - first_column;
  if (column_count <= 0) {
    return;
  }
  const auto plane = selection_brush_stroke_ ? to_qrect(selection_brush_stroke_->plane_rect()) : QRect();
  const auto overlap = plane.intersected(QRect(first_column, rows.front(), column_count, rows.back() - rows.front()));
  const bool subtract = selection_operation_ == SelectionMode::Subtract;
  line.resize(static_cast<std::size_t>(column_count));
  sums.resize(static_cast<std::size_t>(area.width()));
  for (int row = 0; row < area.height(); ++row) {
    auto* out = reinterpret_cast<QRgb*>(tile.scanLine(area.top() - tile_origin.y() + row)) +
                (area.left() - tile_origin.x());
    std::fill(sums.begin(), sums.end(), 0U);
    const auto row_start = rows[static_cast<std::size_t>(row)];
    const auto row_end = rows[static_cast<std::size_t>(row) + 1U];
    for (int doc_y = row_start; doc_y < row_end; ++doc_y) {
      const auto* source = base.row(doc_y - base_rect.y()).data() + (first_column - base_rect.x());
      if (!overlap.isEmpty() && doc_y >= overlap.top() && doc_y <= overlap.bottom()) {
        std::memcpy(line.data(), source, line.size());
        const auto stroke = selection_brush_stroke_->plane_row(doc_y);
        const auto* stroke_row = stroke.data() + (overlap.left() - plane.x());
        auto* combined = line.data() + (overlap.left() - first_column);
        const auto count = overlap.width();
        if (subtract) {
          for (int x = 0; x < count; ++x) {
            combined[x] = static_cast<std::uint8_t>(combined[x] * (255 - stroke_row[x]) / 255);
          }
        } else {
          for (int x = 0; x < count; ++x) {
            combined[x] = std::max(combined[x], stroke_row[x]);
          }
        }
        source = line.data();
      }
      for (int column = 0; column < area.width(); ++column) {
        const auto block_end = columns[static_cast<std::size_t>(column) + 1U] - first_column;
        std::uint32_t sum = 0;
        for (auto x = columns[static_cast<std::size_t>(column)] - first_column; x < block_end; ++x) {
          sum += source[x];
        }
        sums[static_cast<std::size_t>(column)] += sum;
      }
    }
    for (int column = 0; column < area.width(); ++column) {
      const auto pixels = static_cast<std::uint32_t>(
          (columns[static_cast<std::size_t>(column) + 1U] - columns[static_cast<std::size_t>(column)]) *
          (row_end - row_start));
      out[column] = pixels == 0U
                        ? QRgb{0}
                        : colors[(sums[static_cast<std::size_t>(column)] + pixels / 2U) / pixels];
    }
  }
}

QImage CanvasWidget::selection_brush_tile(QPoint tile_origin, const std::array<QRgb, 256>& colors) const {
  QImage image(kOverlayTileSize, kOverlayTileSize, QImage::Format_ARGB32_Premultiplied);
  if (image.isNull() || document_ == nullptr) {
    return {};
  }
  image.fill(Qt::transparent);
  const auto scale = selection_brush_tile_scale_;
  const QRect canvas(0, 0, document_->width(), document_->height());
  // The tile's part of the canvas. Use the same document coverage that a commit combines:
  // a hard region is rasterized only over this tile, and a soft selection is a row copy.
  const QRect area = QRect(tile_origin, QSize(kOverlayTileSize, kOverlayTileSize))
                         .intersected(tile_space_rect(canvas, scale));
  if (area.isEmpty()) {
    return image;
  }
  const QRect base_rect =
      QRect(QPoint(block_start(area.left(), scale), block_start(area.top(), scale)),
            QPoint(block_start(area.right() + 1, scale) - 1, block_start(area.bottom() + 1, scale) - 1))
          .intersected(canvas);
  render_selection_brush_tint(image, tile_origin, area, colors, selection_coverage_buffer(base_rect), base_rect);
  ++selection_brush_tile_builds_;
  return image;
}

void CanvasWidget::draw_selection_brush_overlay(QPainter& painter, const QRectF& target_rect, QRect exposed) {
  if (tool_ != CanvasTool::SelectionBrush || quick_mask_active_ || !selection_edges_drawn() ||
      !document_ || selection_brush_overlay_opacity_ == 0 || free_transform_floats_selection() ||
      free_transform_targets_selection()) {
    return;
  }
  QRect bounds = selection_.boundingRect();
  if (selection_brush_stroke_) {
    bounds = bounds.united(to_qrect(selection_brush_stroke_->painted_rect()));
  }
  if (bounds.isEmpty()) {
    return;
  }
  if (const auto scale = selection_brush_overlay_scale(); scale != selection_brush_tile_scale_) {
    selection_brush_tiles_.clear();  // another zoom: the tiles are in its pixels
    selection_brush_tile_scale_ = scale;
  }
  const auto scale = selection_brush_tile_scale_;
  painter.save();
  painter.translate(target_rect.topLeft());
  painter.scale(target_rect.width() / document_->width(), target_rect.height() / document_->height());
  const auto visible = painter.worldTransform().inverted().mapRect(QRectF(exposed)).toAlignedRect();
  const auto shown = bounds.intersected(visible).intersected(QRect(0, 0, document_->width(), document_->height()));
  if (shown.isEmpty()) {
    painter.restore();
    return;
  }
  bool smooth = zoom_ < 1.0;
  if (scale < 1.0) {
    // Into tile space. On an upright view that is the screen's own pixel grid, so the tiles
    // are copied as they are: the scale is set to exactly one screen pixel a tile pixel.
    painter.scale(1.0 / scale, 1.0 / scale);
    if (const auto world = painter.worldTransform();
        world.type() <= QTransform::TxScale && world.m11() > 0.0 && world.m22() > 0.0) {
      const auto step = 1.0 / devicePixelRatioF();
      painter.setWorldTransform(QTransform(step, 0.0, 0.0, step, world.dx(), world.dy()));
      smooth = false;
    }
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
  const auto colors = selection_brush_overlay_colors();
  for_selection_tiles(tile_space_rect(shown, scale), [&](QPoint origin) {
    auto found = selection_brush_tiles_.constFind(origin);
    if (found == selection_brush_tiles_.constEnd()) {
      found = selection_brush_tiles_.insert(origin, selection_brush_tile(origin, colors));
    }
    painter.drawImage(origin, found.value());
  });
  painter.restore();
}

// Zoom-scaled brush circle with the Add or Subtract badge in its center, and a dashed inner
// ring where full coverage ends when the edge is soft. Rebuilt per call like the Brush
// cursor: it depends on the live size, hardness and zoom.
QCursor CanvasWidget::selection_brush_cursor(SelectionMode mode) const {
  const auto diameter =
      std::max(3, static_cast<int>(std::round(static_cast<double>(selection_brush_size_) * zoom_)));
  const auto extent = std::clamp(diameter + 5, 21, 160);
  QPixmap pixmap(extent, extent);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  const QPoint center(extent / 2, extent / 2);
  const auto radius = std::max(2, std::min(diameter, extent - 5) / 2);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(kSelectionCursorInk, 1));
  painter.drawEllipse(center, radius, radius);
  painter.setPen(QPen(kSelectionCursorHalo, 1));
  painter.drawEllipse(center, std::max(1, radius - 1), std::max(1, radius - 1));
  if (selection_brush_hardness_ < 100 && radius >= 8) {
    const auto softness = static_cast<double>(100 - selection_brush_hardness_) / 100.0;
    const auto inner = std::max(1.0, static_cast<double>(radius) * (1.0 - softness));
    if (inner >= 3.0) {
      painter.setPen(QPen(kSelectionCursorHalo, 1, Qt::DashLine));
      painter.drawEllipse(QPointF(center), inner, inner);
    }
  }
  paint_selection_mode_badge(painter, mode == SelectionMode::Subtract ? SelectionMode::Subtract : SelectionMode::Add,
                             QPointF(center));
  painter.end();
  return QCursor(pixmap, center.x(), center.y());
}

}  // namespace patchy::ui
