// A picture into a layer mask (GitHub issue 893, docs/layer-mask-fill.md): Edit > Paste while a
// layer mask is the edit target, and a layer dropped on another layer's mask thumbnail in the
// Layers panel. Both draw the source by itself, turn brightness times alpha into coverage
// (core/layer_mask_fill.hpp) and replace the mask as one undo step.

#include "ui/main_window.hpp"

#include "core/document_depth.hpp"
#include "core/layer.hpp"
#include "core/layer_mask_fill.hpp"
#include "core/layer_render_utils.hpp"
#include "core/rect_utils.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/qt_geometry.hpp"

#include <QRect>
#include <QStatusBar>
#include <QTextEdit>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

std::optional<LayerId> MainWindow::paste_layer_mask_target() const {
  if (canvas_ == nullptr || !has_active_document() || canvas_->quick_mask_active() ||
      canvas_->layer_edit_target() != CanvasWidget::LayerEditTarget::Mask) {
    return std::nullopt;
  }
  const auto active = document().active_layer_id();
  const auto* layer = active.has_value() ? document().find_layer(*active) : nullptr;
  return layer != nullptr && layer->mask().has_value() ? active : std::nullopt;
}

Document MainWindow::mask_picture_scratch() const {
  const auto& source = document();
  Document scratch(source.width(), source.height(), source.format());
  scratch.color_state().bit_depth = source.color_state().bit_depth;
  scratch.set_global_light(source.metadata().global_light);
  scratch.metadata().smart_objects = source.metadata().smart_objects;
  scratch.metadata().smart_filter_effects = source.metadata().smart_filter_effects;
  scratch.metadata().patterns = source.metadata().patterns;
  return scratch;
}

std::optional<MainWindow::MaskPicture> MainWindow::render_mask_picture(
    Document scratch, const std::vector<Layer>& layers_top_to_bottom) {
  const auto depth = scratch.color_state().bit_depth;
  // The layer that serves as a mask is often hidden, so a hidden one shows when nothing else does.
  const bool any_shown = std::any_of(layers_top_to_bottom.begin(), layers_top_to_bottom.end(),
                                     [](const Layer& layer) { return layer.visible(); });
  Rect painted;
  for (auto it = layers_top_to_bottom.rbegin(); it != layers_top_to_bottom.rend(); ++it) {
    auto layer = *it;
    if (!any_shown) {
      layer.set_visible(true);
    }
    convert_layer_depth(layer, depth);
    painted = unite_rect(painted, layer_render_bounds(layer));
    scratch.add_layer(std::move(layer));
  }
  const auto area = intersect_rect(painted, Rect::from_size(scratch.width(), scratch.height()));
  if (area.empty()) {
    return std::nullopt;
  }
  const ScopedDocumentDepthRender depth_render;
  const auto image = qimage_from_document_rect(scratch, to_qrect(area), true);
  MaskPicture picture{pixels_from_image_at_depth(image, depth), QPoint(area.x, area.y)};
  if (!picture_is_visible_within(picture.pixels, Rect::from_size(area.width, area.height))) {
    return std::nullopt;
  }
  return picture;
}

bool MainWindow::fill_layer_mask(LayerId mask_layer_id, const std::optional<MaskPicture>& picture,
                                 bool within_selection, const QString& undo_label) {
  auto& doc = document();
  const auto* target = std::as_const(doc).find_layer(mask_layer_id);
  if (target == nullptr || !target->mask().has_value()) {
    return false;
  }
  if (layer_id_locks_image_pixels(mask_layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    return false;
  }
  const auto canvas_area = Rect::from_size(doc.width(), doc.height());
  const auto selection_area =
      within_selection ? intersect_rect(to_core_rect(canvas_->selected_document_rect().value_or(QRect())), canvas_area)
                       : Rect{};
  if (!picture.has_value() || (within_selection && selection_area.empty()) ||
      !picture_is_visible_within(picture->pixels, Rect{canvas_area.x - picture->origin.x(),
                                                       canvas_area.y - picture->origin.y(), canvas_area.width,
                                                       canvas_area.height})) {
    show_status_error(tr("There is nothing visible to fill the layer mask with"));
    return false;
  }

  const auto coverage = coverage_from_picture(picture->pixels, std::as_const(doc).color_state().bit_depth);
  push_undo_snapshot(undo_label);
  // Looked up again: recording the step can commit a pending pixel shape into this very mask.
  auto* layer = doc.find_layer(mask_layer_id);
  const auto& mask = *std::as_const(*layer).mask();
  auto dirty = unite_rect(layer_render_bounds(*layer), mask.bounds);
  auto filled = within_selection
                    ? mask_blended_with_coverage(mask, coverage, picture->origin.x(), picture->origin.y(),
                                                 selection_mask_pixels(*canvas_, to_qrect(selection_area)),
                                                 selection_area)
                    : mask_replaced_by_coverage(mask, coverage, picture->origin.x(), picture->origin.y(), canvas_area);
  dirty = unite_rect(dirty, filled.bounds);
  layer->set_mask(std::move(filled));
  dirty = unite_rect(dirty, layer_render_bounds(*layer));
  // An adjustment or a folder holding one works past its own bounds, wherever its mask shows it.
  if (layer->kind() == LayerKind::Adjustment || layer->kind() == LayerKind::Group) {
    dirty = canvas_area;
  }
  canvas_->invalidate_mask_display();
  canvas_->document_changed(to_qrect(dirty));
  refresh_layer_list_keeping_selection();
  refresh_layer_controls();
  return true;
}

void MainWindow::paste_into_layer_mask(LayerId mask_layer_id, const std::optional<MaskPicture>& picture) {
  if (!fill_layer_mask(mask_layer_id, picture, canvas_->has_selection(), tr("Paste into layer mask"))) {
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(mask_layer_id);
  statusBar()->showMessage(tr("Pasted into the layer mask on \"%1\"").arg(QString::fromStdString(layer->name())));
}

void MainWindow::fill_layer_mask_from_layer(LayerId source_layer_id, LayerId mask_layer_id) {
  if (canvas_ == nullptr || !has_active_document() || source_layer_id == mask_layer_id) {
    return;
  }
  if (canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    finish_active_text_editor();
  }
  canvas_->finish_free_transform();
  const auto* source = std::as_const(document()).find_layer(source_layer_id);
  const auto* target = std::as_const(document()).find_layer(mask_layer_id);
  if (source == nullptr || target == nullptr) {
    return;
  }
  const auto source_name = QString::fromStdString(source->name());
  const auto target_name = QString::fromStdString(target->name());
  if (fill_layer_mask(mask_layer_id, render_mask_picture(mask_picture_scratch(), {*source}), false,
                      tr("Fill layer mask from layer"))) {
    statusBar()->showMessage(tr("Filled the layer mask on \"%1\" from \"%2\"").arg(target_name, source_name));
  }
}

}  // namespace patchy::ui
