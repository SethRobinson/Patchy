// The Wayland drag rule (docs/interactive-previews-drag-coalescing.md, "Rule for new drags"):
// Wayland and pens deliver every pointer motion, so the moves of a drag or a hover that wait in
// the queue are applied as one. Every canvas tool from a mouse and from a pen, the drags the
// November 2026 audit fixed (Path Select's transform box, Mixer Brush and Pattern Stamp strokes,
// the Type tool's box handles), the controls of the panels and dialogs, and the guards that make a
// new drag say how it keeps up.
#include "core/layer_metadata.hpp"
#include "core/liquify.hpp"
#include "ui/angle_dial.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/curves_editor.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/filter_gallery_controls.hpp"
#include "ui/liquify_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/ruler_tool.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStyleOptionSlider>
#include <QTabletEvent>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;

void post_move(QWidget& widget, QPoint position, QPoint global) {
  QApplication::postEvent(&widget, new QMouseEvent(QEvent::MouseMove, QPointF(position), QPointF(global),
                                                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier));
}

void deliver_move(QWidget& widget, QPoint position, QPoint global) {
  QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(global), Qt::NoButton, Qt::LeftButton,
                    Qt::NoModifier);
  QApplication::sendEvent(&widget, &event);
}

void ui_canvas_frame_paced_pan_applies_latest_position_and_flushes_release() {
  CanvasWidget::set_zoom_animation_driver_for_testing(CanvasWidget::ZoomAnimationDriver::WindowUpdates);
  const auto restore_driver = qScopeGuard([] { CanvasWidget::set_zoom_animation_driver_for_testing(std::nullopt); });
  patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
  CanvasWidget canvas;
  canvas.resize(500, 400);
  canvas.set_document(&document);
  canvas.center_document_in_view();
  canvas.set_tool(CanvasTool::Pan);
  canvas.set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
  canvas.show();
  QApplication::processEvents();
  const auto origin = canvas.widget_position_for_document_point(QPoint());
  const QPoint start(200, 150);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  const auto move = [&](QPoint delta) {
    const auto position = start + delta;
    deliver_move(canvas, position, canvas.mapToGlobal(position));
  };
  move(QPoint(10, 4));
  move(QPoint(30, 12));
  CHECK(canvas.widget_position_for_document_point(QPoint()) == origin);
  QEvent frame(QEvent::UpdateRequest);
  QApplication::sendEvent(canvas.windowHandle(), &frame);
  CHECK(canvas.widget_position_for_document_point(QPoint()) == origin + QPoint(30, 12));
  move(QPoint(-15, 6));
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(-15, 6), Qt::LeftButton, Qt::NoButton);
  CHECK(canvas.widget_position_for_document_point(QPoint()) == origin + QPoint(-15, 6));
  QApplication::sendEvent(canvas.windowHandle(), &frame);
  CHECK(canvas.widget_position_for_document_point(QPoint()) == origin + QPoint(-15, 6));

  // A turn beyond the pan limit must come back from the same constrained view
  // even when both positions arrive between frames.
  const auto turn_at_limit = [&](CanvasWidget::DragMoveCoalescing mode) {
    canvas.center_document_in_view();
    canvas.set_drag_move_coalescing_for_testing(mode);
    send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    move(QPoint(1600, 0));
    move(QPoint(1560, 0));
    send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(1560, 0), Qt::LeftButton, Qt::NoButton);
    return canvas.widget_position_for_document_point(QPoint());
  };
  const auto plain = turn_at_limit(CanvasWidget::DragMoveCoalescing::Off);
  CHECK(turn_at_limit(CanvasWidget::DragMoveCoalescing::AllMoves) == plain);
}

const patchy::PathAnchor& first_anchor(patchy::Document& document, patchy::LayerId id) {
  const auto* layer = std::as_const(document).find_layer(id);
  static const patchy::PathAnchor none{};
  if (layer == nullptr || layer->vector_shape() == nullptr || layer->vector_shape()->path.subpaths.empty() ||
      layer->vector_shape()->path.subpaths[0].anchors.empty()) {
    CHECK(false);
    return none;
  }
  return layer->vector_shape()->path.subpaths[0].anchors[0];
}

// Path Select's transform box (Ctrl+T with a path tool) re-rasterized the shape layer for every
// move, so on Wayland the box and the fill fell seconds behind the pointer on a large shape. Its
// moves now coalesce like a Path Select drag's (GitHub #678): queued moves apply once at the latest
// position, a move recorded right before the release still lands, and the session commits as one
// undo step.
void ui_path_transform_drag_coalesces_queued_moves() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  canvas->set_tool(CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  if (radius_spin != nullptr) {
    radius_spin->setValue(0);
  }
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 220)));
  QApplication::processEvents();
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  if (!active.has_value()) {
    return;
  }
  const auto layer_id = *active;
  canvas->set_snap_enabled(false);
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  const auto click = canvas->widget_position_for_document_point(QPoint(200, 100));
  drag(*canvas, click, click);
  QApplication::processEvents();
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->path_transform_active());
  if (!canvas->path_transform_active()) {
    return;
  }
  const auto anchor_x = first_anchor(document, layer_id).anchor_x;
  const auto anchor_y = first_anchor(document, layer_id).anchor_y;
  canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
  const auto diagnostics = [canvas] { return canvas->render_cache_diagnostics(); };
  const auto start = canvas->widget_position_for_document_point(QPoint(200, 160));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  const auto before = diagnostics();
  for (int move = 1; move <= 30; ++move) {
    const auto position = start + QPoint(move, 0);
    post_move(*canvas, position, canvas->mapToGlobal(position));
  }
  QApplication::processEvents();
  QApplication::processEvents();
  QApplication::processEvents();
  const auto after = diagnostics();
  // The first move applied at once, the other 29 waited for the pass end, which applied the latest.
  CHECK(after.drag_moves_coalesced - before.drag_moves_coalesced == 29);
  std::printf("[INFO] path transform: %d rerasters for 30 queued moves\n",
              after.path_drag_rerasters - before.path_drag_rerasters);
  CHECK(after.path_drag_rerasters - before.path_drag_rerasters <= 2);
  CHECK(std::abs(first_anchor(document, layer_id).anchor_x - (anchor_x + 30.0)) < 1.0);
  const auto end = start + QPoint(45, 12);
  deliver_move(*canvas, end - QPoint(3, 0), canvas->mapToGlobal(end - QPoint(3, 0)));  // applied, opens a pass
  deliver_move(*canvas, end, canvas->mapToGlobal(end));                                // recorded
  CHECK(diagnostics().drag_moves_coalesced - before.drag_moves_coalesced == 30);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  canvas->commit_path_transform();
  QApplication::processEvents();
  CHECK(!canvas->path_transform_active());
  CHECK(std::abs(first_anchor(document, layer_id).anchor_x - (anchor_x + 45.0)) < 1.0);
  CHECK(std::abs(first_anchor(document, layer_id).anchor_y - (anchor_y + 12.0)) < 1.0);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(std::abs(first_anchor(document, layer_id).anchor_x - anchor_x) < 0.5);
}

// Mixer Brush and Pattern Stamp strokes painted every queued move one by one; they now coalesce
// like Brush and Clone strokes (GitHub #597, #677), keeping every recorded position as a folded
// sample, so a queued stroke paints the same bytes as one whose moves arrive one by one.
void ui_mixer_and_pattern_stamp_strokes_coalesce_queued_moves_and_keep_bytes() {
  for (const auto tool : {CanvasTool::MixerBrush, CanvasTool::PatternStamp}) {
    struct Result {
      std::vector<std::uint8_t> bytes;
      int coalesced{0};
    };
    const auto paint = [tool](bool queued) {
      constexpr int kWidth = 700;
      constexpr int kHeight = 500;
      auto pixels = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
      for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
          auto* px = pixels.pixel(x, y);
          px[0] = static_cast<std::uint8_t>((x * 7 + y * 3) % 256);
          px[1] = static_cast<std::uint8_t>((y * 5) % 256);
          px[2] = static_cast<std::uint8_t>(((x ^ y) * 11) % 256);
        }
      }
      patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
      const auto layer_id = document.add_pixel_layer("Photo", std::move(pixels)).id();
      CanvasWidget canvas;
      canvas.resize(480, 360);
      canvas.set_document(&document);
      canvas.set_zoom(0.5);
      canvas.set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                         : CanvasWidget::DragMoveCoalescing::Off);
      canvas.show();
      QApplication::processEvents();
      canvas.set_tool(tool);
      if (tool == CanvasTool::PatternStamp) {
        patchy::PatternResource pattern;
        pattern.id = "drag-coalescing-test";
        pattern.name = "Checks";
        pattern.tile = solid_pixels(16, 16, patchy::PixelFormat::rgba8(), QColor(240, 200, 40));
        fill_pixel_rect(pattern.tile, QRect(0, 0, 8, 8), QColor(20, 60, 200));
        fill_pixel_rect(pattern.tile, QRect(8, 8, 8, 8), QColor(20, 60, 200));
        canvas.set_pattern_stamp_pattern(pattern);
      }
      canvas.set_primary_color(QColor(30, 90, 200));
      canvas.set_brush_size(61);
      canvas.set_brush_softness(50);
      canvas.set_brush_opacity(100);
      canvas.set_brush_flow(100);
      canvas.set_brush_build_up(false);
      const auto widget_point = [&canvas](QPointF document_point) {
        return canvas.widget_position_for_document_point(document_point.toPoint());
      };
      std::vector<QPointF> path;
      for (int index = 0; index <= 90; ++index) {
        const auto t = static_cast<double>(index);
        const auto travel = std::fmod(14.0 * t, 800.0);
        path.emplace_back(100.0 + (travel < 400.0 ? travel : 800.0 - travel), 100.0 + 3.0 * t);
      }
      for (int wait = 0; wait < 200 && !canvas.render_settled(); ++wait) {
        canvas.repaint();
        QApplication::processEvents();
      }
      const auto before = canvas.render_cache_diagnostics();
      send_mouse(canvas, QEvent::MouseButtonPress, widget_point(path.front()), Qt::LeftButton, Qt::LeftButton);
      for (std::size_t index = 1; index < path.size(); ++index) {
        const auto position = widget_point(path[index]);
        if (queued) {
          // Queued as a window system queues them, in bursts of nine per event-loop pass.
          post_move(canvas, position, canvas.mapToGlobal(position));
          if (index % 9 == 0) {
            QApplication::processEvents();
          }
        } else {
          deliver_move(canvas, position, canvas.mapToGlobal(position));
        }
      }
      QApplication::processEvents();
      QApplication::processEvents();
      send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(path.back()), Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      Result result;
      const auto bytes = std::as_const(*document.find_layer(layer_id)).pixels().data();
      result.bytes.assign(bytes.begin(), bytes.end());
      result.coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced - before.drag_moves_coalesced;
      return result;
    };
    const auto sent = paint(false);
    const auto queued = paint(true);
    std::printf("[INFO] %s stroke: %d moves coalesced\n",
                tool == CanvasTool::MixerBrush ? "Mixer Brush" : "Pattern Stamp", queued.coalesced);
    CHECK(sent.coalesced == 0);
    CHECK(queued.coalesced > 0);
    CHECK(queued.bytes == sent.bytes);
  }
}

