#include "ui/title_button_group_box.hpp"

#include "ui/action_icons.hpp"
#include "ui/theme_palette.hpp"

#include <QEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QStyle>
#include <QStyleOptionGroupBox>
#include <QToolTip>

#include <algorithm>

namespace patchy::ui {

InfoMarkButton::InfoMarkButton(QWidget* parent) : QAbstractButton(parent) {
  setAttribute(Qt::WA_Hover);  // repaint on enter and leave for the hover fill
  setCursor(Qt::PointingHandCursor);
}

void InfoMarkButton::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  if (isEnabled() && underMouse()) {
    painter.fillRect(rect(), theme().button_hover_bg);
  }
  // Fetched per paint, so a scheme change repaints it in the new ink.
  const auto pixmap = icon().pixmap(iconSize(), devicePixelRatioF(), isEnabled() ? QIcon::Normal : QIcon::Disabled);
  const QSize size = iconSize();
  painter.drawPixmap(QRect(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size), pixmap);
}

InfoMarkButton* make_info_tip_mark(QWidget* parent, const QString& object_name, const QString& text,
                                   const QString& accessible_name, bool beside_group_title) {
  auto* mark = new InfoMarkButton(parent);
  mark->setObjectName(object_name);
  mark->setIcon(info_mark_icon());
  if (beside_group_title) {
    // About the title text's height, so it fits above the frame line beside it.
    mark->setIconSize(QSize(12, 12));
    mark->setFixedSize(16, 12);
  } else {
    mark->setIconSize(QSize(14, 14));
    mark->setFixedSize(16, 16);
  }
  mark->setFocusPolicy(Qt::NoFocus);
  mark->setToolTip(text);
  mark->setAccessibleName(accessible_name);
  mark->setAccessibleDescription(text);
  QObject::connect(mark, &QAbstractButton::clicked, mark, [mark] {
    QToolTip::showText(mark->mapToGlobal(QPoint(0, mark->height())), mark->toolTip(), mark);
  });
  return mark;
}

void TitleButtonGroupBox::set_title_button(QAbstractButton* button) {
  button_ = button;
  place_button();
}

void TitleButtonGroupBox::resizeEvent(QResizeEvent* event) {
  QGroupBox::resizeEvent(event);
  place_button();
}

void TitleButtonGroupBox::changeEvent(QEvent* event) {
  QGroupBox::changeEvent(event);
  place_button();
}

bool TitleButtonGroupBox::event(QEvent* event) {
  const bool handled = QGroupBox::event(event);
  if (event->type() == QEvent::Polish || event->type() == QEvent::Show || event->type() == QEvent::LayoutRequest) {
    place_button();
  }
  return handled;
}

TitleButtonGroupBox::TitleRects TitleButtonGroupBox::title_rects() const {
  QStyleOptionGroupBox option;
  initStyleOption(&option);
  return {style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxLabel, this),
          style()->subControlRect(QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxFrame, this)};
}

void TitleButtonGroupBox::apply_title_margin(int title_height) {
  applied_top_margin_ = title_height + 1;
  auto sheet = QStringLiteral("QGroupBox { margin-top: %1px; }").arg(applied_top_margin_);
  if (title_pinned_) {
    sheet += QStringLiteral(" QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; "
                            "left: %1px; }")
                 .arg(title_left_);
  }
  setStyleSheet(sheet);
}

void TitleButtonGroupBox::place_button() {
  // setStyleSheet sends StyleChange, and so calls this again, before it returns.
  if (placing_) return;
  placing_ = true;
  auto rects = title_rects();
  // Only once polished: until then the style answers from the rules it cached for the box,
  // so a margin set here could not be measured.
  if (!title().isEmpty() && testAttribute(Qt::WA_WState_Polished)) {
    const bool stale_margin = applied_top_margin_ >= 0 && applied_top_margin_ != rects.label.height() + 1;
    if (stale_margin || (applied_top_margin_ < 0 && rects.label.bottom() >= rects.frame.top())) {
      apply_title_margin(rects.label.height());
      rects = title_rects();
    }
    // Still on the line: the style moved the title down with the margin.
    if (applied_top_margin_ >= 0 && !title_pinned_ && rects.label.bottom() >= rects.frame.top()) {
      title_pinned_ = true;
      title_left_ = rects.label.left();
      apply_title_margin(rects.label.height());
      rects = title_rects();
    }
  }
  if (button_ != nullptr) {
    const auto size = button_->size();
    int top = rects.label.top() + (rects.label.height() - size.height()) / 2;
    // QRect::bottom() is the last row inside: keep one clear row between the mark and the line.
    top = std::max(0, std::min(top, rects.frame.top() - 1 - size.height()));
    button_->move(rects.label.right() + 1, top);
    button_->raise();
  }
  placing_ = false;
}

}  // namespace patchy::ui
