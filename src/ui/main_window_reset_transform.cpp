// Edit > Transform > Reset Rotation and Skew: takes the turn and the slant out of the transform
// stored with a text layer or a Smart Object and draws the layer again from its text or its
// contents (docs/free-transform-reset.md). Inside an open Free Transform it works on the box
// instead. The text half that needs the text renderer is MainWindow::stand_text_layer_upright in
// main_window.cpp.

#include "ui/main_window.hpp"

#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_grid.hpp"
#include "core/pixel_tools.hpp"
#include "core/smart_object.hpp"
#include "core/text_area.hpp"
#include "core/vector_shape.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/smart_object_render.hpp"

#include <QAction>
#include <QFileInfo>
#include <QPointF>
#include <QStatusBar>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {
namespace {

enum class LayerTurn {
  Unsupported,  // not live text or an editable Smart Object
  Upright,
  Turned,
  Distorted,  // a Smart Object in perspective or free distortion: no rotation and skew alone make it
};

// How far the fourth corner of a placement may sit from where a parallelogram puts it, in pixels.
constexpr double kPlacementCornerSlack = 0.5;

std::optional<UprightScale> placement_upright_size(const std::array<double, 8>& quad) {
  return upright_scale_of_linear_part(quad[2] - quad[0], quad[3] - quad[1], quad[6] - quad[0], quad[7] - quad[1]);
}

// How a layer stands: the linear part of its stored transform and what is left of it upright. A
// Smart Object's linear part is its placed size, so its scale is that size in pixels.
struct LayerStance {
  LayerTurn turn{LayerTurn::Unsupported};
  QTransform linear;
  UprightScale scale;
};

LayerStance stance_of_linear_part(double m11, double m12, double m21, double m22) {
  const auto scale = upright_scale_of_linear_part(m11, m12, m21, m22);
  if (!scale.has_value()) {
    return {};
  }
  return {scale->turned ? LayerTurn::Turned : LayerTurn::Upright, QTransform(m11, m12, m21, m22, 0.0, 0.0), *scale};
}

LayerStance layer_stance(const Layer& layer) {
  if (!vector_lock_reason(layer).empty()) {
    return {};
  }
  if (layer_is_text(layer)) {
    if (text_geometry_is_protected(layer)) {
      return {};
    }
    for (const auto* key : {kLayerMetadataTextTransform, kLayerMetadataPsdTextTransform}) {
      if (const auto found = layer.metadata().find(key); found != layer.metadata().end()) {
        const auto transform = parse_layer_affine_transform(found->second);
        return transform.has_value()
                   ? stance_of_linear_part((*transform)[0], (*transform)[1], (*transform)[2], (*transform)[3])
                   : LayerStance{};
      }
    }
    return {LayerTurn::Upright, QTransform(), UprightScale{}};  // no stored transform: the text sits at its bounds
  }
  if (!layer_is_smart_object(layer)) {
    return {};
  }
  if (const auto lock = smart_object_lock_reason(layer); !lock.empty() && lock != "external") {
    return {};
  }
  const auto placement = smart_object_placement_from_layer(layer);
  if (!placement.has_value()) {
    return {};
  }
  const auto& quad = smart_object_render_quad(*placement);
  if (std::hypot(quad[0] + quad[4] - quad[2] - quad[6], quad[1] + quad[5] - quad[3] - quad[7]) >
      kPlacementCornerSlack) {
    return {LayerTurn::Distorted, QTransform(), UprightScale{}};
  }
  return stance_of_linear_part(quad[2] - quad[0], quad[3] - quad[1], quad[6] - quad[0], quad[7] - quad[1]);
}

LayerTurn layer_turn(const Layer& layer) { return layer_stance(layer).turn; }

struct ResetTargets {
  std::vector<LayerId> turned;
  int distorted{0};
  int locked{0};  // turned or distorted, but the position is locked
};

// The selected layers, a selected folder standing for everything in it. Linked partners stay
// where they are: each layer is reset about its own center, so nothing moves as a set.
ResetTargets collect_reset_targets(const Document& document, const std::vector<LayerId>& selected) {
  ResetTargets targets;
  std::vector<LayerId> visited;
  const auto visit = [&](auto&& self, const Layer& layer) -> void {
    if (std::find(visited.begin(), visited.end(), layer.id()) != visited.end()) {
      return;
    }
    visited.push_back(layer.id());
    if (layer.kind() == LayerKind::Group) {
      for (const auto& child : layer.children()) {
        self(self, child);
      }
      return;
    }
    const auto turn = layer_turn(layer);
    if (turn != LayerTurn::Turned && turn != LayerTurn::Distorted) {
      return;
    }
    if ((layer_effective_lock_flags(document.layers(), layer.id()) & kLayerLockPosition) != kLayerLockNone) {
      ++targets.locked;
    } else if (turn == LayerTurn::Turned) {
      targets.turned.push_back(layer.id());
    } else {
      ++targets.distorted;
    }
  };
  for (const auto id : selected) {
    if (const auto* layer = document.find_layer(id); layer != nullptr) {
      visit(visit, *layer);
    }
  }
  return targets;
}

// Stores the placement, moved and sized by `placed`, standing upright about its own center and
// draws the contents again. Returns the document map from the old quad to the new one; nullopt
// when the contents cannot be read, with the document possibly half changed (the caller works on
// a copy).
std::optional<QTransform> stand_smart_object_upright(Document& document, Layer& layer, bool snap_to_pixels,
                                                     CanvasWidget::TransformInterpolation interpolation,
                                                     const QString& parent_document_dir, const QTransform& placed) {
  auto placement = smart_object_placement_from_layer(std::as_const(layer));
  if (!placement.has_value()) {
    return std::nullopt;
  }
  const auto stored_quad = smart_object_render_quad(*placement);
  auto quad = stored_quad;
  for (std::size_t corner = 0; corner < quad.size(); corner += 2U) {
    const auto point = placed.map(QPointF(quad[corner], quad[corner + 1U]));
    quad[corner] = point.x();
    quad[corner + 1U] = point.y();
  }
  const auto size = placement_upright_size(quad);
  if (!size.has_value()) {
    return std::nullopt;
  }
  // The size stays as it is; only float noise around a whole number of pixels goes.
  const auto tidy = [](double value) {
    return std::abs(value - std::round(value)) < 1e-3 ? std::round(value) : value;
  };
  const double width = tidy(size->x);
  const double height = tidy(size->y);
  double left = (quad[0] + quad[2] + quad[4] + quad[6]) / 4.0 - std::abs(width) / 2.0;
  double top = (quad[1] + quad[3] + quad[5] + quad[7]) / 4.0 - std::abs(height) / 2.0;
  if (snap_to_pixels) {
    left = snap_to_pixel_grid(left + 1e-6);
    top = snap_to_pixel_grid(top + 1e-6);
  }
  const double x0 = width < 0.0 ? left - width : left;
  const double y0 = height < 0.0 ? top - height : top;
  const std::array<double, 8> upright{x0, y0, x0 + width, y0, x0 + width, y0 + height, x0, y0 + height};
  placement->transform = upright;
  if (placement->non_affine_transform.has_value()) {
    placement->non_affine_transform = upright;
  }
  store_smart_object_placement(layer, *placement);
  mark_layer_smart_object_block_dirty(layer);
  if (!refresh_smart_object_layer_preview(document, layer, interpolation, true, parent_document_dir)) {
    return std::nullopt;
  }
  const QTransform from(stored_quad[2] - stored_quad[0], stored_quad[3] - stored_quad[1],
                        stored_quad[6] - stored_quad[0], stored_quad[7] - stored_quad[1], stored_quad[0],
                        stored_quad[1]);
  const QTransform to(width, 0.0, 0.0, height, x0, y0);
  return from.inverted() * to;
}

// Linked masks go along with the layer, as in a Free Transform commit.
void map_linked_masks(Document& document, Layer& layer, const QTransform& delta,
                      CanvasWidget::TransformInterpolation interpolation) {
  if (auto mask = transformed_linked_raster_mask(std::as_const(layer), delta, interpolation); mask.has_value()) {
    layer.set_mask(std::move(*mask));
  }
  if (const auto* mask = std::as_const(layer).vector_mask(); mask != nullptr && !mask->unlinked) {
    transform_layer_vector_data(document, layer,
                                {delta.m11(), delta.m12(), delta.m21(), delta.m22(), delta.dx(), delta.dy()},
                                Rect::from_size(document.width(), document.height()));
  }
}

// What the command finds in an open Free Transform box.
struct SessionReset {
  enum class Kind {
    Nothing,
    Box,        // the session's own rotation and skew: pixels, shapes, a selection, several layers
    Layer,      // one text layer or Smart Object: its stored transform and the box's together
    Distorted,  // one Smart Object in perspective, stored or by this box
  };
  Kind kind{Kind::Nothing};
  bool redraw{false};  // Layer: the stored transform is turned and the box still holds the layer itself
  double scale_x{1.0};  // Layer: the upright box's size against its content, signed
  double scale_y{1.0};
};

SessionReset session_reset(const CanvasWidget& canvas, const Document& document) {
  SessionReset reset;
  const auto id = canvas.free_transform_whole_layer();
  const auto* layer = id.has_value() ? document.find_layer(*id) : nullptr;
  const auto stance = layer != nullptr ? layer_stance(*layer) : LayerStance{};
  const bool box_distorted = canvas.free_transform_box_distorted();
  if (stance.turn == LayerTurn::Distorted ||
      (box_distorted && stance.turn != LayerTurn::Unsupported && layer_is_smart_object(*layer))) {
    reset.kind = SessionReset::Kind::Distorted;
    return reset;
  }
  if (box_distorted) {
    return reset;
  }
  if (stance.turn == LayerTurn::Unsupported) {
    reset.kind = canvas.free_transform_box_turned() ? SessionReset::Kind::Box : SessionReset::Kind::Nothing;
    return reset;
  }
  // What the layer would store if the box were applied now, read as the command reads it.
  reset.redraw = stance.turn == LayerTurn::Turned && !canvas.free_transform_holds_upright_layer();
  const auto linear =
      reset.redraw ? stance.linear : QTransform(stance.scale.x, 0.0, 0.0, stance.scale.y, 0.0, 0.0);
  const auto placed = linear * canvas.free_transform_box_map();
  const auto scale = upright_scale_of_linear_part(placed.m11(), placed.m12(), placed.m21(), placed.m22());
  if (!scale.has_value() || (!reset.redraw && !scale->turned && !canvas.free_transform_box_turned())) {
    return reset;
  }
  reset.kind = SessionReset::Kind::Layer;
  reset.scale_x = scale->x / stance.scale.x;
  reset.scale_y = scale->y / stance.scale.y;
  return reset;
}

}  // namespace