// The Type tool's box handles re-laid out the whole story for every move, so on Wayland a resize
// of a long paragraph stood still and then jumped. The handles' moves now coalesce through the
// widget drag coalescing (defer_widget_drag_move: MainWindow's filter handles them): a burst of
// moves resizes once, at the latest position, the release applies a move recorded right before
// it, and the box ends where the same moves applied one by one leave it.
void ui_text_box_resize_drag_coalesces_queued_moves() {
  struct Result {
    int coalesced{0};
    int width_after_burst{0};
    int width_after_release{0};
    int start_width{0};
  };
  const auto run = [](bool queued) {
    Result result;
    patchy::ui::MainWindow window;
    show_window(window);  // a 1024 x 768 document
    window.set_cli_automation_mode(true);  // Match --run-script's missing-font substitution on Linux.
    auto* canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    QApplication::processEvents();
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    QApplication::processEvents();
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(40, 40)),
         canvas->widget_position_for_document_point(QPoint(400, 240)));
    process_events_for(150);
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return result;
    }
    editor->setPlainText(QStringLiteral("The quick brown fox jumps over the lazy dog. ").repeated(6));
    process_events_for(150);
    auto* handle =
        canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleRight"), Qt::FindDirectChildrenOnly);
    CHECK(handle != nullptr && handle->isVisible());
    if (handle == nullptr) {
      return result;
    }
    editor->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto width = [editor] { return editor->property("patchy.documentTextWidth").toInt(); };
    result.start_width = width();
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
    // Pressed and dragged on the canvas at the handle, as the side-handle tests drive it.
    const auto start = handle->geometry().center();
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
    // Sent, not posted: the coalescing's AllMoves switch records sent moves too, and a move posted
    // behind the handle's first preview would find the session re-laid out under it.
    for (int move = 1; move <= 30; ++move) {
      const auto position = start + QPoint(move * 3, 0);
      deliver_move(*canvas, position, canvas->mapToGlobal(position));
    }
    // The handle's preview lands after its moves (schedule_text_editor_preview), so the box is
    // read once that has settled.
    process_events_for(150);
    result.width_after_burst = width();
    const auto end = start + QPoint(130, 0);
    deliver_move(*canvas, end - QPoint(4, 0), canvas->mapToGlobal(end - QPoint(4, 0)));  // applied, opens a pass
    deliver_move(*canvas, end, canvas->mapToGlobal(end));                                // recorded when queued
    result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
    send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    process_events_for(50);
    result.width_after_release = width();
    return result;
  };
  const auto sent = run(false);
  const auto queued = run(true);
  std::printf("[INFO] text box: width %d, then %d/%d after the burst sent/queued, %d/%d after the release, "
              "%d coalesced\n",
              sent.start_width, sent.width_after_burst, queued.width_after_burst, sent.width_after_release,
              queued.width_after_release, queued.coalesced);
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced == 30);  // 29 of the burst, and the move right before the release
  CHECK(sent.width_after_burst > sent.start_width + 60);
  CHECK(queued.width_after_burst == sent.width_after_burst);
  CHECK(queued.width_after_release == sent.width_after_release);
  CHECK(sent.width_after_release > sent.width_after_burst + 20);
}

// Selecting text with the mouse in an open Type session (GitHub #778, follow-up 3). Each step
// of the drag lays the caret and highlight out again and syncs the options bar, and the Type
// tool's hover walks every text layer and shape for its cursor: on Wayland the queued moves of
// a fast mouse added to the seconds of pointer work on a page of 375 layers. A drag inside the
// open line, the drag that follows the press that opened the line, and the hover now apply the
// newest move of each pass, and so does a drag on the overlay a turned or transformed line
// edits through; the release applies a move recorded right before it, and the
// selection ends where the same moves applied one by one leave it.
void ui_text_selection_drags_coalesce_queued_moves() {
  struct Result {
    int coalesced{0};
    int selected_after_burst{0};
    int selected_after_release{0};
    int entry_coalesced{0};
    int entry_selected_after_burst{0};
    int entry_selected_after_release{0};
    int hover_coalesced{0};
    int overlay_coalesced{0};
    int overlay_selected_after_burst{0};
    int overlay_selected_after_release{0};
  };
  const auto run = [](bool queued) {
    Result result;
    patchy::ui::MainWindow window;
    show_window(window);  // a 1024 x 768 document
    window.set_cli_automation_mode(true);  // Match --run-script's missing-font substitution on Linux.
    auto* canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    QApplication::processEvents();
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    QApplication::processEvents();
    MainWindowTestAccess::add_text_at(window, QPoint(60, 120));
    process_events_for(150);
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return result;
    }
    editor->setPlainText(QStringLiteral("The quick brown fox jumps over the lazy dog"));
    process_events_for(150);
    editor->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto selected = [&canvas] {
      const auto* open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
      return open == nullptr ? -1 : open->textCursor().selectionEnd() - open->textCursor().selectionStart();
    };
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    canvas->set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                        : CanvasWidget::DragMoveCoalescing::Default);
    const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });

    // 1. A drag inside the open line.
    {
      auto* viewport = editor->viewport();
      const int row = viewport->height() / 2;
      const QPoint start(3, row);
      send_mouse(*viewport, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
      const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
      // Sent, not posted: the AllMoves switch records sent moves too.
      for (int move = 1; move <= 30; ++move) {
        const auto position = start + QPoint(move * 5, 0);
        deliver_move(*viewport, position, viewport->mapToGlobal(position));
      }
      process_events_for(50);
      result.selected_after_burst = selected();
      const auto end = start + QPoint(220, 0);
      deliver_move(*viewport, end - QPoint(30, 0), viewport->mapToGlobal(end - QPoint(30, 0)));  // applied
      deliver_move(*viewport, end, viewport->mapToGlobal(end));                                  // recorded when queued
      result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
      send_mouse(*viewport, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
      process_events_for(50);
      result.selected_after_release = selected();
    }
    send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
    process_events_for(200);
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

    // 2. The Type tool's hover over the page.
    const auto diagnostics = [canvas] { return canvas->render_cache_diagnostics(); };
    {
      const auto before = diagnostics().drag_moves_coalesced;
      for (int move = 1; move <= 30; ++move) {
        const QPoint position(300 + move * 4, 400);
        QMouseEvent hover(QEvent::MouseMove, QPointF(position), QPointF(canvas->mapToGlobal(position)), Qt::NoButton,
                          Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &hover);
      }
      process_events_for(30);
      result.hover_coalesced = diagnostics().drag_moves_coalesced - before;
    }

    // 3. A press on the closed line opens it, and the drag that follows selects from the caret
    // the press placed. Those moves go to the canvas.
    {
      const auto& document = std::as_const(MainWindowTestAccess::document(window));
      const patchy::Layer* text = nullptr;
      for (const auto& layer : document.layers()) {
        if (patchy::layer_is_text(layer)) {
          text = &layer;
        }
      }
      CHECK(text != nullptr);
      if (text == nullptr) {
        return result;
      }
      const auto bounds = text->bounds();
      const auto start =
          canvas->widget_position_for_document_point(QPoint(bounds.x + 3, bounds.y + bounds.height / 2));
      canvas->setFocus(Qt::MouseFocusReason);
      QApplication::processEvents();
      send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
      const auto before = diagnostics().drag_moves_coalesced;
      for (int move = 1; move <= 30; ++move) {
        const auto position = start + QPoint(move * 5, 0);
        deliver_move(*canvas, position, canvas->mapToGlobal(position));
      }
      process_events_for(50);
      result.entry_selected_after_burst = selected();
      const auto end = start + QPoint(220, 0);
      deliver_move(*canvas, end - QPoint(30, 0), canvas->mapToGlobal(end - QPoint(30, 0)));  // applied
      deliver_move(*canvas, end, canvas->mapToGlobal(end));                                  // recorded when queued
      result.entry_coalesced = diagnostics().drag_moves_coalesced - before;
      send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
      process_events_for(50);
      result.entry_selected_after_release = selected();
      if (auto* open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); open != nullptr) {
        send_key(*open, Qt::Key_Return, Qt::ControlModifier);
        process_events_for(200);
      }
    }

    // 4. The same line in a turned view, where the session edits through its overlay and
    // MainWindow's filter hands the overlay every move of the drag.
    {
      std::optional<patchy::LayerId> text_id;
      patchy::Rect bounds{};
      for (const auto& layer : std::as_const(MainWindowTestAccess::document(window)).layers()) {
        if (patchy::layer_is_text(layer)) {
          text_id = layer.id();
          bounds = layer.bounds();
        }
      }
      CHECK(text_id.has_value());
      if (!text_id.has_value()) {
        return result;
      }
      canvas->set_view_rotation(4.0);
      process_events_for(100);
      MainWindowTestAccess::edit_text_layer(window, *text_id);
      process_events_for(200);
      auto* open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
      auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
      CHECK(open != nullptr && overlay != nullptr && overlay->isVisible());
      if (open == nullptr || overlay == nullptr) {
        return result;
      }
      // Well inside the line: the first pixels inside the box's left edge are its resize band.
      const auto at = [&](int dx) {
        return canvas->widget_position_for_document_point(QPoint(bounds.x + 40 + dx, bounds.y + bounds.height / 2));
      };
      const auto on_overlay = [&](QPoint canvas_point) { return overlay->mapFrom(canvas, canvas_point); };
      CHECK(canvas->childAt(at(0)) == overlay);  // the overlay is what a pointer on the line hits
      send_mouse(*overlay, QEvent::MouseButtonPress, on_overlay(at(0)), Qt::LeftButton, Qt::LeftButton);
      const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
      for (int move = 1; move <= 30; ++move) {
        deliver_move(*overlay, on_overlay(at(move * 5)), canvas->mapToGlobal(at(move * 5)));
      }
      process_events_for(50);
      result.overlay_selected_after_burst = selected();
      deliver_move(*overlay, on_overlay(at(190)), canvas->mapToGlobal(at(190)));  // applied
      deliver_move(*overlay, on_overlay(at(220)), canvas->mapToGlobal(at(220)));  // recorded when queued
      result.overlay_coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
      send_mouse(*overlay, QEvent::MouseButtonRelease, on_overlay(at(220)), Qt::LeftButton, Qt::NoButton);
      process_events_for(50);
      result.overlay_selected_after_release = selected();
      send_key(*open, Qt::Key_Return, Qt::ControlModifier);
      process_events_for(200);
      canvas->set_view_rotation(0.0);
      process_events_for(50);
    }
    return result;
  };
  const auto sent = run(false);
  const auto queued = run(true);
  std::printf("[INFO] text selection drag: %d/%d characters after the burst sent/queued, %d/%d after the release, "
              "%d coalesced\n",
              sent.selected_after_burst, queued.selected_after_burst, sent.selected_after_release,
              queued.selected_after_release, queued.coalesced);
  std::printf("[INFO] press-and-drag on a closed line: %d/%d after the burst, %d/%d after the release, %d coalesced; "
              "hover: %d of 30 moves coalesced\n",
              sent.entry_selected_after_burst, queued.entry_selected_after_burst, sent.entry_selected_after_release,
              queued.entry_selected_after_release, queued.entry_coalesced, queued.hover_coalesced);
  std::printf("[INFO] selection drag on the overlay of a turned view: %d/%d after the burst, %d/%d after the release, "
              "%d coalesced\n",
              sent.overlay_selected_after_burst, queued.overlay_selected_after_burst,
              sent.overlay_selected_after_release, queued.overlay_selected_after_release, queued.overlay_coalesced);
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced == 30);  // 29 of the burst, and the move right before the release
  CHECK(sent.selected_after_burst > 5);
  CHECK(queued.selected_after_burst == sent.selected_after_burst);
  CHECK(sent.selected_after_release > sent.selected_after_burst);
  CHECK(queued.selected_after_release == sent.selected_after_release);
  CHECK(sent.hover_coalesced == 0);
  CHECK(queued.hover_coalesced == 29);
  CHECK(sent.entry_coalesced == 0);
  CHECK(queued.entry_coalesced == 30);
  CHECK(sent.entry_selected_after_burst > 5);
  CHECK(queued.entry_selected_after_burst == sent.entry_selected_after_burst);
  CHECK(sent.entry_selected_after_release > sent.entry_selected_after_burst);
  CHECK(queued.entry_selected_after_release == sent.entry_selected_after_release);
  CHECK(sent.overlay_coalesced == 0);
  CHECK(queued.overlay_coalesced == 30);
  CHECK(sent.overlay_selected_after_burst > 2);
  CHECK(queued.overlay_selected_after_burst == sent.overlay_selected_after_burst);
  CHECK(sent.overlay_selected_after_release > sent.overlay_selected_after_burst);
  CHECK(queued.overlay_selected_after_release == sent.overlay_selected_after_release);
}

