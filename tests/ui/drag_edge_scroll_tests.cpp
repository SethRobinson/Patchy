// Edge scrolling during drags (GitHub issue 809; docs/view-navigation.md, "Edge scrolling during
// drags"): a Move drag, a Free Transform move and the Type tool's text selection drags scroll
// the view while the pointer is over the rulers or the scroll bars and apply the drag again
// after every scroll step. Farther out a Move drag and a Free Transform move pause without
// ending the drag; a text selection drag keeps scrolling, over a panel and outside the window.
#include "core/layer_metadata.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/drag_edge_scroll.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDir>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QScopeGuard>
#include <QTextEdit>

#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::DragEdgeScrollArea;
using patchy::ui::DragEdgeScroller;
using patchy::ui::MainWindowTestAccess;

void deliver_move(QWidget& widget, QPoint position, QPoint global) {
  QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(global), Qt::NoButton, Qt::LeftButton,
                    Qt::NoModifier);
  QApplication::sendEvent(&widget, &event);
}

void post_move(QWidget& widget, QPoint position, QPoint global) {
  QApplication::postEvent(&widget, new QMouseEvent(QEvent::MouseMove, QPointF(position), QPointF(global),
                                                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier));
}

// A drag move on the canvas at a canvas point, wherever that is (over a ruler, a scroll bar,
// or past the canvas over a panel): the canvas holds the mouse while the button is down.
void drag_to(CanvasWidget& canvas, QPoint canvas_point) {
  send_mouse(canvas, QEvent::MouseMove, canvas_point, Qt::NoButton, Qt::LeftButton);
}

// Frames for a review GIF, saved only when PATCHY_TEST_ISSUE_809_FRAMES is set: the window with
// a mark where the pointer is, since a grab shows no cursor.
class FrameRecorder {
public:
  FrameRecorder(QWidget& window, CanvasWidget& canvas, QString name)
      : window_(window), canvas_(canvas), name_(std::move(name)),
        enabled_(qEnvironmentVariableIsSet("PATCHY_TEST_ISSUE_809_FRAMES")) {
    if (enabled_) {
      QDir().mkpath(QStringLiteral("test-artifacts/ui_issue_809_frames"));
    }
  }

  [[nodiscard]] bool enabled() const noexcept { return enabled_; }

  // `canvas_point` is where the pointer is, in canvas coordinates.
  void save(QPoint canvas_point) {
    if (!enabled_) {
      return;
    }
    QApplication::processEvents();
    auto image = window_.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QPointF tip(canvas_.mapTo(&window_, canvas_point));
    QPolygonF arrow;
    arrow << tip << tip + QPointF(0, 17) << tip + QPointF(4.5, 13) << tip + QPointF(8, 20) << tip + QPointF(10.5, 18.5)
          << tip + QPointF(7.2, 12) << tip + QPointF(12.5, 12);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(Qt::black, 1.2));
    painter.setBrush(Qt::white);
    painter.drawPolygon(arrow);
    painter.end();
    image.save(QStringLiteral("test-artifacts/ui_issue_809_frames/%1_%2.png").arg(name_).arg(index_++, 3, 10, QLatin1Char('0')));
  }

private:
  QWidget& window_;
  CanvasWidget& canvas_;
  QString name_;
  bool enabled_{false};
  int index_{0};
};

// The step is bounded, grows a little with the distance past the viewport, and is null inside
// the viewport and past the band.
void ui_drag_edge_scroll_step_is_bounded_and_pauses_outside_the_band() {
  using patchy::ui::drag_edge_scroll_step;
  using patchy::ui::kDragEdgeScrollMaxStep;
  using patchy::ui::kDragEdgeScrollMinStep;
  const DragEdgeScrollArea area{QRectF(32, 24, 600, 400), QRectF(0, 0, 648, 440)};
  // Inside the viewport, its last pixel included.
  CHECK(drag_edge_scroll_step(area, QPointF(300, 200)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(32, 24)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(631, 423)).isNull());
  // The first pixel past each edge scrolls that way.
  const auto right = drag_edge_scroll_step(area, QPointF(632, 200));
  CHECK(right.x() > 0.0 && right.y() == 0.0);
  const auto left = drag_edge_scroll_step(area, QPointF(31, 200));
  CHECK(left.x() < 0.0 && left.y() == 0.0);
  const auto down = drag_edge_scroll_step(area, QPointF(300, 424));
  CHECK(down.y() > 0.0 && down.x() == 0.0);
  const auto up = drag_edge_scroll_step(area, QPointF(300, 23));
  CHECK(up.y() < 0.0 && up.x() == 0.0);
  CHECK(std::abs(right.x() + left.x()) < 1e-9);
  // A corner scrolls both ways.
  const auto corner = drag_edge_scroll_step(area, QPointF(640, 430));
  CHECK(corner.x() > 0.0 && corner.y() > 0.0);
  // Deeper is a little faster and never more than the cap.
  const auto deeper = drag_edge_scroll_step(area, QPointF(5, 200));
  CHECK(-deeper.x() > -left.x());
  CHECK(-left.x() >= kDragEdgeScrollMinStep);
  for (int x = 0; x < 32; ++x) {
    const auto step = drag_edge_scroll_step(area, QPointF(x, 200));
    CHECK(-step.x() >= kDragEdgeScrollMinStep && -step.x() <= kDragEdgeScrollMaxStep);
  }
  const DragEdgeScrollArea wide{QRectF(200, 24, 400, 400), QRectF(0, 0, 648, 440)};
  CHECK(-drag_edge_scroll_step(wide, QPointF(0, 200)).x() == kDragEdgeScrollMaxStep);
  // Past the band on either axis nothing scrolls, whatever the other axis says.
  CHECK(drag_edge_scroll_step(area, QPointF(-1, 200)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(648, 200)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(300, 440)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(300, -1)).isNull());
  CHECK(drag_edge_scroll_step(area, QPointF(640, 500)).isNull());
  CHECK(drag_edge_scroll_step(DragEdgeScrollArea{}, QPointF(1, 1)).isNull());

  // A drag that reaches anywhere (a text selection) scrolls past the band too, toward the
  // pointer, and no faster than the cap however far out the pointer is.
  auto anywhere = area;
  anywhere.reach = patchy::ui::DragEdgeScrollReach::Anywhere;
  CHECK(drag_edge_scroll_step(anywhere, QPointF(300, 200)).isNull());
  CHECK(drag_edge_scroll_step(anywhere, QPointF(5, 200)) == drag_edge_scroll_step(area, QPointF(5, 200)));
  CHECK(drag_edge_scroll_step(anywhere, QPointF(640, 430)) == corner);
  CHECK(drag_edge_scroll_step(anywhere, QPointF(-1, 200)) == QPointF(-kDragEdgeScrollMaxStep, 0.0));
  const auto past_right = drag_edge_scroll_step(anywhere, QPointF(648, 200));
  CHECK(past_right.x() > right.x() && past_right.x() < kDragEdgeScrollMaxStep && past_right.y() == 0.0);
  CHECK(drag_edge_scroll_step(anywhere, QPointF(5000, 200)) == QPointF(kDragEdgeScrollMaxStep, 0.0));
  CHECK(drag_edge_scroll_step(anywhere, QPointF(300, 440)).y() > down.y());
  CHECK(drag_edge_scroll_step(anywhere, QPointF(300, 9000)) == QPointF(0.0, kDragEdgeScrollMaxStep));
  CHECK(drag_edge_scroll_step(anywhere, QPointF(300, -700)) == QPointF(0.0, -kDragEdgeScrollMaxStep));
  CHECK(drag_edge_scroll_step(anywhere, QPointF(-900, 3000)) ==
        QPointF(-kDragEdgeScrollMaxStep, kDragEdgeScrollMaxStep));
  // It needs no band at all, only a viewport.
  DragEdgeScrollArea bandless{area.view, QRectF(), patchy::ui::DragEdgeScrollReach::Anywhere};
  CHECK(drag_edge_scroll_step(bandless, QPointF(700, 200)).x() == kDragEdgeScrollMaxStep);
  bandless.reach = patchy::ui::DragEdgeScrollReach::Band;
  CHECK(drag_edge_scroll_step(bandless, QPointF(640, 200)).isNull());
  bandless.view = QRectF();
  bandless.reach = patchy::ui::DragEdgeScrollReach::Anywhere;
  CHECK(drag_edge_scroll_step(bandless, QPointF(700, 200)).isNull());
}