void MainWindow::refresh_reset_rotation_skew_action_state() {
  if (reset_rotation_skew_action_ == nullptr) {
    return;
  }
  if (canvas_ != nullptr && canvas_->free_transform_active()) {
    reset_rotation_skew_action_->setEnabled(
        has_active_document() && !preview_dialog_edit_locked() &&
        session_reset(*canvas_, std::as_const(*this).document()).kind != SessionReset::Kind::Nothing);
    return;
  }
  const bool editable = has_active_document() && canvas_ != nullptr && !preview_dialog_edit_locked() &&
                        !canvas_->warp_transform_active() && !canvas_->path_transform_active() &&
                        !canvas_->quick_mask_active() &&
                        !canvas_->editing_smart_filter_mask() &&
                        canvas_->layer_edit_target() != CanvasWidget::LayerEditTarget::DocumentChannel &&
                        !CanvasWidget::is_component_preview(canvas_->layer_edit_target());
  if (!editable) {
    reset_rotation_skew_action_->setEnabled(false);
    return;
  }
  // A distorted Smart Object keeps the command on, so it can say why it does nothing.
  const auto targets = collect_reset_targets(std::as_const(*this).document(), selected_or_active_layer_ids());
  reset_rotation_skew_action_->setEnabled(!targets.turned.empty() || targets.distorted > 0);
}

