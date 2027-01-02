// MainWindow::build_menu_bar_actions(): the menu-bar phase of create_actions()
// (File/Edit/Image/Layer/Type/Select/Filter/Plugins/View/Window/Help menus,
// their hotkeys and connections), split out of main_window_actions.cpp along
// with the anonymous-namespace helpers only this phase uses.
// Pure function move; behavior must stay identical, and the construction order
// is load-bearing (see create_actions() for the phase order).

#include "ui/companion_apps.hpp"
#include "ui/hotkey_registry.hpp"
#include "core/layer_alignment.hpp"
#include "core/pixel_buffer.hpp"
#include "filters/filter_registry.hpp"
#include "ui/main_window.hpp"
#include <QClipboard>
#include <QLineEdit>
#include <QMenuBar>
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "filters/gmic/gmic_engine.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/menu_action_gate.hpp"
#include "ui/start_panel.hpp"
#include "ui/main_window_actions_internal.hpp"
#include "ui/ocr_model_download.hpp"

#include "ai/segmentation_engine.hpp"

#include "core/vector_shape.hpp"
#include "core/pixel_depth.hpp"
#include "ui/action_icons.hpp"
#include "ui/icon_theme.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/desktop_only_feature.hpp"
#include "ui/document_float_window.hpp"
#include "ui/color_panel.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/layer_menu_icons.hpp"
#include "ui/pattern_manager_dialog.hpp"
#include "ui/new_document_dialog.hpp"
#include "ui/scanner_import.hpp"
#include "ui/warp_text_dialog.hpp"
#include "ui/command_search.hpp"
#include "ui/quick_mask_trace.hpp"
#include "ui/update_checker.hpp"
#include "ui/zoom_status_bar.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QColor>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFrame>
#include <QEvent>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QHelpEvent>
#include <QImage>
#include <QKeySequence>
#include <QLatin1String>
#include <QList>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSize>
#include <QString>
#include <QStringLiteral>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QWidget>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <qlatin1stringview.h>
#include <tuple>
#include <utility>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

namespace {

void bind_translated_status_tip(QObject* object, const char* source,
                                const char* context = kMainWindowTranslationContext) {
  if (object == nullptr) {
    return;
  }
  object->setProperty(kTranslationContextProperty, QString::fromLatin1(context));
  object->setProperty(kTranslationStatusTipProperty, QString::fromLatin1(source));
}

// Qt's Cocoa plugin merges a menubar item into the application menu when its title starts
// with the translated "About", "Config", "Preference", "Options", "Setting", "Setup", "Quit"
// or "Exit" (the QCocoaMenuItem::sync text heuristic), re-checking on every sync. A submenu
// that flips to merged after a runtime language switch ("Ajustes", "Réglages") leaves its
// QCocoaMenu pointing at a freed NSMenuItem, and the next key-window change crashes in
// setSubmenu: (GitHub issue 29, Qt 6.8.3). Submenus never belong in the app menu, so every
// submenu action opts out; plain actions keep the heuristic. See docs/platform.md.
void exclude_submenus_from_native_menu_roles(QMenu& menu) {
  for (auto* action : menu.actions()) {
    auto* submenu = action->menu();
    if (submenu == nullptr) {
      continue;
    }
    action->setMenuRole(QAction::NoRole);
    exclude_submenus_from_native_menu_roles(*submenu);
  }
}

// Shows one action's tooltip in its menu (QMenu::setToolTipsVisible would show every
// action's, which for most is only its own label), disabled or not.
class ActionToolTipFilter final : public QObject {
 public:
  ActionToolTipFilter(QAction* action, QMenu* menu) : QObject(menu), action_(action), menu_(menu) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == menu_ && event->type() == QEvent::ToolTip && action_ != nullptr) {
      const auto* help = static_cast<QHelpEvent*>(event);
      if (menu_->actionAt(help->pos()) == action_ && !action_->isEnabled()) {
        QToolTip::showText(help->globalPos(), action_->toolTip(), menu_);
        return true;
      }
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QPointer<QAction> action_;
  QMenu* menu_;
};

// One key press toggles a mode once (GitHub issue 437). On a Linux (KDE, ibus) desktop
// a single tap of Q switched Quick Mask on and back off about 40 ms after the canvas
// showed it: one press arriving as two shortcut triggers. On a large image the first
// toggle and its repaint take long enough that the second trigger is handled well
// after the press. A keyboard trigger is dropped when
// - it comes within kWindowMs of the event loop being free again after the previous
//   one (time spent toggling and repainting does not count), or
// - the shortcut key was not released since the previous one (a doubled press), unless
//   kReleaseFallbackMs passed (a release can be lost to another window).
// No deliberate second tap is that fast, and the menu and the toolbox button are not
// affected (they trigger the action directly, not through a Shortcut event). Held keys
// are the action's autoRepeat(false).
class ShortcutDoubleTriggerGuard final : public QObject {
 public:
  static constexpr qint64 kWindowMs = 200;
  static constexpr qint64 kReleaseFallbackMs = 500;