struct MoveScene {
  patchy::LayerId box{};
  QRect bounds;
};

MoveScene prepare_move_scene(patchy::ui::MainWindow& window, double zoom) {
  MoveScene scene;
  scene.bounds = QRect(40, 30, 60, 40);
  patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
  // Pale squares, so a scrolled view looks scrolled in the review frames.
  auto backdrop = solid_pixels(800, 600, patchy::PixelFormat::rgba8(), QColor(Qt::white));
  for (int y = 0; y < 600; y += 50) {
    for (int x = 0; x < 800; x += 50) {
      if (((x + y) / 50) % 2 == 1) {
        fill_pixel_rect(backdrop, QRect(x, y, 50, 50), QColor(226, 232, 240));
      }
    }
  }
  auto& background = document.add_pixel_layer("Background", std::move(backdrop));
  patchy::set_layer_locks_position(background, true);
  patchy::Layer layer(document.allocate_layer_id(), "Box",
                      solid_pixels(scene.bounds.width(), scene.bounds.height(), patchy::PixelFormat::rgba8(),
                                   QColor(60, 130, 230)));
  scene.box = layer.id();
  layer.set_bounds(patchy::Rect{scene.bounds.x(), scene.bounds.y(), scene.bounds.width(), scene.bounds.height()});
  document.add_layer(std::move(layer));
  window.add_document_session(std::move(document), QStringLiteral("Edge scroll"));
  show_window(window);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_rulers_visible(true);
  canvas->set_zoom(zoom);
  canvas->scroll_view(CanvasWidget::ViewScroll::TopLeft);
  canvas->set_snap_enabled(false);
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
  QApplication::processEvents();
  return scene;
}