// The Type box's corner rotate zones (#684 follow-up) re-render the turned preview per move: a
// burst of moves turns once, at the latest position, the release applies a move recorded right
// before it, and the box ends at the angle the same moves applied one by one leave it.
void ui_text_box_rotate_drag_coalesces_queued_moves() {
  struct Result {
    int coalesced{0};
    double turn_after_burst{0.0};
    double turn_after_release{0.0};
  };
  const auto turn_of = [](QTextEdit& editor) {
    const auto transform =
        patchy::parse_layer_affine_transform(editor.property("patchy.textTransformOverride").toString().toStdString());
    return transform.has_value() ? std::atan2((*transform)[1], (*transform)[0]) * 180.0 / 3.14159265358979323846
                                 : 0.0;
  };
  const auto run = [&](bool queued) {
    Result result;
    patchy::ui::MainWindow window;
    show_window(window);  // a 1024 x 768 document
    window.set_cli_automation_mode(true);
    auto* canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    QApplication::processEvents();
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    QApplication::processEvents();
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(200, 200)),
         canvas->widget_position_for_document_point(QPoint(560, 400)));
    process_events_for(150);
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return result;
    }
    editor->setPlainText(QStringLiteral("The quick brown fox jumps over the lazy dog. ").repeated(6));
    process_events_for(150);
    editor->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto frame = editor->geometry();
    const QPointF center(frame.left() + frame.width() / 2.0, frame.top() + frame.height() / 2.0);
    const QPoint start = QPoint(frame.right() + 1, frame.bottom() + 1) + QPoint(14, 14);
    const auto at = [&](double degrees) {
      const auto radians = degrees * 3.14159265358979323846 / 180.0;
      const auto offset = QPointF(start) - center;
      return (center + QPointF(offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
                               offset.x() * std::sin(radians) + offset.y() * std::cos(radians)))
          .toPoint();
    };
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
    for (int move = 1; move <= 30; ++move) {
      const auto position = at(move * 1.0);
      deliver_move(*canvas, position, canvas->mapToGlobal(position));
    }
    process_events_for(150);
    result.turn_after_burst = turn_of(*editor);
    deliver_move(*canvas, at(38.0), canvas->mapToGlobal(at(38.0)));  // applied, opens a pass
    deliver_move(*canvas, at(40.0), canvas->mapToGlobal(at(40.0)));  // recorded when queued
    result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
    send_mouse(*canvas, QEvent::MouseButtonRelease, at(40.0), Qt::LeftButton, Qt::NoButton);
    process_events_for(50);
    result.turn_after_release = turn_of(*editor);
    return result;
  };
  const auto sent = run(false);
  const auto queued = run(true);
  std::printf("[INFO] text box turn: %.2f/%.2f after the burst sent/queued, %.2f/%.2f after the release, "
              "%d coalesced\n",
              sent.turn_after_burst, queued.turn_after_burst, sent.turn_after_release, queued.turn_after_release,
              queued.coalesced);
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced == 30);  // 29 of the burst, and the move right before the release
  CHECK(std::abs(sent.turn_after_burst - 30.0) < 2.0);
  CHECK(std::abs(queued.turn_after_burst - sent.turn_after_burst) < 0.01);
  CHECK(std::abs(queued.turn_after_release - sent.turn_after_release) < 0.01);
  CHECK(std::abs(sent.turn_after_release - 40.0) < 2.0);
}

// A marquee drag (it rebuilds the selection per move), the Magnetic Lasso's hover trace (an edge
// search per move), panning, view rotation, the scrubby zoom and the Hand's Alt drag zoom and
// Shift drag turn (each re-lays out the view) apply only the newest move of each event-loop pass, and stand where the
// same moves sent one by one leave them. The Magnetic Lasso's anchors depend on the moves it
// solved, so it checks that its moves coalesce and that a click after the burst lands where the
// pointer is.
void ui_view_and_selection_drags_coalesce_queued_moves() {
  struct Case {
    const char* name;
    CanvasTool tool;
    bool hover;  // the gesture is a click, then moves with no button held
    std::vector<std::size_t> compared;  // the state entries the drag sets (see `state` below)
    Qt::KeyboardModifiers modifiers{Qt::NoModifier};  // held from the press to the release
  };
  // Rotation and zoom keep the view inside its pan limits at every step they take, so where the
  // canvas origin ends up depends on the steps; the angle and the zoom do not.
  const Case cases[] = {
      {"ellipse marquee", CanvasTool::EllipticalMarquee, false, {0, 1, 2, 3}},
      {"pan", CanvasTool::Pan, false, {4, 5}},
      {"rotate view", CanvasTool::RotateView, false, {7}},
      {"zoom scrub", CanvasTool::Zoom, false, {6}},
      {"hand zoom drag", CanvasTool::Pan, false, {6}, Qt::AltModifier},  // GitHub issue 865
      {"hand turn", CanvasTool::Pan, false, {7}, Qt::ShiftModifier},     // GitHub issue 875
      {"magnetic lasso", CanvasTool::MagneticLasso, true, {}},
  };
  for (const auto& entry : cases) {
    const auto run = [&entry](bool queued) {
      constexpr int kWidth = 1600;
      constexpr int kHeight = 1200;
      auto pixels = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(40, 40, 40, 255));
      fill_pixel_rect(pixels, QRect(500, 300, 600, 500), QColor(220, 220, 220));
      patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
      document.add_pixel_layer("Photo", std::move(pixels));
      CanvasWidget canvas;
      canvas.resize(640, 480);
      canvas.set_document(&document);
      canvas.set_zoom(0.25);
      canvas.set_zoom_scrubby(entry.tool == CanvasTool::Zoom);
      canvas.set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                         : CanvasWidget::DragMoveCoalescing::Off);
      canvas.show();
      QApplication::processEvents();
      canvas.set_tool(entry.tool);
      QApplication::processEvents();
      // Rotate View turns about the view centre and ignores the pointer near it, so its moves
      // follow an arc around the centre; the other drags move diagonally.
      const QPointF centre(canvas.width() / 2.0, canvas.height() / 2.0);
      const auto arc = [&centre](int step) {
        const auto radians = (-150.0 + 2.0 * step) * 3.14159265358979 / 180.0;
        return (centre + 150.0 * QPointF(std::cos(radians), std::sin(radians))).toPoint();
      };
      const auto rotating = entry.tool == CanvasTool::RotateView || entry.modifiers == Qt::ShiftModifier;
      const auto start = rotating ? arc(0) : canvas.widget_position_for_document_point(QPoint(600, 400));
      send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, entry.modifiers);
      if (entry.hover) {
        send_mouse(canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
      }
      QApplication::processEvents();
      const auto buttons = entry.hover ? Qt::NoButton : Qt::LeftButton;
      const auto before = canvas.render_cache_diagnostics().drag_moves_coalesced;
      QPoint position = start;
      for (int move = 1; move <= 30; ++move) {
        position = rotating ? arc(move) : start + QPoint(move * 4, move * 3);
        auto* event = new QMouseEvent(QEvent::MouseMove, QPointF(position), QPointF(canvas.mapToGlobal(position)),
                                      Qt::NoButton, buttons, entry.modifiers);
        if (queued) {
          QApplication::postEvent(&canvas, event);
        } else {
          QApplication::sendEvent(&canvas, event);
          delete event;
        }
      }
      QApplication::processEvents();
      QApplication::processEvents();
      QApplication::processEvents();
      const auto coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced - before;
      // Where the drag stands mid-gesture: the marquee, the view, the zoom, the rotation.
      const auto readout = canvas.selection_readout_rect().value_or(QRect());
      const auto origin = canvas.widget_position_f(QPointF(0.0, 0.0));
      std::vector<double> state{static_cast<double>(readout.x()),      static_cast<double>(readout.y()),
                                static_cast<double>(readout.width()),  static_cast<double>(readout.height()),
                                std::round(origin.x() * 100.0),        std::round(origin.y() * 100.0),
                                std::round(canvas.zoom() * 1.0e6),     std::round(canvas.view_rotation() * 1.0e4)};
      int anchors_before_click = 0;
      int anchors_after_click = 0;
      if (entry.hover) {
        anchors_before_click = canvas.magnetic_lasso_anchor_count();
        send_mouse(canvas, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
        send_mouse(canvas, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
        anchors_after_click = canvas.magnetic_lasso_anchor_count();
        send_key(canvas, Qt::Key_Escape);
      } else {
        send_mouse(canvas, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton, entry.modifiers);
      }
      QApplication::processEvents();
      return std::tuple{coalesced, state, anchors_after_click - anchors_before_click};
    };
    const auto [sent_coalesced, sent_state, sent_click] = run(false);
    const auto [queued_coalesced, queued_state, queued_click] = run(true);
    std::printf("[INFO] %s: %d of 30 queued moves coalesced\n", entry.name, queued_coalesced);
    CHECK(sent_coalesced == 0);
    CHECK(queued_coalesced == 29);
    if (entry.hover) {
      // The click flushed the recorded move first, then dropped its anchor there.
      CHECK(queued_click >= 1);
      CHECK(sent_click >= 1);
    } else {
      // Equal up to rounding: a scrub multiplies its zoom steps, the coalesced one takes them at once.
      CHECK(queued_state.size() == sent_state.size());
      for (const auto index : entry.compared) {
        if (std::abs(queued_state[index] - sent_state[index]) > 2.0) {
          std::printf("[INFO] %s: state %zu is %.0f queued, %.0f sent\n", entry.name, index, queued_state[index],
                      sent_state[index]);
          CHECK(false);
        }
      }
    }
  }
}

// Every canvas gesture, driven twice: once with its moves sent one by one, once with the same moves
// waiting in the queue, as Wayland and pens deliver them (discussion #883). The queue must be drained
// in one move, and everything the gesture leaves (pixels, selection, boxes, the view, the undo list,
// the picture on screen) must be what the moves sent one by one leave.
enum class Pointer { Mouse, Pen, Hover };

struct CanvasGesture {
  std::string name;
  CanvasTool tool{CanvasTool::Move};
  QPoint from{150, 130};  // document pixels
  QPoint to{560, 470};
  std::function<void(patchy::ui::MainWindow&, CanvasWidget&)> prepare{};  // after the tool is picked
  Qt::KeyboardModifiers modifiers{Qt::NoModifier};
  double bow{26.0};  // how far the moves swing off the straight line, in document pixels
  // A key pressed after the 15th move and let go after the 25th.
  int held_key{0};
  // The view keeps to its pan limits at every step a zoom or a turn takes, so where the document
  // lies afterwards depends on the steps; the zoom and the angle do not.
  bool steps_move_view{false};
  bool compare_after_release{true};
  int undo_steps{-1};  // how many undo steps the drag adds; -1: only that both ways add as many
};

