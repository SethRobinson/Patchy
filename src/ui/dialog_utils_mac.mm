// macOS half of keep_dialog_above_parent_window (see dialog_utils.hpp).
//
// macOS has no Win32-style "owned window" z-order: a non-modal QDialog is an
// ordinary sibling window, so clicking the main window raises it OVER the open
// dialog. With the main window edit-locked while a preview dialog runs, the app
// then looks frozen. AppKit's native answer is the child-window relationship:
// [parent addChildWindow:child ordered:NSWindowAbove] makes the window server
// keep the child above its parent no matter which window is clicked, at every
// level of a dialog chain (main window -> Layer Style -> its color picker).
//
// A child window cannot leave its parent's Space, and with "Displays have separate
// Spaces" on (the macOS default) every display has its own: a child dropped on
// another display is taken off screen the moment the mouse is released (issue 769).
// So the link exists only while the dialog and its parent sit on the same display,
// and never during a drag. See docs/platform.md, "macOS non-modal dialog anchoring".

#include "ui/dialog_utils.hpp"

#include <QCursor>
#include <QDebug>
#include <QDialog>
#include <QEvent>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#import <AppKit/AppKit.h>

#include <optional>

namespace patchy::ui {

namespace {

constexpr auto kDialogAnchorInstalledProperty = "patchy.macDialogAnchorInstalled";

// How long both windows must sit still (no move, no screen change, mouse button up)
// before the link is made or dropped: AppKit reports a window's new frame and screen
// a moment after the drop, and a link made on stale positions loses the dialog.
constexpr int kAnchorSettleMs = 250;
// How often a drag in progress is checked for its mouse release (AppKit announces
// the start of a window drag but not its end).
constexpr int kAnchorDragPollMs = 100;

// Silent unless QT_LOGGING_RULES="patchy.mac.dialoganchor.debug=true": then every
// link change prints with its reason.
Q_LOGGING_CATEGORY(lc_dialog_anchor, "patchy.mac.dialoganchor", QtWarningMsg)

// winId() is an NSView* only on the cocoa platform; under the offscreen test
// platform it is an opaque token that must never be dereferenced.
bool platform_is_cocoa() {
  static const bool is_cocoa =
      QGuiApplication::platformName().compare(QStringLiteral("cocoa"), Qt::CaseInsensitive) == 0;
  return is_cocoa;
}

NSWindow* ns_window_for_widget(QWidget* widget) {
  if (widget == nullptr) {
    return nil;
  }
  QWindow* handle = widget->windowHandle();
  if (handle == nullptr || handle->handle() == nullptr) {
    return nil;  // no native window (never created, or already torn down)
  }
  auto* view = reinterpret_cast<NSView*>(handle->winId());
  return view != nil ? view.window : nil;
}

// True when a child window can be lost by sitting on another display than its
// parent: more than one display, each with its own Space. Otherwise (one display, or
// one Space spanning them all) the link is always safe.
bool displays_have_separate_spaces() {
  return NSScreen.screens.count > 1 && NSScreen.screensHaveSeparateSpaces;
}

// The display AppKit places the window on (the one holding most of it), as its
// CGDirectDisplayID; nullopt while the window is on none.
std::optional<unsigned int> display_id_of(NSWindow* window) {
  NSNumber* number = window.screen.deviceDescription[@"NSScreenNumber"];
  return number != nil ? std::optional<unsigned int>(number.unsignedIntValue) : std::nullopt;
}

// Links the dialog to its parent's window on Show and unlinks on Hide/Close. The
// unlink must happen before the window goes away: AppKit keeps ordering attached
// children with their parent even when hidden, which would flash closed dialogs
// back on screen. While shown, the link follows the rule in the file comment:
//  - a drag of the dialog drops the link when it begins, so the drop is that of an
//    ordinary window whatever display it lands on;
//  - once both windows are still, the link is made when they are on the same
//    display and dropped when they are on different ones.
// On another display the dialog needs no z-order help: the parent cannot cover it.
class MacDialogChildWindowAnchor final : public QObject {
public:
  explicit MacDialogChildWindowAnchor(QDialog& dialog)
      : QObject(&dialog), dialog_(dialog), observers_([[NSMutableArray alloc] init]) {
    settle_timer_.setSingleShot(true);
    settle_timer_.setInterval(kAnchorSettleMs);
    connect(&settle_timer_, &QTimer::timeout, this, [this] { evaluate(); });
    drag_timer_.setInterval(kAnchorDragPollMs);
    connect(&drag_timer_, &QTimer::timeout, this, [this] { poll_drag(); });
  }