  explicit ShortcutDoubleTriggerGuard(QAction* action) : QObject(action), action_(action) {
    action->installEventFilter(this);
    // Releases of the shortcut key, and the trace, reach the focus widget, not the action.
    qApp->installEventFilter(this);
    connect(action, &QAction::triggered, this, [this] {
      if (!in_shortcut_) {
        quick_mask_trace(QStringLiteral("triggered directly (menu, toolbox button or script)"));
      }
    });
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    const auto type = event->type();
    if (watched == action_ && type == QEvent::Shortcut) {
      return handle_shortcut(event);
    }
    if (type == QEvent::KeyRelease || type == QEvent::KeyPress || type == QEvent::ShortcutOverride) {
      const auto* key_event = static_cast<const QKeyEvent*>(event);
      if (is_shortcut_key(*key_event)) {
        if (type == QEvent::KeyRelease && !key_event->isAutoRepeat()) {
          key_released_ = true;
        }
        if (quick_mask_trace_enabled() && watched == QGuiApplication::focusObject()) {
          trace_key_event(watched, *key_event);
        }
      }
    } else if (type == QEvent::InputMethod && quick_mask_trace_enabled() &&
               watched == QGuiApplication::focusObject()) {
      const auto* im_event = static_cast<const QInputMethodEvent*>(event);
      quick_mask_trace(QStringLiteral("input method event to %1: commit '%2' preedit '%3'")
                           .arg(object_label(watched), im_event->commitString(), im_event->preeditString()));
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  bool handle_shortcut(QEvent* event) {
    const auto since = last_done_.isValid() ? last_done_.elapsed() : -1;
    const bool too_soon = since >= 0 && since < kWindowMs;
    const bool not_released = since >= 0 && !key_released_ && since < kReleaseFallbackMs;
    if (too_soon || not_released) {
      quick_mask_trace(QStringLiteral("shortcut trigger dropped: %1 ms after the previous one finished, key %2")
                           .arg(since)
                           .arg(key_released_ ? QStringLiteral("released") : QStringLiteral("not released")));
      event->accept();
      return true;
    }
    quick_mask_trace(QStringLiteral("shortcut trigger accepted (%1 ms after the previous one)").arg(since));
    key_released_ = false;
    in_shortcut_ = true;
    static_cast<QObject*>(action_)->event(event);
    in_shortcut_ = false;
    last_done_.start();
    // Once the event loop is free again (the repaint usually ran first), the window
    // starts over: a doubled trigger queued behind a slow toggle lands inside it.
    QTimer::singleShot(0, this, [this] { last_done_.start(); });
    return true;
  }

  bool is_shortcut_key(const QKeyEvent& event) const {
    const auto shortcuts = action_->shortcuts();
    return std::any_of(shortcuts.begin(), shortcuts.end(), [&event](const QKeySequence& sequence) {
      return sequence.count() == 1 && sequence[0].key() == event.key();
    });
  }

  static QString object_label(const QObject* object) {
    if (object == nullptr) {
      return QStringLiteral("(none)");
    }
    auto label = QString::fromLatin1(object->metaObject()->className());
    if (!object->objectName().isEmpty()) {
      label += QStringLiteral(" '%1'").arg(object->objectName());
    }
    if (const auto* widget = qobject_cast<const QWidget*>(object); widget != nullptr) {
      label += widget->testAttribute(Qt::WA_InputMethodEnabled) ? QStringLiteral(" (input method on)")
                                                                 : QStringLiteral(" (input method off)");
    }
    return label;
  }

  static void trace_key_event(const QObject* receiver, const QKeyEvent& event) {
    const auto type = event.type() == QEvent::KeyPress    ? QStringLiteral("press")
                      : event.type() == QEvent::KeyRelease ? QStringLiteral("release")
                                                           : QStringLiteral("shortcut override");
    quick_mask_trace(QStringLiteral("key %1%2, time %3, spontaneous %4, to %5")
                         .arg(type, event.isAutoRepeat() ? QStringLiteral(" (auto-repeat)") : QString())
                         .arg(event.timestamp())
                         .arg(event.spontaneous() ? 1 : 0)
                         .arg(object_label(receiver)));
  }

  QAction* action_;
  QElapsedTimer last_done_;
  bool key_released_{true};
  bool in_shortcut_{false};
};

}  // namespace

void MainWindow::build_menu_bar_actions(ActionBuildContext& ctx) {
  auto* file_menu = menuBar()->addMenu(tr("&File"));
  auto* edit_menu = menuBar()->addMenu(tr("&Edit"));
  auto* image_menu = menuBar()->addMenu(tr("&Image"));
  auto* layer_menu = menuBar()->addMenu(tr("&Layer"));
  auto* type_menu = menuBar()->addMenu(tr("&Type"));
  auto* select_menu = menuBar()->addMenu(tr("&Select"));
  auto* filter_menu = menuBar()->addMenu(tr("Filte&r"));
  auto* plugins_menu = menuBar()->addMenu(tr("&Plugins"));
  auto* view_menu = menuBar()->addMenu(tr("&View"));
  auto* window_menu = menuBar()->addMenu(tr("&Window"));
  auto* help_menu = menuBar()->addMenu(tr("&Help"));
  image_menu->setObjectName(QStringLiteral("imageMenu"));
  layer_menu->setObjectName(QStringLiteral("layerMenu"));
  filter_menu->setObjectName(QStringLiteral("filterMenu"));
  bind_action_text(file_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&File"));
  bind_action_text(edit_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Edit"));
  bind_action_text(image_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Image"));
  bind_action_text(layer_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Layer"));
  bind_action_text(type_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Type"));
  bind_action_text(select_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Select"));
  bind_action_text(filter_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Filte&r"));
  bind_action_text(plugins_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Plugins"));
  bind_action_text(view_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&View"));
  bind_action_text(window_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Window"));
  window_menu->setObjectName(QStringLiteral("windowMenu"));
  bind_action_text(help_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Help"));

  auto* new_action = file_menu->addAction(tr("&New"));
  auto* open_action = file_menu->addAction(tr("&Open..."));
  auto* open_clipboard_action = file_menu->addAction(tr("Open from Clip&board"));
  bind_action_text(open_clipboard_action, QT_TR_NOOP("Open from Clip&board"));
  open_clipboard_action->setObjectName(QStringLiteral("fileOpenClipboardAction"));
  open_clipboard_action->setIcon(simple_icon(QStringLiteral("paste")));
  register_hotkey(open_clipboard_action, "file.open_clipboard",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_N));
#ifdef Q_OS_WASM
  // Qt 6.10's browser clipboard is a cache filled by native paste events.
  // This shortcut does not request a fresh browser read; never open stale pixels.
  // Keep the command id registered, as with the other desktop-only commands.
  open_clipboard_action->setVisible(false);
  open_clipboard_action->setEnabled(false);
#else
  // Enabled while the clipboard offers an image, like the New Document dialog's Clipboard
  // card (GitHub issue 218). Kept current from the clipboard's change signal rather than
  // checked when the File menu opens, so opening the menu never waits on the clipboard.
  const auto update_open_clipboard_enabled = [open_clipboard_action] {
    open_clipboard_action->setEnabled(clipboard_offers_image());
  };
  update_open_clipboard_enabled();
  connect(QApplication::clipboard(), &QClipboard::dataChanged, open_clipboard_action, update_open_clipboard_enabled);
  connect(open_clipboard_action, &QAction::triggered, this, [this] {
    if (preview_dialog_edit_locked()) {
      show_preview_dialog_edit_lock_message();
      return;
    }
    const auto* clipboard = QApplication::clipboard();
    create_clipboard_document(clipboard != nullptr ? clipboard->image() : QImage(), tr("New document"));
  });
  // The Home Screen's Clipboard button is this command (GitHub issue 626): same enabled
  // state, same trigger, so the preview-dialog lock and document path stay in one place.
  if (start_panel_ != nullptr) {
    start_panel_->set_clipboard_available(open_clipboard_action->isEnabled());
    connect(open_clipboard_action, &QAction::changed, start_panel_, [this, open_clipboard_action] {
      start_panel_->set_clipboard_available(open_clipboard_action->isEnabled());
    });
    connect(start_panel_, &StartPanel::open_clipboard_requested, open_clipboard_action, &QAction::trigger);
  }
#endif
  // A whole folder of images as tabs (the other half of the PDF round trip: pages
  // exported to a folder come back as one document each).
  auto* open_folder_action = file_menu->addAction(tr("Open Fol&der..."));
  bind_action_text(open_folder_action, QT_TR_NOOP("Open Fol&der..."));
  open_folder_action->setObjectName(QStringLiteral("fileOpenFolderAction"));
  register_hotkey(open_folder_action, "file.open_folder");
  connect(open_folder_action, &QAction::triggered, this, [this] { open_folder(); });
  recent_files_menu_ = file_menu->addMenu(tr("Open &Recent File"));
  recent_files_menu_->setObjectName(QStringLiteral("fileOpenRecentMenu"));
  configure_recent_files_context_menu(recent_files_menu_);
  // A stale filter from a dismissed menu resets before showing again; the focused
  // edit is what routes typed keys into the filter.
  const auto reset_recent_filter = [](const RecentListMenu& ui) {
    if (ui.filter_edit != nullptr) {
      ui.filter_edit->clear();
      ui.filter_edit->setFocus();
    }
  };
  connect(recent_files_menu_, &QMenu::aboutToShow, this,
          [this, reset_recent_filter] {
            refresh_recent_open_marks();  // GitHub issue 787: which rows are open now
            reset_recent_filter(recent_files_list_menu_);
          });
  recent_folders_menu_ = file_menu->addMenu(tr("Open Recent &Folder"));
  recent_folders_menu_->setObjectName(QStringLiteral("fileOpenRecentFolderMenu"));
  configure_recent_files_context_menu(recent_folders_menu_);
  recent_folders_menu_->setProperty(kRecentFoldersMenuProperty, true);
  connect(recent_folders_menu_, &QMenu::aboutToShow, this,
          [this, reset_recent_filter] { reset_recent_filter(recent_folders_list_menu_); });
  connect(file_menu, &QMenu::aboutToShow, this, &MainWindow::refresh_recent_history);
  auto* import_menu = file_menu->addMenu(tr("I&mport"));
  bind_widget_text(import_menu, QT_TR_NOOP("I&mport"));
  import_menu->setObjectName(QStringLiteral("fileImportMenu"));
  // The web build lists the scanner commands too: it cannot reach a scanner, and says so
  // when one is chosen (apply_web_desktop_only_commands below).
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS) || defined(Q_OS_LINUX) || defined(Q_OS_WASM)
#ifdef Q_OS_MACOS
  auto* import_scanner_action = import_menu->addAction(tr("From &Scanner..."));
  bind_action_text(import_scanner_action, QT_TR_NOOP("From &Scanner..."));
#else
  auto* import_scanner_action = import_menu->addAction(tr("From &Scanner or Camera..."));
  bind_action_text(import_scanner_action, QT_TR_NOOP("From &Scanner or Camera..."));
#endif
  import_scanner_action->setObjectName(QStringLiteral("fileImportScannerAction"));
  register_hotkey(import_scanner_action, "file.import_scanner");
  connect(import_scanner_action, &QAction::triggered, this, [this] { import_from_scanner(); });
#ifdef Q_OS_MACOS
  auto* photocopy_action = import_menu->addAction(tr("&Photocopy (Scanner to Printer)..."));
  bind_action_text(photocopy_action, QT_TR_NOOP("&Photocopy (Scanner to Printer)..."));
#else
  auto* photocopy_action = import_menu->addAction(tr("&Photocopy (Scanner or Camera to Printer)..."));
  bind_action_text(photocopy_action, QT_TR_NOOP("&Photocopy (Scanner or Camera to Printer)..."));
#endif
  photocopy_action->setObjectName(QStringLiteral("fileImportPhotocopyAction"));
  register_hotkey(photocopy_action, "file.import_photocopy");
  connect(photocopy_action, &QAction::triggered, this, [this] { photocopy_from_scanner(); });
  auto* divide_scan_action = import_menu->addAction(tr("Scan and &Divide Photos..."));
  bind_action_text(divide_scan_action, QT_TR_NOOP("Scan and &Divide Photos..."));
  divide_scan_action->setObjectName(QStringLiteral("fileImportDivideScannedAction"));
  register_hotkey(divide_scan_action, "file.import_divide_photos");
  connect(divide_scan_action, &QAction::triggered, this, [this] { import_and_divide_from_scanner(); });
  auto* scan_book_action = import_menu->addAction(tr("Scan a &Book to PDF..."));
  bind_action_text(scan_book_action, QT_TR_NOOP("Scan a &Book to PDF..."));
  scan_book_action->setObjectName(QStringLiteral("fileImportScanBookAction"));
  scan_book_action->setMenuRole(QAction::NoRole);
  register_hotkey(scan_book_action, "file.import_scan_book_pdf");
  connect(scan_book_action, &QAction::triggered, this, [this] { import_scan_book_pdf(); });
#endif
  auto* import_sprite_sheet_action = import_menu->addAction(tr("Sprite Sheet to &Layers..."));
  bind_action_text(import_sprite_sheet_action, QT_TR_NOOP("Sprite Sheet to &Layers..."));
  import_sprite_sheet_action->setObjectName(QStringLiteral("fileImportSpriteSheetAction"));
  register_hotkey(import_sprite_sheet_action, "file.import_sprite_sheet");
  connect(import_sprite_sheet_action, &QAction::triggered, this, [this] { import_sprite_sheet(); });
  auto* import_image_sequence_action = import_menu->addAction(tr("&Image Sequence to Layers..."));
  bind_action_text(import_image_sequence_action, QT_TR_NOOP("&Image Sequence to Layers..."));
  import_image_sequence_action->setObjectName(QStringLiteral("fileImportImageSequenceAction"));
  register_hotkey(import_image_sequence_action, "file.import_image_sequence");
  connect(import_image_sequence_action, &QAction::triggered, this, [this] { import_image_sequence(); });
  auto* import_files_as_layers_action = import_menu->addAction(tr("&Files as Layers..."));
  bind_action_text(import_files_as_layers_action, QT_TR_NOOP("&Files as Layers..."));
  import_files_as_layers_action->setObjectName(QStringLiteral("fileImportFilesAsLayersAction"));
  register_hotkey(import_files_as_layers_action, "file.import_files_as_layers");
  connect(import_files_as_layers_action, &QAction::triggered, this, [this] { import_files_as_layers(); });
  register_document_action(import_files_as_layers_action);
  // GitHub issue 619: the File menu is grouped by separators and submenus so it fits a
  // short screen. The commands keep their text, object names and command ids; only
  // where they sit changes.
  file_menu->addSeparator();
  auto* place_menu = file_menu->addMenu(tr("P&lace"));
  bind_widget_text(place_menu, QT_TR_NOOP("P&lace"));
  place_menu->setObjectName(QStringLiteral("filePlaceMenu"));
  place_menu->menuAction()->setMenuRole(QAction::NoRole);
  auto* place_embedded_action = place_menu->addAction(tr("Place &Embedded..."));
  bind_action_text(place_embedded_action, QT_TR_NOOP("Place &Embedded..."));
  place_embedded_action->setObjectName(QStringLiteral("filePlaceEmbeddedAction"));
  register_hotkey(place_embedded_action, "file.place_embedded");
  connect(place_embedded_action, &QAction::triggered, this, [this] { place_embedded_file(); });
  register_document_action(place_embedded_action);
  auto* place_linked_action = place_menu->addAction(tr("Place &Linked..."));
  bind_action_text(place_linked_action, QT_TR_NOOP("Place &Linked..."));
  place_linked_action->setObjectName(QStringLiteral("filePlaceLinkedAction"));
  place_linked_action->setMenuRole(QAction::NoRole);
  register_hotkey(place_linked_action, "file.place_linked");
  connect(place_linked_action, &QAction::triggered, this, [this] { place_linked_file(); });
  register_document_action(place_linked_action);
  file_menu->addSeparator();
  auto* save_action = file_menu->addAction(tr("&Save"));
  auto* save_as_action = file_menu->addAction(tr("Save &As..."));
  // GitHub issue 584: reload the document from its file (F12). Since issue 619's second
  // follow-up it has no File menu row: the document tab's context menu holds it, and the
  // window keeps the action so F12 and Search Commands reach it. Its enabled state follows
  // the active document's file (refresh_revert_action), not just having a document.
  revert_action_ = new QAction(this);
  bind_action_text(revert_action_, QT_TR_NOOP("Re&vert"));
  revert_action_->setObjectName(QStringLiteral("fileRevertAction"));
  revert_action_->setMenuRole(QAction::NoRole);
  register_hotkey(revert_action_, "file.revert", QKeySequence(Qt::Key_F12));
  connect(revert_action_, &QAction::triggered, this, [this] { revert_active_document(); });
  revert_action_->setEnabled(false);
  addAction(revert_action_);
  // In the File menu itself, not in the Export submenu (Seth, October 26, 2026, and twice
  // more for issue 619: it is the export most people use): the web formats with live previews
  // and sizes (docs/web-export.md).
  auto* export_for_web_action = file_menu->addAction(tr("Export for &Web..."));
  bind_action_text(export_for_web_action, QT_TR_NOOP("Export for &Web..."));
  export_for_web_action->setObjectName(QStringLiteral("fileExportForWebAction"));
  export_for_web_action->setMenuRole(QAction::NoRole);
  // Ctrl+Alt+Shift+S, the conventional key for a web export (Qt maps CTRL onto Command on
  // macOS); Export > Flat Image had it until October 26, 2026.
  register_hotkey(export_for_web_action, "file.export_for_web",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_S));
  connect(export_for_web_action, &QAction::triggered, this, [this] { export_for_web(); });
  register_document_action(export_for_web_action);
  // The export commands sit in their own submenu, the way Import does: the verb
  // belongs to the submenu title so no row has to repeat it.
  auto* export_menu = file_menu->addMenu(tr("E&xport"));
  bind_widget_text(export_menu, QT_TR_NOOP("E&xport"));
  export_menu->setObjectName(QStringLiteral("fileExportMenu"));
  auto* export_flat_action = export_menu->addAction(tr("&Flat Image..."));
  // Several open documents, or the top-level groups of this one, as the pages of one
  // PDF (issue 19: heavy print jobs need real pages, not page-per-layer stacks).
  auto* export_multipage_pdf_action = export_menu->addAction(tr("&Multi-Page PDF..."));
  bind_action_text(export_multipage_pdf_action, QT_TR_NOOP("&Multi-Page PDF..."));
  export_multipage_pdf_action->setObjectName(QStringLiteral("fileExportMultiPagePdfAction"));
  register_hotkey(export_multipage_pdf_action, "file.export_multipage_pdf");
  connect(export_multipage_pdf_action, &QAction::triggered, this, [this] { export_multipage_pdf(); });
  register_document_action(export_multipage_pdf_action);
  // The checked open documents as numbered image files in a folder.
  auto* export_documents_folder_action = export_menu->addAction(tr("&Documents to Folder..."));
  bind_action_text(export_documents_folder_action, QT_TR_NOOP("&Documents to Folder..."));
  export_documents_folder_action->setObjectName(QStringLiteral("fileExportDocumentsToFolderAction"));
  register_hotkey(export_documents_folder_action, "file.export_documents_to_folder");
  connect(export_documents_folder_action, &QAction::triggered, this, [this] { export_documents_to_folder(); });
  register_document_action(export_documents_folder_action);
  // One file per artboard of this document (docs/artboards.md).
  auto* export_artboards_action = export_menu->addAction(tr("&Artboards to Files..."));
  bind_action_text(export_artboards_action, QT_TR_NOOP("&Artboards to Files..."));
  export_artboards_action->setObjectName(QStringLiteral("fileExportArtboardsAction"));
  export_artboards_action->setMenuRole(QAction::NoRole);
  register_hotkey(export_artboards_action, "file.export_artboards");
  connect(export_artboards_action, &QAction::triggered, this, [this] { export_artboards_to_files(); });
  register_document_action(export_artboards_action);
  // Above the line: whole documents. Below it: the layers of the active one.
  export_menu->addSeparator();
  auto* export_sprite_sheet_action = export_menu->addAction(tr("Layers as Sprite S&heet..."));
  bind_action_text(export_sprite_sheet_action, QT_TR_NOOP("Layers as Sprite S&heet..."));
  export_sprite_sheet_action->setObjectName(QStringLiteral("fileExportSpriteSheetAction"));
  register_hotkey(export_sprite_sheet_action, "file.export_sprite_sheet");
  connect(export_sprite_sheet_action, &QAction::triggered, this, [this] { export_sprite_sheet(); });
  register_document_action(export_sprite_sheet_action);
  auto* export_image_sequence_action = export_menu->addAction(tr("Layers as Image Se&quence..."));
  bind_action_text(export_image_sequence_action, QT_TR_NOOP("Layers as Image Se&quence..."));
  export_image_sequence_action->setObjectName(QStringLiteral("fileExportImageSequenceAction"));
  register_hotkey(export_image_sequence_action, "file.export_image_sequence");
  connect(export_image_sequence_action, &QAction::triggered, this, [this] { export_image_sequence(); });
  register_document_action(export_image_sequence_action);
  // Stays visible on wasm, unlike the sequence export below: an animation is one file,
  // so the browser handoff is a single download.
  auto* export_animated_gif_action = export_menu->addAction(tr("Layers as Animated &GIF..."));
  bind_action_text(export_animated_gif_action, QT_TR_NOOP("Layers as Animated &GIF..."));
  export_animated_gif_action->setObjectName(QStringLiteral("fileExportAnimatedGifAction"));
  register_hotkey(export_animated_gif_action, "file.export_animated_gif");
  connect(export_animated_gif_action, &QAction::triggered, this, [this] { export_animated_gif(); });
  register_document_action(export_animated_gif_action);
  auto* export_animated_webp_action = export_menu->addAction(tr("Layers as Animated &WebP..."));
  bind_action_text(export_animated_webp_action, QT_TR_NOOP("Layers as Animated &WebP..."));
  export_animated_webp_action->setObjectName(QStringLiteral("fileExportAnimatedWebpAction"));
  export_animated_webp_action->setMenuRole(QAction::NoRole);
  register_hotkey(export_animated_webp_action, "file.export_animated_webp");
  connect(export_animated_webp_action, &QAction::triggered, this, [this] { export_animated_webp(); });
  register_document_action(export_animated_webp_action);
  auto* export_animated_png_action = export_menu->addAction(tr("Layers as Animated &PNG..."));
  bind_action_text(export_animated_png_action, QT_TR_NOOP("Layers as Animated &PNG..."));
  export_animated_png_action->setObjectName(QStringLiteral("fileExportAnimatedPngAction"));
  export_animated_png_action->setMenuRole(QAction::NoRole);
  register_hotkey(export_animated_png_action, "file.export_animated_png");
  connect(export_animated_png_action, &QAction::triggered, this, [this] { export_animated_png(); });
  register_document_action(export_animated_png_action);
  file_menu->addSeparator();
  // File Info sits above Print, as in Photoshop (docs/file-info.md).
  auto* file_info_action = file_menu->addAction(tr("File &Info..."));
  bind_action_text(file_info_action, QT_TR_NOOP("File &Info..."));
  file_info_action->setObjectName(QStringLiteral("fileInfoAction"));
  file_info_action->setMenuRole(QAction::NoRole);
  register_hotkey(file_info_action, "file.file_info", QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_I));
  connect(file_info_action, &QAction::triggered, this, [this] { show_file_info_dialog(); });
  register_document_action(file_info_action);
  // The commands that act on the file's metadata without opening File Info (issue 619).
  auto* metadata_menu = file_menu->addMenu(tr("M&etadata"));
  bind_widget_text(metadata_menu, QT_TR_NOOP("M&etadata"));
  metadata_menu->setObjectName(QStringLiteral("fileMetadataMenu"));
  metadata_menu->menuAction()->setMenuRole(QAction::NoRole);
  // File Info opened on its Watermarks page with the scan already run (docs/watermarks.md);
  // also on the document tab's context menu, for the clicked document.
  auto* scan_watermarks_action = metadata_menu->addAction(tr("Scan for &Watermarks..."));
  bind_action_text(scan_watermarks_action, QT_TR_NOOP("Scan for &Watermarks..."));
  scan_watermarks_action->setObjectName(QStringLiteral("fileScanForWatermarksAction"));
  scan_watermarks_action->setMenuRole(QAction::NoRole);
  register_hotkey(scan_watermarks_action, "file.scan_for_watermarks");
  connect(scan_watermarks_action, &QAction::triggered, this,
          [this] { show_file_info_dialog(/*watermarks_scan*/ true); });
  register_document_action(scan_watermarks_action);
  auto* strip_metadata_action = metadata_menu->addAction(tr("Strip All Metadata..."));
  bind_action_text(strip_metadata_action, QT_TR_NOOP("Strip All Metadata..."));
  strip_metadata_action->setObjectName(QStringLiteral("fileStripMetadataAction"));
  strip_metadata_action->setMenuRole(QAction::NoRole);
  register_hotkey(strip_metadata_action, "file.strip_metadata");
  connect(strip_metadata_action, &QAction::triggered, this, [this] { strip_all_metadata(); });
  register_document_action(strip_metadata_action);
  file_menu->addSeparator();
  auto* page_setup_action = file_menu->addAction(tr("Page Set&up..."));
  auto* print_action = file_menu->addAction(tr("&Print..."));
  // The web build cannot run Open Folder, the scanner imports, Files as Layers, Place
  // Linked, Documents to Folder, Layers as Image Sequence, Page Setup or Print. They stay
  // in the menu and answer with the desktop-only prompt (apply_web_desktop_only_commands
  // at the end of this function; docs/wasm.md says why each cannot run).
  file_menu->addSeparator();
  // File > Scripts: static entries here (hotkeys register once); the script
  // entries themselves rescan on every open (main_window_scripting.cpp).
  scripts_menu_ = file_menu->addMenu(tr("Scrip&ts"));
  scripts_menu_->setObjectName(QStringLiteral("fileScriptsMenu"));
  bind_action_text(scripts_menu_->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scrip&ts"));
  // Display text says Manager; the command id and object name keep the
  // historical "editor" spelling (persisted identifiers, never renamed).
  auto* script_editor_action = scripts_menu_->addAction(tr("Script &Manager..."));
  script_editor_action->setObjectName(QStringLiteral("fileScriptEditorAction"));
  register_hotkey(script_editor_action, "file.scripts.editor");
  connect(script_editor_action, &QAction::triggered, this, [this] { open_script_editor(); });
  bind_action_text(script_editor_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Script &Manager..."));
  auto* browse_scripts_action = scripts_menu_->addAction(tr("&Browse Scripts Folder..."));
  browse_scripts_action->setObjectName(QStringLiteral("fileBrowseScriptsFolderAction"));
  register_hotkey(browse_scripts_action, "file.scripts.browse_folder");
  connect(browse_scripts_action, &QAction::triggered, this, [this] { browse_user_scripts_folder(); });
  bind_action_text(browse_scripts_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Browse Scripts Folder..."));
  // Install a script or script package (docs/scripting-packages.md). Hidden in the web
  // build: its scripts folder lives in the tab's memory and is gone on reload, and the
  // browser fetch is held to other sites' cross-origin rules.
  auto* install_script_url_action = scripts_menu_->addAction(tr("Install Script from &URL..."));
  install_script_url_action->setObjectName(QStringLiteral("fileInstallScriptFromUrlAction"));
  install_script_url_action->setMenuRole(QAction::NoRole);
  register_hotkey(install_script_url_action, "file.scripts.install_from_url");
  connect(install_script_url_action, &QAction::triggered, this, [this] { (void)install_script_from_url(); });
  bind_action_text(install_script_url_action,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Install Script from &URL..."));
  auto* install_script_file_action = scripts_menu_->addAction(tr("Install Script from &File..."));
  install_script_file_action->setObjectName(QStringLiteral("fileInstallScriptFromFileAction"));
  install_script_file_action->setMenuRole(QAction::NoRole);
  register_hotkey(install_script_file_action, "file.scripts.install_from_file");
  connect(install_script_file_action, &QAction::triggered, this, [this] { (void)install_script_from_file(); });
  bind_action_text(install_script_file_action,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Install Script from &File..."));
#ifdef Q_OS_WASM
  install_script_url_action->setVisible(false);
  install_script_file_action->setVisible(false);
#endif
  scripts_menu_->addSeparator();
  connect(scripts_menu_, &QMenu::aboutToShow, this, [this] { rebuild_scripts_menu(); });
  file_menu->addSeparator();
  auto* close_action = file_menu->addAction(tr("&Close"));
  auto* close_all_action = file_menu->addAction(tr("Close All"));
  file_menu->addSeparator();
  // Preferences sits at the end of the Edit menu (issue 619's second follow-up, issue 357);
  // macOS moves it into the app menu by its role.
  auto* preferences_action = new QAction(tr("Prefere&nces..."), this);
  auto* quit_action = file_menu->addAction(tr("&Quit"));
  new_action->setObjectName(QStringLiteral("fileNewAction"));
  open_action->setObjectName(QStringLiteral("fileOpenAction"));
  save_action->setObjectName(QStringLiteral("fileSaveAction"));
  save_as_action->setObjectName(QStringLiteral("fileSaveAsAction"));
  export_flat_action->setObjectName(QStringLiteral("fileExportFlatAction"));
  page_setup_action->setObjectName(QStringLiteral("filePageSetupAction"));
  print_action->setObjectName(QStringLiteral("filePrintAction"));
  close_action->setObjectName(QStringLiteral("fileCloseAction"));
  close_all_action->setObjectName(QStringLiteral("fileCloseAllAction"));
  preferences_action->setObjectName(QStringLiteral("filePreferencesAction"));
  new_action->setIcon(style()->standardIcon(QStyle::SP_FileIcon));
  open_action->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
  save_action->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
  save_as_action->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
  export_flat_action->setIcon(style()->standardIcon(QStyle::SP_DriveHDIcon));
  page_setup_action->setIcon(style()->standardIcon(QStyle::SP_FileDialogDetailedView));
  print_action->setIcon(style()->standardIcon(QStyle::SP_FileDialogContentsView));
  close_action->setIcon(style()->standardIcon(QStyle::SP_DialogCloseButton));
  close_all_action->setIcon(style()->standardIcon(QStyle::SP_DialogCloseButton));
  preferences_action->setIcon(style()->standardIcon(QStyle::SP_FileDialogDetailedView));
  register_hotkey(new_action, "file.new", QKeySequence(Qt::CTRL | Qt::Key_N));
  register_hotkey(open_action, "file.open", QKeySequence(Qt::CTRL | Qt::Key_O));
  register_hotkey(save_action, "file.save", QKeySequence(Qt::CTRL | Qt::Key_S));
  register_hotkey(save_as_action, "file.save_as", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
  register_hotkey(print_action, "file.print", QKeySequence(Qt::CTRL | Qt::Key_P));
  register_hotkey(close_action, "file.close", QKeySequence(Qt::CTRL | Qt::Key_W));
  register_hotkey(close_all_action, "file.close_all", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W));
  // macOS relocation into the app menu (About / Settings… / Quit) happens via the menu
  // roles; Qt ignores the roles everywhere else, so they are set unconditionally.
  preferences_action->setMenuRole(QAction::PreferencesRole);
  quit_action->setMenuRole(QAction::QuitRole);
  register_hotkey(quit_action, "file.quit", QKeySequence(Qt::CTRL | Qt::Key_Q));
  // No default key: Ctrl+Alt+Shift+S moved to File > Export for Web (October 26, 2026).
  register_hotkey(export_flat_action, "file.export_flat");
  register_hotkey(page_setup_action, "file.page_setup");
  // Cmd+, is the universal macOS settings shortcut (Qt maps CTRL to Cmd there);
  // Windows/Linux take Photoshop's Ctrl+K (GitHub issue 144).
  register_hotkey(preferences_action, "file.preferences",
                  platform_hotkey(QKeySequence(Qt::CTRL | Qt::Key_K), QKeySequence(Qt::CTRL | Qt::Key_Comma)));

  connect(new_action, &QAction::triggered, this, [this] { create_new_document(); });
  connect(open_action, &QAction::triggered, this, [this] { open_document(); });
  connect(save_action, &QAction::triggered, this, [this] { save_document(); });
  connect(save_as_action, &QAction::triggered, this, [this] { save_document_as(); });
  connect(export_flat_action, &QAction::triggered, this, [this] { export_flat_image(); });
  connect(page_setup_action, &QAction::triggered, this, [this] { page_setup(); });
  connect(print_action, &QAction::triggered, this, [this] { print_document(); });
  connect(close_action, &QAction::triggered, this, [this] { close_active_document(); });
  connect(close_all_action, &QAction::triggered, this, [this] { close_all_document_tabs(); });
  connect(preferences_action, &QAction::triggered, this, [this] { show_preferences(); });
  // Keyboard Shortcuts (GitHub issue 645): Preferences opened on its Hotkeys page, on
  // Photoshop's Ctrl+Alt+Shift+K (Cmd+Option+Shift+K). A key and a Search Commands entry
  // only, no menu row: File and Edit are long enough (issue 619).
  auto* keyboard_shortcuts_action = new QAction(tr("Keyboard Shortcuts..."), this);
  keyboard_shortcuts_action->setObjectName(QStringLiteral("keyboardShortcutsAction"));
  bind_action_text(keyboard_shortcuts_action, QT_TR_NOOP("Keyboard Shortcuts..."));
  keyboard_shortcuts_action->setMenuRole(QAction::NoRole);
  keyboard_shortcuts_action->setProperty(kWorksWithoutDocumentProperty, true);
  register_hotkey(keyboard_shortcuts_action, "edit.keyboard_shortcuts",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_K));
  connect(keyboard_shortcuts_action, &QAction::triggered, this, [this] { show_hotkey_preferences(); });
  addAction(keyboard_shortcuts_action);
  connect(quit_action, &QAction::triggered, this, &QWidget::close);
  for (auto* action :
       {save_action, save_as_action, export_flat_action, page_setup_action, print_action, close_action, close_all_action}) {
    register_document_action(action);
  }

  undo_action_ = edit_menu->addAction(tr("&Undo"));
  redo_action_ = edit_menu->addAction(tr("&Redo"));
  undo_action_->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
  redo_action_->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
  // Ctrl+Alt+Z is Photoshop's "step backward" muscle memory; Ctrl+Y matches Windows redo.
  register_hotkey(undo_action_, "edit.undo",
                  QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Z)});
  register_hotkey(redo_action_, "edit.redo",
                  QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)});
  connect(undo_action_, &QAction::triggered, this, [this] { undo(); });
  connect(redo_action_, &QAction::triggered, this, [this] { redo(); });
  edit_menu->addSeparator();
  auto* cut_action = edit_menu->addAction(tr("Cu&t"));
  auto* copy_action = edit_menu->addAction(tr("&Copy"));
  auto* copy_merged_action = edit_menu->addAction(tr("Copy Merged"));
  auto* paste_action = edit_menu->addAction(tr("&Paste"));
  auto* paste_in_place_action = edit_menu->addAction(tr("Paste in Place"));
  paste_in_place_action->setObjectName(QStringLiteral("editPasteInPlaceAction"));
  paste_in_place_action->setProperty("patchy.channelViewBlocked", true);
  bind_action_text(paste_in_place_action, QT_TR_NOOP("Paste in Place"));
  auto* transform_action = edit_menu->addAction(tr("Fr&ee Transform..."));
  // Warp lives in Edit > Transform with the other types (GitHub issue 299); its
  // object name and hotkey id are unchanged.
  auto* warp_transform_action = new QAction(tr("Warp"), this);
  bind_action_text(warp_transform_action, QT_TR_NOOP("Warp"));
  cut_action->setObjectName(QStringLiteral("editCutAction"));
  copy_action->setObjectName(QStringLiteral("editCopyAction"));
  copy_merged_action->setObjectName(QStringLiteral("editCopyMergedAction"));
  paste_action->setObjectName(QStringLiteral("editPasteAction"));
  transform_action->setObjectName(QStringLiteral("editFreeTransformAction"));
  free_transform_action_ = transform_action;
  warp_transform_action->setObjectName(QStringLiteral("editWarpTransformAction"));
  cut_action->setIcon(simple_icon(QStringLiteral("CT")));
  copy_action->setIcon(simple_icon(QStringLiteral("CP")));
  copy_merged_action->setIcon(simple_icon(QStringLiteral("CM")));
  paste_action->setIcon(simple_icon(QStringLiteral("paste")));
  paste_in_place_action->setIcon(simple_icon(QStringLiteral("paste")));
  transform_action->setIcon(simple_icon(QStringLiteral("TR")));
  warp_transform_action->setIcon(simple_icon(QStringLiteral("WP")));
  register_hotkey(cut_action, "edit.cut", QKeySequence(Qt::CTRL | Qt::Key_X));
  register_hotkey(copy_action, "edit.copy", QKeySequence(Qt::CTRL | Qt::Key_C));
  register_hotkey(copy_merged_action, "edit.copy_merged", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
  register_hotkey(paste_action, "edit.paste", QKeySequence(Qt::CTRL | Qt::Key_V));
  register_hotkey(paste_in_place_action, "edit.paste_in_place", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
  register_hotkey(transform_action, "edit.free_transform", QKeySequence(Qt::CTRL | Qt::Key_T));
  register_hotkey(warp_transform_action, "edit.warp_transform", QKeySequence());
  connect(cut_action, &QAction::triggered, this, [this] { cut_selection(); });
  connect(copy_action, &QAction::triggered, this, [this] { copy_selection(); });
  connect(copy_merged_action, &QAction::triggered, this, [this] { copy_merged(); });
  auto* copy_svg_action = new QAction(tr("Copy as SVG"), this);
  copy_svg_action->setObjectName(QStringLiteral("editCopySvgAction"));
  copy_svg_action->setProperty("patchy.channelViewBlocked", true);
  copy_svg_action->setStatusTip(tr("Copy the selected layers to the clipboard as SVG"));
  bind_action_text(copy_svg_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Copy as SVG"));
  bind_translated_status_tip(copy_svg_action, "Copy the selected layers to the clipboard as SVG");
  apply_bound_translation(copy_svg_action);
  edit_menu->insertAction(paste_action, copy_svg_action);
  register_hotkey(copy_svg_action, "edit.copy_svg");
  connect(copy_svg_action, &QAction::triggered, this, [this] { copy_as_svg(); });
  register_document_action(copy_svg_action);
  {
    // The whole canvas as every visible layer shows it, whatever is selected; also on the
    // document tab's menu, for the clicked document (docs/document-tabs.md).
    auto* copy_image_action = new QAction(tr("Copy Image to Clipboard"), this);
    copy_image_action->setObjectName(QStringLiteral("editCopyImageToClipboardAction"));
    bind_action_text(copy_image_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Copy Image to Clipboard"));
    bind_translated_status_tip(
        copy_image_action,
        QT_TR_NOOP("Copy the whole image, as all visible layers show it, for pasting into another program"));
    apply_bound_translation(copy_image_action);
    edit_menu->insertAction(paste_action, copy_image_action);
    register_hotkey(copy_image_action, "edit.copy_image_to_clipboard");
    connect(copy_image_action, &QAction::triggered, this, [this] {
      if (has_active_document()) {
        copy_document_image_to_clipboard(session().session_id);
      }
    });
    register_document_action(copy_image_action);
  }
  connect(paste_action, &QAction::triggered, this, [this] { paste_clipboard(); });
  connect(paste_in_place_action, &QAction::triggered, this, [this] { paste_clipboard(true); });
  connect(transform_action, &QAction::triggered, this, [this] { transform_active_layer_dialog(); });
  connect(warp_transform_action, &QAction::triggered, this, [this] { warp_transform_active_layer(); });
  for (auto* action : {cut_action, copy_action, copy_merged_action, paste_action, paste_in_place_action, transform_action,
                       warp_transform_action}) {
    register_document_action(action);
  }
  // Edit > Transform (GitHub issues 225 and 299): each entry starts (or keeps) a
  // Free Transform session in which plain corner and edge drags scale, rotate,
  // skew, distort, or apply perspective (docs/free-transform.md); Warp and Reset
  // Rotation and Skew close the list. The hotkey ids are permanent.
  {
    auto* transform_menu = new QMenu(tr("Transform"), edit_menu);
    bind_widget_text(transform_menu, QT_TR_NOOP("Transform"));
    transform_menu->setObjectName(QStringLiteral("editTransformMenu"));
    edit_menu->addMenu(transform_menu)->setMenuRole(QAction::NoRole);
    struct ModeEntry {
      const char* text;
      const char* object_name;
      const char* hotkey_id;
      CanvasWidget::TransformDistortMode mode;
    };
    for (const auto& entry : {ModeEntry{QT_TR_NOOP("Scale"), "editTransformScaleAction", "edit.transform_scale",
                                        CanvasWidget::TransformDistortMode::Scale},
                              ModeEntry{QT_TR_NOOP("Rotate"), "editTransformRotateAction", "edit.transform_rotate",
                                        CanvasWidget::TransformDistortMode::Rotate},
                              ModeEntry{QT_TR_NOOP("Skew"), "editTransformSkewAction", "edit.transform_skew",
                                        CanvasWidget::TransformDistortMode::Skew},
                              ModeEntry{QT_TR_NOOP("Distort"), "editTransformDistortAction", "edit.transform_distort",
                                        CanvasWidget::TransformDistortMode::Distort},
                              ModeEntry{QT_TR_NOOP("Perspective"), "editTransformPerspectiveAction",
                                        "edit.transform_perspective", CanvasWidget::TransformDistortMode::Perspective}}) {
      auto* action = transform_menu->addAction(tr(entry.text));
      bind_action_text(action, entry.text);
      action->setObjectName(QLatin1String(entry.object_name));
      action->setMenuRole(QAction::NoRole);
      register_hotkey(action, entry.hotkey_id, QKeySequence());
      connect(action, &QAction::triggered, this, [this, mode = entry.mode] { transform_active_layer_mode(mode); });
      register_document_action(action);
      transform_mode_actions_.push_back(action);
    }
    transform_menu->addSeparator();
    transform_menu->addAction(warp_transform_action);
    warp_transform_action->setMenuRole(QAction::NoRole);
    warp_transform_action_ = warp_transform_action;
    // One click, not a session, so it stands apart (docs/free-transform-reset.md).
    transform_menu->addSeparator();
    reset_rotation_skew_action_ = transform_menu->addAction(tr("Reset Rotation and Skew"));
    bind_action_text(reset_rotation_skew_action_, QT_TR_NOOP("Reset Rotation and Skew"));
    reset_rotation_skew_action_->setObjectName(QStringLiteral("editResetRotationSkewAction"));
    reset_rotation_skew_action_->setMenuRole(QAction::NoRole);
    reset_rotation_skew_action_->setProperty("patchy.channelViewBlocked", true);
    register_hotkey(reset_rotation_skew_action_, "edit.reset_rotation_skew", QKeySequence());
    connect(reset_rotation_skew_action_, &QAction::triggered, this, [this] { reset_layer_rotation_and_skew(); });
    register_document_action(reset_rotation_skew_action_);
    connect(transform_menu, &QMenu::aboutToShow, this, [this] { refresh_reset_rotation_skew_action_state(); });
    // The canvas right-click menu's copy (GitHub #842): the same actions, ids and hotkeys.
    canvas_transform_menu_ = new QMenu(tr("Transform"), this);
    bind_widget_text(canvas_transform_menu_, QT_TR_NOOP("Transform"));
    canvas_transform_menu_->setObjectName(QStringLiteral("canvasTransformMenu"));
    canvas_transform_menu_->menuAction()->setMenuRole(QAction::NoRole);
    canvas_transform_menu_->addActions(transform_menu->actions());
    connect(canvas_transform_menu_, &QMenu::aboutToShow, this, [this] { refresh_reset_rotation_skew_action_state(); });
  }
  create_canvas_session_context_actions();
  edit_menu->addSeparator();
  // Select All, Clear Selection, Reselect and Inverse live only in the Select menu (GitHub issue 493).
  auto* select_all_action = new QAction(tr("Select &All"), this);
  auto* clear_selection_action = new QAction(tr("&Clear Selection"), this);
  auto* reselect_action = new QAction(tr("&Reselect"), this);
  auto* inverse_selection_action = new QAction(tr("&Inverse"), this);
  auto* deselect_layers_action = new QAction(tr("Deselect La&yers"), this);
  deselect_layers_action->setObjectName(QStringLiteral("selectDeselectLayersAction"));
  bind_action_text(deselect_layers_action, QT_TR_NOOP("Deselect La&yers"));
  deselect_layers_action->setIcon(simple_icon(QStringLiteral("DL")));
  register_hotkey(deselect_layers_action, "select.deselect_layers");
  connect(deselect_layers_action, &QAction::triggered, this, [this] { deselect_all_layers(); });
  register_document_action(deselect_layers_action);
  // Select > All Layers (GitHub issue 479): Photoshop's Ctrl+Alt+A (Cmd+Option+A).
  auto* select_all_layers_action = new QAction(tr("All Layers"), this);
  select_all_layers_action->setObjectName(QStringLiteral("selectAllLayersAction"));
  bind_action_text(select_all_layers_action, QT_TR_NOOP("All Layers"));
  select_all_layers_action->setMenuRole(QAction::NoRole);
  register_hotkey(select_all_layers_action, "select.all_layers", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A));
  connect(select_all_layers_action, &QAction::triggered, this, [this] { select_all_layers(); });
  register_document_action(select_all_layers_action);
  // Layer Below / Layer Above (GitHub issue 541): Photoshop's Alt+[ and Alt+] (Option on macOS)
  // step the layer selection down or up the panel's rows; Alt+Shift adds the next row instead
  // (window-only, like the blend mode keys). Shift+[ is the main keyboard's { on US layouts:
  // Qt matches that press as Shift+[ (brush.softer relies on the same).
  QList<QAction*> select_layer_step_actions;
  for (const auto& [object_name, text, hotkey_id, key, direction, extend] :
       {std::tuple{"selectLayerBelowAction", QT_TR_NOOP("Layer Below"), "select.layer_below", Qt::Key_BracketLeft,
                   -1, false},
        std::tuple{"selectLayerAboveAction", QT_TR_NOOP("Layer Above"), "select.layer_above", Qt::Key_BracketRight,
                   1, false},
        std::tuple{"selectAddLayerBelowAction", QT_TR_NOOP("Add Layer Below to Selection"),
                   "select.add_layer_below", Qt::Key_BracketLeft, -1, true},
        std::tuple{"selectAddLayerAboveAction", QT_TR_NOOP("Add Layer Above to Selection"),
                   "select.add_layer_above", Qt::Key_BracketRight, 1, true}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id),
                    QKeySequence(extend ? (Qt::ALT | Qt::SHIFT | key) : (Qt::ALT | key)));
    const int step = direction;
    const bool add = extend;
    connect(action, &QAction::triggered, this, [this, step, add] { step_layer_selection(step, add); });
    register_document_action(action);
    if (add) {
      addAction(action);
    } else {
      select_layer_step_actions.append(action);
    }
  }
  // Select Subject / Select Background / Remove Background: automatic selection of the main
  // subject (main_window_ai_selection.cpp). Builds without the subject model leave them out:
  // wasm, a dev tree without scripts/setup-ai-deps, and every build while
  // PATCHY_ENABLE_SELECT_SUBJECT is off (held back pending patent review).
  configure_automatic_selection_models();
  // What a text recognition dialog's Download button runs (ocr_model_download.hpp).
  set_ocr_model_downloader([window = QPointer<MainWindow>(this)](QWidget* parent) {
    if (window == nullptr) {
      return false;
    }
    QString error;
    const bool ok = window->download_ocr_models(&error, parent);
    if (ok) {
      window->statusBar()->showMessage(MainWindow::tr("Downloaded the text recognition models"));
    } else if (!error.isEmpty()) {
      window->show_status_error(MainWindow::tr("The text recognition models could not be downloaded: %1").arg(error));
    }
    return ok;
  });
  const bool automatic_selection = patchy::ai::subject_selection_available();
  select_subject_action_ = new QAction(tr("Select S&ubject"), this);
  select_subject_action_->setObjectName(QStringLiteral("selectSubjectAction"));
  bind_action_text(select_subject_action_, QT_TR_NOOP("Select S&ubject"));
  register_hotkey(select_subject_action_, "select.subject");
  connect(select_subject_action_, &QAction::triggered, this,
          [this] { select_subject(CanvasWidget::SelectionMode::Replace); });
  select_subject_action_->setVisible(automatic_selection);
  select_background_action_ = new QAction(tr("Select &Background"), this);
  select_background_action_->setObjectName(QStringLiteral("selectBackgroundAction"));
  bind_action_text(select_background_action_, QT_TR_NOOP("Select &Background"));
  register_hotkey(select_background_action_, "select.background");
  connect(select_background_action_, &QAction::triggered, this,
          [this] { select_background(CanvasWidget::SelectionMode::Replace); });
  select_background_action_->setVisible(automatic_selection);
  remove_background_action_ = new QAction(tr("Remove Bac&kground"), this);
  remove_background_action_->setObjectName(QStringLiteral("layerRemoveBackgroundAction"));
  bind_action_text(remove_background_action_, QT_TR_NOOP("Remove Bac&kground"));
  register_hotkey(remove_background_action_, "layer.remove_background");
  connect(remove_background_action_, &QAction::triggered, this, [this] { remove_background(); });
  remove_background_action_->setVisible(automatic_selection);
  selection_tool_context_actions_ = {select_subject_action_, select_background_action_, remove_background_action_};
  // Right-click inside a selection: the object inside the selection's bounds. It runs the
  // Object Selection model, so it ships whenever Object Selection does, not with the
  // held-back subject model.
  select_object_action_ = new QAction(tr("Select &Object"), this);
  select_object_action_->setObjectName(QStringLiteral("selectObjectInSelectionAction"));
  bind_action_text(select_object_action_, QT_TR_NOOP("Select &Object"));
  register_hotkey(select_object_action_, "select.object_in_selection");
  connect(select_object_action_, &QAction::triggered, this, [this] {
    // Its first use offers the High Quality model once, like the tool's first activation;
    // the selection is untouched by the offer, so the solve below uses whichever model the
    // answer left in place.
    maybe_offer_high_quality_object_selection_model();
    if (canvas_ != nullptr && canvas_->select_object_in_selection()) {
      statusBar()->showMessage(tr("Selected the object"));
    }
  });
  select_object_action_->setVisible(patchy::ai::segmentation_available());
  quick_mask_action_ = new QAction(tr("Edit in &Quick Mask Mode"), this);
  quick_mask_action_->setObjectName(QStringLiteral("selectQuickMaskAction"));
  quick_mask_action_->setCheckable(true);
  // A framed window half tinted with the mask red; checked, the whole window is
  // tinted (GitHub issue 224). The tool palette footer shows it icon-only.
  quick_mask_action_->setIcon(themed_svg_icon(QStringLiteral("quick-mask"), QStringLiteral("quick-mask-on")));
  bind_action_text(quick_mask_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Edit in &Quick Mask Mode"));
  auto* grow_selection_action = new QAction(tr("&Grow"), this);
  auto* similar_selection_action = new QAction(tr("Simi&lar"), this);
  auto* expand_selection_action = new QAction(tr("&Expand..."), this);
  auto* contract_selection_action = new QAction(tr("Con&tract..."), this);
  auto* border_selection_action = new QAction(tr("&Border..."), this);
  auto* layer_transparency_action = new QAction(tr("Load Layer &Transparency"), this);
  // Edit > Fill... (GitHub issue 530): the Fill dialog over the Fill command's fill_rect path.
  auto* edit_fill_action = edit_menu->addAction(tr("&Fill..."));
  bind_action_text(edit_fill_action, QT_TR_NOOP("&Fill..."));
  edit_fill_action->setObjectName(QStringLiteral("editFillAction"));
  edit_fill_action->setIcon(simple_icon(QStringLiteral("fill")));
  register_hotkey(edit_fill_action, "edit.fill",
                  {QKeySequence(Qt::SHIFT | Qt::Key_Backspace), QKeySequence(Qt::SHIFT | Qt::Key_F5)});
  connect(edit_fill_action, &QAction::triggered, this, [this] { edit_fill_dialog(); });
  register_document_action(edit_fill_action);
  auto* stroke_selection_action = edit_menu->addAction(tr("&Stroke Selection..."));
  // Remove Object: the content-aware exemplar fill of the selection through
  // the Remove Object dialog (Reroll, Tone match, Edge feather;
  // main_window_layer_ops.cpp). Also the first entry of the canvas context
  // menu's selection section and the Patch options bar's button. The
  // nearest-edge mirror has no menu entry (Seth, September 2026: confusing
  // next to this one); it stays as the automatic fallback and the script
  // API's "nearestEdge" method.
  auto* remove_object_action = edit_menu->addAction(tr("Remove &Object..."));
  remove_object_action->setObjectName(QStringLiteral("editRemoveObjectAction"));
  remove_object_action->setIcon(simple_icon(QStringLiteral("RO")));
  register_hotkey(remove_object_action, "edit.remove_object");
  connect(remove_object_action, &QAction::triggered, this, [this] { remove_object_dialog(); });
  // Edit > Find and Replace Text... (GitHub issue 804; docs/text-find-replace.md): searches the
  // text of the document's type layers. The hotkey id is permanent.
  edit_menu->addSeparator();
  auto* find_replace_text_action = edit_menu->addAction(tr("Find and Replace Text..."));
  bind_action_text(find_replace_text_action, QT_TR_NOOP("Find and Replace Text..."));
  find_replace_text_action->setObjectName(QStringLiteral("editFindReplaceTextAction"));
  find_replace_text_action->setMenuRole(QAction::NoRole);
  find_replace_text_action->setIcon(simple_icon(QStringLiteral("search")));
  register_hotkey(find_replace_text_action, "edit.find_replace_text");
  connect(find_replace_text_action, &QAction::triggered, this, [this] { open_find_replace_text_dialog(); });
  register_document_action(find_replace_text_action);
  // Edit > Define New Preset (Seth, October 28, 2026: the Edit menu was too long): the
  // three Define commands in one submenu beside Presets. The actions keep their full
  // names because the shape context menu and the Hotkeys page show the same QActions;
  // their object names and hotkey ids are permanent.
  edit_menu->addSeparator();
  auto* define_menu = new QMenu(tr("Define New Preset"), edit_menu);
  bind_widget_text(define_menu, QT_TR_NOOP("Define New Preset"));
  define_menu->setObjectName(QStringLiteral("editDefineMenu"));
  auto* define_menu_action = edit_menu->addMenu(define_menu);
  define_menu_action->setMenuRole(QAction::NoRole);
  define_menu_action->setProperty(kWorksWithoutDocumentProperty, true);
  auto* define_brush_tip_action = define_menu->addAction(tr("Define Brush Tip from Selection"));
  define_brush_tip_action->setObjectName(QStringLiteral("editDefineBrushTipAction"));
  define_brush_tip_action->setMenuRole(QAction::NoRole);
  register_hotkey(define_brush_tip_action, "edit.define_brush_tip");
  connect(define_brush_tip_action, &QAction::triggered, this, [this] { define_brush_tip_from_selection(); });
  register_document_action(define_brush_tip_action);
  // GitHub issue 747: a pattern from the selection's rectangle or the whole canvas.
  auto* define_pattern_action = define_menu->addAction(tr("Define Pattern..."));
  bind_action_text(define_pattern_action, QT_TR_NOOP("Define Pattern..."));
  define_pattern_action->setObjectName(QStringLiteral("editDefinePatternAction"));
  define_pattern_action->setMenuRole(QAction::NoRole);
  register_hotkey(define_pattern_action, "edit.define_pattern");
  connect(define_pattern_action, &QAction::triggered, this, [this] { define_pattern_from_document(); });
  register_document_action(define_pattern_action);
  auto* define_custom_shape_action =define_menu->addAction(tr("Define Custom Shape from Path"));
  bind_action_text(define_custom_shape_action, QT_TR_NOOP("Define Custom Shape from Path"));
  define_custom_shape_action->setObjectName(QStringLiteral("editDefineCustomShapeAction"));
  define_custom_shape_action->setMenuRole(QAction::NoRole);
  define_custom_shape_action_ = define_custom_shape_action;
  register_hotkey(define_custom_shape_action, "edit.define_custom_shape");
  connect(define_custom_shape_action, &QAction::triggered, this,
          [this] { define_custom_shape_from_path(); });
  register_document_action(define_custom_shape_action);
  // Needs no document (the shape lands in the application library), so it is
  // deliberately not a document action - the Photoshop Shapes-panel import.
  auto* define_custom_shape_svg_action = define_menu->addAction(tr("Define Custom Shape from SVG File"));
  bind_action_text(define_custom_shape_svg_action, QT_TR_NOOP("Define Custom Shape from SVG File"));
  define_custom_shape_svg_action->setObjectName(QStringLiteral("editDefineCustomShapeFromSvgAction"));
  define_custom_shape_svg_action->setMenuRole(QAction::NoRole);
  register_hotkey(define_custom_shape_svg_action, "edit.define_custom_shape_svg");
  connect(define_custom_shape_svg_action, &QAction::triggered, this,
          [this] { define_custom_shape_from_svg_file(); });
  // Edit > Presets (GitHub issues 485 and 486): the preset manager dialogs in
  // one place, from preset_manager_entries(), which the Preferences Presets page
  // reads too. They manage application libraries, so none needs a document.
  // The options bar and Layer Style buttons that open them stay as they are.
  // The hotkey ids are permanent.
  {
    auto* presets_menu = new QMenu(tr("Presets"), edit_menu);
    bind_widget_text(presets_menu, QT_TR_NOOP("Presets"));
    presets_menu->setObjectName(QStringLiteral("editPresetsMenu"));
    auto* presets_menu_action = edit_menu->addMenu(presets_menu);
    presets_menu_action->setMenuRole(QAction::NoRole);
    presets_menu_action->setProperty(kWorksWithoutDocumentProperty, true);
    for (const auto& entry : preset_manager_entries()) {
      if (entry.separator_before) {
        presets_menu->addSeparator();
      }
      auto* action = presets_menu->addAction(tr(entry.text));
      bind_action_text(action, entry.text);
      action->setObjectName(QLatin1String(entry.action_object_name));
      action->setMenuRole(QAction::NoRole);
      action->setProperty(kWorksWithoutDocumentProperty, true);
      register_hotkey(action, entry.hotkey_id, QKeySequence());
      connect(action, &QAction::triggered, this, [this, open = entry.open] { (this->*open)(nullptr); });
    }
  }
  // Edit > Convert to Color Profile (docs/rgb-profiles.md): converts the pixels from the
  // document's RGB profile to another one. Refused in CMYK Proof and Indexed modes.
  edit_menu->addSeparator();
  auto* convert_to_profile_action = edit_menu->addAction(tr("Con&vert to Color Profile..."));
  bind_action_text(convert_to_profile_action, QT_TR_NOOP("Con&vert to Color Profile..."));
  convert_to_profile_action->setObjectName(QStringLiteral("editConvertToProfileAction"));
  register_hotkey(convert_to_profile_action, "edit.convert_to_profile");
  connect(convert_to_profile_action, &QAction::triggered, this, [this] { convert_to_profile_dialog(); });
  register_document_action(convert_to_profile_action);
#ifndef Q_OS_MACOS
  // macOS takes Preferences out of this menu (PreferencesRole), so the line would trail.
  edit_menu->addSeparator();
#endif
  edit_menu->addAction(preferences_action);
  select_all_action->setObjectName(QStringLiteral("editSelectAllAction"));
  clear_selection_action->setObjectName(QStringLiteral("editDeselectAction"));
  reselect_action->setObjectName(QStringLiteral("selectReselectAction"));
  inverse_selection_action->setObjectName(QStringLiteral("selectInverseAction"));
  grow_selection_action->setObjectName(QStringLiteral("selectGrowAction"));
  similar_selection_action->setObjectName(QStringLiteral("selectSimilarAction"));
  expand_selection_action->setObjectName(QStringLiteral("selectExpandAction"));
  contract_selection_action->setObjectName(QStringLiteral("selectContractAction"));
  border_selection_action->setObjectName(QStringLiteral("selectBorderAction"));
  layer_transparency_action->setObjectName(QStringLiteral("selectLayerTransparencyAction"));
  stroke_selection_action->setObjectName(QStringLiteral("editStrokeSelectionAction"));
  select_all_action->setIcon(simple_icon(QStringLiteral("SA")));
  clear_selection_action->setIcon(simple_icon(QStringLiteral("DS")));
  reselect_action->setIcon(simple_icon(QStringLiteral("RS")));
  inverse_selection_action->setIcon(simple_icon(QStringLiteral("INV")));
  grow_selection_action->setIcon(simple_icon(QStringLiteral("GR")));
  similar_selection_action->setIcon(simple_icon(QStringLiteral("SIM")));
  expand_selection_action->setIcon(simple_icon(QStringLiteral("EXP")));
  contract_selection_action->setIcon(simple_icon(QStringLiteral("CTR")));
  border_selection_action->setIcon(simple_icon(QStringLiteral("BD")));
  layer_transparency_action->setIcon(simple_icon(QStringLiteral("AL")));
  stroke_selection_action->setIcon(simple_icon(QStringLiteral("stroke")));
  register_hotkey(select_all_action, "select.all", QKeySequence(Qt::CTRL | Qt::Key_A));
  register_hotkey(clear_selection_action, "select.deselect", QKeySequence(Qt::CTRL | Qt::Key_D));
  register_hotkey(reselect_action, "select.reselect", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
  // Photoshop's Shift+F7 as a second key (GitHub issue 645).
  register_hotkey(inverse_selection_action, "select.inverse",
                  QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), QKeySequence(Qt::SHIFT | Qt::Key_F7)});
  quick_mask_action_->setProperty(
      kActionTooltipDetailProperty,
      QString::fromLatin1(QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                            "Click to toggle Quick Mask. Double-click to open Quick Mask Options.")));
  register_hotkey(quick_mask_action_, "select.quick_mask",
                  QKeySequence(Qt::Key_Q));
  // Holding Q must not flicker the mode, and one press toggles it once (issue 437).
  quick_mask_action_->setAutoRepeat(false);
  new ShortcutDoubleTriggerGuard(quick_mask_action_);
  register_hotkey(grow_selection_action, "select.grow");
  register_hotkey(similar_selection_action, "select.similar");
  register_hotkey(expand_selection_action, "select.expand");
  register_hotkey(contract_selection_action, "select.contract");
  register_hotkey(border_selection_action, "select.border");
  register_hotkey(layer_transparency_action, "select.layer_transparency");
  register_hotkey(stroke_selection_action, "edit.stroke_selection");
  connect(select_all_action, &QAction::triggered, this,
          [this] { canvas_->run_selection_command(tr("Select All"), [this] { canvas_->select_all(); }); });
  connect(clear_selection_action, &QAction::triggered, this,
          [this] { canvas_->run_selection_command(tr("Deselect"), [this] { canvas_->clear_selection(); }); });
  connect(reselect_action, &QAction::triggered, this,
          [this] { canvas_->run_selection_command(tr("Reselect"), [this] { canvas_->reselect(); }); });
  connect(inverse_selection_action, &QAction::triggered, this,
          [this] { canvas_->run_selection_command(tr("Inverse Selection"), [this] { canvas_->invert_selection(); }); });
  connect(quick_mask_action_, &QAction::triggered, this,
          [this] { toggle_quick_mask_mode(); });
  // Grow, Similar and Load Layer Transparency read layer pixels: under a filter dialog's
  // preview the unfiltered ones go back first (prepare_preview_selection_sampling).
  connect(grow_selection_action, &QAction::triggered, this, [this] {
    prepare_preview_selection_sampling();
    canvas_->run_selection_command(tr("Grow Selection"), [this] { canvas_->grow_selection(); });
  });
  connect(similar_selection_action, &QAction::triggered, this, [this] {
    prepare_preview_selection_sampling();
    canvas_->run_selection_command(tr("Select Similar"), [this] { canvas_->select_similar_to_selection(); });
  });
  connect(expand_selection_action, &QAction::triggered, this, [this] { expand_selection_dialog(); });
  connect(contract_selection_action, &QAction::triggered, this, [this] { contract_selection_dialog(); });
  connect(border_selection_action, &QAction::triggered, this, [this] { border_selection_dialog(); });
  connect(layer_transparency_action, &QAction::triggered, this, [this] {
    prepare_preview_selection_sampling();
    select_only_layer_if_none_active();
    canvas_->run_selection_command(tr("Load Layer Transparency"),
                                   [this] { canvas_->select_active_layer_opaque_pixels(); });
  });
  connect(stroke_selection_action, &QAction::triggered, this, [this] { stroke_selection(); });
  // Select > Transform Selection (GitHub issue 323): a Free Transform session on the
  // selection outline itself (docs/free-transform.md). No default key, as in Photoshop.
  auto* transform_selection_action = new QAction(this);
  transform_selection_action->setObjectName(QStringLiteral("selectTransformSelectionAction"));
  transform_selection_action->setMenuRole(QAction::NoRole);
  transform_selection_action->setProperty("patchy.channelViewBlocked", true);
  transform_selection_action->setProperty("patchy.quickMaskBlocked", true);
  bind_action_text(transform_selection_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Trans&form Selection"));
  bind_translated_status_tip(transform_selection_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Scale, rotate or distort the selection outline without moving pixels"));
  apply_bound_translation(transform_selection_action);
  register_hotkey(transform_selection_action, "select.transform_selection");
  connect(transform_selection_action, &QAction::triggered, this, [this] { transform_selection(); });
  register_document_action(transform_selection_action);
  transform_selection_action_ = transform_selection_action;
  // Select > Smooth and Select > Feather (GitHub issue 614, docs/selection-modify.md).
  auto* smooth_selection_action = new QAction(this);
  smooth_selection_action->setObjectName(QStringLiteral("selectSmoothAction"));
  smooth_selection_action->setMenuRole(QAction::NoRole);
  bind_action_text(smooth_selection_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "S&mooth..."));
  bind_translated_status_tip(smooth_selection_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Round off the selection's corners and drop small specks and holes"));
  apply_bound_translation(smooth_selection_action);
  register_hotkey(smooth_selection_action, "select.smooth");
  connect(smooth_selection_action, &QAction::triggered, this, [this] { smooth_selection_dialog(); });
  auto* feather_selection_action = new QAction(this);
  feather_selection_action->setObjectName(QStringLiteral("selectFeatherAction"));
  feather_selection_action->setMenuRole(QAction::NoRole);
  bind_action_text(feather_selection_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Feat&her..."));
  bind_translated_status_tip(feather_selection_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Soften the selection's edge"));
  apply_bound_translation(feather_selection_action);
  register_hotkey(feather_selection_action, "select.feather", QKeySequence(Qt::SHIFT | Qt::Key_F6));
  connect(feather_selection_action, &QAction::triggered, this, [this] { feather_selection_dialog(); });
  // Select > Color Range... (GitHub issue 709, docs/color-range.md). No default key.
  auto* color_range_action = new QAction(this);
  color_range_action->setObjectName(QStringLiteral("selectColorRangeAction"));
  color_range_action->setMenuRole(QAction::NoRole);
  color_range_action->setProperty("patchy.quickMaskBlocked", true);
  bind_action_text(color_range_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Color Ra&nge..."));
  bind_translated_status_tip(color_range_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Select by color: sampled colors, a hue, or highlights, midtones or shadows"));
  apply_bound_translation(color_range_action);
  register_hotkey(color_range_action, "select.color_range");
  connect(color_range_action, &QAction::triggered, this, [this] { color_range_dialog(); });
  register_document_action(color_range_action);
  // Select > Quick Mask Options... (GitHub issue 801 follow-up): which areas the overlay
  // tints, its color and its opacity. The Quick Mask icon's double-click and a button on
  // Preferences > Tools open the same dialog. App-wide settings, so it needs no document
  // and stays available in Quick Mask. No default key; the id is permanent.
  auto* quick_mask_options_action = new QAction(this);
  quick_mask_options_action->setObjectName(QStringLiteral("selectQuickMaskOptionsAction"));
  quick_mask_options_action->setMenuRole(QAction::NoRole);
  bind_action_text(quick_mask_options_action,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Quick Mask O&ptions..."));
  bind_translated_status_tip(quick_mask_options_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Choose which areas Quick Mask tints, and the tint's color and opacity"));
  apply_bound_translation(quick_mask_options_action);
  register_hotkey(quick_mask_options_action, "select.quick_mask_options");
  connect(quick_mask_options_action, &QAction::triggered, this, [this] { quick_mask_options_dialog(); });
  for (auto* action : {select_all_action, clear_selection_action, reselect_action, inverse_selection_action,
                       quick_mask_action_,
                       grow_selection_action, similar_selection_action, expand_selection_action,
                       contract_selection_action, border_selection_action, smooth_selection_action,
                       feather_selection_action, layer_transparency_action,
                       stroke_selection_action, remove_object_action, select_subject_action_,
                       select_background_action_, remove_background_action_, select_object_action_}) {
    register_document_action(action);
  }
  for (auto* action : {select_all_action, clear_selection_action, reselect_action,
                       grow_selection_action, similar_selection_action,
                       expand_selection_action, contract_selection_action,
                       border_selection_action, smooth_selection_action, feather_selection_action,
                       layer_transparency_action,
                       stroke_selection_action, remove_object_action, select_subject_action_,
                       select_background_action_, remove_background_action_, select_object_action_}) {
    action->setProperty("patchy.quickMaskBlocked", true);
  }
  // What the canvas right-click menu grays while it is open (menu_action_gate.hpp): these do
  // nothing without a selection, Reselect nothing until one has been deselected. Their own
  // enabled state stays as it is, for the hotkeys.
  for (auto* action : {clear_selection_action, inverse_selection_action, transform_selection_action,
                       stroke_selection_action, remove_object_action, select_object_action_}) {
    action->setProperty(kActionNeedsSelectionProperty, true);
  }
  reselect_action->setProperty(kActionNeedsReselectProperty, true);
  const auto add_menu_command = [this](QMenu* menu, const char* source, const char* object_name, const char* hotkey_id,
                                       const char* status_source, std::function<void()> handler, bool block_channel_view = true) {
    auto* action = menu->addAction(QString());
    action->setObjectName(QLatin1String(object_name));
    action->setMenuRole(QAction::NoRole);
    action->setProperty("patchy.channelViewBlocked", block_channel_view);
    bind_action_text(action, source);
    bind_translated_status_tip(action, status_source);
    apply_bound_translation(action);
    register_hotkey(action, QString::fromLatin1(hotkey_id));
    connect(action, &QAction::triggered, this, [handler = std::move(handler)] { handler(); });
    register_document_action(action);
    return action;
  };
  select_menu->addAction(select_all_action);
  select_menu->addAction(clear_selection_action);
  select_menu->addAction(reselect_action);
  select_menu->addAction(inverse_selection_action);
  select_menu->addAction(select_all_layers_action);
  select_menu->addAction(deselect_layers_action);
  select_menu->addActions(select_layer_step_actions);
  select_menu->addSeparator();
  select_menu->addAction(select_subject_action_);
  select_menu->addAction(select_background_action_);
  select_menu->addAction(color_range_action);
  select_menu->addSeparator();
  select_menu->addAction(quick_mask_action_);
  select_menu->addAction(quick_mask_options_action);
  select_menu->addSeparator();
  select_menu->addAction(grow_selection_action);
  select_menu->addAction(similar_selection_action);
  // Expand, Contract, Border, Smooth and Feather share Select > Modify, which keeps the
  // Select menu short enough for a small screen (GitHub issue 836). Only the menu place
  // moved: the object names, command ids and keys (Shift+F6 for Feather) stay.
  auto* select_modify_menu = select_menu->addMenu(QString());
  select_modify_menu->setObjectName(QStringLiteral("selectModifyMenu"));
  select_modify_menu->menuAction()->setMenuRole(QAction::NoRole);
  select_modify_menu->menuAction()->setProperty("patchy.quickMaskBlocked", true);
  bind_action_text(select_modify_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Modify"));
  register_document_action(select_modify_menu->menuAction());
  for (auto* action : {expand_selection_action, contract_selection_action, border_selection_action,
                       smooth_selection_action, feather_selection_action}) {
    // A submenu row with a text-heuristic role can be merged into the macOS app menu (issue 29).
    action->setMenuRole(QAction::NoRole);
    select_modify_menu->addAction(action);
  }
  select_menu->addAction(layer_transparency_action);
  save_selection_action_ = add_menu_command(
      select_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Save Selection to Alpha Channel..."), "selectSaveSelectionAction",
      "select.save_selection", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Store the active selection for later use"),
      [this] { if (canvas_ && canvas_->has_selection()) save_selection_as_channel(); }, false);
  load_selection_action_ = add_menu_command(
      select_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Load Selection from Alpha Channel..."), "selectLoadSelectionAction",
      "select.load_selection", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Restore a saved selection or combine it with the current selection"),
      [this] { load_saved_selection_dialog(); }, false);
  connect(select_menu, &QMenu::aboutToShow, this, &MainWindow::refresh_saved_selection_actions);
  select_menu->addSeparator();
  select_menu->addAction(transform_selection_action);
  // Grayed without a selection while the menu is open; the previous state comes back
  // on hide so a bound hotkey is never left disabled by a stale check. The Modify submenu
  // does the same for its own two rows: it opens inside the Select menu, so the state the
  // first of the two saved is the one that comes back, and a later open never saves the
  // grayed state over it.
  const std::pair<QMenu*, QList<QAction*>> needs_selection_menus[] = {
      {select_menu, {transform_selection_action, smooth_selection_action, feather_selection_action}},
      {select_modify_menu, {smooth_selection_action, feather_selection_action}},
  };
  for (const auto& [menu, needs_selection_actions] : needs_selection_menus) {
    connect(menu, &QMenu::aboutToShow, this, [this, needs_selection_actions = needs_selection_actions] {
      for (auto* action : needs_selection_actions) {
        const auto saved = action->property("patchy.enabledBeforeMenu");
        const bool before = saved.isValid() ? saved.toBool() : action->isEnabled();
        action->setProperty("patchy.enabledBeforeMenu", before);
        action->setEnabled(before && canvas_ != nullptr && canvas_->has_selection());
      }
    });
    connect(menu, &QMenu::aboutToHide, this, [needs_selection_actions = needs_selection_actions] {
      for (auto* action : needs_selection_actions) {
        const auto before = action->property("patchy.enabledBeforeMenu");
        if (before.isValid()) {
          action->setEnabled(before.toBool());
          action->setProperty("patchy.enabledBeforeMenu", QVariant());
        }
      }
    });
  }
  select_menu->addAction(stroke_selection_action);
  select_menu->addAction(remove_object_action);

  // The Layer menu groups the new-layer, mask, and arrange sets into submenus
  // so the whole menu fits a short browser viewport in the wasm build;
  // ui_main_window_renders_color_controls bounds its direct row count. The
  // Layer Mask submenu mirrors the layer context menu's order and separators.
  auto* layer_new_menu = new QMenu(tr("&New"), layer_menu);
  layer_new_menu->setObjectName(QStringLiteral("layerNewMenu"));
  // New Layer... asks for the name, clipping, color, mode and opacity first (GitHub issue 275);
  // New Layer adds one at once.
  auto* add_layer_dialog_action = layer_new_menu->addAction(tr("New &Layer..."));
  add_layer_dialog_action->setObjectName(QStringLiteral("layerNewWithDialogAction"));
  add_layer_dialog_action->setMenuRole(QAction::NoRole);
  add_layer_dialog_action->setIcon(simple_icon(QStringLiteral("new")));
  bind_action_text(add_layer_dialog_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "New &Layer..."));
  bind_translated_status_tip(add_layer_dialog_action,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Add a layer, choosing its name, color, mode and opacity first"));
  apply_bound_translation(add_layer_dialog_action);
  register_hotkey(add_layer_dialog_action, "layer.new_with_dialog", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
  connect(add_layer_dialog_action, &QAction::triggered, this, [this] { add_layer_with_dialog(); });
  register_document_action(add_layer_dialog_action);
  auto* add_layer_action = layer_new_menu->addAction(tr("&New Layer"));
  auto* add_folder_action = layer_new_menu->addAction(tr("New &Folder"));
  auto* ungroup_action = layer_new_menu->addAction(tr("Ungroup Layers"));
  ungroup_action->setObjectName(QStringLiteral("layerUngroupAction"));
  ungroup_action->setProperty("patchy.channelViewBlocked", true);
  ungroup_action->setStatusTip(tr("Release the selected folder's layers into their parent"));
  bind_action_text(ungroup_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Ungroup Layers"));
  bind_translated_status_tip(ungroup_action, "Release the selected folder's layers into their parent");
  apply_bound_translation(ungroup_action);
  register_hotkey(ungroup_action, "layer.ungroup", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));
  connect(ungroup_action, &QAction::triggered, this, [this] { ungroup_selected_layers(); });
  register_document_action(ungroup_action);
  layer_new_menu->addSeparator();
  auto* layer_via_copy_action = layer_new_menu->addAction(tr("Layer Via &Copy"));
  auto* layer_via_cut_action = layer_new_menu->addAction(tr("Layer Via Cu&t"));
  layer_new_menu->addSeparator();
  // Inside the New submenu (it makes layers from the current one, like Layer
  // Via Copy) so the Layer menu keeps its wasm-viewport row bound.
  auto* trace_image_action = layer_new_menu->addAction(tr("Trace Image to Shapes..."));
  layer_trace_image_action_ = trace_image_action;  // the Layers panel context menu reuses it
  trace_image_action->setObjectName(QStringLiteral("layerTraceImageAction"));
  trace_image_action->setProperty("patchy.channelViewBlocked", true);
  trace_image_action->setIcon(simple_icon(QStringLiteral("trace-image")));
  trace_image_action->setStatusTip(tr("Convert the pixel layer into editable shape layers, one per color"));
  bind_action_text(trace_image_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Trace Image to Shapes..."));
  bind_translated_status_tip(trace_image_action,
                             "Convert the pixel layer into editable shape layers, one per color");
  apply_bound_translation(trace_image_action);
  refresh_action_tooltip(trace_image_action);
  register_hotkey(trace_image_action, "layer.trace_image_to_shapes",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_T));
  connect(trace_image_action, &QAction::triggered, this, [this] { trace_image_to_shapes(); });
  register_document_action(trace_image_action);
  // Artboards (docs/artboards.md), in New like Photoshop's Layer > New > Artboard.
  layer_new_menu->addSeparator();
  add_menu_command(layer_new_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Artboard..."), "layerNewArtboardAction",
                   "layer.new_artboard", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Add an artboard beside the others"),
                   [this] { new_artboard(); });
  add_menu_command(layer_new_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Artboard from &Group"),
                   "layerArtboardFromGroupAction", "layer.artboard_from_group",
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Make the selected top-level group an artboard around its content"),
                   [this] { artboard_from_group(); });
  add_menu_command(layer_new_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Artboard from Layer&s..."),
                   "layerArtboardFromLayersAction", "layer.artboard_from_layers",
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Put the selected layers on a new artboard around them"),
                   [this] { artboard_from_layers(); });
  add_menu_command(layer_new_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Convert Artboard to Gr&oup"),
                   "layerArtboardToGroupAction", "layer.artboard_to_group",
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Turn the selected artboard into a plain group, keeping its layers"),
                   [this] { convert_artboard_to_group(); });
  auto* new_adjustment_layer_menu = new QMenu(tr("New &Adjustment Layer"), layer_menu);
  new_adjustment_layer_menu->setObjectName(QStringLiteral("layerNewAdjustmentMenu"));
  populate_new_adjustment_layer_menu(new_adjustment_layer_menu, QStringLiteral("layerNew"));
  auto* new_fill_layer_menu = new QMenu(tr("New F&ill Layer"), layer_menu);
  new_fill_layer_menu->setObjectName(QStringLiteral("layerNewFillMenu"));
  populate_new_fill_layer_menu(new_fill_layer_menu, QStringLiteral("layerNew"));
  auto* layer_mask_menu = new QMenu(tr("Layer Mask"), layer_menu);
  layer_mask_menu->setObjectName(QStringLiteral("layerMaskMenu"));
  auto* add_mask_action = layer_mask_menu->addAction(tr("Add Layer &Mask"));
  // Select Subject applied as a layer mask (main_window_ai_selection.cpp); hidden without the models.
  layer_mask_menu->addAction(remove_background_action_);
  edit_layer_mask_action_ = layer_mask_menu->addAction(tr("&Edit Layer Mask"));
  const auto edit_active_mask_properties = [this](bool vector_mask) {
    if (has_active_document()) {
      if (const auto id = std::as_const(document()).active_layer_id()) {
        edit_layer_mask_properties(*id, vector_mask);
      }
    }
  };
  layer_mask_properties_action_ = add_menu_command(
      layer_mask_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Mask Properties..."),
      "layerMaskPropertiesAction", "layer.mask_properties",
      QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Adjust the density and feather of the layer mask"),
      [edit_active_mask_properties] { edit_active_mask_properties(false); });
  mask_overlay_action_ = layer_mask_menu->addAction(tr("Show Mask &Overlay"));
  view_layer_mask_action_ = layer_mask_menu->addAction(tr("View Layer Mask"));
  layer_mask_menu->addSeparator();
  link_layer_mask_action_ = layer_mask_menu->addAction(tr("&Link Layer Mask"));
  disable_layer_mask_action_ = layer_mask_menu->addAction(tr("Di&sable Layer Mask"));
  invert_layer_mask_action_ = layer_mask_menu->addAction(tr("&Invert Layer Mask"));
  layer_mask_menu->addSeparator();
  apply_layer_mask_action_ = layer_mask_menu->addAction(tr("&Apply Layer Mask"));
  delete_layer_mask_action_ = layer_mask_menu->addAction(tr("&Delete Layer Mask"));
  layer_clipping_mask_action_ = new QAction(tr("Create Clipping Mask"), layer_menu);
  bind_action_text(layer_clipping_mask_action_, QT_TR_NOOP("Create Clipping Mask"));
  auto* vector_mask_menu = new QMenu(tr("&Vector Mask"), layer_menu);
  vector_mask_menu->setObjectName(QStringLiteral("layerVectorMaskMenu"));
  populate_vector_mask_menu(vector_mask_menu, QStringLiteral("layer"));
  vector_mask_properties_action_ = add_menu_command(
      vector_mask_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Mask Properties..."),
      "layerVectorMaskPropertiesAction", "layer.vector_mask_properties",
      QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Adjust the density and feather of the vector mask"),
      [edit_active_mask_properties] { edit_active_mask_properties(true); });
  // Layer > Fill and Adjustment Layer (GitHub issue 627): the text names the layer kind beside
  // Fill Layer Settings...; the object name and the layer.edit_adjustment id stay.
  auto* edit_adjustment_action = new QAction(tr("&Adjustment Layer Settings..."), layer_menu);
  layer_blending_options_action_ = new QAction(tr("Edit Layer &Styles..."), layer_menu);
  layer_style_presets_action_ = new QAction(tr("Style Presets..."), this);
  layer_copy_style_action_ = new QAction(tr("Copy Layer Styles"), this);
  layer_paste_style_action_ = new QAction(tr("Paste Layer Styles"), this);
  layer_delete_style_action_ = new QAction(tr("Delete Layer Styles"), this);
  layer_rasterize_action_ = new QAction(tr("Rasterize"), this);
  layer_rasterize_layer_style_action_ = new QAction(tr("Rasterize (including layer style)"), this);
  layer_convert_smart_object_action_ = new QAction(tr("Convert to Smart Object"), this);
  bind_action_text(layer_convert_smart_object_action_, QT_TR_NOOP("Convert to Smart Object"));
  layer_smart_object_edit_action_ = new QAction(tr("Edit Smart Object Contents"), this);
  bind_action_text(layer_smart_object_edit_action_, QT_TR_NOOP("Edit Smart Object Contents"));
  layer_smart_object_replace_action_ = new QAction(tr("Replace Smart Object Contents..."), this);
  bind_action_text(layer_smart_object_replace_action_, QT_TR_NOOP("Replace Smart Object Contents..."));
  layer_smart_object_export_action_ = new QAction(tr("Export Smart Object Contents..."), this);
  bind_action_text(layer_smart_object_export_action_, QT_TR_NOOP("Export Smart Object Contents..."));
  layer_smart_object_via_copy_action_ = new QAction(tr("New Smart Object via Copy"), this);
  bind_action_text(layer_smart_object_via_copy_action_, QT_TR_NOOP("New Smart Object via Copy"));
  layer_smart_object_update_action_ = new QAction(tr("Update Smart Object Content"), this);
  bind_action_text(layer_smart_object_update_action_, QT_TR_NOOP("Update Smart Object Content"));
  layer_smart_object_relink_action_ = new QAction(tr("Relink to File..."), this);
  bind_action_text(layer_smart_object_relink_action_, QT_TR_NOOP("Relink to File..."));
  layer_smart_object_embed_action_ = new QAction(tr("Embed Linked Smart Object"), this);
  bind_action_text(layer_smart_object_embed_action_, QT_TR_NOOP("Embed Linked Smart Object"));
  // The same operation as Rasterize, named so people who don't know the term can
  // still find "make this a plain layer again" where they look for it.
  layer_smart_object_to_normal_action_ = new QAction(tr("Convert to Normal Layer (Rasterize)"), this);
  bind_action_text(layer_smart_object_to_normal_action_, QT_TR_NOOP("Convert to Normal Layer (Rasterize)"));
  // Photoshop's Convert to Layers: the contents' own layers replace the Smart Object.
  layer_smart_object_to_layers_action_ = new QAction(tr("Convert to Layers"), this);
  bind_action_text(layer_smart_object_to_layers_action_, QT_TR_NOOP("Convert to Layers"));
  auto* layer_smart_objects_menu = new QMenu(tr("Smart Objects"), layer_menu);
  layer_smart_objects_menu->setObjectName(QStringLiteral("layerSmartObjectsMenu"));
  layer_smart_objects_menu->addAction(layer_convert_smart_object_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_edit_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_replace_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_update_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_relink_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_embed_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_export_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_via_copy_action_);
  layer_smart_objects_menu->addSeparator();
  layer_smart_objects_menu->addAction(layer_smart_object_to_layers_action_);
  layer_smart_objects_menu->addAction(layer_smart_object_to_normal_action_);
  connect(layer_smart_objects_menu, &QMenu::aboutToShow, this, [this] { refresh_smart_object_action_states(); });
  // The canvas right-click menu's copy (desk card local-101): the same actions without
  // Convert to Smart Object, which that menu lists by itself on a layer that is not one.
  canvas_smart_objects_menu_ = new QMenu(tr("Smart Objects"), this);
  canvas_smart_objects_menu_->setObjectName(QStringLiteral("canvasSmartObjectsMenu"));
  bind_action_text(canvas_smart_objects_menu_->menuAction(),
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Smart Objects"));
  canvas_smart_objects_menu_->menuAction()->setMenuRole(QAction::NoRole);
  for (auto* action : layer_smart_objects_menu->actions()) {
    if (action != layer_convert_smart_object_action_) {
      canvas_smart_objects_menu_->addAction(action);
    }
  }
  connect(canvas_smart_objects_menu_, &QMenu::aboutToShow, this, [this] { refresh_smart_object_action_states(); });
  // Commands on existing shapes (docs/vector-commands-shapes.md). A submenu keeps the
  // Layer menu inside its wasm-viewport row bound.
  auto* layer_shape_menu = new QMenu(tr("Shape"), layer_menu);
  layer_shape_menu->setObjectName(QStringLiteral("layerShapeMenu"));
  bind_widget_text(layer_shape_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Shape"));
  layer_shape_appearance_action_ = layer_shape_menu->addAction(tr("Shape Appearance..."));
  layer_shape_appearance_action_->setObjectName(QStringLiteral("layerShapeAppearanceAction"));
  layer_shape_appearance_action_->setProperty("patchy.channelViewBlocked", true);
  layer_shape_appearance_action_->setStatusTip(tr("Edit the active shape layer's fill, stroke, opacity, and edge"));
  bind_action_text(layer_shape_appearance_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Shape Appearance..."));
  bind_translated_status_tip(layer_shape_appearance_action_,
                             "Edit the active shape layer's fill, stroke, opacity, and edge");
  apply_bound_translation(layer_shape_appearance_action_);
  register_hotkey(layer_shape_appearance_action_, "layer.shape_appearance");
  connect(layer_shape_appearance_action_, &QAction::triggered, this, [this] { edit_active_shape_appearance(); });
  register_document_action(layer_shape_appearance_action_);
  layer_shape_appearance_action_->setEnabled(false);
  // The fill and stroke of one shape onto others (#839); the layer context menu's Shape
  // Attributes submenu holds the same two actions.
  layer_copy_shape_attributes_action_ = add_menu_command(
      layer_shape_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Copy Shape Attributes"),
      "layerCopyShapeAttributesAction", "layer.copy_shape_attributes",
      QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Take the active shape's fill and stroke to put on other shapes"),
      [this] { copy_shape_attributes(); });
  layer_paste_shape_attributes_action_ = add_menu_command(
      layer_shape_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Paste Shape Attributes"),
      "layerPasteShapeAttributesAction", "layer.paste_shape_attributes",
      QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Give the selected shapes the copied fill and stroke"),
      [this] { paste_shape_attributes(); });
  layer_copy_shape_attributes_action_->setEnabled(false);
  layer_paste_shape_attributes_action_->setEnabled(false);
  layer_shape_menu->addSeparator();
  path_simplify_action_ = layer_shape_menu->addAction(tr("Simplify Path..."));
  path_simplify_action_->setObjectName(QStringLiteral("pathSimplifyAction"));
  path_simplify_action_->setProperty("patchy.channelViewBlocked", true);
  path_simplify_action_->setStatusTip(tr("Refit the targeted path with fewer points"));
  bind_action_text(path_simplify_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Simplify Path..."));
  bind_translated_status_tip(path_simplify_action_, "Refit the targeted path with fewer points");
  apply_bound_translation(path_simplify_action_);
  register_hotkey(path_simplify_action_, "path.simplify");
  connect(path_simplify_action_, &QAction::triggered, this, [this] { simplify_target_path(); });
  register_document_action(path_simplify_action_);
  layer_shape_menu->addSeparator();
  struct CombineEntry {
    const char* text;
    const char* object_name;
    const char* hotkey_id;
    patchy::PathCombineOp op;
  };
  const CombineEntry combine_entries[] = {
      {QT_TR_NOOP("Unite Shapes"), "layerCombineUniteAction", "layer.combine_unite", patchy::PathCombineOp::Add},
      {QT_TR_NOOP("Subtract Front Shape"), "layerCombineSubtractAction", "layer.combine_subtract",
       patchy::PathCombineOp::Subtract},
      {QT_TR_NOOP("Intersect Shapes"), "layerCombineIntersectAction", "layer.combine_intersect",
       patchy::PathCombineOp::Intersect},
      {QT_TR_NOOP("Exclude Overlapping Shapes"), "layerCombineExcludeAction", "layer.combine_exclude",
       patchy::PathCombineOp::Xor},
  };
  for (std::size_t i = 0; i < 4; ++i) {
    const auto& entry = combine_entries[i];
    auto* action = layer_shape_menu->addAction(tr(entry.text));
    action->setObjectName(QLatin1String(entry.object_name));
    action->setProperty("patchy.channelViewBlocked", true);
    bind_action_text(action, entry.text);
    register_hotkey(action, QLatin1String(entry.hotkey_id));
    const auto op = entry.op;
    connect(action, &QAction::triggered, this, [this, op] { combine_selected_shape_layers(op); });
    register_document_action(action);
    action->setEnabled(false);
    layer_combine_actions_[i] = action;
  }
  // Merge Shapes after the combine commands, then the point and component commands (GitHub #555).
  create_path_component_actions(layer_shape_menu);
  auto* duplicate_layer_action = new QAction(tr("&Duplicate Layer"), layer_menu);
  auto* merge_visible_action = new QAction(tr("Merge &Visible to New Layer (Copy)"), layer_menu);
  merge_visible_action->setObjectName(QStringLiteral("layerMergeVisibleAction"));
  // Photoshop's Merge Visible, in place (GitHub issue 294), above Merge Down.
  layer_merge_visible_layers_action_ = new QAction(tr("&Merge Visible"), layer_menu);
  layer_merge_visible_layers_action_->setObjectName(QStringLiteral("layerMergeVisibleLayersAction"));
  layer_merge_visible_layers_action_->setMenuRole(QAction::NoRole);
  layer_merge_visible_layers_action_->setIcon(simple_icon(QStringLiteral("merge")));
  bind_action_text(layer_merge_visible_layers_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Merge Visible"));
  bind_translated_status_tip(layer_merge_visible_layers_action_,
                             QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                               "Merge every visible layer into one, keeping the hidden layers"));
  apply_bound_translation(layer_merge_visible_layers_action_);
  register_hotkey(layer_merge_visible_layers_action_, "layer.merge_visible_in_place",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
  connect(layer_merge_visible_layers_action_, &QAction::triggered, this, [this] { merge_visible_layers(); });
  register_document_action(layer_merge_visible_layers_action_);
  connect(layer_menu, &QMenu::aboutToShow, this, [this] { refresh_merge_visible_action_state(); });
  auto* merge_down_action = new QAction(tr("Merge &Down"), layer_menu);
  merge_down_action->setObjectName(QStringLiteral("layerMergeDownAction"));
  auto* rename_layer_action = new QAction(tr("&Rename Layer..."), layer_menu);
  rename_layer_action->setObjectName(QStringLiteral("layerRenameAction"));
  // Layer color labels (GitHub issue 244), Photoshop's lclr indices in order.
  layer_color_menu_ = new QMenu(tr("Color"), layer_menu);
  layer_color_menu_->setObjectName(QStringLiteral("layerColorMenu"));
  bind_widget_text(layer_color_menu_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Color"));
  layer_color_menu_->menuAction()->setMenuRole(QAction::NoRole);
  populate_layer_color_actions(layer_color_menu_);
  connect(layer_color_menu_, &QMenu::aboutToShow, this, [this] { refresh_layer_color_action_states(); });
  // Hide Layers / Show Layers (GitHub issue 546): the selected layers' eyes as one command; the
  // text follows the selection. Ctrl+, on Windows and Linux; macOS keeps Cmd+, for Preferences.
  layer_toggle_visibility_action_ = new QAction(tr("&Hide Layers"), layer_menu);
  layer_toggle_visibility_action_->setObjectName(QStringLiteral("layerToggleVisibilityAction"));
  bind_action_text(layer_toggle_visibility_action_, QT_TR_NOOP("&Hide Layers"));
  layer_toggle_visibility_action_->setMenuRole(QAction::NoRole);
  register_hotkey(layer_toggle_visibility_action_, "layer.toggle_visibility",
                  platform_hotkeys({QKeySequence(Qt::CTRL | Qt::Key_Comma)}, {}));
  connect(layer_toggle_visibility_action_, &QAction::triggered, this, [this] { toggle_selected_layers_visibility(); });
  register_document_action(layer_toggle_visibility_action_);
  connect(layer_menu, &QMenu::aboutToShow, this, [this] { refresh_layer_visibility_action_text(); });
  // Show All Layers (GitHub issue 550): the eye menu's command on Ctrl+Alt+, (Cmd+Option+, on
  // macOS), every depth, outside history like the eye.
  auto* show_all_layers_action = new QAction(tr("Sh&ow All Layers"), layer_menu);
  show_all_layers_action->setObjectName(QStringLiteral("layerShowAllLayersAction"));
  bind_action_text(show_all_layers_action, QT_TR_NOOP("Sh&ow All Layers"));
  show_all_layers_action->setMenuRole(QAction::NoRole);
  register_hotkey(show_all_layers_action, "layer.show_all_layers", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Comma));
  connect(show_all_layers_action, &QAction::triggered, this, [this] { set_all_layers_visible(true); });
  register_document_action(show_all_layers_action);
  // Lock Layers... (GitHub issue 544): every lock of the selection in one dialog, Ctrl+/ ("/"
  // alone stays Lock Transparent Pixels).
  auto* lock_layers_action = new QAction(tr("&Lock Layers..."), layer_menu);
  lock_layers_action->setObjectName(QStringLiteral("layerLockLayersAction"));
  bind_action_text(lock_layers_action, QT_TR_NOOP("&Lock Layers..."));
  lock_layers_action->setMenuRole(QAction::NoRole);
  register_hotkey(lock_layers_action, "layer.lock_layers", QKeySequence(Qt::CTRL | Qt::Key_Slash));
  connect(lock_layers_action, &QAction::triggered, this, [this] { show_layer_locks_dialog(); });
  register_document_action(lock_layers_action);
  auto* delete_layer_action = new QAction(tr("Delete La&yer"), layer_menu);
  auto* fill_layer_action = new QAction(tr("&Fill Layer / Selection"), layer_menu);
  auto* fill_background_action = new QAction(tr("Fill With &Background Color"), layer_menu);
  auto* clear_layer_action = new QAction(tr("&Clear Layer / Selection"), layer_menu);
  auto* layer_arrange_menu = new QMenu(tr("Arran&ge"), layer_menu);
  layer_arrange_menu->setObjectName(QStringLiteral("layerArrangeMenu"));
  // Bring to Front / Send to Back (GitHub issue 468) on Photoshop's Shift+Ctrl+] and [; its
  // Ctrl+] and [ stay Image > Rotate, so Move Layer Up / Down keep no default key.
  layer_bring_to_front_action_ = layer_arrange_menu->addAction(tr("Bring to &Front"));
  layer_bring_to_front_action_->setObjectName(QStringLiteral("layerBringToFrontAction"));
  layer_bring_to_front_action_->setMenuRole(QAction::NoRole);
  bind_action_text(layer_bring_to_front_action_, QT_TR_NOOP("Bring to &Front"));
  bind_translated_status_tip(layer_bring_to_front_action_,
                             QT_TR_NOOP("Move the selected layers to the top of their folder"));
  apply_bound_translation(layer_bring_to_front_action_);
  auto* layer_up_action = layer_arrange_menu->addAction(tr("Move Layer &Up"));
  auto* layer_down_action = layer_arrange_menu->addAction(tr("Move Layer &Down"));
  layer_up_action->setObjectName(QStringLiteral("layerMoveUpAction"));
  layer_down_action->setObjectName(QStringLiteral("layerMoveDownAction"));
  layer_send_to_back_action_ = layer_arrange_menu->addAction(tr("Send to &Back"));
  layer_send_to_back_action_->setObjectName(QStringLiteral("layerSendToBackAction"));
  layer_send_to_back_action_->setMenuRole(QAction::NoRole);
  bind_action_text(layer_send_to_back_action_, QT_TR_NOOP("Send to &Back"));
  bind_translated_status_tip(layer_send_to_back_action_,
                             QT_TR_NOOP("Move the selected layers to the bottom of their folder, above a Background"));
  apply_bound_translation(layer_send_to_back_action_);
  register_hotkey(layer_bring_to_front_action_, "layer.bring_to_front",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight));
  register_hotkey(layer_send_to_back_action_, "layer.send_to_back",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft));
  connect(layer_bring_to_front_action_, &QAction::triggered, this, [this] { arrange_selected_layers_to_end(true); });
  connect(layer_send_to_back_action_, &QAction::triggered, this, [this] { arrange_selected_layers_to_end(false); });
  register_document_action(layer_bring_to_front_action_);
  register_document_action(layer_send_to_back_action_);
  // Reverse: the selected layers trade places, e.g. a copied run of animation frames turned
  // backward for a bounce. No default key (Photoshop has none either).
  layer_arrange_menu->addSeparator();
  auto* layer_reverse_action = layer_arrange_menu->addAction(tr("&Reverse"));
  layer_reverse_action->setObjectName(QStringLiteral("layerReverseAction"));
  layer_reverse_action->setMenuRole(QAction::NoRole);
  bind_action_text(layer_reverse_action, QT_TR_NOOP("&Reverse"));
  bind_translated_status_tip(layer_reverse_action,
                             QT_TR_NOOP("Reverse the order of the selected layers within their folder"));
  apply_bound_translation(layer_reverse_action);
  register_hotkey(layer_reverse_action, "layer.reverse");
  connect(layer_reverse_action, &QAction::triggered, this, [this] { reverse_selected_layers(); });
  register_document_action(layer_reverse_action);
  // Layer linking (GitHub issue 656). Not document actions: refresh_layer_link_action_states
  // enables them from the selection, so their keys act only when they can. Link Layers is one
  // entry that reads Unlink Layers when the selection is already one link group, like Hide
  // Layers / Show Layers; layer.unlink stays a key outside the menus that always unlinks.
  layer_arrange_menu->addSeparator();
  layer_link_action_ = layer_arrange_menu->addAction(tr("&Link Layers"));
  layer_link_action_->setObjectName(QStringLiteral("layerLinkAction"));
  bind_action_text(layer_link_action_, QT_TR_NOOP("&Link Layers"));
  layer_unlink_action_ = new QAction(tr("U&nlink Layers"), this);
  layer_unlink_action_->setObjectName(QStringLiteral("layerUnlinkAction"));
  bind_action_text(layer_unlink_action_, QT_TR_NOOP("U&nlink Layers"));
  layer_select_linked_action_ = layer_arrange_menu->addAction(tr("Select Lin&ked Layers"));
  layer_select_linked_action_->setObjectName(QStringLiteral("layerSelectLinkedAction"));
  bind_action_text(layer_select_linked_action_, QT_TR_NOOP("Select Lin&ked Layers"));
  for (auto* action : {layer_link_action_, layer_unlink_action_, layer_select_linked_action_}) {
    action->setMenuRole(QAction::NoRole);
    action->setIcon(simple_icon(QStringLiteral("link")));
    action->setEnabled(false);
    addAction(action);
  }
  register_hotkey(layer_link_action_, "layer.link");
  register_hotkey(layer_unlink_action_, "layer.unlink");
  register_hotkey(layer_select_linked_action_, "layer.select_linked");
  connect(layer_link_action_, &QAction::triggered, this, [this] { toggle_selected_layers_link(); });
  connect(layer_unlink_action_, &QAction::triggered, this, [this] { unlink_selected_layers(); });
  connect(layer_select_linked_action_, &QAction::triggered, this, [this] { select_linked_layers(); });
  connect(layer_arrange_menu, &QMenu::aboutToShow, this, [this] { refresh_layer_link_action_states(); });
  // Quarter and half turns of the selected layers (GitHub issue 139) and the flips, in
  // their own submenu like Image > Rotate & Flip.
  auto* layer_rotate_flip_menu = new QMenu(tr("Ro&tate && Flip"), layer_menu);
  layer_rotate_flip_menu->setObjectName(QStringLiteral("layerRotateFlipMenu"));
  bind_action_text(layer_rotate_flip_menu->menuAction(),
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Ro&tate && Flip"));
  layer_rotate_flip_menu->menuAction()->setIcon(simple_icon(QStringLiteral("rotate")));
  auto* layer_rotate_cw_action = layer_rotate_flip_menu->addAction(tr("Rotate Layer &Right"));
  auto* layer_rotate_ccw_action = layer_rotate_flip_menu->addAction(tr("Rotate Layer &Left"));
  auto* layer_rotate_180_action = layer_rotate_flip_menu->addAction(tr("Rotate Layer 1&80"));
  layer_rotate_cw_action->setObjectName(QStringLiteral("layerRotateClockwiseAction"));
  layer_rotate_ccw_action->setObjectName(QStringLiteral("layerRotateCounterclockwiseAction"));
  layer_rotate_180_action->setObjectName(QStringLiteral("layerRotate180Action"));
  bind_action_text(layer_rotate_cw_action, QT_TR_NOOP("Rotate Layer &Right"));
  bind_action_text(layer_rotate_ccw_action, QT_TR_NOOP("Rotate Layer &Left"));
  bind_action_text(layer_rotate_180_action, QT_TR_NOOP("Rotate Layer 1&80"));
  bind_translated_status_tip(layer_rotate_cw_action, QT_TR_NOOP("Rotate the selected layers 90 degrees clockwise"));
  bind_translated_status_tip(layer_rotate_ccw_action,
                             QT_TR_NOOP("Rotate the selected layers 90 degrees counterclockwise"));
  bind_translated_status_tip(layer_rotate_180_action, QT_TR_NOOP("Rotate the selected layers 180 degrees"));
  for (auto* action : {layer_rotate_cw_action, layer_rotate_ccw_action, layer_rotate_180_action}) {
    apply_bound_translation(action);
    action->setIcon(simple_icon(QStringLiteral("rotate")));
  }
  register_hotkey(layer_rotate_cw_action, "layer.rotate_cw");
  register_hotkey(layer_rotate_ccw_action, "layer.rotate_ccw");
  register_hotkey(layer_rotate_180_action, "layer.rotate_180");
  connect(layer_rotate_cw_action, &QAction::triggered, this, [this] { rotate_active_layers_clockwise(); });
  connect(layer_rotate_ccw_action, &QAction::triggered, this, [this] { rotate_active_layers_counterclockwise(); });
  connect(layer_rotate_180_action, &QAction::triggered, this, [this] { rotate_active_layers_180(); });
  for (auto* action : {layer_rotate_cw_action, layer_rotate_ccw_action, layer_rotate_180_action}) {
    register_document_action(action);
  }
  layer_rotate_flip_menu->addSeparator();
  auto* flip_h_action = layer_rotate_flip_menu->addAction(tr("Flip Layer &Horizontal"));
  auto* flip_v_action = layer_rotate_flip_menu->addAction(tr("Flip Layer &Vertical"));
  // The canvas right-click menu's copy (GitHub #842): the same actions, ids and hotkeys.
  canvas_rotate_flip_menu_ = new QMenu(tr("Ro&tate && Flip"), this);
  canvas_rotate_flip_menu_->setObjectName(QStringLiteral("canvasRotateFlipMenu"));
  bind_action_text(canvas_rotate_flip_menu_->menuAction(),
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Ro&tate && Flip"));
  canvas_rotate_flip_menu_->menuAction()->setIcon(simple_icon(QStringLiteral("rotate")));
  canvas_rotate_flip_menu_->menuAction()->setMenuRole(QAction::NoRole);
  canvas_rotate_flip_menu_->addActions(layer_rotate_flip_menu->actions());
  // Align / Distribute nest under Arrange: the Layer menu keeps its 21-row
  // cap (ui_main_window_renders_color_controls). The Move tool's options-bar
  // buttons wrap these same QActions (docs/alignment.md).
  layer_arrange_menu->addSeparator();
  auto* layer_align_menu = layer_arrange_menu->addMenu(tr("&Align"));
  layer_align_menu->setObjectName(QStringLiteral("layerAlignMenu"));
  auto* layer_distribute_menu = layer_arrange_menu->addMenu(tr("D&istribute"));
  layer_distribute_menu->setObjectName(QStringLiteral("layerDistributeMenu"));
  {
    struct AlignSpec {
      AlignEdge edge;
      const char* text;
      const char* object_name;
      const char* command_id;
    };
    const AlignSpec align_specs[] = {
        {AlignEdge::Left, QT_TR_NOOP("Align &Left Edges"), "layerAlignLeftAction", "layer.align_left"},
        {AlignEdge::HorizontalCenter, QT_TR_NOOP("Align &Horizontal Centers"), "layerAlignHCenterAction",
         "layer.align_horizontal_centers"},
        {AlignEdge::Right, QT_TR_NOOP("Align &Right Edges"), "layerAlignRightAction", "layer.align_right"},
        {AlignEdge::Top, QT_TR_NOOP("Align &Top Edges"), "layerAlignTopAction", "layer.align_top"},
        {AlignEdge::VerticalCenter, QT_TR_NOOP("Align &Vertical Centers"), "layerAlignVCenterAction",
         "layer.align_vertical_centers"},
        {AlignEdge::Bottom, QT_TR_NOOP("Align &Bottom Edges"), "layerAlignBottomAction", "layer.align_bottom"},
    };
    for (const auto& spec : align_specs) {
      auto* action = layer_align_menu->addAction(tr(spec.text));
      bind_action_text(action, spec.text);
      action->setObjectName(QLatin1String(spec.object_name));
      action->setIcon(align_edge_icon(spec.edge));
      register_hotkey(action, spec.command_id);
      connect(action, &QAction::triggered, this, [this, edge = spec.edge] { align_selected_layers(edge); });
      register_document_action(action);
      layer_align_actions_[static_cast<std::size_t>(spec.edge)] = action;
    }
    layer_align_menu->addSeparator();
    auto* align_to_group = new QActionGroup(this);
    align_to_group->setExclusive(true);
    layer_align_to_selection_action_ = layer_align_menu->addAction(tr("Align To: &Selection"));
    bind_action_text(layer_align_to_selection_action_, QT_TR_NOOP("Align To: &Selection"));
    layer_align_to_selection_action_->setObjectName(QStringLiteral("layerAlignToSelectionAction"));
    layer_align_to_selection_action_->setCheckable(true);
    layer_align_to_selection_action_->setChecked(true);
    align_to_group->addAction(layer_align_to_selection_action_);
    register_hotkey(layer_align_to_selection_action_, "layer.align_to_selection");
    layer_align_to_canvas_action_ = layer_align_menu->addAction(tr("Align To: &Canvas"));
    bind_action_text(layer_align_to_canvas_action_, QT_TR_NOOP("Align To: &Canvas"));
    layer_align_to_canvas_action_->setObjectName(QStringLiteral("layerAlignToCanvasAction"));
    layer_align_to_canvas_action_->setCheckable(true);
    align_to_group->addAction(layer_align_to_canvas_action_);
    register_hotkey(layer_align_to_canvas_action_, "layer.align_to_canvas");
    connect(layer_align_to_canvas_action_, &QAction::toggled, this,
            [this](bool checked) { set_align_to_canvas(checked); });
    register_document_action(layer_align_to_selection_action_);
    register_document_action(layer_align_to_canvas_action_);

    struct DistributeSpec {
      DistributeMode mode;
      const char* text;
      const char* object_name;
      const char* command_id;
    };
    const DistributeSpec distribute_specs[] = {
        {DistributeMode::Left, QT_TR_NOOP("Distribute &Left Edges"), "layerDistributeLeftAction",
         "layer.distribute_left"},
        {DistributeMode::HorizontalCenter, QT_TR_NOOP("Distribute &Horizontal Centers"),
         "layerDistributeHCenterAction", "layer.distribute_horizontal_centers"},
        {DistributeMode::Right, QT_TR_NOOP("Distribute &Right Edges"), "layerDistributeRightAction",
         "layer.distribute_right"},
        {DistributeMode::Top, QT_TR_NOOP("Distribute &Top Edges"), "layerDistributeTopAction",
         "layer.distribute_top"},
        {DistributeMode::VerticalCenter, QT_TR_NOOP("Distribute &Vertical Centers"),
         "layerDistributeVCenterAction", "layer.distribute_vertical_centers"},
        {DistributeMode::Bottom, QT_TR_NOOP("Distribute &Bottom Edges"), "layerDistributeBottomAction",
         "layer.distribute_bottom"},
        {DistributeMode::HorizontalSpacing, QT_TR_NOOP("Distribute Horizontal &Spacing"),
         "layerDistributeHSpacingAction", "layer.distribute_horizontal_spacing"},
        {DistributeMode::VerticalSpacing, QT_TR_NOOP("Distribute Vertical S&pacing"),
         "layerDistributeVSpacingAction", "layer.distribute_vertical_spacing"},
    };
    for (const auto& spec : distribute_specs) {
      if (spec.mode == DistributeMode::HorizontalSpacing) {
        layer_distribute_menu->addSeparator();
      }
      auto* action = layer_distribute_menu->addAction(tr(spec.text));
      bind_action_text(action, spec.text);
      action->setObjectName(QLatin1String(spec.object_name));
      action->setIcon(distribute_mode_icon(spec.mode));
      register_hotkey(action, spec.command_id);
      connect(action, &QAction::triggered, this, [this, mode = spec.mode] { distribute_selected_layers(mode); });
      register_document_action(action);
      layer_distribute_actions_[static_cast<std::size_t>(spec.mode)] = action;
    }
  }
  add_layer_action->setObjectName(QStringLiteral("layerNewAction"));
  add_folder_action->setObjectName(QStringLiteral("layerNewFolderAction"));
  layer_via_copy_action->setObjectName(QStringLiteral("layerViaCopyAction"));
  layer_via_cut_action->setObjectName(QStringLiteral("layerViaCutAction"));
  add_mask_action->setObjectName(QStringLiteral("layerAddMaskAction"));
  edit_layer_mask_action_->setObjectName(QStringLiteral("layerEditMaskAction"));
  mask_overlay_action_->setObjectName(QStringLiteral("layerMaskOverlayAction"));
  view_layer_mask_action_->setObjectName(QStringLiteral("layerViewMaskAction"));
  delete_layer_mask_action_->setObjectName(QStringLiteral("layerDeleteMaskAction"));
  link_layer_mask_action_->setObjectName(QStringLiteral("layerLinkMaskAction"));
  disable_layer_mask_action_->setObjectName(QStringLiteral("layerDisableMaskAction"));
  invert_layer_mask_action_->setObjectName(QStringLiteral("layerInvertMaskAction"));
  apply_layer_mask_action_->setObjectName(QStringLiteral("layerApplyMaskAction"));
  layer_clipping_mask_action_->setObjectName(QStringLiteral("layerClippingMaskAction"));
  edit_adjustment_action->setObjectName(QStringLiteral("layerEditAdjustmentAction"));
  layer_blending_options_action_->setObjectName(QStringLiteral("layerBlendingOptionsAction"));
  layer_style_presets_action_->setObjectName(QStringLiteral("layerStylePresetsAction"));
  bind_action_text(layer_style_presets_action_, QT_TR_NOOP("Style Presets..."));
  layer_style_presets_action_->setMenuRole(QAction::NoRole);
  layer_copy_style_action_->setObjectName(QStringLiteral("layerCopyStyleAction"));
  layer_paste_style_action_->setObjectName(QStringLiteral("layerPasteStyleAction"));
  layer_delete_style_action_->setObjectName(QStringLiteral("layerDeleteStyleAction"));
  layer_rasterize_action_->setObjectName(QStringLiteral("layerRasterizeAction"));
  layer_rasterize_layer_style_action_->setObjectName(QStringLiteral("layerRasterizeLayerStyleAction"));
  layer_convert_smart_object_action_->setObjectName(QStringLiteral("layerConvertSmartObjectAction"));
  layer_smart_object_edit_action_->setObjectName(QStringLiteral("layerSmartObjectEditAction"));
  layer_smart_object_replace_action_->setObjectName(QStringLiteral("layerSmartObjectReplaceAction"));
  layer_smart_object_export_action_->setObjectName(QStringLiteral("layerSmartObjectExportAction"));
  layer_smart_object_via_copy_action_->setObjectName(QStringLiteral("layerSmartObjectViaCopyAction"));
  layer_smart_object_update_action_->setObjectName(QStringLiteral("layerSmartObjectUpdateAction"));
  layer_smart_object_relink_action_->setObjectName(QStringLiteral("layerSmartObjectRelinkAction"));
  layer_smart_object_embed_action_->setObjectName(QStringLiteral("layerSmartObjectEmbedAction"));
  layer_smart_object_to_normal_action_->setObjectName(QStringLiteral("layerSmartObjectToNormalAction"));
  layer_smart_object_to_layers_action_->setObjectName(QStringLiteral("layerSmartObjectToLayersAction"));
  layer_smart_object_to_layers_action_->setStatusTip(
      tr("Replace the smart object with a folder holding the layers of its contents"));
  bind_translated_status_tip(layer_smart_object_to_layers_action_,
                             "Replace the smart object with a folder holding the layers of its contents");
  duplicate_layer_action->setObjectName(QStringLiteral("layerDuplicateAction"));
  delete_layer_action->setObjectName(QStringLiteral("layerDeleteAction"));
  fill_layer_action->setObjectName(QStringLiteral("layerFillForegroundAction"));
  fill_background_action->setObjectName(QStringLiteral("layerFillBackgroundAction"));
  clear_layer_action->setObjectName(QStringLiteral("layerClearAction"));
  add_layer_action->setIcon(simple_icon(QStringLiteral("new")));
  add_folder_action->setIcon(simple_icon(QStringLiteral("dir")));
  layer_via_copy_action->setIcon(simple_icon(QStringLiteral("copy")));
  layer_via_cut_action->setIcon(simple_icon(QStringLiteral("cut")));
  add_mask_action->setIcon(simple_icon(QStringLiteral("mask")));
  edit_layer_mask_action_->setIcon(simple_icon(QStringLiteral("mask")));
  mask_overlay_action_->setIcon(simple_icon(QStringLiteral("mask")));
  view_layer_mask_action_->setIcon(simple_icon(QStringLiteral("mask")));
  delete_layer_mask_action_->setIcon(simple_icon(QStringLiteral("mask")));
  link_layer_mask_action_->setIcon(simple_icon(QStringLiteral("link")));
  disable_layer_mask_action_->setIcon(simple_icon(QStringLiteral("off")));
  invert_layer_mask_action_->setIcon(simple_icon(QStringLiteral("inv"), QColor(210, 220, 230)));
  apply_layer_mask_action_->setIcon(simple_icon(QStringLiteral("ok"), QColor(160, 220, 165)));
  layer_clipping_mask_action_->setIcon(simple_icon(QStringLiteral("clip"), &ThemePalette::layer_clip_badge));
  link_layer_mask_action_->setCheckable(true);
  disable_layer_mask_action_->setCheckable(true);
  edit_layer_mask_action_->setCheckable(true);
  mask_overlay_action_->setCheckable(true);
  view_layer_mask_action_->setCheckable(true);
  edit_adjustment_action->setIcon(simple_icon(QStringLiteral("ADJ"), QColor(190, 220, 255)));
  // Both show in the Layers footer's Layer Styles menu (GitHub issue 803). Edit Layer Styles...
  // carries the button's and the row badge's fx art, which stays clear at a menu icon's size.
  layer_blending_options_action_->setIcon(simple_icon(QStringLiteral("badge-fx")));
  layer_style_presets_action_->setIcon(layer_style_presets_menu_icon());
  layer_copy_style_action_->setIcon(simple_icon(QStringLiteral("fx"), QColor(170, 210, 255)));
  layer_paste_style_action_->setIcon(simple_icon(QStringLiteral("fx"), QColor(170, 210, 255)));
  layer_delete_style_action_->setIcon(simple_icon(QStringLiteral("fx"), QColor(255, 150, 150)));
  // The Layers footer's Rasterize menu shows these three (GitHub issue 539 follow-up).
  layer_rasterize_action_->setIcon(simple_icon(QStringLiteral("rasterize")));
  layer_rasterize_layer_style_action_->setIcon(simple_icon(QStringLiteral("rasterize-layer-style")));
  layer_smart_object_to_normal_action_->setIcon(simple_icon(QStringLiteral("RA"), QColor(220, 220, 160)));
  duplicate_layer_action->setIcon(simple_icon(QStringLiteral("dup")));
  merge_visible_action->setIcon(simple_icon(QStringLiteral("merge")));
  merge_down_action->setIcon(simple_icon(QStringLiteral("merge-down")));
  rename_layer_action->setIcon(simple_icon(QStringLiteral("RN")));
  delete_layer_action->setIcon(simple_icon(QStringLiteral("trash")));
  fill_layer_action->setIcon(simple_icon(QStringLiteral("fill")));
  fill_background_action->setIcon(simple_icon(QStringLiteral("fill")));
  clear_layer_action->setIcon(simple_icon(QStringLiteral("clear")));
  flip_h_action->setIcon(simple_icon(QStringLiteral("FH")));
  flip_v_action->setIcon(simple_icon(QStringLiteral("FV")));
  layer_up_action->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
  layer_down_action->setIcon(style()->standardIcon(QStyle::SP_ArrowDown));
  // Ctrl+Shift+N opens New Layer... since issue 275 (the ids never change, only defaults);
  // Photoshop's Ctrl+Alt+Shift+N stays Open from Clipboard's (Seth, October 21, 2026).
  register_hotkey(add_layer_action, "layer.new");
  register_hotkey(layer_via_copy_action, "layer.via_copy", QKeySequence(Qt::CTRL | Qt::Key_J));
  register_hotkey(layer_via_cut_action, "layer.via_cut", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_J));
  // Ctrl+Shift+E is Merge Visible in place since issue 294 (Photoshop's keys for both).
  register_hotkey(merge_visible_action, "layer.merge_visible", QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_E));
  register_hotkey(merge_down_action, "layer.merge_down", QKeySequence(Qt::CTRL | Qt::Key_E));
  register_hotkey(edit_layer_mask_action_, "layer.edit_mask", QKeySequence(Qt::CTRL | Qt::Key_Backslash));
  register_hotkey(mask_overlay_action_, "layer.mask_overlay", QKeySequence(Qt::Key_Backslash));
  register_hotkey(view_layer_mask_action_, "layer.view_mask");
  register_hotkey(fill_layer_action, "layer.fill", QKeySequence(Qt::ALT | Qt::Key_Backspace));
  register_hotkey(fill_background_action, "layer.fill_background", QKeySequence(Qt::CTRL | Qt::Key_Backspace));
  // Mac keyboards' delete key sends Backspace (Photoshop accepts both there); the
  // forward-delete key stays bound too. Windows/Linux keep plain Delete.
  register_hotkey(clear_layer_action, "layer.clear",
                  platform_hotkeys({QKeySequence(Qt::Key_Delete)},
                                   {QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::Key_Delete)}));
  register_hotkey(add_folder_action, "layer.new_folder", QKeySequence(Qt::CTRL | Qt::Key_G));
  register_hotkey(add_mask_action, "layer.add_mask");
  register_hotkey(delete_layer_mask_action_, "layer.delete_mask");
  register_hotkey(invert_layer_mask_action_, "layer.invert_mask");
  register_hotkey(apply_layer_mask_action_, "layer.apply_mask");
  register_hotkey(layer_clipping_mask_action_, "layer.toggle_clipping_mask",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G));
  register_hotkey(edit_adjustment_action, "layer.edit_adjustment");
  register_hotkey(layer_blending_options_action_, "layer.styles");
  register_hotkey(layer_style_presets_action_, "layer.style_presets");
  register_hotkey(duplicate_layer_action, "layer.duplicate");
  // F2: the Explorer, Blender and VS Code rename key on every platform.
  register_hotkey(rename_layer_action, "layer.rename", QKeySequence(Qt::Key_F2));
  register_hotkey(delete_layer_action, "layer.delete");
  register_hotkey(flip_h_action, "layer.flip_horizontal");
  register_hotkey(flip_v_action, "layer.flip_vertical");
  register_hotkey(layer_up_action, "layer.move_up");
  register_hotkey(layer_down_action, "layer.move_down");
  connect(add_layer_action, &QAction::triggered, this, [this] { add_layer(); });
  connect(add_folder_action, &QAction::triggered, this, [this] { create_layer_folder(); });
  connect(layer_via_copy_action, &QAction::triggered, this, [this] { layer_via_copy(); });
  connect(layer_via_cut_action, &QAction::triggered, this, [this] { layer_via_cut(); });
  connect(add_mask_action, &QAction::triggered, this, [this] { add_layer_mask(); });
  connect(edit_layer_mask_action_, &QAction::triggered, this, [this](bool checked) {
    if (!checked) {
      set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::Content, true);
      return;
    }
    const auto active = std::as_const(document()).active_layer_id();
    const auto* layer = active.has_value()
                            ? std::as_const(document()).find_layer(*active)
                            : nullptr;
    if (layer != nullptr && layer->mask().has_value()) {
      set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::Mask, true);
    } else if (active.has_value()) {
      static_cast<void>(set_smart_filter_mask_edit_target_ui(
          *active, CanvasWidget::MaskDisplayMode::Overlay, true));
    }
  });
  connect(mask_overlay_action_, &QAction::triggered, this, [this](bool checked) { set_mask_overlay_shown(checked); });
  connect(view_layer_mask_action_, &QAction::triggered, this,
          [this](bool checked) { set_layer_mask_view_shown(checked); });
  connect(delete_layer_mask_action_, &QAction::triggered, this, [this] { delete_active_layer_mask(); });
  connect(link_layer_mask_action_, &QAction::triggered, this,
          [this](bool checked) { set_active_layer_mask_linked(checked); });
  connect(disable_layer_mask_action_, &QAction::triggered, this,
          [this](bool checked) { set_active_layer_mask_disabled(checked); });
  connect(invert_layer_mask_action_, &QAction::triggered, this, [this] { invert_active_layer_mask(); });
  connect(apply_layer_mask_action_, &QAction::triggered, this, [this] { apply_active_layer_mask(); });
  connect(layer_clipping_mask_action_, &QAction::triggered, this, [this] { toggle_active_layer_clipping(); });
  connect(edit_adjustment_action, &QAction::triggered, this, [this] { edit_active_adjustment_layer(); });
  connect(layer_blending_options_action_, &QAction::triggered, this, [this] { edit_active_layer_style(); });
  connect(layer_style_presets_action_, &QAction::triggered, this,
          [this] { edit_active_layer_style(std::nullopt, 0, true, LayerStyleStartPage::StylePresets); });
  connect(layer_copy_style_action_, &QAction::triggered, this, [this] { copy_active_layer_style(); });
  connect(layer_paste_style_action_, &QAction::triggered, this, [this] { paste_layer_style_to_selected_layers(); });
  connect(layer_delete_style_action_, &QAction::triggered, this, [this] { delete_selected_layer_styles(); });
  connect(layer_rasterize_action_, &QAction::triggered, this, [this] { rasterize_active_layers(); });
  connect(layer_rasterize_layer_style_action_, &QAction::triggered, this,
          [this] { rasterize_active_layer_styles(); });
  connect(layer_convert_smart_object_action_, &QAction::triggered, this, [this] { convert_to_smart_object(); });
  connect(layer_smart_object_edit_action_, &QAction::triggered, this, [this] { open_smart_object_contents(); });
  connect(layer_smart_object_replace_action_, &QAction::triggered, this,
          [this] { replace_smart_object_contents(); });
  connect(layer_smart_object_export_action_, &QAction::triggered, this, [this] { export_smart_object_contents(); });
  connect(layer_smart_object_via_copy_action_, &QAction::triggered, this, [this] { new_smart_object_via_copy(); });
  connect(layer_smart_object_to_normal_action_, &QAction::triggered, this, [this] { rasterize_active_layers(); });
  connect(layer_smart_object_to_layers_action_, &QAction::triggered, this,
          [this] { convert_smart_object_to_layers(); });
  connect(layer_smart_object_update_action_, &QAction::triggered, this, [this] { update_smart_object_content(); });
  connect(layer_smart_object_relink_action_, &QAction::triggered, this,
          [this] { relink_smart_object_contents(); });
  connect(layer_smart_object_embed_action_, &QAction::triggered, this, [this] { embed_linked_smart_object(); });
  connect(duplicate_layer_action, &QAction::triggered, this, [this] { duplicate_active_layer(); });
  // Photoshop's Duplicate Layer dialog with a destination document. It lives in the layer
  // context menu's Export submenu and in Layer > Export (GitHub issue 627), and on the window
  // itself, so its hotkey works while no menu is open.
  duplicate_layer_to_document_action_ = new QAction(tr("Duplicate Layer to Document..."), this);
  duplicate_layer_to_document_action_->setObjectName(QStringLiteral("layerDuplicateToDocumentAction"));
  duplicate_layer_to_document_action_->setIcon(simple_icon(QStringLiteral("dup")));
  register_hotkey(duplicate_layer_to_document_action_, "layer.duplicate_to_document");
  connect(duplicate_layer_to_document_action_, &QAction::triggered, this,
          [this] { duplicate_layer_to_document(); });
  addAction(duplicate_layer_to_document_action_);
  register_document_action(duplicate_layer_to_document_action_);
  // Layer export (#462): in the layer context menus' Export submenu and Layer > Export (#545),
  // on Photoshop's Ctrl+Shift+' and Ctrl+Shift+Alt+' (Ctrl+' is View > Grid). Shift+' is the
  // main keyboard's " on US layouts: Qt matches that press as Shift+' or as an unshifted ".
  layer_quick_export_png_action_ = new QAction(tr("Quick Export as PNG"), this);
  layer_quick_export_png_action_->setObjectName(QStringLiteral("layerQuickExportPngAction"));
  bind_action_text(layer_quick_export_png_action_, QT_TR_NOOP("Quick Export as PNG"));
  layer_quick_export_png_action_->setMenuRole(QAction::NoRole);
  register_hotkey(layer_quick_export_png_action_, "layer.quick_export_png",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Apostrophe));
  connect(layer_quick_export_png_action_, &QAction::triggered, this, [this] { export_selected_layers(false); });
  addAction(layer_quick_export_png_action_);
  register_document_action(layer_quick_export_png_action_);
  layer_export_as_action_ = new QAction(tr("Export As..."), this);
  layer_export_as_action_->setObjectName(QStringLiteral("layerExportAsAction"));
  bind_action_text(layer_export_as_action_, QT_TR_NOOP("Export As..."));
  layer_export_as_action_->setMenuRole(QAction::NoRole);
  register_hotkey(layer_export_as_action_, "layer.export_as",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_Apostrophe));
  connect(layer_export_as_action_, &QAction::triggered, this, [this] { export_selected_layers(true); });
  addAction(layer_export_as_action_);
  register_document_action(layer_export_as_action_);
  auto* layer_export_menu = new QMenu(tr("E&xport"), layer_menu);
  layer_export_menu->setObjectName(QStringLiteral("layerExportMenu"));
  bind_action_text(layer_export_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "E&xport"));
  layer_export_menu->menuAction()->setMenuRole(QAction::NoRole);
  layer_export_menu->addAction(layer_quick_export_png_action_);
  layer_export_menu->addAction(layer_export_as_action_);
  // As in the layer context menu's Export submenu (GitHub issue 627).
  layer_export_menu->addSeparator();
  layer_export_menu->addAction(duplicate_layer_to_document_action_);
  duplicate_layer_to_document_action_->setMenuRole(QAction::NoRole);
  // Copy CSS (GitHub issue 688): the selected layers as CSS classes on the clipboard. Here and
  // in the layer context menus' Export submenu, with the other ways a layer leaves the document.
  layer_copy_css_action_ = new QAction(tr("Copy CSS"), this);
  layer_copy_css_action_->setObjectName(QStringLiteral("layerCopyCssAction"));
  layer_copy_css_action_->setProperty("patchy.channelViewBlocked", true);
  layer_copy_css_action_->setStatusTip(tr("Copy the selected layers to the clipboard as CSS classes"));
  bind_action_text(layer_copy_css_action_, QT_TR_NOOP("Copy CSS"));
  bind_translated_status_tip(layer_copy_css_action_, "Copy the selected layers to the clipboard as CSS classes");
  apply_bound_translation(layer_copy_css_action_);
  layer_copy_css_action_->setMenuRole(QAction::NoRole);
  register_hotkey(layer_copy_css_action_, "layer.copy_css");
  connect(layer_copy_css_action_, &QAction::triggered, this, [this] { copy_as_css(); });
  addAction(layer_copy_css_action_);
  register_document_action(layer_copy_css_action_);
  layer_export_menu->addSeparator();
  layer_export_menu->addAction(layer_copy_css_action_);
  register_document_action(layer_export_menu->menuAction());
  // The fill and merge commands have their own submenus (Seth, October 31, 2026); shortcuts
  // still fire from them. The Layer menu's rows are laid out below the lock commands.
  auto* layer_fill_menu = new QMenu(tr("&Fill"), layer_menu);
  layer_fill_menu->setObjectName(QStringLiteral("layerFillMenu"));
  bind_action_text(layer_fill_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Fill"));
  layer_fill_menu->addActions({fill_layer_action, fill_background_action, clear_layer_action});
  auto* layer_merge_menu = new QMenu(tr("&Merge"), layer_menu);
  layer_merge_menu->setObjectName(QStringLiteral("layerMergeMenu"));
  bind_action_text(layer_merge_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Merge"));
  layer_merge_menu->addActions({merge_down_action, layer_merge_visible_layers_action_, merge_visible_action});
  connect(layer_merge_menu, &QMenu::aboutToShow, this, [this] { refresh_merge_visible_action_state(); });
  for (auto* action : {fill_layer_action, fill_background_action, clear_layer_action, merge_down_action,
                       merge_visible_action, layer_fill_menu->menuAction(), layer_merge_menu->menuAction()}) {
    action->setMenuRole(QAction::NoRole);
  }
  register_document_action(layer_fill_menu->menuAction());
  register_document_action(layer_merge_menu->menuAction());
  // Prevent Auto-Nesting (GitHub issue 246): checkable, in the layer context menu's Lock
  // submenu beside the other locks, in Layer > Hide & Lock (GitHub issue 627), and on the
  // window for its hotkey.
  layer_prevent_auto_nesting_action_ = new QAction(tr("Prevent Auto-Nesting"), this);
  layer_prevent_auto_nesting_action_->setObjectName(QStringLiteral("layerPreventAutoNestingAction"));
  bind_action_text(layer_prevent_auto_nesting_action_, QT_TR_NOOP("Prevent Auto-Nesting"));
  layer_prevent_auto_nesting_action_->setMenuRole(QAction::NoRole);
  layer_prevent_auto_nesting_action_->setCheckable(true);
  register_hotkey(layer_prevent_auto_nesting_action_, "layer.prevent_auto_nesting");
  connect(layer_prevent_auto_nesting_action_, &QAction::triggered, this,
          [this](bool checked) { set_active_layer_lock_flag(kLayerLockArtboardAutonest, checked); });
  addAction(layer_prevent_auto_nesting_action_);
  register_document_action(layer_prevent_auto_nesting_action_);
  // Lock Transparent Pixels (GitHub issue 529): Photoshop's "/", the Layers panel's
  // checkerboard lock as a command. It toggles: the selected layers lock unless every one
  // already is, then they unlock (one undo entry, like the panel button).
  layer_lock_transparent_pixels_action_ = new QAction(tr("Lock Transparent Pixels"), this);
  layer_lock_transparent_pixels_action_->setObjectName(QStringLiteral("layerLockTransparentPixelsAction"));
  bind_action_text(layer_lock_transparent_pixels_action_, QT_TR_NOOP("Lock Transparent Pixels"));
  layer_lock_transparent_pixels_action_->setMenuRole(QAction::NoRole);
  layer_lock_transparent_pixels_action_->setCheckable(true);
  register_hotkey(layer_lock_transparent_pixels_action_, "layer.lock_transparent_pixels",
                  QKeySequence(Qt::Key_Slash));
  connect(layer_lock_transparent_pixels_action_, &QAction::triggered, this, [this] {
    if (!has_active_document()) {
      return;
    }
    const auto ids = selected_or_active_layer_ids();
    if (ids.empty()) {
      show_select_layer_first(tr("Lock Transparent Pixels"));
      return;
    }
    const auto& doc = std::as_const(document());
    const bool all_locked = std::all_of(ids.begin(), ids.end(), [&doc](LayerId id) {
      const auto* layer = doc.find_layer(id);
      return layer != nullptr && (layer_lock_flags(*layer) & kLayerLockTransparentPixels) != kLayerLockNone;
    });
    set_active_layer_lock_flag(kLayerLockTransparentPixels, !all_locked);
  });
  addAction(layer_lock_transparent_pixels_action_);
  register_document_action(layer_lock_transparent_pixels_action_);
  // GitHub issue 627 (philipzae, November 3 and 4, 2026): the Layer menu in five groups that
  // fit a short screen. Visibility and the locks share Hide & Lock (the layer context menu's
  // Lock entries); the Layer Style dialog's pages, the style clipboard and the effects switch
  // share Layer Style; fill and adjustment layer settings share one submenu.
  // refresh_layer_menu_lock_and_style_states sets their checks and enabled states when the
  // submenus open and before Search Commands lists them. Tests:
  // ui_layer_menu_groups_fill_and_merge_submenus, ui_issue_627_layer_menu_submenus.
  const auto add_lock_flag_action = [this](const char* text, const char* object_name,
                                           std::function<void(bool)> apply) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    action->setCheckable(true);
    connect(action, &QAction::triggered, this, [apply = std::move(apply)](bool checked) { apply(checked); });
    register_document_action(action);
    return action;
  };
  layer_menu_lock_image_pixels_action_ =
      add_lock_flag_action(QT_TR_NOOP("Lock Image Pixels"), "layerMenuLockImagePixelsAction",
                           [this](bool checked) { set_active_layer_lock_flag(kLayerLockImagePixels, checked); });
  layer_menu_lock_position_action_ =
      add_lock_flag_action(QT_TR_NOOP("Lock Position"), "layerMenuLockPositionAction",
                           [this](bool checked) { set_active_layer_lock_flag(kLayerLockPosition, checked); });
  layer_menu_lock_all_action_ = add_lock_flag_action(QT_TR_NOOP("Lock All"), "layerMenuLockAllAction",
                                                     [this](bool checked) { set_active_layer_lock_all(checked); });
  auto* layer_hide_lock_menu = new QMenu(tr("&Hide && Lock"), layer_menu);
  layer_hide_lock_menu->setObjectName(QStringLiteral("layerHideLockMenu"));
  bind_action_text(layer_hide_lock_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Hide && Lock"));
  layer_hide_lock_menu->addActions({layer_toggle_visibility_action_, show_all_layers_action});
  layer_hide_lock_menu->addSeparator();
  layer_hide_lock_menu->addAction(lock_layers_action);
  layer_hide_lock_menu->addSeparator();
  layer_hide_lock_menu->addActions({layer_lock_transparent_pixels_action_, layer_menu_lock_image_pixels_action_,
                                    layer_menu_lock_position_action_});
  layer_hide_lock_menu->addSeparator();
  layer_hide_lock_menu->addAction(layer_menu_lock_all_action_);
  layer_hide_lock_menu->addSeparator();
  layer_hide_lock_menu->addAction(layer_prevent_auto_nesting_action_);
  connect(layer_hide_lock_menu, &QMenu::aboutToShow, this, [this] { refresh_layer_menu_lock_and_style_states(); });
  register_document_action(layer_hide_lock_menu->menuAction());

  // Layer Style: one entry per page of the Layer Style dialog, as the Layers panel's
  // styles button lists them. Edit Layer Styles... (layer.styles) left the menu bar: it
  // stays on the window, so its key and its Search Commands row still work, and in the
  // layer context menu and the styles button.
  addAction(layer_blending_options_action_);
  addAction(layer_style_presets_action_);
  auto* layer_style_menu = new QMenu(tr("Layer &Styles"), layer_menu);
  layer_style_menu->setObjectName(QStringLiteral("layerStyleMenu"));
  bind_action_text(layer_style_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Layer &Styles"));
  const auto add_style_page = [this, layer_style_menu](const char* text, const char* object_name,
                                                       std::optional<LayerStyleEffect> effect) {
    auto* action = layer_style_menu->addAction(QString());
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    // The fx badge menu builds its own entries from these (#841).
    action->setProperty(kLayerStylePageEffectProperty, effect.has_value() ? static_cast<int>(*effect) : -1);
    connect(action, &QAction::triggered, this, [this, effect] { edit_active_layer_style(effect); });
    layer_menu_style_page_actions_.push_back(action);
  };
  // Style Presets... first, then a separator (GitHub issue 756): the saved and imported styles.
  layer_style_menu->addAction(layer_style_presets_action_);
  layer_menu_style_page_actions_.push_back(layer_style_presets_action_);
  layer_style_menu->addSeparator();
  add_style_page(QT_TR_NOOP("Blending Options..."), "layerMenuStyleBlendingOptionsAction", std::nullopt);
  add_style_page(QT_TR_NOOP("Bevel && Emboss..."), "layerMenuStyleBevelEmbossAction", LayerStyleEffect::BevelEmboss);
  add_style_page(QT_TR_NOOP("Stroke..."), "layerMenuStyleStrokeAction", LayerStyleEffect::Stroke);
  add_style_page(QT_TR_NOOP("Inner Shadow..."), "layerMenuStyleInnerShadowAction", LayerStyleEffect::InnerShadow);
  add_style_page(QT_TR_NOOP("Inner Glow..."), "layerMenuStyleInnerGlowAction", LayerStyleEffect::InnerGlow);
  add_style_page(QT_TR_NOOP("Satin..."), "layerMenuStyleSatinAction", LayerStyleEffect::Satin);
  add_style_page(QT_TR_NOOP("Color Overlay..."), "layerMenuStyleColorOverlayAction", LayerStyleEffect::ColorOverlay);
  add_style_page(QT_TR_NOOP("Gradient Overlay..."), "layerMenuStyleGradientOverlayAction",
                 LayerStyleEffect::GradientOverlay);
  add_style_page(QT_TR_NOOP("Pattern Overlay..."), "layerMenuStylePatternOverlayAction",
                 LayerStyleEffect::PatternOverlay);
  add_style_page(QT_TR_NOOP("Outer Glow..."), "layerMenuStyleOuterGlowAction", LayerStyleEffect::OuterGlow);
  add_style_page(QT_TR_NOOP("Drop Shadow..."), "layerMenuStyleDropShadowAction", LayerStyleEffect::DropShadow);
  layer_style_menu->addSeparator();
  for (auto* action : {layer_copy_style_action_, layer_paste_style_action_, layer_delete_style_action_}) {
    action->setMenuRole(QAction::NoRole);
    layer_style_menu->addAction(action);
  }
  layer_style_menu->addSeparator();
  // The Layers panel's effects eye for the active layer (set_layer_effects_visible).
  layer_menu_show_layer_styles_action_ = layer_style_menu->addAction(QString());
  layer_menu_show_layer_styles_action_->setObjectName(QStringLiteral("layerMenuShowLayerStylesAction"));
  bind_action_text(layer_menu_show_layer_styles_action_, QT_TR_NOOP("Show Layer Styles"));
  layer_menu_show_layer_styles_action_->setMenuRole(QAction::NoRole);
  layer_menu_show_layer_styles_action_->setCheckable(true);
  connect(layer_menu_show_layer_styles_action_, &QAction::triggered, this, [this](bool checked) {
    if (!has_active_document()) {
      return;
    }
    if (const auto active = std::as_const(document()).active_layer_id(); active.has_value()) {
      set_layer_effects_visible(*active, checked);
    }
  });
  connect(layer_style_menu, &QMenu::aboutToShow, this, [this] { refresh_layer_menu_lock_and_style_states(); });
  register_document_action(layer_style_menu->menuAction());

  // Fill and Adjustment Layer: the settings of the active fill or adjustment layer.
  auto* fill_layer_settings_action = new QAction(tr("&Fill Layer Settings..."), this);
  fill_layer_settings_action->setObjectName(QStringLiteral("layerFillLayerSettingsAction"));
  bind_action_text(fill_layer_settings_action, QT_TR_NOOP("&Fill Layer Settings..."));
  fill_layer_settings_action->setMenuRole(QAction::NoRole);
  register_hotkey(fill_layer_settings_action, "layer.fill_layer_settings");
  connect(fill_layer_settings_action, &QAction::triggered, this, [this] { edit_active_fill_layer_settings(); });
  register_document_action(fill_layer_settings_action);
  edit_adjustment_action->setMenuRole(QAction::NoRole);
  auto* layer_fill_adjustment_menu = new QMenu(tr("Fi&ll and Adjustment Layer"), layer_menu);
  layer_fill_adjustment_menu->setObjectName(QStringLiteral("layerFillAdjustmentMenu"));
  bind_action_text(layer_fill_adjustment_menu->menuAction(),
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Fi&ll and Adjustment Layer"));
  layer_fill_adjustment_menu->addActions({fill_layer_settings_action, edit_adjustment_action});
  register_document_action(layer_fill_adjustment_menu->menuAction());

  // Rasterize (GitHub issue 627 follow-up): the Layers panel context menu's Rasterize submenu,
  // on the same actions and builder; rebuilt on opening so the text rows follow the active layer.
  layer_menu_rasterize_menu_ = new QMenu(tr("Rasterize"), layer_menu);
  layer_menu_rasterize_menu_->setObjectName(QStringLiteral("layerRasterizeMenu"));
  for (auto* action : {layer_rasterize_action_, layer_rasterize_layer_style_action_, layer_trace_image_action_}) {
    action->setMenuRole(QAction::NoRole);
  }
  bind_action_text(layer_menu_rasterize_menu_->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Rasterize"));
  populate_layer_rasterize_menu(layer_menu_rasterize_menu_);
  connect(layer_menu_rasterize_menu_, &QMenu::aboutToShow, this,
          [this] { populate_layer_rasterize_menu(layer_menu_rasterize_menu_); });
  register_document_action(layer_menu_rasterize_menu_->menuAction());

  for (auto* menu : {layer_hide_lock_menu, layer_style_menu, layer_fill_adjustment_menu, layer_menu_rasterize_menu_}) {
    menu->menuAction()->setMenuRole(QAction::NoRole);
  }
  // The Layer menu's rows, in display order (GitHub issue 627). Shortcuts fire from the
  // submenus too.
  layer_menu->addMenu(layer_new_menu);
  layer_menu->addMenu(new_fill_layer_menu);
  layer_menu->addMenu(new_adjustment_layer_menu);
  layer_menu->addSeparator();
  layer_menu->addAction(duplicate_layer_action);
  layer_menu->addMenu(layer_menu_rasterize_menu_);
  layer_menu->addMenu(layer_export_menu);
  layer_menu->addAction(delete_layer_action);
  layer_menu->addSeparator();
  layer_menu->addActions({rename_layer_action, layer_color_menu_->menuAction()});
  layer_menu->addMenu(layer_hide_lock_menu);
  layer_menu->addSeparator();
  layer_menu->addMenu(layer_style_menu);
  layer_menu->addMenu(layer_fill_adjustment_menu);
  layer_menu->addSeparator();
  layer_menu->addMenu(layer_mask_menu);
  layer_menu->addMenu(vector_mask_menu);
  layer_menu->addAction(layer_clipping_mask_action_);
  layer_menu->addSeparator();
  layer_menu->addMenu(layer_smart_objects_menu);
  layer_menu->addMenu(layer_shape_menu);
  layer_menu->addSeparator();
  layer_menu->addMenu(layer_fill_menu);
  layer_menu->addMenu(layer_arrange_menu);
  layer_menu->addMenu(layer_rotate_flip_menu);
  layer_menu->addMenu(layer_merge_menu);
  // Merge Selected to New Layer (Copy) (GitHub issue 475): Photoshop's Ctrl+Alt+E. In the layer
  // context menu's Merge submenu and on the window (the Layer menu's row count is pinned).
  layer_merge_selected_to_new_action_ = new QAction(tr("Merge Selected to New Layer (Copy)"), this);
  layer_merge_selected_to_new_action_->setObjectName(QStringLiteral("layerMergeSelectedToNewAction"));
  bind_action_text(layer_merge_selected_to_new_action_, QT_TR_NOOP("Merge Selected to New Layer (Copy)"));
  layer_merge_selected_to_new_action_->setIcon(simple_icon(QStringLiteral("merge")));
  layer_merge_selected_to_new_action_->setMenuRole(QAction::NoRole);
  register_hotkey(layer_merge_selected_to_new_action_, "layer.merge_selected_to_new",
                  QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_E));
  connect(layer_merge_selected_to_new_action_, &QAction::triggered, this, [this] { merge_selected_to_new_layer(); });
  addAction(layer_merge_selected_to_new_action_);
  register_document_action(layer_merge_selected_to_new_action_);
  // Next / Previous Blend Mode (GitHub issue 476): Photoshop's Shift+Plus and Shift+Minus step
  // the selected layers' mode down and up the Layers panel's list (with Brush or Healing Brush
  // active, that tool's Mode list). Window-only, like the actions above. Shift+= is the main keyboard's plus on US layouts: Qt matches that press
  // as Shift+= or as an unshifted +, never as Shift++, which the keypad and layouts with a
  // plain + key send.
  for (const auto& [object_name, text, hotkey_id, direction] :
       {std::tuple{"layerNextBlendModeAction", QT_TR_NOOP("Next Blend Mode"), "layer.blend_mode_next", 1},
        std::tuple{"layerPreviousBlendModeAction", QT_TR_NOOP("Previous Blend Mode"), "layer.blend_mode_previous",
                   -1}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id),
                    direction > 0 ? QList<QKeySequence>{QKeySequence(Qt::SHIFT | Qt::Key_Plus),
                                                        QKeySequence(Qt::SHIFT | Qt::Key_Equal)}
                                  : QList<QKeySequence>{QKeySequence(Qt::SHIFT | Qt::Key_Minus)});
    const int step = direction;
    connect(action, &QAction::triggered, this, [this, step] { step_layer_blend_mode(step); });
    addAction(action);
    register_document_action(action);
  }
  // One command per mode (GitHub issue 531): Photoshop's Shift+Alt+letter keys (Shift+Option
  // on macOS) set the mode directly, on the same target as Next / Previous Blend Mode. The ids
  // are permanent; a mode the target's list lacks (most of them for the Healing Brush) is ignored.
  struct BlendModeShortcut {
    BlendMode mode;
    const char* object_name;
    const char* text;
    const char* hotkey_id;
    Qt::Key key;
  };
  for (const auto& shortcut : std::initializer_list<BlendModeShortcut>{
           {BlendMode::Normal, "layerBlendNormalAction", QT_TR_NOOP("Blend Mode: Normal"), "layer.blend_mode.normal", Qt::Key_N},
           {BlendMode::Dissolve, "layerBlendDissolveAction", QT_TR_NOOP("Blend Mode: Dissolve"), "layer.blend_mode.dissolve", Qt::Key_I},
           {BlendMode::Darken, "layerBlendDarkenAction", QT_TR_NOOP("Blend Mode: Darken"), "layer.blend_mode.darken", Qt::Key_K},
           {BlendMode::Multiply, "layerBlendMultiplyAction", QT_TR_NOOP("Blend Mode: Multiply"), "layer.blend_mode.multiply", Qt::Key_M},
           {BlendMode::ColorBurn, "layerBlendColorBurnAction", QT_TR_NOOP("Blend Mode: Color Burn"), "layer.blend_mode.color_burn", Qt::Key_B},
           {BlendMode::LinearBurn, "layerBlendLinearBurnAction", QT_TR_NOOP("Blend Mode: Linear Burn"), "layer.blend_mode.linear_burn", Qt::Key_A},
           {BlendMode::Lighten, "layerBlendLightenAction", QT_TR_NOOP("Blend Mode: Lighten"), "layer.blend_mode.lighten", Qt::Key_G},
           {BlendMode::Screen, "layerBlendScreenAction", QT_TR_NOOP("Blend Mode: Screen"), "layer.blend_mode.screen", Qt::Key_S},
           {BlendMode::ColorDodge, "layerBlendColorDodgeAction", QT_TR_NOOP("Blend Mode: Color Dodge"), "layer.blend_mode.color_dodge", Qt::Key_D},
           {BlendMode::LinearDodge, "layerBlendLinearDodgeAction", QT_TR_NOOP("Blend Mode: Linear Dodge (Add)"), "layer.blend_mode.linear_dodge", Qt::Key_W},
           {BlendMode::Overlay, "layerBlendOverlayAction", QT_TR_NOOP("Blend Mode: Overlay"), "layer.blend_mode.overlay", Qt::Key_O},
           {BlendMode::SoftLight, "layerBlendSoftLightAction", QT_TR_NOOP("Blend Mode: Soft Light"), "layer.blend_mode.soft_light", Qt::Key_F},
           {BlendMode::HardLight, "layerBlendHardLightAction", QT_TR_NOOP("Blend Mode: Hard Light"), "layer.blend_mode.hard_light", Qt::Key_H},
           {BlendMode::VividLight, "layerBlendVividLightAction", QT_TR_NOOP("Blend Mode: Vivid Light"), "layer.blend_mode.vivid_light", Qt::Key_V},
           {BlendMode::LinearLight, "layerBlendLinearLightAction", QT_TR_NOOP("Blend Mode: Linear Light"), "layer.blend_mode.linear_light", Qt::Key_J},
           {BlendMode::PinLight, "layerBlendPinLightAction", QT_TR_NOOP("Blend Mode: Pin Light"), "layer.blend_mode.pin_light", Qt::Key_Z},
           {BlendMode::HardMix, "layerBlendHardMixAction", QT_TR_NOOP("Blend Mode: Hard Mix"), "layer.blend_mode.hard_mix", Qt::Key_L},
           {BlendMode::Difference, "layerBlendDifferenceAction", QT_TR_NOOP("Blend Mode: Difference"), "layer.blend_mode.difference", Qt::Key_E},
           {BlendMode::Exclusion, "layerBlendExclusionAction", QT_TR_NOOP("Blend Mode: Exclusion"), "layer.blend_mode.exclusion", Qt::Key_X},
           {BlendMode::Hue, "layerBlendHueAction", QT_TR_NOOP("Blend Mode: Hue"), "layer.blend_mode.hue", Qt::Key_U},
           {BlendMode::Saturation, "layerBlendSaturationAction", QT_TR_NOOP("Blend Mode: Saturation"), "layer.blend_mode.saturation", Qt::Key_T},
           {BlendMode::Color, "layerBlendColorAction", QT_TR_NOOP("Blend Mode: Color"), "layer.blend_mode.color", Qt::Key_C},
           {BlendMode::Luminosity, "layerBlendLuminosityAction", QT_TR_NOOP("Blend Mode: Luminosity"), "layer.blend_mode.luminosity", Qt::Key_Y},
       }) {
    auto* action = new QAction(tr(shortcut.text), this);
    action->setObjectName(QLatin1String(shortcut.object_name));
    bind_action_text(action, shortcut.text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(shortcut.hotkey_id), QKeySequence(Qt::SHIFT | Qt::ALT | shortcut.key));
    const auto mode = shortcut.mode;
    connect(action, &QAction::triggered, this, [this, mode] { set_blend_mode_from_shortcut(mode); });
    addAction(action);
    register_document_action(action);
  }
  connect(merge_visible_action, &QAction::triggered, this, [this] { merge_visible_to_new_layer(); });
  connect(merge_down_action, &QAction::triggered, this, [this] { merge_down(); });
  connect(rename_layer_action, &QAction::triggered, this, [this] { rename_active_layer(); });
  connect(delete_layer_action, &QAction::triggered, this, [this] { delete_active_layer(); });
  connect(fill_layer_action, &QAction::triggered, this, [this] { fill_active_layer(); });
  connect(fill_background_action, &QAction::triggered, this, [this] {
    fill_active_layer_with_color(canvas_->secondary_color(), tr("Fill background"), std::nullopt,
                                 canvas_->paint_intensity().background);
  });
  connect(clear_layer_action, &QAction::triggered, this, [this] { clear_active_layer(); });
  connect(flip_h_action, &QAction::triggered, this, [this] { flip_active_layer_horizontal(); });
  connect(flip_v_action, &QAction::triggered, this, [this] { flip_active_layer_vertical(); });
  connect(layer_up_action, &QAction::triggered, this, [this] { move_active_layer(1); });
  connect(layer_down_action, &QAction::triggered, this, [this] { move_active_layer(-1); });
  for (auto* action : {add_layer_action, add_folder_action, layer_new_menu->menuAction(),
                       new_adjustment_layer_menu->menuAction(), new_fill_layer_menu->menuAction(),
                       layer_mask_menu->menuAction(), vector_mask_menu->menuAction(),
                       layer_color_menu_->menuAction(), layer_arrange_menu->menuAction(), layer_rotate_flip_menu->menuAction(),
                       layer_via_copy_action, layer_via_cut_action, add_mask_action, layer_clipping_mask_action_,
                       duplicate_layer_action, merge_visible_action, merge_down_action, rename_layer_action,
                       delete_layer_action, fill_layer_action, fill_background_action, clear_layer_action,
                       flip_h_action, flip_v_action, layer_up_action, layer_down_action}) {
    register_document_action(action);
  }

  auto* image_mode_menu = image_menu->addMenu(tr("&Mode"));
  image_mode_menu->setObjectName(QStringLiteral("imageModeMenu"));
  bind_action_text(image_mode_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Mode"));
  image_mode_rgb_action_ = image_mode_menu->addAction(tr("&RGB Color"));
  bind_action_text(image_mode_rgb_action_, QT_TR_NOOP("&RGB Color"));
  image_mode_rgb_action_->setObjectName(QStringLiteral("imageModeRgbAction"));
  image_mode_rgb_action_->setCheckable(true);
  image_mode_rgb_action_->setChecked(true);
  register_hotkey(image_mode_rgb_action_, "image.mode_rgb");
  connect(image_mode_rgb_action_, &QAction::triggered, this, [this] {
    if (has_active_document() && session().cmyk_proof) {
      set_document_cmyk_proof(false);
      return;
    }
    convert_document_to_rgb();
  });
  // CMYK Proof (docs/cmyk.md): still RGB pixels, shown through the working CMYK profile,
  // and saved as CMYK to JPEG, TIFF and flattened PDF.
  image_mode_cmyk_proof_action_ = image_mode_menu->addAction(tr("&CMYK Proof"));
  bind_action_text(image_mode_cmyk_proof_action_, QT_TR_NOOP("&CMYK Proof"));
  image_mode_cmyk_proof_action_->setObjectName(QStringLiteral("imageModeCmykProofAction"));
  image_mode_cmyk_proof_action_->setCheckable(true);
  register_hotkey(image_mode_cmyk_proof_action_, "image.mode_cmyk_proof");
  connect(image_mode_cmyk_proof_action_, &QAction::triggered, this, [this] { set_document_cmyk_proof(true); });
  image_mode_indexed_action_ = image_mode_menu->addAction(tr("&Indexed (Palette)..."));
  bind_action_text(image_mode_indexed_action_, QT_TR_NOOP("&Indexed (Palette)..."));
  image_mode_indexed_action_->setObjectName(QStringLiteral("imageModeIndexedAction"));
  image_mode_indexed_action_->setCheckable(true);
  register_hotkey(image_mode_indexed_action_, "image.mode_indexed");
  connect(image_mode_indexed_action_, &QAction::triggered, this, [this] {
    convert_document_to_indexed();
    // Indexed replaces CMYK Proof, as one mode replaces another.
    if (has_active_document() && std::as_const(document()).palette_editing().has_value() && session().cmyk_proof) {
      static_cast<void>(set_session_cmyk_proof(session(), false));
    }
  });
  auto* image_mode_group = new QActionGroup(this);
  image_mode_group->setExclusive(true);
  image_mode_group->addAction(image_mode_rgb_action_);
  image_mode_group->addAction(image_mode_cmyk_proof_action_);
  image_mode_group->addAction(image_mode_indexed_action_);
  // Bits per channel (docs/high-bit-depth.md). Shown while deep editing is on.
  auto* depth_separator = image_mode_menu->addSeparator();
  depth_separator->setObjectName(QStringLiteral("imageModeDepthSeparator"));
  auto* image_depth_group = new QActionGroup(this);
  image_depth_group->setExclusive(true);
  const auto add_depth_action = [this, image_mode_menu, image_depth_group](
                                    const char* source, const char* object_name, const char* hotkey_id,
                                    BitDepth depth) {
    auto* action = image_mode_menu->addAction(tr(source));
    bind_action_text(action, source);
    action->setObjectName(QString::fromLatin1(object_name));
    action->setCheckable(true);
    image_depth_group->addAction(action);
    register_hotkey(action, hotkey_id);
    connect(action, &QAction::triggered, this, [this, depth] { convert_document_bit_depth(depth); });
    register_document_action(action);
    return action;
  };
  image_mode_8_bit_action_ = add_depth_action(QT_TR_NOOP("&8 Bits/Channel"), "imageMode8BitAction",
                                              "image.mode_8_bit", BitDepth::UInt8);
  image_mode_16_bit_action_ = add_depth_action(QT_TR_NOOP("&16 Bits/Channel"), "imageMode16BitAction",
                                               "image.mode_16_bit", BitDepth::UInt16);
  image_mode_32_bit_action_ = add_depth_action(QT_TR_NOOP("&32 Bits/Channel"), "imageMode32BitAction",
                                               "image.mode_32_bit", BitDepth::Float32);
  image_mode_8_bit_action_->setChecked(true);
  for (auto* action : {depth_separator, image_mode_8_bit_action_, image_mode_16_bit_action_,
                       image_mode_32_bit_action_}) {
    action->setVisible(deep_editing_enabled());
  }
  snap_layer_to_palette_action_ = image_menu->addAction(tr("Snap &Layer to Palette"));
  bind_action_text(snap_layer_to_palette_action_, QT_TR_NOOP("Snap &Layer to Palette"));
  snap_layer_to_palette_action_->setObjectName(QStringLiteral("imageSnapLayerToPaletteAction"));
  register_hotkey(snap_layer_to_palette_action_, "image.snap_layer_to_palette");
  connect(snap_layer_to_palette_action_, &QAction::triggered, this, [this] { snap_layers_to_palette(true); });
  snap_image_to_palette_action_ = image_menu->addAction(tr("Snap Image to Pal&ette"));
  bind_action_text(snap_image_to_palette_action_, QT_TR_NOOP("Snap Image to Pal&ette"));
  snap_image_to_palette_action_->setObjectName(QStringLiteral("imageSnapImageToPaletteAction"));
  register_hotkey(snap_image_to_palette_action_, "image.snap_image_to_palette");
  connect(snap_image_to_palette_action_, &QAction::triggered, this, [this] { snap_layers_to_palette(false); });
  for (auto* action : {image_mode_menu->menuAction(), image_mode_rgb_action_, image_mode_cmyk_proof_action_,
                       image_mode_indexed_action_,
                       snap_layer_to_palette_action_, snap_image_to_palette_action_}) {
    register_document_action(action);
  }
  image_menu->addSeparator();

  auto* adjustments_menu = image_menu->addMenu(tr("&Adjustments"));
  adjustments_menu->setObjectName(QStringLiteral("imageAdjustmentsMenu"));
  const auto add_adjustment_action = [this, adjustments_menu](const char* source, const QString& object_name,
                                                              const QString& identifier,
                                                              const QKeySequence& shortcut = {}) {
    auto* action = adjustments_menu->addAction(tr(source));
    bind_action_text(action, source);
    const auto label = action->text();
    action->setObjectName(object_name);
    action->setIcon(simple_icon(letter_icon_text(label)));
    register_hotkey(action, identifier, shortcut);
    action->setProperty("patchy.filterIdentifier", identifier);
    connect(action, &QAction::triggered, this, [this, identifier] { apply_filter(identifier); });
    register_document_action(action);
    return action;
  };
  // The kinds that also exist as adjustment layers open that layer's dialog and apply its
  // transfer to the active layer (#528). Labels share the New Adjustment Layer menu's text.
  const auto add_adjustment_dialog_action = [this, adjustments_menu](const char* source, const QString& object_name,
                                                                     const QString& identifier,
                                                                     const QString& icon_label,
                                                                     void (MainWindow::*open_dialog)(),
                                                                     const QKeySequence& shortcut = {}) {
    auto* action = adjustments_menu->addAction(tr(source));
    bind_action_text(action, source);
    action->setObjectName(object_name);
    action->setIcon(simple_icon(icon_label));
    register_hotkey(action, identifier, shortcut);
    connect(action, &QAction::triggered, this, [this, open_dialog] { (this->*open_dialog)(); });
    register_document_action(action);
    return action;
  };
  // Tonal commands first, then color, then the remapping commands, then the one-step autos.
  add_adjustment_dialog_action(QT_TR_NOOP("&Brightness/Contrast..."),
                               QStringLiteral("imageAdjustBrightnessContrastAction"),
                               QStringLiteral("patchy.filters.brightness_contrast"), QStringLiteral("B/C"),
                               &MainWindow::brightness_contrast_dialog);
  auto* levels_action = adjustments_menu->addAction(tr("&Levels..."));
  levels_action->setObjectName(QStringLiteral("imageAdjustLevelsAction"));
  levels_action->setIcon(simple_icon(QStringLiteral("LVL")));
  register_hotkey(levels_action, "image.levels", QKeySequence(Qt::CTRL | Qt::Key_L));
  connect(levels_action, &QAction::triggered, this, [this] { levels_dialog(); });
  register_document_action(levels_action);
  auto* curves_action = adjustments_menu->addAction(tr("&Curves..."));
  curves_action->setObjectName(QStringLiteral("imageAdjustCurvesAction"));
  curves_action->setIcon(simple_icon(QStringLiteral("CRV")));
  register_hotkey(curves_action, "image.curves", QKeySequence(Qt::CTRL | Qt::Key_M));
  connect(curves_action, &QAction::triggered, this, [this] { curves_dialog(); });
  register_document_action(curves_action);
  add_adjustment_dialog_action(QT_TR_NOOP("E&xposure..."), QStringLiteral("imageAdjustExposureAction"),
                               QStringLiteral("image.exposure"), QStringLiteral("EXP"), &MainWindow::exposure_dialog);
  adjustments_menu->addSeparator();
  add_adjustment_dialog_action(QT_TR_NOOP("&Vibrance..."), QStringLiteral("imageAdjustVibranceAction"),
                               QStringLiteral("image.vibrance"), QStringLiteral("VIB"), &MainWindow::vibrance_dialog);
  auto* hue_saturation_action = adjustments_menu->addAction(tr("&Hue/Saturation..."));
  hue_saturation_action->setObjectName(QStringLiteral("imageAdjustHueSaturationAction"));
  hue_saturation_action->setIcon(simple_icon(QStringLiteral("HSL")));
  register_hotkey(hue_saturation_action, "image.hue_saturation", QKeySequence(Qt::CTRL | Qt::Key_U));
  connect(hue_saturation_action, &QAction::triggered, this, [this] { hue_saturation_dialog(); });
  register_document_action(hue_saturation_action);
  auto* color_balance_action = adjustments_menu->addAction(tr("Color Balanc&e..."));
  color_balance_action->setObjectName(QStringLiteral("imageAdjustColorBalanceAction"));
  color_balance_action->setIcon(simple_icon(QStringLiteral("CB")));
  register_hotkey(color_balance_action, "image.color_balance", QKeySequence(Qt::CTRL | Qt::Key_B));
  connect(color_balance_action, &QAction::triggered, this, [this] { color_balance_dialog(); });
  register_document_action(color_balance_action);
  add_adjustment_dialog_action(QT_TR_NOOP("Blac&k && White..."), QStringLiteral("imageAdjustBlackWhiteAction"),
                               QStringLiteral("image.black_white"), QStringLiteral("BW"),
                               &MainWindow::black_white_dialog,
                               QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_B));
  add_adjustment_dialog_action(QT_TR_NOOP("Photo &Filter..."), QStringLiteral("imageAdjustPhotoFilterAction"),
                               QStringLiteral("image.photo_filter"), QStringLiteral("PHF"),
                               &MainWindow::photo_filter_dialog);
  add_adjustment_dialog_action(QT_TR_NOOP("Channel &Mixer..."), QStringLiteral("imageAdjustChannelMixerAction"),
                               QStringLiteral("image.channel_mixer"), QStringLiteral("MIX"),
                               &MainWindow::channel_mixer_dialog);
  add_adjustment_dialog_action(QT_TR_NOOP("Color L&ookup..."), QStringLiteral("imageAdjustColorLookupAction"),
                               QStringLiteral("image.color_lookup"), QStringLiteral("LUT"),
                               &MainWindow::color_lookup_dialog);
  adjustments_menu->addSeparator();
  add_adjustment_action(QT_TR_NOOP("&Invert"), QStringLiteral("imageAdjustInvertAction"),
                        QStringLiteral("patchy.filters.invert"), QKeySequence(Qt::CTRL | Qt::Key_I));
  add_adjustment_action(QT_TR_NOOP("&Posterize"), QStringLiteral("imageAdjustPosterizeAction"),
                        QStringLiteral("patchy.filters.posterize"));
  add_adjustment_action(QT_TR_NOOP("&Threshold"), QStringLiteral("imageAdjustThresholdAction"),
                        QStringLiteral("patchy.filters.threshold"));
  add_adjustment_dialog_action(QT_TR_NOOP("&Gradient Map..."), QStringLiteral("imageAdjustGradientMapAction"),
                               QStringLiteral("image.gradient_map"), QStringLiteral("GRM"),
                               &MainWindow::gradient_map_dialog);
  add_adjustment_dialog_action(QT_TR_NOOP("&Selective Color..."), QStringLiteral("imageAdjustSelectiveColorAction"),
                               QStringLiteral("image.selective_color"), QStringLiteral("SC"),
                               &MainWindow::selective_color_dialog);
  add_adjustment_dialog_action(QT_TR_NOOP("Clarity..."), QStringLiteral("imageAdjustClarityAction"),
                               QStringLiteral("image.clarity"), QStringLiteral("CLR"), &MainWindow::clarity_dialog);
  add_adjustment_dialog_action(QT_TR_NOOP("Grain..."), QStringLiteral("imageAdjustGrainAction"),
                               QStringLiteral("image.grain"), QStringLiteral("GRN"), &MainWindow::grain_dialog);
  adjustments_menu->addSeparator();
  add_adjustment_action(QT_TR_NOOP("&Desaturate"), QStringLiteral("imageAdjustDesaturateAction"),
                        QStringLiteral("patchy.filters.desaturate"),
                        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_U));
  add_adjustment_action(QT_TR_NOOP("&Auto Tone"), QStringLiteral("imageAdjustAutoToneAction"),
                        QStringLiteral("patchy.filters.auto_tone"),
                        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
  add_adjustment_action(QT_TR_NOOP("Auto Co&ntrast"), QStringLiteral("imageAdjustAutoContrastAction"),
                        QStringLiteral("patchy.filters.auto_contrast"),
                        QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_L));
  add_adjustment_action(QT_TR_NOOP("Auto Colo&r"), QStringLiteral("imageAdjustAutoColorAction"),
                        QStringLiteral("patchy.filters.auto_color"),
                        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));
  auto* auto_all_action = adjustments_menu->addAction(tr("A&uto All"));
  bind_action_text(auto_all_action, QT_TR_NOOP("A&uto All"));
  auto_all_action->setObjectName(QStringLiteral("imageAdjustAutoAllAction"));
  auto_all_action->setIcon(simple_icon(QStringLiteral("AA")));
  register_hotkey(auto_all_action, "image.auto_all");
  connect(auto_all_action, &QAction::triggered, this, [this] { auto_all_adjustments(); });
  register_document_action(auto_all_action);
  image_menu->addSeparator();

  {
    // A second, independent copy of the document in a new tab; also on the document tab's
    // menu, for the clicked document (docs/document-tabs.md).
    auto* duplicate_document_action = image_menu->addAction(QString());
    duplicate_document_action->setObjectName(QStringLiteral("imageDuplicateDocumentAction"));
    bind_action_text(duplicate_document_action,
                     QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "D&uplicate Document"));
    bind_translated_status_tip(
        duplicate_document_action,
        QT_TR_NOOP("Open a copy of this document in a new tab, with its layers and history, to save under a new name"));
    apply_bound_translation(duplicate_document_action);
    register_hotkey(duplicate_document_action, QStringLiteral("image.duplicate_document"));
    connect(duplicate_document_action, &QAction::triggered, this, [this] {
      if (has_active_document()) {
        duplicate_document_session(session().session_id);
      }
    });
    register_document_action(duplicate_document_action);
  }
  auto* image_size_action = image_menu->addAction(tr("&Image Size..."));
  image_size_action->setObjectName(QStringLiteral("imageSizeAction"));
  auto* canvas_size_action = image_menu->addAction(tr("&Canvas Size..."));
  canvas_size_action->setObjectName(QStringLiteral("imageCanvasSizeAction"));
  auto* crop_action = image_menu->addAction(tr("Cro&p to Selection"));
  crop_action->setObjectName(QStringLiteral("imageCropToSelectionAction"));
  auto* crop_advanced_action = image_menu->addAction(tr("Crop to Selection (Advance&d)..."));
  crop_advanced_action->setObjectName(QStringLiteral("imageCropToSelectionAdvancedAction"));
  bind_translated_status_tip(
      crop_advanced_action,
      QT_TR_NOOP("Open Canvas Size prefilled with the selection so the crop can be adjusted before it is applied"));
  apply_bound_translation(crop_advanced_action);
  {
    // Image > Trim... (GitHub issue 297).
    auto* trim_action = image_menu->addAction(QString());
    trim_action->setObjectName(QStringLiteral("imageTrimAction"));
    bind_action_text(trim_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "T&rim..."));
    bind_translated_status_tip(
        trim_action, QT_TR_NOOP("Crop away the transparent or single-color edges of the image"));
    apply_bound_translation(trim_action);
    trim_action->setIcon(simple_icon(QStringLiteral("crop")));
    register_hotkey(trim_action, QStringLiteral("image.trim"));
    connect(trim_action, &QAction::triggered, this, [this] { trim_canvas_dialog(); });
    register_document_action(trim_action);
  }
  {
    auto* fit_artboards_action = image_menu->addAction(QString());
    fit_artboards_action->setObjectName(QStringLiteral("imageFitCanvasToArtboardsAction"));
    bind_action_text(fit_artboards_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Fit Canvas to Art&boards"));
    bind_translated_status_tip(fit_artboards_action,
                               QT_TR_NOOP("Shrink or grow the canvas to just hold the artboards and the layers beside them"));
    apply_bound_translation(fit_artboards_action);
    register_hotkey(fit_artboards_action, QStringLiteral("image.fit_canvas_to_artboards"));
    connect(fit_artboards_action, &QAction::triggered, this, [this] { fit_canvas_to_artboards_command(); });
    register_document_action(fit_artboards_action);
  }
  image_menu->addSeparator();
  // Image > Rotate & Flip holds the turns and flips; Layer > Rotate & Flip has the same set
  // for the selected layers.
  auto* image_rotate_flip_menu = image_menu->addMenu(tr("Ro&tate && Flip"));
  image_rotate_flip_menu->setObjectName(QStringLiteral("imageRotateFlipMenu"));
  bind_action_text(image_rotate_flip_menu->menuAction(),
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Ro&tate && Flip"));
  image_rotate_flip_menu->menuAction()->setIcon(simple_icon(QStringLiteral("rotate")));
  // "Right" is the 90-degree clockwise turn and "Left" the counterclockwise one; the object
  // names and hotkey ids keep their persisted clockwise/counterclockwise identities.
  auto* rotate_cw_action = image_rotate_flip_menu->addAction(tr("Rotate &Right"));
  auto* rotate_ccw_action = image_rotate_flip_menu->addAction(tr("Rotate &Left"));
  auto* rotate_180_action = image_rotate_flip_menu->addAction(tr("Rotate 1&80"));
  auto* rotate_arbitrary_action = image_rotate_flip_menu->addAction(tr("Rotate &Arbitrary..."));
  // Whole-image flips beside the rotations (GitHub issue 139).
  image_rotate_flip_menu->addSeparator();
  auto* image_flip_h_action = image_rotate_flip_menu->addAction(tr("Flip &Horizontal"));
  auto* image_flip_v_action = image_rotate_flip_menu->addAction(tr("Flip &Vertical"));
  rotate_180_action->setObjectName(QStringLiteral("imageRotate180Action"));
  image_flip_h_action->setObjectName(QStringLiteral("imageFlipHorizontalAction"));
  image_flip_v_action->setObjectName(QStringLiteral("imageFlipVerticalAction"));
  bind_action_text(rotate_180_action, QT_TR_NOOP("Rotate 1&80"));
  bind_action_text(image_flip_h_action, QT_TR_NOOP("Flip &Horizontal"));
  bind_action_text(image_flip_v_action, QT_TR_NOOP("Flip &Vertical"));
  bind_translated_status_tip(rotate_180_action, QT_TR_NOOP("Rotate the canvas 180 degrees"));
  bind_translated_status_tip(image_flip_h_action, QT_TR_NOOP("Mirror the whole image left to right"));
  bind_translated_status_tip(image_flip_v_action, QT_TR_NOOP("Mirror the whole image top to bottom"));
  for (auto* action : {rotate_180_action, image_flip_h_action, image_flip_v_action}) {
    apply_bound_translation(action);
  }
  rotate_180_action->setIcon(simple_icon(QStringLiteral("rotate")));
  image_flip_h_action->setIcon(simple_icon(QStringLiteral("FH")));
  image_flip_v_action->setIcon(simple_icon(QStringLiteral("FV")));
  register_hotkey(rotate_180_action, "image.rotate_180");
  register_hotkey(image_flip_h_action, "image.flip_horizontal");
  register_hotkey(image_flip_v_action, "image.flip_vertical");
  connect(rotate_180_action, &QAction::triggered, this, [this] { rotate_canvas_180(); });
  connect(image_flip_h_action, &QAction::triggered, this, [this] { flip_canvas_horizontal(); });
  connect(image_flip_v_action, &QAction::triggered, this, [this] { flip_canvas_vertical(); });
  for (auto* action : {rotate_180_action, image_flip_h_action, image_flip_v_action}) {
    register_document_action(action);
  }
  rotate_cw_action->setObjectName(QStringLiteral("imageRotateClockwiseAction"));
  rotate_ccw_action->setObjectName(QStringLiteral("imageRotateCounterclockwiseAction"));
  rotate_arbitrary_action->setObjectName(QStringLiteral("imageRotateArbitraryAction"));
  bind_translated_status_tip(rotate_cw_action, QT_TR_NOOP("Rotate the canvas 90 degrees clockwise"));
  apply_bound_translation(rotate_cw_action);
  bind_translated_status_tip(rotate_ccw_action, QT_TR_NOOP("Rotate the canvas 90 degrees counterclockwise"));
  apply_bound_translation(rotate_ccw_action);
  bind_translated_status_tip(rotate_arbitrary_action, QT_TR_NOOP("Rotate the canvas by any angle, enlarging it to fit"));
  apply_bound_translation(rotate_arbitrary_action);
  image_size_action->setIcon(simple_icon(QStringLiteral("IS")));
  canvas_size_action->setIcon(simple_icon(QStringLiteral("CS")));
  crop_action->setIcon(simple_icon(QStringLiteral("crop")));
  crop_advanced_action->setIcon(simple_icon(QStringLiteral("crop")));
  rotate_cw_action->setIcon(simple_icon(QStringLiteral("rotate")));
  rotate_ccw_action->setIcon(simple_icon(QStringLiteral("rotate")));
  rotate_arbitrary_action->setIcon(simple_icon(QStringLiteral("rotate")));
  register_hotkey(image_size_action, "image.size", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_I));
  register_hotkey(canvas_size_action, "image.canvas_size", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
  // Plain C now belongs to the Crop tool (tools.crop); the menu command keeps
  // its persisted id but ships without a default, like Photoshop's Image menu.
  register_hotkey(crop_action, "image.crop_to_selection");
  register_hotkey(crop_advanced_action, "image.crop_to_selection_advanced");
  register_hotkey(rotate_cw_action, "image.rotate_cw", QKeySequence(Qt::CTRL | Qt::Key_BracketRight));
  register_hotkey(rotate_ccw_action, "image.rotate_ccw", QKeySequence(Qt::CTRL | Qt::Key_BracketLeft));
  register_hotkey(rotate_arbitrary_action, "image.rotate_arbitrary");
  auto* shift_seams_action = image_menu->addAction(tr("Shift &Seams to Center"));
  shift_seams_action->setObjectName(QStringLiteral("imageShiftSeamsAction"));
  shift_seams_action->setStatusTip(tr("Wrap the image by half its size so tiling seams land in the middle; press again to shift back"));
  bind_translated_status_tip(
      shift_seams_action,
      "Wrap the image by half its size so tiling seams land in the middle; press again to shift back");
  register_hotkey(shift_seams_action, "image.shift_seams");
  connect(image_size_action, &QAction::triggered, this, [this] { resize_image_dialog(); });
  connect(canvas_size_action, &QAction::triggered, this, [this] { resize_canvas_dialog(); });
  connect(crop_action, &QAction::triggered, this, [this] { crop_to_selection(); });
  connect(crop_advanced_action, &QAction::triggered, this, [this] { crop_to_selection_advanced(); });
  connect(rotate_cw_action, &QAction::triggered, this, [this] { rotate_canvas_clockwise(); });
  connect(rotate_ccw_action, &QAction::triggered, this, [this] { rotate_canvas_counterclockwise(); });
  connect(rotate_arbitrary_action, &QAction::triggered, this, [this] { rotate_canvas_arbitrary(); });
  connect(shift_seams_action, &QAction::triggered, this, [this] { toggle_tile_seam_offset(); });
  auto* divide_photos_action = image_menu->addAction(tr("Divide Scanned P&hotos..."));
  bind_action_text(divide_photos_action, QT_TR_NOOP("Divide Scanned P&hotos..."));
  divide_photos_action->setObjectName(QStringLiteral("imageDivideScannedPhotosAction"));
  divide_photos_action->setStatusTip(tr("Detect the photos in this image and open or save each one as its own image"));
  bind_translated_status_tip(
      divide_photos_action,
      "Detect the photos in this image and open or save each one as its own image");
  register_hotkey(divide_photos_action, "image.divide_photos");
  connect(divide_photos_action, &QAction::triggered, this, [this] { divide_current_document_photos(); });
  // TrustMark (docs/watermarks.md): embeds only; Patchy has no command that removes a watermark.
  auto* invisible_watermark_action = image_menu->addAction(tr("Add In&visible Watermark..."));
  bind_action_text(invisible_watermark_action, QT_TR_NOOP("Add In&visible Watermark..."));
  invisible_watermark_action->setObjectName(QStringLiteral("imageAddInvisibleWatermarkAction"));
  invisible_watermark_action->setMenuRole(QAction::NoRole);
  bind_translated_status_tip(invisible_watermark_action,
                             QT_TR_NOOP("Hide a short message that anyone can read in the active layer's pixels "
                                        "with Adobe TrustMark"));
  apply_bound_translation(invisible_watermark_action);
  register_hotkey(invisible_watermark_action, "image.add_invisible_watermark");
  connect(invisible_watermark_action, &QAction::triggered, this, [this] { add_invisible_watermark(); });
  // The Layers panel's film button, also on the Image menu (GitHub issue 512); both toggle
  // the preview window.
  image_menu->addSeparator();
  auto* animation_preview_action = image_menu->addAction(tr("A&nimation Preview"));
  bind_action_text(animation_preview_action, QT_TR_NOOP("A&nimation Preview"));
  animation_preview_action->setObjectName(QStringLiteral("imageAnimationPreviewAction"));
  animation_preview_action->setMenuRole(QAction::NoRole);
  animation_preview_action->setIcon(simple_icon(QStringLiteral("film")));
  bind_translated_status_tip(animation_preview_action,
                             QT_TR_NOOP("Preview the layers as animation frames"));
  apply_bound_translation(animation_preview_action);
  register_hotkey(animation_preview_action, "image.animation_preview");
  connect(animation_preview_action, &QAction::triggered, this, [this] { toggle_animation_preview_window(); });
  // Image menu like GIMP (GitHub issue 97); the Layer menu is at its row bound, and the
  // Layers panel menu carries the same action where Photoshop users look for it.
  image_menu->addSeparator();
  image_flatten_action_ = image_menu->addAction(tr("&Flatten Image"));
  bind_action_text(image_flatten_action_, QT_TR_NOOP("&Flatten Image"));
  image_flatten_action_->setObjectName(QStringLiteral("imageFlattenAction"));
  image_flatten_action_->setIcon(simple_icon(QStringLiteral("merge")));
  bind_translated_status_tip(image_flatten_action_,
                             QT_TR_NOOP("Merge every visible layer into one opaque Background layer"));
  apply_bound_translation(image_flatten_action_);
  register_hotkey(image_flatten_action_, "image.flatten");
  connect(image_flatten_action_, &QAction::triggered, this, [this] { flatten_image(); });
  for (auto* action : {adjustments_menu->menuAction(), image_rotate_flip_menu->menuAction(), image_size_action,
                       canvas_size_action, crop_action,
                       rotate_cw_action, rotate_ccw_action, rotate_arbitrary_action, shift_seams_action,
                       divide_photos_action, invisible_watermark_action, animation_preview_action,
                       image_flatten_action_}) {
    register_document_action(action);
  }

  // Photoshop's Last Filter heads the menu with its keys (Ctrl+Alt+F; Control+Command+F
  // on macOS). Its text names the filter that ran last, and update_last_filter_action
  // enables it, not the document-action pass: it also needs a filter that ran.
  last_filter_action_ = filter_menu->addAction(tr("Last Filter"));
  last_filter_action_->setObjectName(QStringLiteral("filterLastFilterAction"));
  last_filter_action_->setProperty("patchy.channelViewBlocked", true);
  last_filter_action_->setStatusTip(tr("Apply the last filter again with the same settings"));
  bind_translated_status_tip(last_filter_action_, "Apply the last filter again with the same settings");
  register_hotkey(last_filter_action_, "filter.last",
                  platform_hotkey(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F),
                                  QKeySequence(Qt::META | Qt::CTRL | Qt::Key_F)));
  connect(last_filter_action_, &QAction::triggered, this, [this] { apply_last_filter(); });
  register_retranslation([this] { update_last_filter_action(); });
  update_last_filter_action();
  filter_menu->addSeparator();

  filter_convert_smart_filters_action_ =
      filter_menu->addAction(tr("Convert for Smart Filters"));
  filter_convert_smart_filters_action_->setObjectName(
      QStringLiteral("filterConvertForSmartFiltersAction"));
  filter_convert_smart_filters_action_->setProperty(
      "patchy.channelViewBlocked", true);
  filter_convert_smart_filters_action_->setIcon(
      simple_icon(QStringLiteral("SO")));
  filter_convert_smart_filters_action_->setStatusTip(tr("Convert the active layer to a Smart Object (the same as Layer > Smart Objects > Convert to Smart Object) so filters applied afterward stay editable"));
  bind_action_text(filter_convert_smart_filters_action_,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Convert for Smart Filters"));
  bind_translated_status_tip(
      filter_convert_smart_filters_action_,
      "Convert the active layer to a Smart Object (the same as Layer > Smart Objects > Convert to Smart Object) so filters applied afterward stay editable");
  apply_bound_translation(filter_convert_smart_filters_action_);
  refresh_action_tooltip(filter_convert_smart_filters_action_);
  register_hotkey(filter_convert_smart_filters_action_,
                  "filter.convert_for_smart_filters");
  connect(filter_convert_smart_filters_action_, &QAction::triggered, this,
          [this] { convert_for_smart_filters(); });
  register_document_action(filter_convert_smart_filters_action_);
  filter_menu->addSeparator();

  auto* filter_gallery_action = filter_menu->addAction(tr("Filter &Gallery..."));
  filter_gallery_action->setObjectName(QStringLiteral("filterGalleryAction"));
  filter_gallery_action->setProperty("patchy.channelViewBlocked", true);
  filter_gallery_action->setIcon(simple_icon(QStringLiteral("FX")));
  filter_gallery_action->setStatusTip(tr("Preview and apply visual filters and photo looks"));
  bind_action_text(filter_gallery_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Filter &Gallery..."));
  bind_translated_status_tip(filter_gallery_action, "Preview and apply visual filters and photo looks");
  apply_bound_translation(filter_gallery_action);
  refresh_action_tooltip(filter_gallery_action);
  register_hotkey(filter_gallery_action, "filter.gallery");
  connect(filter_gallery_action, &QAction::triggered, this, [this] { visual_filter_gallery_dialog(); });
  register_document_action(filter_gallery_action);

  // Develop Raw's tone and color controls on any pixel layer (GitHub issue 392).
  auto* camera_raw_filter_action = filter_menu->addAction(tr("Camera &Raw Filter..."));
  camera_raw_filter_action->setObjectName(QStringLiteral("filterCameraRawFilterAction"));
  camera_raw_filter_action->setProperty("patchy.channelViewBlocked", true);
  camera_raw_filter_action->setIcon(simple_icon(QStringLiteral("RAW")));
  camera_raw_filter_action->setStatusTip(tr("Adjust white balance, exposure, tone and color of the active layer"));
  bind_action_text(camera_raw_filter_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Camera &Raw Filter..."));
  bind_translated_status_tip(camera_raw_filter_action,
                             "Adjust white balance, exposure, tone and color of the active layer");
  apply_bound_translation(camera_raw_filter_action);
  refresh_action_tooltip(camera_raw_filter_action);
  register_hotkey(camera_raw_filter_action, "filter.camera_raw_filter",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A));
  connect(camera_raw_filter_action, &QAction::triggered, this, [this] { camera_raw_filter_dialog(); });
  register_document_action(camera_raw_filter_action);

  auto* liquify_action = filter_menu->addAction(tr("&Liquify..."));
  liquify_action->setObjectName(QStringLiteral("filterLiquifyAction"));
  liquify_action->setProperty("patchy.channelViewBlocked", true);
  liquify_action->setIcon(simple_icon(QStringLiteral("LIQ")));
  liquify_action->setStatusTip(tr("Push, pull, twist, pucker, or bloat pixels with a brush"));
  bind_action_text(liquify_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Liquify..."));
  bind_translated_status_tip(
      liquify_action,
      "Push, pull, twist, pucker, or bloat pixels with a brush");
  apply_bound_translation(liquify_action);
  refresh_action_tooltip(liquify_action);
  register_hotkey(liquify_action, "filter.liquify",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_X));
  connect(liquify_action, &QAction::triggered, this,
          [this] { liquify_dialog(); });
  register_document_action(liquify_action);
  auto* perspective_action = filter_menu->addAction(tr("&Perspective Planes..."));
  perspective_action->setObjectName(QStringLiteral("filterPerspectivePlanesAction"));
  perspective_action->setProperty("patchy.channelViewBlocked", true);
  perspective_action->setIcon(simple_icon(QStringLiteral("PP")));
  perspective_action->setStatusTip(tr("Paste, clone, or paint onto flat surfaces in perspective"));
  bind_action_text(perspective_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Perspective Planes..."));
  bind_translated_status_tip(perspective_action, "Paste, clone, or paint onto flat surfaces in perspective");
  apply_bound_translation(perspective_action);
  refresh_action_tooltip(perspective_action);
  register_hotkey(perspective_action, "filter.perspective_planes", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_V));
  connect(perspective_action, &QAction::triggered, this, [this] { perspective_planes_dialog(); });
  register_document_action(perspective_action);
  filter_menu->addSeparator();

  // Only builds with the G'MIC engine offer its library (docs/gmic.md). It sits below
  // Liquify and Perspective Planes in its own group: ui_filter_catalog_and_menu_contracts_are_stable
  // pins the first eight rows.
  if (gmic::engine_available()) {
    auto* gmic_library_action = filter_menu->addAction(tr("G'&MIC Filter Library..."));
    gmic_library_action->setObjectName(QStringLiteral("filterGmicLibraryAction"));
    gmic_library_action->setProperty("patchy.channelViewBlocked", true);
    gmic_library_action->setIcon(simple_icon(QStringLiteral("GM")));
    gmic_library_action->setStatusTip(tr("Browse and apply filters from the G'MIC library"));
    bind_action_text(gmic_library_action,
                     QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "G'&MIC Filter Library..."));
    bind_translated_status_tip(gmic_library_action, "Browse and apply filters from the G'MIC library");
    apply_bound_translation(gmic_library_action);
    refresh_action_tooltip(gmic_library_action);
    register_hotkey(gmic_library_action, "filter.gmic_library");
    connect(gmic_library_action, &QAction::triggered, this, [this] { gmic_filter_library_dialog(); });
    register_document_action(gmic_library_action);
    filter_menu->addSeparator();
  }
#ifdef Q_OS_WASM
  else {
    // The browser build ships no G'MIC engine, but the row stays so the library is
    // discoverable: a desktop-only command with its own message, which says that the
    // nearly 400 filters come with the desktop version (docs/wasm.md).
    auto* gmic_promo_action = filter_menu->addAction(tr("G'&MIC Filter Library..."));
    gmic_promo_action->setObjectName(QStringLiteral("filterGmicLibraryAction"));
    gmic_promo_action->setIcon(simple_icon(QStringLiteral("GM")));
    bind_action_text(gmic_promo_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "G'&MIC Filter Library..."));
    gmic_promo_action->setStatusTip(tr("Nearly 400 G'MIC filters, in the desktop version of Patchy"));
    bind_translated_status_tip(gmic_promo_action, "Nearly 400 G'MIC filters, in the desktop version of Patchy");
    apply_bound_translation(gmic_promo_action);
    refresh_action_tooltip(gmic_promo_action);
    filter_menu->addSeparator();
  }
  // No GEGL either (its filters run in a helper process): one desktop-only row stands
  // where the desktop build has the GEGL Filters submenu.
  auto* gegl_desktop_only_action = filter_menu->addAction(tr("GEGL Filters"));
  gegl_desktop_only_action->setObjectName(QStringLiteral("filterGeglFiltersAction"));
  gegl_desktop_only_action->setMenuRole(QAction::NoRole);
  bind_action_text(gegl_desktop_only_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "GEGL Filters"));
  filter_menu->addSeparator();
#endif
#ifndef Q_OS_WASM
  // GEGL's filters (docs/gegl-filters.md): Patchy's own GEGL, by GEGL category. Filled by
  // the scan; the first eight rows above stay pinned.
  gegl_filters_menu_ = filter_menu->addMenu(tr("GEGL Filters"));
  gegl_filters_menu_->setObjectName(QStringLiteral("geglFiltersMenu"));
  gegl_filters_menu_->menuAction()->setMenuRole(QAction::NoRole);
  gegl_filters_menu_->setToolTipsVisible(true);
  connect(gegl_filters_menu_, &QMenu::aboutToShow, this, [this] {
    if (gegl_filters_menu_stale_) {
      rebuild_gegl_filters_menu();
    }
  });
  filter_menu->addSeparator();
#endif

  const auto add_filter_submenu = [this, filter_menu](
                                      const char* object_name,
                                      FilterCategory category) {
    auto* menu = filter_menu->addMenu(filter_category_display_name(category));
    menu->setObjectName(QString::fromLatin1(object_name));
    QPointer<QAction> menu_action(menu->menuAction());
    register_retranslation([menu_action, category] {
      if (menu_action != nullptr) {
        menu_action->setText(filter_category_display_name(category));
      }
    });
    register_document_action(menu->menuAction());
    return menu;
  };
  auto* filter_photo_looks_menu = add_filter_submenu(
      "filterPhotoLooksMenu", FilterCategory::PhotoLooks);
  auto* filter_blur_menu =
      add_filter_submenu("filterBlurMenu", FilterCategory::Blur);
  auto* filter_sharpen_menu =
      add_filter_submenu("filterSharpenMenu", FilterCategory::Sharpen);
  auto* filter_distort_menu =
      add_filter_submenu("filterDistortMenu", FilterCategory::Distort);
  auto* filter_noise_menu =
      add_filter_submenu("filterNoiseMenu", FilterCategory::Noise);
  auto* filter_pixelate_menu =
      add_filter_submenu("filterPixelateMenu", FilterCategory::Pixelate);
  auto* filter_artistic_menu =
      add_filter_submenu("filterArtisticMenu", FilterCategory::Artistic);
  auto* filter_stylize_menu =
      add_filter_submenu("filterStylizeMenu", FilterCategory::Stylize);
  auto* filter_render_menu =
      add_filter_submenu("filterRenderMenu", FilterCategory::Render);
  const auto menu_for_filter = [filter_menu, filter_photo_looks_menu, filter_blur_menu, filter_sharpen_menu,
                                filter_distort_menu, filter_noise_menu, filter_pixelate_menu, filter_stylize_menu,
                                filter_render_menu, filter_artistic_menu](FilterCategory category) {
    switch (category) {
      case FilterCategory::PhotoLooks:
        return filter_photo_looks_menu;
      case FilterCategory::Blur:
        return filter_blur_menu;
      case FilterCategory::Sharpen:
        return filter_sharpen_menu;
      case FilterCategory::Distort:
        return filter_distort_menu;
      case FilterCategory::Noise:
        return filter_noise_menu;
      case FilterCategory::Pixelate:
        return filter_pixelate_menu;
      case FilterCategory::Stylize:
        return filter_stylize_menu;
      case FilterCategory::Render:
        return filter_render_menu;
      case FilterCategory::Artistic:
        return filter_artistic_menu;
      case FilterCategory::Uncategorized:
      case FilterCategory::Adjustment:
        return filter_menu;
    }
    return filter_menu;
  };

  // Catalog order everywhere, except Stylize, which grew in two batches and is
  // listed alphabetically by its English names (GitHub issue 496).
  std::vector<const FilterDefinition*> menu_filters;
  for (const auto& filter : filters_.filters()) {
    menu_filters.push_back(&filter);
  }
  std::stable_sort(menu_filters.begin(), menu_filters.end(),
                   [](const FilterDefinition* left, const FilterDefinition* right) {
                     const auto left_stylize = left->catalog.category == FilterCategory::Stylize;
                     const auto right_stylize = right->catalog.category == FilterCategory::Stylize;
                     if (left_stylize != right_stylize) {
                       return right_stylize;
                     }
                     return left_stylize && left->display_name < right->display_name;
                   });
  for (const auto* filter_pointer : menu_filters) {
    const auto& filter = *filter_pointer;
    const auto identifier = QString::fromStdString(filter.identifier);
    if (is_adjustment_only_filter(filter)) {
      continue;
    }
    const auto display_name = filter_display_name(filter);
    auto* action = menu_for_filter(filter.catalog.category)
                       ->addAction(escape_qaction_ampersands(display_name));
    action->setObjectName(filter_action_object_name(identifier));
    action->setProperty("patchy.channelViewBlocked", true);
    action->setProperty("patchy.filterIdentifier", identifier);
    action->setIcon(simple_icon(letter_icon_text(display_name)));
    action->setStatusTip(tr("Apply %1 to the active layer").arg(display_name));
    refresh_action_tooltip(action);
    QPointer<QAction> filter_action(action);
    register_retranslation([this, filter_action, identifier] {
      if (filter_action == nullptr) {
        return;
      }
      const auto* filter = filters_.find(identifier.toStdString());
      if (filter == nullptr) {
        return;
      }
      const auto display_name = filter_display_name(*filter);
      filter_action->setText(escape_qaction_ampersands(display_name));
      filter_action->setIcon(simple_icon(letter_icon_text(display_name)));
      filter_action->setStatusTip(tr("Apply %1 to the active layer").arg(display_name));
      refresh_action_tooltip(filter_action);
    });
    connect(action, &QAction::triggered, this, [this, identifier] { apply_filter(identifier); });
    register_document_action(action);
  }

#ifdef Q_OS_WIN
  // These two repeat the plug-in that ran last: a plug-in never previews on the canvas, so
  // "apply, look, undo, adjust" is the loop and they keep it short. Neither has a default
  // key: Ctrl+F is Help > Search Commands (as in Photoshop), and Photoshop's Ctrl+Alt+F
  // belongs to Filter > Last Filter, which repeats plug-ins too. Their text carries the plug-in's name and
  // they are enabled by update_legacy_plugin_repeat_actions, not as document
  // actions (they also need a plug-in that ran).
  plugins_repeat_last_action_ = plugins_menu->addAction(tr("Repeat Last Plug-in"));
  plugins_repeat_last_action_->setObjectName(QStringLiteral("pluginsRepeatLastAction"));
  plugins_repeat_last_action_->setProperty("patchy.channelViewBlocked", true);
  register_hotkey(plugins_repeat_last_action_, "plugins.repeat_last");
  connect(plugins_repeat_last_action_, &QAction::triggered, this, [this] { run_last_legacy_plugin(/*show_dialog=*/false); });
  plugins_last_settings_action_ = plugins_menu->addAction(tr("Last Plug-in Settings..."));
  plugins_last_settings_action_->setObjectName(QStringLiteral("pluginsLastSettingsAction"));
  plugins_last_settings_action_->setProperty("patchy.channelViewBlocked", true);
  register_hotkey(plugins_last_settings_action_, "plugins.last_settings");
  connect(plugins_last_settings_action_, &QAction::triggered, this, [this] { run_last_legacy_plugin(/*show_dialog=*/true); });
  register_retranslation([this] { update_legacy_plugin_repeat_actions(); });
  plugins_menu->addSeparator();
  // The plug-ins folder next to patchy.exe is the one obvious place for .8bf
  // files; both commands exist only where the plug-ins can run (docs/plugins.md).
  auto* open_plugins_folder_action = plugins_menu->addAction(tr("Open Plug-ins &Folder"));
  open_plugins_folder_action->setObjectName(QStringLiteral("pluginsOpenFolderAction"));
  open_plugins_folder_action->setIcon(simple_icon(QStringLiteral("8BF")));
  register_hotkey(open_plugins_folder_action, "plugins.open_folder");
  connect(open_plugins_folder_action, &QAction::triggered, this, [this] { open_legacy_plugins_folder(); });
  bind_action_text(open_plugins_folder_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Open Plug-ins &Folder"));
  auto* rescan_plugins_action = plugins_menu->addAction(tr("&Rescan Plug-in Folders"));
  rescan_plugins_action->setObjectName(QStringLiteral("pluginsRescanAction"));
  register_hotkey(rescan_plugins_action, "plugins.rescan");
  connect(rescan_plugins_action, &QAction::triggered, this, [this] { start_legacy_plugin_scan(true); });
  bind_action_text(rescan_plugins_action, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Rescan Plug-in Folders"));
#else
  // 8BF plug-ins are Windows binaries (the probe rejects them here with the same
  // message); a disabled note manages expectations up front.
  auto* legacy_windows_only_note = plugins_menu->addAction(tr("Legacy 8BF plug-ins run on Windows only"));
  legacy_windows_only_note->setObjectName(QStringLiteral("pluginsLegacyWindowsOnlyNote"));
  legacy_windows_only_note->setEnabled(false);
  bind_action_text(legacy_windows_only_note, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Legacy 8BF plug-ins run on Windows only"));
#endif
  legacy_plugins_menu_ = plugins_menu->addMenu(tr("Legacy Photoshop Plug-ins"));
  legacy_plugins_menu_->setObjectName(QStringLiteral("legacyPluginsMenu"));
  // Plugins > Companions > OpenAI and Gemini Image Tools via API Key (docs/openai-images.md,
  // docs/gemini-images.md): built in, owned by the window and placed at the top of the
  // Companions submenu by CompanionMenu.
  auto* openai_images_action = new QAction(tr("OpenAI Image Tools via API Key (built-in)..."), this);
  openai_images_action->setObjectName(QStringLiteral("pluginsOpenAiImagesAction"));
  openai_images_action->setMenuRole(QAction::NoRole);
  openai_images_action->setProperty(kWorksWithoutDocumentProperty, true);  // results open a new document
  register_hotkey(openai_images_action, "plugins.openai_images");
  bind_action_text(openai_images_action,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "OpenAI Image Tools via API Key (built-in)..."));
  auto* gemini_images_action = new QAction(tr("Gemini Image Tools via API Key (built-in)..."), this);
  gemini_images_action->setObjectName(QStringLiteral("pluginsGeminiImagesAction"));
  gemini_images_action->setMenuRole(QAction::NoRole);
  gemini_images_action->setProperty(kWorksWithoutDocumentProperty, true);
  register_hotkey(gemini_images_action, "plugins.gemini_images");
  bind_action_text(gemini_images_action,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Gemini Image Tools via API Key (built-in)..."));
#ifndef Q_OS_WASM
  connect(openai_images_action, &QAction::triggered, this,
          [this] { open_image_tools_dialog(ImageToolsProvider::OpenAi); });
  connect(gemini_images_action, &QAction::triggered, this,
          [this] { open_image_tools_dialog(ImageToolsProvider::Gemini); });
  // Plugins > Companions (docs/companions.md); the Plugins menu owns it.
  auto* companion_menu = new CompanionMenu(plugins_menu, *this);
  companion_menu->set_builtin_actions({openai_images_action, gemini_images_action});
#else
  // The web build has no companion apps to start and no network backend for the image tools'
  // requests. Its Companions submenu holds the two built-in entries, desktop-only commands.
  auto* companions_menu = plugins_menu->addMenu(QCoreApplication::translate("patchy::ui::CompanionMenu", "&Companions"));
  companions_menu->setObjectName(QStringLiteral("companionsMenu"));
  companions_menu->menuAction()->setMenuRole(QAction::NoRole);
  bind_translated_text(companions_menu, QT_TRANSLATE_NOOP("patchy::ui::CompanionMenu", "&Companions"),
                       "patchy::ui::CompanionMenu");
  companions_menu->addAction(openai_images_action);
  companions_menu->addAction(gemini_images_action);
#endif

  auto* zoom_in = view_menu->addAction(tr("Zoom &In"));
  auto* zoom_out = view_menu->addAction(tr("Zoom &Out"));
  auto* fit_on_screen = view_menu->addAction(tr("&Fit on Screen"));
  auto* fill_screen = view_menu->addAction(tr("Fi&ll Screen"));
  auto* zoom_reset = view_menu->addAction(tr("&Actual Pixels"));
  auto* zoom_200 = view_menu->addAction(tr("200%"));
  view_menu->addSeparator();
  // View rotation (docs/view-navigation-rotation.md): 15-degree steps and back upright; the
  // Rotate View tool (R) turns it freely. Only the view turns, so none of these is undoable.
  // The three commands share a submenu, which keeps the View menu short enough for a small
  // screen (GitHub issue 827); only the menu place moved, never an id. "Rotate View" is the
  // tool's source text, so the title shares its translations.
  {
    auto* rotate_menu = view_menu->addMenu(QString());
    rotate_menu->setObjectName(QStringLiteral("viewRotateMenu"));
    rotate_menu->menuAction()->setMenuRole(QAction::NoRole);
    bind_action_text(rotate_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Rotate View"));
    register_document_action(rotate_menu->menuAction());
    constexpr double kRotateViewStepDegrees = 15.0;
    const struct {
      const char* text;
      const char* object_name;
      const char* id;
      double step;
    } rotate_commands[] = {
        {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Rotate View Left"), "viewRotateLeftAction", "view.rotate_left",
         -kRotateViewStepDegrees},
        {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Rotate View Right"), "viewRotateRightAction", "view.rotate_right",
         kRotateViewStepDegrees},
        // Reset View (the options bar button's text; the command was Reset View Rotation until
        // it cleared the flips too, GitHub issue 865 follow-up; the id stays).
        {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Reset View"), "viewRotateResetAction", "view.rotate_reset",
         0.0},
    };
    for (const auto& command : rotate_commands) {
      auto* action = rotate_menu->addAction(QString());
      bind_action_text(action, command.text);
      action->setObjectName(QString::fromLatin1(command.object_name));
      action->setMenuRole(QAction::NoRole);
      register_hotkey(action, QString::fromLatin1(command.id));
      connect(action, &QAction::triggered, this, [this, step = command.step] {
        if (canvas_ == nullptr) {
          return;
        }
        if (step == 0.0) {
          canvas_->reset_view_turn();
        } else {
          canvas_->set_view_rotation(canvas_->view_rotation() + step);
        }
      });
      register_document_action(action);
    }
    // View > Rotate View > Flip Horizontal and Flip Vertical (GitHub issue 865): mirror the
    // view, never the pixels, per document and not saved, like the rotation
    // (docs/view-navigation-rotation.md). In the submenu, not the View menu's top level,
    // which has to fit a small screen (GitHub issue 827). The labels are Image > Flip's texts
    // without their markers; the menu path tells them apart in Search Commands.
    rotate_menu->addSeparator();
    const auto add_flip = [this, rotate_menu](const char* text, const char* object_name, const char* id,
                                              bool vertical) {
      auto* action = rotate_menu->addAction(QString());
      bind_action_text(action, text);
      action->setObjectName(QString::fromLatin1(object_name));
      action->setMenuRole(QAction::NoRole);
      action->setCheckable(true);
      register_hotkey(action, QString::fromLatin1(id));
      connect(action, &QAction::triggered, this, [this, vertical](bool checked) {
        if (canvas_ != nullptr) {
          if (vertical) {
            canvas_->set_view_flipped_vertically(checked);
          } else {
            canvas_->set_view_flipped_horizontally(checked);
          }
        }
        sync_view_flip_action();
      });
      register_document_action(action);
      return action;
    };
    view_flip_horizontal_action_ = add_flip(QT_TR_NOOP("Flip Horizontal"), "viewFlipHorizontalAction",
                                            "view.flip_horizontal", false);
    view_flip_vertical_action_ =
        add_flip(QT_TR_NOOP("Flip Vertical"), "viewFlipVerticalAction", "view.flip_vertical", true);
  }
  view_vector_preview_action_ = view_menu->addAction(tr("Dynamic Vector Preview"));
  view_vector_preview_action_->setObjectName(QStringLiteral("viewVectorPreviewAction"));
  view_vector_preview_action_->setCheckable(true);
  view_vector_preview_action_->setChecked(view_vector_preview_enabled_);
  register_hotkey(view_vector_preview_action_, "view.vector_preview");
  connect(view_vector_preview_action_, &QAction::toggled, this, [this](bool checked) {
    view_vector_preview_enabled_ = checked;
    for (const auto& session : sessions_) {
      session->canvas->set_vector_preview_enabled(checked);
    }
    save_view_settings();
    refresh_vector_preview_action();
  });
  view_menu->addSeparator();
  // Views of the canvas through the working CMYK profile (docs/cmyk.md). Application-wide
  // and deliberately not remembered: a forgotten proof view would make every document
  // look dull on the next start. The two share View > Proof, which keeps the View menu
  // short enough for a small screen (GitHub issue 827 follow-up); only the menu place
  // moved, never an id.
  auto* proof_menu = view_menu->addMenu(QString());
  proof_menu->setObjectName(QStringLiteral("viewProofMenu"));
  proof_menu->menuAction()->setMenuRole(QAction::NoRole);
  bind_action_text(proof_menu->menuAction(), QT_TR_NOOP("Proof"));
  register_document_action(proof_menu->menuAction());
  view_proof_colors_action_ = proof_menu->addAction(tr("Proof Colors"));
  view_proof_colors_action_->setObjectName(QStringLiteral("viewProofColorsAction"));
  view_proof_colors_action_->setMenuRole(QAction::NoRole);
  view_proof_colors_action_->setCheckable(true);
  register_hotkey(view_proof_colors_action_, "view.proof_colors");
  connect(view_proof_colors_action_, &QAction::toggled, this, [this] { refresh_proof_display(); });
  view_gamut_warning_action_ = proof_menu->addAction(tr("Gamut Warning"));
  view_gamut_warning_action_->setObjectName(QStringLiteral("viewGamutWarningAction"));
  view_gamut_warning_action_->setMenuRole(QAction::NoRole);
  view_gamut_warning_action_->setCheckable(true);
  register_hotkey(view_gamut_warning_action_, "view.gamut_warning");
  connect(view_gamut_warning_action_, &QAction::toggled, this, [this] { refresh_proof_display(); });
  // View > Extras (GitHub issue 420) hides or shows every overlay ticked in Show Extras
  // Options; it keeps the old Show Selection Edges command id (view.selection_edges), so
  // a custom Ctrl+H binding carries over. Per canvas, like Photoshop's. View > Show
  // holds the overlay toggles Extras covers, so the two read as one group between
  // separators (GitHub issue 420 follow-up); only the menu place moved, never an id.
  view_menu->addSeparator();
  view_extras_action_ = view_menu->addAction(tr("&Extras"));
  view_extras_action_->setObjectName(QStringLiteral("viewExtrasAction"));
  view_extras_action_->setCheckable(true);
  view_extras_action_->setChecked(true);
  auto* show_menu = view_menu->addMenu(tr("S&how"));
  show_menu->setObjectName(QStringLiteral("viewShowMenu"));
  auto* show_selection_edges_action = show_menu->addAction(tr("&Selection Edges"));
  show_selection_edges_action->setObjectName(QStringLiteral("viewShowSelectionEdgesAction"));
  show_selection_edges_action->setCheckable(true);
  show_selection_edges_action->setChecked(view_selection_edges_shown_);
  auto* target_path_action = show_menu->addAction(tr("&Target Path"));
  view_guides_action_ = show_menu->addAction(tr("G&uides"));
  view_grid_action_ = show_menu->addAction(tr("&Grid"));
  // Lines between pixels from the pixel grid threshold up (GitHub issues 239 and 600; 600% by
  // default); an app-wide preference.
  view_pixel_grid_action_ = show_menu->addAction(tr("Pi&xel Grid"));
  view_pixel_grid_action_->setObjectName(QStringLiteral("viewTogglePixelGridAction"));
  view_pixel_grid_action_->setMenuRole(QAction::NoRole);
  view_pixel_grid_action_->setCheckable(true);
  view_pixel_grid_action_->setChecked(view_pixel_grid_visible_);
  register_hotkey(view_pixel_grid_action_, "view.pixel_grid");
  // Outlines every pixel of the active layer that is not fully transparent (GitHub
  // discussion 745); an app-wide preference.
  view_painted_pixel_outline_action_ = show_menu->addAction(QString());
  bind_action_text(view_painted_pixel_outline_action_, QT_TR_NOOP("&Painted Pixel Outline"));
  view_painted_pixel_outline_action_->setObjectName(QStringLiteral("viewTogglePaintedPixelOutlineAction"));
  view_painted_pixel_outline_action_->setMenuRole(QAction::NoRole);
  view_painted_pixel_outline_action_->setCheckable(true);
  view_painted_pixel_outline_action_->setChecked(view_painted_pixel_outline_visible_);
  register_hotkey(view_painted_pixel_outline_action_, "view.painted_pixel_outline");
  outside_canvas_action_ = add_menu_command(
      show_menu, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Content Outside Canvas"), "viewContentOutsideCanvasAction",
      "view.content_outside_canvas", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Show layer content beyond the canvas edges"),
      [this] {
        show_outside_canvas_ = outside_canvas_action_->isChecked();
        for (const auto& session : sessions_) {
          if (session->canvas) session->canvas->set_show_outside_canvas(show_outside_canvas_);
        }
        save_view_settings();
      }, false);
  outside_canvas_action_->setCheckable(true);
  outside_canvas_action_->setChecked(show_outside_canvas_);
  show_menu->addSeparator();
  auto* painted_pixel_outline_options_action = show_menu->addAction(QString());
  bind_action_text(painted_pixel_outline_options_action, QT_TR_NOOP("Painted Pixel Outline &Options..."));
  painted_pixel_outline_options_action->setObjectName(QStringLiteral("viewPaintedPixelOutlineOptionsAction"));
  painted_pixel_outline_options_action->setMenuRole(QAction::NoRole);
  register_hotkey(painted_pixel_outline_options_action, "view.painted_pixel_outline_options");
  connect(painted_pixel_outline_options_action, &QAction::triggered, this,
          [this] { painted_pixel_outline_options_dialog(); });
  auto* extras_options_action = show_menu->addAction(tr("Show &Extras Options..."));
  extras_options_action->setObjectName(QStringLiteral("viewExtrasOptionsAction"));
  view_menu->addSeparator();
  view_rulers_action_ = view_menu->addAction(tr("&Rulers"));
  view_snap_action_ = view_menu->addAction(tr("&Snap"));
  view_lock_guides_action_ = view_menu->addAction(tr("Lock Guides"));
  auto* snap_to_menu = view_menu->addMenu(tr("Snap &To"));
  view_snap_guides_action_ = snap_to_menu->addAction(tr("Guides"));
  view_snap_grid_action_ = snap_to_menu->addAction(tr("Grid"));
  view_snap_document_action_ = snap_to_menu->addAction(tr("Document Bounds and Center"));
  view_snap_layers_action_ = snap_to_menu->addAction(tr("Layer Bounds and Centers"));
  view_snap_selection_action_ = snap_to_menu->addAction(tr("Selection Bounds and Center"));
  auto* guides_menu = view_menu->addMenu(tr("Guide Operations"));
  auto* new_guide_action = guides_menu->addAction(tr("New Guide..."));
  auto* new_guide_layout_action = guides_menu->addAction(tr("New Guide Layout..."));
  auto* clear_selected_guides_action = guides_menu->addAction(tr("Clear Selected Guides"));
  auto* clear_guides_action = guides_menu->addAction(tr("Clear Guides"));
  view_menu->addSeparator();
  // The two seamless tiling views share View > Seamless Tiling (GitHub issue 827 follow-up:
  // the View menu has to fit a small screen); only the menu place moved, never an id.
  auto* seamless_menu = view_menu->addMenu(QString());
  seamless_menu->setObjectName(QStringLiteral("viewSeamlessTilingMenu"));
  seamless_menu->menuAction()->setMenuRole(QAction::NoRole);
  bind_action_text(seamless_menu->menuAction(), QT_TR_NOOP("Seamless Tiling"));
  register_document_action(seamless_menu->menuAction());
  auto* tile_preview_action = seamless_menu->addAction(tr("Seamless &Tile Preview"));
  tile_preview_action->setObjectName(QStringLiteral("viewTilePreviewAction"));
  tile_preview_action->setMenuRole(QAction::NoRole);
  tile_preview_action->setCheckable(true);
  register_hotkey(tile_preview_action, "view.tile_preview");
  connect(tile_preview_action, &QAction::toggled, this,
          [this, tile_preview_action](bool checked) { set_tile_preview_visible(checked, tile_preview_action); });
  tiling_mode_action_ = seamless_menu->addAction(tr("Seamless Tiling in &Window"));
  tiling_mode_action_->setObjectName(QStringLiteral("viewTilingModeAction"));
  tiling_mode_action_->setMenuRole(QAction::NoRole);
  tiling_mode_action_->setCheckable(true);
  tiling_mode_action_->setStatusTip(tr("Repeat the document around itself in the window so tile seams are visible while painting"));
  bind_translated_status_tip(
      tiling_mode_action_,
      "Repeat the document around itself in the window so tile seams are visible while painting");
  register_hotkey(tiling_mode_action_, "view.show_tiling");
  // triggered (not toggled): activate_document_tab syncs the check from each canvas's
  // per-document state with setChecked, which must not re-apply to the canvas.
  connect(tiling_mode_action_, &QAction::triggered, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_tiling_preview_enabled(checked);
    }
  });
  register_document_action(tiling_mode_action_);
  view_menu->addSeparator();
  build_screen_mode_actions(*view_menu);
  // GitHub issue 584: Tab hides the toolbars and the panel column, and shows them again.
  // Like the scroll keys below it yields to a focused field or list (canvas_key_command_yields).
  hide_panels_action_ = view_menu->addAction(QString());
  bind_action_text(hide_panels_action_, QT_TR_NOOP("Hide &Panels"));
  hide_panels_action_->setObjectName(QStringLiteral("viewHidePanelsAction"));
  hide_panels_action_->setMenuRole(QAction::NoRole);
  hide_panels_action_->setCheckable(true);
  hide_panels_action_->setAutoRepeat(false);
  hide_panels_action_->setProperty(kWorksWithoutDocumentProperty, true);
  register_hotkey(hide_panels_action_, "view.hide_panels", QKeySequence(Qt::Key_Tab));
  connect(hide_panels_action_, &QAction::triggered, this, [this](bool checked) { set_panels_hidden(checked); });
  canvas_key_actions_.push_back(hide_panels_action_);
  // Home/End/Page Up/Page Down move the view (GitHub issue 584). Window commands with no
  // menu row, so they can be rebound; they act only with the canvas focused.
  const struct {
    const char* text;
    const char* object_name;
    const char* id;
    QKeySequence key;
    CanvasWidget::ViewScroll scroll;
  } scroll_commands[] = {
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll to Top-Left Corner"), "viewScrollTopLeftAction", "view.scroll_top_left",
       QKeySequence(Qt::Key_Home), CanvasWidget::ViewScroll::TopLeft},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll to Bottom-Right Corner"), "viewScrollBottomRightAction", "view.scroll_bottom_right",
       QKeySequence(Qt::Key_End), CanvasWidget::ViewScroll::BottomRight},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll Up One Screen"), "viewScrollPageUpAction", "view.scroll_page_up",
       QKeySequence(Qt::Key_PageUp), CanvasWidget::ViewScroll::PageUp},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll Down One Screen"), "viewScrollPageDownAction", "view.scroll_page_down",
       QKeySequence(Qt::Key_PageDown), CanvasWidget::ViewScroll::PageDown},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll Left One Screen"), "viewScrollPageLeftAction", "view.scroll_page_left",
       QKeySequence(Qt::SHIFT | Qt::Key_PageUp), CanvasWidget::ViewScroll::PageLeft},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Scroll Right One Screen"), "viewScrollPageRightAction", "view.scroll_page_right",
       QKeySequence(Qt::SHIFT | Qt::Key_PageDown), CanvasWidget::ViewScroll::PageRight},
  };
  for (const auto& command : scroll_commands) {
    auto* action = new QAction(this);
    bind_action_text(action, command.text);
    action->setObjectName(QString::fromLatin1(command.object_name));
    action->setProperty(kViewNavigationActionProperty, true);
    register_hotkey(action, QString::fromLatin1(command.id), command.key);
    addAction(action);
    connect(action, &QAction::triggered, this, [this, scroll = command.scroll] {
      if (canvas_ != nullptr) {
        canvas_->scroll_view(scroll);
      }
    });
    register_document_action(action);
    canvas_key_actions_.push_back(action);
  }
  zoom_in->setObjectName(QStringLiteral("viewZoomInAction"));
  zoom_out->setObjectName(QStringLiteral("viewZoomOutAction"));
  fit_on_screen->setObjectName(QStringLiteral("viewFitOnScreenAction"));
  fill_screen->setObjectName(QStringLiteral("viewFillScreenAction"));
  zoom_reset->setObjectName(QStringLiteral("viewActualPixelsAction"));
  zoom_200->setObjectName(QStringLiteral("viewZoom200Action"));
  target_path_action->setObjectName(QStringLiteral("viewToggleTargetPathAction"));
  view_rulers_action_->setObjectName(QStringLiteral("viewToggleRulersAction"));
  view_grid_action_->setObjectName(QStringLiteral("viewToggleGridAction"));
  view_guides_action_->setObjectName(QStringLiteral("viewToggleGuidesAction"));
  view_snap_action_->setObjectName(QStringLiteral("viewToggleSnapAction"));
  view_lock_guides_action_->setObjectName(QStringLiteral("viewLockGuidesAction"));
  snap_to_menu->setObjectName(QStringLiteral("viewSnapToMenu"));
  guides_menu->setObjectName(QStringLiteral("viewGuideOperationsMenu"));
  view_snap_guides_action_->setObjectName(QStringLiteral("viewSnapToGuidesAction"));
  view_snap_grid_action_->setObjectName(QStringLiteral("viewSnapToGridAction"));
  view_snap_document_action_->setObjectName(QStringLiteral("viewSnapToDocumentAction"));
  view_snap_layers_action_->setObjectName(QStringLiteral("viewSnapToLayersAction"));
  view_snap_selection_action_->setObjectName(QStringLiteral("viewSnapToSelectionAction"));
  new_guide_action->setObjectName(QStringLiteral("viewNewGuideAction"));
  new_guide_layout_action->setObjectName(QStringLiteral("viewNewGuideLayoutAction"));
  clear_selected_guides_action->setObjectName(QStringLiteral("viewClearSelectedGuidesAction"));
  clear_guides_action->setObjectName(QStringLiteral("viewClearGuidesAction"));
  zoom_in->setIcon(simple_icon(QStringLiteral("zoomIn")));
  zoom_out->setIcon(simple_icon(QStringLiteral("zoomOut")));
  fit_on_screen->setIcon(simple_icon(QStringLiteral("fit")));
  fill_screen->setIcon(simple_icon(QStringLiteral("fill")));
  zoom_reset->setIcon(simple_icon(QStringLiteral("1x")));
  view_extras_action_->setIcon(simple_icon(QStringLiteral("SE")));
  view_rulers_action_->setIcon(simple_icon(QStringLiteral("RU")));
  view_grid_action_->setIcon(simple_icon(QStringLiteral("GRD")));
  view_guides_action_->setIcon(simple_icon(QStringLiteral("GDE")));
  view_snap_action_->setIcon(simple_icon(QStringLiteral("SN")));
  view_lock_guides_action_->setIcon(simple_icon(QStringLiteral("LK")));
  new_guide_action->setIcon(simple_icon(QStringLiteral("NG")));
  new_guide_layout_action->setIcon(simple_icon(QStringLiteral("NGL")));
  clear_selected_guides_action->setIcon(simple_icon(QStringLiteral("CSG")));
  clear_guides_action->setIcon(simple_icon(QStringLiteral("CG")));
  target_path_action->setCheckable(true);
  target_path_action->setChecked(view_target_path_visible_);
  view_rulers_action_->setCheckable(true);
  view_grid_action_->setCheckable(true);
  view_guides_action_->setCheckable(true);
  view_snap_action_->setCheckable(true);
  view_lock_guides_action_->setCheckable(true);
  view_snap_guides_action_->setCheckable(true);
  view_snap_grid_action_->setCheckable(true);
  view_snap_document_action_->setCheckable(true);
  view_snap_layers_action_->setCheckable(true);
  view_snap_selection_action_->setCheckable(true);
  view_rulers_action_->setChecked(view_rulers_visible_);
  view_grid_action_->setChecked(view_grid_visible_);
  view_guides_action_->setChecked(view_guides_visible_);
  view_snap_action_->setChecked(view_snap_enabled_);
  view_lock_guides_action_->setChecked(view_guides_locked_);
  view_snap_guides_action_->setChecked(view_snap_to_guides_);
  view_snap_grid_action_->setChecked(view_snap_to_grid_);
  view_snap_document_action_->setChecked(view_snap_to_document_);
  view_snap_layers_action_->setChecked(view_snap_to_layers_);
  view_snap_selection_action_->setChecked(view_snap_to_selection_);
  auto zoom_in_defaults = QKeySequence::keyBindings(QKeySequence::ZoomIn);
  if (!zoom_in_defaults.contains(QKeySequence(Qt::CTRL | Qt::Key_Equal))) {
    zoom_in_defaults << QKeySequence(Qt::CTRL | Qt::Key_Equal);
  }
  register_hotkey(zoom_in, "view.zoom_in", zoom_in_defaults);
  register_hotkey(zoom_out, "view.zoom_out", QKeySequence::keyBindings(QKeySequence::ZoomOut));
  register_hotkey(fit_on_screen, "view.fit_on_screen", QKeySequence(Qt::CTRL | Qt::Key_0));
  register_hotkey(fill_screen, "view.fill_screen");
  // Photoshop's Ctrl+Alt+0 (Cmd+Option+0) as a second key (GitHub issue 645).
  register_hotkey(zoom_reset, "view.actual_pixels",
                  QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::Key_1), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_0)});
  register_hotkey(zoom_200, "view.zoom_200");
  register_hotkey(view_extras_action_, "view.selection_edges", QKeySequence(Qt::CTRL | Qt::Key_H));
  register_hotkey(show_selection_edges_action, "view.show_selection_edges");
  register_hotkey(extras_options_action, "view.extras_options");
  register_hotkey(target_path_action, "view.target_path",
                  QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
  register_hotkey(view_rulers_action_, "view.rulers", QKeySequence(Qt::CTRL | Qt::Key_R));
  register_hotkey(view_grid_action_, "view.grid", QKeySequence(Qt::CTRL | Qt::Key_Apostrophe));
  register_hotkey(view_guides_action_, "view.guides", QKeySequence(Qt::CTRL | Qt::Key_Semicolon));
  register_hotkey(view_snap_action_, "view.snap", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Semicolon));
  register_hotkey(view_lock_guides_action_, "view.lock_guides", QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Semicolon));
  register_hotkey(new_guide_action, "view.new_guide");
  register_hotkey(new_guide_layout_action, "view.new_guide_layout");
  register_hotkey(clear_selected_guides_action, "view.clear_selected_guides");
  register_hotkey(clear_guides_action, "view.clear_guides");
  // Zoom In/Out walk Photoshop's zoom ladder in view (device-pixel) percent
  // (GitHub issue 77), so an off-ladder view lands on the next rung.
  connect(zoom_in, &QAction::triggered, this, [this] {
    canvas_->set_view_zoom_centered(next_zoom_ladder_step(canvas_->view_zoom(), true));
  });
  connect(zoom_out, &QAction::triggered, this, [this] {
    canvas_->set_view_zoom_centered(next_zoom_ladder_step(canvas_->view_zoom(), false));
  });
  connect(fit_on_screen, &QAction::triggered, this, [this] { canvas_->fit_to_view(); });
  connect(fill_screen, &QAction::triggered, this, [this] { canvas_->fill_to_view(); });
  connect(zoom_reset, &QAction::triggered, this, [this] { canvas_->set_view_zoom_centered(1.0); });
  connect(zoom_200, &QAction::triggered, this, [this] { canvas_->set_view_zoom_centered(2.0); });
  // The Zoom tool's canvas right-click menu (GitHub issue 300; docs/tools.md,
  // "Canvas right-click menu"): these same actions, so shortcuts and behavior match.
  zoom_tool_context_actions_ = {zoom_in, zoom_out, nullptr, fit_on_screen, zoom_reset, zoom_200};
  // triggered (not toggled): activate_document_canvas syncs the check from each canvas.
  connect(view_extras_action_, &QAction::triggered, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->toggle_extras_visible();
    }
    const QSignalBlocker blocker(view_extras_action_);
    view_extras_action_->setChecked(canvas_ == nullptr || canvas_->extras_visible());
  });
  connect(show_selection_edges_action, &QAction::toggled, this, [this](bool checked) {
    view_selection_edges_shown_ = checked;
    for (const auto& active_session : sessions_) {
      if (active_session->canvas != nullptr) {
        active_session->canvas->set_show_selection_edges(checked);
      }
    }
  });
  connect(extras_options_action, &QAction::triggered, this, [this] { view_extras_options_dialog(); });
  connect(target_path_action, &QAction::toggled, this, [this](bool checked) {
    view_target_path_visible_ = checked;
    // Deliberately not persisted: every launch starts visible (Photoshop).
    for (const auto& active_session : sessions_) {
      if (active_session->canvas != nullptr) {
        active_session->canvas->set_target_path_visible(checked);
      }
    }
  });
  const auto apply_view_settings = [this] {
    for (const auto& active_session : sessions_) {
      apply_canvas_aid_settings(active_session->canvas);
    }
    save_view_settings();
  };
  connect(view_rulers_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_rulers_visible_ = checked;
    apply_view_settings();
  });
  connect(view_grid_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_grid_visible_ = checked;
    apply_view_settings();
  });
  connect(view_pixel_grid_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_pixel_grid_visible_ = checked;
    apply_view_settings();
  });
  connect(view_painted_pixel_outline_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_painted_pixel_outline_visible_ = checked;
    apply_view_settings();
  });
  connect(view_guides_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_guides_visible_ = checked;
    apply_view_settings();
  });
  connect(view_snap_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_enabled_ = checked;
    apply_view_settings();
  });
  connect(view_lock_guides_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_guides_locked_ = checked;
    apply_view_settings();
  });
  connect(view_snap_guides_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_to_guides_ = checked;
    apply_view_settings();
  });
  connect(view_snap_grid_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_to_grid_ = checked;
    apply_view_settings();
  });
  connect(view_snap_document_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_to_document_ = checked;
    apply_view_settings();
  });
  connect(view_snap_layers_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_to_layers_ = checked;
    apply_view_settings();
  });
  connect(view_snap_selection_action_, &QAction::toggled, this, [this, apply_view_settings](bool checked) {
    view_snap_to_selection_ = checked;
    apply_view_settings();
  });
  connect(new_guide_action, &QAction::triggered, this, [this] { new_guide_dialog(); });
  connect(new_guide_layout_action, &QAction::triggered, this, [this] { new_guide_layout_dialog(); });
  connect(clear_selected_guides_action, &QAction::triggered, this, [this] { clear_selected_guides(); });
  connect(clear_guides_action, &QAction::triggered, this, [this] { clear_guides(); });
  for (auto* action : {zoom_in, zoom_out, fit_on_screen, fill_screen, zoom_reset, zoom_200, view_extras_action_,
                       show_menu->menuAction(), show_selection_edges_action, extras_options_action,
                       view_rulers_action_,
                       view_grid_action_, view_guides_action_, view_snap_action_, view_lock_guides_action_,
                       snap_to_menu->menuAction(), view_snap_guides_action_, view_snap_grid_action_,
                       view_snap_document_action_, view_snap_layers_action_, view_snap_selection_action_,
                       guides_menu->menuAction(), new_guide_action, new_guide_layout_action,
                       clear_selected_guides_action, clear_guides_action}) {
    register_document_action(action);
  }

  // Window > Arrange holds the document-window commands, as Photoshop's does; the panel
  // and toolbar toggles follow at the top level (install_window_panel_entries, GitHub
  // issue 163). "Arran&ge" is the Layer menu's source text, so it shares its translations.
  auto* window_arrange_menu = window_menu->addMenu(tr("Arran&ge"));
  window_arrange_menu->setObjectName(QStringLiteral("windowArrangeMenu"));
  bind_action_text(window_arrange_menu->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Arran&ge"));
  window_arrange_menu->menuAction()->setProperty(kWorksWithoutDocumentProperty, true);
  float_document_action_ = window_arrange_menu->addAction(tr("Float in &Window"));
  float_document_action_->setObjectName(QStringLiteral("windowFloatDocumentAction"));
  bind_action_text(float_document_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Float in &Window"));
  register_hotkey(float_document_action_, "window.float_document", QKeySequence());
  connect(float_document_action_, &QAction::triggered, this, [this] { float_active_document(); });
  register_document_action(float_document_action_);

  dock_document_action_ = window_arrange_menu->addAction(tr("&Dock to Tabs"));
  dock_document_action_->setObjectName(QStringLiteral("windowDockDocumentAction"));
  bind_action_text(dock_document_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Dock to Tabs"));
  register_hotkey(dock_document_action_, "window.dock_document", QKeySequence());
  connect(dock_document_action_, &QAction::triggered, this, [this] { dock_active_document(); });
  register_document_action(dock_document_action_);

  float_all_action_ = window_arrange_menu->addAction(tr("Float A&ll in Windows"));
  float_all_action_->setObjectName(QStringLiteral("windowFloatAllAction"));
  bind_action_text(float_all_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Float A&ll in Windows"));
  register_hotkey(float_all_action_, "window.float_all", QKeySequence());
  connect(float_all_action_, &QAction::triggered, this, [this] { float_all_documents(); });
  register_document_action(float_all_action_);

  consolidate_tabs_action_ = window_arrange_menu->addAction(tr("&Consolidate All to Tabs"));
  consolidate_tabs_action_->setObjectName(QStringLiteral("windowConsolidateTabsAction"));
  bind_action_text(consolidate_tabs_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Consolidate All to Tabs"));
  register_hotkey(consolidate_tabs_action_, "window.consolidate_all_to_tabs", QKeySequence());
  connect(consolidate_tabs_action_, &QAction::triggered, this, [this] { consolidate_all_to_tabs(); });
  register_document_action(consolidate_tabs_action_);

  window_arrange_menu->addSeparator();

  tile_windows_action_ = window_arrange_menu->addAction(tr("&Tile"));
  tile_windows_action_->setObjectName(QStringLiteral("windowTileAction"));
  bind_action_text(tile_windows_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Tile"));
  register_hotkey(tile_windows_action_, "window.tile_windows", QKeySequence());
  connect(tile_windows_action_, &QAction::triggered, this, [this] { tile_float_windows(); });
  register_document_action(tile_windows_action_);

  cascade_windows_action_ = window_arrange_menu->addAction(tr("Ca&scade"));
  cascade_windows_action_->setObjectName(QStringLiteral("windowCascadeAction"));
  bind_action_text(cascade_windows_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Ca&scade"));
  register_hotkey(cascade_windows_action_, "window.cascade_windows", QKeySequence());
  connect(cascade_windows_action_, &QAction::triggered, this, [this] { cascade_float_windows(); });
  register_document_action(cascade_windows_action_);

#ifdef Q_OS_WASM
  // Float windows are off on wasm (float_document_session no-ops; a browser tab cannot
  // host separate movable windows). Float in Window, Float All, Tile and Cascade stay as
  // desktop-only commands (apply_web_desktop_only_commands below). The two that bring
  // floated documents back could never be enabled, so they stay hidden; they are still
  // registered, which keeps hotkey ids and wiring stable.
  dock_document_action_->setVisible(false);
  consolidate_tabs_action_->setVisible(false);
#endif

  auto* screen_size_menu = window_menu->addMenu(tr("Set Screen Size"));
  screen_size_menu->setObjectName(QStringLiteral("windowSetScreenSizeMenu"));
  struct ScreenSizePreset {
    int width;
    int height;
    const char* label;
  };
  static constexpr ScreenSizePreset kScreenSizePresets[] = {
      {1280, 720, QT_TR_NOOP("1280 x 720 (HD)")},     {1366, 768, QT_TR_NOOP("1366 x 768")},
      {1600, 900, QT_TR_NOOP("1600 x 900")},          {1920, 1080, QT_TR_NOOP("1920 x 1080 (Full HD)")},
      {2560, 1440, QT_TR_NOOP("2560 x 1440 (QHD)")},  {3840, 2160, QT_TR_NOOP("3840 x 2160 (4K UHD)")},
  };
  for (const auto& preset : kScreenSizePresets) {
    auto* action = screen_size_menu->addAction(QString());
    action->setObjectName(QStringLiteral("windowSetScreenSize%1x%2Action").arg(preset.width).arg(preset.height));
    bind_action_text(action, preset.label);
    connect(action, &QAction::triggered, this,
            [this, preset] { set_window_screen_size(QSize(preset.width, preset.height)); });
  }

  auto* force_refresh_action = window_menu->addAction(tr("Force Refresh"));
  force_refresh_action->setObjectName(QStringLiteral("windowForceRefreshAction"));
  force_refresh_action->setIcon(simple_icon(QStringLiteral("RF")));
  register_hotkey(force_refresh_action, "window.force_refresh", QKeySequence(Qt::Key_F5));
  connect(force_refresh_action, &QAction::triggered, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->force_refresh();
    }
  });
  register_document_action(force_refresh_action);

  // The panel and toolbar toggles go between these two separators once the docks exist.
  window_panels_separator_ = window_menu->addSeparator();

  // The open documents end the Window menu, in a submenu so that the menu's height does
  // not depend on how many are open (GitHub issue 879). The entries are rebuilt each time
  // the Window menu opens (dynamic actions, no hotkey ids), floated documents included;
  // that also decides whether the submenu's row shows, so it cannot wait for the submenu.
  window_documents_separator_ = window_menu->addSeparator();
  window_documents_menu_ = window_menu->addMenu(QString());
  window_documents_menu_->setObjectName(QStringLiteral("windowDocumentsMenu"));
  window_documents_menu_->menuAction()->setMenuRole(QAction::NoRole);
  bind_action_text(window_documents_menu_->menuAction(), QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "&Documents"));
  rebuild_window_document_entries();
  connect(window_menu, &QMenu::aboutToShow, this, [this] { rebuild_window_document_entries(); });

  // GitHub issue 584: F1 opens the feature list on GitHub in the default browser.
  auto* patchy_help_action = help_menu->addAction(QString());
  bind_action_text(patchy_help_action, QT_TR_NOOP("Patchy &Help"));
  patchy_help_action->setObjectName(QStringLiteral("helpPatchyHelpAction"));
  patchy_help_action->setMenuRole(QAction::NoRole);
  patchy_help_action->setProperty(kHelpUrlProperty, QUrl(QString::fromLatin1(kPatchyHelpUrl)));
  register_hotkey(patchy_help_action, "help.patchy_help", QKeySequence(Qt::Key_F1));
  connect(patchy_help_action, &QAction::triggered, this,
          [patchy_help_action] { QDesktopServices::openUrl(patchy_help_action->property(kHelpUrlProperty).toUrl()); });

  // GitHub issue 554: search the menus by name. The menu bar's search button after Help
  // runs the same action; macOS's native Help menu has its own search, so no button there.
  // Ctrl+F (Command+F) as in Photoshop's Search; Ctrl+Shift+/ was its first key and stays.
  auto* search_commands_action = help_menu->addAction(tr("Search &Commands..."));
  bind_action_text(search_commands_action, QT_TR_NOOP("Search &Commands..."));
  search_commands_action->setObjectName(QStringLiteral("helpSearchCommandsAction"));
  search_commands_action->setMenuRole(QAction::NoRole);
  search_commands_action->setIcon(simple_icon(QStringLiteral("search")));
  register_hotkey(search_commands_action, "help.search_commands",
                  QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::Key_F),
                                      QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Slash)});
  connect(search_commands_action, &QAction::triggered, this, [this] { show_command_search(); });
#ifndef Q_OS_MACOS
  command_search_button_ = add_menu_bar_search_button(menuBar(), search_commands_action);
#endif
  help_menu->addSeparator();

  auto* scripting_guide_action = help_menu->addAction(tr("&Scripting Guide"));
  scripting_guide_action->setObjectName(QStringLiteral("helpScriptingGuideAction"));
  register_hotkey(scripting_guide_action, "help.scripting_guide");
  connect(scripting_guide_action, &QAction::triggered, this, [this] { open_scripting_guide(); });

  auto* ai_setup_action = help_menu->addAction(tr("Set &up AI Control..."));
  ai_setup_action->setObjectName(QStringLiteral("helpAiSetupAction"));
  ai_setup_action->setMenuRole(QAction::NoRole);
  register_hotkey(ai_setup_action, "help.ai_setup");
  connect(ai_setup_action, &QAction::triggered, this, [this] { open_ai_setup_dialog(); });
  // The browser build ships no connector: there the entry is a desktop-only command
  // (apply_web_desktop_only_commands below).

  // AppImage only (GitHub issue 226): its text, visibility and enabled state follow the
  // entry's state each time Help opens. The tooltip explains an unavailable entry; menus
  // show no tooltips by default, so Help shows this one action's.
  appimage_menu_entry_action_ = help_menu->addAction(tr("Add Patchy to Applications Menu..."));
  appimage_menu_entry_action_->setObjectName(QStringLiteral("helpAppImageMenuEntryAction"));
  appimage_menu_entry_action_->setMenuRole(QAction::NoRole);
  register_hotkey(appimage_menu_entry_action_, "help.appimage_menu_entry");
  connect(appimage_menu_entry_action_, &QAction::triggered, this, [this] { toggle_appimage_menu_entry(); });
  connect(help_menu, &QMenu::aboutToShow, this, [this] { refresh_appimage_menu_entry_action(); });
  help_menu->installEventFilter(new ActionToolTipFilter(appimage_menu_entry_action_, help_menu));
  register_retranslation([this] { refresh_appimage_menu_entry_action(); });
  refresh_appimage_menu_entry_action();

  // GitHub issue 811: the offline release notes at any time, whatever "Show What's New after
  // an update" says. NoRole: macOS must not move it into the application menu.
  help_menu->addSeparator();
  auto* whats_new_action = help_menu->addAction(QString());
  bind_action_text(whats_new_action, QT_TR_NOOP("What's &New"));
  whats_new_action->setObjectName(QStringLiteral("helpWhatsNewAction"));
  whats_new_action->setMenuRole(QAction::NoRole);
  register_hotkey(whats_new_action, "help.whats_new");
  connect(whats_new_action, &QAction::triggered, this, [this] { show_whats_new(); });

  auto* about_action = help_menu->addAction(tr("&About Patchy"));
  about_action->setObjectName(QStringLiteral("helpAboutAction"));
  about_action->setMenuRole(QAction::AboutRole);
  connect(about_action, &QAction::triggered, this, [this] { show_about(); });

  // Export the cross-phase locals: build_tool_palette() appends the Type tool
  // to type_menu, and bind_action_translations() binds translation sources to
  // the rest.
  ctx.type_menu = type_menu;
  ctx.window_menu = window_menu;
  ctx.new_action = new_action;
  ctx.open_action = open_action;
  ctx.save_action = save_action;
  ctx.save_as_action = save_as_action;
  ctx.export_flat_action = export_flat_action;
  ctx.page_setup_action = page_setup_action;
  ctx.print_action = print_action;
  ctx.close_action = close_action;
  ctx.close_all_action = close_all_action;
  ctx.preferences_action = preferences_action;
  ctx.quit_action = quit_action;
  ctx.cut_action = cut_action;
  ctx.copy_action = copy_action;
  ctx.copy_merged_action = copy_merged_action;
  ctx.paste_action = paste_action;
  ctx.transform_action = transform_action;
  ctx.select_all_action = select_all_action;
  ctx.clear_selection_action = clear_selection_action;
  ctx.reselect_action = reselect_action;
  ctx.inverse_selection_action = inverse_selection_action;
  ctx.grow_selection_action = grow_selection_action;
  ctx.similar_selection_action = similar_selection_action;
  ctx.expand_selection_action = expand_selection_action;
  ctx.contract_selection_action = contract_selection_action;
  ctx.border_selection_action = border_selection_action;
  ctx.layer_transparency_action = layer_transparency_action;
  ctx.stroke_selection_action = stroke_selection_action;
  ctx.remove_object_action = remove_object_action;
  ctx.define_brush_tip_action = define_brush_tip_action;
  remove_object_action_ = remove_object_action;
  // The canvas context menu's selection section (a right-click on the
  // selection, or with a selection tool anywhere on the document): the menus' own
  // QActions, so hotkeys and enable state stay in step; nullptr is a separator. The
  // last group is the Select menu's own first four, in its order.
  selection_context_actions_ = {remove_object_action, select_object_action_, nullptr,
                                fill_layer_action,    clear_layer_action,
                                stroke_selection_action, nullptr,
                                free_transform_action_, transform_selection_action, nullptr,
                                select_all_action, clear_selection_action,
                                reselect_action, inverse_selection_action};
  ctx.add_layer_action = add_layer_action;
  ctx.add_folder_action = add_folder_action;
  ctx.layer_new_menu = layer_new_menu;
  ctx.new_adjustment_layer_menu = new_adjustment_layer_menu;
  ctx.new_fill_layer_menu = new_fill_layer_menu;
  ctx.layer_mask_menu = layer_mask_menu;
  ctx.vector_mask_menu = vector_mask_menu;
  ctx.layer_smart_objects_menu = layer_smart_objects_menu;
  ctx.layer_arrange_menu = layer_arrange_menu;
  ctx.layer_align_menu = layer_align_menu;
  ctx.layer_distribute_menu = layer_distribute_menu;
  ctx.layer_via_copy_action = layer_via_copy_action;
  ctx.layer_via_cut_action = layer_via_cut_action;
  ctx.add_mask_action = add_mask_action;
  ctx.edit_adjustment_action = edit_adjustment_action;
  ctx.duplicate_layer_action = duplicate_layer_action;
  duplicate_layer_action_ = duplicate_layer_action;
  ctx.merge_visible_action = merge_visible_action;
  ctx.merge_down_action = merge_down_action;
  ctx.rename_layer_action = rename_layer_action;
  ctx.delete_layer_action = delete_layer_action;
  ctx.fill_layer_action = fill_layer_action;
  ctx.fill_background_action = fill_background_action;
  ctx.clear_layer_action = clear_layer_action;
  ctx.flip_h_action = flip_h_action;
  ctx.flip_v_action = flip_v_action;
  ctx.layer_up_action = layer_up_action;
  ctx.layer_down_action = layer_down_action;
  ctx.adjustments_menu = adjustments_menu;
  ctx.levels_action = levels_action;
  ctx.curves_action = curves_action;
  ctx.hue_saturation_action = hue_saturation_action;
  ctx.color_balance_action = color_balance_action;
  ctx.image_size_action = image_size_action;
  ctx.canvas_size_action = canvas_size_action;
  ctx.crop_action = crop_action;
  ctx.crop_advanced_action = crop_advanced_action;
  ctx.rotate_cw_action = rotate_cw_action;
  ctx.rotate_ccw_action = rotate_ccw_action;
  ctx.rotate_arbitrary_action = rotate_arbitrary_action;
  ctx.shift_seams_action = shift_seams_action;
  ctx.zoom_in = zoom_in;
  ctx.zoom_out = zoom_out;
  ctx.fit_on_screen = fit_on_screen;
  ctx.fill_screen = fill_screen;
  ctx.zoom_reset = zoom_reset;
  ctx.zoom_200 = zoom_200;
  ctx.extras_action = view_extras_action_;
  ctx.show_menu = show_menu;
  ctx.show_selection_edges_action = show_selection_edges_action;
  ctx.extras_options_action = extras_options_action;
  ctx.target_path_action = target_path_action;
  ctx.tile_preview_action = tile_preview_action;
  ctx.snap_to_menu = snap_to_menu;
  ctx.guides_menu = guides_menu;
  ctx.new_guide_action = new_guide_action;
  ctx.new_guide_layout_action = new_guide_layout_action;
  ctx.clear_selected_guides_action = clear_selected_guides_action;
  ctx.clear_guides_action = clear_guides_action;
  ctx.screen_size_menu = screen_size_menu;
  ctx.force_refresh_action = force_refresh_action;
  ctx.scripting_guide_action = scripting_guide_action;
  ctx.about_action = about_action;
  ctx.ai_setup_action = ai_setup_action;

  for (auto* action : menuBar()->actions()) {
    if (auto* menu = action->menu()) {
      exclude_submenus_from_native_menu_roles(*menu);
    }
  }
#ifdef Q_OS_WASM
  // Every command a browser tab cannot run stays in its menu and answers with the
  // "get the desktop version" prompt (desktop_only_feature.cpp holds the list). After
  // the handlers above are connected: the prompt replaces them.
  apply_web_desktop_only_commands(*this);
#endif
}