struct GestureState {
  std::map<std::string, double> numbers;
  std::map<std::string, std::string> texts;
  QImage screen;
};

struct GestureResult {
  int coalesced{0};
  GestureState dragged;
  GestureState released;
};

std::string bytes_digest(std::span<const std::uint8_t> bytes) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const auto byte : bytes) {
    hash = (hash ^ byte) * 1099511628211ULL;
  }
  return std::to_string(hash);
}

GestureState gesture_state(patchy::ui::MainWindow& window, CanvasWidget& canvas) {
  GestureState state;
  for (int wait = 0; wait < 400; ++wait) {
    canvas.repaint();
    QApplication::processEvents();
    if (canvas.render_settled()) {
      break;
    }
  }
  auto& numbers = state.numbers;
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  numbers["width"] = document.width();
  numbers["height"] = document.height();
  numbers["guides"] = static_cast<double>(document.guides().size());
  for (std::size_t index = 0; index < document.guides().size(); ++index) {
    numbers["guide " + std::to_string(index)] = document.guides()[index].position_32;
  }
  numbers["undo steps"] = static_cast<double>(MainWindowTestAccess::active_session_undo_depth(window));
  numbers["zoom"] = canvas.zoom();
  numbers["view angle"] = canvas.view_rotation();
  const auto origin = canvas.widget_position_f(QPointF(0.0, 0.0));
  numbers["view x"] = origin.x();
  numbers["view y"] = origin.y();
  numbers["brush size"] = canvas.brush_size();
  if (const auto rect = canvas.crop_session_rect(); rect.has_value()) {
    numbers["crop left"] = rect->left();
    numbers["crop top"] = rect->top();
    numbers["crop width"] = rect->width();
    numbers["crop height"] = rect->height();
    numbers["crop angle"] = canvas.crop_session_angle();
  }
  if (const auto quad = canvas.perspective_crop_quad(); quad.has_value()) {
    for (std::size_t corner = 0; corner < 4; ++corner) {
      numbers["quad x" + std::to_string(corner)] = (*quad)[corner].x();
      numbers["quad y" + std::to_string(corner)] = (*quad)[corner].y();
    }
  }
  if (const auto line = canvas.ruler_line(); line.has_value()) {
    numbers["ruler x0"] = line->start.x();
    numbers["ruler y0"] = line->start.y();
    numbers["ruler x1"] = line->end.x();
    numbers["ruler y1"] = line->end.y();
  }
  for (int handle = 0; handle < canvas.warp_handle_count(); ++handle) {
    const auto position = canvas.warp_handle_document_position(handle);
    numbers["warp x" + std::to_string(handle)] = position.x();
    numbers["warp y" + std::to_string(handle)] = position.y();
  }
  std::string selection;
  for (const auto& rect : canvas.selected_document_region()) {
    selection += std::to_string(rect.x()) + ',' + std::to_string(rect.y()) + ',' + std::to_string(rect.width()) +
                 ',' + std::to_string(rect.height()) + ';';
  }
  state.texts["selection"] = bytes_digest(
      std::span(reinterpret_cast<const std::uint8_t*>(selection.data()), selection.size()));
  std::string outline;
  for (const auto& point : canvas.polygon_lasso_outline()) {
    outline += std::to_string(point.x()) + ',' + std::to_string(point.y()) + ';';
  }
  state.texts["lasso outline"] = outline;
  int index = 0;
  for (const auto& layer : document.layers()) {
    const auto bounds = layer.bounds();
    state.texts["layer " + std::to_string(index++)] =
        layer.name() + " at " + std::to_string(bounds.x) + ',' + std::to_string(bounds.y) + ' ' +
        std::to_string(bounds.width) + 'x' + std::to_string(bounds.height) + ' ' +
        bytes_digest(layer.pixels().data());
  }
  state.screen = canvas.grab().toImage();
  return state;
}

bool same_gesture_state(const GestureState& sent, const GestureState& queued, const CanvasGesture& gesture,
                        const std::string& when) {
  bool same = sent.numbers.size() == queued.numbers.size() && sent.texts.size() == queued.texts.size();
  if (!same) {
    std::printf("[INFO] %s: %zu and %zu values sent, %zu and %zu queued\n", when.c_str(), sent.numbers.size(),
                sent.texts.size(), queued.numbers.size(), queued.texts.size());
  }
  for (const auto& [name, value] : sent.numbers) {
    if (gesture.steps_move_view && name.starts_with("view ") && name != "view angle") {
      continue;
    }
    const auto found = queued.numbers.find(name);
    // A scrub multiplies its zoom steps, the coalesced one takes them at once: equal up to rounding.
    if (found == queued.numbers.end() || std::abs(found->second - value) > 1.0e-6 * std::max(1.0, std::abs(value))) {
      std::printf("[INFO] %s: %s is %.8g sent, %.8g queued\n", when.c_str(), name.c_str(), value,
                  found == queued.numbers.end() ? std::nan("") : found->second);
      same = false;
    }
  }
  for (const auto& [name, value] : sent.texts) {
    const auto found = queued.texts.find(name);
    if (found == queued.texts.end() || found->second != value) {
      std::printf("[INFO] %s: %s is \"%.120s\" sent, \"%.120s\" queued\n", when.c_str(), name.c_str(), value.c_str(),
                  found == queued.texts.end() ? "missing" : found->second.c_str());
      same = false;
    }
  }
  if (!gesture.steps_move_view && sent.screen != queued.screen) {
    const auto bounds = image_mismatch_bounds_rgba(sent.screen, queued.screen).value_or(QRect());
    std::printf("[INFO] %s: the pictures differ in %d,%d %dx%d\n", when.c_str(), bounds.x(), bounds.y(),
                bounds.width(), bounds.height());
    save_image_artifact("drag_coalescing_" + when + "_sent", sent.screen);
    save_image_artifact("drag_coalescing_" + when + "_queued", queued.screen);
    same = false;
  }
  return same;
}

GestureResult run_gesture(patchy::ui::MainWindow& window, const CanvasGesture& gesture, Pointer pointer, bool queued) {
  constexpr int kWidth = 800;
  constexpr int kHeight = 600;
  auto pixels = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      auto* px = pixels.pixel(x, y);
      // Broad patches with a little texture: the edge-following tools have edges to follow.
      const auto patch = (x / 160 + y / 120) % 2 == 0 ? 60 : 150;
      px[0] = static_cast<std::uint8_t>(patch + (x * 7 + y * 3) % 24);
      px[1] = static_cast<std::uint8_t>(patch + (y * 5) % 24);
      px[2] = static_cast<std::uint8_t>(80 + ((x ^ y) * 11) % 24);
    }
  }
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Photo", std::move(pixels));
  window.add_document_session(std::move(document), QStringLiteral("Gesture"));
  QApplication::processEvents();
  GestureResult result;
  auto* const canvas = require_canvas(window);
  canvas->set_selection_dash_offset_for_testing(0);
  canvas->set_zoom(0.75);
  canvas->center_document_in_view();
  canvas->set_primary_color(QColor(40, 90, 200));  // the last run's Eyedropper picked another
  canvas->set_tool(gesture.tool);
  QApplication::processEvents();
  if (gesture.prepare) {
    gesture.prepare(window, *canvas);
    QApplication::processEvents();
  }
  canvas->set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                      : CanvasWidget::DragMoveCoalescing::Off);
  // Fixed before the first move: a pan or a zoom moves the document under the pointer.
  const auto from = canvas->widget_position_f(QPointF(gesture.from));
  const auto to = canvas->widget_position_f(QPointF(gesture.to));
  const auto line = to - from;
  const auto length = std::max(1.0, std::hypot(line.x(), line.y()));
  const auto bow = gesture.bow * canvas->zoom();
  const auto at = [&](int step) {
    const auto t = step / 40.0;
    const auto swing = bow * std::sin(step * 0.7) * (step == 0 ? 0.0 : 1.0);
    return (from + line * t + QPointF(-line.y(), line.x()) / length * swing).toPoint();
  };
  const auto deliver = [&](QEvent* event, bool post) {
    if (post) {
      QApplication::postEvent(canvas, event);
      return;
    }
    QApplication::sendEvent(canvas, event);
    delete event;
  };
  const auto buttons = pointer == Pointer::Hover ? Qt::MouseButtons(Qt::NoButton) : Qt::MouseButtons(Qt::LeftButton);
  auto modifiers = gesture.modifiers;
  const auto move = [&](int step, bool post) {
    const auto position = at(step);
    const QPointF global(canvas->mapToGlobal(position));
    if (pointer == Pointer::Pen) {
      const auto& device = tablet_test_device(QPointingDevice::PointerType::Pen,
                                              QInputDevice::Capability::Position | QInputDevice::Capability::Pressure);
      deliver(new QTabletEvent(QEvent::TabletMove, &device, QPointF(position), global, 0.6, 0.0F, 0.0F, 0.0F, 0.0,
                               0.0F, modifiers, Qt::NoButton, buttons),
              post);
    } else {
      deliver(new QMouseEvent(QEvent::MouseMove, QPointF(position), global, Qt::NoButton, buttons, modifiers), post);
    }
  };
  const auto button = [&](bool press, int step) {
    if (pointer == Pointer::Pen) {
      send_tablet(*canvas, press ? QEvent::TabletPress : QEvent::TabletRelease, at(step), press ? 0.6 : 0.0,
                  Qt::LeftButton, press ? Qt::LeftButton : Qt::NoButton, modifiers);
    } else if (pointer == Pointer::Mouse) {
      send_mouse(*canvas, press ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, at(step), Qt::LeftButton,
                 press ? Qt::LeftButton : Qt::NoButton, modifiers);
    }
  };
  button(true, 0);
  QApplication::processEvents();
  const auto before = canvas->render_cache_diagnostics().drag_moves_coalesced;
  for (int step = 1; step <= 30; ++step) {
    move(step, queued);
    if (gesture.held_key != 0 && (step == 15 || step == 25)) {
      deliver(new QKeyEvent(step == 15 ? QEvent::KeyPress : QEvent::KeyRelease, gesture.held_key, modifiers), queued);
    }
  }
  for (int pass = 0; pass < 4; ++pass) {
    QApplication::processEvents();
  }
  result.coalesced = canvas->render_cache_diagnostics().drag_moves_coalesced - before;
  result.dragged = gesture_state(window, *canvas);
  if (pointer != Pointer::Hover) {
    // One move applied, one only recorded, then the release right behind it.
    move(35, false);
    move(40, false);
    button(false, 40);
    QApplication::processEvents();
    if (gesture.compare_after_release) {
      result.released = gesture_state(window, *canvas);
    }
  }
  send_key(*canvas, Qt::Key_Escape);
  if (pointer == Pointer::Pen) {
    const auto& device = tablet_test_device(QPointingDevice::PointerType::Pen, QInputDevice::Capability::Pressure);
    QTabletEvent leave(QEvent::TabletLeaveProximity, &device, QPointF(at(40)), QPointF(at(40)), 0.0, 0.0F, 0.0F, 0.0F,
                       0.0, 0.0F, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
    QApplication::sendEvent(qApp, &leave);
  }
  QApplication::processEvents();
  return result;
}

