#include "ui/canvas_brush_panel.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QEvent>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QStyle>
#include <QStyleOptionMenuItem>
#include <QTabletEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace patchy::ui {

namespace {

constexpr int kFrameWidth = 1;

// Draws one item as `menu` would, over the whole of `rect`.
void paint_menu_item(QPainter& painter, QMenu& menu, const QAction& action, const QRect& rect, bool enabled,
                     bool selected, bool down) {
  QStyleOptionMenuItem option;
  init_menu_item_option(menu, action, option);
  option.rect = rect;
  option.menuRect = rect;
  option.state.setFlag(QStyle::State_Active);
  option.state.setFlag(QStyle::State_Enabled, enabled);
  option.state.setFlag(QStyle::State_Selected, enabled && selected);
  option.state.setFlag(QStyle::State_Sunken, enabled && down);
  option.palette.setCurrentColorGroup(enabled ? QPalette::Active : QPalette::Disabled);
  painter.fillRect(rect, theme().menu_bg);
  menu.style()->drawControl(QStyle::CE_MenuItem, &option, &painter, &menu);
}

// The line between two groups. Presses fall through to the panel, which they move.
class MenuSeparatorRow final : public QWidget {
public:
  MenuSeparatorRow(QMenu& menu, QAction& action, QWidget* parent) : QWidget(parent), menu_(menu), action_(action) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    QStyleOptionMenuItem option;
    init_menu_item_option(menu, action, option);
    // As QMenu measures a separator.
    setFixedHeight(std::max(1, menu.style()->sizeFromContents(QStyle::CT_MenuItem, &option, QSize(2, 2), &menu).height()));
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    paint_menu_item(painter, menu_, action_, rect(), true, false, false);
  }

private:
  QMenu& menu_;
  QAction& action_;
};

// One command, drawn as the menu's item. It takes the keyboard from Tab only, so a click leaves
// it with the canvas.
class MenuCommandRow final : public QAbstractButton {
public:
  MenuCommandRow(QMenu& menu, QAction& action, QWidget* parent) : QAbstractButton(parent), menu_(menu), action_(action) {
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::TabFocus);
    setFixedHeight(menu.actionGeometry(&action).height());
  }

  [[nodiscard]] QAction& action() const noexcept { return action_; }

  void refresh(bool available) {
    // No text of its own: a button makes a window shortcut of the & in its text.
    auto name = action_.text().section(QLatin1Char('\t'), 0, 0);
    setAccessibleName(name.remove(QLatin1Char('&')));
    setEnabled(action_.isEnabled() && available);
    update();
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    paint_menu_item(painter, menu_, action_, rect(), isEnabled(), underMouse() || hasFocus(), isDown());
  }

private:
  QMenu& menu_;
  QAction& action_;
};

}  // namespace

CanvasBrushPanel::CanvasBrushPanel(QWidget& canvas) : QWidget(canvas.window()), canvas_(&canvas) {
  setObjectName(QStringLiteral("canvasBrushMenu"));
  setAttribute(Qt::WA_DeleteOnClose);
  // Whatever the panel leaves unused stops here: not a press on the window's own chrome, not the
  // window's toolbar menu, not a wheel step for the canvas underneath.
  setAttribute(Qt::WA_NoMousePropagation);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setCursor(Qt::ArrowCursor);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(kFrameWidth, kFrameWidth, kFrameWidth, kFrameWidth);
  layout->setSpacing(0);
  hide();
  // A closed document takes its canvas away before anything can ask it to close this.
  connect(&canvas, &QObject::destroyed, this, [this] {
    hide();
    deleteLater();
  });
}

void CanvasBrushPanel::set_rows(QWidget& rows) {
  rows_ = &rows;
  layout()->addWidget(&rows);
}

void CanvasBrushPanel::set_commands(QMenu& menu, std::function<bool(const QAction&)> available) {
  menu_ = &menu;
  command_available_ = std::move(available);
  menu.ensurePolished();
  // The menu's own layout: a width with room for the keys, the separators it would leave out.
  setMinimumWidth(menu.sizeHint().width());
  const auto add_separator = [this, &menu](QAction& action) {
    layout()->addWidget(new MenuSeparatorRow(menu, action, this));
  };
  bool first = true;
  for (auto* action : menu.actions()) {
    if (menu.actionGeometry(action).isEmpty()) {
      continue;
    }
    if (std::exchange(first, false) && rows_ != nullptr) {
      auto* leading = new QAction(this);
      leading->setSeparator(true);
      add_separator(*leading);
    }
    if (action->isSeparator()) {
      add_separator(*action);
      continue;
    }
    auto* row = new MenuCommandRow(menu, *action, this);
    layout()->addWidget(row);
    connect(action, &QAction::changed, row, [this, row] { refresh_command(*row); });
    if (auto* submenu = action->menu(); submenu != nullptr) {
      connect(row, &QAbstractButton::clicked, submenu,
              [row, submenu] { submenu->popup(row->mapToGlobal(QPoint(row->width(), 0))); });
      connect(submenu, &QMenu::triggered, this, [this] { close(); });
    } else {
      connect(row, &QAbstractButton::clicked, this, [this, action] {
        // Run once this click has been handled: a command may open a dialog, whose event loop
        // must not run inside the mouse handler of a row that is going away. Posted ahead of the
        // panel's own deletion, which waits for the command to return.
        QMetaObject::invokeMethod(action, &QAction::trigger, Qt::QueuedConnection);
        close();
      });
    }
  }
  refresh_commands();
}

