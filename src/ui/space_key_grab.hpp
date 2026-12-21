#pragma once

#include <functional>

class QWidget;
class QWindow;

namespace patchy::ui {

// The keyboard grab Patchy holds on X11 while Space is held for the Hand (GitHub issue 865).
//
// An X server goes on repeating a held Space after Alt goes down, and a desktop that binds
// Alt+Space (KRunner on KDE Plasma, the window menu on Xfce, GNOME and Cinnamon) takes every
// repeat as its shortcut: during a Space + Alt zoom drag the launcher opened and closed on each
// repeat and took the focus with it. A desktop shortcut is a passive key grab, and a passive
// grab does not fire while a client holds the keyboard, so Patchy holds it from the Space press
// to the release. The press is the moment, not Alt: the first repeat after Alt is the server's
// to deliver, before Patchy has seen the Alt at all.
//
// Only the xcb platform takes it. A Wayland compositor acts on the Space press alone, Windows
// and macOS repeat no Alt+Space into a held Space, and none of them has such a grab to take.
// The cost on X11: no desktop shortcut fires while Space is held (Alt+Tab included).
//
// A keyboard grab that is never let go locks the desktop's keys, so the hold ends by itself,
// whatever the caller does: at the Space release wherever it is delivered, when the window or
// the application deactivates, when the window is hidden or closed, and when no Space event has
// come for a few seconds (a held key repeats; a key that no longer repeats needs no guard).
// The X server also drops the grab with the window and with the connection.
//
// The grab is taken on the window (QWindow::setKeyboardGrabEnabled), not with
// QWidget::grabKeyboard: the keys go on to the widget that has the keyboard, as before.

// A fresh Space press began a hold in `widget`'s window. Does nothing off X11.
void begin_space_key_grab(QWidget* widget);

// The hold is over, however it ended. With a widget, only a hold in that widget's window ends.
void end_space_key_grab(const QWidget* widget = nullptr);

// Whether a hold is in flight (the grab is asked for again on every Space repeat).
[[nodiscard]] bool space_key_grab_active();

// Tests: the suites run offscreen, where there is no keyboard to grab. A backend stands in for
// the platform and turns the grab on whatever the platform is; `silence_limit_ms` replaces the
// time without a Space event after which the hold ends. An empty backend restores the platform.
struct SpaceKeyGrabBackend {
  std::function<bool(QWindow*)> grab;
  std::function<void(QWindow*)> ungrab;
};
void set_space_key_grab_backend_for_testing(SpaceKeyGrabBackend backend, int silence_limit_ms = 0);

}  // namespace patchy::ui
