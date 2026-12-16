// Selection edits while a filter's settings dialog is open (local-028; "Selection edits
// under a filter dialog" in docs/selection-tools.md): the selection tools and Select
// commands stay live on the canvas, both previews follow the new selection, OK applies
// inside the selection as it is then, and everything else stays locked.

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "local_psd_fixtures.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QCursor>
#include <QApplication>
#include <QDialog>
#include <QFocusEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMenu>
#include <QPushButton>
#include <QRegion>
#include <QTest>
#include <QTimer>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::CanvasTool;
using patchy::ui::MainWindowTestAccess;

constexpr int kWidth = 360;
constexpr int kHeight = 240;
const QRect kFirstSelection(20, 20, 100, 80);
const QRect kSecondSelection(200, 120, 120, 90);

patchy::Layer* active_layer(patchy::ui::MainWindow& window) {
  auto& document = MainWindowTestAccess::document(window);
  const auto id = std::as_const(document).active_layer_id();
  return id.has_value() ? document.find_layer(*id) : nullptr;
}

const patchy::PixelBuffer& active_pixels(patchy::ui::MainWindow& window) {
  static const patchy::PixelBuffer empty;
  const auto* layer = active_layer(window);
  return layer != nullptr ? std::as_const(*layer).pixels() : empty;
}

// True when `rect` (document = layer coordinates here) holds the same bytes in both.
bool same_in(const patchy::PixelBuffer& a, const patchy::PixelBuffer& b, QRect rect) {
  if (a.width() != b.width() || a.height() != b.height() || a.format() != b.format()) {
    return false;
  }
  rect &= QRect(0, 0, a.width(), a.height());
  const auto bytes = static_cast<std::size_t>(rect.width()) * 4U;
  for (int y = rect.top(); y <= rect.bottom(); ++y) {
    if (std::memcmp(a.pixel(rect.left(), y), b.pixel(rect.left(), y), bytes) != 0) {
      return false;
    }
  }
  return true;
}

bool same_in(const patchy::PixelBuffer& a, const patchy::PixelBuffer& b, const QRegion& region) {
  for (const auto& rect : region) {
    if (!same_in(a, b, rect)) {
      return false;
    }
  }
  return true;
}

// The marquee a drag over `rect` made: its bounds within a pixel of `rect` (the
// widget mapping may round an edge).
bool selection_near(const QRegion& selection, QRect rect) {
  const auto bounds = selection.boundingRect();
  return std::abs(bounds.left() - rect.left()) <= 1 && std::abs(bounds.top() - rect.top()) <= 1 &&
         std::abs(bounds.right() - rect.right()) <= 1 && std::abs(bounds.bottom() - rect.bottom()) <= 1;
}

// Every pixel outside `inside` matches.
bool same_outside(const patchy::PixelBuffer& a, const patchy::PixelBuffer& b, const QRegion& inside) {
  const QRegion outside = QRegion(0, 0, a.width(), a.height()).subtracted(inside);
  for (const auto& rect : outside) {
    if (!same_in(a, b, rect)) {
      return false;
    }
  }
  return true;
}

