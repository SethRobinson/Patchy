#pragma once

#include <QAction>
#include <QList>
#include <QMenu>
#include <QObject>
#include <QPointer>
#include <utility>

namespace patchy::ui {

// An action with this property set does nothing without a selection (Deselect, Inverse, Stroke
// Selection, Transform Selection, Remove Object). Its own enabled state does not follow the
// selection, so a bound hotkey is never left disabled by a stale check; the canvas right-click
// menu grays it while the menu is open without one (docs/canvas-context-menu.md).
inline constexpr char kActionNeedsSelectionProperty[] = "patchy.needsSelection";
// Reselect: nothing to do until a selection has been deselected.
inline constexpr char kActionNeedsReselectProperty[] = "patchy.needsReselect";

// Grays shared actions for as long as a popup menu shows them. This child of the menu puts
// every action it disabled back when the menu hides, and its destructor does the same if the
// menu goes away while still open, so no close path leaves a command disabled behind it.
class MenuActionGate final : public QObject {
public:
  explicit MenuActionGate(QMenu* menu) : QObject(menu) {
    connect(menu, &QMenu::aboutToHide, this, [this] { restore(); });
  }
  ~MenuActionGate() override { restore(); }
  MenuActionGate(const MenuActionGate&) = delete;
  MenuActionGate& operator=(const MenuActionGate&) = delete;

  // Disables an enabled action until the menu hides; an action already disabled is left alone.
  void gray(QAction* action) {
    if (action != nullptr && action->isEnabled()) {
      action->setEnabled(false);
      grayed_.push_back(action);
    }
  }
  void restore() {
    for (const auto& action : std::exchange(grayed_, {})) {
      if (action != nullptr) {
        action->setEnabled(true);
      }
    }
  }

private:
  QList<QPointer<QAction>> grayed_;
};

}  // namespace patchy::ui
