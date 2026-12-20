#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>

#include <initializer_list>
#include <optional>

class QMenu;
class QWidget;

namespace patchy::ui {

// A popup menu the left button can move (the canvas brush settings menu, desk card local-100):
// a press on the menu's own frame, margins or separators, or on a handle widget (the brush panel:
// its background and preview, where the presses its sliders, fields and scrub labels take never
// arrive), dragged past the drag distance, moves the whole menu, kept inside the available area
// of the screen under the pointer. The press, the moves and the release stay with the drag, so
// the menu neither closes nor picks a command; a press on a command row behaves as before.
// Not installed where a client cannot move its own popup (Wayland: an xdg_popup is placed by
// the compositor), so there the menu stays where it opened.
class PopupMenuDragger final : public QObject {
public:
  // Installs on `menu` and on each handle. Install it before anything else filters a handle's
  // events (the scrub gap zones), so their filters, which run first, keep their presses.
  // Returns nullptr where popups cannot be moved.
  static PopupMenuDragger* install(QMenu& menu, std::initializer_list<QWidget*> handles);
  // False on Wayland.
  [[nodiscard]] static bool supported();
  // True on a menu while its drag moves it (the property the canvas reads to leave its pointer
  // tracking alone during the drag).
  [[nodiscard]] static bool dragging(const QObject& menu);
  static constexpr char kDraggingProperty[] = "patchy.popupMenuDragging";

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  explicit PopupMenuDragger(QMenu& menu);
  [[nodiscard]] bool starts_drag(QObject* watched, QPoint local) const;
  void move_menu(QPoint global);
  void end_drag();

  QPointer<QMenu> menu_;
  std::optional<QPoint> press_global_;
  QPoint start_position_;
  bool moving_{false};
};

}  // namespace patchy::ui
