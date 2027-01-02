// CanvasWidget's Move-tool machinery, split out of canvas_widget.cpp:
// movable-layer enumeration, the move hover outline, the moving-layer
// outline/bounds/dirty-rect/dirty-region helpers with the outline-preview
// policy, and move_active_layer_by. Pure function moves from
// canvas_widget.cpp; behavior must stay identical.

#include "ui/canvas_widget.hpp"

#include "core/adjustment_layer.hpp"
#include "core/layer.hpp"
#include "core/layer_alignment.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/layer_tree.hpp"
#include "core/rect_utils.hpp"
#include "core/smart_object.hpp"
#include "core/vector_shape.hpp"
#include "ui/background_workers.hpp"
#include "ui/canvas_brush_panel.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/image_document_io.hpp"
#include "ui/menu_action_gate.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/theme_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QCursor>
#include <QEvent>
#include <QImage>
#include <QList>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QRegion>
#include <QScopeGuard>
#include <QSet>
#include <QSize>
#include <QString>
#include <QThread>
#include <QVariant>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(Q_OS_WASM) && !defined(__EMSCRIPTEN_PTHREADS__)
#include <QtCore/private/qthread_p.h>
#endif

namespace patchy::ui {

namespace {

bool move_layer_has_expensive_style(const Layer& layer) {
  const auto& style = layer.layer_style();
  return style.effects_visible && !style.empty();
}

constexpr std::int64_t kMoveOutlineDirtyAreaThreshold = 4'000'000;
// The smallest arrow-key nudge patch that renders on the Move commit worker instead of in
// the key handler (defer_nudge_patches): for a layer with effects, and for any layer. A
// 3.4 Mpx patch of a layer with five effects costs 60 ms in strips on 32 threads and 300 ms
// when its effects cross the canvas edge (one pass); a held key sends one every 33 ms.
constexpr std::int64_t kNudgeDeferStyledMinPixels = 1'000'000;
constexpr std::int64_t kNudgeDeferMinPixels = 4'000'000;
constexpr std::int64_t kStyledMoveOutlineDirtyAreaThreshold = 1'000'000;
// The proxy snapshot is downscaled to at most this many pixels (mirrors
// kTransformProxyMaxPixels) and refused outright above the last-resort cap,
// where even the one-time snapshot render would hitch for seconds; such drags
// keep the dashed-outline fallback.
constexpr std::int64_t kMoveProxyMaxPixels = 4'000'000;
constexpr std::int64_t kMoveProxyLastResortSnapshotArea = 80'000'000;

// The compositor clips every render to the canvas, so a moving set that hangs
// off it used to snapshot without its off-canvas content, and a set lying
// entirely on the pasteboard could not snapshot at all (the drag then kept the
// dashed outline even once it reached the canvas). Returns the translation
// that brings `effect_union` as far onto the canvas as it fits; the snapshot
// renders there through bounds overrides and the proxy rect maps back. The
// translation is a whole number of 2^level blocks so the preview-scaled copies
// shift by an exact scaled amount.
QPoint move_proxy_snapshot_shift(QRect effect_union, QRect canvas_rect, int level) {
  const int block = 1 << std::max(0, level);
  const auto axis_shift = [block](int low, int size, int canvas_size) {
    const auto slack = canvas_size - size;
    const auto target = std::clamp(low, std::min(0, slack), std::max(0, slack));
    const auto shift = target - low;
    // Round away from zero: undershooting would leave the far edge clipped.
    return shift >= 0 ? (shift + block - 1) / block * block : -((-shift + block - 1) / block * block);
  };
  return QPoint(axis_shift(effect_union.x(), effect_union.width(), canvas_rect.width()),
                axis_shift(effect_union.y(), effect_union.height(), canvas_rect.height()));
}

// Bounds overrides that render the moving set translated by `shift`. `source`
// is the document the snapshot renders from: the real one, or the
// preview-scaled copy at `level`, whose layers shift by the scaled amount.
// The proxy snapshot's artboards that hold moving layers become plain groups (no paper,
// no clip); paint clips the blit to the artboard the content lands in.
void clear_artboards_for_proxy(Document& document, const std::vector<LayerId>& artboard_ids) {
  for (auto& layer : document.layers()) {
    if (std::find(artboard_ids.begin(), artboard_ids.end(), layer.id()) != artboard_ids.end()) {
      layer.clear_artboard();
    }
  }
}

std::vector<std::pair<LayerId, Rect>> move_proxy_shifted_bounds(const Document& source,
                                                                const std::vector<LayerId>& moving_ids, QPoint shift,
                                                                int level) {
  const int block = 1 << std::max(0, level);
  std::vector<std::pair<LayerId, Rect>> bounds;
  bounds.reserve(moving_ids.size());
  for (const auto id : moving_ids) {
    if (const auto* layer = source.find_layer(id)) {
      auto shifted = layer->bounds();
      shifted.x += shift.x() / block;
      shifted.y += shift.y() / block;
      bounds.emplace_back(id, shifted);
    }
  }
  return bounds;
}

// Whether a mask of the layer follows a move of the layer (translate_moved_layer_metadata).
bool layer_has_travelling_mask(const Layer& layer) {
  if (const auto* vector_mask = layer.vector_mask(); vector_mask != nullptr && !vector_mask->unlinked) {
    return true;
  }
  if (!layer_mask_linked(layer)) {
    return false;
  }
  const auto& blocks = layer.unknown_psd_blocks();
  return layer.mask().has_value() || std::any_of(blocks.begin(), blocks.end(), [](const UnknownPsdBlock& block) {
           return block.key == "vmsk" || block.key == "vsms";  // vector data kept as bytes
         });
}

int mask_feather_reach(double feather) {
  if (!(feather > 0.05)) {
    return 0;
  }
  const auto radii = mask_feather_box_radii(feather);
  return radii[0] + radii[1] + radii[2] + 1;
}

// Where a raster mask differs from the value it has outside its stored rect. One scan of
// the mask at the press; 16 and 32-bit masks answer with the stored rect.
Rect raster_mask_reach(const LayerMask& mask) {
  const auto& pixels = mask.pixels;
  if (pixels.format() != PixelFormat::gray8() || pixels.empty()) {
    return mask.bounds;
  }
  const auto width = std::min(mask.bounds.width, pixels.width());
  const auto height = std::min(mask.bounds.height, pixels.height());
  std::int32_t left = width;
  std::int32_t right = -1;
  std::int32_t top = height;
  std::int32_t bottom = -1;
  const auto differs = [&mask](std::uint8_t value) { return value != mask.default_color; };
  for (std::int32_t y = 0; y < height; ++y) {
    const auto* row = pixels.pixel(0, y);
    const auto* end = row + width;
    const auto* first = std::find_if(row, end, differs);
    if (first == end) {
      continue;
    }
    top = std::min(top, y);
    bottom = y;
    left = std::min(left, static_cast<std::int32_t>(first - row));
    for (auto x = width - 1; x > right; --x) {
      if (differs(row[x])) {
        right = x;
        break;
      }
    }
  }
  if (bottom < 0) {
    return {};
  }
  return Rect{mask.bounds.x + left, mask.bounds.y + top, right - left + 1, bottom - top + 1};
}

// Where the layer's enabled travelling masks change what is under them when they move.
Rect travelling_mask_reach(const Layer& layer) {
  Rect reach;
  const auto add = [&reach](Rect rect, double feather) {
    if (!rect.empty()) {
      reach = unite_rect(reach, outset_rect(rect, mask_feather_reach(feather)));
    }
  };
  if (const auto& mask = layer.mask(); mask.has_value() && !mask->disabled && layer_mask_linked(layer)) {
    add(raster_mask_reach(*mask), mask->feather);
  }
  if (const auto* mask = layer.vector_mask(); mask != nullptr && !mask->disabled && !mask->unlinked) {
    if (const auto bounds = mask->path.bounds(); bounds.has_value()) {
      const auto left = static_cast<std::int32_t>(std::floor(bounds->left)) - 1;
      const auto top = static_cast<std::int32_t>(std::floor(bounds->top)) - 1;
      add(Rect{left, top, static_cast<std::int32_t>(std::ceil(bounds->right)) + 1 - left,
               static_cast<std::int32_t>(std::ceil(bounds->bottom)) + 1 - top},
          mask->feather);
    }
  }
  return reach;
}

// The part of a folder's picture that a move of `moving` leaves in place, padded by the
// effects of the folders inside it. An adjustment layer reaches the whole canvas.
Rect still_content_bounds(const Layer& layer, const std::unordered_set<LayerId>& moving, Rect canvas) {
  if (!layer.visible() || layer.opacity() <= 0.0F) {
    return {};
  }
  if (layer.kind() == LayerKind::Adjustment) {
    return canvas;
  }
  if (layer.kind() != LayerKind::Group) {
    return moving.contains(layer.id()) ? Rect{} : layer_render_bounds(layer);
  }
  Rect bounds;
  for (const auto& child : layer.children()) {
    if (const auto still = still_content_bounds(child, moving, canvas); !still.empty()) {
      bounds = unite_rect(bounds, still);
    }
  }
  const auto padding = group_style_renders(layer) ? layer_style_effect_padding(layer.layer_style()) : 0;
  return bounds.empty() || padding <= 0 ? bounds : outset_rect(bounds, padding);
}

// Nesting depth of the running event loops. Qt's single-threaded wasm build declares
// QThread::loopLevel() but never defines it (the Safari variant fails to link), so it reads
// the same counter from the thread data; every wasm build links Qt6::CorePrivate.
int current_event_loop_level() {
#if defined(Q_OS_WASM) && !defined(__EMSCRIPTEN_PTHREADS__)
  return QThreadData::current()->loopLevel;
#else
  return QThread::currentThread()->loopLevel();
#endif
}

}  // namespace

bool CanvasWidget::transform_session_owns_context_menu() const noexcept {
  return transforming_layer_ || warping_layer_ || path_transform_active_;
}

bool CanvasWidget::right_click_opens_brush_menu() const {
  return brush_context_rows_callback_ && tool_uses_brush_footprint_cursor(tool_) &&
         !transform_session_owns_context_menu();
}

void CanvasWidget::close_canvas_context_menu() {
  context_press_pos_.reset();
  if (canvas_context_menu_) {
    auto* menu = canvas_context_menu_.data();
    // Clear first: the move-layer entries key their staleness on this pointer. The hide
    // retires the menu; nothing here deletes it (see show_canvas_context_menu).
    canvas_context_menu_.clear();
    menu->close();
    retire_canvas_context_menu(menu);
  }
}

CanvasBrushPanel* CanvasWidget::brush_panel() const {
  return brush_panel_.data();
}

bool CanvasWidget::close_brush_panel() {
  if (brush_panel_ == nullptr) {
    return false;
  }
  // Clears brush_panel_ (its closed signal); the panel deletes itself.
  brush_panel_->close();
  return true;
}

void CanvasWidget::close_brush_panel_for_stroke() {
  if (brush_panel_ != nullptr && brush_panel_->closes_on_draw()) {
    close_brush_panel();
  }
}

void CanvasWidget::notify_brush_panel() {
  if (brush_panel_ != nullptr) {
    brush_panel_->schedule_brush_refresh();
  }
}

void CanvasWidget::retire_canvas_context_menu(QMenu* menu) {
  if (menu == nullptr) {
    return;
  }
  for (const auto& retired : retired_context_menus_) {
    if (retired.menu == menu) {
      return;
    }
  }
  retired_context_menus_.push_back(RetiredContextMenu{menu, current_event_loop_level()});
}

void CanvasWidget::reap_retired_context_menus() {
  // A retired menu whose pick opened a dialog can still be mid-dispatch while a nested
  // event loop runs above it. Below or at the loop level it hid in, that dispatch has
  // returned (a deeper loop would have to be running for it to be live), so deleting is
  // safe; anything deeper waits for the next reap or for QMenu::triggered.
  const auto level = current_event_loop_level();
  std::erase_if(retired_context_menus_, [level](const RetiredContextMenu& retired) {
    if (retired.menu.isNull()) {
      return true;
    }
    if (level <= retired.loop_level) {
      retired.menu->deleteLater();
      return true;
    }
    return false;
  });
}

// The canvas right-click menu (a right release within the drag distance of
// its press; canvas_widget_events.cpp). With a footprint painting tool it is a panel instead
// (CanvasBrushPanel): the host's brush settings rows lead (GitHub issue 734), and the sections
// below follow as its commands. One builder, these sections: the Move
// tool's layers-under-the-pointer entries, the Zoom tool's View zoom commands
// anywhere on the canvas, the host's selection commands
// (Remove Object, Fill, ...) when the click landed on the selection, or with a selection
// tool anywhere on the document (the entries that need a selection, Remove Object and
// Select Object included, are grayed without one), the
// host's shape commands (Shape Appearance, Free Transform, ...) when it landed
// on the active vector shape layer, or with the Move tool its layer commands
// (Free Transform) when it landed inside the Move outline of any other active
// leaf layer whose position is not locked, and the host's layer commands (Duplicate
// Layer, Convert to Smart Object or the Smart Objects submenu) with a selection tool on the
// document or the Move tool on the active layer. Path tools keep their own menu. A popup,
// not exec: the entries revalidate their target when picked, so a stale menu
// after a tool or document change is inert.
//
// Lifetime (September 2026 crash): the menu must outlive the dispatch of the click that
// picked an entry. Qt's window-level mouse handler keeps using the popup's window object
// after the entry's handler returns, and a handler that runs a modal dialog (Stroke
// Selection) nests an event loop inside that dispatch, so a deleteLater posted from
// inside it destroyed the menu under Qt's feet. Hiding therefore only retires the menu;
// QMenu::triggered, which fires after the handler returns and still inside the dispatch,
// posts the deferred delete Qt processes once that dispatch has unwound, and dismissed
// menus are reaped by the next menu at the same loop level.
bool CanvasWidget::show_canvas_context_menu(QPoint widget_point, QPoint global_position) {
  close_canvas_context_menu();
  close_brush_panel();
  reap_retired_context_menus();
  if (document_ == nullptr || pointer_gesture_active()) {
    return false;
  }
  const bool transform_session = transform_session_owns_context_menu();
  if (transform_session && !transform_session_context_actions_callback_) {
    return false;
  }
  // A right-click on a gradient stop handle (GitHub issue 663 follow-up): its own menu. Ahead
  // of the path tools' menu, since the handles can show under those tools too (GitHub issue 694).
  if (!transform_session && gradient_handles_enabled() &&
      show_gradient_stop_context_menu(widget_point, global_position)) {
    return true;
  }
  if (!transform_session && path_edit_tool_active() &&
      show_path_context_menu(QPointF(widget_point), global_position)) {
    return true;
  }
  // A footprint painting tool leads with its brush settings (GitHub issue 734), in a panel that
  // can stay open while the user paints; the sections below still follow (the selection's commands
  // on a selection). A transform session has its own commands only (desk card
  // reset-rotation-skew).
  CanvasBrushPanel* panel = nullptr;
  if (right_click_opens_brush_menu()) {
    panel = new CanvasBrushPanel(*this);
    brush_context_rows_callback_(*panel, tool_);
    if (!panel->has_rows()) {
      delete std::exchange(panel, nullptr);
    }
  }
  // The panel's menu is never shown: it holds the commands the panel lists as rows.
  auto* menu = new QMenu(panel != nullptr ? static_cast<QWidget*>(panel) : this);
  if (panel == nullptr) {
    menu->setObjectName(QStringLiteral("canvasContextMenu"));
    canvas_context_menu_ = menu;
    connect(menu, &QMenu::aboutToHide, this, [this, menu] { retire_canvas_context_menu(menu); });
    connect(menu, &QMenu::triggered, this, [this, menu](QAction*) {
      std::erase_if(retired_context_menus_,
                    [menu](const RetiredContextMenu& retired) { return retired.menu == menu; });
      menu->deleteLater();
    });
  }
  const auto document_point = document_position(widget_point);
  // The host's QActions, so hotkeys and enable state stay in step; nullptr is
  // a separator. A section with no real action adds nothing, and an action an
  // earlier section already holds (Free Transform in the selection and layer
  // sections) is listed once.
  const auto append_section = [menu](QList<QAction*> actions) {
    const auto existing = menu->actions();
    actions.removeIf([&existing](QAction* action) { return action != nullptr && existing.contains(action); });
    bool any_action = false;
    for (auto* action : actions) {
      any_action = any_action || action != nullptr;
    }
    if (!any_action) {
      return;
    }
    if (!menu->isEmpty()) {
      menu->addSeparator();
    }
    for (auto* action : actions) {
      if (action == nullptr) {
        menu->addSeparator();
      } else {
        menu->addAction(action);
      }
    }
  };
  if (transform_session) {
    // An open transform session (GitHub issue 323): its own commands only. The menu
    // neither applies nor cancels the session; its entries do.
    append_section(transform_session_context_actions_callback_());
    if (menu->isEmpty()) {
      canvas_context_menu_.clear();
      menu->deleteLater();
      return false;
    }
    menu->popup(global_position);
    return true;
  }
  // The Zoom tool's section comes first, anywhere on the canvas (GitHub issue 300); the
  // Hand tool offers the same view commands (GitHub issue 323).
  if ((tool_ == CanvasTool::Zoom || tool_ == CanvasTool::Pan) && zoom_tool_context_actions_callback_) {
    append_section(zoom_tool_context_actions_callback_());
  }
  // The Crop tool's session: Apply, Cancel and the ratio presets (GitHub issue 323).
  if (tool_ == CanvasTool::Crop && crop_session_active() && crop_context_actions_callback_) {
    append_section(crop_context_actions_callback_());
  }
  const bool inside_selection = has_selection() && selection_alpha_at(document_point) != 0U;
  const bool selection_tool_on_document =
      !uses_patch_drag(tool_) && selection_tool_index(tool_) >= 0 && document_contains(document_point);
  // With a selection tool the selection's commands are the same list wherever the click
  // landed on the document: on the selection, beside it, or without one (desk card local-101,
  // Seth's decision; it replaced issue 105's rule that Remove Object and Select Object show
  // only inside the marching ants). They act on the selection, never on the click point, and
  // the entries that need a selection are grayed below rather than left out.
  if ((inside_selection || selection_tool_on_document) && selection_context_actions_callback_) {
    append_section(selection_context_actions_callback_());
  }
  if (!inside_selection && selection_tool_on_document && selection_tool_context_actions_callback_) {
    // Hidden actions (a build without automatic selection) are skipped.
    QList<QAction*> visible;
    for (auto* action : selection_tool_context_actions_callback_()) {
      if (action != nullptr && action->isVisible()) {
        visible.push_back(action);
      }
    }
    append_section(visible);
  }
  if (!edit_locked_) {
    const auto& document = std::as_const(*document_);
    const auto active_id = document.active_layer_id();
    const auto* active = active_id.has_value() ? document.find_layer(*active_id) : nullptr;
    const bool is_shape = active != nullptr && layer_is_vector_shape(*active);
    // The layer commands (Duplicate Layer, Convert to Smart Object or the Smart Objects
    // submenu; desk card local-101) close the layer part: with a selection tool anywhere on
    // the document, with the Move tool where it offers the active layer's own commands.
    bool layer_commands = active != nullptr && selection_tool_on_document;
    if (is_shape && shape_context_actions_callback_ &&
        active->bounds().contains(document_point.x(), document_point.y())) {
      append_section(shape_context_actions_callback_());
      layer_commands = layer_commands || tool_ == CanvasTool::Move;
    } else if (!is_shape && active != nullptr && tool_ == CanvasTool::Move &&
               active->kind() != LayerKind::Group && move_layer_rect_contains_document_point(*active, document_point)) {
      // A position-locked layer would refuse Free Transform, so only its layer commands show.
      if (layer_context_actions_callback_ && !layer_effectively_locks_position(*active)) {
        append_section(layer_context_actions_callback_());
      }
      layer_commands = true;
    }
    if (layer_commands && layer_commands_context_actions_callback_) {
      append_section(layer_commands_context_actions_callback_());
    }
  }
  // The Move tool's layers under the pointer close the canvas sections, after the layer's own
  // commands (Seth on GitHub #842: command groups first, then Select All Layers Here and the names).
  add_move_layer_menu_entries(*menu, widget_point);
  // A click on the pasteboard (outside the document) offers its color, as in
  // Photoshop; the menu's other sections all need the document under the pointer.
  if (!document_contains(document_point)) {
    if (!menu->isEmpty()) {
      menu->addSeparator();
    }
    add_backdrop_color_menu_entries(*menu);
  }
  // Exit Full Screen, last and anywhere, while a full-screen mode hides the menus.
  if (screen_mode_context_actions_callback_) {
    append_section(screen_mode_context_actions_callback_());
  }
  // The host's selection commands keep their own enabled state whatever the selection (a
  // hotkey must never be left disabled by a stale check), so the ones that would do nothing
  // are grayed here for as long as the menu shows (desk card local-101).
  const auto idle = [](const CanvasWidget& canvas, const QAction& action) {
    return (!canvas.has_selection() && action.property(kActionNeedsSelectionProperty).toBool()) ||
           (canvas.last_cleared_selection_.isEmpty() && action.property(kActionNeedsReselectProperty).toBool());
  };
  if (panel != nullptr) {
    // Its rows gray themselves, and again whenever the selection changes: the shared actions
    // stay as they are, since their hotkeys work while the panel is open.
    const QPointer<CanvasWidget> canvas(this);
    panel->set_commands(*menu, [canvas, idle](const QAction& action) {
      return canvas != nullptr && !idle(*canvas, action);
    });
    connect(panel, &CanvasBrushPanel::right_clicked, this, [this, panel](bool pen_button) {
      // A pen's side button does what Preferences says, on the canvas; it is a right-click only
      // with pen input off, as there (mousePressEvent).
      if (brush_panel_ == panel && !(pen_button && pen_input_settings_.enabled)) {
        close_brush_panel();
      }
    });
    connect(panel, &CanvasBrushPanel::closed, this, [this, panel] {
      if (brush_panel_ == panel) {
        brush_panel_.clear();
      }
    });
    brush_panel_ = panel;
    panel->open_at(global_position);
    return true;
  }
  if (menu->isEmpty()) {
    canvas_context_menu_.clear();
    menu->deleteLater();
    return false;
  }
  MenuActionGate* gate = nullptr;
  for (auto* action : menu->actions()) {
    if (idle(*this, *action) && action->isEnabled()) {
      if (gate == nullptr) {
        gate = new MenuActionGate(menu);
      }
      gate->gray(action);
    }
  }
  menu->popup(global_position);
  return true;
}

// Photoshop's pasteboard presets. These are user-selectable data like the grid and
// guide colors, not chrome, so they sit outside the theme palette on purpose
// (docs/ui-conventions.md, "Some colors deliberately do not follow the scheme").
void CanvasWidget::add_backdrop_color_menu_entries(QMenu& menu) {
  const auto current = backdrop_color_override_;
  const auto request = [this](std::optional<QColor> color) {
    if (backdrop_color_change_requested_callback_) {
      backdrop_color_change_requested_callback_(color);
    } else {
      set_backdrop_color_override(color);
    }
  };
  bool preset_checked = false;
  const auto add_entry = [&](const QString& label, const QString& object_name, std::optional<QColor> color) {
    auto* action = menu.addAction(label);
    action->setObjectName(object_name);
    action->setCheckable(true);
    action->setChecked(current == color);
    preset_checked = preset_checked || action->isChecked();
    connect(action, &QAction::triggered, this, [request, color] { request(color); });
  };
  add_entry(tr("Default"), QStringLiteral("canvasBackdropDefaultAction"), std::nullopt);
  add_entry(tr("Black"), QStringLiteral("canvasBackdropBlackAction"), QColor(0, 0, 0));
  add_entry(tr("Dark Gray"), QStringLiteral("canvasBackdropDarkGrayAction"), QColor(0x35, 0x35, 0x35));
  add_entry(tr("Medium Gray"), QStringLiteral("canvasBackdropMediumGrayAction"), QColor(0x80, 0x80, 0x80));
  add_entry(tr("Light Gray"), QStringLiteral("canvasBackdropLightGrayAction"), QColor(0xc0, 0xc0, 0xc0));
  add_entry(tr("White"), QStringLiteral("canvasBackdropWhiteAction"), QColor(255, 255, 255));
  menu.addSeparator();
  auto* custom = menu.addAction(tr("Select Custom Color..."));
  custom->setObjectName(QStringLiteral("canvasBackdropCustomAction"));
  custom->setCheckable(true);
  custom->setChecked(current.has_value() && !preset_checked);
  connect(custom, &QAction::triggered, this, [this] {
    if (custom_backdrop_color_requested_callback_) {
      custom_backdrop_color_requested_callback_();
    }
  });
}

bool CanvasWidget::add_move_layer_menu_entries(QMenu& menu, QPoint widget_point) {
  if (document_ == nullptr || tool_ != CanvasTool::Move || edit_locked_ || pointer_gesture_active() ||
      transforming_layer_ || warping_layer_ || path_transform_active_) {
    return false;
  }
  // Off-canvas artwork lists too; the pasteboard is no different from the canvas
  // for picking.
  const auto point = document_position(widget_point);

  // Walk the whole stack once, including occluded leaves and collapsed folders.
  // Locks prevent moving a layer, but must not prevent explicitly selecting it.
  // A clipped layer lists only where its clipping base shows it (GitHub issue 782).
  std::vector<std::pair<LayerId, QString>> matches;
  const auto collect = [&](const auto& self, const std::vector<Layer>& layers, const QString& prefix) -> void {
    MoveClipRunCoverage clip_runs(layers, point, true);
    for (auto index = layers.size(); index-- > 0U;) {
      const auto& layer = layers[index];
      if (!layer.visible() || layer.opacity() <= 0.0F) {
        continue;
      }
      const auto name = prefix + QString::fromStdString(layer.name());
      if (layer.kind() == LayerKind::Group) {
        if (layer_mask_alpha_at(layer, point.x(), point.y()) >= 8.0F / 255.0F) {
          self(self, layer.children(), name + QStringLiteral(" / "));
        }
      } else if ((layer_is_text(layer) ? layer.bounds().contains(point.x(), point.y())
                                      : pixel_layer_contains_document_point(layer, point, true)) &&
                 clip_runs.layer_shows(index)) {
        matches.emplace_back(layer.id(), name);
      }
    }
  };
  collect(collect, std::as_const(*document_).layers(), QString());
  if (matches.empty()) {
    return false;
  }

  auto* menu_ptr = &menu;
  const auto select = [this, menu_ptr, source_document = document_](std::vector<LayerId> ids, LayerId active) {
    if (canvas_context_menu_ != menu_ptr || document_ != source_document || !isVisible() ||
        tool_ != CanvasTool::Move || edit_locked_ || pointer_gesture_active() ||
        transforming_layer_ || warping_layer_ || path_transform_active_) {
      return;
    }
    // The document can change while a popup is open. Validate the leaf IDs in
    // one tree walk so Select All does not search the document for every hit.
    const auto& document = std::as_const(*document_);
    if (root_drop_layer_ids(document.layers(), ids).size() != ids.size()) {
      return;
    }
    request_layer_selection(std::move(ids), active);
  };
  // A separator from the sections above, then Select All Layers Here (two or more hits) and
  // the names, top to bottom (GitHub #842).
  if (!menu.isEmpty()) {
    menu.addSeparator();
  }
  std::vector<LayerId> ids;
  ids.reserve(matches.size());
  for (const auto& match : matches) {
    ids.push_back(match.first);
  }
  if (ids.size() > 1U) {
    auto* action = menu.addAction(tr("Select All Layers Here"));
    action->setObjectName(QStringLiteral("moveMenuSelectAllLayersAction"));
    connect(action, &QAction::triggered, menu_ptr, [select, ids] { select(ids, ids.front()); });
  }
  QSet<LayerId> selected(selected_layer_ids_.begin(), selected_layer_ids_.end());
  if (selected.isEmpty() && document_->active_layer_id().has_value()) {
    selected.insert(*document_->active_layer_id());
  }
  for (const auto& [id, name] : matches) {
    auto label = name;
    label.replace(QStringLiteral("&"), QStringLiteral("&&"));
    auto* action = menu.addAction(label);
    action->setData(QVariant::fromValue<qulonglong>(id));
    action->setCheckable(true);
    action->setChecked(selected.contains(id));
    connect(action, &QAction::triggered, menu_ptr, [select, id] { select({id}, id); });
  }
  return true;
}

const Layer* CanvasWidget::auto_select_target_layer(const Layer* leaf, bool favor_selected) const {
  if (leaf == nullptr || document_ == nullptr) {
    return leaf;
  }
  const auto& layers = std::as_const(*document_).layers();
  // A layer the user picked in the Layers panel moves on its own (GitHub issue
  // 703, a deliberate difference from Photoshop): the outermost selected layer
  // between the group and the leaf wins, so a selected group still beats its
  // selected child. With nothing selected the active layer counts, as it does
  // for the hover outline's transform-box check.
  const auto is_selected = [&](LayerId id) {
    if (!favor_selected) {
      return false;
    }
    if (!selected_layer_ids_.empty()) {
      return std::find(selected_layer_ids_.begin(), selected_layer_ids_.end(), id) != selected_layer_ids_.end();
    }
    const auto active = std::as_const(*document_).active_layer_id();
    return active.has_value() && *active == id;
  };
  // The same for a clipping set, with Layer or Group (GitHub issue 782): a
  // clipped layer covers its base wherever it shows, so a press on it grabs the
  // base when the base is selected and the clipped layer is not. The clipped
  // layers stay put and show through the base where it lands. A base that
  // cannot move keeps the pick on the clipped layer.
  if (favor_selected && leaf->clipped() && leaf->kind() != LayerKind::Group && !is_selected(leaf->id())) {
    if (const auto location = find_layer_location(layers, leaf->id()); location.has_value()) {
      const auto* base = effective_clip_base(*location->siblings, location->index);
      if (base != nullptr && is_selected(base->id())) {
        std::vector<LayerId> movable;
        collect_movable_leaf_ids(*base, kLayerLockNone, movable);
        if (!movable.empty()) {
          leaf = base;
        }
      }
    }
  }
  if (auto_select_target_ != MoveAutoSelectTarget::Group) {
    return leaf;
  }
  std::vector<LayerId> ancestors;  // innermost first
  if (!collect_layer_ancestor_groups(layers, leaf->id(), ancestors)) {
    return leaf;
  }
  // The outermost group, skipping an artboard: an artboard is a canvas, not a
  // group the user built, so its own children are the top level there.
  const Layer* outermost = nullptr;
  for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
    const auto* group = find_layer_in_tree(layers, *it);
    if (group == nullptr) {
      return leaf;
    }
    if (group->artboard().has_value()) {
      continue;
    }
    if (outermost == nullptr) {
      outermost = group;
    }
    if (is_selected(group->id())) {
      return group;
    }
  }
  if (outermost == nullptr || is_selected(leaf->id())) {
    return leaf;
  }
  return outermost;
}

