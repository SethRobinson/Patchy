#include "ui/liquify_dialog.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/measurement_units.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/image_document_io.hpp"
#include "ui/modifier_names.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui/localization.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/ui_text_size.hpp"
#include "ui/zoomable_image_preview.hpp"

#include <QButtonGroup>
#include <QBrush>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QResizeEvent>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QTabletEvent>
#include <QTimer>
#include <QTransform>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr int kMaximumProxyEdge = 720;
// Rate: stationary dabs per second at Rate 100 (Rate 80, the default, gives 48).
constexpr double kMaximumDabsPerSecond = 60.0;
// The room kept around the layer at Fit.
constexpr double kFitMargin = 12.0;

// The workspace grid (GitHub issue 867): a node every three layer pixels, the widest
// spacing at which the smallest brush (5 px) always has a node inside it, up to 2049
// nodes on the longer edge (a 6144 px layer; longer layers get wider spacing). Chosen by
// measurement: docs/liquify.md, "The grid".
constexpr int kWorkspaceNodeSpacing = 3;
constexpr int kWorkspaceNodeLimit = 2049;

// The tools that keep working while the brush is held still.
bool works_while_held(LiquifyTool tool) {
  return tool == LiquifyTool::TwirlClockwise || tool == LiquifyTool::TwirlCounterClockwise ||
         tool == LiquifyTool::Pucker || tool == LiquifyTool::Bloat || tool == LiquifyTool::Reconstruct;
}

// "Warp (W)": a control's tooltip naming the key that reaches it.
QString with_key_hint(const QString& text, const QKeySequence& keys) {
  return QStringLiteral("%1 (%2)").arg(text, keys.toString(QKeySequence::NativeText));
}

// The selection as a byte mask over `region` of a reduced copy of the layer
// (`level_size`; the layer itself when the two sizes are equal): 255 where the pixel's
// document sample is selected. Null without a selection: everything is editable.
QImage level_selection_mask(const QRegion& selection, Rect bounds, QSize original_size, QSize level_size,
                            QRect region) {
  if (selection.isEmpty() || region.isEmpty()) {
    return {};
  }
  QImage mask(region.size(), QImage::Format_Grayscale8);
  mask.fill(0);
  // Preserve the preview's endpoint-aligned, floor-rounded sampling, including
  // one-pixel axes. Map region spans to these samples once, never search the
  // entire region for each pixel of every brush preview.
  const auto sample_coordinates = [](int origin, int original, int level, int first, int count) {
    std::vector<int> coordinates(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
      coordinates[static_cast<std::size_t>(i)] = origin + static_cast<int>(
          static_cast<std::int64_t>(first + i) * std::max(0, original - 1) / std::max(1, level - 1));
    }
    return coordinates;
  };
  const auto xs = sample_coordinates(bounds.x, original_size.width(), level_size.width(), region.x(), region.width());
  const auto ys =
      sample_coordinates(bounds.y, original_size.height(), level_size.height(), region.y(), region.height());
  // Only the part of the selection this region samples.
  const QRect sampled(QPoint(xs.front(), ys.front()), QPoint(xs.back(), ys.back()));
  for (const auto& rect : selection.intersected(sampled.intersected(to_qrect(bounds)))) {
    const auto left = std::lower_bound(xs.begin(), xs.end(), rect.left()) - xs.begin();
    const auto right = std::upper_bound(xs.begin(), xs.end(), rect.right()) - xs.begin();
    const auto top = std::lower_bound(ys.begin(), ys.end(), rect.top()) - ys.begin();
    const auto bottom = std::upper_bound(ys.begin(), ys.end(), rect.bottom()) - ys.begin();
    for (auto y = top; y < bottom; ++y) {
      auto* row = mask.scanLine(static_cast<int>(y));
      std::fill(row + left, row + right, static_cast<uchar>(255));
    }
  }
  return mask;
}

// `region` of an 8-bit RGB or RGBA buffer as an RGBA8888 image of its own.
QImage region_image(const PixelBuffer& pixels, QRect region) {
  QImage image(region.size(), QImage::Format_RGBA8888);
  const auto channels = static_cast<std::size_t>(pixels.format().channels);
  for (int y = 0; y < region.height(); ++y) {
    const auto* source = pixels.row(region.y() + y).data() + static_cast<std::size_t>(region.x()) * channels;
    auto* target = image.scanLine(y);
    if (channels == 4U) {
      std::memcpy(target, source, static_cast<std::size_t>(region.width()) * 4U);
      continue;
    }
    for (int x = 0; x < region.width(); ++x) {
      target[x * 4 + 0] = source[static_cast<std::size_t>(x) * 3U + 0U];
      target[x * 4 + 1] = source[static_cast<std::size_t>(x) * 3U + 1U];
      target[x * 4 + 2] = source[static_cast<std::size_t>(x) * 3U + 2U];
      target[x * 4 + 3] = 255U;
    }
  }
  return image;
}

// The blue freeze overlay on RGBA8888 rows, where `frozen` (0 to 255 a pixel) is set;
// bright blues clamp at 255.
void tint_frozen_row(uchar* row, const std::uint8_t* frozen, int width) {
  for (int x = 0; x < width; ++x) {
    if (frozen[x] == 0U) {
      continue;
    }
    const double strength = frozen[x] / 255.0;
    auto* pixel = row + static_cast<std::ptrdiff_t>(x) * 4;
    pixel[0] = static_cast<uchar>(static_cast<int>(pixel[0] * (1.0 - 0.45 * strength)));
    pixel[1] = static_cast<uchar>(static_cast<int>(pixel[1] * (1.0 - 0.2 * strength)));
    pixel[2] = static_cast<uchar>(
        std::min(255, static_cast<int>(pixel[2] * (1.0 - 0.05 * strength) + 255.0 * 0.45 * strength)));
  }
}

class LiquifyPreviewWidget final : public ZoomableImagePreview {
public:
  // `layer` is the full-size layer (shared, never copied), `proxy` its reduced copy that
  // the fitted view renders, `proxy_image` the same pixels as an image.
  LiquifyPreviewWidget(PixelBuffer layer, PixelBuffer proxy, QImage proxy_image,
                       Rect original_bounds, QRegion selection, const CanvasNavigation& navigation,
                       QWidget* parent = nullptr)
      : ZoomableImagePreview(parent), layer_(std::move(layer)), source_(std::move(proxy)),
        selection_(std::move(selection)), bounds_(original_bounds),
        selection_mask_(level_selection_mask(selection_, bounds_, QSize(layer_.width(), layer_.height()),
                                             QSize(source_.width(), source_.height()),
                                             QRect(0, 0, source_.width(), source_.height()))),
        mesh_(liquify_workspace_mesh(layer_.width(), layer_.height())) {
    setObjectName(QStringLiteral("liquifyPreview"));
    // A stroke collects every point itself (stroke_points_).
    coalesce_widget_drag_moves(*this, false);
    setMinimumSize(500, 380);
    // The left drag is the brush's: the middle button pans, and Space makes the left drag
    // the Hand's, as on the canvas.
    set_pan_buttons(Qt::MiddleButton);
    set_canvas_navigation(navigation);
    setToolTip(QString());
    setAccessibleDescription(QString());
    setCursor(Qt::ArrowCursor);
    original_display_ = qimage_from_pixel_buffer(source_);
    rate_timer_.setObjectName(QStringLiteral("liquifyRateTimer"));
    connect(&rate_timer_, &QTimer::timeout, this, [this] { apply_held_dab(); });
    if (!selection_mask_.isNull()) {
      // Unselected pixels always show the original: convert it to the preview's format
      // once (the same per-pixel conversion as before), then copy rows per render.
      unselected_image_ = QImage(proxy_image.size(), QImage::Format_RGBA8888);
      for (int y = 0; y < proxy_image.height(); ++y) {
        for (int x = 0; x < proxy_image.width(); ++x) {
          unselected_image_.setPixelColor(x, y, proxy_image.pixelColor(x, y));
        }
      }
    }
    // Reduced copies between the proxy and the full layer, made when a zoom first needs
    // one: each half the one before, while that is still larger than the proxy.
    levels_.push_back(layer_);
    QSize size(layer_.width(), layer_.height());
    const int proxy_edge = std::max(source_.width(), source_.height());
    while (true) {
      size = QSize(std::max(1, (size.width() + 1) / 2), std::max(1, (size.height() + 1) / 2));
      if (std::max(size.width(), size.height()) <= proxy_edge) {
        break;
      }
      level_sizes_.push_back(size);
    }
    levels_.resize(level_sizes_.size() + 1);
    set_logical_size(QSize(layer_.width(), layer_.height()));
    set_view_bounds(QRectF(0.0, 0.0, layer_.width(), layer_.height()), kFitMargin);
    publish_history();
  }

