// MainWindow's right-hand panels, split out of main_window.cpp: create_docks builds
// the Layers, Channels, Paths, History, Properties, Info, Color and Palette panels
// and hands them to the PanelColumn (panel_column.hpp) beside the document tabs; the
// column's width (content-fit, picked, snapped), its screen fit, the Window menu
// panel entries, the panel header menu, the saved panel layout and Reset Panels live
// here too. docs/right-docks.md owns the rules.

#include "core/vector_live_shapes.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "ui/document_path_label.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/channel_panel.hpp"
#include "ui/click_modifier_recorder.hpp"
#include "core/document_channel.hpp"
#include "core/document_path.hpp"
#include "ui/main_window.hpp"
#include <QClipboard>
#include <QScrollBar>
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "ui/command_search.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/modifier_names.hpp"
#include "ui/paths_panel.hpp"

#include "core/layer_metadata.hpp"
#include "core/smart_object.hpp"
#include "core/vector_shape.hpp"
#include "core/layer_tree.hpp"
#include "core/palette_presets.hpp"
#include "ui/action_icons.hpp"
#include "ui/app_settings.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/brush_dynamics_popup.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/hotkey_registry.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/document_float_window.hpp"
#include "ui/color_dock_panel.hpp"
#include "ui/color_panel.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/layer_menu_icons.hpp"
#include "ui/localization.hpp"
#include "ui/measurement_units.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/palette_panel.hpp"
#include "ui/panel_column.hpp"
#include "ui/scanner_import.hpp"
#include "ui/tile_preview_window.hpp"
#include "ui/unit_spin_box.hpp"
#include "ui/warp_text_dialog.hpp"
#include "ui/update_checker.hpp"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCollator>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QWidgetAction>
#include <QKeySequence>
#include <QLabel>
#include <QLatin1String>
#include <QLayout>
#include <QLayoutItem>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMainWindow>
#include <QMargins>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QMimeData>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QPushButton>
#include <QRect>
#include <QResizeEvent>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSpinBox>
#include <QSplitter>
#include <QString>
#include <QStringList>
#include <QStringLiteral>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <qlatin1stringview.h>
#include <utility>
#include <vector>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

namespace {

// The narrowest the column's content-fit width (right_dock_minimum_width_)
// is ever measured at. The user can drag the column narrower, down to
// kRightDockFloorWidth; the panels then scroll horizontally (GitHub issue 96).
constexpr int kRightDockMinimumWidth = 280;
// Hard floor of a user- or script-set column width (the
// patchy.ui.setSidePanelWidth clamp uses the same value).
constexpr int kRightDockFloorWidth = 120;
// A handle drag that ends within this many pixels of the content-fit width
// lands exactly on it, the width with no dead strip and no sideways scroll.
constexpr int kRightDockSnapDistance = 10;
// The layer list's narrowest width: a top-level row with a mask, its link and
// two badges (251 px offscreen) stays whole, badges included. Wider than every
// wrapped row, it sets the Layers panel's compact width (GitHub issue 199).
constexpr int kLayerListMinimumWidth = 256;
// The name filter's narrowest width beside the Lock buttons; below it the
// filter takes a line of its own.
constexpr int kLayerNameFilterMinimumWidth = 90;
// Width the column chrome adds around the Layers panel before it is measured: a
// column at width W gives the panel W minus this.
constexpr int kRightDockChromeWidth = 18;
// Floors are deliberately low: an expanded section's minimum feeds the window's
// minimum height, so tall floors force the whole window to grow. An expand asks
// for the preferred height from its neighbors instead (PanelColumn).
constexpr int kHistoryDockExpandedMinimumHeight = 90;
constexpr int kHistoryDockPreferredHeight = 190;
// Properties opens at this height and has no cap: its divider drags it as tall as the
// column allows (local issue 025).
constexpr int kPropertiesDockPreferredHeight = 230;
constexpr int kPaletteDockPreferredHeight = 320;
// The Color panel stays compact: a short field reads fine and leaves the height to Layers.
// This is the Hue Cube view's height; anything else the panel shows asks for its own
// (ColorDockPanel::fitted_height, maximum_section_height).
constexpr int kColorDockPreferredHeight = 170;
// How low a short screen may take the Color panel's section: the tallest minimum of its quick
// layouts (CMYK Sliders with the 32-bit controls). A larger combination then scrolls.
constexpr int kColorDockScrollingFloor = 240;
// What the Color panel shows. The view (ColorDockPanel::view_token; GitHub issue 404) is the
// last quick layout; the others are its parts (GitHub issues 870 and 872) and decide where
// they are set. None is ever renamed.
constexpr char kColorPanelViewKey[] = "colorPanel/view";
constexpr char kColorPanelSlidersKey[] = "colorPanel/sliders";
constexpr char kColorPanelOrientationKey[] = "colorPanel/sliderOrientation";
constexpr char kColorPanelControlKey[] = "colorPanel/control";
constexpr char kColorPanelCubePositionKey[] = "colorPanel/cubePosition";
constexpr char kColorPanelWheelPositionKey[] = "colorPanel/wheelPosition";
constexpr char kColorPanelFieldsKey[] = "colorPanel/fields";
constexpr char kColorPanelSwatchesKey[] = "colorPanel/swatches";
// Their values, in the enums' order.
constexpr std::array<const char*, kColorPanelSetCount> kColorPanelSetTokens = {"rgb", "hsb", "cmyk"};
constexpr std::array<const char*, 2> kColorPanelOrientationTokens = {"horizontal", "vertical"};
constexpr std::array<const char*, 3> kColorPanelControlTokens = {"none", "cube", "wheel"};
constexpr std::array<const char*, 3> kColorPanelPositionTokens = {"above", "below", "beside"};

template <typename Enum, std::size_t Count>
void read_color_panel_choice(const QSettings& settings, const char* key, const std::array<const char*, Count>& tokens,
                             Enum& choice) {
  const auto value = settings.value(QString::fromLatin1(key)).toString();
  for (std::size_t index = 0; index < tokens.size(); ++index) {
    if (value == QLatin1String(tokens[index])) {
      choice = static_cast<Enum>(index);
    }
  }
}

void read_color_panel_switch(const QSettings& settings, const char* key, bool& on) {
  const auto value = settings.value(QString::fromLatin1(key)).toString();
  if (value == QLatin1String("true") || value == QLatin1String("false")) {
    on = value == QLatin1String("true");
  }
}

// The saved parts; a key that is missing or holds an unknown value leaves its part as the saved
// view has it, and the view an unknown one opens is the Hue Cube.
ColorPanelParts read_color_panel_parts(const QSettings& settings) {
  const auto view =
      ColorDockPanel::view_from_token(settings.value(QString::fromLatin1(kColorPanelViewKey)).toString());
  const auto saved_view = ColorDockPanel::parts_of_view(view.value_or(ColorDockPanel::View::HueCube));
  auto parts = saved_view;
  if (settings.contains(QString::fromLatin1(kColorPanelSlidersKey))) {
    const auto text = settings.value(QString::fromLatin1(kColorPanelSlidersKey)).toString();
    const auto saved = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    std::array<bool, kColorPanelSetCount> sliders{};
    bool known = true;
    for (const auto& name : saved) {
      const auto found = std::find_if(kColorPanelSetTokens.begin(), kColorPanelSetTokens.end(),
                                      [&name](const char* token) { return name == QLatin1String(token); });
      if (found == kColorPanelSetTokens.end()) {
        known = false;
        break;
      }
      sliders[static_cast<std::size_t>(found - kColorPanelSetTokens.begin())] = true;
    }
    if (known) {
      parts.sliders = sliders;
    }
  }
  read_color_panel_choice(settings, kColorPanelOrientationKey, kColorPanelOrientationTokens, parts.orientation);
  read_color_panel_choice(settings, kColorPanelControlKey, kColorPanelControlTokens, parts.control);
  read_color_panel_choice(settings, kColorPanelCubePositionKey, kColorPanelPositionTokens, parts.cube_position);
  read_color_panel_choice(settings, kColorPanelWheelPositionKey, kColorPanelPositionTokens, parts.wheel_position);
  read_color_panel_switch(settings, kColorPanelFieldsKey, parts.fields);
  read_color_panel_switch(settings, kColorPanelSwatchesKey, parts.swatches);
  return parts.count() > 0 ? parts : saved_view;
}

void write_color_panel_parts(QSettings& settings, const ColorPanelParts& parts) {
  // An earlier Patchy opens on the last quick layout.
  if (const auto view = ColorDockPanel::view_of_parts(parts)) {
    settings.setValue(QString::fromLatin1(kColorPanelViewKey), ColorDockPanel::view_token(*view));
  }
  QStringList sliders;
  for (std::size_t set = 0; set < parts.sliders.size(); ++set) {
    if (parts.sliders[set]) {
      sliders << QString::fromLatin1(kColorPanelSetTokens[set]);
    }
  }
  const auto write = [&settings](const char* key, const char* value) {
    settings.setValue(QString::fromLatin1(key), QString::fromLatin1(value));
  };
  settings.setValue(QString::fromLatin1(kColorPanelSlidersKey), sliders.join(QLatin1Char(',')));
  write(kColorPanelOrientationKey, kColorPanelOrientationTokens[static_cast<std::size_t>(parts.orientation)]);
  write(kColorPanelControlKey, kColorPanelControlTokens[static_cast<std::size_t>(parts.control)]);
  write(kColorPanelCubePositionKey, kColorPanelPositionTokens[static_cast<std::size_t>(parts.cube_position)]);
  write(kColorPanelWheelPositionKey, kColorPanelPositionTokens[static_cast<std::size_t>(parts.wheel_position)]);
  write(kColorPanelFieldsKey, parts.fields ? "true" : "false");
  write(kColorPanelSwatchesKey, parts.swatches ? "true" : "false");
}

// The Layers panel rows that wrap instead of clipping (GitHub issues 96 and 199).
// Each reports two widths: minimumSize() is the narrowest width it fits whole,
// which sets the column's compact width, and comfortable_width() the width the
// column opens at (the old minimum, so the panel opens exactly as before). The
// minimum height follows the line count of the last laid-out width.
class WrappingPanelRowLayout : public QLayout {
public:
  [[nodiscard]] virtual int comfortable_width() const = 0;

  ~WrappingPanelRowLayout() override {
    while (auto* item = WrappingPanelRowLayout::takeAt(0)) {
      delete item;
    }
  }

  void addItem(QLayoutItem* item) override { items_.push_back(item); }
  void add_layout(QLayout* layout) {
    addChildLayout(layout);
    addItem(layout);
  }
  [[nodiscard]] int count() const override { return static_cast<int>(items_.size()); }
  [[nodiscard]] QLayoutItem* itemAt(int index) const override {
    return index >= 0 && index < count() ? items_[static_cast<std::size_t>(index)] : nullptr;
  }
  QLayoutItem* takeAt(int index) override {
    if (index < 0 || index >= count()) {
      return nullptr;
    }
    auto* item = items_[static_cast<std::size_t>(index)];
    items_.erase(items_.begin() + index);
    return item;
  }
  [[nodiscard]] Qt::Orientations expandingDirections() const override { return {}; }
  [[nodiscard]] bool hasHeightForWidth() const override { return true; }

protected:
  WrappingPanelRowLayout() { setContentsMargins(0, 0, 0, 0); }

  [[nodiscard]] QLayoutItem* item(int index) const { return items_[static_cast<std::size_t>(index)]; }
  [[nodiscard]] std::vector<int> visible_items() const {
    std::vector<int> visible;
    for (int index = 0; index < count(); ++index) {
      if (!item(index)->isEmpty()) {
        visible.push_back(index);
      }
    }
    return visible;
  }
  [[nodiscard]] int horizontal_margins() const {
    const auto margins = contentsMargins();
    return margins.left() + margins.right();
  }
  [[nodiscard]] int vertical_margins() const {
    const auto margins = contentsMargins();
    return margins.top() + margins.bottom();
  }
  // Called from setGeometry with the line count it just laid out. A change moves
  // the minimum height, so the enclosing layout is re-requested once this pass is
  // over; the next pass is stable because the wrap depends on the width alone.
  void note_line_count(int lines) {
    if (lines != laid_out_lines_) {
      laid_out_lines_ = lines;
      QTimer::singleShot(0, this, [this] { invalidate(); });
    }
  }
  [[nodiscard]] int laid_out_lines() const { return laid_out_lines_; }

private:
  std::vector<QLayoutItem*> items_;
  int laid_out_lines_{1};
};

// The blend/opacity row and the lock/filter row. Items keep their natural
// widths, packed left. While the row does not fit one line, the first item
// takes a line of its own (the blend combo; the Lock buttons) and the rest pack
// greedily onto the lines below, so its narrowest width is its widest item. A
// stretch item (the name filter) takes the rest of its line and counts as
// stretch_minimum wide when the row decides what fits. A shrink widget (the
// blend combo, GitHub issue 693) narrows down to its minimum width first, so
// the row wraps only once even that does not fit one line. Grow widgets (Opacity
// and Fill, the issue 680 follow-up) count at their minimum width and share
// their line's spare width equally, so a line holding one ends at the row's
// right edge, the edge the name filter row and the layer list reach. Grow
// widgets with a droppable prefix (set_toolbar_spinbox_prefix) give it up, all
// together, when that keeps the row on one line the shrink widget alone could
// not hold (GitHub issue 693 follow-up); a row that wraps anyway keeps them.
// Whether they are dropped follows from the row's width alone, measured from
// the font for both states, and changes none of the sizes the row reports, so
// the choice cannot feed back into the width it was made from.
class WrappingControlRowLayout final : public WrappingPanelRowLayout {
public:
  explicit WrappingControlRowLayout(int spacing) { setSpacing(spacing); }

  void set_stretch_widget(QWidget* widget, int minimum_width) {
    stretch_widget_ = widget;
    stretch_minimum_ = minimum_width;
  }
  // A child layout that takes the line's leftover width as one item: `widget` inside it
  // stretches (at least `minimum_width`) and the rest of the layout keeps its natural width
  // on the same line, so they wrap together (the name filter and its buttons, issue 671).
  void set_stretch_layout(QLayout* layout, QWidget* widget, int minimum_width) {
    stretch_layout_ = layout;
    set_stretch_widget(widget, minimum_width);
  }
  // `widget` gives up width, down to its minimum size, to keep the row on one line.
  void set_shrink_widget(QWidget* widget) { shrink_widget_ = widget; }
  // `widget` lays out at least at its minimum width and takes an equal share of its
  // line's spare width with the other grow widgets there.
  void add_grow_widget(QWidget* widget) { grow_widgets_.push_back(widget); }

  [[nodiscard]] int heightForWidth(int width) const override {
    return lines_height(line_starts(width - horizontal_margins())) + vertical_margins();
  }
  [[nodiscard]] QSize minimumSize() const override {
    int width = 0;
    for (const auto index : visible_items()) {
      width = std::max(width, item_width(index));
    }
    return {width + horizontal_margins(), laid_out_height() + vertical_margins()};
  }
  [[nodiscard]] QSize sizeHint() const override {
    const auto visible = visible_items();
    return {run_width(visible, 0, visible.size()) + horizontal_margins(),
            line_height(visible, 0, visible.size()) + vertical_margins()};
  }
  // The first item over the rest on one line: the blend row's wrapped width
  // (GitHub issue 96), so long translated prefixes still wrap at the opening
  // width rather than widen the column.
  [[nodiscard]] int comfortable_width() const override {
    const auto visible = visible_items();
    if (visible.empty()) {
      return horizontal_margins();
    }
    return std::max(item_width(visible.front()), run_width(visible, 1, visible.size())) + horizontal_margins();
  }

  void setGeometry(const QRect& rect) override {
    QLayout::setGeometry(rect);
    const auto area = contentsRect();
    const auto visible = visible_items();
    // A row laid out while hidden (the Home Screen hides the panel column from the window's
    // first show) keeps its prefixes: what it shows is decided once it is seen, so a hidden
    // panel reads the same whether it was built in a language or switched to it.
    const auto* owner = parentWidget();
    const auto prefixes = owner == nullptr || owner->isVisible() ? prefixes_at(area.width()) : Prefixes::Shown;
    // Before any geometry: a dropped prefix lowers the widget's own minimum width.
    apply_prefixes(prefixes);
    const auto starts = line_starts(area.width());
    // One line the natural widths overflow: the shrink widget gives up the difference.
    const auto squeeze =
        starts.size() == 1
            ? std::clamp(run_width(visible, 0, visible.size(), prefixes) - area.width(), 0, shrink_room(visible))
            : 0;
    auto y = area.y();
    for (std::size_t line = 0; line < starts.size(); ++line) {
      const auto first = starts[line];
      const auto last = line + 1 < starts.size() ? starts[line + 1] : visible.size();
      const auto height = line_height(visible, first, last);
      // The line's width left over after its items at their natural widths goes to its
      // grow widgets, unless a stretch item takes it.
      int used = static_cast<int>(last - first - 1) * spacing();
      int growers = 0;
      bool stretches = false;
      for (auto position = first; position < last; ++position) {
        auto* line_item = item(visible[position]);
        used += item_width(visible[position], prefixes) - (is_shrink(line_item) ? squeeze : 0);
        growers += is_grow(line_item) ? 1 : 0;
        stretches = stretches || is_stretch(line_item);
      }
      const auto spare = growers > 0 && !stretches ? std::max(0, area.width() - used) : 0;
      int grown = 0;
      auto x = area.x();
      for (auto position = first; position < last; ++position) {
        auto* line_item = item(visible[position]);
        const auto hint = line_item->sizeHint();
        const auto remaining = std::max(0, area.right() + 1 - x);
        auto natural = item_width(visible[position], prefixes) - (is_shrink(line_item) ? squeeze : 0);
        if (is_grow(line_item)) {
          // Equal shares; the last grow widget takes the rounding remainder.
          ++grown;
          natural += spare / growers + (grown == growers ? spare % growers : 0);
        }
        const auto width = is_stretch(line_item) ? remaining : std::min(natural, remaining);
        line_item->setGeometry(QRect(x, y + (height - hint.height()) / 2, width, hint.height()));
        x += width + spacing();
      }
      y += height + spacing();
    }
    note_line_count(static_cast<int>(std::max<std::size_t>(1, starts.size())));
  }

private:
  // Whether the grow widgets show their prefixes. Every size the row reports is measured
  // with them shown; Dropped only ever applies to a row laid out on one line.
  enum class Prefixes { Shown, Dropped };

  [[nodiscard]] bool is_stretch(QLayoutItem* candidate) const {
    return (stretch_widget_ != nullptr && candidate->widget() == stretch_widget_) ||
           (stretch_layout_ != nullptr && candidate->layout() == stretch_layout_);
  }
  [[nodiscard]] bool is_shrink(QLayoutItem* candidate) const {
    return shrink_widget_ != nullptr && candidate->widget() == shrink_widget_;
  }
  [[nodiscard]] bool is_grow(QLayoutItem* candidate) const {
    return candidate->widget() != nullptr &&
           std::find(grow_widgets_.begin(), grow_widgets_.end(), candidate->widget()) != grow_widgets_.end();
  }
  // How much narrower than their natural widths the visible items can get on one line.
  [[nodiscard]] int shrink_room(const std::vector<int>& visible) const {
    for (const auto index : visible) {
      if (is_shrink(item(index))) {
        return std::max(0, item_width(index) - item(index)->minimumSize().width());
      }
    }
    return 0;
  }
  // A grow widget's narrowest width, with its prefix or without. Measured from the font for
  // either state, whichever the widget shows right now.
  [[nodiscard]] static int grow_width(const QWidget* widget, Prefixes prefixes) {
    if (const auto* spin = qobject_cast<const QSpinBox*>(widget); spin != nullptr) {
      return toolbar_spinbox_width_with_prefix(spin, prefixes == Prefixes::Shown);
    }
    return widget->minimumWidth();
  }
  // The prefixes drop only where that turns a wrapped row into one line: the row with them
  // does not fit even with the shrink widget at its narrowest, the row without them does.
  [[nodiscard]] Prefixes prefixes_at(int width) const {
    const auto visible = visible_items();
    if (visible.empty()) {
      return Prefixes::Shown;
    }
    const auto room = width + shrink_room(visible);
    return run_width(visible, 0, visible.size()) > room &&
                   run_width(visible, 0, visible.size(), Prefixes::Dropped) <= room
               ? Prefixes::Dropped
               : Prefixes::Shown;
  }
  // Every grow widget follows, hidden ones too, so no two ever disagree.
  void apply_prefixes(Prefixes prefixes) const {
    for (auto* widget : grow_widgets_) {
      if (auto* spin = qobject_cast<QSpinBox*>(widget); spin != nullptr) {
        set_toolbar_spinbox_prefix_dropped(spin, prefixes == Prefixes::Dropped);
      }
    }
  }
  [[nodiscard]] int item_width(int index, Prefixes prefixes = Prefixes::Shown) const {
    auto* candidate = item(index);
    if (stretch_layout_ != nullptr && candidate->layout() == stretch_layout_) {
      // The stretching widget at its minimum, the rest at their natural widths.
      int width = 0;
      int shown = 0;
      for (int child = 0; child < stretch_layout_->count(); ++child) {
        auto* part = stretch_layout_->itemAt(child);
        if (part == nullptr || part->isEmpty()) {
          continue;
        }
        width += part->widget() == stretch_widget_
                     ? std::max(stretch_minimum_, stretch_widget_->minimumSize().width())
                     : part->sizeHint().width();
        ++shown;
      }
      return width + std::max(0, shown - 1) * stretch_layout_->spacing();
    }
    if (is_grow(candidate)) {
      return grow_width(candidate->widget(), prefixes);
    }
    return is_stretch(candidate) ? std::max(stretch_minimum_, candidate->minimumSize().width())
                                 : candidate->sizeHint().width();
  }
  // Natural width of the visible items [first, last) on one line.
  [[nodiscard]] int run_width(const std::vector<int>& visible, std::size_t first, std::size_t last,
                              Prefixes prefixes = Prefixes::Shown) const {
    int width = 0;
    for (auto position = first; position < last; ++position) {
      width += item_width(visible[position], prefixes);
    }
    return width + static_cast<int>(last > first ? last - first - 1 : 0) * spacing();
  }
  [[nodiscard]] int line_height(const std::vector<int>& visible, std::size_t first, std::size_t last) const {
    int height = 0;
    for (auto position = first; position < last; ++position) {
      height = std::max(height, item(visible[position])->sizeHint().height());
    }
    return height;
  }
  // Positions in visible_items() where each line starts at this content width.
  [[nodiscard]] std::vector<std::size_t> line_starts(int width) const {
    const auto visible = visible_items();
    if (visible.empty()) {
      return {};
    }
    if (run_width(visible, 0, visible.size(), prefixes_at(width)) - shrink_room(visible) <= width) {
      return {0};
    }
    std::vector<std::size_t> starts{0};
    int used = 0;
    for (std::size_t position = 1; position < visible.size(); ++position) {
      const auto extent = item_width(visible[position]);
      if (position == 1 || used + spacing() + extent > width) {
        starts.push_back(position);
        used = extent;
      } else {
        used += spacing() + extent;
      }
    }
    return starts;
  }
  [[nodiscard]] int lines_height(const std::vector<std::size_t>& starts) const {
    const auto visible = visible_items();
    int height = 0;
    for (std::size_t line = 0; line < starts.size(); ++line) {
      const auto last = line + 1 < starts.size() ? starts[line + 1] : visible.size();
      height += line_height(visible, starts[line], last);
    }
    return height + static_cast<int>(starts.empty() ? 0 : starts.size() - 1) * spacing();
  }
  // The height at the line count last laid out: the first line, then each
  // wrapped line at the tallest item after the first.
  [[nodiscard]] int laid_out_height() const {
    const auto visible = visible_items();
    if (visible.empty()) {
      return 0;
    }
    const auto lines = laid_out_lines();
    if (lines <= 1) {
      return line_height(visible, 0, visible.size());
    }
    return line_height(visible, 0, 1) + (lines - 1) * (line_height(visible, 1, visible.size()) + spacing());
  }