std::optional<QRect> CanvasWidget::move_target_outline_bounds(const Layer& layer) const {
  if (layer.kind() != LayerKind::Group) {
    const auto bounds = move_layer_outline_bounds(layer);
    if (!bounds.has_value()) {
      return std::nullopt;
    }
    return QRect(bounds->x, bounds->y, bounds->width, bounds->height);
  }
  QRect united;
  const auto unite = [&](const auto& self, const std::vector<Layer>& children) -> void {
    for (const auto& child : children) {
      if (!child.visible() || child.opacity() <= 0.0F) {
        continue;
      }
      if (child.kind() == LayerKind::Group) {
        self(self, child.children());
      } else if (const auto bounds = move_layer_outline_bounds(child); bounds.has_value()) {
        united = united.united(QRect(bounds->x, bounds->y, bounds->width, bounds->height));
      }
    }
  };
  unite(unite, layer.children());
  if (united.isEmpty()) {
    return std::nullopt;
  }
  return united;
}

std::vector<CanvasWidget::MoveSelectionCandidate> CanvasWidget::collect_move_selection_candidates() const {
  std::vector<MoveSelectionCandidate> candidates;
  if (document_ == nullptr) {
    return candidates;
  }
  const bool group_targets = auto_select_target_ == MoveAutoSelectTarget::Group;
  // Visible, unlocked leaves by their Move rect, top of the stack first; under
  // Group a leaf selects its outermost non-artboard group (auto_select_target_layer).
  const auto collect = [&](const auto& self, const std::vector<Layer>& layers, LayerLockFlags ancestor_flags,
                           std::optional<LayerId> group_target) -> void {
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
      const auto& layer = *it;
      const auto flags = ancestor_flags | patchy::layer_lock_flags(layer);
      if (!layer.visible() || layer.opacity() <= 0.0F || (flags & kLayerLockPosition) != kLayerLockNone) {
        continue;
      }
      if (layer.kind() == LayerKind::Group) {
        auto target = group_target;
        if (group_targets && !target.has_value() && !layer.artboard().has_value()) {
          target = layer.id();
        }
        self(self, layer.children(), flags, target);
      } else if (const auto bounds = move_layer_outline_bounds(layer); bounds.has_value()) {
        candidates.push_back(MoveSelectionCandidate{group_target.value_or(layer.id()),
                                                    QRectF(bounds->x, bounds->y, bounds->width, bounds->height)});
      }
    }
  };
  collect(collect, std::as_const(*document_).layers(), kLayerLockNone, std::nullopt);
  return candidates;
}

