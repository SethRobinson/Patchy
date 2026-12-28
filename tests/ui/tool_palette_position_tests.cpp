// Where the tool palette sits (GitHub issue 865; docs/tool-palette-position.md): the left
// edge, the right edge past the panel column, or beside the panel column. Window > Tool
// Palette Layout, the Customize Tool Palette dialog and the grip drag move it; the layout record keeps it; Reset Panels puts it
// back on the left. On the right its flyouts and its overflow columns open toward the canvas.
#include "core/document.hpp"
#include "ui/app_settings.hpp"
#include "ui/app_style.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/tool_palette_layout.hpp"
#include "ui/tool_palette_position.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "scripting_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QPushButton>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPointer>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QSplitterHandle>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::test::ui::SettingsGroupRestorer;
using patchy::test::ui::SettingsValueRestorer;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::ToolPalettePosition;

QRect window_rect(const QWidget& widget, const QWidget& window) {
  return {widget.mapTo(&window, QPoint(0, 0)), widget.size()};
}

const char* position_action_name(ToolPalettePosition position) {
  switch (position) {
    case ToolPalettePosition::RightEdge:
      return "windowToolPaletteRightEdgeAction";
    case ToolPalettePosition::BesidePanels:
      return "windowToolPaletteBesidePanelsAction";
    case ToolPalettePosition::Left:
      break;
  }
  return "windowToolPaletteLeftAction";
}

const char* position_name(ToolPalettePosition position) {
  switch (position) {
    case ToolPalettePosition::RightEdge:
      return "right edge";
    case ToolPalettePosition::BesidePanels:
      return "beside panels";
    case ToolPalettePosition::Left:
      break;
  }
  return "left";
}

struct Workspace {
  QToolBar* palette{nullptr};
  QTabWidget* tabs{nullptr};
  QWidget* column{nullptr};
  QWidget* handle{nullptr};
  QMainWindow* host{nullptr};
  QToolButton* extension{nullptr};
  patchy::ui::ToolPaletteFooter* footer{nullptr};
  [[nodiscard]] bool found() const {
    return palette != nullptr && tabs != nullptr && column != nullptr && handle != nullptr && host != nullptr &&
           extension != nullptr && footer != nullptr;
  }
};

Workspace find_workspace(patchy::ui::MainWindow& window) {
  Workspace found;
  found.palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  found.tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  found.column = MainWindowTestAccess::panel_column(window);
  found.handle = window.findChild<QSplitterHandle*>(QStringLiteral("rightDockResizeHandle"));
  found.host = window.findChild<QMainWindow*>(QStringLiteral("workspaceCanvasHost"));
  if (found.palette != nullptr) {
    found.extension = found.palette->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
    found.footer = found.palette->findChild<patchy::ui::ToolPaletteFooter*>(QStringLiteral("toolPaletteFooter"));
  }
  CHECK(found.found());
  return found;
}

// The palette where `position` puts it, beside and clear of the canvas and the column.
void check_palette_at(patchy::ui::MainWindow& window, const Workspace& workspace, ToolPalettePosition position,
                      const std::string& context) {
  const auto palette = window_rect(*workspace.palette, window);
  const auto tabs = window_rect(*workspace.tabs, window);
  const auto column = window_rect(*workspace.column, window);
  const auto handle = window_rect(*workspace.handle, window);
  const auto central = window_rect(*window.centralWidget(), window);
  std::printf("  %s, %s: palette %d..%d (min %d, max %d, hint %d, extension %s), tabs %d..%d, handle %d..%d, "
              "column %d..%d, window %d\n",
              context.c_str(), position_name(position), palette.left(), palette.right(),
              workspace.palette->minimumWidth(), workspace.palette->maximumWidth(),
              workspace.palette->sizeHint().width(), workspace.extension->isVisible() ? "shown" : "hidden",
              tabs.left(), tabs.right(), handle.left(), handle.right(), column.left(), column.right(), window.width());
  CHECK(workspace.palette->isVisible());
  CHECK(window.tool_palette_position() == position);
  CHECK(require_action(window, position_action_name(position))->isChecked());
  CHECK(!palette.intersects(tabs));
  CHECK(!palette.intersects(column));
  CHECK(!palette.intersects(handle));
  // The palette spans the central area's height.
  CHECK(palette.top() == central.top() && palette.height() == central.height());
  const bool on_right = position != ToolPalettePosition::Left;
  CHECK(workspace.palette->property(patchy::ui::kToolPaletteOnRightProperty).toBool() == on_right);
  CHECK(workspace.footer->border_on_left() == on_right);
  CHECK(workspace.extension->property("toolPaletteChevron").toString() ==
        (on_right ? QStringLiteral("left") : QStringLiteral("right")));
  switch (position) {
    case ToolPalettePosition::Left:
      CHECK(window.toolBarArea(workspace.palette) == Qt::LeftToolBarArea);
      CHECK(palette.left() <= 2);
      CHECK(palette.right() < tabs.left() && tabs.left() - palette.right() <= 4);
      CHECK(handle.right() < column.left());
      break;
    case ToolPalettePosition::RightEdge:
      CHECK(window.toolBarArea(workspace.palette) == Qt::RightToolBarArea);
      CHECK(palette.right() >= window.width() - 3);
      CHECK(column.right() < palette.left() && palette.left() - column.right() <= 4);
      CHECK(tabs.left() <= 2);
      break;
    case ToolPalettePosition::BesidePanels:
      CHECK(workspace.palette->parentWidget() == workspace.host);
      CHECK(workspace.host->toolBarArea(workspace.palette) == Qt::RightToolBarArea);
      CHECK(tabs.right() < palette.left() && palette.left() - tabs.right() <= 4);
      CHECK(palette.right() < handle.left() && handle.left() - palette.right() <= 2);
      CHECK(tabs.left() <= 2);
      break;
  }
  // The drag's outline for the spot covers the palette where it now sits.
  const auto spot = window.tool_palette_spot_rect(position);
  CHECK(spot.left() == palette.left() && spot.width() == palette.width());
  CHECK(spot.top() == palette.top() && spot.height() == palette.height());
}

void move_palette(patchy::ui::MainWindow& window, ToolPalettePosition position) {
  require_action(window, position_action_name(position))->trigger();
  QApplication::processEvents();
  QApplication::processEvents();
}

// Each spot from the menu, at every toolbar icon size: the palette sits beside the window's
// edge or the panel column, clear of the canvas, the canvas keeps the width it had on the left
// and the document point at the middle of the view stays there.
void ui_tool_palette_moves_to_each_position() {
  const SettingsValueRestorer restore_size(QStringLiteral("preferences/toolbarIconSize"));
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  auto* menu = window.findChild<QMenu*>(QStringLiteral("windowToolPalettePositionMenu"));
  CHECK(menu != nullptr && menu->menuAction()->menuRole() == QAction::NoRole);
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  CHECK(window_menu != nullptr);
  if (menu == nullptr || window_menu == nullptr) {
    return;
  }
  emit window_menu->aboutToShow();
  CHECK(window_menu->actions().contains(menu->menuAction()));
  // Window > Tool Palette Layout: Customize Tool Palette..., a separator, the three spots.
  const auto entries = menu->actions();
  CHECK(entries.size() == 5);
  if (entries.size() == 5) {
    CHECK(entries[0] == require_action(window, "windowCustomizeToolPaletteAction"));
    CHECK(entries[1]->isSeparator());
    for (int index = 2; index < 5; ++index) {
      CHECK(entries[index] == require_action(window, position_action_name(patchy::ui::kToolPalettePositions[index - 2])));
      CHECK(entries[index]->isCheckable());
    }
  }
  for (auto* action : entries) {
    CHECK(action->isSeparator() || action->menuRole() == QAction::NoRole);
  }
  check_palette_at(window, workspace, ToolPalettePosition::Left, "start");
  const int canvas_width = canvas->width();
  for (const auto size : patchy::ui::kToolbarIconSizes) {
    window.apply_tool_palette_preferences(size, window.tool_flyout_open_mode());
    QApplication::processEvents();
    const double factor = patchy::ui::toolbar_icon_size_factor(size);
    const std::string context = "factor " + std::to_string(factor);
    CHECK(workspace.palette->property(patchy::ui::kToolPaletteHandleExtentProperty).toInt() ==
          static_cast<int>(std::lround(8 * factor)));
    move_palette(window, ToolPalettePosition::Left);
    const int width_at_left = canvas->width();
    const auto center = canvas->view_center_document_point();
    for (const auto position : patchy::ui::kToolPalettePositions) {
      move_palette(window, position);
      check_palette_at(window, workspace, position, context);
      CHECK(std::abs(canvas->width() - width_at_left) <= 1);
      const auto now = canvas->view_center_document_point();
      if (std::abs(now.x() - center.x()) > 1.0 || std::abs(now.y() - center.y()) > 1.0) {
        std::printf("  view center moved from %.1f, %.1f to %.1f, %.1f\n", center.x(), center.y(), now.x(), now.y());
      }
      CHECK(std::abs(now.x() - center.x()) <= 1.0 && std::abs(now.y() - center.y()) <= 1.0);
    }
  }
  window.apply_tool_palette_preferences(patchy::ui::ToolbarIconSize::Normal, window.tool_flyout_open_mode());
  move_palette(window, ToolPalettePosition::Left);
  CHECK(canvas->width() == canvas_width);
  // patchy.ui.toolPalette.position reads and moves it; an unknown name throws.
  using patchy::test::ui::scripting_support::backlog_contains;
  using patchy::test::ui::scripting_support::run_script;
  CHECK(run_script(window, QStringLiteral("console.log('position=' + patchy.ui.toolPalette.position);")));
  CHECK(backlog_contains(window, QStringLiteral("position=left")));
  CHECK(run_script(window, QStringLiteral("patchy.ui.toolPalette = {position: 'besidePanels'};"
                                          "console.log('now=' + patchy.ui.toolPalette.position);")));
  CHECK(backlog_contains(window, QStringLiteral("now=besidePanels")));
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::BesidePanels, "script");
  CHECK(run_script(window, QStringLiteral("try { patchy.ui.toolPalette = {position: 'top'}; console.log('took top'); }"
                                          " catch (e) { console.log('threw on top'); }")));
  CHECK(backlog_contains(window, QStringLiteral("threw on top")));
  CHECK(window.tool_palette_position() == ToolPalettePosition::BesidePanels);
  CHECK(run_script(window, QStringLiteral("patchy.ui.toolPalette = {position: 'rightEdge'};")));
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::RightEdge, "script");
  // A palette the user hid stays hidden when it moves, and comes back where it went.
  workspace.palette->hide();
  move_palette(window, ToolPalettePosition::BesidePanels);
  CHECK(workspace.palette->isHidden());
  workspace.palette->show();
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::BesidePanels, "shown again");
  save_widget_artifact("ui_issue_865_palette_beside_panels", window);
  move_palette(window, ToolPalettePosition::RightEdge);
  save_widget_artifact("ui_issue_865_palette_right_edge", window);
}