std::optional<QTransform> MainWindow::stand_layer_upright(Document& document, LayerId id, const CanvasWidget& canvas,
                                                          const QString& parent_document_dir,
                                                          const QTransform& placed) {
  auto* layer = document.find_layer(id);
  if (layer == nullptr) {
    return std::nullopt;
  }
  const auto interpolation = canvas.transform_interpolation();
  const auto delta = layer_is_text(std::as_const(*layer))
                         ? stand_text_layer_upright(*layer, placed)
                         : stand_smart_object_upright(document, *layer, canvas.snap_transforms_to_pixel_grid(),
                                                      interpolation, parent_document_dir, placed);
  if (delta.has_value()) {
    map_linked_masks(document, *layer, *delta, interpolation);
  }
  return delta;
}

QString MainWindow::upright_layer_problem_message(const Document& document, LayerId id,
                                                  const QString& parent_document_dir) const {
  const auto* layer = document.find_layer(id);
  if (layer == nullptr) {
    return {};
  }
  const auto problem = linked_smart_object_problem_message(document, *layer, parent_document_dir);
  return problem.isEmpty()
             ? tr("Could not draw \"%1\" again, so it was left as it is").arg(QString::fromStdString(layer->name()))
             : problem;
}

void MainWindow::reset_transform_session_rotation_and_skew() {
  const auto& document = std::as_const(*this).document();
  const auto reset = session_reset(*canvas_, document);
  bool done = false;
  switch (reset.kind) {
    case SessionReset::Kind::Nothing:
      return;
    case SessionReset::Kind::Distorted:
      show_status_error(tr("This Smart Object is distorted, not only rotated or skewed, so it was left as it is"));
      return;
    case SessionReset::Kind::Box:
      done = canvas_->reset_free_transform_box_turn();
      break;
    case SessionReset::Kind::Layer: {
      std::shared_ptr<const CanvasWidget::UprightLayer> upright;
      if (reset.redraw) {
        // Drawn on a copy: the document changes when the transform is applied. A missing font is
        // asked about then, as for every Free Transform.
        const auto id = *canvas_->free_transform_whole_layer();
        const auto path = session().path;
        const auto parent_document_dir = path.isEmpty() ? QString() : QFileInfo(path).absolutePath();
        auto drawn = document;
        const auto delta = stand_layer_upright(drawn, id, *canvas_, parent_document_dir);
        if (!delta.has_value()) {
          show_status_error(upright_layer_problem_message(document, id, parent_document_dir));
          return;
        }
        upright = std::make_shared<const CanvasWidget::UprightLayer>(
            CanvasWidget::UprightLayer{*std::as_const(drawn).find_layer(id), *delta});
      }
      done = canvas_->stand_free_transform_box(reset.scale_x, reset.scale_y, std::move(upright));
      break;
    }
  }
  if (done) {
    statusBar()->showMessage(tr("Rotation and skew reset"));
  }
}