std::vector<LayerId> CanvasWidget::move_selection_matches(const std::vector<MoveSelectionCandidate>& candidates,
                                                          const QRectF& box) {
  std::vector<LayerId> matches;
  QSet<LayerId> seen;
  for (const auto& candidate : candidates) {
    if (box.intersects(candidate.bounds) && !seen.contains(candidate.target)) {
      seen.insert(candidate.target);
      matches.push_back(candidate.target);
    }
  }
  return matches;
}

QRectF CanvasWidget::move_layer_selection_box(QPointF anchor_document, QPointF current_document) const {
  if (document_ == nullptr) {
    return {};
  }
  return QRectF(anchor_document, current_document).normalized()
      .intersected(QRectF(0, 0, document_->width(), document_->height()));
}

std::vector<LayerId> CanvasWidget::move_layer_selection_preview_ids() const {
  if (!move_layer_selection_gesture_ || !move_layer_selection_gesture_->dragging_rectangle) {
    return {};
  }
  return move_layer_selection_gesture_->preview_ids;
}

void CanvasWidget::update_move_layer_selection_preview() {
  if (!move_layer_selection_gesture_ || !move_layer_selection_gesture_->dragging_rectangle) {
    return;
  }
  auto& gesture = *move_layer_selection_gesture_;
  if (!gesture.candidates_collected) {
    // Once per rectangle: Move rects come from the pixel_revision-keyed bounds
    // cache, so pointer moves below are rect tests only (docs/performance.md).
    gesture.candidates_collected = true;
    gesture.candidates = collect_move_selection_candidates();
    for (const auto& candidate : gesture.candidates) {
      auto& outline = gesture.target_outlines[candidate.target];
      outline = outline.united(candidate.bounds.toAlignedRect());
    }
  }
  const auto box = move_layer_selection_box(gesture.anchor_document, gesture.current_document);
  auto next = box.isEmpty() ? std::vector<LayerId>{} : move_selection_matches(gesture.candidates, box);
  if (next == gesture.preview_ids) {
    return;
  }
  // Repaint only the outlines that appear or disappear.
  const QSet<LayerId> before(gesture.preview_ids.begin(), gesture.preview_ids.end());
  const QSet<LayerId> after(next.begin(), next.end());
  QRegion dirty;
  const auto add_outline = [&](LayerId id) {
    if (const auto found = gesture.target_outlines.find(id); found != gesture.target_outlines.end()) {
      dirty += widget_rect_for_document_rect(found->second);
    }
  };
  for (const auto id : gesture.preview_ids) {
    if (!after.contains(id)) {
      add_outline(id);
    }
  }
  for (const auto id : next) {
    if (!before.contains(id)) {
      add_outline(id);
    }
  }
  gesture.preview_ids = std::move(next);
  if (!dirty.isEmpty()) {
    update(dirty);
  }
}

void CanvasWidget::begin_move_layer_selection(QMouseEvent* event, const Layer* clicked_layer,
                                             bool rectangle_allowed) {
  event->accept();
  if (document_ == nullptr || event->button() != Qt::LeftButton) {
    return;
  }
  MoveLayerSelectionGesture gesture;
  gesture.press_widget = event->pos();
  gesture.anchor_document = document_position_f(event->position());
  gesture.current_document = gesture.anchor_document;
  gesture.selected_ids = selected_layer_ids_;
  gesture.active_id = document_->active_layer_id();
  if (gesture.selected_ids.empty() && gesture.active_id.has_value()) {
    gesture.selected_ids.push_back(*gesture.active_id);
  }
  if (clicked_layer != nullptr) {
    gesture.clicked_id = clicked_layer->id();
  }
  gesture.rectangle_allowed = rectangle_allowed;
  gesture.additive = event->modifiers().testFlag(Qt::ShiftModifier);
  if (event->modifiers().testFlag(Qt::AltModifier) && move_duplicate_requested_callback_) {
    // Shift+Alt-drag duplicates the enlarged selection (GitHub issue 69).
    gesture.duplicate_roots = gesture.selected_ids;
    if (gesture.clicked_id.has_value() && std::find(gesture.duplicate_roots.begin(), gesture.duplicate_roots.end(),
                                                    *gesture.clicked_id) == gesture.duplicate_roots.end()) {
      gesture.duplicate_roots.push_back(*gesture.clicked_id);
    }
  }
  move_layer_selection_gesture_ = std::move(gesture);
  clear_move_hover_outline();
}

QRect CanvasWidget::move_layer_selection_widget_rect() const {
  if (!move_layer_selection_gesture_ || !move_layer_selection_gesture_->dragging_rectangle) {
    return {};
  }
  const auto& gesture = *move_layer_selection_gesture_;
  return QRectF(widget_position_f(gesture.anchor_document), widget_position_f(gesture.current_document))
      .normalized().toAlignedRect().adjusted(-2, -2, 2, 2);
}

bool CanvasWidget::update_move_layer_selection(QMouseEvent* event) {
  if (!move_layer_selection_gesture_) {
    return false;
  }
  auto& gesture = *move_layer_selection_gesture_;
  if (!gesture.dragging_rectangle &&
      (event->pos() - gesture.press_widget).manhattanLength() < QApplication::startDragDistance()) {
    return true;
  }
  if (gesture.rectangle_allowed) {
    const auto old_rect = move_layer_selection_widget_rect();
    gesture.dragging_rectangle = true;
    gesture.current_document = document_position_f(event->position());
    // The rectangle and the outlines of the layers it would select repaint;
    // the panel round-trip happens once, on release.
    update(old_rect.united(move_layer_selection_widget_rect()));
    update_move_layer_selection_preview();
    return true;
  }

  // Shift-drag adds an unselected target; a plain drag keeps the selected set.
  // Once promoted to a move, later Ctrl changes cannot turn it into a box.
  auto pending = std::move(*move_layer_selection_gesture_);
  move_layer_selection_gesture_.reset();
  if (pending.additive && pending.clicked_id.has_value() &&
      std::find(pending.selected_ids.begin(), pending.selected_ids.end(), *pending.clicked_id) ==
          pending.selected_ids.end()) {
    pending.selected_ids.push_back(*pending.clicked_id);
    request_layer_selection(std::move(pending.selected_ids), *pending.clicked_id);
  }
  std::vector<LayerId> mask_ids;
  const auto ids = movable_layer_ids(&mask_ids);
  if (ids.empty()) {
    return true;
  }
  begin_move_drag(ids, document_position(pending.press_widget), pending.press_widget,
                  std::move(pending.duplicate_roots), mask_ids);
  return false;
}