// The layout record keeps the spot; a record without it (an older one) and Reset Panels put the
// palette on the left, and the default writes no key.
void ui_tool_palette_position_persists_and_resets() {
  // The layout record writes every window/ layout key, not only the position: put them all back,
  // or a later test reads this test's record.
  const SettingsGroupRestorer restore_window_settings(QStringLiteral("window"));
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  auto settings = patchy::ui::app_settings();
  for (const auto position : {ToolPalettePosition::BesidePanels, ToolPalettePosition::RightEdge}) {
    move_palette(window, position);
    MainWindowTestAccess::write_panel_layout(window);
    CHECK(patchy::ui::app_settings().value(patchy::ui::tool_palette_position_key()).toString() ==
          patchy::ui::tool_palette_position_token(position));
    move_palette(window, ToolPalettePosition::Left);
    MainWindowTestAccess::read_panel_layout(window);
    QApplication::processEvents();
    check_palette_at(window, workspace, position, "restored");
  }
  // An unknown token and a record without the key read as the left edge.
  patchy::ui::app_settings().setValue(patchy::ui::tool_palette_position_key(), QStringLiteral("top"));
  MainWindowTestAccess::read_panel_layout(window);
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::Left, "unknown token");
  move_palette(window, ToolPalettePosition::RightEdge);
  patchy::ui::app_settings().remove(patchy::ui::tool_palette_position_key());
  MainWindowTestAccess::read_panel_layout(window);
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::Left, "no key");
  // The default stores nothing.
  MainWindowTestAccess::write_panel_layout(window);
  CHECK(!patchy::ui::app_settings().contains(patchy::ui::tool_palette_position_key()));
  // Window > Reset Panels brings it back to the left.
  move_palette(window, ToolPalettePosition::BesidePanels);
  require_action(window, "windowResetPanelsAction")->trigger();
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::Left, "reset");
}