  QWidget* stretch_widget_{nullptr};
  QLayout* stretch_layout_{nullptr};
  QWidget* shrink_widget_{nullptr};
  std::vector<QWidget*> grow_widgets_;
  int stretch_minimum_{0};
};

// The Layers panel footer (GitHub issues 199 and 213). The buttons sit at their
// maximum width in one row while it fits, the width the column opens at.
// Narrower, they share the row evenly down to their minimum width (both set by
// MainWindow::apply_layer_footer_icon_size), then wrap one button at a time:
// each row holds as many minimum-width buttons as fit, the rest flow onto the
// rows below in the same columns. One button per row is the narrowest, so the
// footer never holds the column wider and never clips a button.
class WrappingButtonRowLayout final : public WrappingPanelRowLayout {
public:
  WrappingButtonRowLayout(int natural_spacing, int compact_spacing)
      : natural_spacing_(natural_spacing), compact_spacing_(compact_spacing) {
    setSpacing(natural_spacing);
  }

  [[nodiscard]] int heightForWidth(int width) const override {
    return rows_height(arrange(width - horizontal_margins()).rows) + vertical_margins();
  }
  [[nodiscard]] QSize minimumSize() const override {
    // One column bounds the narrowest width; the other panel rows are wider anyway.
    return {compact_width() + horizontal_margins(), rows_height(laid_out_lines()) + vertical_margins()};
  }
  [[nodiscard]] QSize sizeHint() const override { return {comfortable_width(), rows_height(1) + vertical_margins()}; }
  [[nodiscard]] int comfortable_width() const override {
    const auto buttons = static_cast<int>(visible_items().size());
    return buttons * natural_width() + std::max(0, buttons - 1) * natural_spacing_ + horizontal_margins();
  }

  void setGeometry(const QRect& rect) override {
    QLayout::setGeometry(rect);
    const auto area = contentsRect();
    const auto visible = visible_items();
    const auto arrangement = arrange(area.width());
    const auto height = button_height();
    for (std::size_t position = 0; position < visible.size(); ++position) {
      const auto column = static_cast<int>(position) % arrangement.columns;
      const auto row = static_cast<int>(position) / arrangement.columns;
      item(visible[position])
          ->setGeometry(QRect(area.x() + column * (arrangement.button_width + arrangement.spacing),
                              area.y() + row * (height + natural_spacing_), arrangement.button_width, height));
    }
    note_line_count(std::max(1, arrangement.rows));
  }

private:
  struct Arrangement {
    int columns{1};
    int rows{0};
    int button_width{0};
    int spacing{0};
  };

  [[nodiscard]] int button_height() const {
    int height = 0;
    for (const auto index : visible_items()) {
      height = std::max(height, item(index)->sizeHint().height());
    }
    return height;
  }
  // The narrowest maximum and the widest minimum width among the buttons.
  [[nodiscard]] int natural_width() const {
    int width = 0;
    for (const auto index : visible_items()) {
      const auto extent = item(index)->maximumSize().width();
      width = width == 0 ? extent : std::min(width, extent);
    }
    return std::max(width, compact_width());
  }
  [[nodiscard]] int compact_width() const {
    int width = 0;
    for (const auto index : visible_items()) {
      width = std::max(width, item(index)->minimumSize().width());
    }
    return width;
  }
  [[nodiscard]] int rows_height(int rows) const {
    return rows * button_height() + std::max(0, rows - 1) * natural_spacing_;
  }
  [[nodiscard]] Arrangement arrange(int width) const {
    const auto buttons = static_cast<int>(visible_items().size());
    if (buttons == 0) {
      return {};
    }
    const auto natural = natural_width();
    const auto compact = compact_width();
    if (buttons * natural + (buttons - 1) * natural_spacing_ <= width) {
      return {buttons, 1, natural, natural_spacing_};
    }
    // As many minimum-width buttons as fit on a row, at least one (the panel
    // scrolls sideways below that). While all of them fit they share the row.
    const auto columns = std::clamp((width + compact_spacing_) / (compact + compact_spacing_), 1, buttons);
    if (columns == buttons) {
      const auto shared = (width - (buttons - 1) * compact_spacing_) / buttons;
      return {buttons, 1, std::clamp(shared, compact, natural), compact_spacing_};
    }
    return {columns, (buttons + columns - 1) / columns, compact, compact_spacing_};
  }

  int natural_spacing_;
  int compact_spacing_;
};

}  // namespace

MainWindow::PropertiesSizePanel MainWindow::build_properties_size_panel(QWidget* parent,
                                                                        const PropertiesSizePanelSpec& spec) {
  PropertiesSizePanel built;
  built.panel = new QWidget(parent);
  built.panel->setObjectName(QLatin1String(spec.panel_name));
  built.panel->hide();
  auto* rows = new QVBoxLayout(built.panel);
  rows->setContentsMargins(0, 2, 0, 2);
  rows->setSpacing(4);
  auto* size_row = new QHBoxLayout();
  size_row->setContentsMargins(0, 0, 0, 0);
  size_row->setSpacing(4);
  auto* position_row = new QHBoxLayout();
  position_row->setContentsMargins(0, 0, 0, 0);
  position_row->setSpacing(4);
  rows->addLayout(size_row);
  rows->addLayout(position_row);
  const auto add_label = [&built](QHBoxLayout* row, const char* source) {
    auto* label = new QLabel(built.panel);
    bind_widget_text(label, source);
    row->addWidget(label);
  };
  const auto make_spin = [&built](QHBoxLayout* row, const char* name, const char* tooltip) {
    auto* spin = new UnitSpinBox(SpinUnit::Pixels, built.panel);
    spin->setObjectName(QLatin1String(name));
    spin->setRange(0.1, 60000.0);
    spin->setDecimals(1);
    spin->setSingleStep(1.0);
    spin->setKeyboardTracking(false);
    spin->setEnabled(false);
    bind_tooltip(spin, tooltip);
    configure_dialog_spinbox(spin, 96);
    spin->setFixedWidth(96);
    row->addWidget(spin);
    return spin;
  };
  add_label(size_row, QT_TR_NOOP("W:"));
  built.width = make_spin(size_row, spec.width_name, spec.width_tooltip);
  built.link = new QPushButton(built.panel);
  built.link->setObjectName(QLatin1String(spec.link_name));
  built.link->setCheckable(true);
  built.link->setIcon(simple_icon(QStringLiteral("link")));
  built.link->setFixedWidth(28);
  bind_tooltip(built.link, spec.link_tooltip);
  built.link->setEnabled(false);
  size_row->addWidget(built.link);
  add_label(size_row, QT_TR_NOOP("H:"));
  built.height = make_spin(size_row, spec.height_name, spec.height_tooltip);
  size_row->addStretch(1);
  add_label(position_row, QT_TR_NOOP("X:"));
  built.x = make_spin(position_row, spec.x_name, spec.x_tooltip);
  position_row->addSpacing(28 + 4);  // under the link button
  add_label(position_row, QT_TR_NOOP("Y:"));
  built.y = make_spin(position_row, spec.y_name, spec.y_tooltip);
  position_row->addStretch(1);
  for (auto* spin : {built.x, built.y}) {
    spin->setRange(-60000.0, 60000.0);
  }
  install_scrub_labels_in(built.panel);  // drag "W:" / "H:" to scrub (issue 46)
  // Photoshop's Properties panel shows W/H and X/Y in the ruler unit.
  built.width->set_context_provider(document_unit_context_provider(true));
  built.height->set_context_provider(document_unit_context_provider(false));
  built.x->set_context_provider(document_unit_context_provider(true));
  built.y->set_context_provider(document_unit_context_provider(false));
  for (auto* spin : {built.width, built.height, built.x, built.y}) {
    register_ruler_unit_field(spin);
  }
  return built;
}

void MainWindow::apply_right_column_width(int width) {
  right_dock_pinned_width_ = width;
  if (workspace_splitter_ == nullptr || panel_column_ == nullptr) {
    return;
  }
  // The splitter keeps the column at this width when the window resizes (the
  // column's stretch factor is 0), so one call holds it.
  const auto total = workspace_splitter_->width() > 0 ? workspace_splitter_->width() : this->width();
  const auto rest = std::max(0, total - workspace_splitter_->handleWidth() - width);
  workspace_splitter_->setSizes({rest, width});
}

void MainWindow::set_right_dock_stack_width(int width) {
  // Re-measure lazily: styling and retranslation both change the layers
  // panel's minimum after the column is built.
  right_dock_width_follows_minimum_ = false;
  update_right_dock_minimum_width();
  // Any width the user or a script picks is kept, narrower than the content
  // included (the panels scroll horizontally then).
  const auto max_width = std::max(kRightDockFloorWidth, this->width() - 260);
  apply_right_column_width(std::clamp(width, kRightDockFloorWidth, max_width));
}

void MainWindow::handle_right_column_moved() {
  if (panel_column_ == nullptr) {
    return;
  }
  // Measured with following off, so the measurement cannot pin the column back
  // to the content-fit width under the user's drag.
  right_dock_width_follows_minimum_ = false;
  update_right_dock_minimum_width();
  const auto width = panel_column_->width();
  right_dock_pinned_width_ = width;
  // Near the content-fit width the drag snaps to it, and the column follows that
  // width again (language switch, restyle) as it did before any drag.
  if (right_dock_minimum_width_ > 0 && std::abs(width - right_dock_minimum_width_) <= kRightDockSnapDistance) {
    right_dock_width_follows_minimum_ = true;
    if (width != right_dock_minimum_width_) {
      apply_right_column_width(right_dock_minimum_width_);
    }
  }
}

void MainWindow::fit_right_dock_floors_to_screen() {
  const int budget = available_window_height();
  if (budget <= 0 || layout() == nullptr || panel_column_ == nullptr) {
    return;
  }
  refresh_layers_panel_floor();
  panel_column_->refresh_floors();
  // The workspace splitter does not pass the column's size changes on to the window's
  // layout by itself; without this the minimum read below (and the activation at the
  // end) would use a stale column size.
  const auto overflow = [this, budget] {
    panel_column_->updateGeometry();
    workspace_splitter_->updateGeometry();
    layout()->invalidate();
    return minimumSizeHint().height() - budget;
  };
  if (const auto over = overflow(); over > 0) {
    panel_column_->lower_floors(over);
  }
  // The Layers panel's own floors (the panel's 240 px, the list's 120 px) sit under
  // its section's; a couple of rows still show on the shortest screens.
  const auto lower_explicit_floor = [this](QWidget* widget, int by, int hard_floor) {
    if (widget == nullptr || widget->minimumHeight() <= 0 || by <= 0) {
      return;
    }
    const int layout_floor = widget->layout() != nullptr ? widget->layout()->minimumSize().height() : 0;
    widget->setMinimumHeight(std::max({hard_floor, layout_floor, widget->minimumHeight() - by}));
    // Every layout up to the column caches its children's minimums (the overflow area's
    // only on a posted event), and the section floors below read them now.
    for (auto* level = widget; level != nullptr && level != panel_column_; level = level->parentWidget()) {
      level->updateGeometry();
    }
  };
  if (const auto over = overflow(); over > 0) {
    lower_explicit_floor(findChild<QWidget*>(QStringLiteral("layerList")), over, 48);
  }
  if (const auto over = overflow(); over > 0) {
    layers_panel_floor_ = std::max(0, layers_panel_floor_ - over);
    refresh_layers_panel_floor();
  }
  // The section floors stop at their content's minimum, which the two floors above
  // just lowered: the Layers group can follow it down now. Only a screen too short for
  // even that takes the sections under their content, which then clips at the
  // section's bottom edge (local issue 016).
  if (const auto over = overflow(); over > 0) {
    panel_column_->lower_floors(over);
  }
  if (const auto over = overflow(); over > 0) {
    panel_column_->lower_floors(over, 48, false);
  }
  overflow();
  if (isVisible()) {
    // The window's explicit minimum is the layout's total from its last activation;
    // refresh it now so a resize right after sees the lowered floors. Only once
    // shown: an activation before the stylesheet lands would pin an unstyled,
    // taller minimum on the window.
    layout()->activate();
  }
}

void MainWindow::fit_right_dock_floors_after_growth(int height_before) {
  const int grown = height();
  const bool forced = grown > height_before && grown <= minimumHeight();
  fit_right_dock_floors_to_screen();
  const int budget = available_window_height();
  if (forced && budget > 0 && !isMaximized() && !isFullScreen() && grown > budget) {
    resize(width(), std::max({height_before, budget, minimumHeight()}));
  }
}

void MainWindow::refresh_layers_panel_floor() {
  // The panel's explicit floor overrides its layout's minimum, so on font metrics where
  // the content needs more (241 px on macOS), or with wrapped rows, the panel could be
  // squeezed below its own controls. The floor is the larger of the two, and comes back
  // down when the rows unwrap: a floor left at the wrapped height would make the
  // overflow area scroll a panel that fits (#213 follow-up).
  auto* layers_panel = findChild<QWidget*>(QStringLiteral("layersPanel"));
  if (layers_panel == nullptr || layers_panel->layout() == nullptr) {
    return;
  }
  const int floor = std::max(layers_panel_floor_, layers_panel->layout()->minimumSize().height());
  if (layers_panel->minimumHeight() != floor) {
    layers_panel->setMinimumHeight(floor);
    layers_panel->updateGeometry();
  }
}

void MainWindow::reapply_right_dock_stack_width() {
  if (right_dock_pinned_width_ > 0) {
    apply_right_column_width(right_dock_pinned_width_);
  }
}

void MainWindow::update_right_dock_minimum_width() {
  const auto* layers_panel = findChild<QWidget*>(QStringLiteral("layersPanel"));
  const auto* panel_layout = layers_panel != nullptr ? layers_panel->layout() : nullptr;
  if (panel_layout == nullptr || panel_column_ == nullptr) {
    return;
  }
  if (auto* blend_combo = dynamic_cast<PopupAwareComboBox*>(blend_combo_); blend_combo != nullptr) {
    // The box's natural width: its longest mode name plus the slack the open list
    // once needed for its frame and scroll bar (the list is now widened to its entries
    // by itself, fit_combo_popup_to_entries; the width stays so the panel opens as before).
    const auto scroll_extent =
        blend_combo->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, blend_combo);
    const auto natural = blend_combo->longest_entry_box_width() + scroll_extent + 8;
    // In a narrower column it gives up width before the row wraps (GitHub issue 693),
    // down to the room the default mode's name needs: longer names end in "...".
    constexpr int kProbeWidth = 400;
    const auto chrome = kProbeWidth - combo_box_text_room(*blend_combo, kProbeWidth);
    const auto short_name = blend_combo->fontMetrics().horizontalAdvance(blend_mode_name(BlendMode::Normal));
    blend_combo->set_shrink_widths(natural, chrome + short_name + 4);
  }
  // The chrome around the panel (frames, the scroll area) can only be trusted once
  // the column has been laid out. The panel sits in RightDockOverflowArea's viewport
  // and can be wider than it while the column is narrowed, so the chrome is the
  // column minus the viewport, not minus the panel.
  const auto* layers_viewport = layers_panel->parentWidget();
  if (layers_viewport != nullptr && layers_panel->isVisible() && layers_viewport->width() > 0 &&
      panel_column_->width() >= layers_viewport->width()) {
    right_dock_chrome_width_ = std::min(panel_column_->width() - layers_viewport->width(), 64);
  }
  const auto chrome = right_dock_chrome_width_ >= 0 ? right_dock_chrome_width_ : kRightDockChromeWidth;
  // The panel layout's minimum is every row fully wrapped: below it the panel
  // scrolls sideways (GitHub issue 199).
  right_dock_compact_width_ = std::max(kRightDockFloorWidth, panel_layout->minimumSize().width() + chrome);
  // The content-fit width takes each wrapping row at its comfortable width: the
  // footer buttons on one row and the blend row with Opacity and Fill on one
  // line under the combo, whose spin boxes re-measure for the translated
  // prefixes, so a column at this width clips neither the Fill spin box nor
  // the popup chevrons.
  int content_width = 0;
  for (int index = 0; index < panel_layout->count(); ++index) {
    auto* item = panel_layout->itemAt(index);
    const auto* row = dynamic_cast<const WrappingPanelRowLayout*>(item->layout());
    content_width = std::max(content_width, row != nullptr ? row->comfortable_width() : item->minimumSize().width());
  }
  const auto margins = panel_layout->contentsMargins();
  content_width += margins.left() + margins.right();
  const auto minimum = std::max(kRightDockMinimumWidth, content_width + chrome);
  if (minimum == right_dock_minimum_width_) {
    return;
  }
  right_dock_minimum_width_ = minimum;
  // Until the user or a script picks a width, the column sits at the narrowest
  // width every panel fits without scrolling, and follows it when a language
  // switch or restyle changes it (GitHub issue 96). A picked width is kept even
  // below that; the panels scroll horizontally then.
  if (right_dock_width_follows_minimum_) {
    apply_right_column_width(minimum);
  }
}

bool MainWindow::handle_right_dock_resize_event(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::Show && properties_layer_size_panel_ != nullptr &&
      watched == properties_layer_size_panel_->parentWidget()) {
    // The layer rows are measured only while Properties shows (sync_layer_size_fields):
    // expanding, reopening or bringing its tab forward catches them up.
    QTimer::singleShot(0, this, [this] { sync_layer_size_fields(); });
    return false;
  }
  if (event->type() == QEvent::LayoutRequest && layer_list_ != nullptr && watched == layer_list_->parentWidget()) {
    // A narrow column wraps the Layers panel's rows (GitHub issue 199), which
    // raises the panel's minimum height. The refit raises the panel's own floor to
    // the wrapped height (its explicit 240 px would otherwise squeeze the rows into
    // each other when the panels above take the height, as an expanded Color
    // panel does) and, when that pushes the window's minimum past the screen,
    // lowers the other floors.
    const auto* panel_layout = layer_list_->parentWidget()->layout();
    const auto height = panel_layout != nullptr ? panel_layout->minimumSize().height() : 0;
    const auto grew = height > layers_panel_minimum_height_;
    const auto shrank = height < layers_panel_minimum_height_;
    layers_panel_minimum_height_ = height;
    if (grew && isVisible()) {
      // The section's floor takes the new minimum now (the overflow area waits a pass
      // before it scrolls); the full fit, which may lower floors, follows.
      // The raised floors can grow the window past the screen before the fit lowers them,
      // and a window never shrinks back by itself: the fit takes back that growth (#213),
      // only while the window sits at the raised minimum (no one sized it since).
      const int height_before = this->height();
      refresh_layers_panel_floor();
      if (panel_column_ != nullptr) {
        panel_column_->refresh_floors();
      }
      QTimer::singleShot(0, this, [this, height_before] { fit_right_dock_floors_after_growth(height_before); });
    } else if (shrank) {
      // Unwrapped rows: the floors follow the content back down, in this pass, so the
      // overflow area places the panel for it right after.
      refresh_layers_panel_floor();
      if (panel_column_ != nullptr) {
        panel_column_->refresh_floors();
      }
    }
    return false;
  }
  if (panel_column_ == nullptr || watched != panel_column_ || event->type() != QEvent::Show) {
    return false;
  }
  // The column chrome can only be measured once it is laid out, and the column
  // follows the content-fit width it yields. Re-applied even when the width did
  // not change: before the first show the splitter had no width to divide.
  QTimer::singleShot(0, this, [this] {
    update_right_dock_minimum_width();
    reapply_right_dock_stack_width();
    // The startup clamp fitted the floors before the first show, when the Options bar
    // measured its wrapped height at no width (about 390 px for a 30 px row) and the
    // minimum read far too tall. Fit again from the full floors with the real sizes.
    panel_column_->restore_floors();
    fit_right_dock_floors_to_screen();
    panel_column_->settle_preferred_heights();
  });
  return false;
}