void CanvasWidget::finish_move_layer_selection(QMouseEvent* event) {
  auto gesture = std::move(*move_layer_selection_gesture_);
  move_layer_selection_gesture_.reset();
  update();
  if (document_ == nullptr) {
    return;
  }
  const auto rectangle = gesture.rectangle_allowed &&
      (gesture.dragging_rectangle ||
       (event->pos() - gesture.press_widget).manhattanLength() >= QApplication::startDragDistance());
  auto ids = gesture.selected_ids;
  auto active = gesture.active_id;
  if (rectangle) {
    const auto box = move_layer_selection_box(gesture.anchor_document, document_position_f(event->position()));
    if (box.isEmpty()) {
      // A rectangle drawn entirely on the pasteboard keeps the selection:
      // matching is clipped to the document, so the box may well enclose
      // off-canvas artwork this pass cannot see. Only in-document empty
      // rectangles and empty clicks deselect (below).
      return;
    }
    // The same rule the drag previews (update_move_layer_selection_preview).
    const auto matches = move_selection_matches(collect_move_selection_candidates(), box);
    if (matches.empty()) {
      if (!gesture.additive) {
        request_layer_deselection();
      }
      return;
    }
    if (!gesture.additive) {
      ids = matches;
    } else {
      QSet<LayerId> selected(ids.begin(), ids.end());
      for (const auto id : matches) {
        if (!selected.contains(id)) {
          ids.push_back(id);
          selected.insert(id);
        }
      }
    }
    if (!active.has_value() || std::find(ids.begin(), ids.end(), *active) == ids.end()) {
      active = matches.front();
    }
  } else if (gesture.clicked_id.has_value() && !gesture.additive) {
    // A plain click on a selected member, or a Ctrl/Cmd+click on any layer
    // (GitHub issue 73, Photoshop's rule): select just that layer. Shift (and
    // Ctrl+Shift) is the additive toggle below.
    ids = {*gesture.clicked_id};
    active = gesture.clicked_id;
  } else if (gesture.clicked_id.has_value()) {
    const auto found = std::find(ids.begin(), ids.end(), *gesture.clicked_id);
    if (found == ids.end()) {
      ids.push_back(*gesture.clicked_id);
      active = gesture.clicked_id;
    } else {
      if (ids.size() <= 1U) {
        return;
      }
      ids.erase(found);
      if (!active.has_value() || std::find(ids.begin(), ids.end(), *active) == ids.end()) {
        active = ids.front();
      }
    }
  } else {
    // A plain click on empty space (inside the document or on the pasteboard)
    // that never became a rectangle: deselect every layer. Shift keeps it.
    if (!gesture.additive) {
      request_layer_deselection();
    }
    return;
  }
  request_layer_selection(std::move(ids), *active);
}

void CanvasWidget::cancel_move_layer_selection() {
  if (!move_layer_selection_gesture_) {
    return;
  }
  QRegion dirty(move_layer_selection_widget_rect());
  for (const auto id : move_layer_selection_gesture_->preview_ids) {
    if (const auto found = move_layer_selection_gesture_->target_outlines.find(id);
        found != move_layer_selection_gesture_->target_outlines.end()) {
      dirty += widget_rect_for_document_rect(found->second);
    }
  }
  move_layer_selection_gesture_.reset();
  if (!dirty.isEmpty()) {
    update(dirty);
  }
}

void CanvasWidget::draw_move_layer_selection(QPainter& painter) const {
  if (!move_layer_selection_gesture_ || !move_layer_selection_gesture_->dragging_rectangle) {
    return;
  }
  const auto& gesture = *move_layer_selection_gesture_;
  painter.save();
  QPen pen(theme().canvas_layer_selection_border, 1.0);
  pen.setCosmetic(true);
  painter.setPen(pen);
  painter.setBrush(theme().canvas_layer_selection_fill);
  painter.drawRect(QRectF(widget_position_f(gesture.anchor_document),
                         widget_position_f(gesture.current_document)).normalized());
  painter.restore();
}

void CanvasWidget::begin_move_drag(const std::vector<LayerId>& layer_ids, QPoint document_point,
                                   QPoint widget_point, std::vector<LayerId> duplicate_roots,
                                   const std::vector<LayerId>& mask_ids) {
  auto sorted_press_ids = layer_ids;
  std::sort(sorted_press_ids.begin(), sorted_press_ids.end());
  // A worker still rendering the preview of this very selection (its last drag was released
  // first) keeps going: this drag shows its result, or retains it for the next.
  const bool adopting_worker = move_preview_adoption_.has_value() && move_preview_worker_serves(sorted_press_ids);
  if (!adopting_worker) {
    cancel_move_preview();
  }
  move_drag_pending_ = true;
  move_drag_duplicate_roots_ = std::move(duplicate_roots);
  move_drag_copy_run_token_ = 0;
  moving_layer_ = false;
  move_start_ = document_point;
  begin_axis_constrained_stroke(QPointF(move_start_));
  move_press_widget_position_ = widget_point;
  move_preview_delta_ = QPoint();
  moving_layers_.clear();
  moving_layers_use_outline_preview_ = false;
  move_external_change_during_drag_ = false;
  // Reuse the retained base/proxy when this press re-drags exactly the
  // retained selection at the composite level they were built at: the
  // commit translated the proxy rect and the base never contained the
  // moving set, so both are current.
  if (!retained_move_ids_.empty() && sorted_press_ids == retained_move_ids_ &&
      preview_composite_level_for_zoom(view_zoom()) == retained_move_composite_level_ && !move_base_cache_.isNull()) {
    // Counted only when the press becomes a real drag (the caches build
    // lazily at the first move, so a plain click skips nothing).
    move_press_reused_retained_caches_ = true;
    move_drag_uses_proxy_preview_ = false;
  } else if (adopting_worker) {
    // Nothing is retained yet (the worker has not landed), and clearing would cancel it.
    move_press_reused_retained_caches_ = false;
    move_drag_uses_proxy_preview_ = false;
  } else {
    move_press_reused_retained_caches_ = false;
    clear_retained_move_caches();
  }
  moving_layers_.reserve(layer_ids.size());
  // Selected groups were flattened to leaves above, so a style on the folder
  // itself is invisible to the per-leaf check: fold every styled ancestor's
  // expense and padding back into each leaf's entry.
  const auto ancestor_style_info = collect_ancestor_group_style_info(std::as_const(*document_).layers());
  for (const auto id : layer_ids) {
    auto* layer = document_->find_layer(id);
    if (layer != nullptr) {
      auto expensive_style = move_layer_has_expensive_style(*layer);
      int ancestor_effect_padding = 0;
      if (const auto found = ancestor_style_info.find(id); found != ancestor_style_info.end()) {
        expensive_style = expensive_style || found->second.styled;
        ancestor_effect_padding = found->second.effect_padding;
      }
      moving_layers_.push_back(MovingLayer{id, layer->bounds(), move_layer_outline_bounds(*layer), expensive_style,
                                           ancestor_effect_padding});
    }
  }
  moving_masks_ = moving_masks_for(mask_ids, layer_ids);
  moving_layers_pass_still_mask_ = moving_layers_pass_still_mask(mask_ids, layer_ids);
  // The slow-frame latch persists across drags of the same moving set at the
  // same composite level; a different set or level re-prices from a live
  // frame. (Must run after the moving_layers_ build: the key hashes it.)
  if (const auto latch_key = move_live_latch_key(); latch_key != move_live_latch_key_) {
    move_live_frame_slow_ = false;
    move_live_latch_key_ = latch_key;
  }
  move_preview_patches_.clear();
  move_preview_patches_delta_.reset();
  move_preview_patches_scale_level_ = 0;
  // What auto-nesting will re-parent (docs/artboards.md): the selection's roots that hold
  // a moving leaf. The preview re-nests a copy as the drag crosses artboards.
  move_nest_preview_moves_.clear();
  reset_move_preview_sources();
  move_nest_preview_document_level_ = -1;
  move_nest_preview_document_base_ = nullptr;
  move_nest_root_ids_.clear();
  if (document_has_artboards(std::as_const(*document_))) {
    auto selection = std::vector<LayerId>(selected_layer_ids_.begin(), selected_layer_ids_.end());
    if (selection.empty()) {
      if (const auto active = std::as_const(*document_).active_layer_id(); active.has_value()) {
        selection.push_back(*active);
      }
    }
    move_nest_root_ids_ = artboard_nest_roots(std::as_const(*document_), selection, layer_ids);
  }
}

void CanvasWidget::collect_movable_leaf_ids(const Layer& root, LayerLockFlags ancestor_flags,
                                           std::vector<LayerId>& ids) const {
  const auto effective_flags = ancestor_flags | patchy::layer_lock_flags(root);
  if (root.kind() == LayerKind::Group) {
    for (const auto& child : root.children()) {
      collect_movable_leaf_ids(child, effective_flags, ids);
    }
    return;
  }
  if (std::find(ids.begin(), ids.end(), root.id()) != ids.end()) {
    return;
  }
  if (((effective_flags | patchy::layer_effective_lock_flags(document_->layers(), root.id())) &
       kLayerLockPosition) != kLayerLockNone) {
    return;
  }
  if (!layer_has_movable_pixels(root)) {
    return;
  }
  ids.push_back(root.id());
}

void CanvasWidget::collect_moving_mask_ids(const Layer& root, std::vector<LayerId>& mask_ids) const {
  if (document_ == nullptr || root.kind() != LayerKind::Group) {
    return;
  }
  const std::function<void(const Layer&, LayerLockFlags)> collect = [&](const Layer& layer, LayerLockFlags inherited) {
    const auto flags = inherited | patchy::layer_lock_flags(layer);
    if ((flags & kLayerLockPosition) != kLayerLockNone) {
      return;  // the lock covers everything inside too
    }
    // A layer with pixels either moves whole (collect_movable_leaf_ids) or is pinned with
    // its masks. An artboard's rect stays when only its layers move, so its mask does too.
    const bool mask_only = layer.kind() == LayerKind::Group
                               ? !layer_is_artboard(layer)
                               : layer.kind() == LayerKind::Adjustment ||
                                     (layer.pixels().empty() && !layer_is_smart_object(layer));
    if (mask_only && layer_has_travelling_mask(layer) &&
        std::find(mask_ids.begin(), mask_ids.end(), layer.id()) == mask_ids.end()) {
      mask_ids.push_back(layer.id());
    }
    for (const auto& child : layer.children()) {
      collect(child, flags);
    }
  };
  collect(root, patchy::layer_effective_lock_flags(std::as_const(*document_).layers(), root.id()));
}

std::vector<CanvasWidget::MovingMask> CanvasWidget::moving_masks_for(const std::vector<LayerId>& mask_ids,
                                                                     const std::vector<LayerId>& moving_ids) const {
  std::vector<MovingMask> masks;
  if (document_ == nullptr) {
    return masks;
  }
  const auto& document = std::as_const(*document_);
  for (const auto id : moving_ids) {
    const auto* layer = document.find_layer(id);
    const auto* vector_mask = layer != nullptr ? layer->vector_mask() : nullptr;
    if (vector_mask != nullptr && !vector_mask->unlinked && !vector_mask->disabled) {
      masks.push_back(MovingMask{id, true, {}, {}});
    }
  }
  if (mask_ids.empty()) {
    return masks;
  }
  const auto canvas = Rect::from_size(document.width(), document.height());
  const std::unordered_set<LayerId> moving(moving_ids.begin(), moving_ids.end());
  const std::function<void(const std::vector<Layer>&, int)> walk = [&](const std::vector<Layer>& layers, int inherited) {
    for (const auto& layer : layers) {
      const auto padding =
          inherited + (group_style_renders(layer) ? layer_style_effect_padding(layer.layer_style()) : 0);
      if (std::find(mask_ids.begin(), mask_ids.end(), layer.id()) != mask_ids.end()) {
        MovingMask mask{layer.id(), false, {}, {}};
        if (const auto still = still_content_bounds(layer, moving, canvas); !still.empty()) {
          if (const auto reach = travelling_mask_reach(layer); !reach.empty()) {
            mask.still_content = outset_rect(still, padding);
            mask.reach = outset_rect(reach, padding);
          }
        }
        masks.push_back(mask);
      }
      if (layer.kind() == LayerKind::Group) {
        walk(layer.children(), padding);
      }
    }
  };
  walk(document.layers(), 0);
  return masks;
}

QRegion CanvasWidget::moving_masks_dirty_region(const std::vector<MovingMask>& masks, QPoint old_delta,
                                                QPoint new_delta) const {
  QRegion region;
  for (const auto& mask : masks) {
    if (mask.still_content.empty()) {
      continue;
    }
    for (const auto delta : {old_delta, new_delta}) {
      auto reach = mask.reach;
      reach.x += delta.x();
      reach.y += delta.y();
      if (const auto dirty = intersect_rect(reach, mask.still_content); !dirty.empty()) {
        region += to_qrect(dirty);
      }
    }
  }
  return region;
}

bool CanvasWidget::moving_layers_pass_still_mask(const std::vector<LayerId>& mask_ids,
                                                 const std::vector<LayerId>& moving_ids) const {
  if (document_ == nullptr) {
    return false;
  }
  const std::unordered_set<LayerId> moving(moving_ids.begin(), moving_ids.end());
  const std::unordered_set<LayerId> carried(mask_ids.begin(), mask_ids.end());
  const std::function<bool(const std::vector<Layer>&, bool)> passes = [&](const std::vector<Layer>& layers,
                                                                          bool under_still_mask) {
    for (const auto& layer : layers) {
      const bool moves = moving.contains(layer.id());
      const bool travels = moves || carried.contains(layer.id());
      const auto* vector_mask = layer.vector_mask();
      const bool still = under_still_mask ||
                         (layer.mask().has_value() && !layer.mask()->disabled &&
                          !(travels && layer_mask_linked(layer))) ||
                         (vector_mask != nullptr && !vector_mask->disabled && !(travels && !vector_mask->unlinked));
      if ((moves && still) || passes(layer.children(), still)) {
        return true;
      }
    }
    return false;
  };
  return passes(std::as_const(*document_).layers(), false);
}

