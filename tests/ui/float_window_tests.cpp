#include <QAbstractButton>

#include "ui/canvas_widget.hpp"
#include "core/layer_metadata.hpp"
#include "ui/document_session_store.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QList>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QTabWidget>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;

// ===========================================================================
// Float windows (Window > Float in Window)
// ===========================================================================

patchy::Document make_float_test_document(QColor color, int width = 64, int height = 48) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(width, height, patchy::PixelFormat::rgba8(), color));
  return document;
}

QWidget* find_document_float_window(patchy::ui::MainWindow& window) {
  return window.findChild<QWidget*>(QStringLiteral("documentFloatWindow"));
}

// deleteLater from dock/close is only collected once deferred deletes run.
void flush_deferred_deletes() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QApplication::processEvents();
}

// The session store on its own: creation-order iteration, the by-id and by-canvas
// lookups, Smart Object children, the id snapshot, and remove() handing the entry
// back so the caller decides when the session dies.
void ui_document_session_store_owns_lookups_and_removal() {
  patchy::ui::DocumentSessionStore store;
  CHECK(store.empty() && store.size() == 0 && store.ids().empty());
  CHECK(store.find_by_id(1) == nullptr);
  CHECK(store.find_by_canvas(nullptr) == nullptr);

  patchy::ui::CanvasWidget canvas_a;
  patchy::ui::CanvasWidget canvas_b;
  const auto make = [](std::int64_t id, patchy::ui::CanvasWidget* canvas) {
    auto session = std::make_unique<patchy::ui::DocumentSession>();
    session->session_id = id;
    session->canvas = canvas;
    session->title = QStringLiteral("S%1").arg(id);
    return session;
  };
  auto& first = store.add(make(7, &canvas_a));
  auto& second = store.add(make(3, &canvas_b));
  auto child = make(9, nullptr);
  child->smart_object_link = patchy::ui::DocumentSession::SmartObjectLink{7, "uuid", false, {}};
  auto& third = store.add(std::move(child));
  CHECK(store.size() == 3);
  CHECK((store.ids() == std::vector<std::int64_t>{7, 3, 9}));
  CHECK(store.find_by_id(3) == &second);
  CHECK(store.find_by_id(42) == nullptr);
  CHECK(store.find_by_canvas(&canvas_a) == &first);
  CHECK(store.find_by_canvas(&canvas_b) == &second);
  CHECK(store.find_by_canvas(nullptr) == nullptr);
  CHECK(store.contains(third));
  CHECK((store.smart_object_children(7) == std::vector<patchy::ui::DocumentSession*>{&third}));
  CHECK(store.smart_object_children(3).empty());
  CHECK(store.at(1)->session_id == 3);
  CHECK(std::as_const(store).find_by_id(9) == &third);
  // Reverse iteration finds the most recently added first.
  CHECK((*store.rbegin())->session_id == 9);

  {
    auto removed = store.remove(second);
    CHECK(removed != nullptr && removed->session_id == 3);
    CHECK(store.size() == 2);
    CHECK(!store.contains(*removed));
    CHECK(store.find_by_canvas(&canvas_b) == nullptr);
    // The entry is alive until the caller lets go of it.
    CHECK(removed->title == QStringLiteral("S3"));
  }
  patchy::ui::DocumentSession stranger;
  CHECK(store.remove(stranger) == nullptr);
  CHECK((store.ids() == std::vector<std::int64_t>{7, 9}));
}

void ui_float_document_window_hosts_canvas_and_redocks() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(50, 80, 140)), QStringLiteral("Floaty"));
  QApplication::processEvents();
  CHECK(tabs->count() == 2);
  CHECK(tabs->currentIndex() == 1);
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(float_canvas == tabs->widget(1));

  CHECK(require_action(window, "windowFloatDocumentAction")->isEnabled());
  CHECK(!require_action(window, "windowDockDocumentAction")->isEnabled());
  CHECK(!require_action(window, "windowConsolidateTabsAction")->isEnabled());

  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();

  CHECK(tabs->count() == 1);
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(float_window->isWindow());
  CHECK(float_window->isVisible());
  CHECK(float_window->windowTitle() == QStringLiteral("Floaty"));
  CHECK(float_window->isAncestorOf(float_canvas));
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_floated(window));
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(!require_action(window, "windowFloatDocumentAction")->isEnabled());
  CHECK(require_action(window, "windowDockDocumentAction")->isEnabled());
  CHECK(require_action(window, "windowConsolidateTabsAction")->isEnabled());
  // Registry shortcuts must fire while the float is the active window: the
  // actions are associated with it (Qt::WindowShortcut matches any associated
  // window; ApplicationShortcut would leak into modal dialogs instead).
  CHECK(float_window->actions().contains(require_action(window, "fileSaveAction")));
  CHECK(float_window->actions().contains(require_action(window, "fileNewAction")));

  require_action(window, "windowDockDocumentAction")->trigger();
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 2);
  CHECK(tabs->indexOf(float_canvas) == 1);
  CHECK(tabs->currentWidget() == float_canvas);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_floated(window));
  CHECK(find_document_float_window(window) == nullptr);
  CHECK(require_action(window, "windowFloatDocumentAction")->isEnabled());
  CHECK(!require_action(window, "windowDockDocumentAction")->isEnabled());
}

void ui_float_window_preserves_channel_target_per_canvas() {
  const auto make_channel_document = [](QString channel_name, std::uint8_t value) {
    auto document = make_float_test_document(QColor(70, 130, 190));
    patchy::PixelBuffer pixels(document.width(), document.height(), patchy::PixelFormat::gray8());
    pixels.clear(value);
    document.add_channel(patchy::DocumentChannel(document.allocate_channel_id(),
                                                  channel_name.toStdString(),
                                                  patchy::DocumentChannelKind::Alpha,
                                                  std::move(pixels)));
    return document;
  };

  patchy::ui::MainWindow window;
  window.add_document_session(make_channel_document(QStringLiteral("Float Alpha"), 64),
                              QStringLiteral("Floated Channels"));
  show_window(window);
  auto* channels = window.findChild<QListWidget*>(QStringLiteral("channelList"));
  CHECK(channels != nullptr);
  auto* float_canvas = require_canvas(window);
  channels->setCurrentItem(require_layer_item(*channels, QStringLiteral("Float Alpha")));
  QApplication::processEvents();
  const auto float_channel_id = float_canvas->active_document_channel_id();
  CHECK(float_channel_id.has_value());

  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);

  window.add_document_session(make_channel_document(QStringLiteral("Tab Alpha"), 192),
                              QStringLiteral("Tabbed Channels"));
  QApplication::processEvents();
  auto* tab_canvas = require_canvas(window);
  CHECK(tab_canvas != float_canvas);
  channels->setCurrentItem(require_layer_item(*channels, QStringLiteral("Green")));
  QApplication::processEvents();
  CHECK(tab_canvas->layer_edit_target() ==
        patchy::ui::CanvasWidget::LayerEditTarget::ComponentGreen);

  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(float_canvas->active_document_channel_id() == float_channel_id);
  CHECK(channels->currentItem() != nullptr);
  CHECK(channels->currentItem()->text() == QStringLiteral("Float Alpha"));

  patchy::ui::MainWindowTestAccess::activate_canvas(window, tab_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tab_canvas);
  CHECK(tab_canvas->layer_edit_target() ==
        patchy::ui::CanvasWidget::LayerEditTarget::ComponentGreen);
  CHECK(channels->currentItem() != nullptr);
  CHECK(channels->currentItem()->text() == QStringLiteral("Green"));

  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(float_canvas->active_document_channel_id() == float_channel_id);
}