void check_gestures(const std::vector<CanvasGesture>& gestures, const std::vector<Pointer>& pointers) {
  patchy::ui::MainWindow window;
  show_window(window);
  int failed = 0;
  for (const auto& gesture : gestures) {
    for (const auto pointer : pointers) {
      const auto* const kind = pointer == Pointer::Mouse ? "mouse" : pointer == Pointer::Pen ? "pen" : "hover";
      const auto name = gesture.name + "_" + kind;
      const auto sent = run_gesture(window, gesture, pointer, false);
      const auto queued = run_gesture(window, gesture, pointer, true);
      bool good = sent.coalesced == 0 && queued.coalesced == 29;
      good = same_gesture_state(sent.dragged, queued.dragged, gesture, name + "_dragged") && good;
      if (pointer != Pointer::Hover && gesture.compare_after_release) {
        good = same_gesture_state(sent.released, queued.released, gesture, name + "_released") && good;
        const auto steps =
            static_cast<int>(queued.released.numbers.at("undo steps") - queued.dragged.numbers.at("undo steps"));
        if (gesture.undo_steps >= 0 && steps != gesture.undo_steps) {
          std::printf("[INFO] %s: %d undo steps\n", name.c_str(), steps);
          good = false;
        }
      }
      std::printf("[INFO] %s: %d of 30 queued moves coalesced%s\n", name.c_str(), queued.coalesced,
                  good ? "" : ", WRONG");
      failed += good ? 0 : 1;
    }
  }
  CHECK(failed == 0);
}

void set_source_with_alt_click(patchy::ui::MainWindow&, CanvasWidget& canvas) {
  const auto source = canvas.widget_position_for_document_point(QPoint(620, 200));
  send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
}

// Every tool there is, with the plain drag and the plain hover it answers. A new tool runs here too:
// the loop walks the enum.
std::vector<CanvasGesture> gesture_of_every_tool() {
  std::vector<CanvasGesture> gestures;
  for (int value = 0; value <= static_cast<int>(CanvasTool::SelectionBrush); ++value) {
    const auto tool = static_cast<CanvasTool>(value);
    CanvasGesture gesture;
    gesture.name = "tool" + std::to_string(value);
    gesture.tool = tool;
    switch (tool) {
      case CanvasTool::MagneticLasso:
        // Its trace runs between clicks and its anchors follow the moves it solved
        // (ui_view_and_selection_drags_coalesce_queued_moves).
        continue;
      case CanvasTool::Clone:
      case CanvasTool::Healing:
        gesture.prepare = set_source_with_alt_click;
        break;
      case CanvasTool::RotateView:
      case CanvasTool::Pan:
        gesture.steps_move_view = tool == CanvasTool::RotateView;
        break;
      case CanvasTool::Zoom:
        gesture.steps_move_view = true;
        gesture.prepare = [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_zoom_scrubby(true); };
        break;
      case CanvasTool::Text:
      case CanvasTool::TypeMask:
        gesture.compare_after_release = false;  // opens the text editor, with its blinking caret
        break;
      case CanvasTool::ObjectSelect:
        gesture.compare_after_release = false;  // asks the segmentation model
        break;
      default:
        break;
    }
    gestures.push_back(std::move(gesture));
  }
  return gestures;
}

void ui_every_canvas_tool_coalesces_queued_moves() {
  check_gestures(gesture_of_every_tool(), {Pointer::Mouse, Pointer::Hover});
}

void ui_every_canvas_tool_coalesces_queued_pen_moves() {
  check_gestures(gesture_of_every_tool(), {Pointer::Pen});
}

// Crop, Perspective Crop and the Zoom tool, every drag each of them has, from a mouse and from a pen.
void ui_crop_and_zoom_drags_coalesce_queued_moves() {
  const auto free_crop_box = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
    canvas.set_crop_ratio(0.0, 0.0);
    drag(canvas, canvas.widget_position_for_document_point(QPoint(200, 150)),
         canvas.widget_position_for_document_point(QPoint(500, 350)));
    const auto rect = canvas.crop_session_rect();
    CHECK(rect.has_value() && std::abs(rect->left() - 200) <= 2 && std::abs(rect->top() - 150) <= 2 &&
          std::abs(rect->width() - 300) <= 3 && std::abs(rect->height() - 200) <= 3);
  };
  const auto quad = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
    CHECK(canvas.set_perspective_crop_quad({QPointF(200, 150), QPointF(520, 170), QPointF(500, 400), QPointF(180, 380)}));
  };
  const auto zoom_box = [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_zoom_scrubby(false); };
  const auto zoom_scrub = [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_zoom_scrubby(true); };
  const auto straighten = [free_crop_box](patchy::ui::MainWindow& window, CanvasWidget& canvas) {
    free_crop_box(window, canvas);
    canvas.set_crop_straighten_armed(true);
  };
  std::vector<CanvasGesture> gestures;
  const auto add = [&gestures](CanvasGesture gesture) { gestures.push_back(std::move(gesture)); };
  add({.name = "crop_box", .tool = CanvasTool::Crop, .undo_steps = 0});
  add({.name = "crop_box_moved_with_space", .tool = CanvasTool::Crop, .held_key = Qt::Key_Space, .undo_steps = 0});
  add({.name = "crop_corner", .tool = CanvasTool::Crop, .from = {500, 350}, .to = {640, 500}, .prepare = free_crop_box});
  add({.name = "crop_corner_from_center", .tool = CanvasTool::Crop, .from = {500, 350}, .to = {640, 480},
       .prepare = free_crop_box, .modifiers = Qt::AltModifier});
  add({.name = "crop_inside", .tool = CanvasTool::Crop, .from = {350, 250}, .to = {470, 330}, .prepare = free_crop_box});
  add({.name = "crop_turn", .tool = CanvasTool::Crop, .from = {640, 250}, .to = {420, 520}, .prepare = free_crop_box});
  add({.name = "crop_straighten", .tool = CanvasTool::Crop, .from = {220, 200}, .to = {470, 260}, .prepare = straighten,
       .bow = 8.0});
  add({.name = "perspective_crop_box", .tool = CanvasTool::PerspectiveCrop, .undo_steps = 0});
  add({.name = "perspective_crop_corner", .tool = CanvasTool::PerspectiveCrop, .from = {500, 400}, .to = {600, 480},
       .prepare = quad});
  add({.name = "perspective_crop_inside", .tool = CanvasTool::PerspectiveCrop, .from = {350, 280}, .to = {420, 330},
       .prepare = quad});
  add({.name = "zoom_box", .tool = CanvasTool::Zoom, .prepare = zoom_box, .undo_steps = 0});
  add({.name = "zoom_scrub", .tool = CanvasTool::Zoom, .prepare = zoom_scrub, .bow = 10.0, .steps_move_view = true,
       .undo_steps = 0});
  check_gestures(gestures, {Pointer::Mouse, Pointer::Pen});
}

// The drags a tool starts on something already there: handles, guides, boxes, selections.
void ui_handle_drags_coalesce_queued_moves() {
  const auto selection = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
    const auto tool = canvas.tool();
    canvas.set_tool(CanvasTool::Marquee);
    drag(canvas, canvas.widget_position_for_document_point(QPoint(200, 150)),
         canvas.widget_position_for_document_point(QPoint(420, 330)));
    CHECK(!canvas.selected_document_region().isEmpty());
    canvas.set_tool(tool);
  };
  const auto artboard = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
    drag(canvas, canvas.widget_position_for_document_point(QPoint(200, 150)),
         canvas.widget_position_for_document_point(QPoint(420, 330)));
  };
  std::vector<CanvasGesture> gestures;
  const auto add = [&gestures](CanvasGesture gesture) { gestures.push_back(std::move(gesture)); };
  add({.name = "marquee_edge", .tool = CanvasTool::Marquee, .from = {420, 330}, .to = {600, 480}, .prepare = selection});
  add({.name = "selection_outline", .tool = CanvasTool::Marquee, .from = {300, 240}, .to = {420, 330},
       .prepare = selection});
  add({.name = "marquee_moved_with_space", .tool = CanvasTool::Marquee, .held_key = Qt::Key_Space});
  add({.name = "patch", .tool = CanvasTool::PatchTool, .from = {300, 240}, .to = {520, 400}, .prepare = selection,
       .undo_steps = 1});
  add({.name = "content_aware_move", .tool = CanvasTool::ContentAwareMove, .from = {300, 240}, .to = {520, 400},
       .prepare = selection, .undo_steps = 2});  // the pixels and the selection
  add({.name = "polygon_lasso_freehand", .tool = CanvasTool::PolygonLasso, .modifiers = Qt::AltModifier});
  add({.name = "artboard_corner", .tool = CanvasTool::Artboard, .from = {420, 330}, .to = {600, 480},
       .prepare = artboard});
  add({.name = "artboard_move", .tool = CanvasTool::Artboard, .from = {300, 240}, .to = {420, 330},
       .prepare = artboard});
  add({.name = "guide", .tool = CanvasTool::Move, .from = {300, 200}, .to = {470, 420},
       .prepare = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
         canvas.add_guide(patchy::GuideOrientation::Vertical, 300 * 32);
       }});
  add({.name = "ruler_end", .tool = CanvasTool::Ruler, .from = {400, 300}, .to = {560, 420},
       .prepare = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
         canvas.set_ruler_line(patchy::ui::RulerLine{QPointF(150, 150), QPointF(400, 300), std::nullopt});
       }});
  add({.name = "warp_handle", .tool = CanvasTool::Move, .from = {267, 200}, .to = {330, 260},
       .prepare = [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
         CHECK(canvas.begin_warp_transform());
         QApplication::processEvents();
       }});
  check_gestures(gestures, {Pointer::Mouse, Pointer::Pen});
}

// A recorded move belongs to what the pointer did before the next thing happened. The wheel, a
// shortcut and the pointer leaving apply it first; one recorded for a view that hides is dropped.
void ui_recorded_canvas_moves_land_before_what_follows() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* const canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  canvas->center_document_in_view();
  canvas->set_tool(CanvasTool::Crop);
  canvas->set_crop_ratio(0.0, 0.0);
  QApplication::processEvents();
  canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
  const auto replayed = [canvas] { return canvas->render_cache_diagnostics().drag_moves_replayed; };
  const auto coalesced = [canvas] { return canvas->render_cache_diagnostics().drag_moves_coalesced; };
  const auto hover = [canvas](QPoint position) {
    QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(canvas->mapToGlobal(position)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &event);
  };
  const auto center = canvas->rect().center();
  // Records one hover, runs `next`, and returns how many recorded moves that applied.
  const auto applied_by = [&](const std::function<void()>& next) {
    QApplication::processEvents();
    QApplication::processEvents();
    hover(center);
    const auto recorded = coalesced();
    hover(center + QPoint(20, 10));
    CHECK(coalesced() == recorded + 1);
    const auto before = replayed();
    next();
    return replayed() - before;
  };
  CHECK(applied_by([&] {
          QWheelEvent wheel(QPointF(center), QPointF(canvas->mapToGlobal(center)), QPoint(), QPoint(0, 120),
                            Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
          QApplication::sendEvent(canvas, &wheel);
        }) == 1);
  CHECK(applied_by([&] {
          QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_B, Qt::NoModifier);
          QApplication::sendEvent(canvas, &shortcut);
        }) == 1);
  CHECK(applied_by([&] {
          QEvent leave(QEvent::Leave);
          QApplication::sendEvent(canvas, &leave);
        }) == 1);
  CHECK(applied_by([&] {
          QHideEvent hide;
          QApplication::sendEvent(canvas, &hide);
          QApplication::processEvents();
          QApplication::processEvents();
        }) == 0);

  // A drag whose release went to another window: the hover that follows carries no button, and the
  // recorded drag move is applied as the drag's before it.
  const auto at = [canvas](QPoint point) { return canvas->widget_position_for_document_point(point); };
  canvas->reset_crop_session_to_canvas();
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonPress, at(QPoint(400, 300)), Qt::LeftButton, Qt::LeftButton);
  deliver_move(*canvas, at(QPoint(450, 340)), canvas->mapToGlobal(at(QPoint(450, 340))));
  deliver_move(*canvas, at(QPoint(520, 380)), canvas->mapToGlobal(at(QPoint(520, 380))));  // recorded
  const auto before = replayed();
  hover(at(QPoint(560, 400)));
  CHECK(replayed() == before + 1);
  QApplication::processEvents();
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(QPoint(520, 380)), Qt::LeftButton, Qt::NoButton);
  // Esc drops a drag with whatever was recorded for it.
  canvas->reset_crop_session_to_canvas();
  QApplication::processEvents();
  const auto whole = canvas->crop_session_rect();
  send_mouse(*canvas, QEvent::MouseButtonPress, at(QPoint(400, 300)), Qt::LeftButton, Qt::LeftButton);
  deliver_move(*canvas, at(QPoint(450, 340)), canvas->mapToGlobal(at(QPoint(450, 340))));
  deliver_move(*canvas, at(QPoint(520, 380)), canvas->mapToGlobal(at(QPoint(520, 380))));  // recorded
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(canvas->crop_session_rect() == whole);
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(QPoint(520, 380)), Qt::LeftButton, Qt::NoButton);
  CHECK(canvas->crop_session_rect() == whole);
}