void MainWindow::show_command_search() {
  if (command_search_popup_ != nullptr) {
    command_search_popup_->close();
    return;
  }
  // The states these menus refresh when they open, so the list matches what the menus
  // would show now; the Window > Documents entries and File > Scripts exist only
  // once built.
  refresh_smart_object_action_states();
  refresh_reset_rotation_skew_action_state();
  refresh_merge_visible_action_state();
  refresh_layer_color_action_states();
  refresh_layer_visibility_action_text();
  refresh_layer_menu_lock_and_style_states();
  refresh_layer_link_action_states();
  populate_layer_rasterize_menu(layer_menu_rasterize_menu_);
  refresh_type_menu_states();
  refresh_appimage_menu_entry_action();
  rebuild_scripts_menu();
  refresh_recent_history();
  auto entries = collect_search_commands(menuBar(), hotkey_registry_);
  // After the commands, so a command keeps its place among matches of the same strength: the
  // open documents (the Window > Documents entries, float windows included), then the recent files
  // and folders, straight from their lists, so a collapsed or filtered Open Recent list
  // changes nothing (GitHub issue 554 follow-up 3).
  rebuild_window_document_entries();
  std::size_t document_index = 0;
  for (const auto& target_session : sessions_) {
    if (target_session == nullptr || document_index >= window_document_actions_.size()) {
      continue;
    }
    MenuCommandEntry entry{window_document_actions_[document_index++],
                           session_display_title(*target_session),
                           command_search_kind_label(CommandSearchKind::open_document)};
    entry.kind = CommandSearchKind::open_document;
    entry.tooltip = target_session->path.isEmpty() ? QString() : QDir::toNativeSeparators(target_session->path);
    entries.push_back(std::move(entry));
  }
  for (const auto& path : std::as_const(recent_files_)) {
    entries.push_back(command_search_path_entry(CommandSearchKind::recent_file, path,
                                                [this, path] { open_recent_document(path); }));
  }
  for (const auto& dir : std::as_const(recent_folders_)) {
    entries.push_back(command_search_path_entry(CommandSearchKind::recent_folder, dir,
                                                [this, dir] { open_recent_folder(dir); }));
  }
  QPoint top_left;
  if (command_search_button_ != nullptr && command_search_button_->isVisible()) {
    top_left = command_search_button_->mapToGlobal(QPoint(0, command_search_button_->height()));
  } else {
    // Centered under the menu bar (or the window's top edge when it is hidden).
    const int top = menuBar()->isVisible() && !menuBar()->isNativeMenuBar() ? menuBar()->height() : 0;
    const QPoint anchor = mapToGlobal(QPoint(width() / 2, top));
    top_left = anchor - QPoint(340, 0);
  }
  command_search_popup_ = show_command_search_popup(this, std::move(entries), top_left);
}

}  // namespace patchy::ui