void ui_float_window_edit_routes_to_owning_session() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(255, 255, 255)), QStringLiteral("Painted"));
  QApplication::processEvents();
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  float_canvas->set_primary_color(QColor(200, 30, 30));
  float_canvas->set_brush_size(16);
  float_canvas->set_brush_opacity(100);

  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* tab_canvas = dynamic_cast<patchy::ui::CanvasWidget*>(tabs->currentWidget());
  CHECK(tab_canvas != nullptr);
  CHECK(tab_canvas != float_canvas);

  // The TAB document is active; the stroke lands on the FLOATED canvas.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, tab_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tab_canvas);

  const auto tab_undo_before = patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, tab_canvas);
  const auto float_undo_before = patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas);

  drag(*float_canvas, float_canvas->widget_position_for_document_point(QPoint(10, 10)),
       float_canvas->widget_position_for_document_point(QPoint(28, 28)));
  QApplication::processEvents();

  // The edit snapshots the OWNING session's undo stack, never the active one.
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas) == float_undo_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, tab_canvas) == tab_undo_before);
  CHECK(color_close(canvas_pixel_center(*float_canvas, QPoint(19, 19)), QColor(200, 30, 30), 24));
}

void ui_float_activation_commits_text_editor_to_owning_document() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  auto* first_canvas = require_canvas(window);
  window.add_document_session(make_float_test_document(QColor(240, 240, 240)), QStringLiteral("Other"));
  QApplication::processEvents();
  auto* second_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(second_canvas != first_canvas);
  tabs->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == first_canvas);
  auto* first_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, first_canvas);
  CHECK(first_document != nullptr);
  const auto first_layers_before = first_document->layers().size();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  const auto center = first_canvas->rect().center();
  send_mouse(*first_canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*first_canvas, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = first_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  editor->setPlainText(QStringLiteral("Floaty"));
  QApplication::processEvents();

  // Programmatic activation (the float WindowActivate path) must settle the edit
  // into the OUTGOING document before canvas_ moves.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, second_canvas);
  QApplication::processEvents();

  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == second_canvas);
  CHECK(first_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(first_document->layers().size() == first_layers_before + 1);
  bool committed_into_first = false;
  for (const auto& layer : first_document->layers()) {
    if (patchy::layer_is_text(layer)) {
      committed_into_first = true;
    }
  }
  CHECK(committed_into_first);
  auto* second_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, second_canvas);
  CHECK(second_document != nullptr);
  CHECK(second_document->layers().size() == 1);
}

void ui_float_window_close_prompts_and_closes_document() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(90, 90, 90)), QStringLiteral("Muta"));
  QApplication::processEvents();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);

  const auto dismiss_save_prompt = [&](QMessageBox::StandardButton button, bool& seen) {
    auto* dismiss_timer = new QTimer(&window);
    dismiss_timer->setInterval(10);
    QObject::connect(dismiss_timer, &QTimer::timeout, &window, [&seen, dismiss_timer, button] {
      auto* dialog = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")));
      if (dialog == nullptr) {
        return;
      }
      seen = true;
      dismiss_timer->stop();
      dismiss_timer->deleteLater();
      dialog->button(button)->click();
    });
    dismiss_timer->start();
  };

  // Cancel keeps the window and the document.
  bool cancel_prompt_seen = false;
  dismiss_save_prompt(QMessageBox::Cancel, cancel_prompt_seen);
  CHECK(!float_window->close());
  QApplication::processEvents();
  CHECK(cancel_prompt_seen);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(find_document_float_window(window) == float_window);
  CHECK(float_window->isVisible());

  // No (the Discard role) closes the floated document; activation falls back to the tab.
  bool discard_prompt_seen = false;
  dismiss_save_prompt(QMessageBox::Discard, discard_prompt_seen);
  CHECK(float_window->close());
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(discard_prompt_seen);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(find_document_float_window(window) == nullptr);
  CHECK(tabs->count() == 1);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tabs->widget(0));
  CHECK(require_action(window, "fileSaveAction")->isEnabled());
}

void ui_close_all_documents_includes_floats() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(10, 60, 10)), QStringLiteral("Away"));
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(tabs->count() == 1);
  CHECK(find_document_float_window(window) != nullptr);

  require_action(window, "fileCloseAllAction")->trigger();
  QApplication::processEvents();
  flush_deferred_deletes();

  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
  CHECK(tabs->count() == 0);
  CHECK(find_document_float_window(window) == nullptr);
  CHECK(!require_action(window, "fileSaveAction")->isEnabled());
  CHECK(require_action(window, "fileNewAction")->isEnabled());
}

