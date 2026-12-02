#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QPoint>
#include <QWidget>

namespace patchy::ui {

class CanvasWidget;
class MainWindow;

// Top-level window hosting one document's CanvasWidget when the document is
// floated out of the tab bar (Window > Float in Window). Parented to the
// MainWindow with the Qt::Window flag: an owned native-frame window gets no
// separate taskbar entry, minimizes with its owner, inherits the app style, and
// is torn down with the widget tree so it can never outlive the main window or
// block lastWindowClosed. All document semantics (activation, close prompts,
// titles) live in MainWindow; this class only hosts the canvas and forwards
// window events.
class DocumentFloatWindow final : public QWidget {
  Q_OBJECT

public:
  DocumentFloatWindow(MainWindow& owner, CanvasWidget* canvas);

  [[nodiscard]] CanvasWidget* canvas() const noexcept { return canvas_; }
  // Detaches the canvas for re-docking (or deletion on close); the window is
  // inert afterwards and should be hidden + deleteLater'd by the caller.
  CanvasWidget* take_canvas();

  // Opens this document's menu at `global_position`: the document tab menu's entries with
  // Dock to Tabs in place of Float in Window (docs/float-windows.md, "The document menu").
  // A right-click on the title bar calls it on Windows; elsewhere the system owns the
  // title bar and the same commands are in the menu bar.
  void show_document_menu(QPoint global_position);
#ifdef Q_OS_WIN
  // The window's share of nativeEvent, public so a test can hand it a message: a
  // right-click on the caption (its WM_CONTEXTMENU, or a WM_NCRBUTTONUP there) opens the
  // document menu once the message has returned, in place of the system menu. True when
  // the message was taken.
  bool handle_native_message(void* message, qintptr* result);
#endif

protected:
  void closeEvent(QCloseEvent* event) override;
  bool event(QEvent* event) override;
  bool nativeEvent(const QByteArray& event_type, void* message, qintptr* result) override;
  void moveEvent(QMoveEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

private:
  MainWindow* owner_{nullptr};
  CanvasWidget* canvas_{nullptr};
#ifdef Q_OS_WIN
  // Started by each title-bar right-click taken: one click's second message is dropped.
  QElapsedTimer title_bar_click_;
#endif
};

}  // namespace patchy::ui