// Press on the grip at the palette's top, move past the start distance and on toward a spot:
// the outline shows on the nearest spot and a copy of the palette follows the pointer; the
// release moves the palette there. Escape cancels. 30 queued moves coalesce to the newest.
void ui_tool_palette_grip_drag_moves_palette() {
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  auto* palette = workspace.palette;
  const auto grip = [palette] {
    const auto* layout = palette->layout();
    const int top = layout != nullptr ? layout->contentsMargins().top() : 0;
    return QPoint(palette->width() / 2, top + palette->property(patchy::ui::kToolPaletteHandleExtentProperty).toInt() / 2);
  };
  // The band is above the first tool: nothing but the palette itself is there.
  CHECK(palette->childAt(grip()) == nullptr);
  const auto indicator = [&window] { return window.findChild<QWidget*>(QStringLiteral("toolPaletteDropIndicator")); };
  const auto ghost = [&window] { return window.findChild<QWidget*>(QStringLiteral("toolPaletteDragGhost")); };
  const auto move_to = [palette, &window](QPoint window_point) {
    const auto local = palette->mapFrom(&window, window_point);
    send_mouse(*palette, QEvent::MouseMove, local, Qt::NoButton, Qt::LeftButton);
  };
  const auto drag_to_spot = [&](ToolPalettePosition target, const std::string& artifact) {
    const auto spot = window.tool_palette_spot_rect(target);
    const auto from = grip();
    send_mouse(*palette, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    // Under the start distance nothing shows.
    send_mouse(*palette, QEvent::MouseMove, from + QPoint(1, 1), Qt::NoButton, Qt::LeftButton);
    CHECK(indicator() == nullptr || !indicator()->isVisible());
    const auto end = QPoint(spot.center().x(), spot.top() + 120);
    const auto start = palette->mapTo(&window, from);
    for (int part = 1; part <= 6; ++part) {
      move_to(start + (end - start) * part / 6);
    }
    CHECK(indicator() != nullptr && indicator()->isVisible());
    CHECK(ghost() != nullptr && ghost()->isVisible());
    CHECK(QApplication::overrideCursor() != nullptr &&
          QApplication::overrideCursor()->shape() == Qt::ClosedHandCursor);
    if (indicator() != nullptr) {
      CHECK(indicator()->geometry() == spot);
    }
    if (!artifact.empty()) {
      save_widget_artifact(artifact, window);
    }
    send_mouse(*palette, QEvent::MouseButtonRelease, palette->mapFrom(&window, end), Qt::LeftButton, Qt::NoButton);
    process_events_for(30);
    CHECK(indicator() == nullptr || !indicator()->isVisible());
    CHECK(ghost() == nullptr || !ghost()->isVisible());
    CHECK(QApplication::overrideCursor() == nullptr);
    check_palette_at(window, workspace, target, "dragged");
  };
  drag_to_spot(ToolPalettePosition::RightEdge, "ui_issue_865_palette_drag_to_right_edge");
  drag_to_spot(ToolPalettePosition::BesidePanels, "ui_issue_865_palette_drag_beside_panels");
  drag_to_spot(ToolPalettePosition::Left, "");

  // Escape cancels: the palette stays where it is.
  {
    const auto spot = window.tool_palette_spot_rect(ToolPalettePosition::RightEdge);
    send_mouse(*palette, QEvent::MouseButtonPress, grip(), Qt::LeftButton, Qt::LeftButton);
    move_to(QPoint(spot.center().x(), spot.top() + 100));
    CHECK(indicator() != nullptr && indicator()->isVisible());
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&window, &escape);
    CHECK(indicator() == nullptr || !indicator()->isVisible());
    send_mouse(*palette, QEvent::MouseButtonRelease, palette->mapFrom(&window, QPoint(spot.center().x(), 100)),
               Qt::LeftButton, Qt::NoButton);
    process_events_for(30);
    check_palette_at(window, workspace, ToolPalettePosition::Left, "escape");
  }

  // A press on a tool below the band still selects the tool and moves nothing.
  if (auto* hand = window.findChild<QToolButton*>(QStringLiteral("handToolButton")); hand != nullptr) {
    hand->click();
    check_palette_at(window, workspace, ToolPalettePosition::Left, "tool click");
  }

  // Queued moves (Wayland's uncompressed motion): 29 of 30 coalesce, and the outline stands
  // on the spot the 30th points at; the release there moves the palette.
  patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(true);
  const auto restore_coalescing =
      qScopeGuard([] { patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false); });
  const auto spot = window.tool_palette_spot_rect(ToolPalettePosition::RightEdge);
  const auto from = grip();
  send_mouse(*palette, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
  const auto deliver = [palette, &window](QPoint window_point) {
    const auto local = palette->mapFrom(&window, window_point);
    QMouseEvent event(QEvent::MouseMove, QPointF(local), QPointF(palette->mapToGlobal(local)), Qt::NoButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(palette, &event);
  };
  const int before = patchy::ui::slider_drag_moves_coalesced_for_testing();
  const auto start = palette->mapTo(&window, from);
  const auto end = QPoint(spot.center().x(), spot.top() + 140);
  for (int step = 1; step <= 30; ++step) {
    deliver(start + (end - start) * step / 30);
  }
  process_events_for(50);
  CHECK(patchy::ui::slider_drag_moves_coalesced_for_testing() - before >= 29);
  CHECK(indicator() != nullptr && indicator()->isVisible() && indicator()->geometry() == spot);
  send_mouse(*palette, QEvent::MouseButtonRelease, palette->mapFrom(&window, end), Qt::LeftButton, Qt::NoButton);
  process_events_for(30);
  check_palette_at(window, workspace, ToolPalettePosition::RightEdge, "queued");
}

// On the right the flyouts open to the left of their button, toward the canvas, and the
// overflow columns open leftward: the palette keeps its outer edge, the canvas narrows
// instead of being covered, and the arrow points right (back to the edge) while open.
void ui_tool_palette_on_the_right_opens_toward_the_canvas() {
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  // The offscreen screen is narrower than the window: put the window's right part on it, as a
  // window on a real screen is.
  const QPoint placed = window.pos();
  const auto restore_place = qScopeGuard([&window, placed] { window.move(placed); });
  if (const auto* screen = window.screen(); screen != nullptr) {
    const QRect available = screen->availableGeometry();
    window.move(available.right() + 1 - window.frameGeometry().width(), window.y());
    QApplication::processEvents();
    std::printf("  screen %d..%d, window %d..%d\n", available.left(), available.right(), window.frameGeometry().left(),
                window.frameGeometry().right());
  }
  for (const auto position : {ToolPalettePosition::RightEdge, ToolPalettePosition::BesidePanels}) {
    move_palette(window, position);
    auto* button = window.findChild<QToolButton*>(QStringLiteral("marqueeToolButton"));
    CHECK(button != nullptr && button->menu() != nullptr);
    if (button == nullptr || button->menu() == nullptr) {
      return;
    }
    auto* menu = button->menu();
    QRect menu_geometry;
    QTimer::singleShot(0, [&] {
      menu_geometry = menu->geometry();
      if (position == ToolPalettePosition::RightEdge) {
        save_window_popup_artifact("ui_issue_865_flyout_on_the_right", window, *button, *menu);
      }
      menu->close();
    });
    button->showMenu();
    QApplication::processEvents();
    const QPoint button_left = button->mapToGlobal(QPoint(0, 0));
    std::printf("  %s: button left %d, top %d; menu %d..%d at %d\n", position_name(position), button_left.x(),
                button_left.y(), menu_geometry.left(), menu_geometry.right(), menu_geometry.top());
    CHECK(menu_geometry.right() < button_left.x());
    CHECK(button_left.x() - menu_geometry.right() <= 4);
    CHECK(std::abs(menu_geometry.top() - button_left.y()) <= 1);
  }

  // The overflow: a short window folds tools away; the arrow opens columns to the left.
  const QSize full = window.size();
  const auto restore_size = qScopeGuard([&window, full] { window.resize(full); });
  window.resize(full.width(), 420);
  move_palette(window, ToolPalettePosition::Left);
  process_events_for(50);
  auto* extension = workspace.extension;
  const auto left_extension = QRect(extension->mapTo(workspace.palette, QPoint(0, 0)), extension->size());
  std::printf("  on the left: extension %d..%d at %d\n", left_extension.left(), left_extension.right(),
              left_extension.top());
  move_palette(window, ToolPalettePosition::RightEdge);
  process_events_for(50);
  const auto right_extension = QRect(extension->mapTo(workspace.palette, QPoint(0, 0)), extension->size());
  std::printf("  on the right: extension %d..%d at %d\n", right_extension.left(), right_extension.right(),
              right_extension.top());
  // Collapsed, mirrored: the same place in the column on both sides.
  CHECK(right_extension.top() == left_extension.top());
  CHECK(std::abs(right_extension.center().x() - left_extension.center().x()) <= 1);
  CHECK(extension->isVisible());
  CHECK(extension->property("toolPaletteChevron").toString() == QStringLiteral("left"));
  const auto collapsed = window_rect(*workspace.palette, window);
  extension->click();
  process_events_for(80);
  const auto expanded = window_rect(*workspace.palette, window);
  const auto tabs = window_rect(*workspace.tabs, window);
  const auto column = window_rect(*workspace.column, window);
  std::printf("  overflow: collapsed %d..%d, expanded %d..%d, tabs %d..%d, column %d..%d\n", collapsed.left(),
              collapsed.right(), expanded.left(), expanded.right(), tabs.left(), tabs.right(), column.left(),
              column.right());
  CHECK(extension->isChecked());
  CHECK(expanded.width() > collapsed.width());
  CHECK(expanded.right() == collapsed.right());
  CHECK(!expanded.intersects(column) && !expanded.intersects(tabs));
  CHECK(extension->property("toolPaletteChevron").toString() == QStringLiteral("right"));
  // The extension button stays inside the bar, under its first column.
  const auto extension_rect = QRect(extension->mapTo(workspace.palette, QPoint(0, 0)), extension->size());
  auto* move_button = window.findChild<QToolButton*>(QStringLiteral("moveToolButton"));
  const auto first_column =
      move_button != nullptr ? QRect(move_button->mapTo(workspace.palette, QPoint(0, 0)), move_button->size()) : QRect();
  std::printf("  extension %d..%d at %d, first column %d..%d, palette width %d\n", extension_rect.left(),
              extension_rect.right(), extension_rect.top(), first_column.left(), first_column.right(),
              workspace.palette->width());
  CHECK(QRect(QPoint(0, 0), workspace.palette->size()).contains(extension_rect));
  CHECK(std::abs(extension_rect.center().x() - first_column.center().x()) <= 1);
  save_widget_artifact("ui_issue_865_overflow_on_the_right", window);
  extension->click();
  process_events_for(80);
  CHECK(!extension->isChecked());
  CHECK(window_rect(*workspace.palette, window) == collapsed);
  CHECK(extension->property("toolPaletteChevron").toString() == QStringLiteral("left"));
}

// Which way the arrow in the palette's expand row points, read from the window's own backing
// store (not a fresh grab), so a row still showing an old arrow is seen. The chevron's tip sits
// at its middle height, to the left or to the right of its two ends.
std::string painted_expand_row_arrow(patchy::ui::MainWindow& window, const QWidget& row) {
  const auto image = grab_widget_window_image(window);
  // Clear of the hover outline at the row's edge.
  const QRect inside = window_rect(row, window).adjusted(2, 1, -2, -1);
  if (inside.width() < 8 || inside.height() < 8 || !image.rect().contains(inside)) {
    return "no row";
  }
  const QColor background = image.pixelColor(inside.topLeft());
  const auto ink = [&](int x, int y) {
    const auto pixel = image.pixelColor(x, y);
    const int difference = std::abs(pixel.red() - background.red()) + std::abs(pixel.green() - background.green()) +
                           std::abs(pixel.blue() - background.blue());
    return difference > 60 ? difference : 0;
  };
  int top = -1;
  int bottom = -1;
  for (int y = inside.top(); y <= inside.bottom(); ++y) {
    for (int x = inside.left(); x <= inside.right(); ++x) {
      if (ink(x, y) > 0) {
        top = top < 0 ? y : top;
        bottom = y;
      }
    }
  }
  if (top < 0) {
    return "no arrow";
  }
  double tip_sum = 0.0;
  double tip_weight = 0.0;
  double ends_sum = 0.0;
  double ends_weight = 0.0;
  for (int y = top; y <= bottom; ++y) {
    const bool middle = 2 * std::abs(2 * y - top - bottom) < bottom - top + 1;
    for (int x = inside.left(); x <= inside.right(); ++x) {
      const int weight = ink(x, y);
      (middle ? tip_sum : ends_sum) += static_cast<double>(weight) * x;
      (middle ? tip_weight : ends_weight) += weight;
    }
  }
  if (tip_weight <= 0.0 || ends_weight <= 0.0) {
    return "no arrow";
  }
  const double lean = tip_sum / tip_weight - ends_sum / ends_weight;
  if (std::abs(lean) < 0.5) {
    return "no direction";
  }
  return lean < 0.0 ? "left" : "right";
}

// With wheel scrolling on, the expand row above the color well opens the columns, so its arrow
// points where they open: right at the left edge, left in the two spots on the right (a
// follow-up of GitHub issue 865). One window, from spot to spot and back, with no arrow left
// over from the spot before, and a click that opens the columns on that side.
void ui_tool_palette_expand_row_points_where_the_columns_open() {
  const SettingsGroupRestorer restore_palette_settings(QStringLiteral("toolPalette"));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.setAnimated(false);
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  auto customization = window.tool_palette_customization();
  customization.wheel_scroll = true;
  customization.show_expand_button = true;
  window.apply_tool_palette_customization(customization);
  const QSize full = window.size();
  const auto restore_size = qScopeGuard([&window, full] { window.resize(full); });
  window.resize(full.width(), 420);
  process_events_for(50);
  auto* row = workspace.palette->findChild<QWidget*>(QStringLiteral("toolPaletteExpandArrow"));
  CHECK(row != nullptr);
  if (row == nullptr) {
    return;
  }
  // Counted and checked at the end, so a failure lists every spot.
  int wrong_arrows = 0;
  bool saved_right_edge = false;
  bool saved_beside_panels = false;
  for (const auto position :
       {ToolPalettePosition::Left, ToolPalettePosition::RightEdge, ToolPalettePosition::BesidePanels,
        ToolPalettePosition::Left, ToolPalettePosition::BesidePanels, ToolPalettePosition::RightEdge,
        ToolPalettePosition::Left}) {
    move_palette(window, position);
    process_events_for(50);
    CHECK(row->isVisible());
    const bool on_right = position != ToolPalettePosition::Left;
    const std::string expected = on_right ? "left" : "right";
    const auto arrow = painted_expand_row_arrow(window, *row);
    std::printf("  %s: the expand row's arrow points %s\n", position_name(position), arrow.c_str());
    wrong_arrows += arrow == expected ? 0 : 1;
    bool* saved = position == ToolPalettePosition::RightEdge      ? &saved_right_edge
                  : position == ToolPalettePosition::BesidePanels ? &saved_beside_panels
                                                                  : nullptr;
    const std::string artifact = position == ToolPalettePosition::RightEdge ? "ui_palette_expand_row_right_edge"
                                                                            : "ui_palette_expand_row_beside_panels";
    const bool save = saved != nullptr && !*saved;
    if (save) {
      *saved = true;
      save_widget_artifact(artifact, window);
    }
    // A click opens the columns on the side the arrow points to.
    const auto collapsed = window_rect(*workspace.palette, window);
    const QPoint middle(row->width() / 2, row->height() / 2);
    send_mouse(*row, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
    process_events_for(80);
    CHECK(workspace.extension->isChecked());
    CHECK(!row->isVisible());
    const auto open = window_rect(*workspace.palette, window);
    std::printf("  %s: palette %d..%d, open %d..%d\n", position_name(position), collapsed.left(), collapsed.right(),
                open.left(), open.right());
    if (on_right) {
      CHECK(open.left() < collapsed.left() && open.right() == collapsed.right());
    } else {
      CHECK(open.left() == collapsed.left() && open.right() > collapsed.right());
    }
    if (save) {
      save_widget_artifact(artifact + "_open", window);
    }
    workspace.extension->click();
    process_events_for(80);
    CHECK(!workspace.extension->isChecked() && row->isVisible());
    const auto closed_again = painted_expand_row_arrow(window, *row);
    if (closed_again != expected) {
      std::printf("  %s, closed again: the arrow points %s\n", position_name(position), closed_again.c_str());
      ++wrong_arrows;
    }
  }
  CHECK(wrong_arrows == 0);
}

// Runs `act` on the Customize Tool Palette dialog once it is up (it runs its own loop).
void when_customize_dialog_opens(const std::function<void(QDialog&)>& act) {
  QTimer::singleShot(0, guarded([act] {
    QDialog* dialog = nullptr;
    process_events_until([&] {
      dialog = find_top_level_dialog(QStringLiteral("toolPaletteCustomizeDialog"));
      return dialog != nullptr && dialog->isVisible();
    });
    CHECK(dialog != nullptr);
    if (dialog != nullptr) {
      act(*dialog);
    }
  }));
}

QComboBox* position_combo(QDialog& dialog) {
  auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("toolPalettePositionCombo"));
  CHECK(combo != nullptr);
  return combo;
}

QString combo_token(QDialog& dialog) {
  auto* combo = position_combo(dialog);
  return combo != nullptr ? combo->currentData().toString() : QString();
}

void pick_position(QDialog& dialog, ToolPalettePosition position) {
  if (auto* combo = position_combo(dialog); combo != nullptr) {
    const int index = combo->findData(patchy::ui::tool_palette_position_token(position));
    CHECK(index >= 0);
    combo->setCurrentIndex(index);
  }
}

void press_button(QDialog& dialog, QDialogButtonBox::StandardButton which) {
  auto* box = dialog.findChild<QDialogButtonBox*>(QStringLiteral("toolPaletteCustomizeButtonBox"));
  CHECK(box != nullptr && box->button(which) != nullptr);
  if (box != nullptr && box->button(which) != nullptr) {
    box->button(which)->click();
  }
}

// Opens the dialog from Window > Tool Palette Layout and runs `act` on it; true once it ran.
bool run_customize_dialog(patchy::ui::MainWindow& window, const std::function<void(QDialog&)>& act) {
  bool ran = false;
  when_customize_dialog_opens([&](QDialog& dialog) {
    ran = true;
    act(dialog);
  });
  require_action(window, "windowCustomizeToolPaletteAction")->trigger();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(ran);
  return ran;
}

// The Customize Tool Palette dialog's Position combo (GitHub issue 865): it shows the current
// spot, OK moves the palette there the way the menu does (saved with the layout), Cancel leaves
// it, it follows the menu while open, and Reset to Default picks Left Edge. The palette's own
// right-click menu lists Customize Tool Palette... once, then the three spots.
void ui_tool_palette_customize_dialog_sets_the_position() {
  const SettingsGroupRestorer restore_window_settings(QStringLiteral("window"));
  const SettingsGroupRestorer restore_palette_settings(QStringLiteral("toolPalette"));
  const SettingsGroupRestorer restore_layers_settings(QStringLiteral("layersPanel"));
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto workspace = find_workspace(window);
  if (!workspace.found()) {
    return;
  }
  const auto restore_left = qScopeGuard([&window] { window.set_tool_palette_position(ToolPalettePosition::Left); });
  check_palette_at(window, workspace, ToolPalettePosition::Left, "start");

  // Right Edge, OK.
  run_customize_dialog(window, [&](QDialog& dialog) {
    auto* combo = position_combo(dialog);
    CHECK(combo != nullptr && combo->count() == 3);
    if (combo != nullptr && combo->count() == 3) {
      CHECK(combo->itemText(0) == require_action(window, "windowToolPaletteLeftAction")->text());
      CHECK(combo->itemText(1) == require_action(window, "windowToolPaletteRightEdgeAction")->text());
      CHECK(combo->itemText(2) == require_action(window, "windowToolPaletteBesidePanelsAction")->text());
    }
    CHECK(combo_token(dialog) == QStringLiteral("left"));
    save_widget_artifact("ui_issue_865_customize_dialog_position", dialog);
    pick_position(dialog, ToolPalettePosition::RightEdge);
    // Nothing moves before OK.
    QApplication::processEvents();
    CHECK(window.tool_palette_position() == ToolPalettePosition::Left);
    press_button(dialog, QDialogButtonBox::Ok);
  });
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::RightEdge, "dialog OK");
  MainWindowTestAccess::write_panel_layout(window);
  CHECK(patchy::ui::app_settings().value(patchy::ui::tool_palette_position_key()).toString() ==
        QStringLiteral("right_edge"));

  // Beside Panels, Cancel: the palette stays on the right edge.
  run_customize_dialog(window, [&](QDialog& dialog) {
    CHECK(combo_token(dialog) == QStringLiteral("right_edge"));
    pick_position(dialog, ToolPalettePosition::BesidePanels);
    press_button(dialog, QDialogButtonBox::Cancel);
  });
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::RightEdge, "dialog Cancel");

  // The menu moves the palette while the dialog is open and the combo follows; Reset to
  // Default then picks Left Edge, and OK moves the palette back to the left.
  run_customize_dialog(window, [&](QDialog& dialog) {
    require_action(window, "windowToolPaletteBesidePanelsAction")->trigger();
    QApplication::processEvents();
    CHECK(combo_token(dialog) == QStringLiteral("beside_panels"));
    auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("toolPaletteCustomizeResetButton"));
    CHECK(reset != nullptr);
    if (reset != nullptr) {
      reset->click();
    }
    CHECK(combo_token(dialog) == QStringLiteral("left"));
    press_button(dialog, QDialogButtonBox::Ok);
  });
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::Left, "dialog Reset");
  MainWindowTestAccess::write_panel_layout(window);
  CHECK(!patchy::ui::app_settings().contains(patchy::ui::tool_palette_position_key()));

  // Beside Panels, OK.
  run_customize_dialog(window, [&](QDialog& dialog) {
    pick_position(dialog, ToolPalettePosition::BesidePanels);
    press_button(dialog, QDialogButtonBox::Ok);
  });
  QApplication::processEvents();
  check_palette_at(window, workspace, ToolPalettePosition::BesidePanels, "dialog Beside Panels");
  MainWindowTestAccess::write_panel_layout(window);
  CHECK(patchy::ui::app_settings().value(patchy::ui::tool_palette_position_key()).toString() ==
        QStringLiteral("beside_panels"));
  move_palette(window, ToolPalettePosition::Left);

  // The palette's right-click menu: Customize Tool Palette... once, a separator, the three
  // spots, a separator, then the toolbar menu's list without the Tool Palette Layout submenu.
  auto* layout_menu = window.findChild<QMenu*>(QStringLiteral("windowToolPalettePositionMenu"));
  CHECK(layout_menu != nullptr);
  const QPoint point(workspace.palette->width() / 2, workspace.palette->height() / 2);
  QContextMenuEvent event(QContextMenuEvent::Mouse, point, workspace.palette->mapToGlobal(point));
  QApplication::sendEvent(workspace.palette, &event);
  QApplication::processEvents();
  auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
  CHECK(popup != nullptr);
  if (popup != nullptr && layout_menu != nullptr) {
    const auto actions = popup->actions();
    auto* customize = require_action(window, "windowCustomizeToolPaletteAction");
    CHECK(actions.count(customize) == 1);
    CHECK(!actions.contains(layout_menu->menuAction()));
    CHECK(actions.size() > 6);
    if (actions.size() > 6) {
      CHECK(actions[0] == customize);
      CHECK(actions[1]->isSeparator());
      for (int index = 2; index < 5; ++index) {
        CHECK(actions[index] ==
              require_action(window, position_action_name(patchy::ui::kToolPalettePositions[index - 2])));
      }
      CHECK(actions[5]->isSeparator());
    }
    popup->close();
    QApplication::processEvents();
  }
  // The toolbar menus keep the whole submenu.
  {
    std::unique_ptr<QMenu> toolbar_menu(window.createPopupMenu());
    CHECK(toolbar_menu != nullptr && layout_menu != nullptr &&
          toolbar_menu->actions().contains(layout_menu->menuAction()));
  }

  // The issue shot: the Window menu with Tool Palette Layout open beside its row.
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  CHECK(window_menu != nullptr);
  if (window_menu != nullptr && layout_menu != nullptr) {
    window_menu->popup(window.mapToGlobal(QPoint(40, 40)));
    QApplication::processEvents();
    const QRect row = window_menu->actionGeometry(layout_menu->menuAction());
    window_menu->setActiveAction(layout_menu->menuAction());
    layout_menu->popup(window_menu->mapToGlobal(QPoint(window_menu->width() - 4, row.top())));
    QApplication::processEvents();
    const QImage outer = window_menu->grab().toImage();
    const QImage inner = layout_menu->grab().toImage();
    const qreal ratio = outer.devicePixelRatio();
    const QSize size(window_menu->width() - 4 + layout_menu->width(), std::max(window_menu->height(),
                                                                               row.top() + layout_menu->height()));
    QImage shot(size * ratio, QImage::Format_ARGB32_Premultiplied);
    shot.setDevicePixelRatio(ratio);
    shot.fill(Qt::transparent);
    {
      QPainter painter(&shot);
      painter.drawImage(QPoint(0, 0), outer);
      painter.drawImage(QPoint(window_menu->width() - 4, row.top()), inner);
    }
    save_image_artifact("ui_issue_865_window_tool_palette_layout_menu", shot);
    layout_menu->close();
    window_menu->close();
    QApplication::processEvents();
  }
}