void ui_float_window_respects_preview_dialog_edit_lock() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(200, 200, 200)), QStringLiteral("Locked out"));
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  auto* tab_canvas = dynamic_cast<patchy::ui::CanvasWidget*>(tabs->currentWidget());
  CHECK(float_canvas != nullptr && tab_canvas != nullptr);
  patchy::ui::MainWindowTestAccess::activate_canvas(window, tab_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tab_canvas);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() != QStringLiteral("patchyFilterDialog")) {
        continue;
      }
      auto* dialog = qobject_cast<QDialog*>(widget);
      CHECK(dialog != nullptr);
      // Every session canvas is locked, not just the active one: the float stays
      // clickable while the dialog is open.
      CHECK(tab_canvas->edit_locked());
      CHECK(float_canvas->edit_locked());
      // Activation of another canvas is refused while locked.
      patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
      CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tab_canvas);
      // A paint attempt on the floated canvas is a no-op.
      const auto float_undo_before =
          patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas);
      drag(*float_canvas, float_canvas->widget_position_for_document_point(QPoint(8, 8)),
           float_canvas->widget_position_for_document_point(QPoint(24, 24)));
      CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas) == float_undo_before);
      CHECK(!require_action(window, "windowFloatDocumentAction")->isEnabled());
      CHECK(!require_action(window, "windowDockDocumentAction")->isEnabled());
      CHECK(!require_action(window, "windowConsolidateTabsAction")->isEnabled());
      saw_dialog = true;
      dialog->reject();
      return;
    }
    CHECK(false);
  }));
  require_action(window, "imageAdjustDesaturateAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(!tab_canvas->edit_locked());
  CHECK(!float_canvas->edit_locked());
  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
}

void ui_float_only_document_keeps_actions_enabled() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  CHECK(tabs->count() == 1);

  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) != nullptr);
  CHECK(require_action(window, "fileSaveAction")->isEnabled());
  CHECK(require_action(window, "layerNewAction")->isEnabled());

  // A document opened while everything is floated lands as a tab and activates.
  accept_new_document_dialog(160, 120);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 1);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tabs->widget(0));

  // Float the second one too, then consolidate both back; activation sticks.
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  CHECK(window.findChildren<QWidget*>(QStringLiteral("documentFloatWindow")).size() == 2);
  auto* active_before = patchy::ui::MainWindowTestAccess::canvas(window);

  require_action(window, "windowConsolidateTabsAction")->trigger();
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 2);
  CHECK(window.findChildren<QWidget*>(QStringLiteral("documentFloatWindow")).isEmpty());
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == active_before);
  CHECK(tabs->currentWidget() == active_before);
  CHECK(!require_action(window, "windowConsolidateTabsAction")->isEnabled());
}

void ui_float_window_title_tracks_modified_state() {
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(make_float_test_document(QColor(140, 60, 60)), QStringLiteral("Titled"));
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(float_window->windowTitle() == QStringLiteral("Titled"));

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(float_window->windowTitle() == QStringLiteral("Titled*"));
}

void ui_float_window_activation_switches_panels() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(tabs != nullptr);
  CHECK(layer_list != nullptr);
  auto* first_canvas = require_canvas(window);
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  const auto first_document_rows = layer_list->count();
  CHECK(first_document_rows >= 2);

  window.add_document_session(make_float_test_document(QColor(20, 20, 120)), QStringLiteral("Solo layer"));
  QApplication::processEvents();
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);
  CHECK(require_action_by_text(window, QStringLiteral("Undo")) != nullptr);
  CHECK(!require_action_by_text(window, QStringLiteral("Undo"))->isEnabled());

  patchy::ui::MainWindowTestAccess::activate_canvas(window, first_canvas);
  QApplication::processEvents();
  CHECK(layer_list->count() == first_document_rows);
  CHECK(require_action_by_text(window, QStringLiteral("Undo"))->isEnabled());
  CHECK(!window.windowTitle().contains(QStringLiteral("Solo layer")));

  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);
  CHECK(!require_action_by_text(window, QStringLiteral("Undo"))->isEnabled());
  auto float_window_title = window.windowTitle();
  float_window_title.remove(QStringLiteral("[*]"));
  CHECK(float_window_title.contains(QStringLiteral("Solo layer")));
}

void ui_float_activation_survives_main_window_refocus() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  auto* tab_canvas = require_canvas(window);
  window.add_document_session(make_float_test_document(QColor(90, 90, 200)), QStringLiteral("Floated"));
  QApplication::processEvents();
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(float_canvas != tab_canvas);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);

  // Click the tab document, then the float: the float's document is active.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, tab_canvas);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);

  auto* tab_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, tab_canvas);
  auto* float_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, float_canvas);
  CHECK(tab_document != nullptr);
  CHECK(float_document != nullptr);
  const auto tab_layers_before = tab_document->layers().size();
  const auto float_layers_before = float_document->layers().size();
  const auto tab_undo_before = patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, tab_canvas);
  const auto float_undo_before = patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas);

  // Clicking a main-window panel re-activates the main window, and Qt restores
  // keyboard focus to its remembered focus child (the tab canvas) with
  // ActiveWindowFocusReason before the click is delivered. That refocus must
  // not switch documents; neither may a popup or menu-bar focus round trip.
  for (const auto reason : {Qt::ActiveWindowFocusReason, Qt::PopupFocusReason, Qt::MenuBarFocusReason}) {
    QFocusEvent refocus(QEvent::FocusIn, reason);
    QApplication::sendEvent(tab_canvas, &refocus);
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  }

  auto* new_layer_button = window.findChild<QAbstractButton*>(QStringLiteral("layerNewButton"));
  CHECK(new_layer_button != nullptr);
  CHECK(new_layer_button->focusPolicy() == Qt::NoFocus);
  new_layer_button->click();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(float_document->layers().size() == float_layers_before + 1);
  CHECK(tab_document->layers().size() == tab_layers_before);
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, float_canvas) == float_undo_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, tab_canvas) == tab_undo_before);

  // A real press on the tab canvas still activates its document, even when the
  // canvas already holds keyboard focus (mousePressEvent's setFocus is then a
  // no-op and fires no FocusIn).
  tab_canvas->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  QTest::mouseClick(tab_canvas, Qt::LeftButton, Qt::NoModifier, tab_canvas->rect().center());
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == tab_canvas);

  // Ordinary focus reasons keep activating (a click on a float's canvas).
  QFocusEvent mouse_focus(QEvent::FocusIn, Qt::MouseFocusReason);
  QApplication::sendEvent(float_canvas, &mouse_focus);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
}