  ~MacDialogChildWindowAnchor() override {
    // Only the observers: dialog_ is already past its QWidget destructor here.
    unwatch();
    [observers_ release];
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    Q_UNUSED(watched);
    switch (event->type()) {
      case QEvent::Show:
        // The NSWindow exists but is not ordered on screen yet; attaching now would
        // order it in prematurely. Defer to the next event-loop turn
        // (run_non_modal_dialog enters an event loop right after show()).
        QTimer::singleShot(0, &dialog_, [this] {
          watch();
          evaluate();
        });
        break;
      case QEvent::Hide:
      case QEvent::Close:
        unwatch();
        settle_timer_.stop();
        drag_timer_.stop();
        detach("hidden");
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  using Handler = void (MacDialogChildWindowAnchor::*)();

  NSWindow* child_window() const { return ns_window_for_widget(&dialog_); }

  NSWindow* parent_window() const {
    QWidget* parent_widget = dialog_.parentWidget();
    return ns_window_for_widget(parent_widget != nullptr ? parent_widget->window() : nullptr);
  }

  void observe(NSNotificationName name, id object, Handler handler) {
    // queue:nil runs the block on the posting thread, which for window notifications
    // is the main thread, inside the post.
    void (^block)(NSNotification*) = ^(NSNotification* notification) {
      Q_UNUSED(notification);
      (this->*handler)();
    };
    id token = [NSNotificationCenter.defaultCenter addObserverForName:name object:object queue:nil usingBlock:block];
    [observers_ addObject:token];
  }

  // Follows both windows while the dialog is shown. The tokens are dropped on
  // Hide/Close and in the destructor, so no block outlives this object.
  void watch() {
    unwatch();
    if (!dialog_.isVisible()) {
      return;
    }
    NSWindow* child = child_window();
    NSWindow* parent = parent_window();
    if (child == nil || parent == nil || parent == child) {
      return;
    }
    observe(NSWindowWillMoveNotification, child, &MacDialogChildWindowAnchor::dialog_drag_began);
    observe(NSWindowWillMoveNotification, parent, &MacDialogChildWindowAnchor::parent_drag_began);
    for (NSWindow* window in @[child, parent]) {
      observe(NSWindowDidMoveNotification, window, &MacDialogChildWindowAnchor::windows_changed);
      observe(NSWindowDidChangeScreenNotification, window, &MacDialogChildWindowAnchor::windows_changed);
    }
    // A display plugged in, unplugged or rearranged.
    observe(NSApplicationDidChangeScreenParametersNotification, nil, &MacDialogChildWindowAnchor::windows_changed);
  }

  void unwatch() {
    for (id token in observers_) {
      [NSNotificationCenter.defaultCenter removeObserver:token];
    }
    [observers_ removeAllObjects];
  }

  void dialog_drag_began() {
    if (!displays_have_separate_spaces()) {
      return;
    }
    detach("dialog drag began");
    watch_drag();
  }

  // The dialog rides along with a dragged parent while linked, so the link stays;
  // only a new link waits for the drop.
  void parent_drag_began() {
    if (displays_have_separate_spaces()) {
      watch_drag();
    }
  }

  void watch_drag() {
    settle_timer_.stop();
    if (!drag_timer_.isActive()) {
      drag_timer_.start();
    }
  }

  void poll_drag() {
    if (([NSEvent pressedMouseButtons] & 1U) != 0) {
      return;
    }
    drag_timer_.stop();
    settle_timer_.start();
  }

  // Never decides at once: a parent that moves its children reports the frames one
  // window at a time, and a drag reports them before it ends.
  void windows_changed() {
    if (!drag_timer_.isActive()) {
      settle_timer_.start();
    }
  }

  void evaluate() {
    if (drag_timer_.isActive() || !dialog_.isVisible()) {
      return;
    }
    NSWindow* child = child_window();
    NSWindow* parent = parent_window();
    if (child == nil || parent == nil || parent == child) {
      return;
    }
    const bool attached = child.parentWindow == parent;
    if (child.parentWindow != nil && !attached) {
      return;
    }
    if (!displays_have_separate_spaces()) {
      if (!attached) {
        attach(parent, child, "one Space");
      }
      return;
    }
    const auto child_display = display_id_of(child);
    const auto parent_display = display_id_of(parent);
    if (!child_display.has_value() || !parent_display.has_value()) {
      return;  // a window on no display: keep the link as it is
    }
    if (*child_display == *parent_display) {
      if (!attached) {
        attach(parent, child, "same display");
      }
    } else if (attached) {
      // Reached only when something other than a drag of the dialog moved it (a
      // system window command, a script): the window server may already have taken
      // it off screen, so order it back in on the display it is on now.
      detach("other display");
      [child orderFront:nil];
    }
  }

  void attach(NSWindow* parent, NSWindow* child, const char* reason) {
    qCDebug(lc_dialog_anchor) << "attached:" << &dialog_ << reason;
    [parent addChildWindow:child ordered:NSWindowAbove];
  }

  void detach(const char* reason) {
    NSWindow* child = child_window();
    if (child != nil && child.parentWindow != nil) {
      qCDebug(lc_dialog_anchor) << "detached:" << &dialog_ << reason;
      [child.parentWindow removeChildWindow:child];
    }
  }

  QDialog& dialog_;
  NSMutableArray* observers_;
  QTimer settle_timer_;
  QTimer drag_timer_;
};

}  // namespace

void keep_dialog_above_parent_window(QDialog& dialog) {
  if (!platform_is_cocoa() || dialog.property(kDialogAnchorInstalledProperty).toBool()) {
    return;
  }
  dialog.installEventFilter(new MacDialogChildWindowAnchor(dialog));
  dialog.setProperty(kDialogAnchorInstalledProperty, true);
}

void move_pointer_to_global_position(QPoint global_position) {
  if (!platform_is_cocoa()) {
    QCursor::setPos(global_position);
    return;
  }
  // Qt's cocoa QCursor::setPos posts a CGEvent, which raises the Accessibility
  // ("control this computer") prompt. A warp needs no permission. Qt global
  // coordinates and Quartz display coordinates share the top-left origin.
  CGWarpMouseCursorPosition(CGPointMake(global_position.x(), global_position.y()));
  // A warp suppresses pointer movement for a moment unless re-associated.
  CGAssociateMouseAndMouseCursorPosition(true);
}

}  // namespace patchy::ui