// The photo, scaled to the test document, on its only layer.
patchy::PixelBuffer open_photo_document(patchy::ui::MainWindow& window) {
  MainWindowTestAccess::create_document(window, kWidth, kHeight);
  QImage photo(patchy::ui::to_qstring(
      patchy::test::committed_format_fixture_path("readme", "havana_vintage_car_cc0.jpg")));
  CHECK(!photo.isNull());
  photo = photo.scaled(kWidth, kHeight, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
              .convertToFormat(QImage::Format_RGBA8888);
  patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
  for (int y = 0; y < kHeight && !photo.isNull(); ++y) {
    std::memcpy(pixels.pixel(0, y), photo.constScanLine(y), static_cast<std::size_t>(kWidth) * 4U);
  }
  auto* layer = active_layer(window);
  CHECK(layer != nullptr);
  if (layer != nullptr) {
    layer->set_pixels(pixels);
    layer->set_bounds(patchy::Rect::from_size(kWidth, kHeight));
  }
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  if (canvas != nullptr) {
    canvas->document_changed();
  }
  QApplication::processEvents();
  return pixels;
}

// A tool's palette action (tool<Name>Action). The name matters: other checkable actions carry
// small integer data too (the Type menu's alignment choices hold 0, 1, 2), which matched
// CanvasTool::Marquee and triggered Center alignment instead of the tool.
QAction* tool_action(patchy::ui::MainWindow& window, CanvasTool tool) {
  for (auto* action : window.findChildren<QAction*>()) {
    const auto name = action->objectName();
    if (!name.startsWith(QStringLiteral("tool")) || !name.endsWith(QStringLiteral("Action"))) {
      continue;
    }
    if (action->isCheckable() && action->data().isValid() && action->data().toInt() == static_cast<int>(tool)) {
      return action;
    }
  }
  return nullptr;
}

void draw_marquee(patchy::ui::CanvasWidget& canvas, QRect rect) {
  drag(canvas, canvas.widget_position_for_document_point(rect.topLeft()),
       canvas.widget_position_for_document_point(rect.topLeft() + QPoint(rect.width(), rect.height())));
  QApplication::processEvents();
}

QDialog* visible_filter_dialog() {
  auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
  return dialog != nullptr && dialog->isVisible() ? dialog : nullptr;
}

// Runs `drive` once the filter dialog shows (polling, as the dialog runs its own loop).
void when_filter_dialog_shows(std::function<void(QDialog&)> drive, int attempts = 400) {
  QTimer::singleShot(25, guarded([drive = std::move(drive), attempts]() mutable {
    auto* dialog = visible_filter_dialog();
    if (dialog == nullptr) {
      CHECK(attempts > 0);
      if (attempts > 0) {
        when_filter_dialog_shows(std::move(drive), attempts - 1);
      }
      return;
    }
    drive(*dialog);
  }));
}

patchy::ui::ZoomableImagePreview* proxy_preview(QDialog& dialog) {
  // ZoomableImagePreview has no Q_OBJECT macro, so findChild cannot cast to it.
  return static_cast<patchy::ui::ZoomableImagePreview*>(
      dialog.findChild<QWidget*>(QStringLiteral("filterDialogPreview")));
}

// The canvas preview has caught up with a selection: the filter shows inside it and
// nowhere else.
bool canvas_preview_follows(patchy::ui::MainWindow& window, const patchy::PixelBuffer& original,
                            const QRegion& selected) {
  const auto& pixels = active_pixels(window);
  return !same_in(pixels, original, selected) && same_outside(pixels, original, selected);
}

void save_review_shot(const std::string& name, patchy::ui::MainWindow& window, QDialog& dialog) {
  save_widget_artifact(name + "_window", window);
  save_widget_artifact(name + "_dialog", dialog);
}

void ui_filter_dialog_selection_edits_follow_preview_and_apply() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto original = open_photo_document(window);
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  if (canvas == nullptr) {
    return;
  }
  auto* marquee_tool = tool_action(window, CanvasTool::Marquee);
  CHECK(marquee_tool != nullptr);
  if (marquee_tool == nullptr) {
    return;
  }
  marquee_tool->trigger();
  draw_marquee(*canvas, kFirstSelection);
  const auto first = canvas->selected_document_region();
  CHECK(selection_near(first, kFirstSelection));
  QRegion second;
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);

  bool drove = false;
  when_filter_dialog_shows([&](QDialog& dialog) {
    auto* preview = proxy_preview(dialog);
    CHECK(preview != nullptr);
    CHECK(process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    CHECK(process_events_until(
        [&] {
          return preview != nullptr &&
                 preview->property("filterDialogRenderedFilterId").toString() == QStringLiteral("patchy.filters.pixelate");
        },
        8000));
    CHECK(canvas->edit_locked());
    CHECK(canvas->selection_edits_allowed_while_locked());

    // The selection tools and Select commands are live; painting, other filters and undo are not.
    auto* marquee = tool_action(window, CanvasTool::Marquee);
    auto* lasso = tool_action(window, CanvasTool::Lasso);
    auto* brush = tool_action(window, CanvasTool::Brush);
    auto* move = tool_action(window, CanvasTool::Move);
    CHECK(marquee != nullptr && marquee->isEnabled());
    CHECK(lasso != nullptr && lasso->isEnabled());
    CHECK(brush != nullptr && !brush->isEnabled());
    CHECK(move != nullptr && !move->isEnabled());
    CHECK(require_action(window, "editSelectAllAction")->isEnabled());
    CHECK(require_action(window, "editDeselectAction")->isEnabled());
    CHECK(require_action(window, "selectInverseAction")->isEnabled());
    // Expand and Feather are reached through Select > Modify (GitHub issue 836): its row is live too.
    CHECK(require_action(window, "selectExpandAction")->isEnabled());
    CHECK(require_action(window, "selectFeatherAction")->isEnabled());
    auto* modify_menu = window.findChild<QMenu*>(QStringLiteral("selectModifyMenu"));
    CHECK(modify_menu != nullptr && modify_menu->menuAction()->isEnabled());
    CHECK(!require_action(window, "filterAction_patchy_filters_pixelate")->isEnabled());
    CHECK(!require_action(window, "editFillAction")->isEnabled());

    // A paint tool forced onto the canvas still cannot touch the layer.
    const auto before_blocked = active_pixels(window);
    canvas->set_tool(CanvasTool::Brush);
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(150, 30)),
         canvas->widget_position_for_document_point(QPoint(330, 220)));
    QApplication::processEvents();
    CHECK(same_in(active_pixels(window), before_blocked, QRect(0, 0, kWidth, kHeight)));
    CHECK(canvas->selected_document_region() == first);
    canvas->set_tool(CanvasTool::Marquee);

    // A new marquee elsewhere: both previews follow it.
    const auto proxy_before = preview != nullptr ? preview->image() : QImage();
    if (marquee != nullptr) {
      marquee->trigger();
    }
    draw_marquee(*canvas, kSecondSelection);
    second = canvas->selected_document_region();
    CHECK(selection_near(second, kSecondSelection));
    CHECK(process_events_until([&] { return canvas_preview_follows(window, original, second); }, 8000));
    CHECK(process_events_until([&] { return preview != nullptr && preview->image() != proxy_before; }, 8000));
    static_cast<void>(process_events_until([] { return false; }, 300));
    save_review_shot("local_028_selection_moved", window, dialog);
    drove = true;
    dialog.accept();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  CHECK(!canvas->edit_locked());
  CHECK(!canvas->selection_edits_allowed_while_locked());

  // OK filtered the second selection only.
  const auto applied = active_pixels(window);
  CHECK(!same_in(applied, original, second));
  CHECK(same_outside(applied, original, second));
  // The marquee is its own undo step before the filter's.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2U);
  MainWindowTestAccess::undo(window);
  CHECK(same_in(active_pixels(window), original, QRect(0, 0, kWidth, kHeight)));
  CHECK(canvas->selected_document_region() == second);
  // The selection step holds the unfiltered layer, never the dialog's preview pixels.
  MainWindowTestAccess::undo(window);
  CHECK(same_in(active_pixels(window), original, QRect(0, 0, kWidth, kHeight)));
  CHECK(canvas->selected_document_region() == first);
}