void ui_float_window_smart_object_child_commits_to_parent() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  CHECK(tabs->count() == 1);
  const auto parent_tab_index = tabs->currentIndex();

  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == 2);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));

  // Float the CHILD, modify it, and commit with Save: the parent takes the
  // commit exactly as it does for a tabbed child.
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_floated(window));
  auto* parent_canvas = dynamic_cast<patchy::ui::CanvasWidget*>(tabs->widget(parent_tab_index));
  CHECK(parent_canvas != nullptr);
  const auto parent_undo_before = patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, parent_canvas);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, parent_canvas) ==
        parent_undo_before + 1);

  // Closing the PARENT prompts for the floated child, closes it (session-id
  // recursion; a floated child has no tab index), then the modified parent's
  // own save prompt is discarded.
  int close_poll_attempts = 0;
  bool saw_children_prompt = false;
  bool saw_save_prompt = false;
  QTimer close_poller;
  QObject::connect(&close_poller, &QTimer::timeout,
                   [&close_poll_attempts, &saw_children_prompt, &saw_save_prompt, &close_poller] {
    if (++close_poll_attempts > 500) {
      close_poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) {
        continue;
      }
      if (box->objectName() == QStringLiteral("closeSmartObjectChildrenMessageBox")) {
        saw_children_prompt = true;
        box->button(QMessageBox::Yes)->click();
        return;
      }
      if (box->objectName() == QStringLiteral("saveChangesMessageBox")) {
        saw_save_prompt = true;
        box->button(QMessageBox::Discard)->click();
        return;
      }
    }
  });
  close_poller.start(10);
  const bool closed = patchy::ui::MainWindowTestAccess::close_document_tab(window, parent_tab_index);
  QApplication::processEvents();
  close_poller.stop();
  flush_deferred_deletes();
  CHECK(closed);
  CHECK(saw_children_prompt);
  CHECK(saw_save_prompt);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
  CHECK(tabs->count() == 0);
  CHECK(find_document_float_window(window) == nullptr);
}

void ui_window_float_all_tile_and_cascade() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(200, 60, 60)), QStringLiteral("Two"));
  window.add_document_session(make_float_test_document(QColor(60, 200, 60)), QStringLiteral("Three"));
  QApplication::processEvents();
  CHECK(tabs->count() == 3);
  auto* active_before = patchy::ui::MainWindowTestAccess::canvas(window);

  require_action(window, "windowFloatAllAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  auto floats = window.findChildren<QWidget*>(QStringLiteral("documentFloatWindow"));
  CHECK(floats.size() == 3);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == active_before);
  CHECK(!require_action(window, "windowFloatAllAction")->isEnabled());
  CHECK(require_action(window, "windowTileAction")->isEnabled());
  CHECK(require_action(window, "windowCascadeAction")->isEnabled());

  require_action(window, "windowTileAction")->trigger();
  QApplication::processEvents();
  // Arrangement is confined to the document WORKSPACE (the tab-widget area), so
  // the tool palette, options bar, and panels stay visible; never the whole screen.
  const QRect workspace(tabs->mapToGlobal(QPoint(0, 0)), tabs->size());
  for (auto* first : floats) {
    const QRect first_global(first->mapToGlobal(QPoint(0, 0)), first->size());
    CHECK(workspace.adjusted(-4, -4, 4, 4).contains(first_global));
    for (auto* second : floats) {
      if (first == second) {
        continue;
      }
      // Interiors must not overlap (shared edges are fine).
      CHECK(!first->geometry().adjusted(1, 1, -1, -1).intersects(second->geometry().adjusted(1, 1, -1, -1)));
    }
  }
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == active_before);

  require_action(window, "windowCascadeAction")->trigger();
  QApplication::processEvents();
  // Session order matches creation order, and findChildren returns creation
  // order for these direct children, so consecutive floats stagger uniformly.
  for (int index = 1; index < floats.size(); ++index) {
    const auto delta = floats[index]->geometry().topLeft() - floats[index - 1]->geometry().topLeft();
    CHECK(delta == QPoint(36, 36));
    CHECK(floats[index]->size() == floats[index - 1]->size());
  }
  const QRect cascade_first_global(floats.first()->mapToGlobal(QPoint(0, 0)), floats.first()->size());
  CHECK(workspace.adjusted(-4, -4, 4, 4).contains(cascade_first_global.topLeft()));
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == active_before);

  require_action(window, "windowConsolidateTabsAction")->trigger();
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 3);
  CHECK(require_action(window, "windowFloatAllAction")->isEnabled());
}

void ui_tab_drag_out_tears_off_document() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(120, 120, 220)), QStringLiteral("Torn"));
  QApplication::processEvents();
  CHECK(tabs->count() == 2);
  auto* tab_bar = tabs->tabBar();
  CHECK(tab_bar != nullptr);
  auto* torn_canvas = dynamic_cast<patchy::ui::CanvasWidget*>(tabs->widget(1));
  CHECK(torn_canvas != nullptr);

  // Press on the second tab, drag it well below the bar: the tab tears off into
  // a float window. A horizontal drag must NOT tear (QTabBar's reorder).
  const auto press_point = tab_bar->tabRect(1).center();
  send_mouse(*tab_bar, QEvent::MouseButtonPress, press_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*tab_bar, QEvent::MouseMove, press_point + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(tabs->count() == 2);  // horizontal move: still a reorder drag
  send_mouse(*tab_bar, QEvent::MouseMove, press_point + QPoint(30, 90), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  CHECK(tabs->count() == 1);
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(float_window->isVisible());
  CHECK(float_window->isAncestorOf(torn_canvas));
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == torn_canvas);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_floated(window));

  // The gesture state must have reset: releasing and pressing again on the
  // remaining tab does not tear anything.
  send_mouse(*tab_bar, QEvent::MouseButtonRelease, press_point, Qt::LeftButton, Qt::NoButton);
  CHECK(tabs->count() == 1);
}

void ui_float_drag_over_tab_bar_docks() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(220, 160, 40)), QStringLiteral("Docker"));
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(tabs->count() == 1);

  const auto zone = patchy::ui::MainWindowTestAccess::float_dock_zone(window);
  CHECK(!zone.isEmpty());

  // A drop far away from the tab bar keeps the float floating.
  patchy::ui::MainWindowTestAccess::dock_float_at(window, float_window, zone.bottomRight() + QPoint(400, 400));
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(find_document_float_window(window) == float_window);

  // A drop on the tab bar docks it back.
  patchy::ui::MainWindowTestAccess::dock_float_at(window, float_window, zone.center());
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 2);
  CHECK(find_document_float_window(window) == nullptr);
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_floated(window));

  // Empty-bar variant: float everything, then dock into the tab widget's strip.
  require_action(window, "windowFloatAllAction")->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 0);
  const auto empty_zone = patchy::ui::MainWindowTestAccess::float_dock_zone(window);
  CHECK(!empty_zone.isEmpty());
  auto floats = window.findChildren<QWidget*>(QStringLiteral("documentFloatWindow"));
  CHECK(floats.size() == 2);
  patchy::ui::MainWindowTestAccess::dock_float_at(window, floats.first(), empty_zone.center());
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 1);
  CHECK(window.findChildren<QWidget*>(QStringLiteral("documentFloatWindow")).size() == 1);
}