// What the Home Screen, Hide Panels and Full Screen hide with the palette (GitHub issue 865
// follow-up: at Beside Panels the palette is the canvas host's toolbar, not the window's, and
// all three missed it).
struct Chrome {
  QToolBar* palette{nullptr};
  QToolBar* options{nullptr};
  QWidget* column{nullptr};
  QTabWidget* tabs{nullptr};
  QMainWindow* host{nullptr};
  QWidget* start{nullptr};
  [[nodiscard]] bool found() const {
    return palette != nullptr && options != nullptr && column != nullptr && tabs != nullptr && host != nullptr &&
           start != nullptr;
  }
};

Chrome find_chrome(patchy::ui::MainWindow& window) {
  Chrome found;
  found.palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
  found.options = window.findChild<QToolBar*>(QStringLiteral("Options"));
  found.column = MainWindowTestAccess::panel_column(window);
  found.tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  found.host = window.findChild<QMainWindow*>(QStringLiteral("workspaceCanvasHost"));
  found.start = window.findChild<QWidget*>(QStringLiteral("startPanel"));
  CHECK(found.found());
  return found;
}

// With the palette and the column hidden the tab area spans the window: no strip is left
// where the palette was, in the window or in the canvas host.
void check_tab_area_spans_window(patchy::ui::MainWindow& window, const Chrome& chrome, const std::string& context) {
  // A grab lays the window out as a paint does.
  (void)window.grab();
  const auto tabs = window_rect(*chrome.tabs, window);
  std::printf("  %s: palette %s, tab area %d..%d, host width %d, window %d\n", context.c_str(),
              chrome.palette->isHidden() ? "hidden" : "shown", tabs.left(), tabs.right(), chrome.host->width(),
              window.width());
  CHECK(chrome.tabs->width() == chrome.host->width());
  CHECK(tabs.left() <= 2 && tabs.right() >= window.width() - 3);
}