// A Move drag at 400%: over the vertical and the horizontal scroll bar the view scrolls a
// bounded step at a time and the layer follows; over a panel the scrolling pauses and the drag
// goes on; back on the canvas it carries on from the original grab point; the view stops at
// its pan limit; the release ends it as one Move step.
void ui_move_drag_scrolls_view_from_scroll_bars_and_layer_follows() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 4.0);
  auto* canvas = require_canvas(window);
  const auto steps = [canvas] { return canvas->render_cache_diagnostics().drag_edge_scroll_steps; };
  const auto origin = [canvas] { return canvas->widget_position_f(QPointF(0, 0)); };
  const auto area = canvas->view_content_rect();
  const auto start = canvas->widget_position_for_document_point(scene.bounds.center());
  const auto start_document = canvas->document_point_for_widget_position(start);
  CHECK(area.contains(QPointF(start)));
  CHECK(area.left() >= 16.0 && area.top() >= 16.0);  // the rulers are on
  CHECK(canvas->drag_edge_scroll_area().band == QRectF(canvas->rect()));
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
  const auto reaches_band_only = [canvas] {
    return canvas->drag_edge_scroll_area().reach == patchy::ui::DragEdgeScrollReach::Band;
  };
  const auto expected_delta = [&](QPoint pointer) {
    return canvas->document_point_for_widget_position(pointer) - start_document;
  };

  FrameRecorder frames(window, *canvas, QStringLiteral("move"));
  frames.save(start);
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  frames.save(start);
  drag_to(*canvas, start + QPoint(40, 20));
  frames.save(start + QPoint(40, 20));
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(start + QPoint(40, 20)));
  // Inside the viewport a drag is tracked and nothing scrolls.
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  CHECK(!canvas->step_drag_edge_scroll_for_testing());

  // Onto the vertical scroll bar: the view scrolls right, the image moves left on screen.
  const QPoint on_vertical_bar(static_cast<int>(area.right()) + 6, start.y() + 20);
  CHECK(canvas->scroll_bar_at(on_vertical_bar));
  if (frames.enabled()) {
    for (int part = 1; part < 8; ++part) {
      const auto between = start + QPoint(40, 20) + (on_vertical_bar - start - QPoint(40, 20)) * part / 8;
      drag_to(*canvas, between);
      frames.save(between);
    }
  }
  drag_to(*canvas, on_vertical_bar);
  frames.save(on_vertical_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  const auto expected_step = patchy::ui::drag_edge_scroll_step(canvas->drag_edge_scroll_area(), on_vertical_bar);
  CHECK(expected_step.x() >= patchy::ui::kDragEdgeScrollMinStep &&
        expected_step.x() <= patchy::ui::kDragEdgeScrollMaxStep && expected_step.y() == 0.0);
  auto before_origin = origin();
  auto before_delta = canvas->move_drag_delta_for_testing();
  const auto before_steps = steps();
  QApplication::processEvents();
  save_widget_artifact("ui_issue_809_move_drag_on_scroll_bar", *canvas);
  for (int step = 0; step < 10; ++step) {
    CHECK(canvas->step_drag_edge_scroll_for_testing());
    frames.save(on_vertical_bar);
  }
  CHECK(steps() - before_steps == 10);
  CHECK(std::abs((before_origin.x() - origin().x()) - 10.0 * expected_step.x()) < 0.01);
  CHECK(std::abs(before_origin.y() - origin().y()) < 0.01);
  // The mouse did not move, and the layer followed the area that scrolled in.
  CHECK(canvas->move_drag_delta_for_testing().x() > before_delta.x());
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_vertical_bar));
  // The moving layer is drawn where the drag has it, at the new scroll position.
  {
    QApplication::processEvents();
    const auto image = canvas->grab().toImage();
    const auto moved = scene.bounds.translated(canvas->move_drag_delta_for_testing());
    const auto probe = canvas->widget_position_for_document_point(QPoint(moved.left() + 4, moved.center().y()));
    CHECK(area.contains(QPointF(probe)));
    const auto pixel = image.pixelColor(probe);
    CHECK(std::abs(pixel.red() - 60) < 12 && std::abs(pixel.green() - 130) < 12 &&
          std::abs(pixel.blue() - 230) < 12);
    save_widget_artifact("ui_issue_809_move_drag_scrolled", *canvas);
  }

  // Onto the horizontal scroll bar: the view scrolls down.
  const QPoint on_horizontal_bar(start.x() + 200, static_cast<int>(area.bottom()) + 5);
  CHECK(canvas->scroll_bar_at(on_horizontal_bar));
  drag_to(*canvas, on_horizontal_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  before_origin = origin();
  before_delta = canvas->move_drag_delta_for_testing();
  frames.save(on_horizontal_bar);
  for (int step = 0; step < 6; ++step) {
    CHECK(canvas->step_drag_edge_scroll_for_testing());
    frames.save(on_horizontal_bar);
  }
  CHECK(before_origin.y() - origin().y() > 6.0 * patchy::ui::kDragEdgeScrollMinStep - 0.01);
  CHECK(std::abs(before_origin.x() - origin().x()) < 0.01);
  CHECK(canvas->move_drag_delta_for_testing().y() > before_delta.y());
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_horizontal_bar));

  // Over a panel (past the canvas): the scrolling pauses, the drag is still held. Only a text
  // selection drag scrolls from out there.
  const QPoint over_panel(canvas->width() + 120, start.y() + 20);
  drag_to(*canvas, over_panel);
  CHECK(reaches_band_only());
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  before_origin = origin();
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  process_events_for(80);
  CHECK(origin() == before_origin);
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(over_panel));
  for (int held = 0; held < 8; ++held) {
    frames.save(over_panel);  // the pause, as long in the GIF as the scrolling around it
  }
  // Below the canvas (the status bar) and above it (the tabs) pause too.
  drag_to(*canvas, QPoint(start.x(), canvas->height() + 30));
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  drag_to(*canvas, QPoint(start.x(), -30));
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  // Outside the window too.
  drag_to(*canvas, canvas->mapFrom(&window, QPoint(window.width() + 300, window.height() + 200)));
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  CHECK(origin() == before_origin);

  // Back on the canvas the drag carries on from the original grab point.
  const QPoint back(start.x() + 90, start.y() + 60);
  drag_to(*canvas, back);
  frames.save(back);
  frames.save(back);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(back));

  // Over the left ruler the view scrolls back, until the pan limit stops it.
  const QPoint on_left_ruler(static_cast<int>(area.left()) - 10, start.y() + 20);
  drag_to(*canvas, on_left_ruler);
  frames.save(on_left_ruler);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  before_origin = origin();
  CHECK(canvas->step_drag_edge_scroll_for_testing());
  CHECK(origin().x() > before_origin.x());
  int until_limit = 0;
  while (canvas->step_drag_edge_scroll_for_testing() && until_limit < 2000) {
    ++until_limit;
    if (until_limit <= 14) {
      frames.save(on_left_ruler);
    }
  }
  CHECK(until_limit > 0 && until_limit < 2000);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  before_origin = origin();
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  CHECK(origin() == before_origin);
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_left_ruler));

  // The real timer runs the same steps: a still pointer on the scroll bar keeps scrolling.
  drag_to(*canvas, on_vertical_bar);
  const auto timed_before = steps();
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(true);
  CHECK(process_events_until([&] { return steps() - timed_before >= 3; }, 3000));
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_vertical_bar));

  // Another application takes over mid-drag (its release may never arrive here): the
  // scrolling stops, and the drag's next move tracks it again.
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  {
    QEvent deactivate(QEvent::ApplicationDeactivate);
    QApplication::sendEvent(qApp, &deactivate);
  }
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
  before_origin = origin();
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(true);
  process_events_for(80);
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
  CHECK(origin() == before_origin);
  drag_to(*canvas, on_vertical_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  CHECK(canvas->step_drag_edge_scroll_for_testing());
  CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_vertical_bar));

  // The release drops the layer there and ends the scrolling.
  const auto final_delta = canvas->move_drag_delta_for_testing();
  send_mouse(*canvas, QEvent::MouseButtonRelease, on_vertical_bar, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
  const auto released_steps = steps();
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(true);
  process_events_for(120);
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
  CHECK(steps() == released_steps);
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  const auto* layer = document.find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() + final_delta.x() &&
        layer->bounds().y == scene.bounds.y() + final_delta.y());
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() && layer->bounds().y == scene.bounds.y());
}

