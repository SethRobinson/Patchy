// CanvasWidget::show_document_preview: a copy of the document with something in it not decided
// yet, drawn over the frame without touching the document (GitHub issue 887, the Type tool's
// font and style lists). docs/font-canvas-preview.md.

#include "ui/canvas_widget.hpp"

#include "core/layer_render_utils.hpp"
#include "ui/background_workers.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/image_document_io.hpp"
#include "ui/session_history.hpp"

#include <QApplication>
#include <QImage>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QRegion>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// Up to here the changed area is composited in one piece, exactly as the committed document will
// be. Above it the row bands run on several threads; an effect's edge may differ a little there.
constexpr std::int64_t kExactPreviewMaxPixels = 2'000'000;

// A patch is drawn without its outermost pixels: at most zooms its edge falls inside a screen
// pixel, which would show as a faint line. The composited area is that much larger.
constexpr int kPreviewEdgePixels = 2;
constexpr int kPreviewMarginPixels = 3;

int mip_size(int size, int level) noexcept {
  for (int step = 0; step < level && size > 1; ++step) {
    size = (size + 1) / 2;
  }
  return std::max(1, size);
}

QImage preview_mip(QImage image, int level) {
  image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  for (int step = 0; step < level && !image.isNull() && (image.width() > 1 || image.height() > 1); ++step) {
    image = halved_display_mip(image);
  }
  return image;
}

// Where the two documents differ on the canvas, as rects that do not touch, each with a margin and
// grown to whole blocks of the display mip.
std::vector<QRect> document_preview_areas(const Document& document, const Document& preview, int level) {
  const QRect canvas_rect(0, 0, preview.width(), preview.height());
  const auto changed = history_restore_changed_region(document, preview);
  if (!changed.has_value()) {
    return {canvas_rect};
  }
  const int padding = document_effect_padding(preview) + (kPreviewMarginPixels << level);
  std::vector<QRect> areas;
  for (const auto& rect : *changed) {
    auto area = rect.adjusted(-padding, -padding, padding, padding).intersected(canvas_rect);
    if (area.isEmpty()) {
      continue;
    }
    area = rect_aligned_to_mip_grid(area, level).intersected(canvas_rect);
    for (auto other = areas.begin(); other != areas.end();) {
      if (other->adjusted(-1, -1, 1, 1).intersects(area)) {
        area = area.united(*other);
        areas.erase(other);
        other = areas.begin();  // the larger rect can reach one that was clear of it before
      } else {
        ++other;
      }
    }
    areas.push_back(area);
  }
  return areas;
}

// `area` of `document` as one image, whatever number of bands it is composited in.
RenderedDocumentPatch render_document_preview_area(const Document& document, const QRect& area, bool exact) {
  const auto patches = exact ? qimage_patches_from_document_region(document, QRegion(area), true)
                             : qimage_patches_from_document_region_banded(document, QRegion(area), true);
  QImage image(area.size(), QImage::Format_RGBA8888);
  image.fill(Qt::transparent);
  for (const auto& patch : patches) {
    const auto part = patch.image.convertToFormat(QImage::Format_RGBA8888);
    const auto offset = patch.document_rect.topLeft() - area.topLeft();
    const int width = std::min(part.width(), image.width() - offset.x());
    const int height = std::min(part.height(), image.height() - offset.y());
    for (int y = 0; y < height; ++y) {
      std::copy_n(part.constScanLine(y), static_cast<std::size_t>(width) * 4U,
                  image.scanLine(offset.y() + y) + static_cast<std::ptrdiff_t>(offset.x()) * 4);
    }
  }
  return {area, std::move(image)};
}

}  // namespace

const Document& CanvasWidget::previewed_document() const {
  return document_preview_.has_value() ? *document_preview_->document : std::as_const(*document_);
}

void CanvasWidget::show_document_preview(std::shared_ptr<const Document> preview) {
  if (document_ == nullptr || preview == nullptr || preview->width() != document_->width() ||
      preview->height() != document_->height()) {
    clear_document_preview();
    return;
  }
  document_preview_held_ = false;
  document_preview_released_ = false;
  ++document_preview_generation_;
  document_preview_requested_ = std::move(preview);
  if (!document_preview_in_flight_) {
    start_document_preview_render();
  }
}

void CanvasWidget::clear_document_preview() {
  ++document_preview_generation_;
  document_preview_requested_.reset();
  document_preview_held_ = false;
  document_preview_released_ = false;
  if (document_preview_.has_value()) {
    document_preview_.reset();
    invalidate_outside_canvas();
    update();
  }
}

void CanvasWidget::hold_document_preview() noexcept {
  document_preview_held_ = document_preview_.has_value();
  if (document_preview_requested_ != nullptr) {
    ++document_preview_generation_;
    document_preview_requested_.reset();
  }
}

void CanvasWidget::release_document_preview() {
  if (!document_preview_held_ || (render_settled() && !processing_operation_active())) {
    clear_document_preview();
    return;
  }
  document_preview_released_ = true;
  update();
}