bool home_screen_shows_alone(patchy::ui::MainWindow& window, const Chrome& chrome) {
  return chrome.start->isVisible() && window.home_screen_chrome_hidden() && window.menuBar()->isVisible() &&
         chrome.palette->isHidden() && chrome.options->isHidden() && chrome.column->isHidden() &&
         window.statusBar()->isHidden();
}

void open_test_document(patchy::ui::MainWindow& window, const char* name) {
  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QString::fromLatin1(name));
  QApplication::processEvents();
  process_events_for(50);
}

void close_test_documents(patchy::ui::MainWindow& window) {
  while (MainWindowTestAccess::session_count(window) > 0) {
    CHECK(MainWindowTestAccess::close_document_tab(window, 0));
    QApplication::processEvents();
  }
  QApplication::processEvents();
}

void toggle_palette_from_the_window_menu(const Chrome& chrome) {
  chrome.palette->toggleViewAction()->trigger();
  QApplication::processEvents();
}

// The palette's tool buttons that show now, by name.
QStringList shown_tools(const Chrome& chrome) {
  QStringList names;
  for (const auto* button : chrome.palette->findChildren<QToolButton*>()) {
    if (button->isVisible() && button->objectName().endsWith(QStringLiteral("ToolButton"))) {
      names << button->objectName();
    }
  }
  names.sort();
  return names;
}

// No button is listed twice among the children of the hidden stash that keeps the tools the
// palette does not show: one listed twice is deleted twice with the window.
bool stash_lists_each_button_once(patchy::ui::MainWindow& window) {
  const auto* stash = window.findChild<QWidget*>(QStringLiteral("toolPaletteStash"));
  if (stash == nullptr) {
    return false;
  }
  const auto children = stash->children();
  for (qsizetype index = 0; index < children.size(); ++index) {
    if (children.indexOf(children.at(index)) != index) {
      return false;
    }
  }
  return true;
}