void CanvasBrushPanel::refresh_command(QWidget& row) {
  auto& command = static_cast<MenuCommandRow&>(row);
  command.refresh(!command_available_ || command_available_(command.action()));
}

void CanvasBrushPanel::refresh_commands() {
  for (auto* button : findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
    refresh_command(*button);
  }
}

QWidget* CanvasBrushPanel::command_row(const QAction* action) const {
  // The panel's own buttons are its command rows; the settings' controls sit deeper.
  for (auto* button : findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
    if (&static_cast<MenuCommandRow*>(button)->action() == action) {
      return button;
    }
  }
  return nullptr;
}

QList<QAction*> CanvasBrushPanel::commands() const {
  return menu_ != nullptr ? menu_->actions() : QList<QAction*>{};
}

QRect CanvasBrushPanel::allowed_area() const {
  auto area = parentWidget()->rect();
  // Below the window's title: Windows takes a press there for its own caption, whatever is on top.
  if (const auto* main_window = qobject_cast<const QMainWindow*>(parentWidget()); main_window != nullptr) {
    if (const auto* bar = main_window->menuWidget(); bar != nullptr && bar->isVisible()) {
      area.setTop(bar->geometry().bottom() + 1);
    }
  } else if (canvas_ != nullptr) {
    area.setTop(canvas_->mapTo(parentWidget(), QPoint()).y());
  }
  return area;
}

QPoint CanvasBrushPanel::clamped(QPoint position) const {
  const auto area = allowed_area();
  // A panel larger than a small window may move until either edge shows.
  const auto inside = [](int value, int low, int high) {
    return std::clamp(value, std::min(low, high), std::max(low, high));
  };
  return {inside(position.x(), area.left(), area.right() + 1 - width()),
          inside(position.y(), area.top(), area.bottom() + 1 - height())};
}

void CanvasBrushPanel::open_at(QPoint global_position) {
  adjustSize();
  const auto area = allowed_area();
  auto position = parentWidget()->mapFromGlobal(global_position);
  // Down and right of the pointer; where that has no room, on its other side, as a menu does.
  if (position.x() + width() > area.right() + 1) {
    position.rx() -= width();
  }
  if (position.y() + height() > area.bottom() + 1) {
    position.ry() -= height();
  }
  position.setX(std::max(position.x(), area.left()));
  position.setY(std::max(position.y(), area.top()));
  move(position);
  qApp->installEventFilter(this);
  show();
  raise();
}

void CanvasBrushPanel::schedule_brush_refresh() {
  if (std::exchange(refresh_scheduled_, true)) {
    return;
  }
  QMetaObject::invokeMethod(
      this,
      [this] {
        refresh_scheduled_ = false;
        emit brush_changed();
      },
      Qt::QueuedConnection);
}

void CanvasBrushPanel::return_keyboard() {
  if (canvas_ != nullptr && QApplication::focusWidget() != nullptr && isAncestorOf(QApplication::focusWidget())) {
    canvas_->setFocus(Qt::OtherFocusReason);
  }
}