void MainWindow::reset_layer_rotation_and_skew() {
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked()) {
    return;
  }
  if (canvas_->free_transform_active()) {
    reset_transform_session_rotation_and_skew();
    return;
  }
  if (canvas_->warp_transform_active() || canvas_->path_transform_active()) {
    show_status_error(tr("Finish the transform first: press Enter to apply it or Esc to cancel it"));
    return;
  }
  finish_active_text_editor();
  if (canvas_ == nullptr || !has_active_document()) {
    return;
  }
  const auto targets = collect_reset_targets(std::as_const(*this).document(), selected_or_active_layer_ids());
  if (targets.turned.empty()) {
    show_status_error(targets.distorted > 0
                          ? tr("This Smart Object is distorted, not only rotated or skewed, so it was left as it is")
                      : targets.locked > 0 ? tr("Layer position is locked.")
                                           : tr("No selected text layer or Smart Object is rotated or skewed"));
    return;
  }
  if (!confirm_missing_font_transform(std::as_const(*this).document(), targets.turned)) {
    return;
  }

  const auto path = session().path;
  const auto parent_document_dir = path.isEmpty() ? QString() : QFileInfo(path).absolutePath();
  auto updated = std::as_const(*this).document();
  int changed = 0;
  QString problem;
  for (const auto id : targets.turned) {
    auto attempt = updated;  // a layer that cannot be drawn again leaves nothing behind
    if (!stand_layer_upright(attempt, id, *canvas_, parent_document_dir).has_value()) {
      if (problem.isEmpty()) {
        problem = upright_layer_problem_message(std::as_const(updated), id, parent_document_dir);
      }
      continue;
    }
    updated = std::move(attempt);
    ++changed;
  }
  if (changed > 0) {
    const auto selected = selected_layer_ids();
    const auto active = std::as_const(*this).document().active_layer_id();
    push_undo_snapshot(tr("Reset Rotation and Skew"));
    document() = std::move(updated);
    canvas_->document_changed();
    refresh_layer_list();
    if (selected.size() > 1U) {  // the rebuilt list selects the active layer alone
      select_layers_in_layer_list(selected, active.value_or(selected.front()), true);
    }
    refresh_layer_controls();
  }
  if (!problem.isEmpty()) {
    show_status_error(problem);
  } else if (targets.distorted > 0) {
    statusBar()->showMessage(tr("Rotation and skew reset. Distorted Smart Objects were left as they are."));
  } else {
    statusBar()->showMessage(changed == 1 ? tr("Rotation and skew reset")
                                          : tr("Rotation and skew reset on %1 layers").arg(changed));
  }
}

}  // namespace patchy::ui
