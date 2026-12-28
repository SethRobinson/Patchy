#include "ui/tool_palette_layout.hpp"

#include "ui/app_style.hpp"
#include "ui/icon_theme.hpp"
#include "ui/theme_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStatusTipEvent>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QWindow>

#include <algorithm>
#include <limits>
#include <utility>

namespace patchy::ui {
namespace {

// A slot's toolbar item. The palette asks it for a widget whenever the item is added, and
// hands the widget back when it is removed: the slot's one button moves in and out, never
// deleted, so its filters, menu and shown tool survive every rebuild and layout switch.
class ToolPaletteSlotAction final : public QWidgetAction {
public:
  ToolPaletteSlotAction(QToolButton* button, QWidget* stash, QObject* parent)
      : QWidgetAction(parent), button_(button), stash_(stash) {}

protected:
  QWidget* createWidget(QWidget* parent) override {
    // Only the palette gets the button. Qt's toolbar layout also adds a folded item to its
    // overflow menu while the bar's main window has no room for the open columns (the canvas
    // host squeezed to its minimum, or not shown yet). A menu that took the button pulled it
    // out of the bar in the middle of the bar's layout pass: Qt dropped the bar's item for the
    // tool, and the button ended up listed twice in the stash, deleted twice with the window
    // (docs/tool-palette-position.md, "Narrow canvas and before the first show").
    if (button_ == nullptr || parent == nullptr || parent != QObject::parent()) {
      return nullptr;
    }
    button_->setParent(parent);
    return button_;
  }