// The Home Screen hides the palette in every spot (GitHub issue 865 follow-up): at startup
// with the spot read from the saved layout, and after the last document closes. A document
// brings it back where it sits, with every tool. Moved on the Home Screen it stays hidden; a
// palette the user hid stays hidden with the next document.
void ui_tool_palette_hides_on_the_home_screen_at_each_position() {
  const SettingsGroupRestorer restore_window_settings(QStringLiteral("window"));
  // Offscreen runs read no saved layout unless asked (MainWindow::panel_layout_persists). With
  // it on, each window below reads the saved spot in its constructor, as a real start does.
  // MainWindowTestAccess::read_panel_layout on a built window that never showed is not that
  // path; ui_tool_palette_moves_before_the_first_show covers it (docs/tool-palette-position.md,
  // "Narrow canvas and before the first show").
  const bool had_layout_env = qEnvironmentVariableIsSet("PATCHY_PANEL_LAYOUT");
  const QByteArray layout_env = qgetenv("PATCHY_PANEL_LAYOUT");
  qputenv("PATCHY_PANEL_LAYOUT", "1");
  const auto restore_layout_env = qScopeGuard([had_layout_env, layout_env] {
    if (had_layout_env) {
      qputenv("PATCHY_PANEL_LAYOUT", layout_env);
    } else {
      qunsetenv("PATCHY_PANEL_LAYOUT");
    }
  });
  QStringList left_tools;
  for (const auto position : patchy::ui::kToolPalettePositions) {
    const std::string name = position_name(position);
    {
      // A first-launch layout but for the palette's spot.
      auto settings = patchy::ui::app_settings();
      settings.remove(QStringLiteral("window"));
      if (position != ToolPalettePosition::Left) {
        settings.setValue(patchy::ui::tool_palette_position_key(), patchy::ui::tool_palette_position_token(position));
      }
      settings.sync();
    }
    patchy::ui::MainWindow window;
    CHECK(window.tool_palette_position() == position);
    show_window_empty(window);
    const auto chrome = find_chrome(window);
    if (!chrome.found()) {
      return;
    }
    CHECK(chrome.palette->isHidden());
    CHECK(home_screen_shows_alone(window, chrome));
    check_tab_area_spans_window(window, chrome, name + ", startup");
    if (position == ToolPalettePosition::BesidePanels) {
      save_widget_artifact("ui_issue_865_home_screen_palette_beside_panels", window);
    }

    open_test_document(window, "Palette back");
    const auto workspace = find_workspace(window);
    if (!workspace.found()) {
      return;
    }
    CHECK(!window.home_screen_chrome_hidden());
    CHECK(chrome.options->isVisible() && chrome.column->isVisible() && window.statusBar()->isVisible());
    check_palette_at(window, workspace, position, name + ", document opened");
    // Every tool the palette shows on the left shows in this spot too.
    const auto tools = shown_tools(chrome);
    if (position == ToolPalettePosition::Left) {
      left_tools = tools;
    }
    std::printf("  %s: %d tools shown\n", name.c_str(), static_cast<int>(tools.size()));
    CHECK(tools.size() >= 10 && tools == left_tools);
    CHECK(stash_lists_each_button_once(window));

    close_test_documents(window);
    CHECK(chrome.palette->isHidden());
    CHECK(home_screen_shows_alone(window, chrome));
    check_tab_area_spans_window(window, chrome, name + ", last document closed");

    // Window > Tool Palette Layout works on the Home Screen: the palette moves and stays
    // hidden, and the next document shows it where it went.
    for (const auto target : patchy::ui::kToolPalettePositions) {
      move_palette(window, target);
      CHECK(window.tool_palette_position() == target);
      CHECK(chrome.palette->isHidden());
      CHECK(home_screen_shows_alone(window, chrome));
      check_tab_area_spans_window(window, chrome, name + ", moved to " + position_name(target));
    }
    move_palette(window, position);
    CHECK(home_screen_shows_alone(window, chrome));
    open_test_document(window, "Palette back again");
    check_palette_at(window, workspace, position, name + ", moved on the Home Screen");
    CHECK(shown_tools(chrome) == left_tools);

    // A palette the user hid (Window > Tool Palette) stays hidden through the Home Screen.
    toggle_palette_from_the_window_menu(chrome);
    CHECK(chrome.palette->isHidden());
    close_test_documents(window);
    CHECK(home_screen_shows_alone(window, chrome));
    open_test_document(window, "Palette hidden by the user");
    CHECK(chrome.palette->isHidden() && chrome.options->isVisible() && chrome.column->isVisible());
    toggle_palette_from_the_window_menu(chrome);
    check_palette_at(window, workspace, position, name + ", shown by the user");
    CHECK(shown_tools(chrome) == left_tools);
    CHECK(stash_lists_each_button_once(window));
  }
}

// View > Hide Panels hides the palette in every spot and shows it again (GitHub issue 865
// follow-up). Moved to another spot while hidden it stays hidden and comes back there; a
// palette the user hid stays hidden.
void ui_tool_palette_hides_with_hide_panels_at_each_position() {
  auto&& [window, canvas] = ShownWindowFixture{};
  (void)canvas;
  const auto workspace = find_workspace(window);
  const auto chrome = find_chrome(window);
  if (!workspace.found() || !chrome.found()) {
    return;
  }
  const auto restore = qScopeGuard([&window] {
    window.set_panels_hidden(false);
    window.set_tool_palette_position(ToolPalettePosition::Left);
  });
  auto* hide_panels = require_action(window, "viewHidePanelsAction");
  const auto toggle_hide_panels = [hide_panels] {
    hide_panels->trigger();
    process_events_for(30);
  };
  for (const auto from : patchy::ui::kToolPalettePositions) {
    for (const auto to : patchy::ui::kToolPalettePositions) {
      const std::string context = std::string(position_name(from)) + " to " + position_name(to);
      move_palette(window, from);
      check_palette_at(window, workspace, from, context + ", before");
      toggle_hide_panels();
      CHECK(window.panels_hidden() && hide_panels->isChecked());
      CHECK(chrome.palette->isHidden());
      CHECK(chrome.options->isHidden() && chrome.column->isHidden());
      check_tab_area_spans_window(window, chrome, context + ", panels hidden");
      if (from == ToolPalettePosition::BesidePanels && to == from) {
        save_widget_artifact("ui_issue_865_hide_panels_palette_beside_panels", window);
      }
      move_palette(window, to);
      CHECK(window.tool_palette_position() == to && window.panels_hidden());
      CHECK(chrome.palette->isHidden());
      toggle_hide_panels();
      CHECK(!window.panels_hidden() && !hide_panels->isChecked());
      CHECK(chrome.options->isVisible() && chrome.column->isVisible());
      check_palette_at(window, workspace, to, context + ", shown again");
    }
  }
  for (const auto position : patchy::ui::kToolPalettePositions) {
    const std::string context = std::string(position_name(position)) + ", hidden by the user";
    move_palette(window, position);
    toggle_palette_from_the_window_menu(chrome);
    CHECK(chrome.palette->isHidden());
    toggle_hide_panels();
    CHECK(window.panels_hidden() && chrome.palette->isHidden() && chrome.column->isHidden());
    toggle_hide_panels();
    CHECK(!window.panels_hidden());
    CHECK(chrome.palette->isHidden() && chrome.options->isVisible() && chrome.column->isVisible());
    toggle_palette_from_the_window_menu(chrome);
    check_palette_at(window, workspace, position, context);
  }
}

// Full Screen hides the palette in every spot and Standard shows it again; Full Screen with
// Menus keeps it (GitHub issue 865 follow-up). Moved to another spot in Full Screen it stays
// hidden and comes back there; a palette the user hid stays hidden.
void ui_tool_palette_hides_in_full_screen_at_each_position() {
  using patchy::ui::MainWindow;
  auto&& [window, canvas] = ShownWindowFixture{};
  (void)canvas;
  const auto workspace = find_workspace(window);
  const auto chrome = find_chrome(window);
  if (!workspace.found() || !chrome.found()) {
    return;
  }
  const auto restore = qScopeGuard([&window] {
    window.set_screen_mode(MainWindow::ScreenMode::Standard);
    window.set_tool_palette_position(ToolPalettePosition::Left);
  });
  const auto set_mode = [&window](MainWindow::ScreenMode mode) {
    window.set_screen_mode(mode);
    process_events_for(50);
    CHECK(window.screen_mode() == mode);
  };
  const auto standard_geometry = window.geometry();
  for (const auto from : patchy::ui::kToolPalettePositions) {
    for (const auto to : patchy::ui::kToolPalettePositions) {
      const std::string context = std::string(position_name(from)) + " to " + position_name(to);
      move_palette(window, from);
      check_palette_at(window, workspace, from, context + ", before");
      set_mode(MainWindow::ScreenMode::FullScreenWithMenus);
      CHECK(chrome.palette->isVisible() && chrome.options->isVisible() && chrome.column->isVisible());
      set_mode(MainWindow::ScreenMode::FullScreen);
      CHECK(chrome.palette->isHidden());
      CHECK(chrome.options->isHidden() && chrome.column->isHidden() && window.menuBar()->isHidden());
      check_tab_area_spans_window(window, chrome, context + ", full screen");
      if (from == ToolPalettePosition::BesidePanels && to == from) {
        save_widget_artifact("ui_issue_865_full_screen_palette_beside_panels", window);
      }
      move_palette(window, to);
      CHECK(window.tool_palette_position() == to);
      CHECK(chrome.palette->isHidden());
      set_mode(MainWindow::ScreenMode::Standard);
      CHECK(window.geometry() == standard_geometry);
      CHECK(chrome.options->isVisible() && chrome.column->isVisible() && window.menuBar()->isVisible());
      check_palette_at(window, workspace, to, context + ", standard again");
    }
  }
  for (const auto position : patchy::ui::kToolPalettePositions) {
    const std::string context = std::string(position_name(position)) + ", hidden by the user";
    move_palette(window, position);
    toggle_palette_from_the_window_menu(chrome);
    CHECK(chrome.palette->isHidden());
    set_mode(MainWindow::ScreenMode::FullScreen);
    CHECK(chrome.palette->isHidden() && chrome.column->isHidden());
    set_mode(MainWindow::ScreenMode::Standard);
    CHECK(chrome.palette->isHidden() && chrome.options->isVisible() && chrome.column->isVisible());
    toggle_palette_from_the_window_menu(chrome);
    check_palette_at(window, workspace, position, context);
  }
}

// The palette's tool buttons, wherever they sit: in the bar, in a two-column row, or in the
// hidden stash.
QList<QPointer<QToolButton>> all_tool_buttons(patchy::ui::MainWindow& window) {
  QList<QPointer<QToolButton>> buttons;
  for (auto* button : window.findChildren<QToolButton*>()) {
    if (button->objectName().endsWith(QStringLiteral("ToolButton"))) {
      buttons.push_back(button);
    }
  }
  return buttons;
}