void ui_float_dock_highlight_tracks_drop_zone() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(90, 140, 200)), QStringLiteral("Hover"));
  QApplication::processEvents();
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();

  const auto zone = patchy::ui::MainWindowTestAccess::float_dock_zone(window);
  CHECK(!zone.isEmpty());
  // Lazily created: no overlay exists until a drag actually hovers the zone.
  CHECK(window.findChild<QWidget*>(QStringLiteral("floatDockHighlight")) == nullptr);

  patchy::ui::MainWindowTestAccess::float_dock_feedback_at(window, zone.center());
  QApplication::processEvents();
  auto* highlight = window.findChild<QWidget*>(QStringLiteral("floatDockHighlight"));
  CHECK(highlight != nullptr);
  CHECK(highlight->isVisible());
  CHECK(highlight->testAttribute(Qt::WA_TransparentForMouseEvents));
  const QRect highlight_global(highlight->mapToGlobal(QPoint(0, 0)), highlight->size());
  CHECK(highlight_global == zone);
  save_widget_artifact("ui_float_dock_highlight", *tabs);

  // Outside the zone the affordance disappears; back inside it returns.
  patchy::ui::MainWindowTestAccess::float_dock_feedback_at(window, zone.bottomRight() + QPoint(300, 300));
  CHECK(!highlight->isVisible());
  patchy::ui::MainWindowTestAccess::float_dock_feedback_at(window, zone.center());
  CHECK(highlight->isVisible());

  // After the drop docks the float, the affordance is gone for good measure.
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  patchy::ui::MainWindowTestAccess::dock_float_at(window, float_window, zone.center());
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(tabs->count() == 2);
  patchy::ui::MainWindowTestAccess::float_dock_feedback_at(window, zone.bottomRight() + QPoint(300, 300));
  CHECK(!highlight->isVisible());
}

void ui_layer_drag_to_float_canvas_centers_at_drop_point() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  // Source: 64x48 with a 20x12 mark at (10, 8). Target: a larger floated document.
  auto source = make_float_test_document(QColor(255, 255, 255));
  patchy::Layer mark(source.allocate_layer_id(), "Mark",
                     solid_pixels(20, 12, patchy::PixelFormat::rgba8(), QColor(200, 30, 30)));
  mark.set_bounds(patchy::Rect{10, 8, 20, 12});
  source.add_layer(std::move(mark));
  window.add_document_session(std::move(source), QStringLiteral("Source"));
  QApplication::processEvents();
  auto* source_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  const auto source_session = patchy::ui::MainWindowTestAccess::session_id_for_canvas(window, source_canvas);
  auto* source_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, source_canvas);
  CHECK(source_document != nullptr);
  const auto mark_id = std::as_const(*source_document).layers().back().id();

  window.add_document_session(make_float_test_document(QColor(20, 20, 20), 128, 96), QStringLiteral("Target"));
  QApplication::processEvents();
  auto* target_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);
  auto* target_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, target_canvas);
  CHECK(target_document != nullptr);

  // Work in the source; the floated target is a background document.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, source_canvas);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == source_canvas);

  // A plain drop centers the copy on the drop point and activates the target.
  bool entered = false;
  send_layer_drop_to_widget(*target_canvas, target_canvas->widget_position_for_document_point(QPoint(40, 30)),
                            {mark_id}, source_session, Qt::NoModifier, &entered);
  CHECK(entered);
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == target_canvas);
  CHECK(std::as_const(*target_document).layers().size() == 2);
  {
    const auto& centered = std::as_const(*target_document).layers().back();
    CHECK(centered.name() == "Mark");
    CHECK(std::abs(centered.bounds().x - 30) <= 1);
    CHECK(std::abs(centered.bounds().y - 24) <= 1);
    CHECK(target_document->active_layer_id() == centered.id());
  }
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, target_canvas) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, source_canvas) == 0);
  CHECK(std::as_const(*source_document).layers().size() == 2);

  // Shift keeps the source position; the sizes differ, so the copy centers on
  // the target canvas instead, above the previous copy.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, source_canvas);
  QApplication::processEvents();
  send_layer_drop_to_widget(*target_canvas, target_canvas->widget_position_for_document_point(QPoint(5, 5)),
                            {mark_id}, source_session, Qt::ShiftModifier, &entered);
  CHECK(entered);
  CHECK(std::as_const(*target_document).layers().size() == 3);
  {
    const auto& canvas_centered = std::as_const(*target_document).layers().back();
    CHECK(canvas_centered.name() == "Mark copy");
    CHECK(canvas_centered.bounds().x == 54);
    CHECK(canvas_centered.bounds().y == 42);
  }
  CHECK(patchy::ui::MainWindowTestAccess::undo_depth_for_canvas(window, target_canvas) == 2);
}

void ui_window_menu_lists_open_documents() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* first_canvas = require_canvas(window);
  window.add_document_session(make_float_test_document(QColor(90, 120, 30)), QStringLiteral("Second"));
  QApplication::processEvents();
  auto* second_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);
  auto* window_menu = window.findChild<QMenu*>(QStringLiteral("windowMenu"));
  auto* documents_menu = window.findChild<QMenu*>(QStringLiteral("windowDocumentsMenu"));
  CHECK(window_menu != nullptr);
  CHECK(documents_menu != nullptr);

  // Opening the Window menu fills its Documents submenu.
  const auto document_entries = [&] {
    const auto entries = documents_menu->actions();
    for (const auto* action : entries) {
      CHECK(action->objectName().startsWith(QStringLiteral("windowDocument")));
    }
    return entries;
  };

  // The floated (active) document is checked; the tabbed one is not.
  emit window_menu->aboutToShow();
  QApplication::processEvents();
  auto entries = document_entries();
  CHECK(entries.size() == 2);
  CHECK(entries[0]->text().contains(QStringLiteral("Untitled")));
  CHECK(entries[1]->text().contains(QStringLiteral("Second")));
  CHECK(!entries[0]->isChecked());
  CHECK(entries[1]->isChecked());

  // Picking an entry activates that document, tabbed or floated.
  entries[0]->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == first_canvas);
  emit window_menu->aboutToShow();
  QApplication::processEvents();
  entries = document_entries();
  CHECK(entries.size() == 2);
  CHECK(entries[0]->isChecked());
  CHECK(!entries[1]->isChecked());
  entries[1]->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == second_canvas);
}