  void deleteWidget(QWidget* widget) override {
    widget->hide();
    if (stash_ != nullptr) {
      widget->setParent(stash_);
    } else {
      widget->deleteLater();
    }
  }

private:
  QPointer<QToolButton> button_;
  QPointer<QWidget> stash_;
};

// The layout's object name: ToolPaletteLayout::of finds it among the palette's children.
constexpr const char* kLayoutObjectName = "toolPaletteLayout";

// The expand row's height, Qt's extension button height (the qt_toolbar_ext_button QSS rule):
// the scroll-down arrow covers that button's band right above it.
constexpr int kExpandRowHeight = 14;

QString tool_id(const QAction* tool) {
  return tool != nullptr ? tool->property(kToolPaletteToolIdProperty).toString() : QString();
}

}  // namespace

ToolPaletteScrollArrow::ToolPaletteScrollArrow(Direction direction, QWidget* parent)
    : QWidget(parent), direction_(direction) {
  switch (direction) {
    case Direction::Up:
      setObjectName(QStringLiteral("toolPaletteScrollUpArrow"));
      // A toolbar item: the toolbar would squeeze a plain widget's row; it keeps its 12 px.
      setFixedHeight(sizeHint().height());
      break;
    case Direction::Down:
      setObjectName(QStringLiteral("toolPaletteScrollDownArrow"));
      break;
    case Direction::Expand:
      setObjectName(QStringLiteral("toolPaletteExpandArrow"));
      break;
  }
  // Repaint on enter and leave for the hover fill.
  setAttribute(Qt::WA_Hover);
}

QSize ToolPaletteScrollArrow::sizeHint() const {
  return {24, direction_ == Direction::Up ? 12 : kExpandRowHeight};
}

void ToolPaletteScrollArrow::paintEvent(QPaintEvent* event) {
  QWidget::paintEvent(event);
  const auto& colors = theme();
  QPainter painter(this);
  painter.fillRect(rect(), colors.tool_palette_bg);
  if (underMouse()) {
    painter.fillRect(rect(), colors.button_hover_bg);
    painter.setPen(colors.button_hover_border);
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
  }
  painter.setRenderHint(QPainter::Antialiasing);
  if (direction_ == Direction::Expand) {
    // The extension's own chevron, pointing where the columns open: to the left while the
    // palette sits on the right of the window (GitHub issue 865).
    const auto* palette = parentWidget();
    const bool points_left = palette != nullptr && palette->property(kToolPaletteOnRightProperty).toBool();
    constexpr int kChevron = 12;
    themed_svg_icon(points_left ? QStringLiteral("chevron-left") : QStringLiteral("chevron-right"))
        .paint(&painter, QRect((width() - kChevron) / 2, (height() - kChevron) / 2, kChevron, kChevron));
    return;
  }
  // A small filled chevron, centered.
  const QPointF center(width() / 2.0, height() / 2.0);
  constexpr qreal kHalfWidth = 4.5;
  constexpr qreal kHalfHeight = 2.5;
  const qreal tip = direction_ == Direction::Up ? -kHalfHeight : kHalfHeight;
  QPainterPath path;
  path.moveTo(center.x() - kHalfWidth, center.y() - tip);
  path.lineTo(center.x() + kHalfWidth, center.y() - tip);
  path.lineTo(center.x(), center.y() + tip);
  path.closeSubpath();
  painter.fillPath(path, colors.icon_ink);
}

void ToolPaletteScrollArrow::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && on_click) {
    on_click();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

ToolPaletteLayout::ToolPaletteLayout(QToolBar* palette, QWidget* stash)
    : QObject(palette), palette_(palette), stash_(stash) {
  setObjectName(QLatin1String(kLayoutObjectName));
  extension_ = palette->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"));
  auto* scroll_up = new ToolPaletteScrollArrow(ToolPaletteScrollArrow::Direction::Up, palette);
  scroll_up->on_click = [this] { scroll_by(-1); };
  scroll_up_item_ = palette->addWidget(scroll_up);
  scroll_up_item_->setVisible(false);
  // The down arrow covers the overflow extension in wheel-scroll mode: it sits where Qt
  // seats the extension, so it shows exactly when the column overflows.
  scroll_down_arrow_ = new ToolPaletteScrollArrow(ToolPaletteScrollArrow::Direction::Down, palette);
  scroll_down_arrow_->on_click = [this] { scroll_by(1); };
  scroll_down_arrow_->hide();
  // In wheel-scroll mode the expand arrow gets a row of its own under the down arrow, kept
  // whenever any tool is hidden: a column scrolled to its last tool no longer overflows, so
  // Qt hides its extension there (GitHub issue 488).
  expand_arrow_ = new ToolPaletteScrollArrow(ToolPaletteScrollArrow::Direction::Expand, palette);
  expand_arrow_->on_click = [this] { expand(); };
  expand_arrow_->hide();
  palette->installEventFilter(this);
  if (extension_ != nullptr) {
    extension_->installEventFilter(this);
    // Open columns show every tool and need no rows of ours: settled before Qt's own
    // expand or collapse (clicked) lays the bar out.
    connect(extension_, &QToolButton::toggled, this, [this] {
      update_extension_band();
      update_bottom_reserve();
      schedule_scroll_update();
    });
  }
}

void ToolPaletteLayout::add_slot(int cluster, QToolButton* button, QMenu* menu, QList<QAction*> members,
                                 QAction* cycle, QList<QToolButton*> member_buttons) {
  prepare_button(button);
  Slot slot;
  slot.cluster = cluster;
  slot.button = button;
  slot.menu = menu;
  slot.members = std::move(members);
  slot.cycle = cycle;
  slot.item = new ToolPaletteSlotAction(button, stash_, palette_);
  // Member buttons pair with the members one to one, or the group never shows them.
  if (menu != nullptr && member_buttons.size() == slot.members.size()) {
    for (auto* member_button : member_buttons) {
      prepare_button(member_button);
      slot.member_buttons.push_back(member_button);
      slot.member_items.push_back(new ToolPaletteSlotAction(member_button, stash_, palette_));
    }
  }
  slots_.push_back(std::move(slot));
}

void ToolPaletteLayout::prepare_button(QToolButton* button) {
  // A button inside a two-column row has no toolbar parent, so it would lose the bar's
  // auto-raise and icon size: both are set on the button itself.
  button->setAutoRaise(true);
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setIconSize(palette_->iconSize());
  QObject::connect(palette_, &QToolBar::iconSizeChanged, button, &QToolButton::setIconSize);
  button->hide();
  button->setParent(stash_);
}

QList<QAction*> ToolPaletteLayout::visible_members(const Slot& slot) const {
  QList<QAction*> visible;
  for (auto* member : slot.members) {
    if (!tool_hidden(member)) {
      visible.push_back(member);
    }
  }
  return visible;
}

std::vector<std::pair<QToolButton*, QWidgetAction*>> ToolPaletteLayout::shown_buttons(const Slot& slot) const {
  const auto visible = visible_members(slot);
  if (visible.isEmpty()) {
    return {};
  }
  // A group shows its own button while it holds two tools or more; with one left, or with no
  // tool groups, each tool gets a plain button that opens no flyout (GitHub issue 499).
  if (slot.member_buttons.isEmpty() || (!customization_.ungroup_tools && visible.size() > 1)) {
    return {{slot.button, slot.item}};
  }
  std::vector<std::pair<QToolButton*, QWidgetAction*>> buttons;
  for (qsizetype index = 0; index < slot.members.size(); ++index) {
    if (visible.contains(slot.members[index])) {
      buttons.emplace_back(slot.member_buttons[index], slot.member_items[index]);
    }
  }
  return buttons;
}

bool ToolPaletteLayout::tool_hidden(const QAction* tool) const {
  const auto id = tool_id(tool);
  return !id.isEmpty() && customization_.hidden_tools.contains(id);
}

QList<QAction*> ToolPaletteLayout::cycle_members(const QToolButton* button) const {
  for (const auto& slot : slots_) {
    if (slot.button == button) {
      const auto visible = visible_members(slot);
      return visible.isEmpty() ? slot.members : visible;
    }
  }
  return {};
}

void ToolPaletteLayout::refresh_flyout(const Slot& slot) {
  if (slot.menu == nullptr) {
    return;
  }
  auto shown = visible_members(slot);
  if (shown.isEmpty()) {
    shown = slot.members;
  }
  // A member left out leaves the menu; the cycle command stays last, after a separator.
  slot.menu->clear();
  for (auto* member : shown) {
    slot.menu->addAction(member);
  }
  if (slot.cycle != nullptr) {
    slot.menu->addSeparator();
    slot.menu->addAction(slot.cycle);
  }
  if (!shown.contains(slot.button->defaultAction())) {
    slot.button->setDefaultAction(shown.front());
    slot.button->setMenu(slot.menu);
    slot.button->setToolTip(shown.front()->toolTip());
  }
}

void ToolPaletteLayout::apply(const ToolPaletteCustomization& customization) {
  customization_ = normalized_tool_palette_customization(customization);
  if (palette_ == nullptr) {
    return;
  }
  // An open overflow expansion was measured for the old items: close it first.
  if (extension_ != nullptr && extension_->isChecked()) {
    extension_->click();
  }
  for (const auto& slot : slots_) {
    refresh_flyout(slot);
  }
  clear_items();
  build_items();
  scroll_offset_ = 0;
  wheel_remainder_ = 0;
  apply_scroll();
  update_extension_band();
  update_bottom_reserve();
  schedule_scroll_update();
}

void ToolPaletteLayout::clear_items() {
  for (const auto& item : items_) {
    if (item.row != nullptr) {
      for (auto* button : item.row->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
        button->hide();
        button->setParent(stash_);
      }
    }
    palette_->removeAction(item.action);
    if (item.separator || item.row != nullptr) {
      delete item.action;
    }
  }
  items_.clear();
}

void ToolPaletteLayout::build_items() {
  int clusters = 0;
  for (const auto& slot : slots_) {
    clusters = std::max(clusters, slot.cluster + 1);
  }
  const int spacing = palette_->layout() != nullptr ? palette_->layout()->spacing() : 1;
  // Without separators (GitHub issue 733) the clusters run together as one: no line, no gap,
  // and in two columns no half-empty row at a cluster's end, only possibly the last one.
  const int groups = customization_.show_separators ? clusters : std::min(clusters, 1);
  bool first = true;
  for (int group = 0; group < groups; ++group) {
    std::vector<std::pair<QToolButton*, QWidgetAction*>> shown;
    for (const auto& slot : slots_) {
      if (!customization_.show_separators || slot.cluster == group) {
        const auto buttons = shown_buttons(slot);
        shown.insert(shown.end(), buttons.begin(), buttons.end());
      }
    }
    if (shown.empty()) {
      continue;
    }
    if (!first) {
      items_.push_back({palette_->addSeparator(), true, nullptr});
    }
    first = false;
    if (!customization_.two_columns) {
      for (const auto& [button, item] : shown) {
        item->setVisible(true);
        palette_->addAction(item);
        items_.push_back({item, false, nullptr});
      }
      continue;
    }
    // Two columns: the group's tools left to right, two to a row (philipzae's layout in
    // GitHub issue 213). A row is one toolbar item, so an overflow folds whole rows.
    for (std::size_t index = 0; index < shown.size(); index += 2) {
      auto* row = new QWidget(palette_);
      row->setObjectName(QStringLiteral("toolPaletteRow"));
      auto* row_layout = new QHBoxLayout(row);
      row_layout->setContentsMargins(0, 0, 0, 0);
      row_layout->setSpacing(spacing);
      for (std::size_t column = index; column < std::min(shown.size(), index + 2); ++column) {
        auto* button = shown[column].first;
        button->setParent(row);
        row_layout->addWidget(button);
        button->show();
      }
      row_layout->addStretch(1);
      items_.push_back({palette_->addWidget(row), false, row});
    }
  }
}

bool ToolPaletteLayout::scroll_mode() const { return customization_.wheel_scroll; }

bool ToolPaletteLayout::scroll_arrows_shown() const { return scroll_mode() && customization_.show_scroll_arrows; }

bool ToolPaletteLayout::expand_row_shown() const { return scroll_mode() && customization_.show_expand_button; }

void ToolPaletteLayout::update_extension_band() {
  if (palette_ == nullptr || extension_ == nullptr) {
    return;
  }
  // Open columns keep Qt's extension: it is the arrow that closes them.
  const bool hidden = scroll_mode() && !customization_.show_scroll_arrows && !expanded();
  if (palette_->property(kToolBarExtensionHiddenProperty).toBool() == hidden) {
    return;
  }
  palette_->setProperty(kToolBarExtensionHiddenProperty, hidden);
  // The sheet's rule for the button reads the bar's property: re-evaluate it, then let Qt
  // lay the bar out again with the style's new extension extent.
  extension_->style()->unpolish(extension_);
  extension_->style()->polish(extension_);
  extension_->updateGeometry();
  if (auto* bar_layout = palette_->layout(); bar_layout != nullptr) {
    bar_layout->invalidate();
  }
  palette_->updateGeometry();
}

int ToolPaletteLayout::scrollable_count() const {
  return static_cast<int>(std::count_if(items_.begin(), items_.end(), [](const Item& item) { return !item.separator; }));
}

void ToolPaletteLayout::apply_scroll() {
  if (!scroll_mode()) {
    scroll_offset_ = 0;
  }
  scroll_offset_ = std::clamp(scroll_offset_, 0, std::max(0, scrollable_count() - 1));
  // Items above the offset sit off the top; a separator goes with the cluster above it.
  int index = 0;
  for (const auto& item : items_) {
    if (item.separator) {
      item.action->setVisible(index > scroll_offset_);
      continue;
    }
    item.action->setVisible(index >= scroll_offset_);
    ++index;
  }
  scroll_up_item_->setVisible(scroll_arrows_shown() && scroll_offset_ > 0);
}

bool ToolPaletteLayout::expanded() const { return extension_ != nullptr && extension_->isChecked(); }

bool ToolPaletteLayout::overflow_menu_in_use() const { return extension_ != nullptr && extension_->menu() != nullptr; }

bool ToolPaletteLayout::can_scroll_up() const { return scroll_mode() && !expanded() && scroll_offset_ > 0; }

bool ToolPaletteLayout::can_scroll_down() const {
  return scroll_mode() && !expanded() && palette_ != nullptr && scroll_offset_ < scrollable_count() - 1 &&
         palette_->sizeHint().height() > palette_->height();
}

void ToolPaletteLayout::expand() {
  // No room for columns while Qt folds the overflow into its menu: a click would only check
  // the button.
  if (palette_ == nullptr || extension_ == nullptr || expanded() || overflow_menu_in_use()) {
    return;
  }
  // The columns hold every item, so scroll back to the top, then lay the bar out at once:
  // a column scrolled to its last tool did not overflow and Qt had hidden its extension.
  hover_sync_pending_ = hover_sync_pending_ || scroll_offset_ != 0;
  scroll_offset_ = 0;
  wheel_remainder_ = 0;
  apply_scroll();
  if (auto* bar_layout = palette_->layout(); bar_layout != nullptr) {
    bar_layout->invalidate();
    bar_layout->activate();
  }
  if (!extension_->isHidden()) {
    extension_->click();
  }
  schedule_scroll_update();
}

bool ToolPaletteLayout::scroll_by(int steps) {
  bool moved = false;
  for (; steps > 0 && can_scroll_down(); --steps) {
    ++scroll_offset_;
    apply_scroll();
    moved = true;
  }
  for (; steps < 0 && can_scroll_up(); ++steps) {
    --scroll_offset_;
    apply_scroll();
    moved = true;
  }
  if (moved) {
    hover_sync_pending_ = true;
    schedule_scroll_update();
  }
  return moved;
}

bool ToolPaletteLayout::scroll_by_wheel(int angle_delta) {
  if (!scroll_mode()) {
    return false;
  }
  // A notched wheel sends 120 per step; a touchpad's small deltas add up to steps.
  wheel_remainder_ += angle_delta;
  int steps = 0;
  for (; wheel_remainder_ >= 120; wheel_remainder_ -= 120) {
    --steps;
  }
  for (; wheel_remainder_ <= -120; wheel_remainder_ += 120) {
    ++steps;
  }
  return steps != 0 && scroll_by(steps);
}

ToolPaletteLayout* ToolPaletteLayout::of(const QToolBar* palette) {
  if (palette == nullptr) {
    return nullptr;
  }
  return dynamic_cast<ToolPaletteLayout*>(
      palette->findChild<QObject*>(QLatin1String(kLayoutObjectName), Qt::FindDirectChildrenOnly));
}

std::vector<QWidget*> ToolPaletteLayout::stale_hover_widgets(const QToolBar& palette, QPoint pointer) {
  std::vector<QWidget*> stale;
  for (auto* widget : palette.findChildren<QWidget*>()) {
    if (widget->underMouse() &&
        !(widget->isVisible() && QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size()).contains(pointer))) {
      stale.push_back(widget);
    }
  }
  return stale;
}