void ui_filter_dialog_select_commands_preview_and_cancel_keeps_selection() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto original = open_photo_document(window);
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  if (canvas == nullptr) {
    return;
  }
  canvas->set_tool(CanvasTool::Marquee);
  draw_marquee(*canvas, kFirstSelection);
  const auto first = canvas->selected_document_region();
  CHECK(selection_near(first, kFirstSelection));
  QRegion second;
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const QRect whole(0, 0, kWidth, kHeight);

  bool drove = false;
  when_filter_dialog_shows([&](QDialog& dialog) {
    CHECK(process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    // Select All from the menu: the whole layer previews.
    require_action(window, "editSelectAllAction")->trigger();
    CHECK(process_events_until(
        [&] {
          const auto& pixels = active_pixels(window);
          return !same_in(pixels, original, kFirstSelection) && !same_in(pixels, original, kSecondSelection);
        },
        8000));
    // Deselect: no selection filters the whole layer too; the preview stays whole.
    require_action(window, "editDeselectAction")->trigger();
    static_cast<void>(process_events_until([] { return false; }, 300));
    CHECK(!same_in(active_pixels(window), original, kSecondSelection));
    // A new marquee from nothing.
    canvas->set_tool(CanvasTool::Marquee);
    draw_marquee(*canvas, kSecondSelection);
    second = canvas->selected_document_region();
    CHECK(selection_near(second, kSecondSelection));
    CHECK(process_events_until([&] { return canvas_preview_follows(window, original, second); }, 8000));
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  // Cancel discards the filter and keeps the selection edits, each its own step.
  CHECK(same_in(active_pixels(window), original, whole));
  CHECK(canvas->selected_document_region() == second);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 3U);
  for (int step = 0; step < 3; ++step) {
    MainWindowTestAccess::undo(window);
    CHECK(same_in(active_pixels(window), original, whole));
  }
  CHECK(canvas->selected_document_region() == first);
}

// Checks made inside the dialog's own loop. A CHECK that throws there ends the filter with a
// "Filter failed" message box nobody closes, so these record the failure instead and the test
// reports them once the dialog is gone.
struct DialogChecks {
  std::vector<std::string> failed;
  void record(bool passed, const char* expression, int line) {
    if (!passed) {
      failed.push_back(std::to_string(line) + ": " + expression);
    }
  }
  void report() const {
    for (const auto& failure : failed) {
      std::fprintf(stderr, "  dialog check failed at line %s\n", failure.c_str());
    }
    CHECK(failed.empty());
  }
};
#define DIALOG_CHECK(checks, expression) (checks).record(static_cast<bool>(expression), #expression, __LINE__)

// GitHub issue 847: canvas navigation under a filter dialog. The dialog's edit lock refuses
// edits with a status-bar warning; it must never refuse the keys of the Hand.
constexpr QPoint kNavigationCenter(180, 120);

// Counts the edit-lock refusals the canvas reports from now on.
std::shared_ptr<int> count_lock_warnings(patchy::ui::CanvasWidget& canvas) {
  auto count = std::make_shared<int>(0);
  canvas.set_error_status_callback([count](const QString& message) {
    if (message.contains(QStringLiteral("Finish the open dialog"))) {
      ++*count;
    }
  });
  return count;
}

void send_key_event(QWidget& widget, QEvent::Type type, int key, Qt::KeyboardModifiers modifiers, bool auto_repeat) {
  const QString text = key == Qt::Key_Space ? QStringLiteral(" ") : QString();
  QKeyEvent event(type, key, modifiers, text, auto_repeat);
  QApplication::sendEvent(&widget, &event);
  QApplication::processEvents();
}

// A held key as the window system delivers it: the press, then repeats.
void hold_key(QWidget& widget, int key, Qt::KeyboardModifiers modifiers, int repeats) {
  send_key_event(widget, QEvent::KeyPress, key, modifiers, false);
  for (int repeat = 0; repeat < repeats; ++repeat) {
    send_key_event(widget, QEvent::KeyPress, key, modifiers, true);
  }
}

QPoint canvas_origin(const patchy::ui::CanvasWidget& canvas) {
  return canvas.widget_position_for_document_point(QPoint(0, 0));
}

// The photo document with kFirstSelection, zoomed so the view can pan, the Marquee active.
patchy::PixelBuffer open_navigation_document(patchy::ui::MainWindow& window, patchy::ui::CanvasWidget*& canvas) {
  const auto original = open_photo_document(window);
  canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  if (canvas != nullptr) {
    canvas->set_tool(CanvasTool::Marquee);
    draw_marquee(*canvas, kFirstSelection);
    CHECK(selection_near(canvas->selected_document_region(), kFirstSelection));
    canvas->set_zoom_centered(4.0);
    QApplication::processEvents();
  }
  return original;
}

void ui_filter_dialog_held_keys_show_no_lock_warning() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::CanvasWidget* canvas = nullptr;
  const auto original = open_navigation_document(window, canvas);
  if (canvas == nullptr) {
    return;
  }
  const auto first = canvas->selected_document_region();
  bool drove = false;
  DialogChecks checks;
  when_filter_dialog_shows([&](QDialog& dialog) {
    DIALOG_CHECK(checks, process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    DIALOG_CHECK(checks, canvas->edit_locked());
    const auto warnings = count_lock_warnings(*canvas);
    canvas->setFocus(Qt::MouseFocusReason);
    QApplication::processEvents();
    const auto center = canvas->widget_position_for_document_point(kNavigationCenter);

    // Space held on the canvas: its repeats are the same key, and the drag pans.
    hold_key(*canvas, Qt::Key_Space, Qt::NoModifier, 6);
    DIALOG_CHECK(checks, canvas->cursor().shape() == Qt::OpenHandCursor);
    const auto origin_before_pan = canvas_origin(*canvas);
    send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_key_event(*canvas, QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, true);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(60, 40), Qt::NoButton, Qt::LeftButton);
    send_key_event(*canvas, QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, true);
    send_mouse(*canvas, QEvent::MouseButtonRelease, center + QPoint(60, 40), Qt::LeftButton, Qt::NoButton);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin_before_pan == QPoint(60, 40));
    DIALOG_CHECK(checks, canvas->selected_document_region() == first);
    DIALOG_CHECK(checks, *warnings == 0);

    // Ctrl+Space is the Hand's zoom click, refused nothing either.
    hold_key(*canvas, Qt::Key_Control, Qt::ControlModifier, 3);
    hold_key(*canvas, Qt::Key_Space, Qt::ControlModifier, 3);
    const auto zoom_before = canvas->zoom();
    send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
    send_mouse(*canvas, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
    DIALOG_CHECK(checks, process_events_until([&] { return canvas->zoom() > zoom_before; }, 3000));
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Space, Qt::ControlModifier, false);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier, false);
    DIALOG_CHECK(checks, canvas->selected_document_region() == first);
    DIALOG_CHECK(checks, *warnings == 0);
    canvas->set_zoom_centered(4.0);
    QApplication::processEvents();

    // Under a tool the lock refuses, a modifier alone is still no edit, and a refused key
    // warns once however long it is held.
    canvas->set_tool(CanvasTool::Brush);
    hold_key(*canvas, Qt::Key_Control, Qt::ControlModifier, 4);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier, false);
    DIALOG_CHECK(checks, *warnings == 0);
    hold_key(*canvas, Qt::Key_5, Qt::NoModifier, 4);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_5, Qt::NoModifier, false);
    DIALOG_CHECK(checks, *warnings == 1);
    canvas->set_tool(CanvasTool::Marquee);

    // Space during a marquee drag-out slides its rectangle, as it does without a dialog.
    const auto start = canvas->widget_position_for_document_point(kNavigationCenter - QPoint(20, 15));
    const auto corner = canvas->widget_position_for_document_point(kNavigationCenter + QPoint(10, 5));
    const auto slid = canvas->widget_position_for_document_point(kNavigationCenter + QPoint(30, 15));
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::LeftButton);
    hold_key(*canvas, Qt::Key_Space, Qt::NoModifier, 3);
    send_mouse(*canvas, QEvent::MouseMove, slid, Qt::NoButton, Qt::LeftButton);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    send_mouse(*canvas, QEvent::MouseButtonRelease, slid, Qt::LeftButton, Qt::NoButton);
    DIALOG_CHECK(checks, selection_near(canvas->selected_document_region(),
                         QRect(kNavigationCenter - QPoint(0, 5), QSize(30, 20))));
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    DIALOG_CHECK(checks, *warnings == 1);
    const auto slid_selection = canvas->selected_document_region();

    // Ctrl+press is the selection tools' temporary Move, a pixel edit: refused once, cleanly.
    const auto before_move = active_pixels(window);
    const auto inside = canvas->widget_position_for_document_point(kNavigationCenter + QPoint(10, 5));
    send_mouse(*canvas, QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
    send_mouse(*canvas, QEvent::MouseMove, inside + QPoint(30, 20), Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
    send_mouse(*canvas, QEvent::MouseButtonRelease, inside + QPoint(30, 20), Qt::LeftButton, Qt::NoButton,
               Qt::ControlModifier);
    DIALOG_CHECK(checks, *warnings == 2);
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    DIALOG_CHECK(checks, canvas->selected_document_region() == slid_selection);
    DIALOG_CHECK(checks, same_in(active_pixels(window), before_move, QRect(0, 0, kWidth, kHeight)));
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  checks.report();
}

// Space held while the dialog has the keyboard pans through the main window's filter. When the
// canvas lost its own copy of that state (a focus change while the key is down), a press under
// the hand cursor still pans and never starts a marquee whose release can go missing.
void ui_filter_dialog_space_pan_survives_canvas_focus_loss() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::CanvasWidget* canvas = nullptr;
  const auto original = open_navigation_document(window, canvas);
  if (canvas == nullptr) {
    return;
  }
  const auto first = canvas->selected_document_region();
  bool drove = false;
  DialogChecks checks;
  when_filter_dialog_shows([&](QDialog& dialog) {
    DIALOG_CHECK(checks, process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    const auto warnings = count_lock_warnings(*canvas);
    QPushButton* button = nullptr;
    for (auto* candidate : dialog.findChildren<QPushButton*>()) {
      if (candidate->isVisible() && candidate->isEnabled() && !candidate->isDefault()) {
        button = candidate;
        break;
      }
    }
    DIALOG_CHECK(checks, button != nullptr);
    if (button == nullptr) {
      dialog.reject();
      return;
    }
    button->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    hold_key(*button, Qt::Key_Space, Qt::NoModifier, 3);
    DIALOG_CHECK(checks, QApplication::overrideCursor() != nullptr &&
          QApplication::overrideCursor()->shape() == Qt::OpenHandCursor);

    // The canvas loses focus with the key still down, and the dialog keeps the keyboard.
    QFocusEvent focus_out(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(canvas, &focus_out);
    QApplication::processEvents();

    const auto center = canvas->widget_position_for_document_point(kNavigationCenter);
    const auto origin_before_pan = canvas_origin(*canvas);
    send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(-50, 30), Qt::NoButton, Qt::LeftButton);
    hold_key(*button, Qt::Key_Space, Qt::NoModifier, 2);
    send_mouse(*canvas, QEvent::MouseButtonRelease, center + QPoint(-50, 30), Qt::LeftButton, Qt::NoButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin_before_pan == QPoint(-50, 30));
    DIALOG_CHECK(checks, canvas->selected_document_region() == first);
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    send_key_event(*button, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    DIALOG_CHECK(checks, QApplication::overrideCursor() == nullptr);
    DIALOG_CHECK(checks, *warnings == 0);
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  checks.report();
}

// A marquee drag-out whose release never reached the canvas ends at the next move without the
// button, where the last held move left it: no rubber band follows the hover.
void ui_filter_dialog_marquee_drag_ends_when_its_release_is_lost() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::CanvasWidget* canvas = nullptr;
  const auto original = open_navigation_document(window, canvas);
  if (canvas == nullptr) {
    return;
  }
  const auto first = canvas->selected_document_region();
  bool drove = false;
  DialogChecks checks;
  when_filter_dialog_shows([&](QDialog& dialog) {
    DIALOG_CHECK(checks, process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    const auto start = canvas->widget_position_for_document_point(kNavigationCenter - QPoint(20, 10));
    const auto corner = canvas->widget_position_for_document_point(kNavigationCenter + QPoint(20, 10));
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::LeftButton);
    DIALOG_CHECK(checks, canvas->pointer_gesture_active());
    // The release went to another window; the pointer comes back with the button up.
    send_mouse(*canvas, QEvent::MouseMove, corner + QPoint(80, 60), Qt::NoButton, Qt::NoButton);
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    const QRect drawn(kNavigationCenter - QPoint(20, 10), QSize(40, 20));
    DIALOG_CHECK(checks, selection_near(canvas->selected_document_region(), drawn));
    send_mouse(*canvas, QEvent::MouseMove, corner + QPoint(120, 90), Qt::NoButton, Qt::NoButton);
    DIALOG_CHECK(checks, selection_near(canvas->selected_document_region(), drawn));
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  checks.report();
}

// The dialog's first enabled button that is not its default (Space on the default would apply).
QPushButton* space_key_button(QDialog& dialog) {
  for (auto* candidate : dialog.findChildren<QPushButton*>()) {
    if (candidate->isVisible() && candidate->isEnabled() && !candidate->isDefault()) {
      return candidate;
    }
  }
  return nullptr;
}

// GitHub issue 847 follow-up: a Space pan whose release went to another window ends at the next
// move without the button. Before, the view kept following the bare pointer until a new press.
void ui_filter_dialog_space_pan_lost_release_ends_at_next_hover() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::CanvasWidget* canvas = nullptr;
  const auto original = open_navigation_document(window, canvas);
  if (canvas == nullptr) {
    return;
  }
  const auto first = canvas->selected_document_region();
  bool drove = false;
  DialogChecks checks;
  when_filter_dialog_shows([&](QDialog& dialog) {
    DIALOG_CHECK(checks, process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    const auto warnings = count_lock_warnings(*canvas);
    auto* button = space_key_button(dialog);
    DIALOG_CHECK(checks, button != nullptr);
    if (button == nullptr) {
      dialog.reject();
      return;
    }
    const auto center = canvas->widget_position_for_document_point(kNavigationCenter);

    // Space held in the dialog: the main window's filter has the Hand.
    button->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    hold_key(*button, Qt::Key_Space, Qt::NoModifier, 2);
    auto origin = canvas_origin(*canvas);
    send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(40, 30), Qt::NoButton, Qt::LeftButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin == QPoint(40, 30));
    // The release went elsewhere; the pointer moves on with the button up.
    origin = canvas_origin(*canvas);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(90, 70), Qt::NoButton, Qt::NoButton);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(-30, -20), Qt::NoButton, Qt::NoButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) == origin);
    // Space is still down: the open hand, ready for the next press.
    DIALOG_CHECK(checks, QApplication::overrideCursor() != nullptr &&
                             QApplication::overrideCursor()->shape() == Qt::OpenHandCursor);
    send_key_event(*button, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    DIALOG_CHECK(checks, QApplication::overrideCursor() == nullptr);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(20, 10), Qt::NoButton, Qt::NoButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) == origin);

    // The same with Space held on the canvas itself, and Space pressed again afterwards.
    canvas->setFocus(Qt::MouseFocusReason);
    QApplication::processEvents();
    hold_key(*canvas, Qt::Key_Space, Qt::NoModifier, 2);
    send_mouse(*canvas, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(-40, 20), Qt::NoButton, Qt::LeftButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin == QPoint(-40, 20));
    origin = canvas_origin(*canvas);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(50, 50), Qt::NoButton, Qt::NoButton);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    hold_key(*canvas, Qt::Key_Space, Qt::NoModifier, 1);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(-60, 10), Qt::NoButton, Qt::NoButton);
    send_key_event(*canvas, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    send_mouse(*canvas, QEvent::MouseMove, center + QPoint(30, -40), Qt::NoButton, Qt::NoButton);
    DIALOG_CHECK(checks, canvas_origin(*canvas) == origin);
    DIALOG_CHECK(checks, canvas->selected_document_region() == first);
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    DIALOG_CHECK(checks, *warnings == 0);
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  checks.report();
}

// GitHub issue 847 follow-up (KDE): the press of a Space drag reaches the main window while the
// filter dialog still has the keyboard, and the keyboard follows the click only afterwards. The
// press goes through the window as the window system delivers it (QTest on the window, not
// send_mouse to the canvas), so Qt routes the held moves and the release by its own button state.
// The view pans while the button is held, also once the dialog takes the keyboard back, and
// stops at the release.
void ui_filter_dialog_space_pan_pans_while_held_when_press_reaches_window() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::CanvasWidget* canvas = nullptr;
  const auto original = open_navigation_document(window, canvas);
  if (canvas == nullptr) {
    return;
  }
  const auto first = canvas->selected_document_region();
  bool drove = false;
  DialogChecks checks;
  when_filter_dialog_shows([&](QDialog& dialog) {
    DIALOG_CHECK(checks, process_events_until([&] { return canvas_preview_follows(window, original, first); }, 8000));
    const auto warnings = count_lock_warnings(*canvas);
    auto* button = space_key_button(dialog);
    DIALOG_CHECK(checks, button != nullptr && window.windowHandle() != nullptr);
    if (button == nullptr || window.windowHandle() == nullptr) {
      dialog.reject();
      return;
    }
    dialog.activateWindow();
    button->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    hold_key(*button, Qt::Key_Space, Qt::NoModifier, 2);

    auto* handle = window.windowHandle();
    const auto at = [&](QPoint offset) {
      return window.mapFromGlobal(canvas->mapToGlobal(canvas->widget_position_for_document_point(kNavigationCenter))) +
             offset;
    };
    const auto start = at(QPoint());
    const auto origin_before = canvas_origin(*canvas);
    QCursor::setPos(window.mapToGlobal(start));
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
    // The keyboard follows the click to the main window after the press.
    window.activateWindow();
    canvas->setFocus(Qt::MouseFocusReason);
    QApplication::processEvents();
    QTest::mouseMove(handle, start + QPoint(30, 20));
    QTest::mouseMove(handle, start + QPoint(60, 40));
    QApplication::processEvents();
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin_before == QPoint(60, 40));

    // The dialog takes the keyboard back with the button still held: the drag keeps panning.
    dialog.activateWindow();
    button->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    hold_key(*button, Qt::Key_Space, Qt::NoModifier, 1);
    QTest::mouseMove(handle, start + QPoint(20, 70));
    QApplication::processEvents();
    DIALOG_CHECK(checks, canvas_origin(*canvas) - origin_before == QPoint(20, 70));

    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, start + QPoint(20, 70));
    QApplication::processEvents();
    const auto origin_after = canvas_origin(*canvas);
    QTest::mouseMove(handle, start + QPoint(-40, -30));
    QTest::mouseMove(handle, start + QPoint(70, 10));
    QApplication::processEvents();
    DIALOG_CHECK(checks, canvas_origin(*canvas) == origin_after);
    DIALOG_CHECK(checks, QApplication::overrideCursor() != nullptr &&
                             QApplication::overrideCursor()->shape() == Qt::OpenHandCursor);
    send_key_event(*button, QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, false);
    QTest::mouseMove(handle, start + QPoint(10, 30));
    QApplication::processEvents();
    DIALOG_CHECK(checks, canvas_origin(*canvas) == origin_after);
    DIALOG_CHECK(checks, QApplication::overrideCursor() == nullptr);
    DIALOG_CHECK(checks, canvas->selected_document_region() == first);
    DIALOG_CHECK(checks, !canvas->pointer_gesture_active());
    DIALOG_CHECK(checks, *warnings == 0);
    drove = true;
    dialog.reject();
  });
  MainWindowTestAccess::apply_filter_with_dialog(window, QStringLiteral("patchy.filters.pixelate"));
  QApplication::processEvents();
  CHECK(drove);
  checks.report();
}

}  // namespace

std::vector<patchy::test::TestCase> filter_dialog_selection_tests() {
  return {
      {"ui_filter_dialog_selection_edits_follow_preview_and_apply",
       ui_filter_dialog_selection_edits_follow_preview_and_apply},
      {"ui_filter_dialog_select_commands_preview_and_cancel_keeps_selection",
       ui_filter_dialog_select_commands_preview_and_cancel_keeps_selection},
      {"ui_filter_dialog_held_keys_show_no_lock_warning", ui_filter_dialog_held_keys_show_no_lock_warning},
      {"ui_filter_dialog_space_pan_survives_canvas_focus_loss", ui_filter_dialog_space_pan_survives_canvas_focus_loss},
      {"ui_filter_dialog_marquee_drag_ends_when_its_release_is_lost",
       ui_filter_dialog_marquee_drag_ends_when_its_release_is_lost},
      {"ui_filter_dialog_space_pan_lost_release_ends_at_next_hover",
       ui_filter_dialog_space_pan_lost_release_ends_at_next_hover},
      {"ui_filter_dialog_space_pan_pans_while_held_when_press_reaches_window",
       ui_filter_dialog_space_pan_pans_while_held_when_press_reaches_window},
  };
}