void ui_document_tab_looks_inactive_while_float_holds_the_active_document() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  window.add_document_session(make_float_test_document(QColor(30, 90, 30)), QStringLiteral("Second tab"));
  QApplication::processEvents();
  auto* second_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  window.add_document_session(make_float_test_document(QColor(90, 30, 30)), QStringLiteral("Floated"));
  QApplication::processEvents();
  auto* float_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);
  CHECK(tabs->count() == 2);
  auto* tab_bar = tabs->tabBar();
  CHECK(tab_bar != nullptr);
  CHECK(tab_bar->objectName() == QStringLiteral("documentTabBar"));

  const auto tab_color = [tab_bar](int index) {
    const auto image = tab_bar->grab().toImage();
    const auto rect = tab_bar->tabRect(index);
    // Inside the tab's left padding: clear of the label and the borders.
    return image.pixelColor(rect.left() + 5, rect.center().y());
  };
  const auto other_index = [tabs] { return tabs->currentIndex() == 0 ? 1 : 0; };

  // The float holds the active document: the current tab paints like the
  // other one instead of claiming to be active.
  CHECK(patchy::ui::MainWindowTestAccess::canvas(window) == float_canvas);
  CHECK(tab_bar->property("documentTabsInactive").toBool());
  CHECK(tab_color(tabs->currentIndex()) == tab_color(other_index()));
  save_widget_artifact("ui_document_tab_inactive_while_float_active", *tab_bar);

  // Activating a tabbed document restores the selected look.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, second_canvas);
  QApplication::processEvents();
  CHECK(tabs->currentWidget() == second_canvas);
  CHECK(!tab_bar->property("documentTabsInactive").toBool());
  CHECK(tab_color(tabs->currentIndex()) != tab_color(other_index()));

  // And the float takes it away again.
  patchy::ui::MainWindowTestAccess::activate_canvas(window, float_canvas);
  QApplication::processEvents();
  CHECK(tab_bar->property("documentTabsInactive").toBool());
  CHECK(tab_color(tabs->currentIndex()) == tab_color(other_index()));
}

void ui_float_window_accepts_file_drop() {
  ensure_artifact_dir();
  const auto image_path = std::filesystem::absolute(std::filesystem::path("test-artifacts") / "float-drop.png");
  const auto image_path_qt = QString::fromStdString(image_path.string());
  QImage source(6, 4, QImage::Format_RGB32);
  source.fill(QColor(80, 20, 60));
  CHECK(source.save(image_path_qt));

  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  auto* float_window = find_document_float_window(window);
  CHECK(float_window != nullptr);
  CHECK(tabs->count() == 0);

  QMimeData mime_data;
  mime_data.setUrls(QList<QUrl>{QUrl::fromLocalFile(image_path_qt)});
  const auto drop_position = float_window->rect().center();

  QDragEnterEvent drag_enter(drag_event_position(drop_position), Qt::CopyAction, &mime_data,
                             Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(float_window, &drag_enter);
  QApplication::processEvents();
  CHECK(drag_enter.isAccepted());

  QDropEvent drop(QPointF(drop_position), Qt::CopyAction, &mime_data, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(float_window, &drop);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(tabs->count() == 0);
  QApplication::processEvents();
  CHECK(drop.isAccepted());

  // The dropped file opens as a TAB in the main window; the float stays floated.
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);
  CHECK(tabs->count() == 1);
  CHECK(tabs->tabText(0) == QStringLiteral("float-drop.png"));
  CHECK(find_document_float_window(window) == float_window);
}

// Scripted answers for the save prompts of a close or quit (GitHub issue 359). Each step
// answers the next dialog that appears: a save-changes prompt button, or the Save As
// dialog (an empty path cancels it). The log records what was asked, in order.
struct CloseAnswerStep {
  bool save_as = false;
  QMessageBox::StandardButton button = QMessageBox::Cancel;
  QString save_path;
};

CloseAnswerStep prompt_answer(QMessageBox::StandardButton button) {
  return CloseAnswerStep{false, button, {}};
}

CloseAnswerStep save_as_answer(QString path = {}) {
  return CloseAnswerStep{true, QMessageBox::Cancel, std::move(path)};
}

class CloseAnswerDriver {
public:
  CloseAnswerDriver(QObject& context, std::deque<CloseAnswerStep> steps) : steps_(std::move(steps)) {
    QObject::connect(&timer_, &QTimer::timeout, &context, [this] { tick(); });
    timer_.start(10);
  }
  ~CloseAnswerDriver() { timer_.stop(); }
  CloseAnswerDriver(const CloseAnswerDriver&) = delete;
  CloseAnswerDriver& operator=(const CloseAnswerDriver&) = delete;

  [[nodiscard]] const QStringList& log() const noexcept { return log_; }
  // Per answered prompt: whether it offered No to All (local-041).
  [[nodiscard]] const QList<bool>& no_to_all_offered() const noexcept { return no_to_all_offered_; }
  [[nodiscard]] bool finished() const noexcept { return steps_.empty(); }

private:
  void tick() {
    auto* prompt = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")));
    if (prompt != nullptr && prompt->isVisible()) {
      if (steps_.empty() || steps_.front().save_as) {
        log_.append(QStringLiteral("unexpected prompt: ") + prompt->text());
        prompt->button(QMessageBox::Cancel)->click();
        return;
      }
      log_.append(prompt->text());
      no_to_all_offered_.append(prompt->button(QMessageBox::NoToAll) != nullptr);
      const auto button = steps_.front().button;
      steps_.pop_front();
      prompt->button(button)->click();
      return;
    }
    auto* save_as = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    if (save_as != nullptr && save_as->isVisible()) {
      if (steps_.empty() || !steps_.front().save_as) {
        log_.append(QStringLiteral("unexpected Save As"));
        save_as->reject();
        return;
      }
      const auto save_path = steps_.front().save_path;
      steps_.pop_front();
      log_.append(QStringLiteral("Save As"));
      if (save_path.isEmpty()) {
        save_as->reject();
      } else {
        save_as->selectFile(save_path);
        static_cast<QDialog*>(save_as)->accept();  // QFileDialog::accept is protected
      }
    }
  }

  std::deque<CloseAnswerStep> steps_;
  QStringList log_;
  QList<bool> no_to_all_offered_;
  QTimer timer_;
};

// Adds an untitled document (no path, so Yes opens Save As) with an unsaved change.
void add_modified_untitled_document(patchy::ui::MainWindow& window, const QString& title, QColor color) {
  window.add_document_session(make_float_test_document(color), title);
  QApplication::processEvents();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
}

QString save_prompt_text(const QString& title) {
  return QStringLiteral("Save changes to \"%1\" before closing?").arg(title);
}

// Quit asks about each modified document newest first. No closes that document at once
// and moves on; Cancel ends the quit with the documents not yet answered still open
// (GitHub issue 359: No on Untitled-2 left it open).
void ui_quit_closes_each_answered_document_and_cancel_keeps_the_rest() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(200, 40, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-2"), QColor(40, 200, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-3"), QColor(40, 40, 200));
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 3);

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Discard), prompt_answer(QMessageBox::Discard),
                                      prompt_answer(QMessageBox::Cancel)});
    CHECK(!window.close());
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({save_prompt_text(QStringLiteral("Untitled-3")),
                                       save_prompt_text(QStringLiteral("Untitled-2")),
                                       save_prompt_text(QStringLiteral("Untitled-1"))}));
    // No to All while another modified document still waits; not on the last one.
    CHECK(driver.no_to_all_offered() == QList<bool>({true, true, false}));
  }
  CHECK(window.isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, 0) == QStringLiteral("Untitled-1"));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Discard)});
    CHECK(window.close());
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({save_prompt_text(QStringLiteral("Untitled-1"))}));
    // A single modified document keeps the three answers.
    CHECK(driver.no_to_all_offered() == QList<bool>({false}));
  }
  CHECK(!window.isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
}