void ToolPaletteLayout::sync_hover_to_pointer() {
  if (palette_ == nullptr || !palette_->isVisible()) {
    return;
  }
  // An open popup has the pointer, and while a button is down Qt settles enter and leave
  // itself on the release.
  if (QApplication::activePopupWidget() != nullptr || QGuiApplication::mouseButtons() != Qt::NoButton ||
      QWidget::mouseGrabber() != nullptr) {
    return;
  }
  // The buttons' places after the scroll, not the ones a queued layout pass will replace.
  if (auto* bar_layout = palette_->layout(); bar_layout != nullptr) {
    bar_layout->activate();
  }
  const QPoint pointer = QCursor::pos();
  auto* window = palette_->window();
  // The palette widget the pointer is on, when the pointer is on this window's palette.
  QPointer<QWidget> target;
  if (QRect(palette_->mapToGlobal(QPoint(0, 0)), palette_->size()).contains(pointer) &&
      (QApplication::topLevelAt(pointer) == window || window->underMouse())) {
    target = window->childAt(window->mapFromGlobal(pointer));
    if (target != nullptr && target != palette_ && !palette_->isAncestorOf(target)) {
      target = nullptr;
    }
  }
  std::vector<QPointer<QWidget>> stale;
  for (auto* widget : stale_hover_widgets(*palette_, pointer)) {
    stale.emplace_back(widget);
  }
  if (stale.empty() && (target == nullptr || target->underMouse())) {
    return;
  }
  // Qt first: a pointer move at the place the pointer rests, sent to the window as the
  // platform's moves are, makes Qt send its own leave and enter and remember the widget the
  // pointer is on now, so a later move off the palette leaves that widget.
  if (target != nullptr && window->windowHandle() != nullptr) {
    const QPointF local = window->mapFromGlobal(pointer);
    QMouseEvent move(QEvent::MouseMove, local, local, QPointF(pointer), Qt::NoButton, Qt::NoButton,
                     Qt::NoModifier);
    QCoreApplication::sendEvent(window->windowHandle(), &move);
  }
  // Then whatever that left: after a popup closed Qt holds no widget as the last one the
  // pointer was on and sends neither event. A leave (not the bare flag) also re-arms a hover
  // flyout's button; it clears a status tip, so one that belongs to the widget the pointer is
  // on comes back after it.
  bool left = false;
  for (const auto& widget : stale) {
    if (widget != nullptr && widget->underMouse()) {
      QEvent leave(QEvent::Leave);
      QCoreApplication::sendEvent(widget, &leave);
      left = true;
    }
    if (widget != nullptr) {
      widget->update();
    }
  }
  if (target == nullptr) {
    return;
  }
  if (!target->underMouse()) {
    QEnterEvent enter(QPointF(target->mapFromGlobal(pointer)), QPointF(window->mapFromGlobal(pointer)),
                      QPointF(pointer));
    QCoreApplication::sendEvent(target, &enter);
  } else if (left && !target->statusTip().isEmpty()) {
    QStatusTipEvent tip(target->statusTip());
    QCoreApplication::sendEvent(target, &tip);
  }
  if (target != nullptr) {
    target->update();
  }
}