// With the tool palette on the right (GitHub issue 865) the canvas starts at the window's left
// edge, with no toolbox between them (philipzae's point there, GitHub issue 809). A Move drag
// still runs past it: over the left ruler the view scrolls back, past the window's edge the
// drag is held with the layer following the pointer, and the release drops it there as one
// Move step. In both right-hand spots.
void ui_move_drag_past_the_left_edge_with_the_palette_on_the_right() {
  for (const auto position :
       {patchy::ui::ToolPalettePosition::RightEdge, patchy::ui::ToolPalettePosition::BesidePanels}) {
    patchy::ui::MainWindow window;
    const auto scene = prepare_move_scene(window, 4.0);
    window.set_tool_palette_position(position);
    process_events_for(30);
    auto* canvas = require_canvas(window);
    CHECK(canvas->mapTo(&window, QPoint(0, 0)).x() <= 4);
    const auto area = canvas->view_content_rect();
    CHECK(area.left() >= 16.0);  // the left ruler
    const auto origin = [canvas] { return canvas->widget_position_f(QPointF(0, 0)); };
    const auto start = canvas->widget_position_for_document_point(scene.bounds.center());
    const auto start_document = canvas->document_point_for_widget_position(start);
    const auto expected_delta = [&](QPoint pointer) {
      return canvas->document_point_for_widget_position(pointer) - start_document;
    };
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    drag_to(*canvas, start + QPoint(30, 10));
    // Scroll right first, so there is room to scroll back.
    const QPoint on_vertical_bar(static_cast<int>(area.right()) + 6, start.y() + 10);
    drag_to(*canvas, on_vertical_bar);
    for (int step = 0; step < 8; ++step) {
      CHECK(canvas->step_drag_edge_scroll_for_testing());
    }
    // Over the left ruler, at the window's edge, the view scrolls back.
    const QPoint on_left_ruler(static_cast<int>(area.left()) - 8, start.y() + 10);
    drag_to(*canvas, on_left_ruler);
    CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
    const auto before = origin();
    CHECK(canvas->step_drag_edge_scroll_for_testing());
    CHECK(origin().x() > before.x());
    CHECK(canvas->move_drag_delta_for_testing() == expected_delta(on_left_ruler));
    // Past the window's left edge: held, the layer under the pointer, nothing scrolls.
    const QPoint outside = canvas->mapFrom(&window, QPoint(-60, window.height() / 2));
    drag_to(*canvas, outside);
    CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
    const auto held = origin();
    CHECK(!canvas->step_drag_edge_scroll_for_testing());
    CHECK(origin() == held);
    const auto final_delta = canvas->move_drag_delta_for_testing();
    CHECK(final_delta == expected_delta(outside));
    CHECK(final_delta.x() < 0);
    send_mouse(*canvas, QEvent::MouseButtonRelease, outside, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
    const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
    CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() + final_delta.x() &&
          layer->bounds().y == scene.bounds.y() + final_delta.y());
    MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
    CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() && layer->bounds().y == scene.bounds.y());
    window.set_tool_palette_position(patchy::ui::ToolPalettePosition::Left);
  }
}

// A document that fits the view has nothing to scroll to: the drag is tracked, nothing moves.
void ui_move_drag_edge_scroll_leaves_a_fitting_document_alone() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 0.5);
  auto* canvas = require_canvas(window);
  canvas->center_document_in_view();
  QApplication::processEvents();
  const auto area = canvas->view_content_rect();
  const auto before = canvas->widget_position_f(QPointF(0, 0));
  const auto start = canvas->widget_position_for_document_point(scene.bounds.center());
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  drag_to(*canvas, start + QPoint(30, 10));
  const QPoint on_bar(static_cast<int>(area.right()) + 6, start.y());
  drag_to(*canvas, on_bar);
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  CHECK(canvas->widget_position_f(QPointF(0, 0)) == before);
  CHECK(canvas->render_cache_diagnostics().drag_edge_scroll_steps == 0);
  send_mouse(*canvas, QEvent::MouseButtonRelease, on_bar, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x > scene.bounds.x());
}

