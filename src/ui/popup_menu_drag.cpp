#include "ui/popup_menu_drag.hpp"

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QScreen>
#include <QString>
#include <QStringLiteral>
#include <QWidget>

#include <algorithm>

namespace patchy::ui {

bool PopupMenuDragger::supported() {
  return !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"));
}

bool PopupMenuDragger::dragging(const QObject& menu) {
  return menu.property(kDraggingProperty).toBool();
}

PopupMenuDragger* PopupMenuDragger::install(QMenu& menu, std::initializer_list<QWidget*> handles) {
  if (!supported()) {
    return nullptr;
  }
  auto* dragger = new PopupMenuDragger(menu);
  menu.installEventFilter(dragger);
  for (auto* handle : handles) {
    if (handle != nullptr) {
      handle->installEventFilter(dragger);
    }
  }
  return dragger;
}

PopupMenuDragger::PopupMenuDragger(QMenu& menu) : QObject(&menu), menu_(&menu) {
  setObjectName(QStringLiteral("patchyPopupMenuDragger"));
}

bool PopupMenuDragger::starts_drag(QObject* watched, QPoint local) const {
  if (watched != menu_.data()) {
    // A handle: only presses its own children left alone reach it here.
    return true;
  }
  // The menu itself: its frame, margins and separators, never a command row (nor a press
  // outside, which closes the menu).
  if (!menu_->rect().contains(local)) {
    return false;
  }
  const auto* action = menu_->actionAt(local);
  return action == nullptr || action->isSeparator();
}

void PopupMenuDragger::move_menu(QPoint global) {
  auto target = start_position_ + (global - *press_global_);
  const auto* screen = QGuiApplication::screenAt(global);
  if (screen == nullptr) {
    screen = menu_->screen();
  }
  if (screen != nullptr) {
    const auto area = screen->availableGeometry();
    const auto size = menu_->frameGeometry().size();
    target.setX(std::max(area.left(), std::min(target.x(), area.right() + 1 - size.width())));
    target.setY(std::max(area.top(), std::min(target.y(), area.bottom() + 1 - size.height())));
  }
  if (target != menu_->pos()) {
    menu_->move(target);
  }
}

void PopupMenuDragger::end_drag() {
  press_global_.reset();
  moving_ = false;
  if (menu_ != nullptr) {
    menu_->setProperty(kDraggingProperty, false);
  }
}

bool PopupMenuDragger::eventFilter(QObject* watched, QEvent* event) {
  if (menu_ == nullptr) {
    return QObject::eventFilter(watched, event);
  }
  switch (event->type()) {
    case QEvent::MouseButtonPress: {
      const auto* mouse = static_cast<QMouseEvent*>(event);
      if (press_global_.has_value() || mouse->button() != Qt::LeftButton || mouse->buttons() != Qt::LeftButton ||
          !starts_drag(watched, mouse->position().toPoint())) {
        break;
      }
      press_global_ = mouse->globalPosition().toPoint();
      start_position_ = menu_->pos();
      moving_ = false;
      return true;
    }
    case QEvent::MouseMove: {
      if (!press_global_.has_value()) {
        break;
      }
      const auto* mouse = static_cast<QMouseEvent*>(event);
      if ((mouse->buttons() & Qt::LeftButton) == 0) {
        // The release went elsewhere.
        end_drag();
        break;
      }
      const auto global = mouse->globalPosition().toPoint();
      if (!moving_ && (global - *press_global_).manhattanLength() >= QApplication::startDragDistance()) {
        moving_ = true;
        menu_->setProperty(kDraggingProperty, true);
      }
      if (moving_) {
        move_menu(global);
      }
      return true;
    }
    case QEvent::MouseButtonRelease: {
      const auto* mouse = static_cast<QMouseEvent*>(event);
      if (!press_global_.has_value() || mouse->button() != Qt::LeftButton) {
        break;
      }
      end_drag();
      return true;
    }
    case QEvent::Hide:
      if (watched == menu_.data()) {
        end_drag();
      }
      break;
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

}  // namespace patchy::ui