void ToolPaletteLayout::schedule_scroll_update() {
  if (scroll_update_scheduled_) {
    return;
  }
  scroll_update_scheduled_ = true;
  // Deferred a turn so the toolbar layout and the footer placer have seated everything.
  QTimer::singleShot(0, this, [this] {
    scroll_update_scheduled_ = false;
    update_scroll_state();
  });
}

void ToolPaletteLayout::update_scroll_state() {
  if (palette_ == nullptr) {
    return;
  }
  // The window grew: bring items back from the top while they fit, so a scrolled column
  // never leaves empty space under its last tool.
  const int spacing = palette_->layout() != nullptr ? palette_->layout()->spacing() : 0;
  while (scroll_mode() && scroll_offset_ > 0) {
    int index = 0;
    int needed = 0;
    bool counting_separator = false;
    for (const auto& item : items_) {
      if (item.separator) {
        // The separator right after the item coming back reappears with it.
        if (counting_separator) {
          if (auto* widget = palette_->widgetForAction(item.action); widget != nullptr) {
            needed += widget->sizeHint().height() + spacing;
          }
        }
        continue;
      }
      if (index == scroll_offset_ - 1) {
        if (auto* widget = palette_->widgetForAction(item.action); widget != nullptr) {
          needed += widget->sizeHint().height() + spacing;
        }
        counting_separator = true;
      } else if (counting_separator) {
        break;
      }
      ++index;
    }
    int slack = palette_->height() - palette_->sizeHint().height();
    if (scroll_offset_ == 1) {
      if (auto* arrow = palette_->widgetForAction(scroll_up_item_); arrow != nullptr && scroll_up_item_->isVisible()) {
        slack += arrow->sizeHint().height() + spacing;
      }
      // With every tool back the expand row goes too.
      slack += bottom_reserve_;
    }
    if (needed > slack) {
      break;
    }
    --scroll_offset_;
    apply_scroll();
    hover_sync_pending_ = true;
  }
  update_bottom_reserve();
  place_arrows();
  if (on_footer_room_changed) {
    on_footer_room_changed();
  }
  if (hover_sync_pending_) {
    hover_sync_pending_ = false;
    sync_hover_to_pointer();
  }
}