// In a turned view the scroll still goes the way the pointer left the viewport on screen, and
// the layer still ends under the pointer's document point.
void ui_move_drag_edge_scroll_follows_screen_directions_in_a_rotated_view() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 4.0);
  auto* canvas = require_canvas(window);
  canvas->set_view_rotation(90.0);
  canvas->center_view_on_document_point(QPointF(400, 300));
  QApplication::processEvents();
  const auto area = canvas->view_content_rect();
  // Put the box under the view's center, wherever the turned view shows that.
  auto& document = MainWindowTestAccess::document(window);
  auto* layer = document.find_layer(scene.box);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  layer->set_bounds(patchy::Rect{370, 280, scene.bounds.width(), scene.bounds.height()});
  canvas->document_changed();
  QApplication::processEvents();
  const auto bounds_before = std::as_const(document).find_layer(scene.box)->bounds();
  const auto start = canvas->widget_position_for_document_point(QPoint(400, 300));
  CHECK(area.contains(QPointF(start)));
  const auto start_document = canvas->document_point_for_widget_position(start);
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  drag_to(*canvas, start + QPoint(30, 12));
  CHECK(canvas->move_drag_delta_for_testing() ==
        canvas->document_point_for_widget_position(start + QPoint(30, 12)) - start_document);
  const QPoint on_vertical_bar(static_cast<int>(area.right()) + 6, start.y());
  drag_to(*canvas, on_vertical_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  const QPointF watched_document(400, 300);
  const auto before = canvas->widget_position_f(watched_document);
  for (int step = 0; step < 8; ++step) {
    CHECK(canvas->step_drag_edge_scroll_for_testing());
  }
  // The image moved left on screen and not up or down, though the document is on its side.
  const auto after = canvas->widget_position_f(watched_document);
  CHECK(before.x() - after.x() > 8.0 * patchy::ui::kDragEdgeScrollMinStep - 0.01);
  CHECK(std::abs(before.y() - after.y()) < 0.01);
  const auto expected = canvas->document_point_for_widget_position(on_vertical_bar) - start_document;
  CHECK(canvas->move_drag_delta_for_testing() == expected);
  send_mouse(*canvas, QEvent::MouseButtonRelease, on_vertical_bar, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto bounds_after = std::as_const(document).find_layer(scene.box)->bounds();
  CHECK(bounds_after.x == bounds_before.x + expected.x() && bounds_after.y == bounds_before.y + expected.y());
}

// The Wayland drag rule: queued moves still coalesce while the view edge-scrolls, and a scroll
// step takes the place of a recorded move's own apply (one preview update for both).
void ui_move_drag_edge_scroll_coalesces_queued_moves() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 4.0);
  auto* canvas = require_canvas(window);
  canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
  const auto diagnostics = [canvas] { return canvas->render_cache_diagnostics(); };
  const auto area = canvas->view_content_rect();
  const auto start = canvas->widget_position_for_document_point(scene.bounds.center());
  const auto start_document = canvas->document_point_for_widget_position(start);
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(10, 0), Qt::NoButton, Qt::LeftButton);  // starts the drag
  QApplication::processEvents();
  QApplication::processEvents();
  // Thirty queued moves that end on the scroll bar: one applies, 29 coalesce, the drag stands
  // at the last and the scroller is armed for it.
  const int bar_x = static_cast<int>(area.right()) + 3;
  const auto before = diagnostics();
  for (int move = 1; move <= 30; ++move) {
    const QPoint position(bar_x - 30 + move, start.y() + move);
    post_move(*canvas, position, canvas->mapToGlobal(position));
  }
  QApplication::processEvents();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(diagnostics().drag_moves_coalesced - before.drag_moves_coalesced == 29);
  const QPoint burst_end(bar_x, start.y() + 30);
  CHECK(canvas->move_drag_delta_for_testing() == canvas->document_point_for_widget_position(burst_end) - start_document);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  CHECK(canvas->step_drag_edge_scroll_for_testing());
  CHECK(canvas->move_drag_delta_for_testing() == canvas->document_point_for_widget_position(burst_end) - start_document);

  // A move applied (it opens a pass), then one recorded deeper in the bar: the next scroll
  // step reads the recorded pointer and applies it, and the pass end has nothing left to do.
  const QPoint applied(bar_x + 2, start.y() + 40);
  const QPoint recorded(bar_x + 8, start.y() + 44);
  deliver_move(*canvas, applied, canvas->mapToGlobal(applied));
  deliver_move(*canvas, recorded, canvas->mapToGlobal(recorded));
  const auto mid = diagnostics();
  CHECK(mid.drag_moves_coalesced - before.drag_moves_coalesced == 30);
  const auto origin_before = canvas->widget_position_f(QPointF(0, 0));
  CHECK(canvas->step_drag_edge_scroll_for_testing());
  const auto scrolled = origin_before.x() - canvas->widget_position_f(QPointF(0, 0)).x();
  const auto recorded_step = patchy::ui::drag_edge_scroll_step(canvas->drag_edge_scroll_area(), QPointF(recorded));
  CHECK(std::abs(scrolled - recorded_step.x()) < 0.01);
  CHECK(canvas->move_drag_delta_for_testing() == canvas->document_point_for_widget_position(recorded) - start_document);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(diagnostics().drag_moves_replayed == mid.drag_moves_replayed);
  CHECK(canvas->move_drag_delta_for_testing() == canvas->document_point_for_widget_position(recorded) - start_document);

  const auto final_delta = canvas->move_drag_delta_for_testing();
  send_mouse(*canvas, QEvent::MouseButtonRelease, recorded, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() + final_delta.x() &&
        layer->bounds().y == scene.bounds.y() + final_delta.y());
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x());
}