void CanvasWidget::place_moving_masks(Document& target, const Document& real, const std::vector<MovingMask>& masks,
                                      int level, QPoint delta) {
  const auto canvas = Rect::from_size(real.width(), real.height());
  for (const auto& mask : masks) {
    const auto* source = real.find_layer(mask.id);
    auto* placed = target.find_layer(mask.id);
    if (source != nullptr && placed != nullptr) {
      place_moved_layer_masks(*placed, *source, level, delta.x(), delta.y(), canvas, !mask.pixels_move);
    }
  }
}

const Document& CanvasWidget::moved_masks_source(const Document& base, int level, QPoint delta) {
  if (moving_masks_.empty() || document_ == nullptr) {
    return base;
  }
  const bool copied = move_mask_preview_document_.has_value() && move_mask_preview_document_level_ == level &&
                      move_mask_preview_document_base_ == &base && !move_external_change_during_drag_;
  if (!copied) {
    move_mask_preview_document_.emplace(base);
    move_mask_preview_document_level_ = level;
    move_mask_preview_document_base_ = &base;
  }
  if (!copied || move_mask_preview_delta_ != delta) {
    place_moving_masks(*move_mask_preview_document_, std::as_const(*document_), moving_masks_, level, delta);
    move_mask_preview_delta_ = delta;
  }
  return *move_mask_preview_document_;
}

void CanvasWidget::reset_move_preview_sources() noexcept {
  move_nest_preview_document_.reset();
  move_mask_preview_document_.reset();
  move_mask_preview_document_base_ = nullptr;
}

std::vector<LayerId> CanvasWidget::alignment_root_ids(const std::vector<LayerId>& root_ids) const {
  if (document_ == nullptr || layer_edit_target_ == LayerEditTarget::SmartFilterMask) {
    return {};
  }
  const auto& layers = std::as_const(*document_).layers();
  if (!root_ids.empty()) {
    return root_drop_layer_ids(layers, root_ids);
  }
  if (!selected_layer_ids_.empty()) {
    auto roots = root_drop_layer_ids(layers, selected_layer_ids_);
    if (!roots.empty()) {
      return roots;
    }
  }
  if (const auto active = std::as_const(*document_).active_layer_id(); active.has_value()) {
    return {*active};
  }
  return {};
}

std::vector<LayerId> CanvasWidget::movable_layer_ids(std::vector<LayerId>* mask_ids) const {
  std::vector<LayerId> ids;
  if (document_ == nullptr || layer_edit_target_ == LayerEditTarget::SmartFilterMask) {
    return ids;
  }
  const auto add_movable_by_id = [&](LayerId id) {
    if (const auto* layer = std::as_const(*document_).find_layer(id); layer != nullptr) {
      const auto before = ids.size();
      collect_movable_leaf_ids(*layer, kLayerLockNone, ids);
      if (mask_ids != nullptr && ids.size() > before) {
        collect_moving_mask_ids(*layer, *mask_ids);
      }
    }
  };
  // Layers linked to a target move with it (GitHub issue 656), as if they were selected.
  const auto& layers = std::as_const(*document_).layers();
  if (!selected_layer_ids_.empty()) {
    for (const auto id : root_drop_layer_ids(layers, with_linked_layer_ids(layers, selected_layer_ids_))) {
      add_movable_by_id(id);
    }
  }
  if (ids.empty()) {
    if (const auto active = document_->active_layer_id(); active.has_value()) {
      for (const auto id : root_drop_layer_ids(layers, with_linked_layer_ids(layers, {*active}))) {
        add_movable_by_id(id);
      }
    }
  }
  return ids;
}

namespace {

// A leaf's Align rect: the Move rect (opaque raster extent or text frame), else
// the render bounds, so 16-bit and other Move-rect-less layers still count.
std::optional<Rect> alignment_leaf_rect(const Layer& layer) {
  auto rect = move_layer_outline_bounds(layer);
  if (rect.has_value() && !rect->empty()) {
    return rect;
  }
  const auto render = layer_render_bounds(layer);
  if (render.empty()) {
    return std::nullopt;
  }
  return render;
}

// Per-layer deltas for a set of units (every leaf or carried mask of a unit moves by the
// unit's delta), dropping the units that already sit where they belong.
std::vector<std::pair<LayerId, QPoint>> alignment_deltas(
    const std::vector<CanvasWidget::AlignmentUnit>& units, const std::vector<AlignmentOffset>& offsets,
    std::vector<LayerId> CanvasWidget::AlignmentUnit::* ids) {
  std::vector<std::pair<LayerId, QPoint>> deltas;
  for (std::size_t i = 0; i < units.size() && i < offsets.size(); ++i) {
    if (offsets[i].is_zero()) {
      continue;
    }
    for (const auto id : units[i].*ids) {
      deltas.emplace_back(id, QPoint(offsets[i].dx, offsets[i].dy));
    }
  }
  return deltas;
}

}  // namespace

std::vector<CanvasWidget::AlignmentUnit> CanvasWidget::alignment_units(const std::vector<LayerId>& root_ids) const {
  std::vector<AlignmentUnit> units;
  if (document_ == nullptr) {
    return units;
  }
  const auto& document = std::as_const(*document_);
  for (const auto root_id : alignment_root_ids(root_ids)) {
    const auto* root = document.find_layer(root_id);
    if (root == nullptr) {
      continue;
    }
    AlignmentUnit unit;
    unit.root = root_id;
    collect_movable_leaf_ids(*root, kLayerLockNone, unit.leaf_ids);
    std::optional<Rect> bounds;
    for (const auto leaf_id : unit.leaf_ids) {
      const auto* leaf = document.find_layer(leaf_id);
      if (leaf == nullptr) {
        continue;
      }
      if (const auto rect = alignment_leaf_rect(*leaf); rect.has_value()) {
        bounds = bounds.has_value() ? unite_rect(*bounds, *rect) : *rect;
      }
    }
    if (unit.leaf_ids.empty() || !bounds.has_value() || bounds->empty()) {
      continue;
    }
    unit.bounds = *bounds;
    collect_moving_mask_ids(*root, unit.mask_ids);
    units.push_back(std::move(unit));
  }
  return units;
}

int CanvasWidget::alignment_unit_count(const std::vector<LayerId>& root_ids) const {
  if (document_ == nullptr) {
    return 0;
  }
  const auto& document = std::as_const(*document_);
  int count = 0;
  for (const auto root_id : alignment_root_ids(root_ids)) {
    const auto* root = document.find_layer(root_id);
    if (root == nullptr) {
      continue;
    }
    std::vector<LayerId> leaf_ids;
    collect_movable_leaf_ids(*root, kLayerLockNone, leaf_ids);
    if (!leaf_ids.empty()) {
      ++count;
    }
  }
  return count;
}

CanvasWidget::LayerAlignmentResult CanvasWidget::align_layers(AlignEdge edge, bool align_to_canvas,
                                                              const std::vector<LayerId>& root_ids,
                                                              bool record_history) {
  LayerAlignmentResult result;
  if (document_ == nullptr) {
    return result;
  }
  const auto units = alignment_units(root_ids);
  result.unit_count = static_cast<int>(units.size());
  if (units.empty()) {
    return result;
  }
  // Photoshop's Align To rule: an active selection is the reference unless the
  // user asked for the canvas; a lone unit has nothing else to line up with,
  // so it aligns to the canvas; otherwise the units align among themselves.
  Rect reference;
  if (!align_to_canvas && !selection_.isEmpty()) {
    reference = to_core_rect(selection_.boundingRect());
  } else if (align_to_canvas || units.size() == 1U) {
    reference = Rect::from_size(document_->width(), document_->height());
  } else {
    for (const auto& unit : units) {
      reference = reference.empty() ? unit.bounds : unite_rect(reference, unit.bounds);
    }
  }
  std::vector<Rect> rects;
  rects.reserve(units.size());
  for (const auto& unit : units) {
    rects.push_back(unit.bounds);
  }
  const auto offsets = compute_align_deltas(rects, reference, edge);
  const auto deltas = alignment_deltas(units, offsets, &AlignmentUnit::leaf_ids);
  result.moved_layers = static_cast<int>(deltas.size());
  if (!deltas.empty()) {
    result.dirty = offset_layers(deltas, alignment_deltas(units, offsets, &AlignmentUnit::mask_ids),
                                 tr("Align Layers"), record_history);
  }
  return result;
}

CanvasWidget::LayerAlignmentResult CanvasWidget::distribute_layers(DistributeMode mode,
                                                                   const std::vector<LayerId>& root_ids,
                                                                   bool record_history) {
  LayerAlignmentResult result;
  if (document_ == nullptr) {
    return result;
  }
  const auto units = alignment_units(root_ids);
  result.unit_count = static_cast<int>(units.size());
  if (units.size() < 3U) {
    return result;
  }
  std::vector<Rect> rects;
  rects.reserve(units.size());
  for (const auto& unit : units) {
    rects.push_back(unit.bounds);
  }
  const auto offsets = compute_distribute_deltas(rects, mode);
  const auto deltas = alignment_deltas(units, offsets, &AlignmentUnit::leaf_ids);
  result.moved_layers = static_cast<int>(deltas.size());
  if (!deltas.empty()) {
    result.dirty = offset_layers(deltas, alignment_deltas(units, offsets, &AlignmentUnit::mask_ids),
                                 tr("Distribute Layers"), record_history);
  }
  return result;
}

std::optional<QRect> CanvasWidget::move_hover_outline_rect_at(QPoint widget_position,
                                                              Qt::KeyboardModifiers modifiers) const {
  if (document_ == nullptr || tool_ != CanvasTool::Move || move_layer_selection_gesture_ ||
      moving_layer_ || transforming_layer_ || dragging_transform_ ||
      panning_ || dragging_guide_ || creating_guide_ || widget_position_in_ruler(widget_position)) {
    return std::nullopt;
  }

  const auto guide_drag_allowed = tool_ == CanvasTool::Move || modifiers.testFlag(Qt::ControlModifier);
  if (guide_drag_allowed && !guides_locked_ && guide_at_widget_position(widget_position) >= 0) {
    return std::nullopt;
  }

  // An artboard's label, or with Auto-Select its empty area, is a Move target too: the
  // outline frames the artboard the click would select (GitHub issue 259).
  if (const auto artboard_id = move_artboard_target_at(widget_position, modifiers); artboard_id.has_value()) {
    const auto* artboard = std::as_const(*document_).find_layer(*artboard_id);
    if (artboard != nullptr && artboard->artboard().has_value()) {
      const auto& rect = artboard->artboard()->rect;
      return QRect(rect.x, rect.y, rect.width, rect.height);
    }
  }

  // Artwork on the pasteboard (outside the canvas) is picked and outlined like
  // artwork on it: the canvas clips what is painted, not what can be grabbed
  // (Seth, October 2026).
  const auto document_point = document_position(widget_position);
  const Layer* hit_layer = topmost_move_layer_at(document_point, true);
  if (hit_layer == nullptr) {
    return std::nullopt;
  }

  const auto selected_move_layer_ids = movable_layer_ids();
  // Ctrl/Cmd+click selects the layer under the pointer with Auto-Select off too
  // (GitHub issue 73), so a held Ctrl previews the pick the way Auto-Select does.
  const bool click_selects = auto_select_layer_ || modifiers.testFlag(Qt::ControlModifier);
  if (!click_selects) {
    if (std::find(selected_move_layer_ids.begin(), selected_move_layer_ids.end(), hit_layer->id()) ==
        selected_move_layer_ids.end()) {
      return std::nullopt;
    }
  } else {
    // Auto-Select Group outlines the group the click would pick (a selected
    // layer itself for a plain press, GitHub issue 703; Ctrl picks the group).
    hit_layer = auto_select_target_layer(hit_layer, !modifiers.testFlag(Qt::ControlModifier));
  }
  // While a newly opened document hides the box (GitHub issue 785) the selected layer
  // gets the outline too: it is what a click there would frame.
  if (show_transform_controls_ && !move_transform_box_awaits_layer_pick_ &&
      extra_shown(ViewExtra::TransformControls) && click_selects) {
    if (!selected_layer_ids_.empty()) {
      if (selected_layer_ids_.size() == 1U && selected_layer_ids_.front() == hit_layer->id()) {
        return std::nullopt;
      }
    } else if (const auto active = document_->active_layer_id(); active.has_value() && *active == hit_layer->id()) {
      return std::nullopt;
    }
  }

  const auto outline = move_target_outline_bounds(*hit_layer);
  if (!outline.has_value() || outline->isEmpty()) {
    return std::nullopt;
  }
  return outline;
}