  [[nodiscard]] const LiquifyMesh& mesh() const noexcept { return mesh_; }

  void set_tool(LiquifyTool tool) { tool_ = tool; }
  void set_size(int size) {
    size_ = size;
    update();
  }
  void set_pressure(int pressure) { pressure_ = pressure; }
  void set_rate(int rate) {
    rate_ = rate;
    if (rate_timer_.isActive()) {
      rate_timer_.start(rate_interval_ms());
    }
  }
  void set_stylus_pressure(bool enabled) { stylus_pressure_ = enabled; }
  void set_density(int density) { density_ = density; }
  void set_show_mask(bool show) {
    show_mask_ = show;
    invalidate_preview();
  }
  void set_show_mesh(bool show) {
    show_mesh_ = show;
    update();
  }
  // Off shows the original layer for a before/after comparison.
  void set_show_result(bool show) {
    show_result_ = show;
    update();
  }
  // Reconstruct by an amount previews on the live mesh, then records one step.
  void show_mesh_state(LiquifyMesh mesh) {
    mesh_ = std::move(mesh);
    invalidate_preview();
  }
  void record_step(const LiquifyMesh& before) { push_history(before.whole_patch()); }
  // Restore All is an undo step of its own; it does nothing on an untouched mesh.
  void restore_all() {
    if (mesh_.is_identity() && !mesh_.has_frozen_nodes()) {
      return;
    }
    push_history(mesh_.whole_patch());
    mesh_.reset();
    invalidate_preview();
  }

  // The workspace's own history (GitHub #296): every stroke, Freeze and Thaw included,
  // and Restore All is one step. The document's undo stack sees only Apply.
  void set_history_changed(std::function<void()> callback) { history_changed_ = std::move(callback); }
  [[nodiscard]] bool can_undo() const noexcept { return !undo_history_.empty(); }
  [[nodiscard]] bool can_redo() const noexcept { return !redo_history_.empty(); }
  void undo() { step_history(undo_history_, redo_history_); }
  void redo() { step_history(redo_history_, undo_history_); }

protected:
  void paint_content(QPainter& painter, const QRectF&) override {
    // Brush moves only update the mesh; the pixels render here, once per painted
    // frame, so a burst of pointer events (high-rate mice, tablets, compositors that
    // deliver every motion event) never queues one render per event (GitHub #296).
    const auto target = image_rect();
    const auto visible = target.intersected(QRectF(rect()));
    if (!visible.isEmpty()) {
      painter.save();
      painter.setClipRect(visible);
      // Transparent pixels show the transparency checkerboard, as on the canvas, never the
      // backdrop's dark gray.
      constexpr int square = 8;
      QPixmap tile(square * 2, square * 2);
      tile.fill(checkerboard_light_square());
      {
        QPainter tile_painter(&tile);
        tile_painter.fillRect(0, 0, square, square, checkerboard_dark_square());
        tile_painter.fillRect(square, square, square, square, checkerboard_dark_square());
      }
      QBrush checkerboard(tile);
      checkerboard.setTransform(QTransform::fromTranslate(target.x(), target.y()));
      painter.fillRect(visible, checkerboard);
      paint_pixels(painter, target, visible);
      painter.restore();
    }
    // The frame, with far-off edges held just outside the widget: a layer at 1600% is
    // wider than the painter's coordinates reach.
    const auto frame = target.adjusted(0, 0, -1, -1);
    painter.setPen(QPen(theme().canvas_document_border, 1));
    painter.drawRect(QRectF(QPointF(std::max(frame.left(), -4.0), std::max(frame.top(), -4.0)),
                            QPointF(std::min(frame.right(), width() + 4.0), std::min(frame.bottom(), height() + 4.0))));
    if (show_mesh_) {
      paint_mesh(painter, target);
    }

    if (cursor_inside_ && !navigating() && target.contains(cursor_position_)) {
      const double radius = cursor_radius();
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(QColor(0, 0, 0, 190), 3));
      painter.drawEllipse(cursor_position_, radius, radius);
      painter.setPen(QPen(QColor(255, 255, 255, 220), 1));
      painter.drawEllipse(cursor_position_, radius, radius);
      painter.restore();
    }
  }

  // The brush keeps the arrow; the hand and the magnifier are the navigation's.
  [[nodiscard]] QCursor interaction_cursor(bool is_panning) const override {
    return is_panning ? Qt::ClosedHandCursor : Qt::ArrowCursor;
  }

  void navigation_changed() override { update(); }
  // For tests: where the layer sits now (image_rect).
  void view_changed() override { setProperty("liquifyImageRect", image_rect()); }
  [[nodiscard]] bool navigation_blocked_by_gesture() const override { return dragging_; }

  void mousePressEvent(QMouseEvent* event) override {
    if (navigation_takes_press(*event)) {
      // Never a dab: Space and the left button, or the middle button, move the view.
      if (!dragging_) {
        ZoomableImagePreview::mousePressEvent(event);
      }
      event->accept();
      return;
    }
    if (event->button() != Qt::LeftButton || dragging_) {
      return;
    }
    if (!image_rect().contains(event->position())) {
      return;
    }
    const auto point = layer_point(event->position());
    dragging_ = true;
    last_point_ = point;
    stroke_patch_ = LiquifyMeshPatch{};
    stroke_points_.clear();
    held_modifiers_ = event->modifiers();
    moved_since_held_dab_ = false;
    apply_gesture(point, point, event->modifiers(), pen_factor());
    if (works_while_held(tool_)) {
      rate_timer_.start(rate_interval_ms());
    }
    event->accept();
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if (!dragging_ && navigating() && defer_widget_drag_move(*this, *event)) {
      event->accept();
      return;  // a pan, a scrub or the Hand: the newest point is enough
    }
    const auto previous_cursor = cursor_rect();
    cursor_position_ = event->position();
    cursor_inside_ = true;
    if (!dragging_ && navigating()) {
      ZoomableImagePreview::mouseMoveEvent(event);
      return;
    }
    if (dragging_ && (event->buttons() & Qt::LeftButton) == 0) {
      finish_stroke();  // the release went to another window
    }
    if (dragging_) {
      // The pointer may leave the layer and the window: the brush goes on from where it
      // is, and only its part over the layer has an effect. The point is applied at the
      // end of this event-loop pass with any others the pass brings (apply_stroke_points).
      stroke_points_.push_back(StrokePoint{layer_point(event->position()), event->modifiers(), pen_factor()});
      if (!stroke_points_queued_) {
        stroke_points_queued_ = true;
        QMetaObject::invokeMethod(this, [this] { apply_stroke_points(); }, Qt::QueuedConnection);
      }
    }
    // The brush outline's old and new places (a stroke asked for its own part).
    update(previous_cursor);
    update(cursor_rect());
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (!dragging_ && (hand_drag_active() || panning())) {
      ZoomableImagePreview::mouseReleaseEvent(event);
      return;
    }
    if (event->button() == Qt::LeftButton) {
      finish_stroke();
      event->accept();
    }
  }

  // The base class toggles Fit on a double click; here it is two brush presses.
  void mouseDoubleClickEvent(QMouseEvent* event) override { mousePressEvent(event); }

  // A pen's pressure scales Pressure for the mouse events Qt synthesizes from it, so the
  // tablet event itself is left unaccepted.
  void tabletEvent(QTabletEvent* event) override {
    if (event->type() == QEvent::TabletRelease) {
      pen_down_ = false;
    } else if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove) {
      pen_down_ = event->type() == QEvent::TabletPress || event->buttons() != Qt::NoButton;
      pen_pressure_ = event->pressure();
    }
    event->ignore();
  }

  void leaveEvent(QEvent* event) override {
    ZoomableImagePreview::leaveEvent(event);
    cursor_inside_ = false;
    // A drag holds the mouse, so a Leave with the button still down is not its end.
    if ((QGuiApplication::mouseButtons() & Qt::LeftButton) == 0) {
      finish_stroke();
    }
    update();
  }

  void hideEvent(QHideEvent* event) override {
    finish_stroke();
    ZoomableImagePreview::hideEvent(event);
  }