// A Free Transform move scrolls the same way; a handle drag (a resize) does not.
void ui_free_transform_move_drag_scrolls_view_and_handle_drag_does_not() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 4.0);
  auto* canvas = require_canvas(window);
  const auto area = canvas->view_content_rect();
  const auto center = canvas->widget_position_for_document_point(scene.bounds.center());
  send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  if (!canvas->free_transform_active()) {
    return;
  }
  const auto box_x = [&] {
    return canvas->free_transform_preview_delta_for_testing().map(QPointF(scene.bounds.topLeft())).x();
  };
  const auto center_document = canvas->document_point_for_widget_position(QPointF(center));
  send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  drag_to(*canvas, center + QPoint(30, 0));
  const QPoint on_bar(static_cast<int>(area.right()) + 6, center.y());
  drag_to(*canvas, on_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  const auto x_before = box_x();
  const auto origin_before = canvas->widget_position_f(QPointF(0, 0));
  for (int step = 0; step < 8; ++step) {
    CHECK(canvas->step_drag_edge_scroll_for_testing());
  }
  CHECK(origin_before.x() - canvas->widget_position_f(QPointF(0, 0)).x() > 8.0 * patchy::ui::kDragEdgeScrollMinStep - 0.01);
  CHECK(box_x() > x_before + 5.0);
  const auto expected_x =
      scene.bounds.x() + (canvas->document_point_for_widget_position(QPointF(on_bar)).x() - center_document.x());
  CHECK(std::abs(box_x() - expected_x) < 1.01);  // the move lands on whole pixels
  // Over a panel a Free Transform move pauses, like a Move drag, and carries on from the bar.
  drag_to(*canvas, QPoint(canvas->width() + 120, center.y()));
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Paused);
  const auto origin_paused = canvas->widget_position_f(QPointF(0, 0));
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  CHECK(canvas->widget_position_f(QPointF(0, 0)) == origin_paused);
  drag_to(*canvas, on_bar);
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling);
  CHECK(std::abs(box_x() - expected_x) < 1.01);
  send_mouse(*canvas, QEvent::MouseButtonRelease, on_bar, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);

  // A corner handle dragged onto the scroll bar resizes and leaves the view alone.
  const auto corner_document = canvas->free_transform_preview_delta_for_testing().map(QPointF(scene.bounds.topLeft()));
  const auto corner = canvas->widget_position_f(corner_document).toPoint();
  if (area.contains(QPointF(corner))) {
    send_mouse(*canvas, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton);
    drag_to(*canvas, corner + QPoint(-10, -10));
    drag_to(*canvas, QPoint(corner.x(), static_cast<int>(area.bottom()) + 5));
    const auto origin_held = canvas->widget_position_f(QPointF(0, 0));
    CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
    CHECK(!canvas->step_drag_edge_scroll_for_testing());
    CHECK(canvas->widget_position_f(QPointF(0, 0)) == origin_held);
    send_mouse(*canvas, QEvent::MouseButtonRelease, QPoint(corner.x(), static_cast<int>(area.bottom()) + 5),
               Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  } else {
    CHECK(false);  // the scene should keep the box's corner on screen
  }
  // Escape during a move that is scrolling cancels the session as before, and the view stops.
  const auto inside = canvas->widget_position_f(
      canvas->free_transform_preview_delta_for_testing().map(QPointF(scene.bounds.center()))).toPoint();
  CHECK(area.contains(QPointF(inside)));
  send_mouse(*canvas, QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton);
  drag_to(*canvas, inside + QPoint(20, 0));
  const QPoint on_bar_again(static_cast<int>(area.right()) + 6, inside.y());
  drag_to(*canvas, on_bar_again);
  CHECK(canvas->step_drag_edge_scroll_for_testing());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  const auto origin_after_escape = canvas->widget_position_f(QPointF(0, 0));
  CHECK(!canvas->step_drag_edge_scroll_for_testing());
  CHECK(canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle);
  CHECK(canvas->widget_position_f(QPointF(0, 0)) == origin_after_escape);
  send_mouse(*canvas, QEvent::MouseButtonRelease, on_bar_again, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto* layer = std::as_const(MainWindowTestAccess::document(window)).find_layer(scene.box);
  CHECK(layer != nullptr && layer->bounds().x == scene.bounds.x() && layer->bounds().y == scene.bounds.y());
}

// With the rulers off the left and top sides have nothing beside the view inside the canvas:
// the strip just past the canvas edge scrolls instead, and farther out still pauses.
void ui_drag_edge_scroll_area_without_rulers_uses_the_strip_past_the_canvas_edge() {
  patchy::ui::MainWindow window;
  const auto scene = prepare_move_scene(window, 4.0);
  auto* canvas = require_canvas(window);
  canvas->set_rulers_visible(false);
  canvas->scroll_view(CanvasWidget::ViewScroll::BottomRight);
  QApplication::processEvents();
  const auto view = canvas->view_content_rect();
  CHECK(view.left() == 0.0 && view.top() == 0.0);
  const auto area = canvas->drag_edge_scroll_area();
  CHECK(area.band.left() < -8.0 && area.band.top() < -8.0);
  CHECK(area.band.right() == canvas->width() && area.band.bottom() == canvas->height());
  CHECK(patchy::ui::drag_edge_scroll_step(area, QPointF(-5, 200)).x() < 0.0);
  CHECK(patchy::ui::drag_edge_scroll_step(area, QPointF(0, 200)).x() < 0.0);  // the view's outermost pixel
  CHECK(patchy::ui::drag_edge_scroll_step(area, QPointF(1, 200)).isNull());
  CHECK(patchy::ui::drag_edge_scroll_step(area, QPointF(-60, 200)).isNull());
  CHECK(patchy::ui::drag_edge_scroll_step(area, QPointF(200, -5)).y() < 0.0);
  // With the rulers on, the rulers are the band and the canvas edge ends it.
  canvas->set_rulers_visible(true);
  QApplication::processEvents();
  const auto ruled = canvas->drag_edge_scroll_area();
  CHECK(ruled.band == QRectF(canvas->rect()));
  CHECK(ruled.view == canvas->view_content_rect());
  Q_UNUSED(scene);
}

int selected_characters(const QTextEdit& editor) {
  return editor.textCursor().selectionEnd() - editor.textCursor().selectionStart();
}

int selected_lines(const QTextEdit& editor) {
  return static_cast<int>(editor.textCursor().selectedText().count(QChar(0x2029))) + 1;
}

// A text selection drag in a tall, wide text layer at high zoom, three ways: inside the open
// line, from the press that opens a closed line, and on the overlay a turned view edits
// through. Over the horizontal scroll bar the view scrolls down and the selection grows past
// the lines that were on screen. Farther out it never pauses (the follow-up on GitHub issue
// 809): over the status bar and below the window the view keeps scrolling down, over a panel
// and right of the window it scrolls right and the selection keeps growing, over the toolbox
// and above the canvas it scrolls back, each at the capped speed with the anchor kept. Back on
// the text it selects from the original anchor to the glyph under the pointer.
void ui_text_selection_drag_scrolls_view_and_extends_selection() {
  patchy::ui::MainWindow window;
  show_window(window);  // a 1024 x 768 document
  window.set_cli_automation_mode(true);  // Match --run-script's missing-font substitution on Linux.
  auto* canvas = require_canvas(window);
  canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
  canvas->set_rulers_visible(true);
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  MainWindowTestAccess::add_text_at(window, QPoint(40, 60));
  process_events_for(150);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  QStringList lines;
  for (int line = 1; line <= 14; ++line) {
    lines << QStringLiteral("Line %1 of the story runs on past the edge of the view").arg(line, 2, 10, QLatin1Char('0'));
  }
  editor->setPlainText(lines.join(QLatin1Char('\n')));
  process_events_for(150);
  send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
  process_events_for(200);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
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
    return;
  }
  // A zoom at which the story is about three views tall.
  canvas->set_zoom(std::max(1.0, 3.0 * canvas->view_content_rect().height() / std::max(1, bounds.height)));
  QApplication::processEvents();
  const double line_height = static_cast<double>(bounds.height) / 14.0;
  const auto steps = [canvas] { return canvas->render_cache_diagnostics().drag_edge_scroll_steps; };
  const auto origin = [canvas] { return canvas->widget_position_f(QPointF(0, 0)); };
  const auto open_editor = [canvas] { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); };
  const auto place_view = [&] {
    canvas->scroll_view(CanvasWidget::ViewScroll::TopLeft);
    QApplication::processEvents();
  };
  // Canvas points on the story: `line` counts from 0, `along` is document pixels from its left.
  const auto on_line = [&](double line, int along) {
    return canvas->widget_position_f(QPointF(bounds.x + along, bounds.y + (line + 0.5) * line_height)).toPoint();
  };
  struct Drag {
    int visible_lines{0};
    int lines_in_view{0};
    int lines_after_scroll{0};
    int characters_after_scroll{0};
    int anchor{0};
    int anchor_after_pause{0};
    int characters_back{0};
    int characters_expected_back{0};
    int characters_grown_over_panel{0};
    double scrolled{0.0};
    bool scrolling{false};
    bool anywhere{false};         // the drag's reach, read while it runs
    bool over_another_widget{false};
    bool never_paused{false};     // every step past the band scrolled, at the capped speed
    bool scrolled_back{false};    // left and up again took the view back where it was
    bool ended{false};
  };
  // `send` delivers a press, move or release of the drag at a canvas point.
  // A non-empty `artifact` saves the canvas when the pointer reaches the scroll bar and after
  // the view scrolled.
  const auto run_drag = [&](const std::function<void(QEvent::Type, QPoint)>& send, const std::string& artifact) {
    Drag result;
    std::optional<FrameRecorder> frames;
    if (!artifact.empty()) {
      frames.emplace(window, *canvas, QStringLiteral("text"));
    }
    const auto frame = [&frames](QPoint canvas_point) {
      if (frames.has_value()) {
        frames->save(canvas_point);
      }
    };
    const auto area = canvas->view_content_rect();
    const auto press = on_line(0.0, 30);
    CHECK(area.contains(QPointF(press)));
    send(QEvent::MouseButtonPress, press);
    process_events_for(120);
    auto* open = open_editor();
    CHECK(open != nullptr);
    if (open == nullptr) {
      return result;
    }
    result.anchor = open->textCursor().anchor();
    // Lines of the story on screen before anything scrolls.
    result.visible_lines = static_cast<int>(
        (canvas->document_point_for_widget_position(QPointF(area.left(), area.bottom())).y() - bounds.y) /
        line_height);
    frame(press);
    send(QEvent::MouseMove, on_line(1.0, 120));
    process_events_for(30);
    frame(on_line(1.0, 120));
    result.lines_in_view = selected_lines(*open);
    const QPoint on_bar(press.x() + 150, static_cast<int>(area.bottom()) + 5);
    CHECK(canvas->scroll_bar_at(on_bar));
    send(QEvent::MouseMove, on_bar);
    process_events_for(30);
    result.scrolling = canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling;
    const auto origin_before = origin();
    if (!artifact.empty()) {
      save_widget_artifact(artifact + "_on_scroll_bar", *canvas);
    }
    int last = selected_characters(*open);
    bool grew_every_time = true;
    const int wanted = static_cast<int>(std::ceil(line_height * canvas->zoom() * 4.0 / patchy::ui::kDragEdgeScrollMinStep));
    frame(on_bar);
    for (int step = 0; step < wanted && canvas->step_drag_edge_scroll_for_testing(); ++step) {
      if (step % 5 == 4) {
        frame(on_bar);
      }
      open = open_editor();
      if (open == nullptr) {
        break;
      }
      const int now = selected_characters(*open);
      grew_every_time = grew_every_time && now >= last;
      last = now;
    }
    CHECK(grew_every_time);
    open = open_editor();
    CHECK(open != nullptr);
    if (open == nullptr) {
      return result;
    }
    result.scrolled = origin_before.y() - origin().y();
    if (!artifact.empty()) {
      process_events_for(120);  // the session's preview of the new selection
      save_widget_artifact(artifact + "_scrolled", *canvas);
    }
    result.lines_after_scroll = selected_lines(*open);
    result.characters_after_scroll = selected_characters(*open);
    result.anywhere = canvas->drag_edge_scroll_area().reach == patchy::ui::DragEdgeScrollReach::Anywhere;

    // Past the rulers and scroll bars nothing pauses. `steps` timer steps with the pointer at
    // `point` each scroll the view by `expected` (the capped step: the pointer is far out).
    result.never_paused = true;
    const auto scroll_from = [&](QPoint point, int count, QPointF expected, int frame_every) {
      send(QEvent::MouseMove, point);
      process_events_for(30);
      bool ok = canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling;
      frame(point);
      for (int step = 0; step < count && ok; ++step) {
        const auto before = origin();
        ok = canvas->step_drag_edge_scroll_for_testing();
        const auto moved = before - origin();
        ok = ok && std::abs(moved.x() - expected.x()) < 0.01 && std::abs(moved.y() - expected.y()) < 0.01;
        if (step % frame_every == frame_every - 1) {
          frame(point);
        }
      }
      ok = ok && canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Scrolling;
      result.never_paused = result.never_paused && ok;
      return ok;
    };
    const double cap = patchy::ui::kDragEdgeScrollMaxStep;
    const auto origin_before_far = origin();
    // Over a panel beside the canvas, level with a line that is on screen: the view scrolls
    // right and the selection grows along that line.
    const auto panel_line =
        std::floor((canvas->document_point_for_widget_position(area.center()).y() - bounds.y) / line_height);
    const QPoint over_panel(canvas->width() + 120, on_line(panel_line, 0).y());
    {
      const auto* under = window.childAt(canvas->mapTo(&window, over_panel));
      result.over_another_widget = under != nullptr && under != canvas && !canvas->isAncestorOf(under);
    }
    send(QEvent::MouseMove, over_panel);
    process_events_for(30);
    open = open_editor();
    const int characters_at_panel = open == nullptr ? 0 : selected_characters(*open);
    CHECK(scroll_from(over_panel, 16, QPointF(cap, 0.0), 1));
    open = open_editor();
    CHECK(open != nullptr);
    if (open == nullptr) {
      return result;
    }
    result.characters_grown_over_panel = selected_characters(*open) - characters_at_panel;
    if (!artifact.empty()) {
      process_events_for(120);  // the session's preview of the new selection
      save_widget_artifact(artifact + "_scrolled_over_panel", window);
    }
    // Right of the window, and below it: still scrolling.
    const auto outside = canvas->mapFrom(&window, QPoint(window.width() + 300, window.height() + 200));
    CHECK(scroll_from(QPoint(outside.x(), over_panel.y()), 4, QPointF(cap, 0.0), 2));
    // Over the status bar, then below the window: down.
    CHECK(scroll_from(QPoint(press.x() + 150, canvas->height() + 40), 6, QPointF(0.0, cap), 2));
    CHECK(scroll_from(QPoint(press.x() + 150, outside.y()), 4, QPointF(0.0, cap), 2));
    // Past a corner of the window: both ways at once.
    CHECK(scroll_from(outside, 2, QPointF(cap, cap), 1));
    // Over the toolbox and above the canvas (the tabs, the options bar): back again, as far.
    CHECK(scroll_from(QPoint(-60, over_panel.y()), 22, QPointF(-cap, 0.0), 2));
    CHECK(scroll_from(QPoint(press.x() + 150, -40), 12, QPointF(0.0, -cap), 2));
    result.scrolled_back = std::abs(origin().x() - origin_before_far.x()) < 0.01 &&
                           std::abs(origin().y() - origin_before_far.y()) < 0.01;
    open = open_editor();
    CHECK(open != nullptr);
    if (open == nullptr) {
      return result;
    }
    result.anchor_after_pause = open->textCursor().anchor();
    // Back on the text, on a line that is on screen now.
    const auto shown_line =
        std::floor((canvas->document_point_for_widget_position(area.center()).y() - bounds.y) / line_height);
    const auto back = on_line(shown_line, 100);
    CHECK(area.contains(QPointF(back)));
    send(QEvent::MouseMove, back);
    process_events_for(30);
    for (int held = 0; held < 6; ++held) {
      frame(back);
    }
    result.characters_back = selected_characters(*open);
    // The anchor is on line 0, so the selection now ends on `shown_line`.
    result.characters_expected_back = selected_lines(*open) == static_cast<int>(shown_line) + 1 ? result.characters_back : -1;
    CHECK(open->textCursor().anchor() == result.anchor);
    send(QEvent::MouseButtonRelease, back);
    process_events_for(30);
    result.ended = canvas->drag_edge_scroll_state() == DragEdgeScroller::State::Idle;
    const auto after_release = steps();
    canvas->set_drag_edge_scroll_timer_enabled_for_testing(true);
    process_events_for(100);
    canvas->set_drag_edge_scroll_timer_enabled_for_testing(false);
    CHECK(steps() == after_release);
    return result;
  };
  const auto check = [&](const char* name, const Drag& drag) {
    std::printf("[INFO] %s: %d lines on screen, %d selected in view, %d after scrolling %.0f px, %d characters; "
                "%d more over the panel; %d back on the text\n",
                name, drag.visible_lines, drag.lines_in_view, drag.lines_after_scroll, drag.scrolled,
                drag.characters_after_scroll, drag.characters_grown_over_panel, drag.characters_back);
    CHECK(drag.visible_lines >= 2 && drag.visible_lines < 12);
    CHECK(drag.lines_in_view == 2);
    CHECK(drag.scrolling);
    CHECK(drag.scrolled > 3.0 * line_height * canvas->zoom());
    // The selection reaches past the lines that were on screen when the drag began.
    CHECK(drag.lines_after_scroll > drag.visible_lines + 2);
    // Past the rulers and scroll bars it kept scrolling, and selecting.
    CHECK(drag.anywhere);
    CHECK(drag.over_another_widget);
    CHECK(drag.never_paused);
    CHECK(drag.characters_grown_over_panel > 0);
    CHECK(drag.scrolled_back);
    CHECK(drag.anchor_after_pause == drag.anchor);
    CHECK(drag.characters_back > 0 && drag.characters_back == drag.characters_expected_back);
    CHECK(drag.characters_back < drag.characters_after_scroll);
    CHECK(drag.ended);
  };

  // 1. The press that opens the closed line, and the drag that follows it (canvas events).
  place_view();
  canvas->setFocus(Qt::MouseFocusReason);
  QApplication::processEvents();
  const auto entry = run_drag([&](QEvent::Type type, QPoint point) {
    send_mouse(*canvas, type, point, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
               type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton);
  }, std::string());
  check("press and drag on a closed line", entry);

  // 2. A drag inside the line that is open now (the editor's viewport takes the events).
  CHECK(open_editor() != nullptr);
  if (open_editor() == nullptr) {
    return;
  }
  place_view();
  process_events_for(60);
  const auto inside = run_drag([&](QEvent::Type type, QPoint point) {
    auto* open = open_editor();
    if (open == nullptr || open->viewport() == nullptr) {
      CHECK(false);
      return;
    }
    auto* viewport = open->viewport();
    QMouseEvent event(type, QPointF(viewport->mapFrom(canvas, point)), QPointF(canvas->mapToGlobal(point)),
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &event);
    QApplication::processEvents();
  }, "ui_issue_809_text_selection_drag");
  check("drag inside the open line", inside);
  if (auto* open = open_editor(); open != nullptr) {
    send_key(*open, Qt::Key_Escape);
    process_events_for(200);
  }

  // 3. The same in a turned view, where the session edits through its overlay.
  canvas->set_view_rotation(3.0);
  process_events_for(100);
  place_view();
  MainWindowTestAccess::edit_text_layer(window, *text_id);
  process_events_for(200);
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
  CHECK(open_editor() != nullptr && overlay != nullptr && overlay->isVisible());
  if (open_editor() == nullptr || overlay == nullptr) {
    return;
  }
  place_view();
  process_events_for(60);
  const auto turned = run_drag([&](QEvent::Type type, QPoint point) {
    QMouseEvent event(type, QPointF(overlay->mapFrom(canvas, point)), QPointF(canvas->mapToGlobal(point)),
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(overlay, &event);
    QApplication::processEvents();
  }, std::string());
  check("drag on the overlay of a turned view", turned);
  if (auto* open = open_editor(); open != nullptr) {
    send_key(*open, Qt::Key_Escape);
    process_events_for(200);
  }
  canvas->set_view_rotation(0.0);
  process_events_for(50);
}

}  // namespace