void CanvasWidget::update_move_hover_outline(QPoint widget_position, Qt::KeyboardModifiers modifiers) {
  const auto next = move_hover_outline_rect_at(widget_position, modifiers);
  const auto next_artboard = next.has_value() ? move_artboard_target_at(widget_position, modifiers) : std::nullopt;
  if (move_hover_outline_rect_ == next && move_hover_artboard_id_ == next_artboard) {
    return;
  }

  QRect dirty;
  if (move_hover_outline_rect_.has_value()) {
    dirty = dirty.united(widget_rect_for_document_rect(*move_hover_outline_rect_));
  }
  if (next.has_value()) {
    dirty = dirty.united(widget_rect_for_document_rect(*next));
  }
  // A framed artboard's label changes color with the hover; it sits above the rect.
  for (const auto& id : {move_hover_artboard_id_, next_artboard}) {
    const auto* artboard = id.has_value() ? std::as_const(*document_).find_layer(*id) : nullptr;
    if (artboard != nullptr && artboard->artboard().has_value()) {
      dirty = dirty.united(artboard_label_widget_rect(*artboard).toAlignedRect().adjusted(-2, -2, 2, 2));
    }
  }
  move_hover_outline_rect_ = next;
  move_hover_artboard_id_ = next_artboard;

  if (!dirty.isEmpty()) {
    update(dirty.adjusted(-2, -2, 2, 2));
  } else {
    update();
  }
}

bool CanvasWidget::move_press_drags_at(QPoint widget_position, Qt::KeyboardModifiers modifiers) const {
  // Same order as mousePressEvent's Move branch (Shift's layer clicks aside): artboard
  // label, selected artboard, the artboard under the pointer, the edit targets that refuse
  // the tool, Ctrl (it selects layers), passive box interior on the pasteboard, Auto-Select
  // off (the selection moves from anywhere), then the hit layer.
  if (document_ == nullptr || edit_locked_) {
    return false;
  }
  if (artboard_label_at(widget_position).has_value()) {
    return true;
  }
  const auto& document = std::as_const(*document_);
  const auto document_point = document_position(widget_position);
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  if (const auto id = selected_root_artboard_id(); id.has_value() && !ctrl) {
    const auto* artboard = document.find_layer(*id);
    if (artboard != nullptr && artboard->visible() && artboard->artboard().has_value() &&
        artboard->artboard()->rect.contains(document_point.x(), document_point.y())) {
      return true;
    }
  }
  // Auto-Select (or Ctrl) on an artboard's empty area selects and drags the artboard
  // (GitHub issue 259).
  if (move_artboard_target_at(widget_position, modifiers).has_value()) {
    return true;
  }
  if (mask_target_refuses_tool(CanvasTool::Move) || channel_view_refuses_tool(CanvasTool::Move)) {
    return false;
  }
  if (ctrl) {
    return false;  // a click selects the layer, a drag draws the layer selection rectangle
  }
  auto passive_handle = TransformHandle::None;
  if (const auto rect = move_transform_controls_rect(); rect.has_value()) {
    passive_handle = transform_handle_at(widget_position, *rect, 0.0, TransformHitZones::EdgesAndCorners);
  }
  // Inside the pixel selection the press moves the selected pixels (GitHub issue 532), unless
  // the layer's position is locked (the Background aside) or it is a kept adjustment:
  // begin_free_transform refuses both.
  if (move_press_floats_selection(document_point)) {
    const auto* target = move_float_target_layer();
    return target != nullptr && !layer_is_adjustment_placeholder(*target) &&
           (!layer_effectively_locks_position(*target) ||
            background_layer(document.layers(), document.width(), document.height()) == target);
  }
  const auto movable_under = [&](const Layer* root) {
    std::vector<LayerId> ids;
    if (root != nullptr) {
      collect_movable_leaf_ids(*root, kLayerLockNone, ids);
    }
    return !ids.empty();
  };
  if (!auto_select_layer_ || (!document_contains(document_point) && passive_handle == TransformHandle::Move)) {
    if (!movable_layer_ids().empty()) {
      return true;
    }
    // With nothing active the press selects a one-layer document's only layer first.
    if (document.active_layer_id().has_value()) {
      return false;
    }
    const auto only = only_layer_id(document.layers());
    return only.has_value() && movable_under(document.find_layer(*only));
  }
  return movable_under(auto_select_target_layer(topmost_move_layer_at(document_point, true), true));
}

void CanvasWidget::clear_move_hover_outline() {
  if (!move_hover_outline_rect_.has_value()) {
    move_hover_artboard_id_.reset();
    return;
  }

  auto dirty = widget_rect_for_document_rect(*move_hover_outline_rect_);
  if (move_hover_artboard_id_.has_value() && document_ != nullptr) {
    const auto* artboard = std::as_const(*document_).find_layer(*move_hover_artboard_id_);
    if (artboard != nullptr && artboard->artboard().has_value()) {
      dirty = dirty.united(artboard_label_widget_rect(*artboard).toAlignedRect().adjusted(-2, -2, 2, 2));
    }
  }
  move_hover_outline_rect_.reset();
  move_hover_artboard_id_.reset();
  if (!dirty.isEmpty()) {
    update(dirty.adjusted(-2, -2, 2, 2));
  } else {
    update();
  }
}

QRect CanvasWidget::moving_layer_outline_rect(const MovingLayer& moving_layer, QPoint delta) const {
  if (!moving_layer.original_opaque_bounds.has_value()) {
    return {};
  }

  auto bounds = *moving_layer.original_opaque_bounds;
  bounds.x += delta.x();
  bounds.y += delta.y();
  return QRect(bounds.x, bounds.y, bounds.width, bounds.height);
}

std::vector<std::pair<LayerId, Rect>> CanvasWidget::moving_layer_bounds(QPoint delta) const {
  return moving_layer_bounds(moving_layers_, delta);
}

std::vector<std::pair<LayerId, Rect>> CanvasWidget::moving_layer_bounds(
    const std::vector<MovingLayer>& moving_layers, QPoint delta) const {
  std::vector<std::pair<LayerId, Rect>> bounds;
  bounds.reserve(moving_layers.size());
  for (const auto& moving_layer : moving_layers) {
    auto moved = moving_layer.original_bounds;
    moved.x += delta.x();
    moved.y += delta.y();
    bounds.emplace_back(moving_layer.id, moved);
  }
  return bounds;
}

QRect CanvasWidget::moving_layer_effect_rect(const Layer& layer, const MovingLayer& moving_layer,
                                             QPoint delta) const {
  auto bounds = moving_layer.original_bounds;
  bounds.x += delta.x();
  bounds.y += delta.y();
  auto with_effects = layer_bounds_with_effects(layer, bounds);
  if (!with_effects.empty() && moving_layer.ancestor_effect_padding > 0) {
    // A styled ancestor group's shadow/glow moves with the leaf; without this
    // outset the preview and commit patches stop short of the effect spill.
    with_effects = outset_rect(with_effects, moving_layer.ancestor_effect_padding);
  }
  return to_qrect(with_effects);
}

QRegion CanvasWidget::moving_layers_dirty_region(QPoint old_delta, QPoint new_delta) const {
  return moving_layers_dirty_region(moving_layers_, old_delta, new_delta);
}

QRegion CanvasWidget::moving_layers_dirty_region(const std::vector<MovingLayer>& moving_layers,
                                                 QPoint old_delta, QPoint new_delta) const {
  QRegion region;
  if (document_ == nullptr) {
    return region;
  }
  for (const auto& moving_layer : moving_layers) {
    auto* layer = document_->find_layer(moving_layer.id);
    if (layer == nullptr) {
      continue;
    }
    const auto old_rect = moving_layer_effect_rect(*layer, moving_layer, old_delta);
    const auto new_rect = moving_layer_effect_rect(*layer, moving_layer, new_delta);
    if (!old_rect.isEmpty()) {
      region += old_rect;
    }
    if (!new_rect.isEmpty()) {
      region += new_rect;
    }
  }
  return region;
}

QRect CanvasWidget::moving_layers_outline_dirty_rect(QPoint old_delta, QPoint new_delta) const {
  QRect dirty;
  if (document_ == nullptr) {
    return dirty;
  }
  for (const auto& moving_layer : moving_layers_) {
    const auto old_outline = moving_layer_outline_rect(moving_layer, old_delta);
    if (!old_outline.isEmpty()) {
      dirty = dirty.united(old_outline);
    }
    const auto new_outline = moving_layer_outline_rect(moving_layer, new_delta);
    if (!new_outline.isEmpty()) {
      dirty = dirty.united(new_outline);
    }
  }
  if (dirty.isEmpty()) {
    return dirty;
  }
  // Deliberately not clipped to the canvas: paint draws the dashed outline on
  // the pasteboard too, and a canvas-clipped repaint left a layer dragged from
  // (or across) the pasteboard invisible until it reached the canvas.
  return dirty.adjusted(-2, -2, 2, 2);
}

void CanvasWidget::cancel_move_preview() noexcept {
  ++move_preview_generation_;
  move_preview_adoption_.reset();
  set_move_preview_requested(false);
  if (move_preview_cancel_) move_preview_cancel_->store(true);
}

bool CanvasWidget::move_preview_worker_serves(const std::vector<LayerId>& sorted_ids) const {
  return move_preview_in_flight_ && move_preview_worker_generation_ == move_preview_generation_ &&
         move_preview_cancel_ != nullptr && !move_preview_cancel_->load() && move_preview_worker_ids_ == sorted_ids &&
         move_preview_worker_level_ == preview_composite_level_for_zoom(view_zoom());
}