namespace {

// The property naming the panel a Window menu entry toggles.
constexpr char kWindowPanelIdProperty[] = "patchy.windowPanelId";

}  // namespace

void MainWindow::show_panel(const QString& panel_id) {
  if (panel_column_ == nullptr || !panel_column_->has_panel(panel_id)) {
    return;
  }
  // A panel asked for on the Home Screen (Window menu, F6 to F8, a command that opens its
  // panel) brings the column back there: the user's choice, kept when a document opens.
  release_home_screen_chrome(panel_column_);
  panel_column_->set_panel_visible(panel_id, true);
  panel_column_->bring_to_front(panel_id);
  panel_column_->set_panel_expanded(panel_id, true);
}

void MainWindow::toggle_window_panel(const QString& panel_id) {
  if (panel_column_ == nullptr || !panel_column_->has_panel(panel_id)) {
    return;
  }
  // A checked entry hides its panel, collapsed or not (GitHub issue 234; Photoshop
  // expands a collapsed panel instead). A tab behind another one of its group still
  // comes to the front.
  if (panel_column_->panel_visible(panel_id) && panel_column_->panel_in_front(panel_id)) {
    panel_column_->set_panel_visible(panel_id, false);
    return;
  }
  show_panel(panel_id);
}

void MainWindow::install_window_panel_entries() {
  auto* window_menu = menuBar()->findChild<QMenu*>(QStringLiteral("windowMenu"));
  if (window_menu == nullptr || window_panels_separator_ == nullptr || panel_column_ == nullptr) {
    return;
  }
  struct PanelEntry {
    const char* panel_id;
    const char* action_name;
    const char* title;
    const char* hotkey_id;
    Qt::Key default_key;
  };
  // The panels' own title sources, so each entry shares its panel's translation. F6, F7 and
  // F8 are Photoshop's panel keys (GitHub issue 469); F5, its Brush Settings key, stays View >
  // Force Refresh, so Window > Brush Dynamics and Effects ships unbound.
  static constexpr PanelEntry kPanels[] = {
      {"layersDock", "windowPanelLayersAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Layers"),
       "window.panel_layers", Qt::Key_F7},
      {"channelsDock", "windowPanelChannelsAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Channels"),
       "window.panel_channels", Qt::Key_unknown},
      {"pathsDock", "windowPanelPathsAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Paths"),
       "window.panel_paths", Qt::Key_unknown},
      {"historyDock", "windowPanelHistoryAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "History"),
       "window.panel_history", Qt::Key_unknown},
      {"propertiesDock", "windowPanelPropertiesAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Properties"),
       "window.panel_properties", Qt::Key_unknown},
      {"infoDock", "windowPanelInfoAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Info"),
       "window.panel_info", Qt::Key_F8},
      {"colorDock", "windowPanelColorAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Color"),
       "window.panel_color", Qt::Key_F6},
      {"paletteDock", "windowPanelPaletteAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Palette"),
       "window.panel_palette", Qt::Key_unknown},
      {"assetsDock", "windowPanelAssetsAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Assets"),
       "window.panel_assets", Qt::Key_unknown},
      {"glyphsDock", "windowPanelGlyphsAction", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Glyphs"),
       "window.panel_glyphs", Qt::Key_unknown},
  };
  for (const auto& panel : kPanels) {
    const auto id = QString::fromLatin1(panel.panel_id);
    if (!panel_column_->has_panel(id)) {
      continue;
    }
    auto* action = new QAction(window_menu);
    action->setObjectName(QLatin1String(panel.action_name));
    action->setCheckable(true);
    action->setChecked(panel_column_->panel_visible(id));
    action->setMenuRole(QAction::NoRole);
    action->setProperty(kWorksWithoutDocumentProperty, true);
    action->setProperty(kWindowPanelIdProperty, id);
    bind_action_text(action, panel.title);
    register_hotkey(action, QLatin1String(panel.hotkey_id),
                    panel.default_key == Qt::Key_unknown ? QKeySequence() : QKeySequence(panel.default_key));
    connect(action, &QAction::triggered, this, [this, action, id] {
      toggle_window_panel(id);
      action->setChecked(panel_column_->panel_visible(id));
    });
    window_panel_actions_.push_back(action);
  }
  // The two floating brush windows (GitHub issue 869) and the Foreground Color window (GitHub
  // issue 886) show and hide like the panels. Picking a checkable entry flips its check mark, so
  // put it back: the window's own visibility sets it. The refresh functions also enable the
  // entries, so they are not document actions.
  const auto toggles_window = [this](QAction* action, void (MainWindow::*refresh)(),
                                     void (MainWindow::*toggle)()) {
    action->setCheckable(true);
    action->setAutoRepeat(false);  // a held key must not flash the window
    connect(action, &QAction::triggered, this, [this, refresh, toggle] {
      (this->*refresh)();
      QTimer::singleShot(0, this, toggle);
    });
  };
  // Brush Dynamics and Effects is the Brush tool's Dynamics panel as a floating window (its id
  // and object name keep the old "brush settings" wording: persisted identifiers).
  window_brush_settings_action_ = new QAction(window_menu);
  window_brush_settings_action_->setObjectName(QStringLiteral("windowBrushSettingsAction"));
  window_brush_settings_action_->setMenuRole(QAction::NoRole);
  bind_action_text(window_brush_settings_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Brush Dynamics and Effects"));
  register_hotkey(window_brush_settings_action_, "window.brush_settings", QKeySequence());
  toggles_window(window_brush_settings_action_, &MainWindow::refresh_brush_window_actions,
                 &MainWindow::toggle_brush_settings_window);
  window_panel_actions_.push_back(window_brush_settings_action_);
  // Brush Tips opens the tip picker's chooser as a floating window (GitHub issue 506
  // follow-up); no default key.
  window_brush_tips_action_ = new QAction(window_menu);
  window_brush_tips_action_->setObjectName(QStringLiteral("windowBrushTipsAction"));
  window_brush_tips_action_->setMenuRole(QAction::NoRole);
  bind_action_text(window_brush_tips_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Brush Tips"));
  register_hotkey(window_brush_tips_action_, "window.brush_tips", QKeySequence());
  toggles_window(window_brush_tips_action_, &MainWindow::refresh_brush_window_actions,
                 &MainWindow::toggle_brush_tips_window);
  window_panel_actions_.push_back(window_brush_tips_action_);
  refresh_brush_window_actions();
  // Foreground Color opens the window a click on the foreground chip opens, so it can have a key
  // of its own (GitHub issue 886); none by default.
  window_foreground_color_action_ = new QAction(window_menu);
  window_foreground_color_action_->setObjectName(QStringLiteral("windowForegroundColorAction"));
  window_foreground_color_action_->setMenuRole(QAction::NoRole);
  bind_action_text(window_foreground_color_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Foreground Color"));
  register_hotkey(window_foreground_color_action_, "window.foreground_color", QKeySequence());
  toggles_window(window_foreground_color_action_, &MainWindow::refresh_foreground_color_window_action,
                 &MainWindow::toggle_foreground_color_window);
  window_panel_actions_.push_back(window_foreground_color_action_);
  refresh_foreground_color_window_action();
  // The two toolbars follow the sorted panels as a fixed pair between separators (GitHub
  // issue 513); the Reset Panels separator closes the pair.
  window_toolbars_separator_ = new QAction(window_menu);
  window_toolbars_separator_->setSeparator(true);
  for (const auto* toolbar_name : {"toolPalette", "Options"}) {
    if (auto* toolbar = findChild<QToolBar*>(QLatin1String(toolbar_name)); toolbar != nullptr) {
      window_toolbar_actions_.push_back(toolbar->toggleViewAction());
    }
  }
  // Window > Show Panel Titles (GitHub issue 721): off, expanded panels drop their title
  // rows (PanelColumn::set_titles_visible). It sits with Reset Panels in every menu that
  // has it, so it can always be turned back on.
  window_show_panel_titles_action_ = new QAction(window_menu);
  window_show_panel_titles_action_->setObjectName(QStringLiteral("windowShowPanelTitlesAction"));
  window_show_panel_titles_action_->setCheckable(true);
  window_show_panel_titles_action_->setChecked(panel_column_->titles_visible());
  window_show_panel_titles_action_->setMenuRole(QAction::NoRole);
  window_show_panel_titles_action_->setProperty(kWorksWithoutDocumentProperty, true);
  bind_action_text(window_show_panel_titles_action_,
                   QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Show Panel Titles"));
  register_hotkey(window_show_panel_titles_action_, "window.show_panel_titles", QKeySequence());
  connect(window_show_panel_titles_action_, &QAction::toggled, this,
          [this](bool checked) { set_panel_titles_visible(checked); });
  // Window > Reset Panels closes the list: every panel and toolbar back to the layout a
  // first launch has (reset_panels).
  window_reset_panels_separator_ = new QAction(window_menu);
  window_reset_panels_separator_->setSeparator(true);
  window_reset_panels_action_ = new QAction(window_menu);
  window_reset_panels_action_->setObjectName(QStringLiteral("windowResetPanelsAction"));
  window_reset_panels_action_->setMenuRole(QAction::NoRole);
  window_reset_panels_action_->setProperty(kWorksWithoutDocumentProperty, true);
  bind_action_text(window_reset_panels_action_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Reset Panels"));
  register_hotkey(window_reset_panels_action_, "window.reset_panels", QKeySequence());
  connect(window_reset_panels_action_, &QAction::triggered, this, [this] { reset_panels(); });
  // Search Commands shows these with its panel icon (docs/command-search.md).
  for (auto* action : window_panel_actions_) {
    action->setProperty(kCommandSearchKindProperty, static_cast<int>(CommandSearchKind::panel));
  }
  for (auto* action : window_toolbar_actions_) {
    action->setProperty(kCommandSearchKindProperty, static_cast<int>(CommandSearchKind::panel));
  }
  sort_window_panel_entries();
  connect(window_menu, &QMenu::aboutToShow, this, [this] { sort_window_panel_entries(); });
}

std::vector<QAction*> MainWindow::sorted_window_panel_actions() const {
  // Alphabetical in the current language, like Photoshop's panel list. The bare names are
  // compared, so the order never depends on how a collator treats a direction isolate.
  QCollator collator;
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  auto sorted = window_panel_actions_;
  std::sort(sorted.begin(), sorted.end(), [&collator](const QAction* left, const QAction* right) {
    return collator.compare(without_direction_isolates(clean_action_text(left)),
                            without_direction_isolates(clean_action_text(right))) < 0;
  });
  return sorted;
}

void MainWindow::sort_window_panel_entries() {
  auto* window_menu = menuBar()->findChild<QMenu*>(QStringLiteral("windowMenu"));
  if (window_menu == nullptr || window_documents_separator_ == nullptr || panel_column_ == nullptr) {
    return;
  }
  // The menu reads the order each time it opens, so a language switch re-sorts it.
  for (auto* action : sorted_window_panel_actions()) {
    window_menu->removeAction(action);
    window_menu->insertAction(window_documents_separator_, action);
    if (const auto id = action->property(kWindowPanelIdProperty).toString(); !id.isEmpty()) {
      action->setChecked(panel_column_->panel_visible(id));
    }
  }
  std::vector<QAction*> trailing{window_toolbars_separator_};
  trailing.insert(trailing.end(), window_toolbar_actions_.begin(), window_toolbar_actions_.end());
  if (tool_palette_position_menu_ != nullptr) {
    trailing.push_back(tool_palette_position_menu_->menuAction());
  }
  trailing.push_back(window_reset_panels_separator_);
  trailing.push_back(window_show_panel_titles_action_);
  trailing.push_back(window_reset_panels_action_);
  for (auto* action : trailing) {
    if (action != nullptr) {
      window_menu->removeAction(action);
      window_menu->insertAction(window_documents_separator_, action);
    }
  }
}

void MainWindow::add_window_toolbar_entries(QMenu& menu) const {
  if (window_toolbar_actions_.empty()) {
    return;
  }
  menu.addSeparator();
  for (auto* action : window_toolbar_actions_) {
    menu.addAction(action);
  }
  // Where the tool palette sits (GitHub issue 865), right under the toolbars.
  if (tool_palette_position_menu_ != nullptr) {
    menu.addMenu(tool_palette_position_menu_);
  }
}

void MainWindow::show_panel_header_menu(const QString& panel_id, const QPoint& global_position,
                                        bool on_tab_bar) {
  if (panel_column_ == nullptr || !panel_column_->has_panel(panel_id)) {
    return;
  }
  QMenu menu(this);
  menu.setObjectName(QStringLiteral("panelHeaderMenu"));
  const bool expanded = panel_column_->panel_expanded(panel_id);
  auto* collapse = menu.addAction(expanded ? tr("Collapse Panel") : tr("Expand Panel"));
  collapse->setObjectName(QStringLiteral("panelHeaderCollapseAction"));
  connect(collapse, &QAction::triggered, this,
          [this, panel_id, expanded] { panel_column_->set_panel_expanded(panel_id, !expanded); });
  // On a group's tab bar the menu speaks for the whole group, as Photoshop's does.
  const bool whole_group = on_tab_bar && panel_column_->in_tab_group(panel_id);
  auto* close = menu.addAction(whole_group ? tr("Close Tab Group") : tr("Close Panel"));
  close->setObjectName(QStringLiteral("panelHeaderCloseAction"));
  connect(close, &QAction::triggered, this, [this, panel_id, whole_group] {
    const auto ids = whole_group ? panel_column_->section_panel_ids(panel_id) : QStringList{panel_id};
    for (const auto& id : ids) {
      panel_column_->set_panel_visible(id, false);
    }
  });
  menu.addSeparator();
  sort_window_panel_entries();
  for (auto* action : sorted_window_panel_actions()) {
    menu.addAction(action);
  }
  add_window_toolbar_entries(menu);
  if (window_reset_panels_action_ != nullptr) {
    menu.addSeparator();
    menu.addAction(window_show_panel_titles_action_);
    menu.addAction(window_reset_panels_action_);
  }
  menu.exec(global_position);
}

std::vector<const MainWindow::LayerFooterButton*> MainWindow::ordered_layer_footer_buttons() const {
  std::vector<const LayerFooterButton*> ordered;
  for (const auto& id : resolved_layer_footer_order(tool_palette_customization_.layer_button_order)) {
    for (const auto& footer : layer_footer_buttons_) {
      if (id == QLatin1String(footer.id)) {
        ordered.push_back(&footer);
        break;
      }
    }
  }
  for (const auto& footer : layer_footer_buttons_) {
    if (std::find(ordered.begin(), ordered.end(), &footer) == ordered.end()) {
      ordered.push_back(&footer);
    }
  }
  return ordered;
}

void MainWindow::apply_layer_footer_visibility() {
  const auto ordered = ordered_layer_footer_buttons();
  // The row lays its items out in their order, so a new order re-adds them (GitHub issue 471);
  // Tab follows it.
  if (layer_footer_layout_ != nullptr) {
    bool in_order = layer_footer_layout_->count() == static_cast<int>(ordered.size());
    for (int index = 0; in_order && index < layer_footer_layout_->count(); ++index) {
      in_order = layer_footer_layout_->itemAt(index)->widget() == ordered[static_cast<std::size_t>(index)]->button;
    }
    if (!in_order) {
      for (const auto* footer : ordered) {
        layer_footer_layout_->removeWidget(footer->button);
      }
      for (const auto* footer : ordered) {
        layer_footer_layout_->addWidget(footer->button);
      }
      for (std::size_t index = 1; index < ordered.size(); ++index) {
        QWidget::setTabOrder(ordered[index - 1]->button, ordered[index]->button);
      }
    }
  }
  const auto& hidden = tool_palette_customization_.hidden_layer_buttons;
  for (const auto* footer : ordered) {
    // A hidden button leaves the footer's wrapping row, so the rest share the room.
    footer->button->setVisible(!hidden.contains(QLatin1String(footer->id)));
  }
  if (!layer_footer_buttons_.empty()) {
    update_right_dock_minimum_width();
  }
}

void MainWindow::apply_layer_footer_icon_size(ToolbarIconSize size) {
  layer_footer_icon_size_ = size;
  // The 24 px Normal icon times the toolbar icon size's factor, as the tool palette scales;
  // the button lengths come from the window sheet's rule for the size's token
  // (layer_footer_size_rules in main_window_theme.cpp; GitHub issue 213 follow-up).
  const auto icon = tool_palette_length(24, toolbar_icon_size_factor(size));
  const auto token = toolbar_icon_size_token(size);
  for (const auto& footer : layer_footer_buttons_) {
    auto* button = footer.button;
    button->setIconSize(QSize(icon, icon));
    if (button->property("layerFooterIconSize").toString() != token) {
      button->setProperty("layerFooterIconSize", token);
      button->style()->unpolish(button);
      button->style()->polish(button);
    }
  }
  if (layer_footer_layout_ != nullptr) {
    layer_footer_layout_->invalidate();
  }
  if (!layer_footer_buttons_.empty()) {
    update_right_dock_minimum_width();
  }
}

void MainWindow::show_layer_footer_menu(const QPoint& global_position) {
  auto* menu = new QMenu(this);
  menu->setObjectName(QStringLiteral("layerFooterButtonsMenu"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const auto& hidden = tool_palette_customization_.hidden_layer_buttons;
  // A row per button: a checkbox with the button's icon and name, so the tick and the icon
  // both show (a menu item draws one or the other) and several can change before the menu
  // closes. The row's action carries the same checked state for keyboard and scripts.
  std::vector<std::pair<QWidgetAction*, QCheckBox*>> rows;
  for (const auto* footer_entry : ordered_layer_footer_buttons()) {
    const auto& footer = *footer_entry;
    const auto id = QString::fromLatin1(footer.id);
    auto* action = new QWidgetAction(menu);
    action->setObjectName(QStringLiteral("layerFooterToggle_") + id);
    action->setText(tr(footer.name_source));
    action->setCheckable(true);
    action->setChecked(!hidden.contains(id));
    auto* row = new QWidget(menu);
    row->setObjectName(QStringLiteral("layerFooterToggleRow"));
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(10, 3, 24, 3);
    auto* box = new QCheckBox(tr(footer.name_source), row);
    box->setObjectName(QStringLiteral("layerFooterToggleBox_") + id);
    box->setIcon(footer.button->icon());
    box->setIconSize(QSize(18, 18));
    box->setChecked(action->isChecked());
    row_layout->addWidget(box);
    action->setDefaultWidget(row);
    menu->addAction(action);
    rows.emplace_back(action, box);
  }
  // The last button shown stays: the menu opens from the buttons.
  const auto refresh_rows = [rows] {
    const auto shown = std::count_if(rows.begin(), rows.end(), [](const auto& row) { return row.first->isChecked(); });
    for (const auto& [action, box] : rows) {
      const bool enabled = !action->isChecked() || shown > 1;
      action->setEnabled(enabled);
      box->setEnabled(enabled);
    }
  };
  refresh_rows();
  for (const auto& [action, box] : rows) {
    const auto id = action->objectName().mid(QStringLiteral("layerFooterToggle_").size());
    const auto set_shown = [this, id, action, box, refresh_rows](bool checked) {
      {
        const QSignalBlocker block_action(action);
        const QSignalBlocker block_box(box);
        action->setChecked(checked);
        box->setChecked(checked);
      }
      refresh_rows();
      auto customization = tool_palette_customization_;
      customization.hidden_layer_buttons.removeAll(id);
      if (!checked) {
        customization.hidden_layer_buttons.push_back(id);
      }
      apply_tool_palette_customization(customization);
    };
    connect(box, &QCheckBox::clicked, this, set_shown);
    connect(action, &QAction::triggered, this, set_shown);
  }
  menu->addSeparator();
  auto* show_all = menu->addAction(tr("Show All Buttons"));
  show_all->setObjectName(QStringLiteral("layerFooterShowAllAction"));
  show_all->setEnabled(!hidden.isEmpty());
  connect(show_all, &QAction::triggered, this, [this] {
    auto customization = tool_palette_customization_;
    customization.hidden_layer_buttons.clear();
    apply_tool_palette_customization(customization);
  });
  auto* customize = menu->addAction(tr("Customize Layers Panel..."));
  customize->setObjectName(QStringLiteral("layerFooterCustomizeAction"));
  // After the menu closes: the dialog runs its own loop.
  connect(customize, &QAction::triggered, this, [this] {
    QTimer::singleShot(0, this, [this] { show_tool_palette_customization(ToolPaletteCustomizeTab::LayerButtons); });
  });
  menu->popup(global_position);
}

QMenu* MainWindow::createPopupMenu() {
  if (window_panel_actions_.empty()) {
    return QMainWindow::createPopupMenu();
  }
  // A right-click on a toolbar (or the menu bar) lists the panels and toolbars, as the
  // panel header menu does. QMainWindow deletes the menu once it closes; the actions stay.
  auto* menu = new QMenu(this);
  menu->setObjectName(QStringLiteral("toolbarPanelMenu"));
  sort_window_panel_entries();
  for (auto* action : sorted_window_panel_actions()) {
    menu->addAction(action);
  }
  add_window_toolbar_entries(*menu);
  if (window_reset_panels_action_ != nullptr) {
    menu->addSeparator();
    menu->addAction(window_show_panel_titles_action_);
    menu->addAction(window_reset_panels_action_);
  }
  return menu;
}

namespace {

// The saved panel layout (docs/right-docks.md, "Saved panel layout"). Every key is a
// compatibility contract. The version guards what the values mean: a release that adds,
// renames or regroups panels bumps it, and an older record is then ignored rather than
// half applied, unless read_panel_layout knows how to carry it forward.
constexpr int kPanelLayoutVersion = 6;
// Version 5 is version 6 without the Glyphs panel (GitHub issue 900), and version 4 is version 5
// without the Assets panel (GitHub issue 751): read_panel_layout keeps such a layout and leaves
// the panels it does not know closed, as a first launch does.
constexpr int kPanelLayoutVersionBeforeGlyphs = 5;
constexpr char kGlyphsPanel[] = "glyphsDock";
constexpr int kPanelLayoutVersionBeforeAssets = 4;
constexpr char kAssetsPanel[] = "assetsDock";
// Version 3 is version 4 without the tab groups (window/panelGroups, window/frontPanels):
// read_panel_layout keeps it with the groups and order those versions had (below).
constexpr int kPanelLayoutVersionBeforeTabOrder = 3;
// Version 2 is version 3 without the Color panel (GitHub issue 365): read_panel_layout
// keeps such a layout and adds the panel collapsed, just above Palette.
constexpr int kPanelLayoutVersionBeforeColor = 2;
constexpr char kColorPanel[] = "colorDock";
constexpr char kPanelBelowColor[] = "paletteDock";
// The column versions 2 and 3 knew: one tab group, every other panel on its own, and the
// order a record without window/panelOrder had.
QList<QStringList> panel_groups_before_version_4() {
  return {{QStringLiteral("layersDock"), QStringLiteral("channelsDock"), QStringLiteral("pathsDock")}};
}
QStringList panel_order_before_version_4() {
  return {QStringLiteral("layersDock"), QStringLiteral("historyDock"), QStringLiteral("propertiesDock"),
          QStringLiteral("infoDock"), QStringLiteral("colorDock"), QStringLiteral("paletteDock")};
}
QString panel_layout_version_key() { return QStringLiteral("window/panelLayoutVersion"); }
QString hidden_panels_key() { return QStringLiteral("window/hiddenPanels"); }
QString collapsed_panels_key() { return QStringLiteral("window/collapsedPanels"); }
QString front_panel_key() { return QStringLiteral("window/frontPanel"); }
// Version 4: every tab group's front panel (frontPanel keeps the first group's).
QString front_panels_key() { return QStringLiteral("window/frontPanels"); }
QString panel_column_width_key() { return QStringLiteral("window/panelColumnWidth"); }
QString panel_heights_key() { return QStringLiteral("window/panelSplitterState"); }
QString panel_order_key() { return QStringLiteral("window/panelOrder"); }
// Version 4: one entry per tab group, its panel ids in tab order joined by commas. Panels
// in no entry have sections of their own.
QString panel_groups_key() { return QStringLiteral("window/panelGroups"); }
// Window > Show Panel Titles (GitHub issue 721). Not part of the versioned layout: it is
// read whatever the layout version, and a record without it shows the titles.
QString show_panel_titles_key() { return QStringLiteral("window/showPanelTitles"); }

// The two toolbars, by object name, with the area each starts in.
struct DefaultToolbar {
  const char* name;
  Qt::ToolBarArea area;
};
constexpr DefaultToolbar kDefaultToolbars[] = {{"toolPalette", Qt::LeftToolBarArea},
                                                {"Options", Qt::TopToolBarArea}};

// The tab group's first panel, which a reset brings to the front.
constexpr char kFirstPanel[] = "layersDock";

}  // namespace

bool MainWindow::panel_layout_persists() {
  // Offscreen runs (the UI tests, --headless scripts, the MCP connector's own window)
  // neither read nor write the user's layout: a test that closes a panel must not leave
  // it closed for the next one, and a headless run must not change the desktop layout.
  // PATCHY_PANEL_LAYOUT=1 makes such a run use the record all the same: the startup
  // benchmark of a given layout, in an isolated settings folder (docs/startup-performance.md).
  if (qEnvironmentVariableIntValue("PATCHY_PANEL_LAYOUT") == 1) {
    return true;
  }
  return QGuiApplication::platformName().compare(QStringLiteral("offscreen"), Qt::CaseInsensitive) != 0;
}

QStringList MainWindow::collapsed_panel_names() {
  QStringList names;
  if (panel_column_ == nullptr) {
    return names;
  }
  for (const auto& id : panel_column_->panel_ids()) {
    if (!panel_column_->panel_expanded(id)) {
      names << id;
    }
  }
  return names;
}

void MainWindow::apply_collapsed_panels(const QStringList& collapsed) {
  if (panel_column_ == nullptr) {
    return;
  }
  // One call per section: a tab group follows its first panel.
  QStringList done;
  for (const auto& id : panel_column_->panel_ids()) {
    if (done.contains(id)) {
      continue;
    }
    panel_column_->set_panel_expanded(id, !collapsed.contains(id));
    done << panel_column_->section_panel_ids(id);
  }
}

void MainWindow::save_panel_layout() {
  if (panel_layout_persists()) {
    write_panel_layout();
  }
}

void MainWindow::write_panel_layout() {
  if (panel_column_ == nullptr) {
    return;
  }
  auto settings = app_settings();
  QStringList hidden;
  QStringList fronts;
  for (const auto& id : panel_column_->panel_ids()) {
    if (!panel_column_->panel_visible(id)) {
      hidden << id;
    } else if (panel_column_->in_tab_group(id) && panel_column_->panel_in_front(id)) {
      fronts << id;
    }
  }
  for (const auto& toolbar : kDefaultToolbars) {
    // A bar the Home Screen hid is the user's shown bar.
    if (auto* bar = findChild<QToolBar*>(QLatin1String(toolbar.name));
        bar != nullptr && bar->isHidden() &&
        std::none_of(home_screen_hidden_chrome_.begin(), home_screen_hidden_chrome_.end(),
                     [bar](const QPointer<QWidget>& widget) { return widget.data() == bar; })) {
      hidden << QLatin1String(toolbar.name);
    }
  }
  settings.setValue(panel_layout_version_key(), kPanelLayoutVersion);
  settings.setValue(hidden_panels_key(), hidden);
  settings.setValue(collapsed_panels_key(), collapsed_panel_names());
  settings.setValue(front_panel_key(), fronts.value(0));
  settings.setValue(front_panels_key(), fronts);
  settings.setValue(panel_order_key(), panel_column_->section_order());
  QStringList groups;
  for (const auto& group : panel_column_->tab_groups()) {
    groups << group.join(QLatin1Char(','));
  }
  settings.setValue(panel_groups_key(), groups);
  settings.setValue(panel_heights_key(), panel_column_->save_heights());
  settings.setValue(show_panel_titles_key(), panel_column_->titles_visible());
  // Where the tool palette sits (GitHub issue 865): left, the default, is no key.
  if (tool_palette_position_ == ToolPalettePosition::Left) {
    settings.remove(tool_palette_position_key());
  } else {
    settings.setValue(tool_palette_position_key(), tool_palette_position_token(tool_palette_position_));
  }
  if (right_dock_width_follows_minimum_ || right_dock_pinned_width_ <= 0) {
    settings.remove(panel_column_width_key());
  } else {
    settings.setValue(panel_column_width_key(), right_dock_pinned_width_);
  }
}

void MainWindow::restore_panel_layout() {
  if (panel_layout_persists()) {
    read_panel_layout();
  }
}

void MainWindow::read_panel_layout() {
  // A layout read on the Home Screen (after startup) applies to the user's own bars, which the
  // Home Screen then keeps hidden until a document opens.
  const bool home_chrome = home_screen_chrome_hidden_;
  set_home_screen_chrome_hidden(false);
  const auto hide_home_chrome_again = qScopeGuard([this, home_chrome] {
    if (home_chrome) {
      set_home_screen_chrome_hidden(true);
    }
  });
  const auto settings = app_settings();
  const auto version = settings.value(panel_layout_version_key(), 0).toInt();
  if (panel_column_ == nullptr) {
    return;
  }
  // A view choice, not part of the versioned layout: it stands whatever the version.
  set_panel_titles_visible(settings.value(show_panel_titles_key(), true).toBool());
  // So is the tool palette's spot (GitHub issue 865): a record without it, or from before it,
  // keeps the palette on the left.
  set_tool_palette_position(tool_palette_position_from_token(settings.value(tool_palette_position_key()).toString()));
  if (version < kPanelLayoutVersionBeforeColor || version > kPanelLayoutVersion) {
    return;
  }
  // Records from before tab groups could change (versions 2 and 3) describe the column of
  // their time; version 4 already has today's keys.
  const bool before_tab_order = version == kPanelLayoutVersionBeforeTabOrder || version == kPanelLayoutVersionBeforeColor;
  const auto color_panel = QString::fromLatin1(kColorPanel);
  const bool add_color_panel = version == kPanelLayoutVersionBeforeColor && panel_column_->has_panel(color_panel);
  // The tab groups first. An older record describes the column those versions had, with
  // Color and Palette apart, and keeps it.
  if (before_tab_order) {
    panel_column_->set_tab_groups(panel_groups_before_version_4());
  } else if (settings.contains(panel_groups_key())) {
    QList<QStringList> groups;
    for (const auto& group : settings.value(panel_groups_key()).toStringList()) {
      groups << group.split(QLatin1Char(','), Qt::SkipEmptyParts);
    }
    panel_column_->set_tab_groups(groups);
  }
  auto collapsed = settings.value(collapsed_panels_key()).toStringList();
  if (add_color_panel) {
    collapsed << color_panel;
  }
  apply_collapsed_panels(collapsed);
  auto hidden = settings.value(hidden_panels_key()).toStringList();
  // A record from before the Assets or the Glyphs panel knows nothing of it: it stays closed, at
  // the end of the column (set_section_order appends sections the saved order leaves out).
  if (version <= kPanelLayoutVersionBeforeAssets) {
    hidden << QString::fromLatin1(kAssetsPanel);
  }
  if (version <= kPanelLayoutVersionBeforeGlyphs) {
    hidden << QString::fromLatin1(kGlyphsPanel);
  }
  for (const auto& id : panel_column_->panel_ids()) {
    // Both ways: a panel the column starts closed (Assets, Glyphs) opens when the record says
    // it was open.
    if (panel_column_->panel_visible(id) == hidden.contains(id)) {
      panel_column_->set_panel_visible(id, !hidden.contains(id));
    }
  }
  auto fronts = settings.value(front_panels_key()).toStringList();
  if (fronts.isEmpty()) {
    fronts << settings.value(front_panel_key()).toString();
  }
  for (const auto& front : fronts) {
    if (panel_column_->has_panel(front)) {
      panel_column_->bring_to_front(front);
    }
  }
  for (const auto& toolbar : kDefaultToolbars) {
    if (auto* bar = findChild<QToolBar*>(QLatin1String(toolbar.name));
        bar != nullptr && hidden.contains(QLatin1String(toolbar.name))) {
      bar->hide();
    }
  }
  // The order first: the heights state is by position. A record without one (saved
  // before panels could move) keeps the order of its time.
  auto order = settings.value(panel_order_key()).toStringList();
  if (order.isEmpty() && before_tab_order) {
    order = panel_order_before_version_4();
  }
  if (add_color_panel) {
    // The old heights cover the old sections only: restore them with the Color panel
    // last (set_section_order appends sections the list leaves out), then move it
    // into place. Its height travels with it, and as a collapsed section it is its
    // title row whatever the record said.
    order.removeAll(color_panel);
  }
  if (!order.isEmpty()) {
    panel_column_->set_section_order(order);
  }
  panel_column_->restore_heights(settings.value(panel_heights_key()).toByteArray());
  if (add_color_panel) {
    const auto sections = panel_column_->section_order();
    const auto below = sections.indexOf(QString::fromLatin1(kPanelBelowColor));
    panel_column_->move_section(color_panel, below >= 0 ? below : sections.size());
  }
  // A picked width; without one the column keeps following the content-fit width. The
  // window's own size is restored first, so the clamp sees the real width.
  if (const auto width = settings.value(panel_column_width_key(), 0).toInt(); width > 0) {
    set_right_dock_stack_width(width);
  }
}

void MainWindow::set_panel_titles_visible(bool visible) {
  if (panel_column_ == nullptr) {
    return;
  }
  if (window_show_panel_titles_action_ != nullptr && window_show_panel_titles_action_->isChecked() != visible) {
    window_show_panel_titles_action_->setChecked(visible);  // comes back here through toggled
    return;
  }
  if (panel_column_->titles_visible() == visible) {
    return;
  }
  panel_column_->set_titles_visible(visible);
  // Returning title rows raise the sections' floors: keep the window on its screen, as
  // an expand does (GitHub issue 108).
  fit_right_dock_floors_to_screen();
#ifdef Q_OS_WASM
  // The wasm backing store keeps stale pixels where a relayout moved the panels.
  update();
#endif
}

void MainWindow::reset_panels() {
  if (panel_column_ == nullptr) {
    return;
  }
  // Every panel open in the first-launch groups, section and tab order, collapse states
  // and heights, Layers in front, and the title rows shown (Show Panel Titles back on, its
  // default: GitHub issue 721). The window keeps its size and place.
  // Floors a short screen lowered stay lowered: putting them back would ask for more
  // height than the window has and grow it past the screen.
  // On the Home Screen the reset works on the user's own bars and column, which stay hidden
  // until a document opens.
  const bool home_chrome = home_screen_chrome_hidden_;
  set_home_screen_chrome_hidden(false);
  // The titles first, so the heights below are measured with the rows in place.
  set_panel_titles_visible(true);
  for (const auto& id : panel_column_->panel_ids()) {
    panel_column_->set_panel_visible(id, !default_hidden_panels_.contains(id));
  }
  panel_column_->set_tab_groups(default_tab_groups_);
  panel_column_->set_section_order(default_panel_order_);
  apply_collapsed_panels(default_collapsed_panels_);
  panel_column_->bring_to_front(QString::fromLatin1(kFirstPanel));
  // The tool palette back on the left edge (GitHub issue 865), then both bars shown.
  set_tool_palette_position(ToolPalettePosition::Left);
  for (const auto& toolbar : kDefaultToolbars) {
    if (auto* bar = findChild<QToolBar*>(QLatin1String(toolbar.name)); bar != nullptr) {
      if (toolBarArea(bar) != toolbar.area || bar->isFloating()) {
        addToolBar(toolbar.area, bar);
      }
      bar->show();
    }
  }
  panel_column_->apply_preferred_heights();
  // The column follows the content-fit width again, as on a first launch.
  right_dock_width_follows_minimum_ = true;
  right_dock_minimum_width_ = 0;
  update_right_dock_minimum_width();
  fit_right_dock_floors_to_screen();
  panel_column_->settle_preferred_heights();
  if (color_dock_panel_ != nullptr) {
    color_dock_panel_->forget_dragged_heights();
  }
  sort_window_panel_entries();
  if (home_chrome) {
    set_home_screen_chrome_hidden(true);
  }
}

void MainWindow::create_docks() {
  // The panels are built first and handed to the column at the end: the Layers,
  // Channels and Paths tab group, then one section per remaining panel.
  std::vector<PanelSpec> tab_specs;
  std::vector<PanelSpec> panel_specs;
  auto* layers_panel = new QWidget(this);
  layers_panel->setObjectName(QStringLiteral("layersPanel"));
  layers_panel->setMinimumHeight(layers_panel_floor_);
  // Its layout requests tell handle_right_dock_resize_event when wrapped rows
  // raise the panel's minimum height (GitHub issue 199).
  layers_panel->installEventFilter(this);
  auto* layers_layout = new QVBoxLayout(layers_panel);
  layers_layout->setContentsMargins(6, 6, 6, 6);
  layers_layout->setSpacing(6);

  auto* layer_list = new LayerListWidget(layers_panel);
  layer_list->set_drop_finished_callback([this] { handle_layer_drop(); });
  layer_list->set_file_drop_paths_callback(
      [this](const QMimeData* mime_data) { return supported_layer_drop_paths(mime_data); });
  layer_list->set_drag_blocked_callback([this] {
    if (layer_name_filter_edit_ != nullptr && !layer_name_filter_edit_->text().isEmpty()) {
      show_status_error(tr("Clear the layer name filter to reorder layers"));
    } else {
      show_status_error(tr("Clear the layer filter to reorder layers"));
    }
  });
  layer_list->set_clip_boundary_callbacks(
      [this](LayerId upper, LayerId lower) {
        if (!has_active_document()) {
          return false;
        }
        const auto& doc = std::as_const(document());
        const auto location = find_layer_location(doc.layers(), upper);
        if (!location.has_value() || location->siblings == nullptr) {
          return false;
        }
        const auto& siblings = *location->siblings;
        const auto index = location->index;
        const auto& layer = siblings[index];
        if (layer.kind() == LayerKind::Group) {
          return false;
        }
        // Only the boundary between adjacent siblings is a clip boundary; the
        // row visually below can also be a group header or another parent's layer.
        if (index == 0 || siblings[index - 1].id() != lower) {
          return false;
        }
        return layer.clipped() || effective_clip_base(siblings, index) != nullptr;
      },
      [this](LayerId upper) {
        if (!has_active_document() || document().find_layer(upper) == nullptr) {
          return;
        }
        reveal_layer_in_layer_list(upper);
        if (document().active_layer_id() != upper) {
          document().set_active_layer(upper);
        }
        toggle_active_layer_clipping();
      });
  layer_list->set_visibility_isolate_callback([this](LayerId id) { isolate_layer_visibility(id); });
  layer_list->set_visibility_sweep_callback(
      [this](LayerId id, bool visible, std::uint64_t gesture) { set_layer_visibility(id, visible, gesture); });
  layer_list->set_effect_visibility_sweep_callback(
      [this](LayerId id, int effect, std::size_t index, bool visible, std::uint64_t gesture) {
        sweep_layer_effect_enabled(id, static_cast<LayerStyleEffect>(effect), index, visible, gesture);
      });
  layer_list->set_ctrl_click_callback(
      [this](QListWidgetItem* item, LayerCtrlClickTarget target, Qt::KeyboardModifiers modifiers) {
        if (canvas_ == nullptr || item == nullptr) {
          return;
        }
        load_layer_part_selection(static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()), target,
                                  thumbnail_click_selection_operation(modifiers));
      });
  layer_list->set_thumbnail_click_callback([this](QListWidgetItem* item, LayerCtrlClickTarget target,
                                                  Qt::KeyboardModifiers modifiers) {
    if (canvas_ == nullptr || item == nullptr) {
      return;
    }
    const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    auto* layer = document().find_layer(id);
    if (layer == nullptr) {
      return;
    }
    if (target == LayerCtrlClickTarget::MaskThumbnail && (modifiers & Qt::ShiftModifier) != 0) {
      const auto disabled = std::as_const(*layer).mask().has_value() && std::as_const(*layer).mask()->disabled;
      document().set_active_layer(id);
      set_active_layer_mask_disabled(!disabled, MaskCommandScope::ActiveLayer);
      return;
    }
    if (target == LayerCtrlClickTarget::VectorMaskThumbnail && (modifiers & Qt::ShiftModifier) != 0) {
      const auto* mask = std::as_const(*layer).vector_mask();
      if (mask != nullptr) {
        document().set_active_layer(id);
        set_active_layer_vector_mask_disabled(!mask->disabled, MaskCommandScope::ActiveLayer);
      }
      return;
    }
    if (target == LayerCtrlClickTarget::SmartFilterMaskThumbnail &&
        (modifiers & Qt::ShiftModifier) != 0) {
      const auto* stack = std::as_const(*layer).smart_filter_stack();
      if (stack != nullptr) {
        document().set_active_layer(id);
        set_smart_filter_mask_enabled(id, !stack->mask.enabled);
      }
      return;
    }
    const auto was_active = document().active_layer_id().has_value() && *document().active_layer_id() == id;
    document().set_active_layer(id);
    restyle_layer_rows(layer_list_);
    if (target == LayerCtrlClickTarget::SmartFilterMaskThumbnail) {
      const auto editing_mask =
          was_active && canvas_->editing_smart_filter_mask() &&
          canvas_->smart_filter_mask_owner_id() == id;
      if ((modifiers & Qt::AltModifier) != 0) {
        const auto showing_mask =
            editing_mask && canvas_->mask_display_mode() ==
                                CanvasWidget::MaskDisplayMode::Grayscale;
        if (!editing_mask &&
            !set_smart_filter_mask_edit_target_ui(
                id, CanvasWidget::MaskDisplayMode::Grayscale, false)) {
          return;
        }
        canvas_->set_mask_display_mode(
            showing_mask ? CanvasWidget::MaskDisplayMode::None
                         : CanvasWidget::MaskDisplayMode::Grayscale);
        refresh_layer_controls();
        statusBar()->showMessage(resolve_modifier_names(
            showing_mask
                ? tr("Editing Smart Filter mask")
                : tr("Showing the Smart Filter mask. %ALT%-click the mask thumbnail to return.")));
        return;
      }
      if (editing_mask) {
        set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::Content, true);
      } else {
        static_cast<void>(set_smart_filter_mask_edit_target_ui(
            id, CanvasWidget::MaskDisplayMode::Overlay, true));
      }
      return;
    }
    if (target == LayerCtrlClickTarget::MaskThumbnail && (modifiers & Qt::AltModifier) != 0) {
      const auto showing_mask =
          was_active && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask &&
          canvas_->mask_display_mode() == CanvasWidget::MaskDisplayMode::Grayscale;
      set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::Mask, false);
      canvas_->set_mask_display_mode(showing_mask ? CanvasWidget::MaskDisplayMode::None
                                                  : CanvasWidget::MaskDisplayMode::Grayscale);
      refresh_layer_controls();
      statusBar()->showMessage(resolve_modifier_names(
          showing_mask ? tr("Editing layer mask")
                       : tr("Showing the layer mask. %ALT%-click the mask thumbnail to return.")));
      return;
    }
    if (target == LayerCtrlClickTarget::VectorMaskThumbnail && (modifiers & Qt::AltModifier) != 0) {
      const auto showing_mask =
          was_active && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::VectorMask &&
          canvas_->mask_display_mode() == CanvasWidget::MaskDisplayMode::Grayscale;
      set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::VectorMask, false);
      canvas_->set_mask_display_mode(showing_mask ? CanvasWidget::MaskDisplayMode::None
                                                  : CanvasWidget::MaskDisplayMode::Grayscale);
      refresh_layer_controls();
      statusBar()->showMessage(resolve_modifier_names(
          showing_mask ? tr("Editing vector mask")
                       : tr("Showing the vector mask. %ALT%-click the thumbnail to return.")));
      return;
    }
    if (target == LayerCtrlClickTarget::VectorMaskThumbnail) {
      // Always targets, never toggles back to the pixels (#447): adding a mask already
      // targets it, so a toggle made the natural first click turn editing off and the Pen
      // drew a work path. The content thumbnail returns to the pixels.
      set_layer_edit_target_ui(CanvasWidget::LayerEditTarget::VectorMask, false);
      const auto* mask = std::as_const(*layer).vector_mask();
      statusBar()->showMessage(
          mask != nullptr && mask->path.subpaths.empty()
              ? tr("Editing the vector mask: draw a path or shape with the Pen or a shape tool to mask the layer")
              : tr("Editing the vector mask path with the pen and path tools"));
      return;
    }
    const auto editing_mask_already =
        was_active && canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask;
    set_layer_edit_target_ui(target == LayerCtrlClickTarget::MaskThumbnail && !editing_mask_already
                                 ? CanvasWidget::LayerEditTarget::Mask
                                 : CanvasWidget::LayerEditTarget::Content,
                             true);
  });
  layer_list_ = layer_list;
  layer_list_->setObjectName(QStringLiteral("layerList"));
  layer_list_->setMinimumWidth(kLayerListMinimumWidth);
  layer_list_->setMinimumHeight(120);
  layer_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  layer_list_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  layer_list_->setTextElideMode(Qt::ElideNone);
  layer_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  layer_list_->setDragEnabled(true);
  layer_list_->setAcceptDrops(true);
  layer_list_->setDropIndicatorShown(true);
  layer_list_->setDragDropOverwriteMode(false);
  layer_list_->setDefaultDropAction(Qt::MoveAction);
  layer_list_->setDragDropMode(QAbstractItemView::InternalMove);
  layer_list_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(layer_list_, &QListWidget::itemSelectionChanged, this, [this] { set_active_layer_from_selection(); });
  layer_list->set_escape_callback([this] { deselect_all_layers(); });
  layer_list->set_ctrl_enter_callback([this](QKeyEvent* event) {
    if (canvas_ == nullptr) {
      return false;
    }
    QApplication::sendEvent(canvas_, event);
    return event->isAccepted();
  });
  // A row click is a layer pick even on the row that is already selected: the Move box a
  // newly opened document kept hidden shows (GitHub issue 785).
  layer_list->set_row_pick_callback([this] {
    if (canvas_ != nullptr) {
      canvas_->show_move_transform_box_for_layer_pick();
    }
  });
  layer_list->set_item_double_click_callback([this](QListWidgetItem*) {
    auto& doc = document();
    const auto active = doc.active_layer_id();
    const auto* layer = active.has_value() ? doc.find_layer(*active) : nullptr;
    // Groups fall through to the layer styles dialog like every other layer:
    // group layer effects render since July 2026 (Photoshop opens the same
    // dialog for a folder row double-click).
    if (layer != nullptr && layer->kind() == LayerKind::Adjustment) {
      edit_active_adjustment_layer();
      return;
    }
    // A fill layer's row opens its fill settings, like an adjustment's (GitHub #607).
    if (layer != nullptr && layer_is_fill_layer(*layer)) {
      edit_active_shape_appearance();
      return;
    }
    // Smart objects and shape layers deliberately fall through to the layer
    // styles dialog too: their contents / appearance open via the row's
    // smart-object or vector badge button (or the menus), and layer styles
    // apply to shapes as well, so double-click stays consistent for every
    // layer (Seth, September 2026).
    edit_active_layer_style();
  });
  layer_list->set_inline_rename_callback(
      [this](LayerId id, const QString& name) { apply_layer_rename(id, name); });
  layer_list->set_content_thumbnail_double_click_callback([this](QListWidgetItem* item) {
    const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    if (layer_id == 0) {
      return;
    }
    // Adjustment thumbnails are glyphs with no canvas extent; keep them
    // opening their settings like the rest of the row does.
    const auto* layer = std::as_const(document()).find_layer(layer_id);
    if (layer != nullptr && layer->kind() == LayerKind::Adjustment) {
      edit_active_adjustment_layer();
      return;
    }
    if (layer != nullptr && layer_is_text(*layer)) {
      // Editing can rebuild the rows. Leave the thumbnail's event first.
      const auto session_id = session().session_id;
      QTimer::singleShot(0, this, [this, layer_id, session_id] {
        if (has_active_document() && session().session_id == session_id) {
          edit_text_layer(layer_id);
        }
      });
      return;
    }
    // A fill layer's thumbnail opens its fill settings (GitHub issue 580 follow-up), like an
    // adjustment's; its canvas extent is the whole canvas anyway.
    if (layer != nullptr && layer_is_fill_layer(*layer)) {
      const auto session_id = session().session_id;
      QTimer::singleShot(0, this, [this, layer_id, session_id] {
        if (!has_active_document() || session().session_id != session_id ||
            std::as_const(document()).find_layer(layer_id) == nullptr) {
          return;
        }
        if (document().active_layer_id() != layer_id) {
          select_layers_in_layer_list({layer_id}, layer_id);
        }
        edit_active_shape_appearance();
      });
      return;
    }
    zoom_canvas_to_layer_content(layer_id);
  });
  layer_list->set_mask_thumbnail_double_click_callback([this](QListWidgetItem* item, LayerCtrlClickTarget target) {
    const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
    if (layer_id == 0 || canvas_ == nullptr) {
      return;
    }
    const bool vector_mask = target == LayerCtrlClickTarget::VectorMaskThumbnail;
    // The double-click's first click toggles a targeted layer mask back to the pixels;
    // the mask is the target while its properties are open.
    if (document().active_layer_id() != layer_id) {
      document().set_active_layer(layer_id);
    }
    set_layer_edit_target_ui(vector_mask ? CanvasWidget::LayerEditTarget::VectorMask
                                         : CanvasWidget::LayerEditTarget::Mask,
                             false);
    // The dialog runs its own loop: leave the thumbnail's event first.
    const auto session_id = session().session_id;
    QTimer::singleShot(0, this, [this, layer_id, vector_mask, session_id] {
      if (has_active_document() && session().session_id == session_id) {
        edit_layer_mask_properties(layer_id, vector_mask);
      }
    });
  });
  layer_list->set_smart_filter_double_click_callback(
      [this](QListWidgetItem* item, std::size_t execution_index) {
        const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
        if (layer_id == 0) {
          return;
        }
        // Deferred like the entry buttons: opening the dialog rebuilds the
        // layer list, which would delete the row mid-event otherwise.
        QTimer::singleShot(0, this, [this, layer_id, execution_index] {
          edit_smart_filter(layer_id, execution_index);
        });
      });
  layer_list->set_layer_effect_double_click_callback(
      [this](QListWidgetItem* item, int effect_kind, std::size_t index) {
        const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
        if (layer_id == 0) {
          return;
        }
        QTimer::singleShot(0, this, [this, layer_id, effect_kind, index] {
          edit_layer_effect(layer_id, static_cast<LayerStyleEffect>(effect_kind), index);
        });
      });
  connect(layer_list_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
    set_layer_visibility_from_item(item);
  });
  connect(layer_list_, &QListWidget::customContextMenuRequested, this,
          [this](const QPoint& position) { show_layer_context_menu(position); });
  add_layer_thumbnail_size_menu(nullptr);
  add_layer_thumbnail_bounds_actions(nullptr);
  connect(layer_list_->model(), &QAbstractItemModel::rowsMoved, this, [this] {
    if (updating_layer_list_) {
      return;
    }
    if (const auto* list = dynamic_cast<const LayerListWidget*>(layer_list_); list != nullptr && list->drop_in_progress()) {
      return;
    }
    QTimer::singleShot(0, this, [this] { reorder_layers_from_list(); });
  });

  // One compact row (Photoshop-style): the blend combo hugs its longest mode
  // name and Opacity/Fill are prefixed spin boxes with the toolbar popup
  // slider, so the panel spends one line here instead of three. When the
  // stack is narrower than that line, the combo narrows first (GitHub issue
  // 693). Once it is down to its minimum, Opacity and Fill drop their prefixes
  // (the 693 follow-up). Only a row that is too wide even then wraps Opacity
  // and Fill, prefixes shown, onto a second line instead of raising the dock's
  // minimum width, and Fill onto a third in a narrower column (GitHub issue
  // 199). No extra side insets: the panel margin alone places the row.
  auto* blend_opacity_row = new WrappingControlRowLayout(6);
  auto* blend_combo = new PopupAwareComboBox(layers_panel);
  blend_combo_ = blend_combo;
  add_blend_mode_items(blend_combo_);
  blend_combo_->setObjectName(QStringLiteral("layerBlendModeCombo"));
  blend_combo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bind_tooltip(blend_combo_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Blend mode"));
  // The box narrows before the row wraps (GitHub issue 693); the open list keeps every
  // mode name whole whatever the box's width.
  fit_combo_popup_to_entries(*blend_combo_);
  blend_opacity_row->addWidget(blend_combo_);
  blend_opacity_row->set_shrink_widget(blend_combo_);
  connect(blend_combo_, &QComboBox::currentIndexChanged, this, [this](int index) { set_active_layer_blend(index); });
  // The open list previews the highlighted mode on the canvas (GitHub issue 367).
  blend_combo->popup_shown = [this] { begin_layer_blend_preview(); };
  blend_combo->popup_hidden = [this] { end_layer_blend_preview(); };
  connect(blend_combo_, &QComboBox::highlighted, this, [this](int index) { preview_layer_blend(index); });
  register_document_widget(blend_combo_);

  opacity_spin_ = new OpacitySpinBox(layers_panel);  // also takes an exact alpha, #FE (GitHub issue 891)
  opacity_spin_->setObjectName(QStringLiteral("layerOpacitySpin"));
  // The prefix is the field's label. The row drops it, with Fill's, before it would wrap
  // (GitHub issue 693 follow-up); the tooltip names the field either way.
  set_toolbar_spinbox_prefix(opacity_spin_, tr("Opacity: "));
  bind_tooltip(opacity_spin_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "Opacity. For an exact alpha, type it in hex: #FE is 254 of 255"));
  // Opacity and Fill share the line's spare width, so the row ends at the panel's right
  // edge (issue 680 follow-up): their measured width is a minimum here, not fixed.
  opacity_spin_->setProperty(kToolbarSpinboxStretchProperty, true);
  configure_toolbar_spinbox(opacity_spin_, 52);
  install_prefix_scrub(opacity_spin_);  // drag "Opacity:" to scrub (GitHub issue 46)
  blend_opacity_row->addWidget(opacity_spin_);
  blend_opacity_row->add_grow_widget(opacity_spin_);
  connect(opacity_spin_, &OpacitySpinBox::opacity_changed, this,
          [this](OpacityValue value) { set_active_layer_opacity(value); });
  connect(opacity_spin_, &QSpinBox::editingFinished, this, [this] { finish_pending_layer_opacity_edit(); });
  register_document_widget(opacity_spin_);

  fill_opacity_spin_ = new QSpinBox(layers_panel);
  fill_opacity_spin_->setObjectName(QStringLiteral("layerFillOpacitySpin"));
  fill_opacity_spin_->setRange(0, 100);
  fill_opacity_spin_->setValue(100);
  set_toolbar_spinbox_prefix(fill_opacity_spin_, tr("Fill: "));
  bind_tooltip(fill_opacity_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Fill"));
  fill_opacity_spin_->setSuffix(percent_suffix());
  fill_opacity_spin_->setProperty(kToolbarSpinboxStretchProperty, true);
  configure_toolbar_spinbox(fill_opacity_spin_, 52);
  install_prefix_scrub(fill_opacity_spin_);
  blend_opacity_row->addWidget(fill_opacity_spin_);
  blend_opacity_row->add_grow_widget(fill_opacity_spin_);
  connect(fill_opacity_spin_, &QSpinBox::valueChanged, this,
          [this](int value) { set_active_layer_fill_opacity(value); });
  connect(fill_opacity_spin_, &QSpinBox::editingFinished, this,
          [this] { finish_pending_layer_fill_opacity_edit(); });
  register_document_widget(fill_opacity_spin_);
  // Customize Layers Panel's "Show Fill field" (issue 680 follow-up): hidden, it is no part of
  // the row, so the blend mode and Opacity share a line in a narrower panel.
  fill_opacity_spin_->setVisible(layer_row_options_.show_fill);
  register_retranslation([this] {
    if (opacity_spin_ == nullptr || fill_opacity_spin_ == nullptr) {
      return;
    }
    // The new labels show only while the row has not dropped them; the row measures both
    // states again on its next layout and drops or restores them for the new widths.
    set_toolbar_spinbox_prefix(opacity_spin_, tr("Opacity: "));
    set_toolbar_spinbox_prefix(fill_opacity_spin_, tr("Fill: "));
    // Re-measures the minimum width for the translated prefixes; the popup
    // install inside is a guarded no-op on repeat calls.
    configure_toolbar_spinbox(opacity_spin_, 52);
    configure_toolbar_spinbox(fill_opacity_spin_, 52);
    // A dropped label changes no width of the box itself, so ask for the layout.
    opacity_spin_->updateGeometry();
    // Deferred so the blend combo's own retranslation (which can change its
    // minimum width) lands before the stack minimum is re-measured.
    QTimer::singleShot(0, this, [this] { update_right_dock_minimum_width(); });
  });
  layers_layout->addLayout(blend_opacity_row);

  // Left-packed row: the label, buttons, and filter hug the left edge with the
  // filter absorbing the leftover width (a grid here split the extra space
  // across its columns and stranded the buttons mid-panel). Flush with the
  // panel margin like the blend row, so the filter's right edge tracks the
  // layer list's. In a narrow column the filter wraps onto a line of its own
  // (GitHub issue 199).
  auto* lock_row = new WrappingControlRowLayout(6);
  auto* lock_group = new QHBoxLayout();
  lock_group->setContentsMargins(0, 0, 0, 0);
  lock_group->setSpacing(6);
  auto* lock_label = new QLabel(tr("Lock"), layers_panel);
  bind_widget_text(lock_label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Lock"));
  lock_group->addWidget(lock_label);
  auto* lock_controls = new QHBoxLayout();
  lock_controls->setContentsMargins(0, 0, 0, 0);
  lock_controls->setSpacing(4);
  const auto make_lock_button = [this, layers_panel](const QString& object_name, const QString& icon_key,
                                                     const QString& tooltip, LayerLockFlags flag) {
    auto* button = new QToolButton(layers_panel);
    button->setObjectName(object_name);
    button->setProperty("layerLockControl", true);
    button->setCheckable(true);
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setIcon(layer_lock_icon(icon_key, &ThemePalette::icon_ink));
    button->setIconSize(QSize(16, 16));
    button->setToolTip(tooltip);
    button->setFixedSize(24, 24);
    connect(button, &QToolButton::toggled, this, [this, flag](bool checked) {
      set_active_layer_lock_flag(flag, checked);
    });
    register_document_widget(button);
    return button;
  };
  lock_transparent_pixels_button_ =
      make_lock_button(QStringLiteral("layerLockTransparentButton"), QStringLiteral("transparent"),
                       tr("Lock transparent pixels"), kLayerLockTransparentPixels);
  lock_image_pixels_button_ =
      make_lock_button(QStringLiteral("layerLockPixelsButton"), QStringLiteral("pixels"),
                       tr("Lock image pixels"), kLayerLockImagePixels);
  lock_position_button_ =
      make_lock_button(QStringLiteral("layerLockPositionButton"), QStringLiteral("position"),
                       tr("Lock position"), kLayerLockPosition);
  lock_all_button_ = new QToolButton(layers_panel);
  lock_all_button_->setObjectName(QStringLiteral("layerLockAllButton"));
  lock_all_button_->setProperty("layerLockControl", true);
  lock_all_button_->setCheckable(true);
  lock_all_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  lock_all_button_->setIcon(layer_lock_icon(QStringLiteral("all"), &ThemePalette::icon_ink));
  lock_all_button_->setIconSize(QSize(16, 16));
  bind_tooltip(lock_all_button_, QT_TR_NOOP("Lock all"));
  lock_all_button_->setFixedSize(24, 24);
  connect(lock_all_button_, &QToolButton::toggled, this, [this](bool checked) { set_active_layer_lock_all(checked); });
  register_document_widget(lock_all_button_);
  lock_controls->addWidget(lock_transparent_pixels_button_);
  lock_controls->addWidget(lock_image_pixels_button_);
  lock_controls->addWidget(lock_position_button_);
  lock_controls->addWidget(lock_all_button_);
  layer_name_filter_edit_ = new QLineEdit(layers_panel);
  layer_name_filter_edit_->setObjectName(QStringLiteral("layerNameFilterEdit"));
  layer_name_filter_edit_->setClearButtonEnabled(true);
  layer_name_filter_edit_->setFixedHeight(24);
  bind_widget_text(layer_name_filter_edit_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Filter layers by name..."));
  connect(layer_name_filter_edit_, &QLineEdit::textChanged, this, [this] { refresh_layer_list(); });
  register_document_widget(layer_name_filter_edit_);
  // The filter menu button (GitHub issue 671) and its clear button follow the name field in
  // one stretch item, so all three wrap together onto the second line of a narrow column; the
  // clear button shows only while a criterion is ticked. Creation order is the tab order.
  auto* filter_group = new QHBoxLayout();
  filter_group->setContentsMargins(0, 0, 0, 0);
  filter_group->setSpacing(4);
  layer_filter_button_ = new QToolButton(layers_panel);
  layer_filter_button_->setObjectName(QStringLiteral("layerFilterButton"));
  layer_filter_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  layer_filter_button_->setIcon(layer_filter_icon());
  layer_filter_button_->setIconSize(QSize(16, 16));
  layer_filter_button_->setFixedSize(24, 24);
  bind_tooltip(layer_filter_button_, QT_TR_NOOP("Filter layers by type, properties, row color or selection"));
  connect(layer_filter_button_, &QToolButton::clicked, this, [this] { show_layer_filter_menu(); });
  register_document_widget(layer_filter_button_);
  layer_filter_clear_button_ = new QToolButton(layers_panel);
  layer_filter_clear_button_->setObjectName(QStringLiteral("layerFilterClearButton"));
  layer_filter_clear_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  layer_filter_clear_button_->setIcon(layer_filter_clear_icon());
  layer_filter_clear_button_->setIconSize(QSize(16, 16));
  layer_filter_clear_button_->setFixedSize(24, 24);
  bind_tooltip(layer_filter_clear_button_, QT_TR_NOOP("Clear the layer filter and show every layer"));
  connect(layer_filter_clear_button_, &QToolButton::clicked, this, [this] { clear_layer_list_filter(); });
  register_document_widget(layer_filter_clear_button_);
  layer_filter_clear_button_->hide();
  build_layer_filter_menu();
  filter_group->addWidget(layer_name_filter_edit_, 1);
  filter_group->addWidget(layer_filter_button_);
  filter_group->addWidget(layer_filter_clear_button_);
  lock_group->addLayout(lock_controls);
  lock_row->add_layout(lock_group);
  // Rides the otherwise-empty stretch space beside the lock buttons instead of
  // spending a panel row of its own, until that space drops under a few
  // characters' typing room.
  lock_row->add_layout(filter_group);
  lock_row->set_stretch_layout(filter_group, layer_name_filter_edit_, kLayerNameFilterMinimumWidth);
  layers_layout->addLayout(lock_row);
  layers_layout->addWidget(layer_list_, 1);

  // One row of full-width buttons at 5 px spacing is the row the column opens
  // to fit. A narrower column narrows them at 3 px spacing, then wraps them one
  // button at a time (GitHub issues 199 and 213).
  auto* layer_buttons = new WrappingButtonRowLayout(5, 3);
  auto* add_button = new QPushButton(layers_panel);
  auto* add_folder_button = new QPushButton(layers_panel);
  auto* adjustment_button = new QToolButton(layers_panel);
  layer_styles_button_ = new QToolButton(layers_panel);
  auto* styles_button = layer_styles_button_;
  add_layer_mask_button_ = new QPushButton(layers_panel);
  auto* add_mask_button = add_layer_mask_button_;
  auto* duplicate_button = new QPushButton(layers_panel);
  // Link Layers / Unlink Layers (GitHub issue 656): optional, shown by the Adobe Photoshop preset.
  layer_link_button_ = new QPushButton(layers_panel);
  auto* link_button = layer_link_button_;
  // Hidden until the footer menu or Customize Tool Palette shows them (GitHub issue 470).
  auto* move_up_button = new QPushButton(layers_panel);
  auto* move_down_button = new QPushButton(layers_panel);
  auto* merge_down_button = new QPushButton(layers_panel);
  // Hidden by default too (GitHub issue 539): the Layer menu's Merge Visible and Rasterize.
  auto* merge_visible_button = new QPushButton(layers_panel);
  // A menu button like Layer Styles: a click opens the rasterize commands (issue 539 follow-up).
  auto* rasterize_button = new QToolButton(layers_panel);
  auto* animation_button = new QPushButton(layers_panel);
  auto* delete_button = new QPushButton(layers_panel);
  add_button->setObjectName(QStringLiteral("layerNewButton"));
  adjustment_button->setObjectName(QStringLiteral("layerNewAdjustmentButton"));
  styles_button->setObjectName(QStringLiteral("layerStylesButton"));
  add_folder_button->setObjectName(QStringLiteral("layerNewFolderButton"));
  add_mask_button->setObjectName(QStringLiteral("layerAddMaskButton"));
  duplicate_button->setObjectName(QStringLiteral("layerDuplicateButton"));
  link_button->setObjectName(QStringLiteral("layerLinkButton"));
  move_up_button->setObjectName(QStringLiteral("layerMoveUpButton"));
  move_down_button->setObjectName(QStringLiteral("layerMoveDownButton"));
  merge_down_button->setObjectName(QStringLiteral("layerMergeDownButton"));
  merge_visible_button->setObjectName(QStringLiteral("layerMergeVisibleButton"));
  rasterize_button->setObjectName(QStringLiteral("layerRasterizeButton"));
  animation_button->setObjectName(QStringLiteral("layerAnimationButton"));
  delete_button->setObjectName(QStringLiteral("layerDeleteButton"));
  add_button->setIcon(simple_icon(QStringLiteral("new")));
  add_folder_button->setIcon(simple_icon(QStringLiteral("dir"), QColor(245, 205, 105)));
  adjustment_button->setIcon(simple_icon(QStringLiteral("ADJ"), QColor(190, 220, 255)));
  // The same fx art as the layer-row badge, so the button and the badge read as one feature.
  styles_button->setIcon(simple_icon(QStringLiteral("badge-fx")));
  add_mask_button->setIcon(simple_icon(QStringLiteral("mask"), QColor(210, 220, 230)));
  duplicate_button->setIcon(simple_icon(QStringLiteral("dup")));
  link_button->setIcon(simple_icon(QStringLiteral("link")));
  move_up_button->setIcon(simple_icon(QStringLiteral("layer-up")));
  move_down_button->setIcon(simple_icon(QStringLiteral("layer-down")));
  merge_down_button->setIcon(simple_icon(QStringLiteral("merge-down")));
  merge_visible_button->setIcon(simple_icon(QStringLiteral("merge-visible")));
  rasterize_button->setIcon(simple_icon(QStringLiteral("rasterize")));
  animation_button->setIcon(simple_icon(QStringLiteral("film")));
  delete_button->setIcon(simple_icon(QStringLiteral("trash")));
  const auto apply_new_layer_tooltip = [add_button] {
    add_button->setToolTip(tr("New Layer") + QLatin1Char('\n') +
                           resolve_modifier_names(tr("%ALT%-click to open the New Layer dialog")) +
                           QLatin1Char('\n') +
                           resolve_modifier_names(tr("%CTRL%-click to add the layer below the current one")));
  };
  apply_new_layer_tooltip();
  register_retranslation(apply_new_layer_tooltip);
  bind_tooltip(add_folder_button, QT_TR_NOOP("New Folder"));
  bind_tooltip(adjustment_button, QT_TR_NOOP("New Fill or Adjustment Layer"));
  bind_tooltip(styles_button, QT_TR_NOOP("Layer Styles"));
  // The modifier names differ on macOS (resolve_modifier_names), so this tooltip is set by a
  // callback rather than bound.
  const auto apply_add_mask_tooltip = [add_mask_button] {
    add_mask_button->setToolTip(
        tr("Add Layer Mask") + QLatin1Char('\n') +
        resolve_modifier_names(tr("%ALT%-click to hide the layer or the selection")) + QLatin1Char('\n') +
        resolve_modifier_names(tr("%CTRL%-click to add a vector mask")));
  };
  apply_add_mask_tooltip();
  register_retranslation(apply_add_mask_tooltip);
  bind_tooltip(duplicate_button, QT_TR_NOOP("Duplicate Layer"));
  // refresh_layer_link_action_states names Unlink Layers when the button would unlink.
  link_button->setToolTip(tr("Link Layers"));
  register_retranslation([this] { refresh_layer_link_action_states(); });
  const auto apply_arrange_tooltips = [move_up_button, move_down_button, merge_down_button] {
    const auto lines = [](const QString& name, const QString& shift, const QString& alt) {
      return name + QLatin1Char('\n') + shift + QLatin1Char('\n') + resolve_modifier_names(alt);
    };
    move_up_button->setToolTip(lines(tr("Move Layer Up"), tr("Shift-click to bring it to the front"),
                                     tr("%ALT%-click to move it out of its folder, above it")));
    move_down_button->setToolTip(lines(tr("Move Layer Down"), tr("Shift-click to send it to the back"),
                                       tr("%ALT%-click to move it out of its folder, below it")));
    merge_down_button->setToolTip(lines(tr("Merge Down"), tr("Shift-click to merge the visible layers"),
                                        tr("%ALT%-click to merge the visible layers into a new layer")));
  };
  apply_arrange_tooltips();
  register_retranslation(apply_arrange_tooltips);
  bind_tooltip(merge_visible_button, QT_TR_NOOP("Merge Visible"));
  bind_tooltip(rasterize_button, QT_TR_NOOP("Rasterize Layer"));
  bind_tooltip(animation_button, QT_TR_NOOP("Animation Preview"));
  bind_tooltip(delete_button, QT_TR_NOOP("Delete Layer"));
  for (auto* button : {add_button, add_folder_button, add_mask_button, duplicate_button, link_button, move_up_button,
                       move_down_button, merge_down_button, merge_visible_button, animation_button, delete_button}) {
    button->setProperty("layerActionButton", true);
    button->setIconSize(QSize(24, 24));
    button->setFixedSize(38, 34);
    // Panel buttons never take keyboard focus (the Channels/Paths panel rule):
    // a focused button would swallow canvas keys after a click.
    button->setFocusPolicy(Qt::NoFocus);
  }
  add_button->setProperty("layerDropAction", QStringLiteral("duplicate"));
  add_folder_button->setProperty("layerDropAction", QStringLiteral("folder"));
  duplicate_button->setProperty("layerDropAction", QStringLiteral("duplicate"));
  delete_button->setProperty("layerDropAction", QStringLiteral("delete"));
  for (auto* button : {add_button, add_folder_button, duplicate_button, delete_button}) {
    button->setAcceptDrops(true);
    button->installEventFilter(this);
  }
  for (auto* button : {adjustment_button, styles_button, rasterize_button}) {
    button->setProperty("layerActionButton", true);
    button->setIconSize(QSize(24, 24));
    button->setFixedSize(38, 34);
    button->setFocusPolicy(Qt::NoFocus);
    button->setPopupMode(QToolButton::InstantPopup);
  }
  auto* adjustment_button_menu = new QMenu(adjustment_button);
  adjustment_button_menu->setObjectName(QStringLiteral("layerNewAdjustmentButtonMenu"));
  // The fill layers first, then the adjustments, built by the same functions as Layer > New
  // Fill Layer and Layer > New Adjustment Layer, so a new kind lands in both (GitHub issue 252).
  populate_new_fill_layer_menu(adjustment_button_menu);
  adjustment_button_menu->addSeparator();
  populate_new_adjustment_layer_menu(adjustment_button_menu);
  // Each entry shows its icon (GitHub issue 803): a fill tile, or the symbol the new adjustment
  // layer's thumbnail will show.
  show_menu_action_icons(adjustment_button_menu);
  adjustment_button->setMenu(adjustment_button_menu);
  // GitHub issue 94: the effects are reachable from the footer, not only from a
  // row's double-click or context menu. Every entry opens the one Layer Style
  // dialog; an effect entry opens it on that effect, turned on.
  auto* styles_button_menu = new QMenu(styles_button);
  styles_button_menu->setObjectName(QStringLiteral("layerStylesButtonMenu"));
  // Style Presets... first (GitHub issue 756): the saved and imported styles were hard to find.
  if (layer_style_presets_action_ != nullptr) {
    styles_button_menu->addAction(layer_style_presets_action_);
    styles_button_menu->addSeparator();
  }
  if (layer_blending_options_action_ != nullptr) {
    styles_button_menu->addAction(layer_blending_options_action_);
    styles_button_menu->addSeparator();
  }
  const auto add_effect_entry = [&](const char* text, const char* object_name, LayerStyleEffect effect) {
    auto* action = styles_button_menu->addAction(layer_style_effect_menu_icon(effect), QString());
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    connect(action, &QAction::triggered, this, [this, effect] { edit_active_layer_style(effect); });
  };
  add_effect_entry(QT_TR_NOOP("Bevel && Emboss..."), "layerStylesBevelEmbossAction", LayerStyleEffect::BevelEmboss);
  add_effect_entry(QT_TR_NOOP("Stroke..."), "layerStylesStrokeAction", LayerStyleEffect::Stroke);
  add_effect_entry(QT_TR_NOOP("Inner Shadow..."), "layerStylesInnerShadowAction", LayerStyleEffect::InnerShadow);
  add_effect_entry(QT_TR_NOOP("Inner Glow..."), "layerStylesInnerGlowAction", LayerStyleEffect::InnerGlow);
  add_effect_entry(QT_TR_NOOP("Satin..."), "layerStylesSatinAction", LayerStyleEffect::Satin);
  add_effect_entry(QT_TR_NOOP("Color Overlay..."), "layerStylesColorOverlayAction", LayerStyleEffect::ColorOverlay);
  add_effect_entry(QT_TR_NOOP("Gradient Overlay..."), "layerStylesGradientOverlayAction",
                   LayerStyleEffect::GradientOverlay);
  add_effect_entry(QT_TR_NOOP("Pattern Overlay..."), "layerStylesPatternOverlayAction",
                   LayerStyleEffect::PatternOverlay);
  add_effect_entry(QT_TR_NOOP("Outer Glow..."), "layerStylesOuterGlowAction", LayerStyleEffect::OuterGlow);
  add_effect_entry(QT_TR_NOOP("Drop Shadow..."), "layerStylesDropShadowAction", LayerStyleEffect::DropShadow);
  // Every entry shows its icon (GitHub issue 803). Style Presets... and Edit Layer Styles... are
  // the Layer menu's actions, so theirs show only while this menu is open.
  show_menu_action_icons(styles_button_menu);
  // The shared Edit Layer Styles... action is also gated by the layer context
  // menu; give it this button's state while this menu is open.
  connect(styles_button_menu, &QMenu::aboutToShow, this, [this] {
    if (layer_blending_options_action_ != nullptr) {
      layer_blending_options_action_->setEnabled(can_edit_layer_styles());
    }
    if (layer_style_presets_action_ != nullptr) {
      layer_style_presets_action_->setEnabled(can_edit_layer_styles());
    }
  });
  styles_button->setMenu(styles_button_menu);
  // GitHub issue 539 follow-up: Rasterize opens its menu on a click, as Layer Styles and New
  // Fill or Adjustment Layer do (a press-and-hold menu behind a click that rasterized read as a
  // button whose menu never opened). The entries are the shared rasterize actions, so shortcuts
  // and enabled state follow the Layer menu. Trace Image to Shapes goes the other way (pixels to
  // shapes) and stays in Layer > New and the row menu (Seth, October 31, 2026). The menu bar and
  // the row menu hide those actions' icons (hide_menu_action_icons); this menu shows them while
  // it is open (show_menu_action_icons).
  auto* rasterize_button_menu = new QMenu(rasterize_button);
  rasterize_button_menu->setObjectName(QStringLiteral("layerRasterizeButtonMenu"));
  const QList<QAction*> rasterize_actions{layer_rasterize_action_, layer_rasterize_layer_style_action_};
  for (auto* action : rasterize_actions) {
    if (action != nullptr) {
      rasterize_button_menu->addAction(action);
    }
  }
  show_menu_action_icons(rasterize_button_menu);
  rasterize_button->setMenu(rasterize_button_menu);
  layer_buttons->addWidget(add_button);
  layer_buttons->addWidget(add_folder_button);
  layer_buttons->addWidget(adjustment_button);
  layer_buttons->addWidget(styles_button);
  layer_buttons->addWidget(add_mask_button);
  layer_buttons->addWidget(duplicate_button);
  layer_buttons->addWidget(link_button);
  layer_buttons->addWidget(move_up_button);
  layer_buttons->addWidget(move_down_button);
  layer_buttons->addWidget(merge_down_button);
  layer_buttons->addWidget(merge_visible_button);
  layer_buttons->addWidget(rasterize_button);
  layer_buttons->addWidget(animation_button);
  layer_buttons->addWidget(delete_button);
  layers_layout->addLayout(layer_buttons);
  layer_footer_layout_ = layer_buttons;
  // Alt-click opens the New Layer dialog (#408) and adds a hiding mask (#400); Ctrl-click
  // (Command-click on macOS) adds the new layer below the current one (#467).
  record_click_modifiers(add_button);
  record_click_modifiers(add_mask_button);
  connect(add_button, &QPushButton::clicked, this, [this, add_button] {
    const auto modifiers = take_click_modifiers(add_button);
    if ((modifiers & Qt::AltModifier) != 0) {
      add_layer_with_dialog();
    } else {
      add_layer(nullptr, (modifiers & Qt::ControlModifier) != 0);
    }
  });
  // Shift-click moves to the top or bottom of the folder, Alt-click out of it (#470).
  for (auto* button : {move_up_button, move_down_button, merge_down_button}) {
    record_click_modifiers(button);
  }
  const auto connect_move_button = [this](QPushButton* button, bool up) {
    connect(button, &QPushButton::clicked, this, [this, button, up] {
      const auto modifiers = take_click_modifiers(button);
      if ((modifiers & Qt::AltModifier) != 0) {
        move_selected_layers_out_of_folder(up);
      } else if ((modifiers & Qt::ShiftModifier) != 0) {
        arrange_selected_layers_to_end(up);
      } else {
        move_active_layer(up ? 1 : -1);
      }
    });
  };
  connect_move_button(move_up_button, true);
  connect_move_button(move_down_button, false);
  // Shift-click is Merge Visible, Alt-click Merge Visible to New Layer (Photoshop's Ctrl+Alt+Shift+E).
  connect(merge_down_button, &QPushButton::clicked, this, [this, merge_down_button] {
    const auto modifiers = take_click_modifiers(merge_down_button);
    if ((modifiers & Qt::AltModifier) != 0) {
      merge_visible_to_new_layer();
    } else if ((modifiers & Qt::ShiftModifier) != 0) {
      merge_visible_layers();
    } else {
      merge_down();
    }
  });
  // Merge Visible runs the Layer menu's action and follows its enabled state
  // (refresh_merge_visible_action_state), so the button is off whenever the command is (GitHub
  // issue 539).
  const auto follow_action = [](QPushButton* button, QAction* action) {
    if (action == nullptr) {
      button->setEnabled(false);
      return;
    }
    button->setEnabled(action->isEnabled());
    QObject::connect(action, &QAction::changed, button, [button, action] { button->setEnabled(action->isEnabled()); });
    QObject::connect(button, &QPushButton::clicked, action, [action] {
      if (action->isEnabled()) {
        action->trigger();
      }
    });
  };
  follow_action(merge_visible_button, layer_merge_visible_layers_action_);
  // The Rasterize menu button is on while either of its entries is, so it is off over a plain
  // pixel layer.
  const auto refresh_rasterize_button = [rasterize_button, rasterize_actions] {
    rasterize_button->setEnabled(std::any_of(rasterize_actions.begin(), rasterize_actions.end(),
                                             [](const QAction* action) { return action != nullptr && action->isEnabled(); }));
  };
  for (auto* action : rasterize_actions) {
    if (action != nullptr) {
      connect(action, &QAction::changed, rasterize_button, refresh_rasterize_button);
    }
  }
  refresh_rasterize_button();
  connect(add_folder_button, &QPushButton::clicked, this, [this] { create_layer_folder(); });
  // Ctrl-click (Command-click on macOS) adds a vector mask instead, Ctrl+Alt a hide-all one (#447).
  connect(add_mask_button, &QPushButton::clicked, this, [this, add_mask_button] {
    const auto modifiers = take_click_modifiers(add_mask_button);
    const bool hide_all = (modifiers & Qt::AltModifier) != 0;
    if ((modifiers & Qt::ControlModifier) != 0) {
      add_vector_mask(hide_all, false);
    } else {
      add_layer_mask(hide_all);
    }
  });
  connect(duplicate_button, &QPushButton::clicked, this, [this] { duplicate_active_layer(); });
  connect(link_button, &QPushButton::clicked, this, [this] { toggle_selected_layers_link(); });
  // Not a document widget: refresh_layer_link_action_states owns its enabled state.
  link_button->setEnabled(false);
  connect(animation_button, &QPushButton::clicked, this, [this] { toggle_animation_preview_window(); });
  connect(delete_button, &QPushButton::clicked, this, [this] { delete_from_layers_panel(); });
  for (auto* widget : {static_cast<QWidget*>(add_button), static_cast<QWidget*>(add_folder_button),
                       static_cast<QWidget*>(adjustment_button), static_cast<QWidget*>(duplicate_button),
                       static_cast<QWidget*>(move_up_button), static_cast<QWidget*>(move_down_button),
                       static_cast<QWidget*>(merge_down_button),
                       static_cast<QWidget*>(animation_button), static_cast<QWidget*>(delete_button)}) {
    register_document_widget(widget);
  }
  // Not document widgets: their enabled state also depends on the layer
  // selection, so refresh_add_layer_mask_button_state and
  // refresh_layer_styles_button_state own it.
  add_mask_button->setEnabled(false);
  styles_button->setEnabled(false);
  // Customize Tool Palette's Layers buttons (GitHub issue 199): each button by its permanent
  // id and its tooltip's name; a right-click on any of them opens the show/hide menu.
  layer_footer_buttons_ = {{"new_layer", add_button, QT_TR_NOOP("New Layer")},
                           {"new_folder", add_folder_button, QT_TR_NOOP("New Folder")},
                           {"new_adjustment", adjustment_button, QT_TR_NOOP("New Fill or Adjustment Layer")},
                           {"layer_styles", styles_button, QT_TR_NOOP("Layer Styles")},
                           {"add_mask", add_mask_button, QT_TR_NOOP("Add Layer Mask")},
                           {"duplicate", duplicate_button, QT_TR_NOOP("Duplicate Layer")},
                           {"link", link_button, QT_TR_NOOP("Link Layers")},
                           {"move_up", move_up_button, QT_TR_NOOP("Move Layer Up")},
                           {"move_down", move_down_button, QT_TR_NOOP("Move Layer Down")},
                           {"merge_down", merge_down_button, QT_TR_NOOP("Merge Down")},
                           {"merge_visible", merge_visible_button, QT_TR_NOOP("Merge Visible")},
                           {"rasterize", rasterize_button, QT_TR_NOOP("Rasterize Layer")},
                           {"animation", animation_button, QT_TR_NOOP("Animation Preview")},
                           {"delete", delete_button, QT_TR_NOOP("Delete Layer")}};
  for (const auto& footer : layer_footer_buttons_) {
    auto* button = footer.button;
    button->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(button, &QWidget::customContextMenuRequested, this,
            [this, button](const QPoint& position) { show_layer_footer_menu(button->mapToGlobal(position)); });
  }
  apply_layer_footer_icon_size(stored_layer_footer_icon_size());
  apply_layer_footer_visibility();

  // The Layers panel settings gear at the right end of its title row, as the Color panel's
  // sits in its row (GitHub issue 511): Customize Layers Panel... (Customize Tool Palette on
  // its Layers Panel tab, issue 538), then the thumbnails' Thumbnail Size and Thumbnail Display
  // submenus, sharing their actions with the thumbnail menus.
  auto* layers_settings_button = new QToolButton(layers_panel);
  layers_settings_button->setObjectName(QStringLiteral("layersPanelSettingsButton"));
  layers_settings_button->setIcon(simple_icon(QStringLiteral("gear")));
  layers_settings_button->setIconSize(QSize(14, 14));
  layers_settings_button->setFixedSize(18, 18);
  layers_settings_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  layers_settings_button->setPopupMode(QToolButton::InstantPopup);
  layers_settings_button->setFocusPolicy(Qt::NoFocus);
  const auto apply_layers_settings_tooltip = [layers_settings_button] {
    layers_settings_button->setToolTip(tr("Layers panel settings"));
    layers_settings_button->setAccessibleName(layers_settings_button->toolTip());
  };
  apply_layers_settings_tooltip();
  register_retranslation(apply_layers_settings_tooltip);
  auto* layers_settings_menu = new QMenu(layers_settings_button);
  layers_settings_menu->setObjectName(QStringLiteral("layersPanelSettingsMenu"));
  auto* customize_layer_buttons = layers_settings_menu->addAction(QString());
  customize_layer_buttons->setObjectName(QStringLiteral("layersPanelCustomizeButtonsAction"));
  customize_layer_buttons->setMenuRole(QAction::NoRole);
  bind_action_text(customize_layer_buttons, QT_TR_NOOP("Customize Layers Panel..."));
  // After the menu closes: the dialog runs its own loop.
  connect(customize_layer_buttons, &QAction::triggered, this, [this] {
    QTimer::singleShot(0, this, [this] { show_tool_palette_customization(ToolPaletteCustomizeTab::LayerButtons); });
  });
  add_layer_thumbnail_view_menus(layers_settings_menu);
  // Preferences may have changed the thumbnail settings since the menu last opened.
  connect(layers_settings_menu, &QMenu::aboutToShow, this, [this] {
    add_layer_thumbnail_size_menu(nullptr);
    add_layer_thumbnail_bounds_actions(nullptr);
  });
  layers_settings_button->setMenu(layers_settings_menu);

  tab_specs.push_back(PanelSpec{.id = QStringLiteral("layersDock"),
                                .object_prefix = QStringLiteral("layers"),
                                .title = tr("Layers"),
                                .content = layers_panel,
                                .expanded_minimum_height = 300,
                                .header_widget = layers_settings_button});

  channel_panel_ = new ChannelPanel(this);
  tab_specs.push_back(PanelSpec{.id = QStringLiteral("channelsDock"),
                                .object_prefix = QStringLiteral("channels"),
                                .title = tr("Channels"),
                                .content = channel_panel_,
                                .expanded_minimum_height = 190});

  const auto make_channel_action = [this](QAction*& target, const char* text, const char* object_name,
                                          const char* hotkey_id, auto callback) {
    target = new QAction(tr(text), this);
    target->setObjectName(QLatin1String(object_name));
    bind_action_text(target, text);
    register_hotkey(target, QLatin1String(hotkey_id), QKeySequence(), QStringLiteral("channels"));
    register_document_action(target);
    connect(target, &QAction::triggered, this, callback);
  };
  make_channel_action(channel_new_action_, QT_TR_NOOP("New Channel"), "channelNewAction", "channel.new",
                      [this] { create_alpha_channel(); });
  make_channel_action(channel_save_selection_action_, QT_TR_NOOP("Save Selection as Channel"),
                      "channelSaveSelectionAction", "channel.save_selection",
                      [this] { save_selection_as_channel(); });
  make_channel_action(channel_load_selection_action_, QT_TR_NOOP("Load Channel as Selection"),
                      "channelLoadSelectionAction", "channel.load_selection",
                      [this] { load_channel_as_selection(); });
  make_channel_action(channel_rename_action_, QT_TR_NOOP("Rename Channel"), "channelRenameAction", "channel.rename",
                      [this] { rename_active_channel(); });
  make_channel_action(channel_invert_action_, QT_TR_NOOP("Invert Channel"), "channelInvertAction", "channel.invert",
                      [this] { invert_active_channel(); });
  make_channel_action(channel_delete_action_, QT_TR_NOOP("Delete Channel"), "channelDeleteAction", "channel.delete",
                      [this] { delete_active_channel(); });
  make_channel_action(channel_new_layer_action_, QT_TR_NOOP("New Layer from Channel"), "channelNewLayerAction",
                      "channel.new_layer", [this] { new_layer_from_channel(false); });
  make_channel_action(channel_new_color_layer_action_, QT_TR_NOOP("New Layer from Channel Color"),
                      "channelNewColorLayerAction", "channel.new_color_layer", [this] { new_layer_from_channel(true); });
  channel_new_action_->setIcon(simple_icon(QStringLiteral("new")));
  channel_save_selection_action_->setIcon(simple_icon(QStringLiteral("channel-save-selection")));
  channel_load_selection_action_->setIcon(simple_icon(QStringLiteral("channel-load-selection")));
  channel_rename_action_->setIcon(simple_icon(QStringLiteral("RN")));
  channel_invert_action_->setIcon(simple_icon(QStringLiteral("inv")));
  channel_delete_action_->setIcon(simple_icon(QStringLiteral("trash")));
  channel_panel_->set_actions(channel_new_action_, channel_save_selection_action_,
                              channel_load_selection_action_, channel_rename_action_, channel_invert_action_,
                              channel_delete_action_);
  channel_panel_->set_layer_actions(channel_new_layer_action_, channel_new_color_layer_action_);
  channel_panel_->set_target_callback([this](ChannelPanel::RowKind kind, ChannelId id, bool overlay) {
    set_channel_edit_target(kind, id, overlay);
  });
  channel_panel_->set_load_selection_callback(
      [this](ChannelPanel::RowKind kind, ChannelId id, int operation) {
        load_channel_as_selection(kind, id, operation);
      });
  channel_panel_->set_reorder_callback(
      [this](std::vector<ChannelId> order) { reorder_channels_from_panel(std::move(order)); });
  channel_panel_->set_eye_callback([this](ChannelPanel::RowKind kind) { toggle_channel_eye(kind); });
  // Ctrl+2 shows the composite, Ctrl+3 to Ctrl+5 one color channel alone (Red, Green, Blue;
  // Cyan, Magenta, Yellow in CMYK Proof) and Ctrl+6 Black in CMYK Proof. On the window, so
  // they work whichever panel tab is in front.
  const std::array<const char*, 5> channel_view_texts{
      QT_TR_NOOP("Show Composite Channel"), QT_TR_NOOP("Show Red or Cyan Channel"),
      QT_TR_NOOP("Show Green or Magenta Channel"), QT_TR_NOOP("Show Blue or Yellow Channel"),
      QT_TR_NOOP("Show Black Channel")};
  const std::array<const char*, 5> channel_view_ids{"channel.view_composite", "channel.view_first",
                                                    "channel.view_second", "channel.view_third",
                                                    "channel.view_fourth"};
  const std::array<const char*, 5> channel_view_object_names{
      "channelViewCompositeAction", "channelViewFirstAction", "channelViewSecondAction", "channelViewThirdAction",
      "channelViewFourthAction"};
  for (std::size_t slot = 0; slot < channel_view_actions_.size(); ++slot) {
    auto* action = new QAction(tr(channel_view_texts[slot]), this);
    action->setObjectName(QLatin1String(channel_view_object_names[slot]));
    bind_action_text(action, channel_view_texts[slot]);
    register_hotkey(action, QLatin1String(channel_view_ids[slot]),
                    QKeySequence(QKeyCombination(Qt::ControlModifier,
                                                 static_cast<Qt::Key>(Qt::Key_2 + static_cast<int>(slot)))),
                    QStringLiteral("channels"));
    register_document_action(action);
    addAction(action);
    connect(action, &QAction::triggered, this, [this, slot] { show_channel_by_shortcut(static_cast<int>(slot)); });
    // The Channels rows show the key, a rebound one included.
    connect(action, &QAction::changed, this, [this] { refresh_channel_row_shortcuts(); });
    channel_view_actions_[slot] = action;
  }
  register_document_widget(channel_panel_);
  refresh_channel_panel();

  paths_panel_ = new PathsPanel(this);
  tab_specs.push_back(PanelSpec{.id = QStringLiteral("pathsDock"),
                                .object_prefix = QStringLiteral("paths"),
                                .title = tr("Paths"),
                                .content = paths_panel_,
                                .expanded_minimum_height = 190});

  const auto make_path_action = [this](QAction*& target, const char* text, const char* object_name,
                                       const char* hotkey_id, auto callback) {
    target = new QAction(tr(text), this);
    target->setObjectName(QLatin1String(object_name));
    bind_action_text(target, text);
    register_hotkey(target, QLatin1String(hotkey_id), QKeySequence(), QStringLiteral("paths"));
    register_document_action(target);
    connect(target, &QAction::triggered, this, callback);
  };
  make_path_action(path_new_action_, QT_TR_NOOP("New Path"), "pathNewAction", "path.new",
                   [this] { new_saved_path(); });
  make_path_action(path_fill_action_, QT_TR_NOOP("Fill Path"), "pathFillAction", "path.fill",
                   [this] { fill_active_path(); });
  make_path_action(path_stroke_action_, QT_TR_NOOP("Stroke Path"), "pathStrokeAction", "path.stroke",
                   [this] { stroke_active_path(); });
  make_path_action(path_make_selection_action_, QT_TR_NOOP("Make Selection"),
                   "pathMakeSelectionAction", "path.make_selection",
                   [this] { make_selection_from_path(); });
  make_path_action(path_from_selection_action_, QT_TR_NOOP("Make Work Path from Selection"),
                   "pathFromSelectionAction", "path.from_selection",
                   [this] { make_work_path_from_selection(); });
  make_path_action(path_duplicate_action_, QT_TR_NOOP("Duplicate Path"), "pathDuplicateAction",
                   "path.duplicate", [this] { duplicate_selected_path(); });
  make_path_action(path_clipping_action_, QT_TR_NOOP("Clipping Path"), "pathClippingAction",
                   "path.clipping", [this] { toggle_selected_path_clipping(); });
  path_clipping_action_->setCheckable(true);
  make_path_action(path_delete_action_, QT_TR_NOOP("Delete Path"), "pathDeleteAction", "path.delete",
                   [this] { delete_selected_path(); });
  path_new_action_->setIcon(simple_icon(QStringLiteral("new")));
  path_fill_action_->setIcon(simple_icon(QStringLiteral("fill")));
  path_stroke_action_->setIcon(simple_icon(QStringLiteral("stroke-path")));
  path_make_selection_action_->setIcon(simple_icon(QStringLiteral("channel-load-selection")));
  path_from_selection_action_->setIcon(simple_icon(QStringLiteral("channel-save-selection")));
  path_duplicate_action_->setIcon(simple_icon(QStringLiteral("dup")));
  path_delete_action_->setIcon(simple_icon(QStringLiteral("trash")));
  paths_panel_->set_actions(path_new_action_, path_fill_action_, path_stroke_action_,
                            path_make_selection_action_, path_from_selection_action_,
                            path_duplicate_action_, path_clipping_action_, path_delete_action_,
                            path_simplify_action_);
  paths_panel_->set_target_callback([this](PathsPanel::RowKind kind, DocumentPathId id) {
    handle_paths_panel_target(static_cast<int>(kind), id);
  });
  paths_panel_->set_deselect_callback([this] { handle_paths_panel_deselect(); });
  paths_panel_->set_command_refusals_provider([this] { return paths_panel_command_refusals(); });
  paths_panel_->set_rename_callback(
      [this](DocumentPathId id, QString name) { rename_document_path(id, name); });
  paths_panel_->set_save_work_path_callback([this] { save_work_path_as_named(); });
  paths_panel_->set_load_selection_callback([this](PathsPanel::RowKind kind, DocumentPathId id) {
    load_path_as_selection(static_cast<int>(kind), id);
  });
  paths_panel_->set_reorder_callback(
      [this](std::vector<DocumentPathId> order) { reorder_paths_from_panel(std::move(order)); });
  register_document_widget(paths_panel_);
  refresh_paths_panel();

  history_list_ = new QListWidget(this);
  history_list_->setObjectName(QStringLiteral("historyList"));
  // itemClicked (not currentRowChanged): the rebuild's programmatic
  // setCurrentRow must never trigger a jump, and keyboard focus moves stay
  // visual-only until the next rebuild re-asserts the current state.
  connect(history_list_, &QListWidget::itemClicked, this,
          [this](QListWidgetItem* item) { handle_history_row_clicked(item); });
  history_list_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(history_list_, &QListWidget::customContextMenuRequested, this,
          [this](const QPoint& position) { show_history_context_menu(position); });
  // Disabled while no document is open or a preview dialog holds the edit lock,
  // matching the undo/redo actions.
  register_document_widget(history_list_);
  auto* history_panel = new QWidget(this);
  history_panel->setObjectName(QStringLiteral("historyPanel"));
  auto* history_layout = new QVBoxLayout(history_panel);
  history_layout->setContentsMargins(0, 0, 0, 0);
  history_layout->setSpacing(0);
  history_layout->addWidget(history_list_);
  panel_specs.push_back(PanelSpec{.id = QStringLiteral("historyDock"),
                                  .object_prefix = QStringLiteral("history"),
                                  .title = tr("History"),
                                  .content = history_panel,
                                  .expanded_minimum_height = kHistoryDockExpandedMinimumHeight,
                                  .preferred_height = kHistoryDockPreferredHeight});

  auto* properties_scroll = new QScrollArea(this);
  properties_scroll->setObjectName(QStringLiteral("propertiesScrollArea"));
  properties_scroll->setFrameShape(QFrame::NoFrame);
  properties_scroll->setWidgetResizable(true);
  // Scrolls sideways only once the column is dragged narrower than the panel's
  // controls: the info rows wrap (local issue 025).
  properties_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  auto* properties_panel = new QWidget(properties_scroll);
  properties_panel->setObjectName(QStringLiteral("propertiesPanel"));
  auto* properties_layout = new QVBoxLayout(properties_panel);
  properties_layout->setContentsMargins(6, 6, 6, 6);
  properties_layout->setSpacing(4);
  const auto add_properties_label = [properties_panel, properties_layout](const QString& object_name) {
    auto* label = new QLabel(properties_panel);
    label->setObjectName(object_name);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    // After the size policy, which would drop the height-for-width flag wrapping sets.
    label->setWordWrap(true);
    label->hide();
    properties_layout->addWidget(label);
    return label;
  };
  document_info_label_ = new QLabel(properties_panel);
  document_info_label_->setObjectName(QStringLiteral("documentInfoLabel"));
  document_info_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  document_info_label_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  document_info_label_->setWordWrap(true);
  properties_layout->addWidget(document_info_label_);
  // The active document's file, below its summary (local-032): two documents with one
  // name are told apart by their folders.
  document_path_label_ = new DocumentPathLabel(properties_panel);
  properties_layout->addWidget(document_path_label_);
  active_layer_info_label_ = add_properties_label(QStringLiteral("activeLayerInfoLabel"));
  active_layer_geometry_label_ = add_properties_label(QStringLiteral("activeLayerGeometryLabel"));
  active_layer_mask_label_ = add_properties_label(QStringLiteral("activeLayerMaskLabel"));
  active_layer_adjustment_label_ = add_properties_label(QStringLiteral("activeLayerAdjustmentLabel"));
  active_layer_text_label_ = add_properties_label(QStringLiteral("activeLayerTextLabel"));
  active_layer_shape_label_ = add_properties_label(QStringLiteral("activeLayerShapeLabel"));

  // W / H of the active shape layer, one compact row like the options bar's
  // readouts (which share the same apply path and stay in sync with these),
  // then X / Y (GitHub #521): they also size and place the components Path Select
  // picked on a work path, saved path or vector mask.
  const auto shape_rows = build_properties_size_panel(
      properties_panel,
      {"propertiesShapeSizePanel", "propertiesShapeWidthSpin", "propertiesShapeLinkSizeButton",
       "propertiesShapeHeightSpin", "propertiesShapeXSpin", "propertiesShapeYSpin",
       QT_TR_NOOP("Width of the active shape"), QT_TR_NOOP("Keep the shape's width and height in proportion"),
       QT_TR_NOOP("Height of the active shape"), QT_TR_NOOP("Left edge of the active shape"),
       QT_TR_NOOP("Top edge of the active shape")});
  properties_shape_size_panel_ = shape_rows.panel;
  properties_shape_width_spin_ = shape_rows.width;
  properties_shape_height_spin_ = shape_rows.height;
  properties_shape_x_spin_ = shape_rows.x;
  properties_shape_y_spin_ = shape_rows.y;
  properties_shape_link_size_button_ = shape_rows.link;
  properties_layout->addWidget(properties_shape_size_panel_);
  connect(properties_shape_width_spin_, &QDoubleSpinBox::valueChanged, this,
          [this](double value) { handle_vector_shape_size_value_changed(true, value); });
  connect(properties_shape_height_spin_, &QDoubleSpinBox::valueChanged, this,
          [this](double value) { handle_vector_shape_size_value_changed(false, value); });
  for (auto* spin : {properties_shape_x_spin_, properties_shape_y_spin_}) {
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this] { schedule_vector_shape_size_apply(); });
  }
  // A scrub's release, Enter or leaving the field ends the size gesture (one undo step).
  for (auto* spin : {properties_shape_width_spin_, properties_shape_height_spin_, properties_shape_x_spin_,
                     properties_shape_y_spin_}) {
    connect(spin, &QAbstractSpinBox::editingFinished, this, [this] { finish_pending_shape_appearance_edit(); });
  }

  // The same rows for pixel, text and smart object layers and folders (GitHub issue 693):
  // the frame Free Transform would start on, edited through the same session.
  const auto layer_rows = build_properties_size_panel(
      properties_panel,
      {"propertiesLayerSizePanel", "propertiesLayerWidthSpin", "propertiesLayerLinkSizeButton",
       "propertiesLayerHeightSpin", "propertiesLayerXSpin", "propertiesLayerYSpin",
       QT_TR_NOOP("Width of the layer"), QT_TR_NOOP("Keep the layer's width and height in proportion"),
       QT_TR_NOOP("Height of the layer"), QT_TR_NOOP("Left edge of the layer"), QT_TR_NOOP("Top edge of the layer")});
  properties_layer_size_panel_ = layer_rows.panel;
  properties_layer_width_spin_ = layer_rows.width;
  properties_layer_height_spin_ = layer_rows.height;
  properties_layer_x_spin_ = layer_rows.x;
  properties_layer_y_spin_ = layer_rows.y;
  properties_layer_link_size_button_ = layer_rows.link;
  // A photo or a line of type is rarely meant to be squashed: proportions hold unless
  // the link is turned off.
  properties_layer_link_size_button_->setChecked(true);
  properties_layout->addWidget(properties_layer_size_panel_);
  connect(properties_layer_width_spin_, &QDoubleSpinBox::valueChanged, this,
          [this](double value) { handle_layer_size_value_changed(true, value); });
  connect(properties_layer_height_spin_, &QDoubleSpinBox::valueChanged, this,
          [this](double value) { handle_layer_size_value_changed(false, value); });
  for (auto* spin : {properties_layer_x_spin_, properties_layer_y_spin_}) {
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this] { schedule_layer_size_apply(false); });
  }

  // Live-shape rows (GitHub #521): a live rectangle's Radius, a live polygon's Sides and
  // Star inset, for the active shape layer or the one component Path Select picked.
  properties_live_shape_panel_ = new QWidget(properties_panel);
  properties_live_shape_panel_->setObjectName(QStringLiteral("propertiesLiveShapePanel"));
  properties_live_shape_panel_->hide();
  auto* live_rows = new QVBoxLayout(properties_live_shape_panel_);
  live_rows->setContentsMargins(0, 2, 0, 2);
  live_rows->setSpacing(4);
  const auto make_live_row = [this, live_rows](const char* object_name) {
    auto* row = new QWidget(properties_live_shape_panel_);
    row->setObjectName(QLatin1String(object_name));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    live_rows->addWidget(row);
    return std::pair{row, layout};
  };
  const auto add_live_label = [](QWidget* row, QHBoxLayout* layout, const char* source) {
    auto* label = new QLabel(row);
    bind_widget_text(label, source);
    layout->addWidget(label);
  };
  {
    auto [row, layout] = make_live_row("propertiesShapeRadiusRow");
    properties_shape_radius_row_ = row;
    add_live_label(row, layout, QT_TR_NOOP("Radius:"));
    properties_shape_radius_spin_ = new UnitSpinBox(SpinUnit::Pixels, row);
    properties_shape_radius_spin_->setObjectName(QStringLiteral("propertiesShapeRadiusSpin"));
    properties_shape_radius_spin_->setRange(0.0, 30000.0);
    properties_shape_radius_spin_->setDecimals(1);
    properties_shape_radius_spin_->setKeyboardTracking(false);
    // Its maximum follows the shape (refresh_properties_live_shape_panel, GitHub #824).
    properties_shape_radius_spin_->set_typed_value_clamps_to_maximum(true);
    properties_shape_radius_spin_->set_context_provider(document_unit_context_provider(true));
    register_ruler_unit_field(properties_shape_radius_spin_);
    // A live rectangle's corners, or a live polygon's Corner radius (GitHub #798).
    bind_tooltip(properties_shape_radius_spin_, QT_TR_NOOP("Rounds every corner by the same radius (0 = sharp corners)"));
    configure_dialog_spinbox(properties_shape_radius_spin_, 96);
    properties_shape_radius_spin_->setFixedWidth(96);
    layout->addWidget(properties_shape_radius_spin_);
    layout->addStretch(1);
    connect(properties_shape_radius_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_corner_radius = std::clamp(value, 0.0, live_polygon_edit_corner_radius_limit(params));
          return;
        }
        if (params.kind != LiveShapeKind::Rectangle && params.kind != LiveShapeKind::RoundedRectangle) {
          return;
        }
        const double limit = std::min(params.right - params.left, params.bottom - params.top) / 2.0;
        const double radius = std::clamp(value, 0.0, std::max(0.0, limit));
        params.kind = radius > 0.0 ? LiveShapeKind::RoundedRectangle : LiveShapeKind::Rectangle;
        params.corner_radii = {radius, radius, radius, radius};
      }, properties_shape_radius_spin_);
    });
  }
  {
    auto [row, layout] = make_live_row("propertiesPolygonRow");
    properties_polygon_row_ = row;
    add_live_label(row, layout, QT_TR_NOOP("Sides:"));
    properties_polygon_sides_spin_ = new QSpinBox(row);
    properties_polygon_sides_spin_->setObjectName(QStringLiteral("propertiesPolygonSidesSpin"));
    properties_polygon_sides_spin_->setRange(3, 100);
    properties_polygon_sides_spin_->setKeyboardTracking(false);
    configure_dialog_spinbox(properties_polygon_sides_spin_, 64);
    layout->addWidget(properties_polygon_sides_spin_);
    add_live_label(row, layout, QT_TR_NOOP("Star inset:"));
    properties_polygon_star_inset_spin_ = new QSpinBox(row);
    properties_polygon_star_inset_spin_->setObjectName(QStringLiteral("propertiesPolygonStarInsetSpin"));
    properties_polygon_star_inset_spin_->setRange(0, 99);
    properties_polygon_star_inset_spin_->setSuffix(percent_suffix());
    properties_polygon_star_inset_spin_->setKeyboardTracking(false);
    bind_tooltip(properties_polygon_star_inset_spin_,
                 QT_TR_NOOP("0 makes a plain polygon; higher values pull in star points"));
    configure_dialog_spinbox(properties_polygon_star_inset_spin_, 64);
    layout->addWidget(properties_polygon_star_inset_spin_);
    layout->addStretch(1);
    connect(properties_polygon_sides_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_sides = value;
        }
      }, properties_polygon_sides_spin_);
    });
    connect(properties_polygon_star_inset_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_star_inset = value;
        }
      }, properties_polygon_star_inset_spin_);
    });
  }
  // A star's Inner radius and the Left / Right curve of its sides (GitHub #820): generator
  // values every point shares, set in these fields and Shape Appearance only, never per
  // point and never by a canvas handle (docs/legal-constraints-interface.md, "Shape drag
  // points"). The Polygon bar has no room for them, so while the Polygon tool is active an
  // edit here is also the tool's setting for the next star.
  {
    auto [row, layout] = make_live_row("propertiesPolygonInnerRadiusRow");
    properties_polygon_inner_radius_row_ = row;
    add_live_label(row, layout, QT_TR_NOOP("Inner radius:"));
    properties_polygon_inner_radius_spin_ = new UnitSpinBox(SpinUnit::Pixels, row);
    properties_polygon_inner_radius_spin_->setObjectName(QStringLiteral("propertiesPolygonInnerRadiusSpin"));
    properties_polygon_inner_radius_spin_->setRange(0.0, 30000.0);
    properties_polygon_inner_radius_spin_->setDecimals(1);
    properties_polygon_inner_radius_spin_->setKeyboardTracking(false);
    properties_polygon_inner_radius_spin_->set_typed_value_clamps_to_maximum(true);
    properties_polygon_inner_radius_spin_->set_context_provider(document_unit_context_provider(true));
    register_ruler_unit_field(properties_polygon_inner_radius_spin_);
    bind_tooltip(properties_polygon_inner_radius_spin_,
                 QT_TR_NOOP("Rounds every inner corner of a star by the same radius (0 = sharp corners)"));
    configure_dialog_spinbox(properties_polygon_inner_radius_spin_, 96);
    properties_polygon_inner_radius_spin_->setFixedWidth(96);
    layout->addWidget(properties_polygon_inner_radius_spin_);
    layout->addStretch(1);
    connect(properties_polygon_inner_radius_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
      if (canvas_ != nullptr && current_tool_ == CanvasTool::Polygon) {
        canvas_->set_polygon_inner_radius(static_cast<int>(std::lround(value)));
        current_polygon_inner_radius_ = canvas_->polygon_inner_radius();
      }
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        set_live_polygon_inner_radius(params, value);
      }, properties_polygon_inner_radius_spin_);
      refresh_properties_live_shape_panel();  // the field settles on the stored (limited) value
    });
  }
  {
    auto [row, layout] = make_live_row("propertiesPolygonCurveRow");
    properties_polygon_curve_row_ = row;
    const auto make_curve_spin = [row = row](const char* object_name, const char* tooltip) {
      auto* spin = new QSpinBox(row);
      spin->setObjectName(QLatin1String(object_name));
      spin->setRange(kPolygonCurveMin, kPolygonCurveMax);
      spin->setSuffix(percent_suffix());
      spin->setKeyboardTracking(false);
      bind_tooltip(spin, tooltip);
      configure_dialog_spinbox(spin, 64);
      return spin;
    };
    add_live_label(row, layout, QT_TR_NOOP("Left curve:"));
    properties_polygon_left_curve_spin_ = make_curve_spin(
        "propertiesPolygonLeftCurveSpin",
        QT_TR_NOOP("Bows the side on the left of every star point; below 0 it curves inward"));
    layout->addWidget(properties_polygon_left_curve_spin_);
    add_live_label(row, layout, QT_TR_NOOP("Right curve:"));
    properties_polygon_right_curve_spin_ = make_curve_spin(
        "propertiesPolygonRightCurveSpin",
        QT_TR_NOOP("Bows the side on the right of every star point; below 0 it curves inward"));
    layout->addWidget(properties_polygon_right_curve_spin_);
    layout->addStretch(1);
    for (const bool right : {false, true}) {
      connect(right ? properties_polygon_right_curve_spin_ : properties_polygon_left_curve_spin_,
              &QSpinBox::valueChanged, this, [this, right](int value) {
        if (canvas_ != nullptr && current_tool_ == CanvasTool::Polygon) {
          if (right) {
            canvas_->set_polygon_right_curve(value);
            current_polygon_right_curve_ = canvas_->polygon_right_curve();
          } else {
            canvas_->set_polygon_left_curve(value);
            current_polygon_left_curve_ = canvas_->polygon_left_curve();
          }
        }
        apply_live_shape_component_edit([value, right](LiveShapeParams& params) {
          if (params.kind == LiveShapeKind::Polygon) {
            (right ? params.polygon_right_curve : params.polygon_left_curve) =
                std::clamp(value, kPolygonCurveMin, kPolygonCurveMax);
          }
        }, right ? properties_polygon_right_curve_spin_ : properties_polygon_left_curve_spin_);
      });
    }
  }
  properties_layout->addWidget(properties_live_shape_panel_);
  connect(properties_shape_link_size_button_, &QPushButton::toggled, this, [this](bool checked) {
    if (vector_shape_link_size_button_ != nullptr) {
      const QSignalBlocker blocker(vector_shape_link_size_button_);
      vector_shape_link_size_button_->setChecked(checked);
    }
    if (canvas_ != nullptr) {
      canvas_->set_custom_shape_keep_proportions(checked);
    }
  });

  build_properties_artboard_panel(properties_panel, properties_layout);

  properties_edit_appearance_button_ = new QPushButton(tr("Edit Appearance..."), properties_panel);
  properties_edit_appearance_button_->setObjectName(QStringLiteral("propertiesEditAppearanceButton"));
  bind_widget_text(properties_edit_appearance_button_, QT_TR_NOOP("Edit Appearance..."));
  properties_edit_appearance_button_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
  properties_edit_appearance_button_->hide();
  properties_layout->addWidget(properties_edit_appearance_button_);
  connect(properties_edit_appearance_button_, &QPushButton::clicked, this,
          [this] { edit_active_shape_appearance(); });
  active_tool_info_label_ = add_properties_label(QStringLiteral("activeToolInfoLabel"));
  properties_layout->addStretch(0);
  properties_scroll->setWidget(properties_panel);
  properties_panel->installEventFilter(this);  // its Show syncs the layer rows
  panel_specs.push_back(PanelSpec{.id = QStringLiteral("propertiesDock"),
                                  .object_prefix = QStringLiteral("properties"),
                                  .title = tr("Properties"),
                                  .content = properties_scroll,
                                  .preferred_height = kPropertiesDockPreferredHeight});

  auto* info_panel = new QWidget(this);
  info_panel->setObjectName(QStringLiteral("infoPanel"));
  auto* info_layout = new QVBoxLayout(info_panel);
  info_layout->setContentsMargins(8, 8, 8, 8);
  canvas_info_label_ = new QLabel(info_panel);
  canvas_info_label_->setObjectName(QStringLiteral("canvasInfoLabel"));
  canvas_info_label_->setText(tr("X: -\nY: -\nRGB: -\nRect: -"));
  canvas_info_label_->setWordWrap(true);
  canvas_info_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  info_layout->addWidget(canvas_info_label_);
  info_layout->addStretch(1);
  panel_specs.push_back(PanelSpec{.id = QStringLiteral("infoDock"),
                                  .object_prefix = QStringLiteral("info"),
                                  .title = tr("Info"),
                                  .content = info_panel});

  create_color_dock(panel_specs);
  create_palette_dock(panel_specs);
  // Last, so they sit at the end of the column and older saved layouts keep their heights.