bool CanvasWidget::document_preview_drawn() {
  if (document_preview_released_ && render_settled() && !processing_operation_active()) {
    clear_document_preview();
  }
  return document_preview_.has_value();
}

void CanvasWidget::note_document_changed_for_document_preview() {
  if (!document_preview_held_ && (document_preview_.has_value() || document_preview_requested_ != nullptr)) {
    clear_document_preview();
  }
}

void CanvasWidget::start_document_preview_render() {
  const auto preview = document_preview_requested_;
  if (preview == nullptr || document_ == nullptr) {
    return;
  }
  // A palette document's frame is quantized once it is here, so its mips are built after that.
  const bool palette = palette_snap_context() != nullptr;
  const int level = zoom_ < 1.0 ? display_mip_level_for_zoom(view_zoom()) : 0;
  const auto areas = document_preview_areas(std::as_const(*document_), *preview, level);
  if (areas.empty()) {
    document_preview_requested_.reset();
    install_document_preview(DocumentPreview{preview, {}, level});
    return;
  }
  document_preview_in_flight_ = true;
  auto* app = QApplication::instance();
  QPointer<CanvasWidget> widget(this);
  run_tracked_background_worker(
      [app, widget, preview, areas, level, palette, generation = document_preview_generation_,
       light_source = frame_light_document(*preview)] {
        std::optional<DocumentPreview> rendered;
        try {
          ZoomTraceScope trace("document_preview", 0.0);
          rendered.emplace(DocumentPreview{preview, {}, level});
          std::int64_t pixels = 0;
          for (const auto& area : areas) {
            pixels += static_cast<std::int64_t>(area.width()) * area.height();
          }
          for (const auto& area : areas) {
            auto patch = render_document_preview_area(*light_source, area, pixels <= kExactPreviewMaxPixels);
            if (level > 0 && !palette) {
              patch.image = preview_mip(std::move(patch.image), level);
            }
            rendered->patches.push_back(std::move(patch));
          }
        } catch (...) {
          rendered.reset();
        }
        if (app == nullptr) {
          return;
        }
        QMetaObject::invokeMethod(
            app,
            [widget, generation, rendered = std::move(rendered)]() mutable {
              if (widget == nullptr) {
                return;
              }
              widget->document_preview_in_flight_ = false;
              if (generation != widget->document_preview_generation_) {
                widget->start_document_preview_render();  // the newest request, when there is one
                return;
              }
              widget->document_preview_requested_.reset();
              if (rendered.has_value()) {
                widget->install_document_preview(std::move(*rendered));
              }
            },
            Qt::QueuedConnection);
      });
}

void CanvasWidget::install_document_preview(DocumentPreview preview) {
  if (palette_snap_context() != nullptr) {
    for (auto& patch : preview.patches) {
      quantize_image_for_palette_display(patch.image);
      if (preview.level > 0) {
        patch.image = preview_mip(std::move(patch.image), preview.level);
      }
    }
  }
  document_preview_ = std::move(preview);
  invalidate_outside_canvas();
  update();
}

QRect CanvasWidget::document_preview_drawn_rect(const RenderedDocumentPatch& patch) const {
  const int edge = kPreviewEdgePixels << document_preview_->level;
  const auto& rect = patch.document_rect;
  return rect.adjusted(rect.left() > 0 ? edge : 0, rect.top() > 0 ? edge : 0,
                       rect.right() + 1 < document_->width() ? -edge : 0,
                       rect.bottom() + 1 < document_->height() ? -edge : 0);
}

void CanvasWidget::draw_document_preview(QPainter& painter, const QRectF& target_rect, QRect exposed_rect,
                                         const std::function<void(const RenderedDocumentPatch&)>& draw_patch) {
  if (document_ == nullptr || !document_preview_drawn()) {
    return;
  }
  const int level = document_preview_->level;
  // A mip-aligned patch goes through the same mapping as the frame's own mip, so what did not
  // change under it does not move.
  const double mip_width = mip_size(document_->width(), level);
  const double mip_height = mip_size(document_->height(), level);
  for (const auto& patch : document_preview_->patches) {
    const auto shown_rect =
        widget_rect_for_document_rect(QRectF(document_preview_drawn_rect(patch))).toAlignedRect();
    const auto exposed = shown_rect.intersected(exposed_rect);
    if (patch.image.isNull() || exposed.isEmpty()) {
      continue;
    }
    painter.save();
    painter.setClipRect(shown_rect, Qt::IntersectClip);
    if (level == 0) {
      draw_patch(patch);
    } else {
      const auto& rect = patch.document_rect;
      draw_canvas_backdrop(painter, target_rect, exposed);
      const QImage shown = proof_display_image(patch.image);
      painter.drawImage(QRectF(target_rect.x() + target_rect.width() * ((rect.x() >> level) / mip_width),
                               target_rect.y() + target_rect.height() * ((rect.y() >> level) / mip_height),
                               target_rect.width() * (shown.width() / mip_width),
                               target_rect.height() * (shown.height() / mip_height)),
                        shown, QRectF(shown.rect()));
    }
    painter.restore();
  }
}

}  // namespace patchy::ui