// The expand row is kept while the collapsed column hides anything: tools scrolled off the
// top or overflowing below (measured without the row, so the row never keeps itself).
void ToolPaletteLayout::update_bottom_reserve() {
  int wanted = 0;
  if (palette_ != nullptr && expand_row_shown() && !expanded() &&
      (scroll_offset_ > 0 || palette_->sizeHint().height() - bottom_reserve_ > palette_->height())) {
    wanted = kExpandRowHeight;
  }
  if (wanted == bottom_reserve_) {
    return;
  }
  bottom_reserve_ = wanted;
  if (on_footer_room_changed) {
    on_footer_room_changed();
  }
  schedule_scroll_update();
}

double ToolPaletteLayout::footer_center_x() const {
  if (palette_ == nullptr || !customization_.two_columns) {
    return -1.0;
  }
  // The span of the first row holding two buttons: the two tool columns.
  for (const auto& item : items_) {
    if (item.row == nullptr || !item.action->isVisible()) {
      continue;
    }
    const auto buttons = item.row->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly);
    if (buttons.size() < 2) {
      continue;
    }
    int left = std::numeric_limits<int>::max();
    int right = std::numeric_limits<int>::min();
    for (const auto* button : buttons) {
      const int x = button->mapTo(palette_.data(), QPoint(0, 0)).x();
      left = std::min(left, x);
      right = std::max(right, x + button->width());
    }
    return (left + right) / 2.0;
  }
  return -1.0;
}