#ifndef Q_OS_WASM
  create_assets_dock(panel_specs);
#endif
  create_glyphs_dock(panel_specs);

  // The first-launch column, which Reset Panels returns to (Seth, October 2026): Color and
  // Palette as one tab group, expanded with Color in front, above the Layers, Channels and
  // Paths group, expanded; then Properties, Info and History, collapsed. The Layers group
  // is added first, so it is the fill section wherever it sits.
  panel_column_ = new PanelColumn(workspace_splitter_);
  panel_column_->setMinimumWidth(kRightDockFloorWidth);
  panel_column_->add_tab_group(QStringLiteral("panelTabGroup"), tab_specs, true);
  for (const auto& spec : panel_specs) {
    panel_column_->add_panel(spec, spec.id == QLatin1String(kColorPanel));
  }
  panel_column_->merge_panel(QStringLiteral("paletteDock"), QString::fromLatin1(kColorPanel));
  panel_column_->bring_to_front(QString::fromLatin1(kColorPanel));
  panel_column_->set_section_order({QString::fromLatin1(kColorPanel), QString::fromLatin1(kFirstPanel),
                                    QStringLiteral("propertiesDock"), QStringLiteral("infoDock"),
                                    QStringLiteral("historyDock")});
  // The Assets and Glyphs panels start closed (the Window menu opens them), so nobody's column
  // grows unasked; Reset Panels closes them again (default_hidden_panels_).
  for (const auto* id : {kAssetsPanel, kGlyphsPanel}) {
    if (panel_column_->has_panel(QString::fromLatin1(id))) {
      panel_column_->set_panel_visible(QString::fromLatin1(id), false);
    }
  }
  // Each title shares its panel's translation; the tab texts follow the titles.
  static constexpr std::pair<const char*, const char*> kPanelTitles[] = {
      {"layersDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Layers")},
      {"channelsDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Channels")},
      {"pathsDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Paths")},
      {"historyDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "History")},
      {"propertiesDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Properties")},
      {"infoDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Info")},
      {"colorDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Color")},
      {"paletteDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Palette")},
      {"assetsDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Assets")},
      {"glyphsDock", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Glyphs")},
  };
  for (const auto& [id, title] : kPanelTitles) {
    if (panel_column_->has_panel(QLatin1String(id))) {
      bind_widget_text(panel_column_->title_label(QLatin1String(id)), title);
    }
  }
  panel_column_->refresh_tab_titles();
  register_retranslation([this] { panel_column_->refresh_tab_titles(); });
  connect(panel_column_, &PanelColumn::header_context_menu_requested, this,
          &MainWindow::show_panel_header_menu);
  // An expand or a reopened section raises the column's minimum: keep the window on
  // its screen (GitHub issue 108).
  const auto column_changed = [this] {
    fit_right_dock_floors_to_screen();
#ifdef Q_OS_WASM
    // The wasm backing store keeps stale pixels where a relayout moved the panels.
    update();
#endif
  };
  connect(panel_column_, &PanelColumn::panel_expanded_changed, this, column_changed);
  connect(panel_column_, &PanelColumn::panel_visibility_changed, this, column_changed);
  connect(panel_column_, &PanelColumn::tab_groups_changed, this, column_changed);
  panel_column_->installEventFilter(this);

  // Beside the document tabs: the tabs take every width change, the column keeps its
  // width, and the splitter handle is the column's draggable edge.
  workspace_splitter_->addWidget(panel_column_);
  workspace_splitter_->setStretchFactor(0, 1);
  workspace_splitter_->setStretchFactor(1, 0);
  workspace_splitter_->setCollapsible(0, false);
  workspace_splitter_->setCollapsible(1, false);
  workspace_splitter_->handle(1)->setObjectName(QStringLiteral("rightDockResizeHandle"));
  connect(workspace_splitter_, &QSplitter::splitterMoved, this, [this] { handle_right_column_moved(); });
  update_right_dock_minimum_width();
  // Re-measure once the first event-loop pass has shown and styled the column: only
  // then can the real chrome be read.
  QTimer::singleShot(0, this, [this] { update_right_dock_minimum_width(); });
}