int stash_child_count(patchy::ui::MainWindow& window) {
  const auto* stash = window.findChild<QWidget*>(QStringLiteral("toolPaletteStash"));
  return stash != nullptr ? static_cast<int>(stash->children().size()) : -1;
}

// The tools that show with the overflow columns open in a short window (420 px asked, the
// window's minimum height taken): the extension opens columns (it carries no menu of its own),
// and closes them again.
QStringList tools_with_the_overflow_open(patchy::ui::MainWindow& window, const Workspace& workspace,
                                         const Chrome& chrome, const std::string& context) {
  const QSize full = window.size();
  window.resize(full.width(), 420);
  process_events_for(50);
  auto* extension = workspace.extension;
  const int collapsed = static_cast<int>(shown_tools(chrome).size());
  CHECK(extension->isVisible());
  CHECK(extension->isEnabled());
  CHECK(extension->menu() == nullptr);
  extension->click();
  process_events_for(80);
  CHECK(extension->isChecked());
  const auto tools = shown_tools(chrome);
  std::printf("  %s: %d tools in the short column, %d with the overflow open\n", context.c_str(), collapsed,
              static_cast<int>(tools.size()));
  CHECK(static_cast<int>(tools.size()) > collapsed);
  extension->click();
  process_events_for(80);
  CHECK(!extension->isChecked());
  window.resize(full);
  process_events_for(50);
  return tools;
}

// A tool group's button opens its flyout with the group's members.
void check_flyout_opens(patchy::ui::MainWindow& window) {
  auto* button = window.findChild<QToolButton*>(QStringLiteral("marqueeToolButton"));
  CHECK(button != nullptr && button->isVisible() && button->menu() != nullptr);
  if (button == nullptr || button->menu() == nullptr) {
    return;
  }
  auto* menu = button->menu();
  bool opened = false;
  QTimer::singleShot(0, [&] {
    opened = menu->isVisible();
    menu->close();
  });
  button->showMenu();
  QApplication::processEvents();
  CHECK(opened);
  CHECK(menu->actions().size() >= 2);
}

// The palette moved on a built window that has not shown yet (a layout read by
// MainWindowTestAccess::read_panel_layout, a script run before the first show). Until the show
// the canvas host has no real size, so beside the panels Qt's toolbar layout folds the tools
// into its overflow menu instead of columns; that menu must never get a slot's one button
// (docs/tool-palette-position.md, "Narrow canvas and before the first show"). After the show
// the palette holds every tool the left edge shows, in the column and with the overflow open,
// the stash lists no button twice, the flyouts open, the palette moves on to each other spot,
// and the window is destroyed with every button deleted once.
void ui_tool_palette_moves_before_the_first_show() {
  const SettingsGroupRestorer restore_window_settings(QStringLiteral("window"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("window"));
    settings.sync();
  }
  // The reference: a window shown with the palette where it starts, on the left.
  QStringList left_tools;
  QStringList left_open_tools;
  {
    patchy::ui::MainWindow window;
    show_window(window);
    process_events_for(50);
    const auto workspace = find_workspace(window);
    const auto chrome = find_chrome(window);
    if (!workspace.found() || !chrome.found()) {
      return;
    }
    left_tools = shown_tools(chrome);
    left_open_tools = tools_with_the_overflow_open(window, workspace, chrome, "reference");
    std::printf("  reference: %d tools shown, %d with the overflow open\n", static_cast<int>(left_tools.size()),
                static_cast<int>(left_open_tools.size()));
    CHECK(left_tools.size() >= 10 && left_open_tools.size() > left_tools.size());
  }
  struct Case {
    const char* name;
    std::vector<ToolPalettePosition> moves;
    // Through the saved layout and read_panel_layout, as a test helper does, not the setter.
    bool through_layout_record;
  };
  const Case cases[] = {
      {"beside panels", {ToolPalettePosition::BesidePanels}, false},
      {"right edge", {ToolPalettePosition::RightEdge}, false},
      {"left", {ToolPalettePosition::Left}, false},
      {"beside panels, back to the left", {ToolPalettePosition::BesidePanels, ToolPalettePosition::Left}, false},
      {"right edge, back to the left", {ToolPalettePosition::RightEdge, ToolPalettePosition::Left}, false},
      {"beside panels, then the right edge", {ToolPalettePosition::BesidePanels, ToolPalettePosition::RightEdge}, false},
      {"right edge, then beside panels", {ToolPalettePosition::RightEdge, ToolPalettePosition::BesidePanels}, false},
      {"saved beside panels", {ToolPalettePosition::BesidePanels}, true},
      {"saved right edge", {ToolPalettePosition::RightEdge}, true},
  };
  int menu_passes = 0;
  for (const auto& entry : cases) {
    const std::string name = entry.name;
    QList<QPointer<QToolButton>> buttons;
    {
      auto window = std::make_unique<patchy::ui::MainWindow>();
      auto* palette = window->findChild<QToolBar*>(QStringLiteral("toolPalette"));
      auto* host = window->findChild<QMainWindow*>(QStringLiteral("workspaceCanvasHost"));
      CHECK(palette != nullptr && palette->layout() != nullptr && host != nullptr);
      if (palette == nullptr || palette->layout() == nullptr || host == nullptr) {
        return;
      }
      buttons = all_tool_buttons(*window);
      CHECK(buttons.size() >= 10);
      const int items_before = palette->layout()->count();
      const int stash_before = stash_child_count(*window);
      for (const auto position : entry.moves) {
        if (entry.through_layout_record) {
          auto settings = patchy::ui::app_settings();
          settings.remove(QStringLiteral("window"));
          if (position != ToolPalettePosition::Left) {
            settings.setValue(patchy::ui::tool_palette_position_key(),
                              patchy::ui::tool_palette_position_token(position));
          }
          settings.sync();
          MainWindowTestAccess::read_panel_layout(*window);
        } else {
          window->set_tool_palette_position(position);
        }
        CHECK(window->tool_palette_position() == position);
        std::printf("  %s, before the show at %s: canvas host %d x %d, %d palette items (%d before), stash %d "
                    "(%d before)\n",
                    name.c_str(), position_name(position), host->width(), host->height(), palette->layout()->count(),
                    items_before, stash_child_count(*window), stash_before);
        // The move takes no item from the bar and puts no button in the stash.
        CHECK(palette->layout()->count() == items_before);
        CHECK(stash_child_count(*window) == stash_before);
        CHECK(stash_lists_each_button_once(*window));
        // Nor does a layout pass before the show, whatever asks for one.
        const auto* extension = palette->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
        const bool menu = extension != nullptr && extension->menu() != nullptr;
        palette->layout()->activate();
        if (menu) {
          ++menu_passes;
          std::printf("  %s: a layout pass with Qt's overflow menu (%d rows): %d palette items, stash %d\n",
                      name.c_str(), static_cast<int>(extension->menu()->actions().size()), palette->layout()->count(),
                      stash_child_count(*window));
        }
        CHECK(palette->layout()->count() == items_before);
        CHECK(stash_child_count(*window) == stash_before);
        CHECK(stash_lists_each_button_once(*window));
      }
      const auto position = entry.moves.back();
      show_window(*window);
      process_events_for(50);
      const auto workspace = find_workspace(*window);
      const auto chrome = find_chrome(*window);
      if (!workspace.found() || !chrome.found()) {
        return;
      }
      check_palette_at(*window, workspace, position, name + ", first show");
      const auto tools = shown_tools(chrome);
      std::printf("  %s: %d tools shown, %d palette items, stash %d\n", name.c_str(), static_cast<int>(tools.size()),
                  palette->layout()->count(), stash_child_count(*window));
      CHECK(tools == left_tools);
      CHECK(palette->layout()->count() == items_before);
      CHECK(stash_lists_each_button_once(*window));
      check_flyout_opens(*window);
      CHECK(tools_with_the_overflow_open(*window, workspace, chrome, name) == left_open_tools);
      // On to each spot, the left edge last.
      for (const auto target : {ToolPalettePosition::BesidePanels, ToolPalettePosition::RightEdge,
                                ToolPalettePosition::Left}) {
        const std::string context = name + ", then " + position_name(target);
        move_palette(*window, target);
        process_events_for(30);
        check_palette_at(*window, workspace, target, context);
        CHECK(shown_tools(chrome) == left_tools);
        CHECK(tools_with_the_overflow_open(*window, workspace, chrome, context) == left_open_tools);
        CHECK(stash_lists_each_button_once(*window));
      }
      check_flyout_opens(*window);
    }
    // The window is gone and each button went with it, once.
    QApplication::processEvents();
    int left_alive = 0;
    for (const auto& button : buttons) {
      left_alive += button != nullptr ? 1 : 0;
    }
    CHECK(left_alive == 0);
  }
  // Qt used its menu in the unshown canvas host: without that this test checks nothing new,
  // and a Qt that stops doing it there needs another way in.
  CHECK(menu_passes > 0);
}