int ToolPaletteLayout::tools_bottom() const {
  if (palette_ == nullptr || !customization_.two_columns || expanded() || scroll_offset_ > 0 ||
      bottom_reserve_ > 0 || (extension_ != nullptr && !extension_->isHidden())) {
    return -1;
  }
  int bottom = -1;
  for (const auto& item : items_) {
    if (item.separator || !item.action->isVisible()) {
      continue;
    }
    if (const auto* widget = palette_->widgetForAction(item.action); widget != nullptr && widget->isVisible()) {
      bottom = std::max(bottom, widget->geometry().bottom() + 1);
    }
  }
  return bottom;
}

void ToolPaletteLayout::place_arrows() {
  if (scroll_down_arrow_ == nullptr || expand_arrow_ == nullptr || palette_ == nullptr) {
    return;
  }
  // Both rows span the palette's width less its 1 px border, on the right or, while the palette
  // sits on the right of the window (GitHub issue 865), on the left.
  const int left = palette_->property(kToolPaletteOnRightProperty).toBool() ? 1 : 0;
  const int width = std::max(1, palette_->width() - 1);
  // The down arrow covers Qt's extension band, so it shows exactly while the collapsed
  // column overflows below.
  if (scroll_arrows_shown() && !expanded() && extension_ != nullptr && !extension_->isHidden()) {
    const auto band = extension_->geometry();
    scroll_down_arrow_->setGeometry(left, band.top(), width, band.height());
    scroll_down_arrow_->show();
    scroll_down_arrow_->raise();
  } else {
    scroll_down_arrow_->hide();
  }
  // The expand row fills the reserved band between the content and the footer.
  const auto* bar_layout = palette_->layout();
  if (bottom_reserve_ > 0 && bar_layout != nullptr) {
    const int top = palette_->height() - bar_layout->contentsMargins().bottom();
    expand_arrow_->setGeometry(left, top, width, bottom_reserve_);
    expand_arrow_->show();
    expand_arrow_->raise();
  } else {
    expand_arrow_->hide();
  }
}