void MainWindow::create_color_dock(std::vector<PanelSpec>& specs) {
  // The pair's glyphs trigger the same Swap Colors and Default Colors actions as the
  // tool palette's (build_tool_palette made them).
  color_dock_panel_ = new ColorDockPanel(findChild<QAction*>(QStringLiteral("colorSwapAction")),
                                         findChild<QAction*>(QStringLiteral("colorDefaultAction")), this);
  connect(color_dock_panel_, &ColorDockPanel::color_picked, this,
          [this](QColor color, bool background) { apply_color_panel_pick(color, background); });
  connect(color_dock_panel_, &ColorDockPanel::pick_finished, this, [this] { finish_color_panel_drag(); });
  connect(color_dock_panel_->hdr_controls(), &HdrColorControls::intensity_changed, this, [this](double stops) {
    if (canvas_ == nullptr) {
      return;
    }
    canvas_->paint_intensity().foreground = stops;
    refresh_color_buttons();
    statusBar()->showMessage(tr("Foreground color changed"));
  });
  connect(color_dock_panel_->foreground_chip(), &QPushButton::clicked, this, [this] { choose_primary_color(); });
  connect(color_dock_panel_->background_chip(), &QPushButton::clicked, this, [this] { choose_secondary_color(); });
  register_document_widget(color_dock_panel_);
  color_dock_panel_->set_colors(foreground_color_, background_color_);
  color_dock_panel_->set_parts(read_color_panel_parts(app_settings()));
  connect(color_dock_panel_, &ColorDockPanel::parts_changed, this, [this] {
    auto settings = app_settings();
    write_color_panel_parts(settings, color_dock_panel_->parts());
  });
  // A change of parts while the panel is open and in front resizes it at once: first the limits
  // the new parts have, on a short screen too, then the height.
  connect(color_dock_panel_, &ColorDockPanel::refit_requested, this, [this] {
    if (panel_column_ == nullptr) {
      return;
    }
    panel_column_->refresh_panel_limits(QStringLiteral("colorDock"), true);
    fit_right_dock_floors_to_screen();
    panel_column_->refit_panel_height(QStringLiteral("colorDock"));
  });
  // Another width changes how large the wheel can get and how vertical sliders wrap. The signal
  // comes from inside a layout pass, so the section follows after it.
  connect(color_dock_panel_, &ColorDockPanel::height_limits_changed, this, [this](bool minimum_changed) {
    color_dock_minimum_changed_ = color_dock_minimum_changed_ || minimum_changed;
    if (color_dock_limits_queued_) {
      return;
    }
    color_dock_limits_queued_ = true;
    QTimer::singleShot(0, this, [this, height_before = height()] {
      color_dock_limits_queued_ = false;
      const bool new_minimum = std::exchange(color_dock_minimum_changed_, false);
      if (panel_column_ == nullptr) {
        return;
      }
      panel_column_->refresh_panel_limits(QStringLiteral("colorDock"), new_minimum);
      if (new_minimum) {
        fit_right_dock_floors_after_growth(height_before);
      }
    });
  });
  specs.push_back(PanelSpec{.id = QStringLiteral("colorDock"),
                            .object_prefix = QStringLiteral("color"),
                            .title = tr("Color"),
                            .content = color_dock_panel_,
                            .preferred_height = kColorDockPreferredHeight,
                            .preferred_content_height = [panel = color_dock_panel_] { return panel->fitted_height(); },
                            .maximum_height =
                                [panel = color_dock_panel_](int header_height) {
                                  return panel->maximum_section_height(header_height);
                                },
                            .scrolling_floor = kColorDockScrollingFloor,
                            .header_widget = color_dock_panel_->settings_button()});
}