// No to All on the first quit prompt discards every modified document without another
// question and the quit finishes (local-041). Its A key answers it too.
void ui_quit_no_to_all_discards_every_modified_document() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(200, 40, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-2"), QColor(40, 200, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-3"), QColor(40, 40, 200));
  window.add_document_session(make_float_test_document(QColor(90, 90, 90)), QStringLiteral("Clean"));
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 4);

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::NoToAll)});
    CHECK(window.close());
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({save_prompt_text(QStringLiteral("Untitled-3"))}));
    CHECK(driver.no_to_all_offered() == QList<bool>({true}));
  }
  // Only the unsaved documents close inside the quit; the clean one goes with the window.
  CHECK(!window.isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, 0) == QStringLiteral("Clean"));

  // The button reads No to All with A underlined, and a plain A answers it.
  patchy::ui::MainWindow keyed;
  show_window_empty(keyed);
  add_modified_untitled_document(keyed, QStringLiteral("Untitled-1"), QColor(200, 40, 40));
  add_modified_untitled_document(keyed, QStringLiteral("Untitled-2"), QColor(40, 200, 40));
  int prompts = 0;
  QString button_text;
  QTimer key_driver;
  QObject::connect(&key_driver, &QTimer::timeout, &keyed, [&] {
    auto* prompt = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")));
    if (prompt == nullptr || !prompt->isVisible()) {
      return;
    }
    ++prompts;
    if (auto* no_to_all = prompt->button(QMessageBox::NoToAll); no_to_all != nullptr) {
      button_text = no_to_all->text();
      (void)capture_widget_artifact("ui_quit_no_to_all_prompt", *prompt);
      QTest::keyClick(prompt, Qt::Key_A);
    } else {
      prompt->button(QMessageBox::Cancel)->click();
    }
  });
  key_driver.start(10);
  CHECK(keyed.close());
  key_driver.stop();
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(prompts == 1);
  CHECK(button_text == QStringLiteral("No to &All"));
  CHECK(patchy::ui::MainWindowTestAccess::session_count(keyed) == 0);
}

// Close All and Close Others offer No to All too; it covers only the documents that
// close, so the kept document stays open with its changes (local-041).
void ui_close_all_and_close_others_offer_no_to_all() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(200, 40, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-2"), QColor(40, 200, 40));
  add_modified_untitled_document(window, QStringLiteral("Untitled-3"), QColor(40, 40, 200));

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::NoToAll)});
    patchy::ui::MainWindowTestAccess::close_other_document_tabs(window, 0);
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({save_prompt_text(QStringLiteral("Untitled-3"))}));
    CHECK(driver.no_to_all_offered() == QList<bool>({true}));
  }
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, 0) == QStringLiteral("Untitled-1"));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  // Close All with two modified documents: the first prompt offers No to All.
  add_modified_untitled_document(window, QStringLiteral("Untitled-4"), QColor(120, 120, 20));
  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::NoToAll)});
    require_action(window, "fileCloseAllAction")->trigger();
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({save_prompt_text(QStringLiteral("Untitled-4"))}));
    CHECK(driver.no_to_all_offered() == QList<bool>({true}));
  }
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
  CHECK(tabs->count() == 0);

  // A later Close All starts a fresh batch: one modified document, three answers.
  add_modified_untitled_document(window, QStringLiteral("Untitled-5"), QColor(20, 120, 120));
  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Cancel)});
    require_action(window, "fileCloseAllAction")->trigger();
    QApplication::processEvents();
    CHECK(driver.finished());
    CHECK(driver.no_to_all_offered() == QList<bool>({false}));
  }
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
}

// Quit with a modified Edit Contents child and its modified parent: the child is asked
// first, and No to All there closes both without asking about the parent (local-041).
void ui_quit_no_to_all_covers_smart_object_parent() {
  patchy::ui::MainWindow window;
  show_window(window);
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);

  int save_prompts = 0;
  int other_prompts = 0;
  QTimer poller;
  QObject::connect(&poller, &QTimer::timeout, &window, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box == nullptr || !box->isVisible()) {
        continue;
      }
      if (box->objectName() == QStringLiteral("saveChangesMessageBox") &&
          box->button(QMessageBox::NoToAll) != nullptr) {
        ++save_prompts;
        box->button(QMessageBox::NoToAll)->click();
      } else {
        ++other_prompts;
        box->button(QMessageBox::Cancel)->click();
      }
      return;
    }
  });
  poller.start(10);
  CHECK(window.close());
  poller.stop();
  QApplication::processEvents();
  flush_deferred_deletes();
  CHECK(save_prompts == 1);
  CHECK(other_prompts == 0);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
}