bool ToolPaletteLayout::eventFilter(QObject* watched, QEvent* event) {
  if (watched == extension_) {
    switch (event->type()) {
      case QEvent::Show:
      case QEvent::Hide:
      case QEvent::Move:
      case QEvent::Resize:
        schedule_scroll_update();
        break;
      case QEvent::MouseButtonPress:
      case QEvent::MouseButtonDblClick:
        // Qt's overflow menu would list a blank row for every folded tool (it gets no button):
        // the press opens nothing until there is room for columns again.
        if (overflow_menu_in_use()) {
          event->accept();
          return true;
        }
        break;
      default:
        break;
    }
    return false;
  }
  switch (event->type()) {
    case QEvent::Wheel: {
      if (!scroll_mode()) {
        return false;
      }
      auto* wheel = static_cast<QWheelEvent*>(event);
      scroll_by_wheel(wheel->angleDelta().y());
      wheel->accept();
      return true;
    }
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::LayoutRequest:
      schedule_scroll_update();
      break;
    case QEvent::DynamicPropertyChange:
      // The palette changed sides of the window: the expand row's arrow turns around.
      if (static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == kToolPaletteOnRightProperty) {
        expand_arrow_->update();
      }
      break;
    default:
      break;
  }
  return false;
}

}  // namespace patchy::ui
