#include "ui/document_float_window.hpp"

#include "ui/action_icons.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"

#include <QCloseEvent>
#include <QEvent>
#include <QCursor>
#include <QGuiApplication>
#include <QMoveEvent>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace patchy::ui {

DocumentFloatWindow::DocumentFloatWindow(MainWindow& owner, CanvasWidget* canvas)
    : QWidget(&owner, Qt::Window), owner_(&owner), canvas_(canvas) {
  setObjectName(QStringLiteral("documentFloatWindow"));
  setWindowIcon(patchy_app_icon());
  setAcceptDrops(true);
  setMinimumSize(200, 150);
  auto* window_layout = new QVBoxLayout(this);
  window_layout->setContentsMargins(0, 0, 0, 0);
  window_layout->setSpacing(0);
  window_layout->addWidget(canvas_);
  // The canvas arrives hidden from QTabWidget::removeTab.
  canvas_->show();
}

CanvasWidget* DocumentFloatWindow::take_canvas() {
  auto* canvas = canvas_;
  canvas_ = nullptr;
  if (canvas != nullptr) {
    if (layout() != nullptr) {
      layout()->removeWidget(canvas);
    }
    canvas->setParent(nullptr);
  }
  return canvas;
}

void DocumentFloatWindow::closeEvent(QCloseEvent* event) {
  if (owner_ == nullptr || canvas_ == nullptr) {
    // Already released (re-dock or session close in progress); nothing to ask.
    event->accept();
    return;
  }
  if (qGuiApp != nullptr && qGuiApp->isSavingSession()) {
    // OS session end delivers closeEvent to every top-level window. Quit must
    // stay one atomic decision in MainWindow::closeEvent (Cancel there keeps
    // every document), so a float only hides; the main window re-shows it if
    // the user cancels the shutdown.
    event->accept();
    return;
  }
  // The full session-close flow runs (smart-object children, save prompt); on
  // success the owner detaches the canvas and schedules this window's deletion.
  if (owner_->handle_float_window_close_request(this)) {
    event->accept();
  } else {
    event->ignore();
  }
}

bool DocumentFloatWindow::event(QEvent* event) {
  if (event->type() == QEvent::WindowActivate && owner_ != nullptr && canvas_ != nullptr) {
    owner_->handle_float_window_activated(this);
  }
  return QWidget::event(event);
}

void DocumentFloatWindow::show_document_menu(QPoint global_position) {
  if (owner_ != nullptr && canvas_ != nullptr) {
    owner_->show_float_window_context_menu(this, global_position);
  }
}

bool DocumentFloatWindow::nativeEvent(const QByteArray& event_type, void* message, qintptr* result) {
#ifdef Q_OS_WIN
  if (handle_native_message(message, result)) {
    return true;
  }
#endif
  return QWidget::nativeEvent(event_type, message, result);
}

#ifdef Q_OS_WIN
bool DocumentFloatWindow::handle_native_message(void* message, qintptr* result) {
  const auto* native_message = static_cast<const MSG*>(message);
  if (native_message == nullptr || owner_ == nullptr || canvas_ == nullptr) {
    return false;
  }
  // A right-click on the title bar ends in WM_CONTEXTMENU, from which DefWindowProc opens
  // the system menu (Qt leaves that message to it for a point outside the client area).
  // DefWindowProc makes it from the caption's button messages, which it mostly takes
  // itself; a WM_NCRBUTTONUP that does arrive for the caption is the same click, taken
  // here so no WM_CONTEXTMENU follows. From the keyboard (Shift+F10, the Menu key) the
  // position is -1. Only the caption: the icon (HTSYSMENU) keeps the system menu, as
  // Alt+Space does, and the client area is Qt's.
  const bool context_menu = native_message->message == WM_CONTEXTMENU && native_message->hwnd != nullptr &&
                            static_cast<DWORD>(native_message->lParam) != 0xFFFFFFFFu &&
                            SendMessageW(native_message->hwnd, WM_NCHITTEST, 0, native_message->lParam) == HTCAPTION;
  const bool button_up = native_message->message == WM_NCRBUTTONUP && native_message->wParam == HTCAPTION;
  if (!context_menu && !button_up) {
    return false;
  }
  if (result != nullptr) {
    *result = 0;
  }
  // One click, one menu: should both messages arrive, the second is only swallowed.
  constexpr qint64 kSameClickMs = 250;
  if (title_bar_click_.isValid() && title_bar_click_.elapsed() < kSameClickMs) {
    return true;
  }
  title_bar_click_.start();
  // lParam is the screen position in physical pixels; the window's own frame turns it
  // into Qt's coordinates on any monitor scale.
  auto position = QCursor::pos();
  RECT frame{};
  if (native_message->hwnd != nullptr && GetWindowRect(native_message->hwnd, &frame) != FALSE) {
    const auto ratio = devicePixelRatioF();
    const auto x = static_cast<int>(static_cast<short>(LOWORD(native_message->lParam)));
    const auto y = static_cast<int>(static_cast<short>(HIWORD(native_message->lParam)));
    position = frameGeometry().topLeft() +
               QPoint(qRound((x - frame.left) / ratio), qRound((y - frame.top) / ratio));
  }
  // Once the message has returned: a menu's event loop must not run inside it.
  QTimer::singleShot(0, this, [self = QPointer<DocumentFloatWindow>(this), position] {
    if (self != nullptr) {
      self->show_document_menu(position);
    }
  });
  return true;
}
#endif

void DocumentFloatWindow::moveEvent(QMoveEvent* event) {
  QWidget::moveEvent(event);
  if (owner_ != nullptr && canvas_ != nullptr) {
    // Dragging the window over the tab bar docks it on release (the owner arms a
    // settle check; programmatic moves never do).
    owner_->handle_float_window_drag_moved(this);
  }
}

void DocumentFloatWindow::dragEnterEvent(QDragEnterEvent* event) {
  if (owner_ == nullptr || !owner_->accept_open_file_drag(event)) {
    QWidget::dragEnterEvent(event);
  }
}

void DocumentFloatWindow::dragMoveEvent(QDragMoveEvent* event) {
  if (owner_ == nullptr || !owner_->accept_open_file_drag(event)) {
    QWidget::dragMoveEvent(event);
  }
}

void DocumentFloatWindow::dropEvent(QDropEvent* event) {
  if (owner_ == nullptr || !owner_->open_dropped_files(event)) {
    QWidget::dropEvent(event);
  }
}

}  // namespace patchy::ui