// Yes on an untitled document opens Save As; cancelling it asks about the same document
// again instead of ending the quit (GitHub issue 359). Cancel on that prompt still ends
// it with the document open, and a completed Save As lets the quit finish.
void ui_quit_save_as_cancel_returns_to_save_prompt() {
  std::filesystem::create_directories("test-artifacts");
  const auto saved_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_quit_save_as_cancel.psd")))
          .absoluteFilePath();
  QFile::remove(saved_path);

  patchy::ui::MainWindow window;
  show_window_empty(window);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(90, 30, 160));
  add_modified_untitled_document(window, QStringLiteral("Untitled-2"), QColor(160, 90, 30));
  const auto untitled_2 = save_prompt_text(QStringLiteral("Untitled-2"));

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Cancel)});
    CHECK(!window.close());
    QApplication::processEvents();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({untitled_2, QStringLiteral("Save As"), untitled_2, QStringLiteral("Save As"),
                                       untitled_2}));
  }
  CHECK(window.isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 2);

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Save), save_as_answer(saved_path),
                                      prompt_answer(QMessageBox::Discard)});
    CHECK(window.close());
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({untitled_2, QStringLiteral("Save As"), untitled_2, QStringLiteral("Save As"),
                                       save_prompt_text(QStringLiteral("Untitled-1"))}));
  }
  CHECK(!window.isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
  CHECK(QFileInfo::exists(saved_path));
}

// Closing one tab follows the same rule: a cancelled Save As returns to its prompt,
// where No closes the document and Cancel keeps it.
void ui_close_tab_save_as_cancel_returns_to_save_prompt() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(20, 120, 120));
  const auto untitled_1 = save_prompt_text(QStringLiteral("Untitled-1"));

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Cancel)});
    CHECK(!patchy::ui::MainWindowTestAccess::close_document_tab(window, 0));
    QApplication::processEvents();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({untitled_1, QStringLiteral("Save As"), untitled_1}));
  }
  CHECK(tabs->count() == 1);

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Discard)});
    CHECK(patchy::ui::MainWindowTestAccess::close_document_tab(window, 0));
    QApplication::processEvents();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({untitled_1, QStringLiteral("Save As"), untitled_1}));
  }
  CHECK(tabs->count() == 0);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 0);
}

// Close All with a floated document: the float's cancelled Save As returns to its
// prompt, No closes it and moves on, and Cancel on the next document stops there.
void ui_close_all_save_as_cancel_returns_to_prompt_for_floats() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  add_modified_untitled_document(window, QStringLiteral("Untitled-1"), QColor(120, 20, 120));
  add_modified_untitled_document(window, QStringLiteral("Untitled-2"), QColor(120, 120, 20));
  require_action(window, "windowFloatDocumentAction")->trigger();
  QApplication::processEvents();
  CHECK(find_document_float_window(window) != nullptr);
  const auto untitled_2 = save_prompt_text(QStringLiteral("Untitled-2"));

  {
    CloseAnswerDriver driver(window, {prompt_answer(QMessageBox::Save), save_as_answer(),
                                      prompt_answer(QMessageBox::Discard), prompt_answer(QMessageBox::Cancel)});
    require_action(window, "fileCloseAllAction")->trigger();
    QApplication::processEvents();
    flush_deferred_deletes();
    CHECK(driver.finished());
    CHECK(driver.log() == QStringList({untitled_2, QStringLiteral("Save As"), untitled_2,
                                       save_prompt_text(QStringLiteral("Untitled-1"))}));
    CHECK(driver.no_to_all_offered() == QList<bool>({true, true, false}));
  }
  CHECK(find_document_float_window(window) == nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == 1);
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, 0) == QStringLiteral("Untitled-1"));
  CHECK(tabs->count() == 1);
}

}  // namespace

std::vector<patchy::test::TestCase> float_window_tests() {
  return {
      {"ui_document_session_store_owns_lookups_and_removal", ui_document_session_store_owns_lookups_and_removal},
      {"ui_float_document_window_hosts_canvas_and_redocks", ui_float_document_window_hosts_canvas_and_redocks},
      {"ui_float_window_preserves_channel_target_per_canvas",
       ui_float_window_preserves_channel_target_per_canvas},
      {"ui_float_window_edit_routes_to_owning_session", ui_float_window_edit_routes_to_owning_session},
      {"ui_float_activation_commits_text_editor_to_owning_document",
       ui_float_activation_commits_text_editor_to_owning_document},
      {"ui_float_window_close_prompts_and_closes_document", ui_float_window_close_prompts_and_closes_document},
      {"ui_close_all_documents_includes_floats", ui_close_all_documents_includes_floats},
      {"ui_quit_closes_each_answered_document_and_cancel_keeps_the_rest",
       ui_quit_closes_each_answered_document_and_cancel_keeps_the_rest},
      {"ui_quit_save_as_cancel_returns_to_save_prompt", ui_quit_save_as_cancel_returns_to_save_prompt},
      {"ui_quit_no_to_all_discards_every_modified_document", ui_quit_no_to_all_discards_every_modified_document},
      {"ui_close_all_and_close_others_offer_no_to_all", ui_close_all_and_close_others_offer_no_to_all},
      {"ui_quit_no_to_all_covers_smart_object_parent", ui_quit_no_to_all_covers_smart_object_parent},
      {"ui_close_tab_save_as_cancel_returns_to_save_prompt", ui_close_tab_save_as_cancel_returns_to_save_prompt},
      {"ui_close_all_save_as_cancel_returns_to_prompt_for_floats",
       ui_close_all_save_as_cancel_returns_to_prompt_for_floats},
      {"ui_float_window_respects_preview_dialog_edit_lock", ui_float_window_respects_preview_dialog_edit_lock},
      {"ui_float_only_document_keeps_actions_enabled", ui_float_only_document_keeps_actions_enabled},
      {"ui_float_window_title_tracks_modified_state", ui_float_window_title_tracks_modified_state},
      {"ui_float_window_activation_switches_panels", ui_float_window_activation_switches_panels},
      {"ui_float_activation_survives_main_window_refocus", ui_float_activation_survives_main_window_refocus},
      {"ui_float_window_smart_object_child_commits_to_parent",
       ui_float_window_smart_object_child_commits_to_parent},
      {"ui_float_window_accepts_file_drop", ui_float_window_accepts_file_drop},
      {"ui_document_tab_looks_inactive_while_float_holds_the_active_document",
       ui_document_tab_looks_inactive_while_float_holds_the_active_document},
      {"ui_window_menu_lists_open_documents", ui_window_menu_lists_open_documents},
      {"ui_layer_drag_to_float_canvas_centers_at_drop_point", ui_layer_drag_to_float_canvas_centers_at_drop_point},
      {"ui_window_float_all_tile_and_cascade", ui_window_float_all_tile_and_cascade},
      {"ui_tab_drag_out_tears_off_document", ui_tab_drag_out_tears_off_document},
      {"ui_float_drag_over_tab_bar_docks", ui_float_drag_over_tab_bar_docks},
      {"ui_float_dock_highlight_tracks_drop_zone", ui_float_dock_highlight_tracks_drop_zone},
  };
}