bool CanvasWidget::request_move_preview() {
  if constexpr (kBackgroundWorkRunsInline) return false;
  if (document_ == nullptr || moving_layers_.empty()) return false;
  if (!move_proxy_allowed_for_artboards()) return false;
  set_move_preview_requested(true);
  if (move_preview_in_flight_) return true;

  const auto generation = ++move_preview_generation_;
  const auto level = preview_composite_level_for_zoom(view_zoom());
  const auto key = move_live_latch_key();
  auto snapshot = std::make_shared<const Document>(*document_);
  auto scaled = std::make_shared<std::optional<Document>>();
  auto scale_cache = preview_scale_cache_ ? std::make_shared<PreviewScaleCache>(*preview_scale_cache_)
                                        : std::make_shared<PreviewScaleCache>();
  const auto scale_cache_epoch = preview_scale_cache_epoch_;
  if (level >= 1 && preview_scaled_document_ && preview_scaled_document_level_ == level) {
    scaled->emplace(*preview_scaled_document_);
  }
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  QRect proxy_rect;
  std::vector<LayerId> moving_ids;
  for (const auto& moving : moving_layers_) {
    moving_ids.push_back(moving.id);
    if (const auto* layer = snapshot->find_layer(moving.id)) {
      proxy_rect = proxy_rect.united(moving_layer_effect_rect(*layer, moving, QPoint()));
    }
  }
  // Same off-canvas shift as ensure_move_proxy_image: proxy_rect stays in
  // shifted (render) space until the completion maps it back.
  const auto proxy_shift =
      proxy_rect.isEmpty() ? QPoint() : move_proxy_snapshot_shift(proxy_rect, canvas_rect, level);
  proxy_rect.translate(proxy_shift);
  const bool clipped = !canvas_rect.contains(proxy_rect);
  proxy_rect = proxy_rect.intersected(canvas_rect);
  if (level >= 1) proxy_rect = rect_aligned_to_mip_grid(proxy_rect, level).intersected(canvas_rect);
  std::vector<LayerId> hidden;
  const std::function<void(const Layer&)> collect_hidden = [&](const Layer& layer) {
    if (layer.kind() == LayerKind::Group) {
      for (const auto& child : layer.children()) collect_hidden(child);
    } else if (layer.kind() != LayerKind::Adjustment &&
               std::find(moving_ids.begin(), moving_ids.end(), layer.id()) == moving_ids.end()) {
      hidden.push_back(layer.id());
    }
  };
  for (const auto& layer : snapshot->layers()) collect_hidden(layer);
  // The artboards holding moving layers render as plain groups in the proxy snapshot: no
  // paper and no clip baked in; paint clips the blit to where the content lands.
  std::vector<LayerId> unclip_ids;
  for (const auto& layer : snapshot->layers()) {
    if (layer_is_artboard(layer) &&
        std::any_of(moving_ids.begin(), moving_ids.end(),
                    [&](LayerId id) { return layer_contains_descendant(layer, id); })) {
      unclip_ids.push_back(layer.id());
    }
  }
  // The masks ride the snapshot shift like the layers; the rest of the blit is rigid.
  const auto masks = proxy_shift.isNull() ? std::vector<MovingMask>{} : moving_masks_;
  std::vector<LayerId> retarget_ids = moving_ids;
  for (const auto& mask : moving_masks_) {
    if (!mask.pixels_move) retarget_ids.push_back(mask.id);
  }
  auto base = move_base_cache_scale_level_ == level ? move_base_cache_ : QImage();
  const auto cancelled = std::make_shared<std::atomic_bool>(false);
  move_preview_cancel_ = cancelled;
  move_preview_in_flight_ = true;
  move_preview_worker_generation_ = generation;
  move_preview_worker_ids_ = moving_ids;
  std::sort(move_preview_worker_ids_.begin(), move_preview_worker_ids_.end());
  move_preview_worker_level_ = level;
  const int delay = std::max(0, qEnvironmentVariableIntValue("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS"));
  auto* app = QApplication::instance();
  const QPointer<CanvasWidget> widget(this);
  run_tracked_background_worker([widget, app, generation, level, key, snapshot, scaled, moving_ids, hidden, masks,
                                 retarget_ids, unclip_ids, proxy_rect, proxy_shift, clipped, cancelled, delay,
                                 scale_cache, scale_cache_epoch, base = std::move(base)]() mutable {
    QImage proxy;
    bool scaled_built = false;
    try {
      if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
      // Built even when the gesture is already over: the scaled surfaces it leaves in the
      // cache are most of a cold preparation, and the next drag of any layer reuses them.
      if (level >= 1 && !*scaled) {
        scaled->emplace(build_preview_scaled_document(*snapshot, level, scale_cache.get()));
        scaled_built = true;
      }
      const auto& source = *scaled ? **scaled : *snapshot;
      if (!cancelled->load() && base.isNull()) {
        base = qimage_from_document_rect_with_hidden_layers_banded(
                   source, QRect(0, 0, source.width(), source.height()), true, moving_ids)
                   .convertToFormat(QImage::Format_RGBA8888);
      }
      const auto area = static_cast<std::int64_t>(proxy_rect.width()) * proxy_rect.height();
      if (!cancelled->load() && !proxy_rect.isEmpty() &&
          (level >= 1 || area <= kMoveProxyLastResortSnapshotArea)) {
        std::optional<Document> prepared;
        if (!unclip_ids.empty() || !masks.empty()) {
          prepared.emplace(source);
          if (!unclip_ids.empty()) clear_artboards_for_proxy(*prepared, unclip_ids);
          place_moving_masks(*prepared, *snapshot, masks, *scaled ? level : 0, proxy_shift);
        }
        const auto& proxy_source = prepared.has_value() ? *prepared : source;
        const auto source_rect = level >= 1 ? preview_scaled_document_rect(proxy_rect, level) : proxy_rect;
        proxy = proxy_shift.isNull()
                    ? qimage_from_document_rect_with_hidden_layers_banded(proxy_source, source_rect, true, hidden)
                    : qimage_from_document_rect_with_hidden_layers_and_layer_bounds_banded(
                          proxy_source, source_rect, true, hidden,
                          move_proxy_shifted_bounds(proxy_source, moving_ids, proxy_shift, level));
        const auto pixels = static_cast<std::int64_t>(proxy.width()) * proxy.height();
        if (pixels > kMoveProxyMaxPixels) {
          const auto scale = std::sqrt(static_cast<double>(kMoveProxyMaxPixels) / static_cast<double>(pixels));
          proxy = proxy.scaled(QSize(std::max(1, static_cast<int>(std::lround(proxy.width() * scale))),
                                     std::max(1, static_cast<int>(std::lround(proxy.height() * scale)))),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        proxy = proxy.convertToFormat(QImage::Format_ARGB32_Premultiplied);
      }
    } catch (...) {
      base = {};
      proxy = {};
    }
    QMetaObject::invokeMethod(app, [widget, generation, level, key, scaled, scaled_built, scale_cache,
                                  scale_cache_epoch, cancelled, moving_ids, retarget_ids, proxy_rect, proxy_shift,
                                  clipped,
                                  base = std::move(base), proxy = std::move(proxy)]() mutable {
      if (!widget) return;
      widget->move_preview_in_flight_ = false;
      const bool current = !cancelled->load() && generation == widget->move_preview_generation_ &&
                           level == preview_composite_level_for_zoom(widget->view_zoom());
      // Releases since the snapshot moved the selection by this much (a drag released
      // before this worker finished; MovePreviewAdoption).
      std::optional<QPoint> adopted_delta;
      if (widget->move_preview_adoption_.has_value() && widget->move_preview_adoption_->generation == generation) {
        if (current) adopted_delta = widget->move_preview_adoption_->committed_delta;
        widget->move_preview_adoption_.reset();
      }
      const bool for_this_drag = current && widget->moving_layer_ && key == widget->move_live_latch_key();
      const bool for_next_drag = current && adopted_delta.has_value() && !widget->moving_layer_;
      // The cache's entries are keyed by the storage they were scaled from, so a build that
      // nobody waited for still spares the next drag its cold preparation.
      if (scaled_built && !for_this_drag && !for_next_drag && widget->document_ != nullptr &&
          scale_cache_epoch == widget->preview_scale_cache_epoch_ &&
          level == preview_composite_level_for_zoom(widget->view_zoom())) {
        widget->preview_scale_cache_ = scale_cache;
      }
      if (for_this_drag || for_next_drag) {
        if (for_this_drag) widget->set_move_preview_requested(false);
        // A scaled copy from before those releases holds the selection where it was: the
        // canvas keeps its own (refitted at each release), or refits this one.
        if (*scaled && (!adopted_delta.has_value() || !widget->preview_scaled_document_.has_value() ||
                        widget->preview_scaled_document_level_ != level)) {
          widget->reset_move_preview_sources();
          widget->preview_scaled_document_ = std::move(*scaled);
          widget->preview_scaled_document_level_ = level;
          widget->preview_scale_cache_ = std::move(scale_cache);
          if (adopted_delta.has_value()) {
            // cancel_move_preview inside a failed refit only bumps the generation: this
            // completion already read everything it needs from it.
            widget->retarget_preview_scaled_for_committed_move(retarget_ids);
          }
        }
        if (!base.isNull() && !proxy.isNull()) {
          const auto committed = adopted_delta.value_or(QPoint());
          widget->move_base_cache_ = std::move(base);
          widget->move_base_cache_scale_level_ = level;
          if (for_this_drag || !clipped) {
            widget->move_proxy_image_ = std::move(proxy);
            widget->move_proxy_document_rect_ = proxy_rect.translated(-proxy_shift).translated(committed);
            widget->move_proxy_rect_canvas_clipped_ = clipped;
          }
          widget->move_live_frame_slow_ = true;
          widget->move_live_latch_key_ = key;
          if (for_this_drag) {
            widget->moving_layers_use_outline_preview_ = false;
            widget->move_drag_uses_proxy_preview_ = true;
            ++widget->render_cache_diagnostics_.move_proxy_previews;
          } else {
            // What retain_move_preview_caches leaves after a commit: begin_move_drag reuses
            // them when the same selection is pressed again at this level.
            widget->retained_move_ids_ = moving_ids;
            std::sort(widget->retained_move_ids_.begin(), widget->retained_move_ids_.end());
            widget->retained_move_composite_level_ = level;
            ++widget->render_cache_diagnostics_.move_preview_adoptions;
            if (widget->move_drag_pending_) widget->move_press_reused_retained_caches_ = true;
          }
        }
        // Paint uses the current delta, including moves delivered during work.
        widget->update();
      } else if (widget->move_preview_requested_ && widget->moving_layer_) {
        widget->request_move_preview();
      }
    }, Qt::QueuedConnection);
  });
  return true;
}

bool CanvasWidget::ensure_move_proxy_image() {
  if (!move_proxy_image_.isNull()) {
    return true;
  }
  if (document_ == nullptr || moving_layers_.empty() || !move_proxy_allowed_for_artboards()) {
    return false;
  }

  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  QRect snapshot_rect;
  for (const auto& moving_layer : moving_layers_) {
    const auto* layer = std::as_const(*document_).find_layer(moving_layer.id);
    if (layer == nullptr) {
      continue;
    }
    snapshot_rect = snapshot_rect.united(moving_layer_effect_rect(*layer, moving_layer, QPoint()));
  }
  if (snapshot_rect.isEmpty()) {
    return false;
  }
  // Display-resolution compositing: build the snapshot from the preview-scaled
  // document when zoomed out. The scaled render is cheap enough that the
  // last-resort area cap only applies to full-res snapshots.
  const auto composite_level = preview_composite_level_for_zoom(view_zoom());
  Document* scaled_document = composite_level >= 1 ? preview_scaled_document_for_level(composite_level) : nullptr;
  // A set hanging off the canvas snapshots shifted onto it (see
  // move_proxy_snapshot_shift); only what still does not fit stays clipped.
  const auto snapshot_shift =
      move_proxy_snapshot_shift(snapshot_rect, canvas_rect, scaled_document != nullptr ? composite_level : 0);
  snapshot_rect.translate(snapshot_shift);
  move_proxy_rect_canvas_clipped_ = !canvas_rect.contains(snapshot_rect);
  snapshot_rect = snapshot_rect.intersected(canvas_rect);
  if (snapshot_rect.isEmpty()) {
    return false;
  }
  if (scaled_document != nullptr) {
    snapshot_rect = rect_aligned_to_mip_grid(snapshot_rect, composite_level).intersected(canvas_rect);
  }
  const auto snapshot_area =
      static_cast<std::int64_t>(snapshot_rect.width()) * static_cast<std::int64_t>(snapshot_rect.height());
  if (scaled_document == nullptr && snapshot_area > kMoveProxyLastResortSnapshotArea) {
    return false;
  }

  // Hide every non-moving pixel-bearing leaf but keep groups and adjustment
  // layers rendering: styled ancestor folders bake their effects around the
  // moving silhouette, and adjustment layers (which act on whatever composite
  // is below them, pass-through folders included) keep the snapshot's colors
  // close to the final composite. Blends against the real backdrop and content
  // clipped at the canvas edge stay approximate until release.
  const auto is_moving = [this](LayerId id) {
    return std::any_of(moving_layers_.begin(), moving_layers_.end(),
                       [id](const MovingLayer& moving_layer) { return moving_layer.id == id; });
  };
  std::vector<LayerId> hidden;
  const std::function<void(const Layer&)> collect_hidden = [&](const Layer& layer) {
    if (layer.kind() == LayerKind::Group) {
      for (const auto& child : layer.children()) {
        collect_hidden(child);
      }
      return;
    }
    if (layer.kind() != LayerKind::Adjustment && !is_moving(layer.id())) {
      hidden.push_back(layer.id());
    }
  };
  for (const auto& layer : std::as_const(*document_).layers()) {
    collect_hidden(layer);
  }

  // Banded: the snapshot is small but crosses the styled stack, and this
  // render is the other half of the latch hitch (preview-only, so the band
  // divergence class is acceptable).
  // Owner artboards render as plain groups here (move_proxy_snapshot_source); paint clips.
  const auto source_level = scaled_document != nullptr ? composite_level : 0;
  const bool place_masks = !snapshot_shift.isNull() && !moving_masks_.empty();
  std::optional<Document> prepared;
  if (place_masks || document_has_artboards(std::as_const(*document_))) {
    prepared.emplace(move_proxy_snapshot_source(scaled_document != nullptr ? *scaled_document
                                                                            : std::as_const(*document_)));
  }
  if (place_masks) {
    place_moving_masks(*prepared, std::as_const(*document_), moving_masks_, source_level, snapshot_shift);
  }
  const Document& snapshot_source = prepared.has_value() ? *prepared
                                    : scaled_document != nullptr ? *scaled_document
                                                                 : std::as_const(*document_);
  const auto source_rect =
      scaled_document != nullptr ? preview_scaled_document_rect(snapshot_rect, composite_level) : snapshot_rect;
  std::vector<LayerId> moving_ids;
  moving_ids.reserve(moving_layers_.size());
  for (const auto& moving_layer : moving_layers_) {
    moving_ids.push_back(moving_layer.id);
  }
  auto snapshot =
      snapshot_shift.isNull()
          ? qimage_from_document_rect_with_hidden_layers_banded(snapshot_source, source_rect, true, hidden)
          : qimage_from_document_rect_with_hidden_layers_and_layer_bounds_banded(
                snapshot_source, source_rect, true, hidden,
                move_proxy_shifted_bounds(snapshot_source, moving_ids, snapshot_shift, source_level));
  if (snapshot.isNull()) {
    return false;
  }
  const auto rendered_area =
      static_cast<std::int64_t>(snapshot.width()) * static_cast<std::int64_t>(snapshot.height());
  if (rendered_area > kMoveProxyMaxPixels) {
    const auto scale = std::sqrt(static_cast<double>(kMoveProxyMaxPixels) / static_cast<double>(rendered_area));
    const QSize proxy_size(std::max(1, static_cast<int>(std::lround(snapshot.width() * scale))),
                           std::max(1, static_cast<int>(std::lround(snapshot.height() * scale))));
    snapshot = snapshot.scaled(proxy_size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  }
  move_proxy_image_ = snapshot.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  move_proxy_document_rect_ = snapshot_rect.translated(-snapshot_shift);
  return !move_proxy_image_.isNull();
}

QRect CanvasWidget::move_proxy_dirty_rect(QPoint old_delta, QPoint new_delta) const {
  if (document_ == nullptr || move_proxy_document_rect_.isEmpty()) {
    return {};
  }
  // The blit only shows inside the canvas; the outline repaints unclipped.
  auto dirty = move_proxy_document_rect_.translated(old_delta)
                   .united(move_proxy_document_rect_.translated(new_delta))
                   .adjusted(-2, -2, 2, 2)
                   .intersected(QRect(0, 0, document_->width(), document_->height()));
  const auto outline_dirty = moving_layers_outline_dirty_rect(old_delta, new_delta);
  if (!outline_dirty.isEmpty()) {
    dirty = dirty.united(outline_dirty);
  }
  return dirty;
}

void CanvasWidget::clear_move_proxy() noexcept {
  // Per-drag proxy state only. move_live_frame_slow_ deliberately survives:
  // it persists across drags of the same moving set (reset_move_live_latch and
  // the press-time key check own its lifetime), mirroring the transform
  // session latch, so a re-drag latches the proxy on its first frame instead
  // of re-paying a slow live frame.
  move_drag_uses_proxy_preview_ = false;
  move_proxy_image_ = QImage();
  move_proxy_document_rect_ = QRect();
  move_proxy_rect_canvas_clipped_ = false;
}

void CanvasWidget::retain_move_preview_caches(const std::vector<LayerId>& committed_ids, QPoint committed_delta,
                                              bool proxy_content_complete) {
  // Per-drag latch state resets either way; only the images and their keys
  // survive for the next drag of the same selection.
  move_drag_uses_proxy_preview_ = false;
  if (move_base_cache_.isNull()) {
    clear_retained_move_caches();
    return;
  }
  if (!proxy_content_complete) {
    // The base excludes the moving set entirely, so it survives the commit
    // unconditionally; a clipped (or never-built) snapshot re-renders fresh.
    move_proxy_image_ = QImage();
    move_proxy_document_rect_ = QRect();
    move_proxy_rect_canvas_clipped_ = false;
  } else if (!committed_delta.isNull()) {
    // The snapshot content translates rigidly with the commit. The translated
    // rect loses its mip-grid alignment, which only shifts the downsample
    // phase of AA edges - the same approximation every mid-drag blit already
    // has (deep-zoom >= 8x keeps its documented grid caveat).
    move_proxy_document_rect_.translate(committed_delta);
  }
  retained_move_ids_ = committed_ids;
  std::sort(retained_move_ids_.begin(), retained_move_ids_.end());
  retained_move_composite_level_ = move_base_cache_scale_level_;
}

void CanvasWidget::clear_retained_move_caches() noexcept {
  cancel_move_preview();
  retained_move_ids_.clear();
  retained_move_composite_level_ = -1;
  clear_move_base_cache();
  clear_move_proxy();
}

void CanvasWidget::invalidate_retained_move_caches() noexcept {
  cancel_move_preview();
  if (moving_layer_ || move_drag_pending_) {
    // Clearing mid-drag would strand the in-flight proxy blit; flag it so the
    // release skips retention instead.
    move_external_change_during_drag_ = true;
    return;
  }
  clear_retained_move_caches();
}

std::uint64_t CanvasWidget::move_live_latch_key() const {
  if (moving_layers_.empty()) {
    return 0;
  }
  std::vector<LayerId> ids;
  ids.reserve(moving_layers_.size());
  for (const auto& moving_layer : moving_layers_) {
    ids.push_back(moving_layer.id);
  }
  std::sort(ids.begin(), ids.end());
  // FNV-1a over the sorted ids plus the composite level: the latch prices a
  // (moving set, display resolution) pair, so changing either re-prices the
  // drag from a live frame.
  auto hash = std::uint64_t{1469598103934665603ULL};
  const auto mix = [&hash](std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
      hash ^= (value >> (i * 8)) & 0xFFU;
      hash *= 1099511628211ULL;
    }
  };
  for (const auto id : ids) {
    mix(static_cast<std::uint64_t>(id));
  }
  mix(static_cast<std::uint64_t>(preview_composite_level_for_zoom(view_zoom())) + 1);
  return hash;
}

void CanvasWidget::reset_move_live_latch() noexcept {
  move_live_frame_slow_ = false;
  move_live_latch_key_ = 0;
}

Document* CanvasWidget::preview_scaled_document_for_level(int level) {
  if (document_ == nullptr || level < 1) {
    return nullptr;
  }
  if (preview_scaled_document_.has_value() && preview_scaled_document_level_ == level) {
    return &*preview_scaled_document_;
  }
  if (!preview_scale_cache_) preview_scale_cache_ = std::make_shared<PreviewScaleCache>();
  reset_move_preview_sources();  // they may copy the document rebuilt here
  preview_scaled_document_.emplace(build_preview_scaled_document(std::as_const(*document_), level,
                                                                preview_scale_cache_.get()));
  preview_scaled_document_level_ = level;
  return &*preview_scaled_document_;
}

void CanvasWidget::clear_preview_scaled_document() noexcept {
  gradient_view_preview_source_.reset();  // a scaled copy of the same document
  cancel_move_preview();
  reset_move_preview_sources();
  preview_scaled_document_.reset();
  preview_scaled_document_level_ = 0;
}

void CanvasWidget::retarget_preview_scaled_for_committed_move(const std::vector<LayerId>& committed_ids) {
  if (!preview_scaled_document_.has_value() || preview_scaled_document_level_ < 1 || document_ == nullptr) {
    return;
  }
  reset_move_preview_sources();
  for (const auto id : committed_ids) {
    const auto* real = std::as_const(*document_).find_layer(id);
    auto* scaled = preview_scaled_document_->find_layer(id);
    if (real == nullptr || scaled == nullptr) {
      clear_preview_scaled_document();
      return;
    }
    retarget_preview_scaled_layer_bounds(*scaled, *real, preview_scaled_document_level_, preview_scale_cache_.get());
  }
}

bool CanvasWidget::moving_layers_should_use_outline_preview(QPoint old_delta, QPoint new_delta) const {
  if (document_ == nullptr || moving_layers_.empty()) {
    return false;
  }
  // Cost metric: SUM every moving layer's canvas-clipped effect rect instead of
  // taking one bounding box. Every preview patch recomposites each moving layer
  // it covers, so a dragged folder of stacked copies costs the per-layer sum
  // while its bounding box stays small (a 21-copy poster stack measured ~0.3
  // Mpx by box but ~6 Mpx of per-frame composite work). For disjoint layers the
  // sum is at most the old bounding-box metric, and for a single layer the
  // old/new average matches it, so the thresholds keep their calibration.
  const QRect canvas_rect(0, 0, document_->width(), document_->height());
  std::int64_t summed_area = 0;
  for (const auto& moving_layer : moving_layers_) {
    const auto* layer = document_->find_layer(moving_layer.id);
    if (layer == nullptr) {
      continue;
    }
    for (const auto delta : {old_delta, new_delta}) {
      const auto rect = moving_layer_effect_rect(*layer, moving_layer, delta).intersected(canvas_rect);
      summed_area += static_cast<std::int64_t>(rect.width()) * static_cast<std::int64_t>(rect.height());
    }
  }
  const auto dirty_area = summed_area / 2;
  if (dirty_area <= 0) {
    return false;
  }
  if (dirty_area >= kMoveOutlineDirtyAreaThreshold) {
    return true;
  }
  if (dirty_area < kStyledMoveOutlineDirtyAreaThreshold) {
    return false;
  }
  return std::any_of(moving_layers_.begin(), moving_layers_.end(),
                     [](const MovingLayer& moving_layer) { return moving_layer.expensive_style; });
}

QRegion CanvasWidget::move_active_layer_by(QPoint delta, std::uint64_t edit_run_token) {
  if (document_ == nullptr || delta.isNull()) {
    return {};
  }
  std::vector<LayerId> mask_ids;
  const auto layer_ids = movable_layer_ids(&mask_ids);
  const auto by_delta = [delta](const std::vector<LayerId>& ids) {
    std::vector<std::pair<LayerId, QPoint>> deltas;
    deltas.reserve(ids.size());
    for (const auto id : ids) {
      deltas.emplace_back(id, delta);
    }
    return deltas;
  };
  if (!layer_ids.empty()) {
    show_move_transform_box_for_layer_pick();  // a nudge moves the layer (GitHub issue 785)
  }
  return offset_layers(by_delta(layer_ids), by_delta(mask_ids),
                       layer_ids.size() >= 2U ? tr("Nudge layers") : tr("Nudge layer"), true, edit_run_token);
}

bool CanvasWidget::defer_nudge_patches(const QRegion& dirty, const std::vector<LayerId>& moved) {
  if constexpr (kBackgroundWorkRunsInline) {
    return false;  // no worker to defer to
  }
  if (document_ == nullptr || !isVisible() || render_cache_dirty_ || render_cache_.isNull() ||
      render_cache_.size() != QSize(document_->width(), document_->height()) || edit_locked_ ||
      mask_display_mode_ != MaskDisplayMode::None || transforming_layer_ || warping_layer_) {
    return false;
  }
  auto region = dirty.intersected(QRect(0, 0, document_->width(), document_->height()));
  if (region.isEmpty()) {
    return false;
  }
  const auto ancestor_style_info = collect_ancestor_group_style_info(std::as_const(*document_).layers());
  bool styled = false;
  for (const auto id : moved) {
    const auto* layer = std::as_const(*document_).find_layer(id);
    if (layer == nullptr || move_layer_requires_smart_filter_rerender(*layer)) {
      return false;
    }
    styled = styled || move_layer_has_expensive_style(*layer);
    if (const auto found = ancestor_style_info.find(id); found != ancestor_style_info.end()) {
      styled = styled || found->second.styled;
    }
  }
  // A job that is already pending takes every further nudge: patching here instead
  // would cancel it and render its region on this thread too.
  std::int64_t area = 0;
  for (const auto& rect : region) {
    area += static_cast<std::int64_t>(rect.width()) * rect.height();
  }
  if (!move_commit_job_.has_value() && area < (styled ? kNudgeDeferStyledMinPixels : kNudgeDeferMinPixels)) {
    return false;
  }
  // What document_changed_impl settles before a patch, on the Move release's deferred
  // route (mouseReleaseEvent): the cache stays stale inside the job's region, never dirty.
  clear_transform_commit_hold();
  refresh_shape_resize_box();
  region += cancel_brush_realign_job();
  clear_preview_scaled_document();
  invalidate_retained_move_caches();
  if (async_render_cache_in_flight_) {
    async_render_cache_pending_ = true;
  }
  start_move_commit_job(region, true);
  notify_document_changed();
  update();
  return true;
}

QRegion CanvasWidget::offset_layers(const std::vector<std::pair<LayerId, QPoint>>& deltas,
                                    const std::vector<std::pair<LayerId, QPoint>>& mask_deltas,
                                    const QString& undo_label, bool record_history, std::uint64_t edit_run_token) {
  if (document_ == nullptr) {
    return {};
  }
  std::vector<std::pair<LayerId, QPoint>> moves;
  moves.reserve(deltas.size());
  for (const auto& entry : deltas) {
    if (!entry.second.isNull() && document_->find_layer(entry.first) != nullptr) {
      moves.push_back(entry);
    }
  }
  if (moves.empty()) {
    return {};
  }
  // The returned region repaints the moved pixels, clipped to the canvas; the Move box's
  // handles and Rotate stem reach past the layer, onto the pasteboard too, so the box's
  // old and new places repaint here (GitHub issue 789: nudges left handle trails).
  const auto old_transform_controls_rect = move_transform_controls_rect();
  const auto repaint_transform_controls = qScopeGuard(
      [this, old_transform_controls_rect] { update_move_transform_controls_dirty(old_transform_controls_rect); });
  const bool rerender_smart_filters =
      std::any_of(moves.begin(), moves.end(), [this](const std::pair<LayerId, QPoint>& move) {
        const auto* layer = document_->find_layer(move.first);
        return layer != nullptr &&
               move_layer_requires_smart_filter_rerender(*layer);
      });
  std::optional<Document> rollback_document;
  if (rerender_smart_filters) {
    rollback_document.emplace(*document_);
  } else if (record_history) {
    notify_before_edit(undo_label, edit_run_token);
  }
  QRegion dirty;
  // Same styled-ancestor blind spot as the drag path: a nudged child of a
  // styled folder moves the folder's shadow/glow too, so pad its dirty rects.
  const auto ancestor_style_info = collect_ancestor_group_style_info(std::as_const(*document_).layers());
  const auto ancestor_padded = [&ancestor_style_info](LayerId id, Rect with_effects) {
    if (const auto found = ancestor_style_info.find(id);
        found != ancestor_style_info.end() && found->second.effect_padding > 0 && !with_effects.empty()) {
      with_effects = outset_rect(with_effects, found->second.effect_padding);
    }
    return to_qrect(with_effects);
  };
  // First, while every layer is still in place: what the carried masks uncover or hide.
  if (!mask_deltas.empty()) {
    const auto ids_of = [](const std::vector<std::pair<LayerId, QPoint>>& entries) {
      std::vector<LayerId> ids;
      ids.reserve(entries.size());
      for (const auto& entry : entries) {
        ids.push_back(entry.first);
      }
      return ids;
    };
    const auto masks = moving_masks_for(ids_of(mask_deltas), ids_of(moves));
    for (const auto& [id, delta] : mask_deltas) {
      const auto mask = std::find_if(masks.begin(), masks.end(),
                                     [id = id](const MovingMask& candidate) { return candidate.id == id; });
      auto* layer = document_->find_layer(id);
      if (delta.isNull() || mask == masks.end() || layer == nullptr) {
        continue;
      }
      dirty += moving_masks_dirty_region({*mask}, QPoint(), delta);
      patchy::translate_moved_layer_metadata(*layer, delta.x(), delta.y(), document_->width(), document_->height());
    }
  }
  for (const auto& [id, delta] : moves) {
    auto* layer = document_->find_layer(id);
    if (layer == nullptr) {
      continue;
    }
    const auto old_bounds = layer->bounds();
    dirty += ancestor_padded(id, layer_bounds_with_effects(*layer, old_bounds));
    auto bounds = old_bounds;
    bounds.x += delta.x();
    bounds.y += delta.y();
    layer->set_bounds(bounds);
    patchy::translate_moved_layer_metadata(*layer, delta.x(), delta.y(), document_->width(), document_->height());
    if (move_layer_requires_smart_filter_rerender(*layer) &&
        (!smart_object_transform_render_callback_ ||
         !smart_object_transform_render_callback_(id))) {
      if (rollback_document.has_value()) {
        *document_ = std::move(*rollback_document);
      }
      return dirty;
    }
    layer = document_->find_layer(id);
    if (layer != nullptr) {
      dirty += ancestor_padded(id, layer_bounds_with_effects(*layer, layer->bounds()));
    }
  }
  if (rerender_smart_filters && rollback_document.has_value()) {
    auto committed_document = *document_;
    *document_ = std::move(*rollback_document);
    if (record_history) {
      notify_before_edit(undo_label, edit_run_token);
    }
    *document_ = std::move(committed_document);
  }
  return dirty;
}

}  // namespace patchy::ui