std::vector<patchy::test::TestCase> drag_edge_scroll_tests() {
  return {
      {"ui_drag_edge_scroll_step_is_bounded_and_pauses_outside_the_band",
       ui_drag_edge_scroll_step_is_bounded_and_pauses_outside_the_band},
      {"ui_move_drag_scrolls_view_from_scroll_bars_and_layer_follows",
       ui_move_drag_scrolls_view_from_scroll_bars_and_layer_follows},
      {"ui_move_drag_edge_scroll_leaves_a_fitting_document_alone",
       ui_move_drag_edge_scroll_leaves_a_fitting_document_alone},
      {"ui_move_drag_past_the_left_edge_with_the_palette_on_the_right",
       ui_move_drag_past_the_left_edge_with_the_palette_on_the_right},
      {"ui_move_drag_edge_scroll_follows_screen_directions_in_a_rotated_view",
       ui_move_drag_edge_scroll_follows_screen_directions_in_a_rotated_view},
      {"ui_move_drag_edge_scroll_coalesces_queued_moves", ui_move_drag_edge_scroll_coalesces_queued_moves},
      {"ui_free_transform_move_drag_scrolls_view_and_handle_drag_does_not",
       ui_free_transform_move_drag_scrolls_view_and_handle_drag_does_not},
      {"ui_drag_edge_scroll_area_without_rulers_uses_the_strip_past_the_canvas_edge",
       ui_drag_edge_scroll_area_without_rulers_uses_the_strip_past_the_canvas_edge},
      {"ui_text_selection_drag_scrolls_view_and_extends_selection",
       ui_text_selection_drag_scrolls_view_and_extends_selection},
  };
}