bool CanvasBrushPanel::event(QEvent* event) {
  if (event->type() == QEvent::ShortcutOverride) {
    // Enter and Escape in a field are the panel's (keyPressEvent), not a window shortcut's.
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Escape || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      key->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

bool CanvasBrushPanel::eventFilter(QObject* watched, QEvent* event) {
  // On the application, so a control in the panel needs no filter of its own, whenever it came.
  switch (event->type()) {
    case QEvent::Resize:
      if (watched == parentWidget()) {
        move(clamped(pos()));  // a window made smaller never strands it outside
      }
      break;
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease:
    case QEvent::TabletLeaveProximity:
      pen_buttons_ = static_cast<QTabletEvent*>(event)->buttons();
      break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseButtonRelease:
    case QEvent::ContextMenu:
      // A field's open slider popup and a menu are windows of their own, so not in here.
      if (const auto* widget = qobject_cast<QWidget*>(watched);
          widget != nullptr && (widget == this || isAncestorOf(widget)) && take_right_click(*event)) {
        event->accept();
        return true;
      }
      break;
    default:
      break;
  }
  return QWidget::eventFilter(watched, event);
}

bool CanvasBrushPanel::take_right_click(QEvent& event) {
  if (event.type() == QEvent::ContextMenu) {
    // The mouse's comes with the press or, on Windows, after the release. The keyboard's menu
    // key still opens a field's own menu.
    return static_cast<QContextMenuEvent&>(event).reason() != QContextMenuEvent::Keyboard;
  }
  const auto& mouse = static_cast<QMouseEvent&>(event);
  if (event.type() != QEvent::MouseButtonRelease) {
    // Only a press with no other button down starts a click; one made during a drag of the
    // panel or a control does nothing, and another button ends one.
    right_pressed_ = mouse.buttons() == Qt::RightButton;
    right_press_by_pen_ = (pen_buttons_ & Qt::RightButton) != 0;
  } else if (mouse.button() == Qt::RightButton && std::exchange(right_pressed_, false)) {
    // Once the whole click has been handled: a panel closed at the press, or before Windows sends
    // the context-menu event, would leave the rest of the click to what lies behind it.
    QMetaObject::invokeMethod(
        this, [this, by_pen = right_press_by_pen_] { emit right_clicked(by_pen); }, Qt::QueuedConnection);
  }
  return mouse.button() == Qt::RightButton;
}

bool CanvasBrushPanel::focusNextPrevChild(bool next) {
  // Tab goes round the panel's own controls; Enter or Escape hands the keyboard back.
  auto* from = QApplication::focusWidget();
  if (from == nullptr || !isAncestorOf(from)) {
    return QWidget::focusNextPrevChild(next);
  }
  for (auto* to = from;;) {
    to = next ? to->nextInFocusChain() : to->previousInFocusChain();
    if (to == nullptr || to == from) {
      return true;
    }
    if (isAncestorOf(to) && (to->focusPolicy() & Qt::TabFocus) != 0 && to->focusProxy() == nullptr &&
        to->isVisible() && to->isEnabled() && !from->isAncestorOf(to) && !to->isAncestorOf(from)) {
      to->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
      return true;
    }
  }
}

void CanvasBrushPanel::changeEvent(QEvent* event) {
  if (event->type() == QEvent::LanguageChange) {
    close();  // its labels were made for the old language
  }
  QWidget::changeEvent(event);
}

void CanvasBrushPanel::closeEvent(QCloseEvent* event) {
  return_keyboard();
  QWidget::closeEvent(event);
  emit closed();
}

void CanvasBrushPanel::keyPressEvent(QKeyEvent* event) {
  // What a focused control left alone. A field puts an edit back on its first Escape itself.
  switch (event->key()) {
    case Qt::Key_Escape:
      event->accept();
      if (!event->isAutoRepeat()) {
        close();
      }
      return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      event->accept();
      if (auto* row = dynamic_cast<MenuCommandRow*>(QApplication::focusWidget()); row != nullptr) {
        row->click();
      } else {
        return_keyboard();  // the field has taken its value: back to painting
      }
      return;
    default:
      QWidget::keyPressEvent(event);
  }
}

void CanvasBrushPanel::mousePressEvent(QMouseEvent* event) {
  event->accept();
  if (event->button() != Qt::LeftButton || event->buttons() != Qt::LeftButton) {
    return;
  }
  return_keyboard();
  // The moves of this drag go to the pressed child (the preview, the rows' background) and come
  // up here from it. Queued ones are coalesced where they arrive, and only there.
  if (handle_ != nullptr) {
    coalesce_widget_drag_moves(*handle_, false);
  }
  handle_ = childAt(event->position().toPoint());
  if (handle_ == nullptr) {
    handle_ = this;
  }
  coalesce_widget_drag_moves(*handle_);
  press_global_ = event->globalPosition().toPoint();
  press_position_ = pos();
  moving_ = false;
}

void CanvasBrushPanel::mouseMoveEvent(QMouseEvent* event) {
  event->accept();
  if (!press_global_.has_value()) {
    return;
  }
  if ((event->buttons() & Qt::LeftButton) == 0) {
    press_global_.reset();  // the release went elsewhere
    return;
  }
  const auto travel = event->globalPosition().toPoint() - *press_global_;
  moving_ = moving_ || travel.manhattanLength() >= QApplication::startDragDistance();
  if (moving_) {
    move(clamped(press_position_ + travel));
  }
}

void CanvasBrushPanel::mouseReleaseEvent(QMouseEvent* event) {
  event->accept();
  if (event->button() == Qt::LeftButton) {
    press_global_.reset();
    moving_ = false;
  }
}

void CanvasBrushPanel::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.fillRect(rect(), theme().menu_border);
  painter.fillRect(rect().adjusted(kFrameWidth, kFrameWidth, -kFrameWidth, -kFrameWidth), theme().menu_bg);
}

}  // namespace patchy::ui