void MainWindow::apply_color_panel_pick(QColor color, bool background) {
  // The panel outlives sessions: after Close All there is no canvas.
  if (canvas_ == nullptr) {
    return;
  }
  color.setAlpha(255);
  const auto target = background ? QStringLiteral("background") : QStringLiteral("foreground");
  if (background) {
    canvas_->set_secondary_color(color);
  } else {
    // In a 32-bit document a new base color keeps the Intensity the panel shows.
    const auto* hdr = color_dock_panel_ != nullptr ? color_dock_panel_->hdr_controls() : nullptr;
    const auto kept = hdr != nullptr && hdr->isVisibleTo(color_dock_panel_) ? hdr->stops() : 0.0;
    apply_foreground_color(color);
    canvas_->paint_intensity().foreground = kept;
  }
  // An open Foreground or Background Color window for the same color follows, blocked so
  // its own callback does not apply the color a second time.
  if (color_dialog_ != nullptr && color_dialog_->property("patchy.colorTarget").toString() == target) {
    if (auto* picker = color_dialog_->findChild<PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"))) {
      const QSignalBlocker blocker(picker);
      picker->setCurrentColor(background ? canvas_->secondary_color() : canvas_->primary_color());
    }
  }
  refresh_color_buttons();
  statusBar()->showMessage(background ? tr("Background color changed") : tr("Foreground color changed"));
  // The click put the keyboard in the panel; an open text session takes it back so typing
  // goes on in the recolored text.
  return_keyboard_to_text_editor();
}

