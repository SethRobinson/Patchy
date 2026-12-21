#pragma once

// The tool palette's items as the customization lays them out (GitHub issues 213 and 316;
// docs/tool-palette.md, "Customizing the palette"): each cluster's visible slots, one per toolbar item (one column) or two side by side per row widget (two columns),
// with a separator between clusters. Hiding a tool never touches its QAction, so its shortcut
// and its Shift+letter cycle membership are decided here, not by QAction visibility (a hidden
// QAction drops its shortcut). In wheel-scroll mode the leading items of an overflowing
// column scroll off the top, small arrows scroll it, and an expand row of the palette's own
// stands in for the overflow extension (GitHub issue 488); the customization can leave the
// arrows or the expand row off in that mode (GitHub issue 668). A tool group with one tool left, or
// every group when the customization asks for no tool groups, shows its tools on plain buttons
// of their own (GitHub issue 499).

#include "ui/tool_palette_customization.hpp"

#include <QList>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <utility>
#include <vector>

class QAction;
class QMenu;
class QMouseEvent;
class QPaintEvent;
class QToolBar;
class QToolButton;
class QWidgetAction;

namespace patchy::ui {

// The tool hotkey id ("tools.hand") every tool action carries, the id a customization hides.
inline constexpr const char* kToolPaletteToolIdProperty = "toolPaletteToolId";

// One of the full-width arrow rows of a scrolled column: Up and Down mark more tools above or
// below and scroll one item per click; Expand opens the overflow columns.
class ToolPaletteScrollArrow final : public QWidget {
public:
  enum class Direction { Up, Down, Expand };
  ToolPaletteScrollArrow(Direction direction, QWidget* parent);

  [[nodiscard]] QSize sizeHint() const override;
  std::function<void()> on_click;

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

private:
  Direction direction_;
};

class ToolPaletteLayout final : public QObject {
public:
  struct Slot {
    int cluster{0};
    QToolButton* button{nullptr};
    // Flyouts only: the menu, its members in menu order and the Shift+letter cycle command.
    QMenu* menu{nullptr};
    QList<QAction*> members;
    QAction* cycle{nullptr};
    // The slot's own toolbar item (one-column layout), created by add_slot.
    QWidgetAction* item{nullptr};
    // Flyouts only: a plain button per member, in member order, and its toolbar item. They
    // stand in for the group button when it would show one tool, or with no tool groups.
    QList<QToolButton*> member_buttons;
    QList<QWidgetAction*> member_items;
  };

  // `stash` (hidden) keeps the buttons of slots that are not on the palette.
  ToolPaletteLayout(QToolBar* palette, QWidget* stash);

  // Slots in palette order; `cluster` counts from 0 (select, paint, retouch, draw/type, view).
  void add_slot(int cluster, QToolButton* button, QMenu* menu, QList<QAction*> members, QAction* cycle,
                QList<QToolButton*> member_buttons = {});
  // Rebuilds the palette's items, the flyout menus and the buttons' shown tools.
  void apply(const ToolPaletteCustomization& customization);

  [[nodiscard]] const ToolPaletteCustomization& customization() const noexcept { return customization_; }
  [[nodiscard]] const std::vector<Slot>& entries() const noexcept { return slots_; }
  [[nodiscard]] bool tool_hidden(const QAction* tool) const;
  // What Shift+letter walks for a flyout: its visible members, or all of them when the
  // whole flyout is hidden (its tools keep their keys).
  [[nodiscard]] QList<QAction*> cycle_members(const QToolButton* button) const;