private:
  // Where the layer sits in the widget. At Fit a rectangle within a pixel of the proxy's
  // own size is that size at whole pixels, so the proxy is copied, not resampled. Zoomed,
  // it starts on a whole pixel, so layer pixels at 100% and above keep sharp edges.
  [[nodiscard]] QRectF image_rect() const {
    const auto target = displayed_image_rect();
    if (!fit_mode()) {
      return QRectF(QPointF(std::round(target.left()), std::round(target.top())), target.size());
    }
    if (std::abs(target.width() - source_.width()) < 1.0 && std::abs(target.height() - source_.height()) < 1.0) {
      return QRectF(std::round(target.left()), std::round(target.top()), source_.width(), source_.height());
    }
    return target;
  }

  // Widget pixels per layer pixel.
  [[nodiscard]] double view_scale() const { return image_rect().width() / std::max(1, layer_.width()); }

  [[nodiscard]] QPointF layer_point(QPointF widget_point) const {
    const auto target = image_rect();
    if (target.width() <= 0.0 || target.height() <= 0.0) {
      return {};
    }
    return QPointF((widget_point.x() - target.left()) * layer_.width() / target.width(),
                   (widget_point.y() - target.top()) * layer_.height() / target.height());
  }

  [[nodiscard]] double cursor_radius() const { return std::max(2.0, size_ * view_scale() * 0.5); }

  // The brush outline's paint area: the circle, its 3 px dark pen and a margin.
  [[nodiscard]] QRect cursor_rect() const {
    const double reach = cursor_radius() + 4.0;
    return QRectF(cursor_position_ - QPointF(reach, reach), QSizeF(2.0 * reach, 2.0 * reach))
        .toAlignedRect();
  }

  // The whole field, or what is shown of it, changed: both images render again.
  void invalidate_preview() {
    (void)mesh_.take_changed_bounds();
    proxy_stale_.add_all();
    detail_stale_.add_all();
    update();
  }

  // A brush move changed `changed` of the layer: only that part renders and repaints.
  void invalidate_part(const QRect& changed) {
    if (changed.isEmpty()) {
      return;
    }
    proxy_stale_.add(changed);
    detail_stale_.add(changed);
    if (show_mesh_) {
      update();  // the grid is drawn where the image moved to, which can be anywhere
      return;
    }
    const auto target = image_rect();
    const double scale_x = target.width() / std::max(1, layer_.width());
    const double scale_y = target.height() / std::max(1, layer_.height());
    update(QRectF(target.left() + changed.left() * scale_x, target.top() + changed.top() * scale_y,
                  changed.width() * scale_x, changed.height() * scale_y)
               .toAlignedRect()
               .adjusted(-4, -4, 4, 4));
  }

  // The reduced copy `level` of the layer (0 is the layer), made on first use from the
  // one above it.
  [[nodiscard]] const PixelBuffer& level_pixels(int level) {
    for (int index = 1; index <= level; ++index) {
      auto& pixels = levels_[static_cast<std::size_t>(index)];
      if (!pixels.empty()) {
        continue;
      }
      const auto& above = levels_[static_cast<std::size_t>(index - 1)];
      // RGBA rows are read in place: the layer itself is never copied for this.
      const auto image = above.format().channels == 4
                             ? QImage(above.data().data(), above.width(), above.height(),
                                      static_cast<qsizetype>(above.stride_bytes()), QImage::Format_RGBA8888)
                             : qimage_from_pixel_buffer(above);
      pixels = pixels_from_image_rgba(image.scaled(level_sizes_[static_cast<std::size_t>(index - 1)],
                                                   Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    return levels_[static_cast<std::size_t>(level)];
  }

  [[nodiscard]] QSize level_size(int level) const {
    return level == 0 ? QSize(layer_.width(), layer_.height()) : level_sizes_[static_cast<std::size_t>(level - 1)];
  }

  // The layer's pixels under the widget. While the proxy has a pixel or more for every
  // screen pixel (Fit, and any zoom of a layer no larger than the proxy) the whole proxy
  // renders, as before. Zoomed in on a larger layer, the visible part renders from the
  // layer's own pixels, or from the smallest reduced copy that still has a pixel for
  // every screen pixel: never more than about four times the widget's pixels a frame.
  void paint_pixels(QPainter& painter, const QRectF& target, const QRectF& visible) {
    const double device_scale = target.width() / std::max(1, layer_.width()) * devicePixelRatioF();
    const double proxy_scale = static_cast<double>(source_.width()) / std::max(1, layer_.width());
    const bool reduced = source_.width() != layer_.width() || source_.height() != layer_.height();
    if (!reduced || device_scale <= proxy_scale * 1.0001) {
      update_proxy_image();
      painter.setRenderHint(QPainter::SmoothPixmapTransform, target.width() < preview_image_.width());
      painter.drawImage(target, show_result_ ? preview_image_ : original_display_);
      publish_view(-1, QRect());
      return;
    }
    int level = 0;
    for (int candidate = static_cast<int>(level_sizes_.size()); candidate >= 1; --candidate) {
      if (static_cast<double>(level_size(candidate).width()) / layer_.width() >= device_scale * 0.9999) {
        level = candidate;
        break;
      }
    }
    const auto size = level_size(level);
    const double scale_x = target.width() / size.width();    // widget pixels per level pixel
    const double scale_y = target.height() / size.height();
    const QRect region =
        QRect(QPoint(static_cast<int>(std::floor((visible.left() - target.left()) / scale_x)) - 1,
                     static_cast<int>(std::floor((visible.top() - target.top()) / scale_y)) - 1),
              QPoint(static_cast<int>(std::ceil((visible.right() - target.left()) / scale_x)) + 1,
                     static_cast<int>(std::ceil((visible.bottom() - target.top()) / scale_y)) + 1))
            .intersected(QRect(QPoint(0, 0), size));
    if (region.isEmpty()) {
      return;
    }
    update_detail_image(level, region);
    const QRectF detail_target(target.left() + region.x() * scale_x, target.top() + region.y() * scale_y,
                               region.width() * scale_x, region.height() * scale_y);
    // Layer pixels larger than screen pixels stay square, as on the canvas.
    painter.setRenderHint(QPainter::SmoothPixmapTransform, scale_x * devicePixelRatioF() < 1.0);
    painter.drawImage(detail_target, detail_.image);
    publish_view(level, region);
  }

  // For tests: which copy of the layer the last paint showed (-1 the proxy, 0 the layer
  // itself, then each reduced copy) and the part of it that was rendered.
  void publish_view(int level, QRect region) {
    if (level == published_level_ && region == published_region_) {
      return;
    }
    published_level_ = level;
    published_region_ = region;
    setProperty("liquifyViewLevel", level);
    setProperty("liquifyViewRegion", region);
  }

  // The pixels of the copy `level` (-1 the proxy, 0 the layer, then each reduced copy).
  [[nodiscard]] const PixelBuffer& view_pixels(int level) { return level < 0 ? source_ : level_pixels(level); }

  // `changed`, a part of the layer, as pixels of a copy of this size, a pixel wider on
  // every side (the render maps a copy's last pixel onto the layer's last).
  [[nodiscard]] QRect copy_rect(const QRect& changed, QSize size) const {
    const auto along = [](int low, int high, int extent, int original) {
      if (original <= 1 || extent <= 1) {
        return std::pair{0, extent - 1};
      }
      const double scale = static_cast<double>(extent - 1) / (original - 1);
      return std::pair{static_cast<int>(std::floor(low * scale)) - 1, static_cast<int>(std::ceil(high * scale)) + 1};
    };
    const auto [left, right] = along(changed.left(), changed.right(), size.width(), layer_.width());
    const auto [top, bottom] = along(changed.top(), changed.bottom(), size.height(), layer_.height());
    return QRect(QPoint(left, top), QPoint(right, bottom)).intersected(QRect(QPoint(0, 0), size));
  }

  // Renders `rect` (pixels of the copy `level`) into `image`, which holds the part `held`
  // of that copy: the warp, the freeze overlay, then the original where nothing is
  // selected. Everything the preview shows of a warped layer comes through here, a part at
  // a time: after a brush move only the part the move changed.
  void render_part(QImage& image, QRect held, int level, QRect rect) {
    rect = rect.intersected(held);
    if (rect.isEmpty() || image.isNull()) {
      return;
    }
    const auto& pixels = view_pixels(level);
    const QSize size(pixels.width(), pixels.height());
    const Rect part{rect.x(), rect.y(), rect.width(), rect.height()};
    const auto rendered = mesh_.render_region(pixels, part);
    if (!rendered.has_value() || rendered->empty()) {
      return;
    }
    const auto count = static_cast<std::size_t>(rect.width());
    const auto channels = static_cast<std::size_t>(pixels.format().channels);
    const QPoint at = rect.topLeft() - held.topLeft();
    // RGBA8888 rows hold R, G, B, A bytes: written in place, never through QColor.
    const auto write = [channels, count](const std::uint8_t* from, uchar* to) {
      if (channels == 4U) {
        std::memcpy(to, from, count * 4U);
        return;
      }
      for (std::size_t x = 0; x < count; ++x) {
        to[x * 4U + 0U] = from[x * 3U + 0U];
        to[x * 4U + 1U] = from[x * 3U + 1U];
        to[x * 4U + 2U] = from[x * 3U + 2U];
        to[x * 4U + 3U] = 255U;
      }
    };
    const bool tint = show_mask_ && mesh_.has_frozen_nodes();
    std::vector<std::uint8_t> frozen;
    if (tint) {
      frozen.resize(count * static_cast<std::size_t>(rect.height()));
      mesh_.freeze_mask_region(size.width(), size.height(), part, frozen.data(), count);
    }
    // The proxy's selection mask is kept; a zoomed part's is made for the part.
    const auto selected =
        level < 0 || selection_.isEmpty()
            ? QImage()
            : level_selection_mask(selection_, bounds_, QSize(layer_.width(), layer_.height()), size, rect);
    const bool clip = level < 0 ? !selection_mask_.isNull() : !selected.isNull();
    std::vector<uchar> original_row;
    for (int y = 0; y < rect.height(); ++y) {
      auto* row = image.scanLine(at.y() + y) + static_cast<std::ptrdiff_t>(at.x()) * 4;
      write(rendered->row(y).data(), row);
      if (tint) {
        tint_frozen_row(row, frozen.data() + static_cast<std::size_t>(y) * count, rect.width());
      }
      if (!clip) {
        continue;
      }
      const uchar* keep = nullptr;
      const uchar* original = nullptr;
      if (level < 0) {
        keep = selection_mask_.constScanLine(rect.y() + y) + rect.x();
        original = unselected_image_.constScanLine(rect.y() + y) + static_cast<std::ptrdiff_t>(rect.x()) * 4;
      } else {
        keep = selected.constScanLine(y);
        original_row.resize(count * 4U);
        write(pixels.row(rect.y() + y).data() + static_cast<std::size_t>(rect.x()) * channels, original_row.data());
        original = original_row.data();
      }
      for (int x = 0; x < rect.width(); ++x) {
        if (keep[x] == 0U) {
          std::copy_n(original + static_cast<std::ptrdiff_t>(x) * 4, 4, row + static_cast<std::ptrdiff_t>(x) * 4);
        }
      }
    }
  }

  // Brings the proxy's image up to date: all of it the first time and after a change of
  // the whole field or of what is shown, else the part strokes changed since.
  void update_proxy_image() {
    const QRect whole(0, 0, source_.width(), source_.height());
    if (preview_image_.isNull()) {
      preview_image_ = QImage(whole.size(), QImage::Format_RGBA8888);
      proxy_stale_.add_all();
    }
    if (proxy_stale_.all) {
      render_part(preview_image_, whole, -1, whole);
    } else if (!proxy_stale_.part.isEmpty()) {
      render_part(preview_image_, whole, -1, copy_rect(proxy_stale_.part, whole.size()));
    }
    proxy_stale_.clear();
  }

  // Brings the zoomed view's image up to date for `region` of `level`. While the level
  // stays, the pixels it already holds are kept: a pan or a zoom renders only the strips
  // that came into view, a brush move only what it changed, and hovering nothing.
  void update_detail_image(int level, QRect region) {
    const auto& pixels = level_pixels(level);
    if (!show_result_) {
      // Preview off: the layer's own pixels (the warped image is rendered again when it
      // comes back; detail_stale_ keeps what changed meanwhile).
      if (detail_.image.isNull() || detail_.result || detail_.level != level || detail_.region != region) {
        detail_.image = region_image(pixels, region);
      }
      detail_.level = level;
      detail_.region = region;
      detail_.result = false;
      detail_stale_.add_all();
      return;
    }
    const bool keep = !detail_.image.isNull() && detail_.result && detail_.level == level && !detail_stale_.all;
    if (!keep) {
      detail_.image = QImage(region.size(), QImage::Format_RGBA8888);
      render_part(detail_.image, region, level, region);
    } else {
      if (detail_.region != region) {
        QImage moved(region.size(), QImage::Format_RGBA8888);
        const QRect kept = detail_.region.intersected(region);
        if (kept.isEmpty()) {
          render_part(moved, region, level, region);
        } else {
          const QPoint from = kept.topLeft() - detail_.region.topLeft();
          const QPoint to = kept.topLeft() - region.topLeft();
          for (int y = 0; y < kept.height(); ++y) {
            std::memcpy(moved.scanLine(to.y() + y) + static_cast<std::ptrdiff_t>(to.x()) * 4,
                        detail_.image.constScanLine(from.y() + y) + static_cast<std::ptrdiff_t>(from.x()) * 4,
                        static_cast<std::size_t>(kept.width()) * 4U);
          }
          // What the old image did not hold: the bands above and below the kept rows, then
          // the strips left and right of them.
          for (const auto& band :
               {QRect(region.left(), region.top(), region.width(), kept.top() - region.top()),
                QRect(region.left(), kept.bottom() + 1, region.width(), region.bottom() - kept.bottom()),
                QRect(region.left(), kept.top(), kept.left() - region.left(), kept.height()),
                QRect(kept.right() + 1, kept.top(), region.right() - kept.right(), kept.height())}) {
            render_part(moved, region, level, band);
          }
        }
        detail_.image = std::move(moved);
      }
      if (!detail_stale_.part.isEmpty()) {
        render_part(detail_.image, region, level, copy_rect(detail_stale_.part, QSize(pixels.width(), pixels.height())));
      }
    }
    detail_.level = level;
    detail_.region = region;
    detail_.result = true;
    detail_stale_.clear();
  }

  // Show Mesh: the grid drawn where the image moved. The field is inverse (where each
  // pixel samples from), so a node at p is drawn at p minus its displacement. A dark and
  // a light line, like the brush outline, so the grid reads over any artwork. About one
  // line every 16 screen pixels and a point every 4 along it, and only the part in view.
  void paint_mesh(QPainter& painter, const QRectF& target) const {
    const int columns = mesh_.columns();
    const int rows = mesh_.rows();
    if (columns < 2 || rows < 2 || target.width() <= 0.0 || target.height() <= 0.0) {
      return;
    }
    const double scale_x = target.width() / std::max(1, mesh_.width());
    const double scale_y = target.height() / std::max(1, mesh_.height());
    const double spacing_x = target.width() / (columns - 1);  // screen pixels between nodes
    const double spacing_y = target.height() / (rows - 1);
    const auto steps = [](double spacing, double wanted) {
      return std::max(1, static_cast<int>(std::ceil(wanted / std::max(1e-6, spacing))));
    };
    const int line_step_x = steps(spacing_x, 16.0);
    const int line_step_y = steps(spacing_y, 16.0);
    const int point_step_x = steps(spacing_x, 4.0);
    const int point_step_y = steps(spacing_y, 4.0);
    // The nodes in view, and a margin for those the warp moved into it.
    const auto visible = target.intersected(QRectF(rect()));
    if (visible.isEmpty()) {
      return;
    }
    constexpr double kMargin = 160.0;  // screen pixels
    const auto range = [](double low, double high, double origin, double spacing, int count) {
      const int first = std::clamp(static_cast<int>(std::floor((low - origin) / spacing)), 0, count - 1);
      const int last = std::clamp(static_cast<int>(std::ceil((high - origin) / spacing)), 0, count - 1);
      return std::pair{first, last};
    };
    const auto [first_column, last_column] =
        range(visible.left() - kMargin, visible.right() + kMargin, target.left(), spacing_x, columns);
    const auto [first_row, last_row] =
        range(visible.top() - kMargin, visible.bottom() + kMargin, target.top(), spacing_y, rows);
    const auto node = [&](int column, int row) {
      const double x = column * (mesh_.width() - 1.0) / (columns - 1);
      const double y = row * (mesh_.height() - 1.0) / (rows - 1);
      const auto [dx, dy] = mesh_.displacement_at(x, y);
      return QPointF(target.left() + (x - dx + 0.5) * scale_x, target.top() + (y - dy + 0.5) * scale_y);
    };
    // Whole multiples of the step, so the lines stay on the same nodes while the view
    // pans, plus the layer's last row and column.
    const auto indices = [](int first, int last, int step, int count) {
      std::vector<int> result;
      for (int index = (first + step - 1) / step * step; index <= last; index += step) {
        result.push_back(index);
      }
      if (last == count - 1 && (result.empty() || result.back() != count - 1)) {
        result.push_back(count - 1);
      }
      return result;
    };
    const auto line_rows = indices(first_row, last_row, line_step_y, rows);
    const auto line_columns = indices(first_column, last_column, line_step_x, columns);
    const auto point_columns = indices(first_column, last_column, point_step_x, columns);
    const auto point_rows = indices(first_row, last_row, point_step_y, rows);
    std::vector<QPolygonF> polylines;
    for (const int row : line_rows) {
      QPolygonF line;
      for (const int column : point_columns) {
        line << node(column, row);
      }
      polylines.push_back(std::move(line));
    }
    for (const int column : line_columns) {
      QPolygonF line;
      for (const int row : point_rows) {
        line << node(column, row);
      }
      polylines.push_back(std::move(line));
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipRect(visible);
    for (const auto& pen : {QPen(QColor(0, 0, 0, 110), 2.0), QPen(QColor(235, 235, 235, 170), 1.0)}) {
      painter.setPen(pen);
      for (const auto& line : polylines) {
        painter.drawPolyline(line);
      }
    }
    painter.restore();
  }

  [[nodiscard]] int rate_interval_ms() const {
    const double per_second = std::max(1.0, kMaximumDabsPerSecond * rate_ / 100.0);
    return std::clamp(static_cast<int>(std::lround(1000.0 / per_second)), 16, 1000);
  }

  // Rate: while the button is held without moving, the stationary tools add a dab per
  // tick at the last point; a move in between already applied the brush.
  void apply_held_dab() {
    if (!dragging_) {
      rate_timer_.stop();
      return;
    }
    apply_stroke_points();
    if (!moved_since_held_dab_) {
      apply_gesture(last_point_, last_point_, held_modifiers_, pen_factor());
    }
    moved_since_held_dab_ = false;
  }

  // A pen's pressure for the point being recorded (1 for a mouse).
  [[nodiscard]] double pen_factor() const {
    return stylus_pressure_ && pen_down_ ? std::clamp(pen_pressure_, 0.0, 1.0) : 1.0;
  }

  // Applies the pointer moves recorded since the last pass. A compositor that delivers
  // every motion of a fast mouse (Wayland) queues many moves a frame, and each one applied
  // by itself would be a dab of its own, however short the travel: on the workspace's fine
  // grid a large brush's dab is milliseconds. So of the moves one pass brought, only those
  // a dab spacing or more from the last applied point are applied, and the newest always:
  // the path stays within the brush's own step, and where moves arrive one a pass (the
  // usual case) every one is applied as before.
  void apply_stroke_points() {
    stroke_points_queued_ = false;
    if (!dragging_) {
      stroke_points_.clear();
      return;
    }
    const double spacing = std::max(1.0, size_ * 0.5 * 0.2);  // apply_stroke's dab step
    for (std::size_t index = 0; index < stroke_points_.size(); ++index) {
      const auto& next = stroke_points_[index];
      const auto travel = next.point - last_point_;
      if (index + 1 < stroke_points_.size() && std::hypot(travel.x(), travel.y()) < spacing) {
        ++stroke_points_skipped_;
        continue;
      }
      apply_gesture(last_point_, next.point, next.modifiers, next.pen);
      last_point_ = next.point;
      held_modifiers_ = next.modifiers;
      moved_since_held_dab_ = true;
    }
    stroke_points_.clear();
    setProperty("liquifyStrokePointsSkipped", stroke_points_skipped_);
  }

  // A stroke is one undo step: the node tiles it reached, as they were before it. A press
  // that reached no node (the brush wholly off the layer) leaves no step.
  void finish_stroke() {
    if (!dragging_) {
      return;
    }
    apply_stroke_points();  // the drop is where the pointer is
    dragging_ = false;
    rate_timer_.stop();
    if (!stroke_patch_.empty()) {
      push_history(std::move(stroke_patch_));
    }
    stroke_patch_ = LiquifyMeshPatch{};
  }

  // Records `before`, the node values a step replaced; a new step drops the redo steps.
  // The history keeps kLiquifyHistoryLimit steps and at most kLiquifyHistoryByteBudget
  // of node values: on a fine grid a whole-field step (Restore All, Reconstruct...) is
  // megabytes, so the oldest steps go first, never the newest.
  void push_history(LiquifyMeshPatch before) {
    history_bytes_ += before.byte_size();
    undo_history_.push_back(std::move(before));
    for (const auto& step : redo_history_) {
      history_bytes_ -= step.byte_size();
    }
    redo_history_.clear();
    while (undo_history_.size() > 1 &&
           (undo_history_.size() > kLiquifyHistoryLimit || history_bytes_ > kLiquifyHistoryByteBudget)) {
      history_bytes_ -= undo_history_.front().byte_size();
      undo_history_.pop_front();
    }
    publish_history();
  }

  void step_history(std::deque<LiquifyMeshPatch>& from, std::deque<LiquifyMeshPatch>& to) {
    if (dragging_ || from.empty()) {
      return;
    }
    // The swap leaves the step holding what it replaced: the way back.
    mesh_.swap_patch(from.back());
    to.push_back(std::move(from.back()));
    from.pop_back();
    publish_history();
    invalidate_preview();
  }

  void publish_history() {
    setProperty("liquifyUndoSteps", static_cast<int>(undo_history_.size()));
    setProperty("liquifyHistoryBytes", static_cast<qulonglong>(history_bytes_));
    if (history_changed_) {
      history_changed_();
    }
  }

  void apply_gesture(QPointF from, QPointF to,
                     Qt::KeyboardModifiers modifiers, double pen) {
    const auto gesture_tool =
        tool_ == LiquifyTool::TwirlClockwise &&
                modifiers.testFlag(Qt::AltModifier)
            ? LiquifyTool::TwirlCounterClockwise
            : tool_;
    // The mesh is in layer pixels, and so are the pointer and the brush size.
    mesh_.apply_stroke(gesture_tool, from.x(), from.y(), to.x(), to.y(),
                       std::max(1.0, static_cast<double>(size_)), pressure_ * pen, density_, &stroke_patch_);
    const auto changed = mesh_.take_changed_bounds();
    invalidate_part(QRect(changed.x, changed.y, changed.width, changed.height));
  }

  // What the zoomed view's image holds (update_detail_image).
  struct Detail {
    int level{-1};
    QRect region;
    bool result{true};
    QImage image;
  };
  // What an image still has to render again: all of it, or the part of the layer (in layer
  // pixels) strokes changed since it was last brought up to date.
  struct Stale {
    bool all{true};
    QRect part;
    void add(const QRect& rect) {
      if (!all) {
        part = part.united(rect);
      }
    }
    void add_all() {
      all = true;
      part = {};
    }
    void clear() {
      all = false;
      part = {};
    }
  };

  PixelBuffer layer_;
  PixelBuffer source_;
  QRegion selection_;
  Rect bounds_;
  QImage unselected_image_;
  QImage selection_mask_;
  // levels_[0] is the layer; levels_[n] its copy of level_sizes_[n - 1], empty until used.
  std::vector<PixelBuffer> levels_;
  std::vector<QSize> level_sizes_;
  Detail detail_;
  // The proxy's image and the zoomed view's go stale separately: a stroke made zoomed in
  // is still owed to the proxy when the view returns to Fit.
  Stale proxy_stale_;
  Stale detail_stale_;
  int published_level_{-2};
  QRect published_region_;
  LiquifyMesh mesh_;
  LiquifyMeshPatch stroke_patch_;
  // Pointer moves of a stroke not applied yet (apply_stroke_points).
  struct StrokePoint {
    QPointF point;
    Qt::KeyboardModifiers modifiers;
    double pen{1.0};
  };
  std::vector<StrokePoint> stroke_points_;
  bool stroke_points_queued_{false};
  int stroke_points_skipped_{0};
  std::deque<LiquifyMeshPatch> undo_history_;
  std::deque<LiquifyMeshPatch> redo_history_;
  std::size_t history_bytes_{0};
  std::function<void()> history_changed_;
  LiquifyTool tool_{LiquifyTool::ForwardWarp};
  QImage preview_image_;
  QImage original_display_;
  QPointF cursor_position_;
  QPointF last_point_;
  int size_{150};
  int pressure_{50};
  int density_{50};
  int rate_{80};
  QTimer rate_timer_;
  Qt::KeyboardModifiers held_modifiers_;
  bool moved_since_held_dab_{false};
  bool stylus_pressure_{true};
  bool pen_down_{false};
  double pen_pressure_{1.0};
  bool show_mask_{true};
  bool show_mesh_{false};
  bool show_result_{true};
  bool cursor_inside_{false};
  bool dragging_{false};
};

struct ToolEntry {
  const char* name;
  const char* object_name;
  LiquifyTool tool;
  Qt::Key key;  // Photoshop's Liquify letters
};

constexpr std::array<ToolEntry, 8> kTools{{
    {QT_TRANSLATE_NOOP("QObject", "Warp"), "liquifyWarpTool",
     LiquifyTool::ForwardWarp, Qt::Key_W},
    {QT_TRANSLATE_NOOP("QObject", "Reconstruct"),
     "liquifyReconstructTool", LiquifyTool::Reconstruct, Qt::Key_R},
    {QT_TRANSLATE_NOOP("QObject", "Smooth"), "liquifySmoothTool",
     LiquifyTool::Smooth, Qt::Key_E},
    {QT_TRANSLATE_NOOP("QObject", "Twirl"), "liquifyTwirlTool",
     LiquifyTool::TwirlClockwise, Qt::Key_C},
    {QT_TRANSLATE_NOOP("QObject", "Pucker"), "liquifyPuckerTool",
     LiquifyTool::Pucker, Qt::Key_S},
    {QT_TRANSLATE_NOOP("QObject", "Bloat"), "liquifyBloatTool",
     LiquifyTool::Bloat, Qt::Key_B},
    {QT_TRANSLATE_NOOP("QObject", "Freeze"), "liquifyFreezeTool",
     LiquifyTool::FreezeMask, Qt::Key_F},
    {QT_TRANSLATE_NOOP("QObject", "Thaw"), "liquifyThawTool",
     LiquifyTool::ThawMask, Qt::Key_D},
}};

}  // namespace

LiquifyMesh liquify_workspace_mesh(int layer_width, int layer_height) {
  const int longest = std::max(layer_width, layer_height);
  int spacing = kWorkspaceNodeSpacing;
  while ((longest + spacing - 1) / spacing + 1 > kWorkspaceNodeLimit) {
    ++spacing;
  }
  // Smooth stays as strong as on the grid the workspace used to edit (a node every 8 px
  // of the 720 px proxy): the far and the near four neighbors of a node `reach` apart
  // spread a field by (reach^2 + 1) * spacing^2 / 9 a dab, the four neighbors of the old
  // grid by old_spacing^2 / 5.
  const double old_spacing = 8.0 * std::max(1.0, static_cast<double>(longest) / kMaximumProxyEdge);
  const double ratio = old_spacing / spacing;
  const int reach = std::max(1, static_cast<int>(std::lround(std::sqrt(std::max(0.0, 1.8 * ratio * ratio - 1.0)))));
  return LiquifyMesh(layer_width, layer_height, kWorkspaceNodeLimit, spacing, reach);
}

std::optional<LiquifyMesh> request_liquify(QWidget* parent,
                                            const PixelBuffer& source,
                                            Rect bounds,
                                            const QRegion& selection,
                                            double document_ppi,
                                            const CanvasNavigation& navigation) {
  auto source_image = qimage_from_pixel_buffer(source);
  if (source_image.isNull()) {
    return std::nullopt;
  }
  auto proxy_size = source_image.size();
  if (std::max(proxy_size.width(), proxy_size.height()) >
      kMaximumProxyEdge) {
    proxy_size.scale(QSize(kMaximumProxyEdge, kMaximumProxyEdge),
                     Qt::KeepAspectRatio);
    // KeepAspectRatio rounds the short edge of a very thin layer (a 1 px rule wider than
    // 720 px) down to 0; a null proxy would throw from the mesh constructor inside the
    // menu slot and take the process down.
    proxy_size = proxy_size.expandedTo(QSize(1, 1));
  }
  auto proxy_image = source_image.scaled(proxy_size, Qt::IgnoreAspectRatio,
                                         Qt::SmoothTransformation);
  auto proxy_pixels = pixels_from_image_rgba(proxy_image);

  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("liquifyDialog"));
  dialog.setWindowTitle(QObject::tr("Liquify"));
  dialog.resize(1000, 680);

  auto* root = new QVBoxLayout(&dialog);
  auto* content = new QHBoxLayout();
  root->addLayout(content, 1);

  auto* tools = new QWidget(&dialog);
  tools->setObjectName(QStringLiteral("liquifyToolColumn"));
  auto* tools_layout = new QVBoxLayout(tools);
  tools_layout->setContentsMargins(0, 0, 0, 0);
  tools_layout->setSpacing(4);
  auto* tool_group = new QButtonGroup(&dialog);
  tool_group->setExclusive(true);
  int tool_width = 96;
  for (const auto& entry : kTools) {
    tool_width = std::max(
        tool_width,
        tools->fontMetrics().horizontalAdvance(translate_data_text(entry.name)) + 24);
  }
  tools->setFixedWidth(tool_width);
  std::vector<QToolButton*> tool_buttons;
  for (std::size_t index = 0; index < kTools.size(); ++index) {
    const auto& entry = kTools[index];
    auto* button = new QToolButton(&dialog);
    button->setObjectName(QLatin1String(entry.object_name));
    button->setText(translate_data_text(entry.name));
    const auto tip = entry.tool == LiquifyTool::TwirlClockwise
                         ? resolve_modifier_names(QObject::tr("Twirl clockwise; hold %ALT% to reverse"))
                         : translate_data_text(entry.name);
    button->setToolTip(with_key_hint(tip, QKeySequence(entry.key)));
    tool_buttons.push_back(button);
    button->setCheckable(true);
    button->setFixedWidth(tool_width);
    tool_group->addButton(button, static_cast<int>(index));
    tools_layout->addWidget(button);
    if (index == 0) {
      button->setChecked(true);
    }
  }
  tools_layout->addStretch(1);
  content->addWidget(tools);

  auto* preview = new LiquifyPreviewWidget(source, std::move(proxy_pixels), proxy_image, bounds, selection,
                                           navigation, &dialog);
  // The shared zoom row under the preview: "Zoom: <amount> - + 100% Fit"; 100% is one
  // layer pixel a screen pixel.
  auto* preview_column = new QVBoxLayout();
  preview_column->addWidget(preview, 1);
  auto* zoom_row = new QHBoxLayout();
  zoom_row->setSpacing(4);
  zoom_row->addStretch(1);
  const auto zoom_controls = add_preview_zoom_controls(*zoom_row, &dialog, QStringLiteral("liquify"));
  zoom_row->addStretch(1);
  preview_column->addLayout(zoom_row);
  connect_preview_zoom_controls(zoom_controls, preview);
  content->addLayout(preview_column, 1);

  auto* controls = new QVBoxLayout();
  controls->setContentsMargins(8, 0, 0, 0);
  auto* heading = new QLabel(QObject::tr("Brush Controls"), &dialog);
  QFont heading_font = heading->font();
  heading_font.setBold(true);
  heading->setFont(heading_font);
  controls->addWidget(heading);
  auto* form = new QFormLayout();
  const int default_size =
      std::clamp(std::min(source.width(), source.height()) / 4, 50, 300);
  auto* size = add_dialog_slider_spin_row(
      form, &dialog, QObject::tr("Size:"),
      QStringLiteral("liquifySizeSlider"),
      QStringLiteral("liquifySizeSpin"), 5, 2000, default_size,
      SpinUnit::Pixels,
      [ppi = sanitized_document_ppi(document_ppi)] { return UnitConversionContext{ppi, 0.0}; }, 80,
      /*row_spacing=*/-1, /*step_buttons=*/false, SliderCurve::FineLowEnd);
  auto* pressure = add_dialog_slider_spin_row(
      form, &dialog, QObject::tr("Pressure:"),
      QStringLiteral("liquifyPressureSlider"),
      QStringLiteral("liquifyPressureSpin"), 1, 100, 50,
      percent_suffix(), 72);
  auto* density = add_dialog_slider_spin_row(
      form, &dialog, QObject::tr("Density:"),
      QStringLiteral("liquifyDensitySlider"),
      QStringLiteral("liquifyDensitySpin"), 1, 100, 50,
      percent_suffix(), 72);
  auto* rate = add_dialog_slider_spin_row(form, &dialog, QObject::tr("Rate:"), QStringLiteral("liquifyRateSlider"),
                                          QStringLiteral("liquifyRateSpin"), 1, 100, 80, QString(), 72);
  rate->setToolTip(QObject::tr("How fast the brush keeps working while it is held still"));
  controls->addLayout(form);
  auto* stylus = new QCheckBox(QObject::tr("Stylus Pressure"), &dialog);
  stylus->setObjectName(QStringLiteral("liquifyStylusPressureCheck"));
  stylus->setChecked(true);
  controls->addWidget(stylus);

  auto* show_mask = new QCheckBox(QObject::tr("Show Freeze Mask"), &dialog);
  show_mask->setObjectName(QStringLiteral("liquifyShowMaskCheck"));
  show_mask->setChecked(true);
  controls->addWidget(show_mask);
  auto* show_mesh = new QCheckBox(QObject::tr("Show Mesh"), &dialog);
  show_mesh->setObjectName(QStringLiteral("liquifyShowMeshCheck"));
  controls->addWidget(show_mesh);
  auto* show_result = new QCheckBox(QObject::tr("Preview"), &dialog);
  show_result->setObjectName(QStringLiteral("liquifyPreviewCheck"));
  show_result->setChecked(true);
  show_result->setToolTip(with_key_hint(show_result->text(), QKeySequence(Qt::Key_P)));
  controls->addWidget(show_result);
  auto* restore = new QPushButton(QObject::tr("Restore All"), &dialog);
  restore->setObjectName(QStringLiteral("liquifyRestoreAllButton"));
  controls->addWidget(restore);
  auto* reconstruct = new QPushButton(QObject::tr("Reconstruct..."), &dialog);
  reconstruct->setObjectName(QStringLiteral("liquifyReconstructButton"));
  controls->addWidget(reconstruct);
  auto* history_row = new QHBoxLayout();
  auto* undo = new QPushButton(QObject::tr("Undo"), &dialog);
  undo->setObjectName(QStringLiteral("liquifyUndoButton"));
  undo->setToolTip(with_key_hint(undo->text(), QKeySequence(QKeySequence::Undo)));
  auto* redo = new QPushButton(QObject::tr("Redo"), &dialog);
  redo->setObjectName(QStringLiteral("liquifyRedoButton"));
  redo->setToolTip(with_key_hint(redo->text(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)));
  history_row->addWidget(undo);
  history_row->addWidget(redo);
  controls->addLayout(history_row);
  auto* note = new QLabel(
      QObject::tr("Liquify edits pixels directly. Rasterize a Smart Object before using it."),
      &dialog);
  note->setObjectName(QStringLiteral("liquifyRasterNote"));
  note->setWordWrap(true);
  note->setMaximumWidth(ui_text_length(190));
  controls->addWidget(note);
  controls->addStretch(1);
  content->addLayout(controls);

  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->setObjectName(QStringLiteral("liquifyButtonBox"));
  root->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  QObject::connect(tool_group, &QButtonGroup::idClicked, &dialog,
                   [preview](int id) {
                     if (id >= 0 && id < static_cast<int>(kTools.size())) {
                       preview->set_tool(kTools[static_cast<std::size_t>(id)].tool);
                     }
                   });
  QObject::connect(size, &QSpinBox::valueChanged, &dialog,
                   [preview](int value) { preview->set_size(value); });
  QObject::connect(pressure, &QSpinBox::valueChanged, &dialog,
                   [preview](int value) { preview->set_pressure(value); });
  QObject::connect(density, &QSpinBox::valueChanged, &dialog,
                   [preview](int value) { preview->set_density(value); });
  QObject::connect(rate, &QSpinBox::valueChanged, &dialog, [preview](int value) { preview->set_rate(value); });
  QObject::connect(stylus, &QCheckBox::toggled, &dialog,
                   [preview](bool checked) { preview->set_stylus_pressure(checked); });
  QObject::connect(show_mask, &QCheckBox::toggled, &dialog,
                   [preview](bool checked) { preview->set_show_mask(checked); });
  QObject::connect(restore, &QPushButton::clicked, &dialog,
                   [preview] { preview->restore_all(); });
  QObject::connect(show_mesh, &QCheckBox::toggled, &dialog, [preview](bool checked) { preview->set_show_mesh(checked); });
  QObject::connect(show_result, &QCheckBox::toggled, &dialog,
                   [preview](bool checked) { preview->set_show_result(checked); });
  // Reconstruct by an amount: the whole field moves back toward the original, live while
  // the amount changes; OK records one step, Cancel puts the mesh back.
  QObject::connect(reconstruct, &QPushButton::clicked, &dialog, [&dialog, preview] {
    const LiquifyMesh before = preview->mesh();
    QDialog amount_dialog(&dialog);
    amount_dialog.setObjectName(QStringLiteral("liquifyReconstructDialog"));
    amount_dialog.setWindowTitle(translate_data_text("Reconstruct"));
    auto* layout = new QVBoxLayout(&amount_dialog);
    auto* form = new QFormLayout();
    auto* amount = add_dialog_slider_spin_row(form, &amount_dialog, QObject::tr("Amount:"),
                                              QStringLiteral("liquifyReconstructAmountSlider"),
                                              QStringLiteral("liquifyReconstructAmountSpin"), 0, 100, 100,
                                              percent_suffix(), 72);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &amount_dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &amount_dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &amount_dialog, &QDialog::reject);
    const auto show_amount = [preview, &before](int value) {
      auto reconstructed = before;
      reconstructed.reconstruct(value);
      preview->show_mesh_state(std::move(reconstructed));
    };
    QObject::connect(amount, &QSpinBox::valueChanged, &amount_dialog, show_amount);
    show_amount(amount->value());
    if (exec_dialog(amount_dialog) == QDialog::Accepted) {
      preview->record_step(before);
    } else {
      preview->show_mesh_state(before);
    }
    // The workspace's keys (Ctrl+Z right after a Reconstruct) need it active again.
    dialog.activateWindow();
    preview->setFocus();
  });
  const auto refresh_history = [preview, undo, redo] {
    undo->setEnabled(preview->can_undo());
    redo->setEnabled(preview->can_redo());
  };
  preview->set_history_changed(refresh_history);
  refresh_history();
  QObject::connect(undo, &QPushButton::clicked, &dialog, [preview] { preview->undo(); });
  QObject::connect(redo, &QPushButton::clicked, &dialog, [preview] { preview->redo(); });
  // Window shortcuts on the modal dialog: the main window's application shortcuts are
  // blocked while it is open, so these keys never reach the document.
  const auto add_shortcut = [&dialog](const QKeySequence& keys, auto&& slot) {
    auto* shortcut = new QShortcut(keys, &dialog);
    QObject::connect(shortcut, &QShortcut::activated, &dialog, std::forward<decltype(slot)>(slot));
  };
  add_shortcut(QKeySequence(QKeySequence::Undo), [preview] { preview->undo(); });
  for (const auto& keys : {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)}) {
    add_shortcut(keys, [preview] { preview->redo(); });
  }
  add_shortcut(QKeySequence(Qt::Key_P), [show_result] { show_result->toggle(); });
  for (std::size_t index = 0; index < kTools.size(); ++index) {
    add_shortcut(QKeySequence(kTools[index].key), [button = tool_buttons[index]] { button->click(); });
  }
  // The canvas's view keys (view.zoom_in, view.zoom_out, view.fit_on_screen and
  // view.actual_pixels, at their defaults), and each button names its key.
  auto zoom_in_keys = QKeySequence::keyBindings(QKeySequence::ZoomIn);
  if (!zoom_in_keys.contains(QKeySequence(Qt::CTRL | Qt::Key_Equal))) {
    zoom_in_keys << QKeySequence(Qt::CTRL | Qt::Key_Equal);
  }
  for (const auto& keys : zoom_in_keys) {
    add_shortcut(keys, [preview] { preview->zoom_step(1); });
  }
  for (const auto& keys : QKeySequence::keyBindings(QKeySequence::ZoomOut)) {
    add_shortcut(keys, [preview] { preview->zoom_step(-1); });
  }
  add_shortcut(QKeySequence(Qt::CTRL | Qt::Key_0), [preview] { preview->zoom_to_fit(); });
  for (const auto& keys : {QKeySequence(Qt::CTRL | Qt::Key_1), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_0)}) {
    add_shortcut(keys, [preview] { preview->zoom_to(1.0); });
  }
  const auto name_key = [](QPushButton* button, const QKeySequence& keys) {
    button->setToolTip(with_key_hint(button->toolTip(), keys));
  };
  name_key(zoom_controls.zoom_in, QKeySequence(Qt::CTRL | Qt::Key_Plus));
  name_key(zoom_controls.zoom_out, QKeySequence(Qt::CTRL | Qt::Key_Minus));
  name_key(zoom_controls.zoom_100, QKeySequence(Qt::CTRL | Qt::Key_1));
  name_key(zoom_controls.fit, QKeySequence(Qt::CTRL | Qt::Key_0));
  // [ and ] step the brush size like the canvas brush keys (Shift for a larger step).
  const auto add_size_step = [&add_shortcut, size](const QKeySequence& keys, int direction, bool coarse) {
    add_shortcut(keys, [size, direction, coarse] {
      const int value = size->value();
      size->setValue(std::clamp(value + direction * proportional_brush_step(value, direction, coarse),
                                size->minimum(), size->maximum()));
    });
  };
  add_size_step(QKeySequence(Qt::Key_BracketLeft), -1, false);
  add_size_step(QKeySequence(Qt::Key_BracketRight), 1, false);
  add_size_step(QKeySequence(Qt::SHIFT | Qt::Key_BracketLeft), -1, true);
  add_size_step(QKeySequence(Qt::SHIFT | Qt::Key_BracketRight), 1, true);
  preview->set_size(default_size);

  append_themed_style(dialog, dialog_spinbox_button_style());
  remember_dialog_position(dialog);
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }
  return preview->mesh();
}

}  // namespace patchy::ui