// The dials, graphs, previews and plain sliders of the panels and dialogs coalesce through the
// application-wide filter (coalesce_widget_drag_moves): one move of a waiting queue is applied, and
// the control stands where the moves sent one by one leave it, also when the last one came right
// before the release.
void ui_control_drags_coalesce_queued_moves() {
  struct Control {
    const char* name;
    QSize size;
    std::function<std::pair<QWidget*, QWidget*>()> make;  // the window, and the widget the drag is on
    std::function<QPoint(QWidget&)> from;
    QPoint travel;
  };
  const auto center = [](QWidget& widget) { return widget.rect().center(); };
  const Control controls[] = {
      {"angle dial", QSize(120, 120),
       [] {
         auto* dial = new patchy::ui::AngleDial();
         return std::pair<QWidget*, QWidget*>(dial, dial);
       },
       [](QWidget& widget) { return widget.rect().center() + QPoint(40, 4); }, QPoint(-70, -45)},
      {"filter angle dial", QSize(120, 120),
       [] {
         auto* dial = new patchy::ui::FilterAngleDial();
         dial->set_range(-180, 180);
         dial->set_angle_changed_callback([dial](int degrees, bool) { dial->set_angle(degrees); });
         return std::pair<QWidget*, QWidget*>(dial, dial);
       },
       [](QWidget& widget) { return widget.rect().center() + QPoint(40, 4); }, QPoint(-70, -45)},
      {"image preview pan", QSize(300, 220),
       [] {
         auto* preview = new patchy::ui::ZoomableImagePreview();
         QImage image(600, 500, QImage::Format_RGB32);
         for (int y = 0; y < image.height(); ++y) {
           for (int x = 0; x < image.width(); ++x) {
             image.setPixel(x, y, qRgb(x % 256, y % 256, (x * y) % 256));
           }
         }
         preview->set_image(image);
         preview->zoom_to(1.0);
         return std::pair<QWidget*, QWidget*>(preview, preview);
       },
       center, QPoint(60, 40)},
      {"curves graph", QSize(420, 420),
       [] {
         auto* editor = new patchy::ui::CurvesEditorWidget();
         auto* graph = editor->findChild<QWidget*>(QStringLiteral("curvesGraph"));
         CHECK(graph != nullptr);
         return std::pair<QWidget*, QWidget*>(editor, graph);
       },
       [](QWidget& widget) { return curves_graph_position(widget, 128, 128); }, QPoint(20, -40)},
      {"slider", QSize(260, 40),
       [] {
         auto* slider = new QSlider(Qt::Horizontal);
         slider->setRange(0, 1000);
         slider->setValue(500);
         return std::pair<QWidget*, QWidget*>(slider, slider);
       },
       center, QPoint(80, 0)},
      {"splitter handle", QSize(400, 120),
       [] {
         auto* splitter = new QSplitter(Qt::Horizontal);
         splitter->addWidget(new QTextEdit(QStringLiteral("Left")));
         splitter->addWidget(new QTextEdit(QStringLiteral("Right")));
         splitter->setSizes({200, 200});
         return std::pair<QWidget*, QWidget*>(splitter, splitter->handle(1));
       },
       center, QPoint(60, 0)},
  };
  patchy::ui::ensure_slider_drag_coalescing();
  for (const auto& control : controls) {
    struct Result {
      int coalesced{0};
      QImage before;
      QImage dragged;
      QImage released;
    };
    const auto run = [&control](bool queued) {
      Result result;
      const auto made = control.make();
      auto* const window = made.first;
      auto* const widget = made.second;
      const std::unique_ptr<QWidget> owner(window);
      if (widget == nullptr) {
        return result;
      }
      window->resize(control.size);
      window->show();
      QApplication::processEvents();
      patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
      const auto restore = qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
      result.before = window->grab().toImage();
      // Mapped through the window: a splitter handle moves with its own drag.
      const auto start = widget->mapTo(window, control.from(*widget));
      const auto local = [&](QPoint point) { return widget == window ? point : widget->mapFrom(window, point); };
      const auto deliver = [&](QPoint point) { deliver_move(*widget, local(point), window->mapToGlobal(point)); };
      send_mouse(*widget, QEvent::MouseButtonPress, local(start), Qt::LeftButton, Qt::LeftButton);
      const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
      for (int move = 1; move <= 30; ++move) {
        deliver(start + control.travel * move / 40);
        if (!queued) {
          QApplication::processEvents();
        }
      }
      result.coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
      QApplication::processEvents();
      QApplication::processEvents();
      result.dragged = window->grab().toImage();
      deliver(start + control.travel * 35 / 40);  // applied, opens a pass
      deliver(start + control.travel);            // recorded when queued
      send_mouse(*widget, QEvent::MouseButtonRelease, local(start + control.travel), Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      result.released = window->grab().toImage();
      return result;
    };
    const auto sent = run(false);
    const auto queued = run(true);
    std::printf("[INFO] %s: %d of 30 queued moves coalesced\n", control.name, queued.coalesced);
    CHECK(sent.coalesced == 0);
    CHECK(queued.coalesced == 29);
    CHECK(sent.before == queued.before);
    CHECK(sent.dragged != sent.before);  // the drag did something
    CHECK(sent.dragged == queued.dragged);
    CHECK(sent.released != sent.dragged);
    CHECK(sent.released == queued.released);
  }
}

// The same with the test switches off, through the path a window system's moves really take (into
// the window, spontaneous): the canvas, a slider and a widget that opted in. Qt turns the pen moves
// a widget does not take into mouse moves on this very path, so a pen on a control is the same.
void ui_window_system_moves_coalesce_on_canvas_and_controls() {
  const auto send = [](QWidget& widget, QEvent::Type type, QPoint position, Qt::MouseButton button,
                       Qt::MouseButtons buttons) {
    auto* const window = widget.window();
    static int timestamp = 1000;
    qt_handleMouseEvent(window->windowHandle(), QPointF(widget.mapTo(window, position)),
                        QPointF(widget.mapToGlobal(position)), buttons, button, type, Qt::NoModifier, ++timestamp);
  };
  const auto drag_in_one_pass = [&send](QWidget& widget, QPoint from, QPoint step) {
    send(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    for (int move = 1; move <= 30; ++move) {
      send(widget, QEvent::MouseMove, from + step * move, Qt::NoButton, Qt::LeftButton);
    }
  };
  {
    QWidget window;
    auto* slider = new QSlider(Qt::Horizontal, &window);
    slider->setRange(0, 1000);
    slider->setValue(200);
    slider->setGeometry(10, 10, 300, 30);
    auto* dial = new patchy::ui::AngleDial(patchy::ui::AngleDial::Mode::Angle, &window);
    dial->setGeometry(10, 60, 120, 120);
    patchy::ui::ensure_slider_drag_coalescing();
    window.resize(340, 200);
    window.show();
    QApplication::processEvents();
    for (auto* widget : {static_cast<QWidget*>(slider), static_cast<QWidget*>(dial)}) {
      int changes = 0;
      QObject::connect(slider, &QSlider::valueChanged, &window, [&changes] { ++changes; });
      dial->set_changed_callback([&changes](int, int) { ++changes; });
      QStyleOptionSlider option;
      option.initFrom(slider);
      option.minimum = slider->minimum();
      option.maximum = slider->maximum();
      option.sliderPosition = slider->sliderPosition();
      option.orientation = Qt::Horizontal;
      const auto handle =
          slider->style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, slider).center();
      const auto from = widget == slider ? handle : dial->rect().center() + QPoint(12, 4);
      const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
      drag_in_one_pass(*widget, from, widget == slider ? QPoint(4, 0) : QPoint(-1, -1));
      const auto coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
      send(*widget, QEvent::MouseButtonRelease, from + (widget == slider ? QPoint(120, 0) : QPoint(-30, -30)),
           Qt::LeftButton, Qt::NoButton);
      std::printf("[INFO] %s: %d of 30 window-system moves coalesced, %d changes\n",
                  widget == slider ? "slider" : "dial", coalesced, changes);
      CHECK(coalesced == 29);
      CHECK(changes >= 1 && changes <= 4);
      QApplication::processEvents();
      slider->disconnect(&window);
      dial->set_changed_callback({});
    }
    CHECK(slider->value() > 500);  // the drag went the whole way
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* const canvas = require_canvas(window);
  canvas->set_zoom(0.5);
  canvas->center_document_in_view();
  canvas->set_tool(CanvasTool::Crop);
  canvas->set_crop_ratio(0.0, 0.0);
  canvas->set_snap_enabled(false);
  QApplication::processEvents();
  const auto from = canvas->widget_position_for_document_point(QPoint(200, 200));
  const auto before = canvas->render_cache_diagnostics().drag_moves_coalesced;
  drag_in_one_pass(*canvas, from, QPoint(4, 3));
  const auto coalesced = canvas->render_cache_diagnostics().drag_moves_coalesced - before;
  send(*canvas, QEvent::MouseButtonRelease, from + QPoint(120, 90), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  std::printf("[INFO] Crop tool: %d of 30 window-system moves coalesced\n", coalesced);
  CHECK(coalesced >= 29);  // 30 when the pointer entering the canvas opened the pass
  const auto rect = canvas->crop_session_rect();
  CHECK(rect.has_value());
  if (!rect.has_value()) {
    return;
  }
  std::printf("[INFO] Crop box: %d,%d %dx%d\n", rect->left(), rect->top(), rect->width(), rect->height());
  // From the press to the last move, two document pixels to a widget pixel at this zoom.
  CHECK(std::abs(rect->left() - 200) <= 2 && std::abs(rect->top() - 200) <= 2);
  CHECK(std::abs(rect->width() - 240) <= 3 && std::abs(rect->height() - 180) <= 3);
}

// A Liquify stroke follows its points, so it keeps them all: queued moves make the mesh the same
// moves sent one by one make. Its pan needs only the newest.
void ui_liquify_stroke_keeps_every_queued_move() {
  patchy::PixelBuffer source(200, 160, patchy::PixelFormat::rgba8());
  source.clear(180);
  struct Result {
    int stroke_coalesced{0};
    int pan_coalesced{0};
    std::vector<double> mesh;
  };
  const auto run = [&source](bool queued) {
    Result result;
    std::exception_ptr error;
    QTimer::singleShot(0, [&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
      try {
        CHECK(dialog != nullptr);
        auto* preview = dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
        CHECK(preview != nullptr);
        preview->setFixedSize(source.width() + 24, source.height() + 24);
        QApplication::processEvents();
        patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
        const auto restore =
            qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
        const auto drag_with = [preview](Qt::MouseButton button) {
          const QPoint start(60, 60);
          const auto at = [&start](int move) {
            return start + QPoint(move * 3, static_cast<int>(std::lround(14.0 * std::sin(move * 0.5))));
          };
          send_mouse(*preview, QEvent::MouseButtonPress, start, button, button);
          const auto before = patchy::ui::slider_drag_moves_coalesced_for_testing();
          for (int move = 1; move <= 30; ++move) {
            QMouseEvent event(QEvent::MouseMove, QPointF(at(move)), QPointF(preview->mapToGlobal(at(move))),
                              Qt::NoButton, button, Qt::NoModifier);
            QApplication::sendEvent(preview, &event);
          }
          const auto coalesced = patchy::ui::slider_drag_moves_coalesced_for_testing() - before;
          send_mouse(*preview, QEvent::MouseButtonRelease, at(30), button, Qt::NoButton);
          QApplication::processEvents();
          return coalesced;
        };
        result.stroke_coalesced = drag_with(Qt::LeftButton);
        result.pan_coalesced = drag_with(Qt::MiddleButton);
        dialog->accept();
      } catch (...) {
        error = std::current_exception();
        if (dialog != nullptr) {
          dialog->reject();
        }
      }
    });
    const auto mesh = patchy::ui::request_liquify(nullptr, source,
                                                  patchy::Rect{0, 0, source.width(), source.height()}, QRegion());
    if (error) {
      std::rethrow_exception(error);
    }
    CHECK(mesh.has_value());
    if (mesh.has_value()) {
      CHECK(!mesh->is_identity());
      for (int y = 0; y < source.height(); y += 4) {
        for (int x = 0; x < source.width(); x += 4) {
          const auto moved = mesh->displacement_at(x, y);
          result.mesh.push_back(moved[0]);
          result.mesh.push_back(moved[1]);
        }
      }
    }
    return result;
  };
  const auto sent = run(false);
  const auto queued = run(true);
  CHECK(sent.stroke_coalesced == 0 && sent.pan_coalesced == 0);
  CHECK(queued.stroke_coalesced == 0);
  CHECK(queued.pan_coalesced == 29);
  CHECK(queued.mesh == sent.mesh);
}

// The guard: every top-level branch of CanvasWidget::mouseMoveEvent is listed here with what it
// keeps of a queue of moves. The coalescing itself needs no list (every canvas move coalesces), but
// a new drag has to say whether its newest point is all it needs. One that builds a path from its
// points joins drag_keeps_every_point and walks replayed_drag_positions
// (docs/interactive-previews-drag-coalescing.md, "Rule for new drags").
void ui_canvas_drag_branches_follow_the_wayland_drag_rule() {
  QFile source(QStringLiteral(PATCHY_SOURCE_DIR "/src/ui/canvas_widget_events.cpp"));
  CHECK(source.open(QIODevice::ReadOnly));
  if (!source.isOpen()) {
    return;
  }
  const auto text = QString::fromUtf8(source.readAll());
  const auto begin = text.indexOf(QStringLiteral("void CanvasWidget::mouseMoveEvent(QMouseEvent* event) {"));
  CHECK(begin >= 0);
  const auto end = text.indexOf(QStringLiteral("\nvoid CanvasWidget::"), begin + 10);
  const auto lines = text.mid(begin, end - begin).split(QLatin1Char('\n'));
  std::map<std::string, QString> branches;  // the condition, and the branch's code
  static const QRegularExpression branch_start(QStringLiteral("^  (?:\\} else )?if \\((.*)$"));
  std::string current;
  for (qsizetype index = 0; index < lines.size(); ++index) {
    const auto match = branch_start.match(lines[index]);
    if (!match.hasMatch()) {
      if (!current.empty()) {
        branches[current] += lines[index] + QLatin1Char('\n');
      }
      continue;
    }
    auto condition = match.captured(1);
    while (!condition.trimmed().endsWith(QLatin1Char('{')) && index + 1 < lines.size()) {
      condition += QLatin1Char(' ') + lines[++index].trimmed();
    }
    condition = condition.simplified();
    condition.remove(QRegularExpression(QStringLiteral("\\)\\s*\\{$")));
    current = condition.toStdString();
    branches[current];
  }
  // "newest": the newest point is all the branch needs. "every point": its drag builds a path.
  // "not a drag": it returns, ends something, or follows a hover.
  const std::map<std::string, const char*> classified{
      {"processing_render_wait_active_", "not a drag"},
      {"defer_coalesced_drag_move(*event)", "not a drag: the coalescing itself"},
      {"!handling_tablet_event_", "not a drag"},
      {"selecting_ && !handling_tablet_event_ && (event->buttons() & Qt::LeftButton) == 0",
       "not a drag: ends a marquee whose release went to another window (GitHub #847)"},
      {"preview_point_drag_ >= 0 && move_preview_point_handle(event, false)", "newest"},
      {"!brush_adjust_dragging_", "not a drag"},
      {"!preview_points_.empty()", "not a drag"},
      {"brush_adjust_dragging_", "newest"},
      {"mouse_pen_action_button_ != Qt::NoButton", "newest"},
      {"color_picking_", "newest"},
      {"paint_ctrl_click_.has_value() && !move_drag_pending_ && !moving_layer_", "not a drag"},
      {"!panning_ && (event->buttons() & Qt::RightButton) != 0 && (event->buttons() & Qt::LeftButton) == 0",
       "not a drag"},
      {"hand_drag_mode_ != HandDragMode::None && !handling_tablet_event_ && (event->buttons() & Qt::LeftButton) == 0",
       "not a drag: ends a Hand drag whose release went to another window"},
      {"hand_drag_mode_ != HandDragMode::None", "not a drag: the Hand's drag follows the keys (GitHub #865)"},
      {"hand_drag_mode_ != HandDragMode::None && hand_drag_mode_ != HandDragMode::Pan", "newest"},
      {"panning_ && !handling_tablet_event_ && event->buttons() == Qt::NoButton",
       "not a drag: ends a pan whose release went to another window (GitHub #847)"},
      {"panning_", "newest"},
      {"rotating_view_ && !handling_tablet_event_ && (event->buttons() & Qt::LeftButton) == 0",
       "not a drag: ends a turn whose release went to another window"},
      {"rotating_view_", "newest"},
      {"shape_drag_cancelled_ && !handling_tablet_event_ && (event->buttons() & Qt::LeftButton) == 0",
       "not a drag: ends a cancelled drag whose release went to another window"},
      {"shape_drag_cancelled_", "not a drag: the rest of one Esc cancelled"},
      {"transient_read_dragging_", "newest"},
      {"dragging_text_entry_selection_", "newest"},
      {"edit_locked_ && !zooming_ && !selection_tool_passes_edit_lock()", "not a drag"},
      {"dragging_guide_", "newest"},
      {"space_hand_hover(event)", "not a drag"},
      {"tool_ != CanvasTool::Gradient && (gradient_handle_drag_.has_value() || gradient_handles_enabled()) && "
       "move_gradient_fill_handle(event)",
       "newest"},
      {"pen_family_tool_active()", "newest"},
      {"shape_temp_path_select_ && (event->buttons() & Qt::LeftButton) == 0", "not a drag"},
      {"shape_tool_active() && !drawing_shape_ && !shape_handle_drag_active()", "newest"},
      {"(shape_handle_drag_active() || shape_tool_active()) && !drawing_shape_ && move_shape_resize_handle(event)",
       "newest"},
      {"move_vector_mask_drag_", "newest"},
      {"tool_ == CanvasTool::PathSelect || tool_ == CanvasTool::DirectSelect", "newest"},
      {"dragging_warp_handle_", "newest: and it renders once per painted frame (GitHub #298)"},
      {"warping_layer_", "not a drag"},
      {"dragging_transform_", "newest"},
      {"transforming_layer_", "not a drag"},
      {"artboard_drag_active()", "newest"},
      {"tool_ == CanvasTool::Artboard", "not a drag"},
      {"tool_ == CanvasTool::Gradient && !dragging_guide_ && move_gradient_fill_handle(event)", "newest"},
      {"tool_ == CanvasTool::Ruler && !dragging_guide_", "newest"},
      {"tool_ == CanvasTool::PerspectiveCrop && perspective_crop_session_pending()", "newest"},
      {"tool_ == CanvasTool::Crop && crop_straightening_", "newest"},
      {"tool_ == CanvasTool::Crop && crop_dragging_out_", "newest"},
      {"tool_ == CanvasTool::Crop && crop_rotating_ && (event->buttons() & Qt::LeftButton) != 0", "newest"},
      {"tool_ == CanvasTool::Crop && crop_drag_handle_ != TransformHandle::None && (event->buttons() & "
       "Qt::LeftButton) != 0",
       "newest"},
      {"tool_ == CanvasTool::Crop && crop_session_active_", "not a drag"},
      {"move_layer_selection_gesture_", "newest"},
      {"dragging_text_rect_", "newest"},
      {"painting_", "every point"},
      {"drawing_shape_", "newest"},
      {"move_drag_pending_ || moving_layer_", "newest"},
      {"moving_selection_", "newest"},
      {"marquee_resize_handle_ != TransformHandle::None", "newest"},
      {"selecting_", "newest"},
      {"polygon_lassoing_ && document_ != nullptr", "every point: of its freehand run"},
      {"lassoing_ && document_ != nullptr", "every point"},
      {"magnetic_lassoing_ && document_ != nullptr", "newest"},
      {"quick_selecting_", "every point"},
      {"selection_brushing_", "every point"},
      {"object_selecting_", "newest"},
      {"spot_healing_stroke_active_", "every point"},
      {"patch_tool_dragging_", "newest"},
      {"red_eye_dragging_", "newest"},
      {"zooming_ && document_ != nullptr", "newest"},
  };
  for (const auto& [branch, code] : branches) {
    const auto found = classified.find(branch);
    if (found == classified.end()) {
      std::printf("[INFO] unclassified mouseMoveEvent branch: if (%s). Say here whether its newest point is all it "
                  "needs, or join drag_keeps_every_point (docs/interactive-previews-drag-coalescing.md, \"Rule for new "
                  "drags\").\n",
                  branch.c_str());
      CHECK(false);
      continue;
    }
    // The paint strokes' helpers take the recorded positions as the platform's folded samples.
    const auto walks_points = code.contains(QStringLiteral("replayed_drag_positions(")) ||
                              code.contains(QStringLiteral("coalesced_stroke_positions(")) ||
                              code.contains(QStringLiteral("advance_paint_stroke("));
    if (walks_points != std::string_view(found->second).starts_with("every point")) {
      std::printf("[INFO] mouseMoveEvent branch: if (%s) is listed as \"%s\" and %s the recorded positions\n",
                  branch.c_str(), found->second, walks_points ? "walks" : "does not walk");
      CHECK(false);
    }
  }
  for (const auto& [branch, how] : classified) {
    if (branches.find(branch) == branches.end()) {
      std::printf("[INFO] listed branch no longer in mouseMoveEvent (update the list): if (%s) [%s]\n",
                  branch.c_str(), how);
      CHECK(false);
    }
  }
  CHECK(branches.size() >= 40U);
}

// The same guard for every other widget: src/ui is read for mouseMoveEvent overrides and for event
// filters that answer QEvent::MouseMove. A new one fails here until it is listed with how its drag
// keeps up with a queue of moves (docs/interactive-previews-drag-coalescing.md, "Rule for new
// drags"): a widget opts in with one line in its constructor, coalesce_widget_drag_moves(*this).
void ui_widget_drags_follow_the_wayland_drag_rule() {
  // "coalesced": the class calls coalesce_widget_drag_moves. "deferred": its handler calls
  // defer_widget_drag_move. "inherited": its base class opted in. Anything else is why not.
  const std::map<std::string, const char*> widgets{
      {"AngleDial", "coalesced"},
      {"BlackWhiteRampSlider", "coalesced"},
      {"BlendIfRangeEditorWidget", "coalesced"},
      {"BookScanPreview", "inherited: ZoomableImagePreview"},
      {"CanvasWidget", "its own: ui_canvas_drag_branches_follow_the_wayland_drag_rule"},
      {"ColorChannelSlider", "coalesced"},
      {"ColorChannelTrack", "coalesced"},
      {"ColorPlaneWidget", "coalesced"},
      {"ColorPreviewFrame", "starts a drag and drop, which Qt runs"},
      {"ColorWellButton", "starts a drag and drop, which Qt runs"},
      {"ColorWheelWidget", "coalesced"},
      {"ContourGraphWidget", "coalesced"},
      {"CurvesGraphWidget", "coalesced"},
      {"DividePhotosPreviewPane", "coalesced"},
      {"FilterAngleDial", "coalesced"},
      {"FilterWaveformControl", "coalesced"},
      {"GradientStopsEditorWidget", "coalesced"},
      {"GradientTrackSlider", "a QSlider: every slider coalesces"},
      {"HueSliderWidget", "coalesced"},
      {"LevelsInputGraph", "coalesced"},
      {"LevelsOutputRange", "coalesced"},
      {"LineCanvas", "coalesced"},
      {"LiquifyPreviewWidget", "deferred: but its strokes, which keep every point"},
      {"OpenAiExpandFrameView", "coalesced"},
      {"PaletteSwatchGrid", "coalesced"},
      {"PatchySplashDialog", "coalesced"},
      {"PatternPreview", "coalesced"},
      {"PdfPageView", "coalesced"},
      {"PerspectivePlanesView", "deferred: but its strokes, which keep every point"},
      {"PhotocopyPreviewPane", "coalesced"},
      {"PickerPaletteGrid", "starts a drag and drop, which Qt runs"},
      {"RawHistogramWidget", "coalesced"},
      {"RecentFileList", "starts a drag and drop, which Qt runs"},
      {"TileViewWidget", "coalesced"},
      {"TransformedTextEditOverlay", "deferred: MainWindow's filter hands it its moves"},
      {"WebExportPane", "inherited: ZoomableImagePreview"},
      {"ZoomPercentEdit", "coalesced"},
      {"ZoomableImagePreview", "coalesced"},
  };
  // The event filters, by file with how many tests for MouseMove each holds.
  struct Filter {
    int count;
    const char* how;
  };
  const std::map<std::string, Filter> filters{
      {"background_pick_cursor.cpp", {1, "a cursor"}},
      {"blocked_window_cursor.cpp", {2, "a cursor"}},
      {"canvas_widget_events.cpp", {1, "the canvas's context menu"}},
      {"canvas_widget_pen.cpp", {1, "a name for a log line"}},
      {"channel_panel.cpp", {2, "eats the moves of a press on an eye"}},
      {"dialog_utils.cpp", {5, "the coalescing filter, the scrub fields (coalesced) and the title bar (coalesced)"}},
      {"font_picker.cpp", {2, "hovers: the row buttons, and the row whose font the canvas previews"}},
      {"layer_list_widget.cpp", {8, "the scroll bar (deferred); the eye sweep needs the rows it crosses"}},
      {"layer_style_dialog.cpp", {1, "deferred"}},
      {"main_window.cpp", {20, "the Type box's handles and overlay and the Space pan (deferred); the rest hovers"}},
      {"main_window_actions_tool_palette.cpp", {2, "the tool palette (coalesced)"}},
      {"main_window_chrome.cpp", {4, "the window's edge (deferred); its title bar moves the window only"}},
      {"main_window_paths.cpp", {1, "sends moves for a script"}},
      {"main_window_text_list_preview.cpp", {1, "a hover: the list entry the canvas previews"}},
      {"mcp_activity.cpp", {4, "a pan while automation runs (deferred)"}},
      {"panel_column.cpp", {1, "deferred"}},
      {"popup_menu_drag.cpp", {1, "moves a menu's window only, and not on Wayland"}},
      {"script_canvas_window.cpp", {3, "a script's window: the script asked for every move"}},
      {"script_editor_dialog.cpp", {1, "a hover"}},
  };
  static const QRegularExpression handler(
      QStringLiteral("^(?:void (\\w+)::|\\s+void )mouseMoveEvent\\(QMouseEvent ?\\*[^)]*\\)[^;]*$"));
  static const QRegularExpression class_start(QStringLiteral("^\\s*class (\\w+)[^;]*:\\s*public\\b"));
  static const QRegularExpression filter_test(QStringLiteral("(?:case |== |!= )QEvent::MouseMove\\b"));
  std::set<std::string> seen_widgets;
  std::set<std::string> seen_filters;
  const QDir folder(QStringLiteral(PATCHY_SOURCE_DIR "/src/ui"));
  for (const auto& name : folder.entryList({QStringLiteral("*.cpp"), QStringLiteral("*.hpp"), QStringLiteral("*.mm")},
                                           QDir::Files, QDir::Name)) {
    QFile file(folder.filePath(name));
    CHECK(file.open(QIODevice::ReadOnly));
    const auto text = QString::fromUtf8(file.readAll());
    const auto opt_ins = text.count(QStringLiteral("coalesce_widget_drag_moves(*this)")) +
                         text.count(QStringLiteral("coalesce_widget_drag_moves(*viewport())"));
    qsizetype coalesced = 0;
    const auto lines = text.split(QLatin1Char('\n'));
    for (qsizetype index = 0; index < lines.size(); ++index) {
      const auto match = handler.match(lines[index]);
      if (!match.hasMatch()) {
        continue;
      }
      auto widget = match.captured(1);
      for (auto above = index; widget.isEmpty() && above >= 0; --above) {
        widget = class_start.match(lines[above]).captured(1);
      }
      seen_widgets.insert(widget.toStdString());
      const auto found = widgets.find(widget.toStdString());
      if (found == widgets.end()) {
        std::printf("[INFO] %s: %s::mouseMoveEvent is not listed. Call coalesce_widget_drag_moves(*this) in its "
                    "constructor and list it as \"coalesced\", or list why it does not coalesce.\n",
                    name.toUtf8().constData(), widget.toUtf8().constData());
        CHECK(false);
        continue;
      }
      const std::string_view how(found->second);
      coalesced += how.starts_with("coalesced") ? 1 : 0;
      if (how.starts_with("deferred")) {
        CHECK(text.contains(QStringLiteral("defer_widget_drag_move(")));
      }
    }
    if (opt_ins < coalesced) {
      std::printf("[INFO] %s: %d widgets are listed as \"coalesced\", %d call coalesce_widget_drag_moves\n",
                  name.toUtf8().constData(), static_cast<int>(coalesced), static_cast<int>(opt_ins));
      CHECK(false);
    }
    auto matches = filter_test.globalMatch(text);
    int count = 0;
    while (matches.hasNext()) {
      matches.next();
      ++count;
    }
    if (count == 0) {
      continue;
    }
    seen_filters.insert(name.toStdString());
    const auto found = filters.find(name.toStdString());
    if (found == filters.end() || found->second.count != count) {
      std::printf("[INFO] %s tests for QEvent::MouseMove %d times, %d listed. If the new one handles a drag whose move "
                  "does more than move an overlay, it calls defer_widget_drag_move; then update the list.\n",
                  name.toUtf8().constData(), count, found == filters.end() ? 0 : found->second.count);
      CHECK(false);
    }
    if (found != filters.end() && std::string_view(found->second.how).find("deferred") != std::string_view::npos) {
      CHECK(text.contains(QStringLiteral("defer_widget_drag_move(")));
    }
  }
  for (const auto& [widget, how] : widgets) {
    if (!seen_widgets.contains(widget)) {
      std::printf("[INFO] listed widget has no mouseMoveEvent any more (update the list): %s [%s]\n", widget.c_str(),
                  how);
      CHECK(false);
    }
  }
  for (const auto& [name, filter] : filters) {
    if (!seen_filters.contains(name)) {
      std::printf("[INFO] listed file no longer tests for QEvent::MouseMove (update the list): %s [%s]\n",
                  name.c_str(), filter.how);
      CHECK(false);
    }
  }
}

}  // namespace

std::vector<patchy::test::TestCase> drag_coalescing_tests() {
  return {
      {"ui_canvas_frame_paced_pan_applies_latest_position_and_flushes_release",
       ui_canvas_frame_paced_pan_applies_latest_position_and_flushes_release},
      {"ui_path_transform_drag_coalesces_queued_moves", ui_path_transform_drag_coalesces_queued_moves},
      {"ui_text_selection_drags_coalesce_queued_moves", ui_text_selection_drags_coalesce_queued_moves},
      {"ui_mixer_and_pattern_stamp_strokes_coalesce_queued_moves_and_keep_bytes",
       ui_mixer_and_pattern_stamp_strokes_coalesce_queued_moves_and_keep_bytes},
      {"ui_text_box_resize_drag_coalesces_queued_moves", ui_text_box_resize_drag_coalesces_queued_moves},
      {"ui_text_box_rotate_drag_coalesces_queued_moves", ui_text_box_rotate_drag_coalesces_queued_moves},
      {"ui_view_and_selection_drags_coalesce_queued_moves", ui_view_and_selection_drags_coalesce_queued_moves},
      {"ui_every_canvas_tool_coalesces_queued_moves", ui_every_canvas_tool_coalesces_queued_moves},
      {"ui_every_canvas_tool_coalesces_queued_pen_moves", ui_every_canvas_tool_coalesces_queued_pen_moves},
      {"ui_crop_and_zoom_drags_coalesce_queued_moves", ui_crop_and_zoom_drags_coalesce_queued_moves},
      {"ui_handle_drags_coalesce_queued_moves", ui_handle_drags_coalesce_queued_moves},
      {"ui_recorded_canvas_moves_land_before_what_follows", ui_recorded_canvas_moves_land_before_what_follows},
      {"ui_control_drags_coalesce_queued_moves", ui_control_drags_coalesce_queued_moves},
      {"ui_window_system_moves_coalesce_on_canvas_and_controls",
       ui_window_system_moves_coalesce_on_canvas_and_controls},
      {"ui_liquify_stroke_keeps_every_queued_move", ui_liquify_stroke_keeps_every_queued_move},
      {"ui_canvas_drag_branches_follow_the_wayland_drag_rule", ui_canvas_drag_branches_follow_the_wayland_drag_rule},
      {"ui_widget_drags_follow_the_wayland_drag_rule", ui_widget_drags_follow_the_wayland_drag_rule},
  };
}