// The canvas squeezed to its minimum width (GitHub issue 865 follow-up): the panel column
// dragged as wide as it goes, or the window at its smallest. Beside the panels the palette's
// main window is then the narrow canvas host, and where Qt's guess of the open columns is as
// wide as that host its toolbar layout uses its overflow menu instead. The palette keeps every
// tool: nothing leaves the bar, the stash lists no button twice, the arrow and the expand row
// open neither a menu nor columns, and the wide window shows the left edge's tools again, in
// the column and with the overflow open. Every spot, with the wheel and without, and with the
// columns open when the squeeze comes.
void ui_tool_palette_keeps_its_tools_beside_a_squeezed_canvas() {
  const SettingsGroupRestorer restore_palette_settings(QStringLiteral("toolPalette"));
  int menu_sightings = 0;
  int wheel_checks = 0;
  for (const bool wheel : {true, false}) {
    for (const auto position : patchy::ui::kToolPalettePositions) {
      const std::string name = std::string(position_name(position)) + (wheel ? ", wheel" : ", no wheel");
      QList<QPointer<QToolButton>> buttons;
      {
        auto window = std::make_unique<patchy::ui::MainWindow>();
        show_window(*window);
        auto customization = window->tool_palette_customization();
        customization.wheel_scroll = wheel;
        window->apply_tool_palette_customization(customization);
        process_events_for(50);
        const auto workspace = find_workspace(*window);
        const auto chrome = find_chrome(*window);
        auto* splitter = workspace.found() ? qobject_cast<QSplitter*>(workspace.host->parentWidget()) : nullptr;
        CHECK(splitter != nullptr);
        if (!workspace.found() || !chrome.found() || splitter == nullptr) {
          return;
        }
        buttons = all_tool_buttons(*window);
        auto* palette = workspace.palette;
        auto* extension = workspace.extension;
        const auto left_tools = shown_tools(chrome);
        const auto left_open_tools = tools_with_the_overflow_open(*window, workspace, chrome, name + ", left");
        CHECK(left_tools.size() >= 10 && left_open_tools.size() > left_tools.size());
        move_palette(*window, position);
        process_events_for(30);
        const int items_before = palette->layout()->count();
        const QSize full = window->size();
        const auto column_sizes = splitter->sizes();
        const auto squeeze = [&] {
          splitter->setSizes({1, 100000});
          process_events_for(30);
        };
        const auto release = [&] {
          splitter->setSizes(column_sizes);
          process_events_for(30);
        };
        const auto check_squeezed = [&](const std::string& context) {
          const bool menu = extension->menu() != nullptr;
          std::printf("  %s, %s: window %d x %d, canvas host %d x %d, Qt's overflow menu %s, %d palette items\n",
                      name.c_str(), context.c_str(), window->width(), window->height(), workspace.host->width(),
                      workspace.host->height(), menu ? "in use" : "not in use", palette->layout()->count());
          CHECK(palette->layout()->count() == items_before);
          CHECK(stash_lists_each_button_once(*window));
          if (!menu) {
            return;
          }
          ++menu_sightings;
          // No room for columns: a press on the arrow and on the expand row opens nothing.
          bool popup_opened = false;
          QTimer::singleShot(0, [&popup_opened] {
            if (auto* popup = QApplication::activePopupWidget(); popup != nullptr) {
              popup_opened = true;
              popup->close();
            }
          });
          const QPoint middle(extension->width() / 2, extension->height() / 2);
          send_mouse(*extension, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
          send_mouse(*extension, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton);
          if (auto* expand = palette->findChild<QWidget*>(QStringLiteral("toolPaletteExpandArrow"));
              expand != nullptr && expand->isVisible()) {
            const QPoint row(expand->width() / 2, expand->height() / 2);
            send_mouse(*expand, QEvent::MouseButtonPress, row, Qt::LeftButton, Qt::LeftButton);
            send_mouse(*expand, QEvent::MouseButtonRelease, row, Qt::LeftButton, Qt::NoButton);
          }
          process_events_for(30);
          CHECK(!popup_opened && QApplication::activePopupWidget() == nullptr);
          CHECK(!extension->isChecked());
          CHECK(palette->layout()->count() == items_before);
          // The wheel still reaches the folded tools.
          if (auto* layout = window->tool_palette_layout(); wheel && layout != nullptr && layout->can_scroll_down()) {
            const QPoint over(palette->width() / 2, palette->height() / 3);
            send_wheel(*palette, over, -120);
            process_events_for(30);
            CHECK(layout->scroll_offset() == 1);
            send_wheel(*palette, over, 120);
            process_events_for(30);
            CHECK(layout->scroll_offset() == 0);
            ++wheel_checks;
          }
        };
        // The panel column as wide as it goes, at the window's minimum height and above it.
        window->resize(full.width(), 1);
        process_events_for(30);
        const int shortest = window->height();
        for (int height = shortest; height <= shortest + 160; height += 40) {
          window->resize(full.width(), height);
          process_events_for(30);
          squeeze();
          check_squeezed("column widest at height " + std::to_string(height));
          if (position == ToolPalettePosition::BesidePanels && height == shortest) {
            save_widget_artifact(wheel ? "ui_palette_beside_panels_squeezed_canvas"
                                       : "ui_palette_beside_panels_squeezed_canvas_no_wheel",
                                 *window);
          }
          release();
        }
        // The window at its smallest.
        window->resize(1, 1);
        process_events_for(50);
        check_squeezed("smallest window");
        // The columns open when the squeeze comes.
        window->resize(full.width(), shortest);
        release();
        extension->click();
        process_events_for(80);
        CHECK(extension->isChecked());
        squeeze();
        std::printf("  %s, squeezed with the columns open: canvas host %d x %d, Qt's overflow menu %s, extension "
                    "%s, %d palette items\n",
                    name.c_str(), workspace.host->width(), workspace.host->height(),
                    extension->menu() != nullptr ? "in use" : "not in use",
                    extension->isChecked() ? "checked" : "unchecked", palette->layout()->count());
        CHECK(palette->layout()->count() == items_before);
        CHECK(stash_lists_each_button_once(*window));
        release();
        if (extension->isChecked()) {
          extension->click();
          process_events_for(80);
        }
        CHECK(!extension->isChecked());
        // Wide again: the palette where it was, with the tools of the left edge.
        window->resize(full);
        release();
        process_events_for(50);
        if (position == ToolPalettePosition::BesidePanels && wheel) {
          save_widget_artifact("ui_palette_beside_panels_after_squeeze", *window);
        }
        check_palette_at(*window, workspace, position, name + ", wide again");
        CHECK(shown_tools(chrome) == left_tools);
        CHECK(tools_with_the_overflow_open(*window, workspace, chrome, name + ", wide again") == left_open_tools);
        CHECK(palette->layout()->count() == items_before);
        CHECK(stash_lists_each_button_once(*window));
        check_flyout_opens(*window);
      }
      QApplication::processEvents();
      int left_alive = 0;
      for (const auto& button : buttons) {
        left_alive += button != nullptr ? 1 : 0;
      }
      CHECK(left_alive == 0);
    }
  }
  std::printf("  Qt's overflow menu was in use in %d squeezed layouts, the wheel checked in %d\n", menu_sightings,
              wheel_checks);
}

}  // namespace

std::vector<patchy::test::TestCase> tool_palette_position_tests() {
  return {
      {"ui_tool_palette_moves_to_each_position", ui_tool_palette_moves_to_each_position},
      {"ui_tool_palette_position_persists_and_resets", ui_tool_palette_position_persists_and_resets},
      {"ui_tool_palette_customize_dialog_sets_the_position", ui_tool_palette_customize_dialog_sets_the_position},
      {"ui_tool_palette_grip_drag_moves_palette", ui_tool_palette_grip_drag_moves_palette},
      {"ui_tool_palette_on_the_right_opens_toward_the_canvas", ui_tool_palette_on_the_right_opens_toward_the_canvas},
      {"ui_tool_palette_expand_row_points_where_the_columns_open",
       ui_tool_palette_expand_row_points_where_the_columns_open},
      {"ui_tool_palette_hides_on_the_home_screen_at_each_position",
       ui_tool_palette_hides_on_the_home_screen_at_each_position},
      {"ui_tool_palette_hides_with_hide_panels_at_each_position",
       ui_tool_palette_hides_with_hide_panels_at_each_position},
      {"ui_tool_palette_hides_in_full_screen_at_each_position", ui_tool_palette_hides_in_full_screen_at_each_position},
      {"ui_tool_palette_moves_before_the_first_show", ui_tool_palette_moves_before_the_first_show},
      {"ui_tool_palette_keeps_its_tools_beside_a_squeezed_canvas",
       ui_tool_palette_keeps_its_tools_beside_a_squeezed_canvas},
  };
}