  // Wheel scrolling (GitHub issue 316): how many leading items sit above the top.
  [[nodiscard]] int scroll_offset() const noexcept { return scroll_offset_; }
  [[nodiscard]] bool can_scroll_up() const;
  [[nodiscard]] bool can_scroll_down() const;
  // Scrolls by whole items, positive toward the bottom; returns whether anything moved.
  bool scroll_by(int steps);
  // The wheel over the palette: 120 of angle delta per item, a touchpad's small deltas adding
  // up. Returns whether the column moved. The palette's own wheel events come here, and so
  // does a wheel over the palette that an open hover flyout took (GitHub issue 826).
  bool scroll_by_wheel(int angle_delta);
  // The layout of a tool palette, or null.
  [[nodiscard]] static ToolPaletteLayout* of(const QToolBar* palette);
  // The palette's widgets that still count as under the mouse though the pointer is not on
  // them (hidden, or somewhere else): Qt updates the flag only when the pointer moves, so a
  // popup's grab (GitHub issue 799) or a scroll under a resting pointer leaves it behind.
  [[nodiscard]] static std::vector<QWidget*> stale_hover_widgets(const QToolBar& palette, QPoint pointer);
  // Wheel-scroll mode (GitHub issue 488): the height of the expand row kept clear directly
  // above the footer, 0 when nothing is hidden or the columns are open. The footer placer
  // adds it to the bar's bottom margin and is told through on_footer_room_changed.
  [[nodiscard]] int bottom_reserve() const noexcept { return bottom_reserve_; }
  // Scrolls back to the top and opens the overflow columns with every tool.
  void expand();
  // Qt's toolbar layout folds the overflow into a popup menu on the extension button, not
  // columns, while the palette's main window has no room for them (the canvas host squeezed
  // to its minimum beside the panels, or not shown yet). That menu gets no tool button, so
  // the extension and expand() open nothing then (docs/tool-palette-position.md, "Narrow
  // canvas and before the first show").
  [[nodiscard]] bool overflow_menu_in_use() const;
  // Two columns (GitHub issue 499): the x, in palette coordinates, the footer centers on (the
  // middle of the two tool columns), or a negative value in one column.
  [[nodiscard]] double footer_center_x() const;
  // Two columns with every tool showing (nothing overflows, scrolls or expands): the bottom
  // of the last tool row, so the footer sits under the tools; -1 otherwise (it stays at the
  // bottom of the bar).
  [[nodiscard]] int tools_bottom() const;
  // The footer placer re-reads bottom_reserve, footer_center_x and tools_bottom: called after
  // every layout pass and whenever the expand row comes or goes.
  std::function<void()> on_footer_room_changed;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  struct Item {
    QAction* action{nullptr};
    bool separator{false};
    // A two-column row: its buttons go back to the stash before it is deleted.
    QWidget* row{nullptr};
  };

  [[nodiscard]] QList<QAction*> visible_members(const Slot& slot) const;
  // The buttons a visible slot puts on the palette, each with its one-column toolbar item.
  [[nodiscard]] std::vector<std::pair<QToolButton*, QWidgetAction*>> shown_buttons(const Slot& slot) const;
  void refresh_flyout(const Slot& slot);
  void prepare_button(QToolButton* button);
  void clear_items();
  void build_items();
  void apply_scroll();
  void schedule_scroll_update();
  void update_scroll_state();
  // After a scroll moved the buttons under a pointer that rests (a comment on GitHub issue
  // 799): the button that had the hover box loses it and the one now under the pointer gets
  // it, as if the pointer had just arrived there.
  void sync_hover_to_pointer();
  void update_bottom_reserve();
  void place_arrows();
  [[nodiscard]] bool expanded() const;
  [[nodiscard]] bool scroll_mode() const;
  // Wheel-scroll mode with the scroll arrows or the expand row shown (GitHub issue 668).
  [[nodiscard]] bool scroll_arrows_shown() const;
  [[nodiscard]] bool expand_row_shown() const;
  // Wheel-scroll mode without scroll arrows, collapsed: Qt keeps no band for its extension
  // (kToolBarExtensionHiddenProperty), so the tools get the room.
  void update_extension_band();
  [[nodiscard]] int scrollable_count() const;

  QPointer<QToolBar> palette_;
  QPointer<QWidget> stash_;
  QPointer<QToolButton> extension_;
  QAction* scroll_up_item_{nullptr};
  ToolPaletteScrollArrow* scroll_down_arrow_{nullptr};
  ToolPaletteScrollArrow* expand_arrow_{nullptr};
  std::vector<Slot> slots_;
  std::vector<Item> items_;
  ToolPaletteCustomization customization_;
  int scroll_offset_{0};
  int wheel_remainder_{0};
  int bottom_reserve_{0};
  bool scroll_update_scheduled_{false};
  // A scroll moved the buttons: the hover state follows once the bar is laid out again.
  bool hover_sync_pending_{false};
};

}  // namespace patchy::ui