void MainWindow::finish_color_panel_drag() {
  if (color_settings_save_pending_) {
    color_settings_save_pending_ = false;
    save_color_settings();
  }
  if (gradient_controls_refresh_pending_) {
    refresh_gradient_controls_from_canvas();
    sync_shape_appearance_panel();  // held back with it while the drag ran
  }
  if (picked_opacity_save_pending_) {
    picked_opacity_save_pending_ = false;
    schedule_save_tool_settings();
    refresh_document_info();  // the Properties panel's tool line names the Opacity
  }
}

void MainWindow::create_palette_dock(std::vector<PanelSpec>& specs) {
  palette_panel_ = new PalettePanel(this);
  connect(palette_panel_, &PalettePanel::entry_clicked, this, [this](int index) {
    if (canvas_ == nullptr) {
      return;
    }
    const auto colors = displayed_palette_colors();
    if (index < 0 || index >= static_cast<int>(colors.size())) {
      return;
    }
    const QColor color(colors[static_cast<std::size_t>(index)].red, colors[static_cast<std::size_t>(index)].green,
                       colors[static_cast<std::size_t>(index)].blue);
    canvas_->set_primary_color(color);
    apply_primary_color_to_active_text_editor(color);
    // A swatch click also lands in any open color picker: the transient request
    // picker (layer-style colors, gradient stops, ...) takes it live through its
    // callback, and the persistent Foreground/Text color panel mirrors the new
    // state (blocked: set_primary_color above already applied it).
    const bool request_picker_took_color = apply_color_to_open_color_picker(color);
    bool text_color_panel_open = false;
    if (color_dialog_ != nullptr) {
      const auto target = color_dialog_->property("patchy.colorTarget").toString();
      text_color_panel_open = target == QStringLiteral("text");
      if (target == QStringLiteral("foreground") || text_color_panel_open) {
        if (auto* picker = color_dialog_->findChild<PatchyColorPicker*>(
                QStringLiteral("patchyAdvancedColorPicker"))) {
          const QSignalBlocker blocker(picker);
          picker->setCurrentColor(color);
        }
      }
    }
    // A swatch click also recolors what the active tool's options-bar color box edits
    // (issue 61), unless a request picker took the color for its own target: the selected
    // text layers with no session open (the Type tool, or the Text Color panel whose
    // blocked mirror above skips its own callback), and the solid shape paint plus the
    // selected shape layers while the shape appearance controls are live.
    if (!request_picker_took_color) {
      if ((current_tool_ == CanvasTool::Text || text_color_panel_open) &&
          canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr) {
        apply_text_color_to_selected_layers_debounced(color);
      }
      apply_swatch_color_to_shape_paint(color);
    }
    refresh_color_buttons();
    refresh_palette_panel();
    statusBar()->showMessage(tr("Foreground: palette index %1 (%2)").arg(index).arg(color.name()));
    // As with the Color panel: an open text session keeps the keyboard.
    return_keyboard_to_text_editor();
  });
  connect(palette_panel_, &PalettePanel::entry_background_requested, this, [this](int index) {
    const auto colors = displayed_palette_colors();
    if (canvas_ == nullptr || index < 0 || index >= static_cast<int>(colors.size())) {
      return;
    }
    const auto& entry = colors[static_cast<std::size_t>(index)];
    // The same path as the Color panel's Alt pick: the canvas background, an open
    // Background Color window, the color well.
    apply_color_panel_pick(QColor(entry.red, entry.green, entry.blue), true);
  });
  connect(palette_panel_, &PalettePanel::entry_edit_requested, this, [this](int index) { edit_palette_entry(index); });
  connect(palette_panel_, &PalettePanel::entry_name_requested, this, [this](int index) { rename_palette_entry(index); });
  connect(palette_panel_, &PalettePanel::entry_swap_requested, this,
          [this](int from_index, int to_index) { swap_palette_entries(from_index, to_index); });
  connect(palette_panel_, &PalettePanel::add_from_foreground_requested, this,
          [this] { add_palette_entry_from_foreground(); });
  connect(palette_panel_, &PalettePanel::remove_entry_requested, this,
          [this](int index) { remove_palette_entry(index); });
  connect(palette_panel_, &PalettePanel::copy_color_requested, this, [this](int index) {
    const auto colors = displayed_palette_colors();
    if (index < 0 || index >= static_cast<int>(colors.size())) {
      return;
    }
    const auto name = QColor(colors[static_cast<std::size_t>(index)].red,
                             colors[static_cast<std::size_t>(index)].green,
                             colors[static_cast<std::size_t>(index)].blue)
                          .name();
    QApplication::clipboard()->setText(name);
    statusBar()->showMessage(tr("Copied palette color %1").arg(name));
  });
  connect(palette_panel_, &PalettePanel::preset_requested, this, [this](const QString& id) {
    if (!has_active_document()) {
      return;
    }
    const auto id_utf8 = id.toStdString();
    const auto* preset = patchy::find_builtin_palette_preset(id_utf8);
    if (preset == nullptr) {
      return;
    }
    {
      // Shared with the color picker's palette dropdown: it re-opens on the
      // last chosen palette while the document is not in palette mode.
      auto settings = app_settings();
      settings.setValue(QLatin1String(kColorPickerPaletteChoiceKey), id);
    }
    set_document_palette(std::vector<RgbColor>(preset->colors.begin(), preset->colors.end()), tr("Set palette"),
                         tr("Palette set to %1").arg(translate_data_text(preset->english_name)));
  });
  connect(palette_panel_, &PalettePanel::load_from_file_requested, this, [this] { load_palette_from_file(); });
  connect(palette_panel_, &PalettePanel::save_to_file_requested, this, [this] { save_palette_to_file(); });
  connect(palette_panel_, &PalettePanel::extract_from_image_requested, this,
          [this] { extract_palette_from_image(); });
  connect(palette_panel_, &PalettePanel::convert_requested, this, [this] { convert_document_to_indexed(); });
  // Editing the "Current palette" from a color picker (dropping or pasting a
  // color onto a palette cell) routes through the same undoable document edit
  // as the panel's own entry editing.
  set_color_picker_document_palette_editor([this](int index, QColor color) {
    apply_palette_entry_color(index,
                              RgbColor{static_cast<std::uint8_t>(color.red()),
                                       static_cast<std::uint8_t>(color.green()),
                                       static_cast<std::uint8_t>(color.blue())},
                              true, tr("Edit palette entry"));
    statusBar()->showMessage(tr("Palette index %1 set to %2").arg(index).arg(color.name()));
  });
  set_color_picker_document_palette_name_editor([this](int index, const QString& name) {
    apply_palette_entry_name(index, name);
  });
  specs.push_back(PanelSpec{.id = QStringLiteral("paletteDock"),
                            .object_prefix = QStringLiteral("palette"),
                            .title = tr("Palette"),
                            .content = palette_panel_,
                            .preferred_height = kPaletteDockPreferredHeight});
}

}  // namespace patchy::ui
