#include "ui/color_dock_panel.hpp"

#include "color/color_management.hpp"
#include "ui/action_icons.hpp"
#include "ui/background_pick_cursor.hpp"
#include "ui/color_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/modifier_names.hpp"
#include "ui/spin_box_edit_field_fix.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/unit_spin_box.hpp"

#include <QAction>
#include <QActionGroup>
#include <QEvent>
#include <QFontMetrics>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace patchy::ui {

namespace {

constexpr int kPanelMargin = 8;
constexpr int kPanelSpacing = 6;
// The parts' width at the default column width, taken until the panel was first laid out.
constexpr int kDefaultPartsWidth = 351;
// The most the panel's section takes unless what it shows asks for more.
constexpr int kOrdinarySectionHeight = 280;

constexpr std::array<ColorDockPanel::View, 5> kViews = {
    ColorDockPanel::View::HueCube, ColorDockPanel::View::RgbSliders, ColorDockPanel::View::HsbSliders,
    ColorDockPanel::View::CmykSliders, ColorDockPanel::View::Wheel};

// The space Qt keeps free at each end of a line edit.
constexpr int kLineEditMargin = 2;

int view_index(ColorDockPanel::View view) { return static_cast<int>(view); }
int channel_index(ColorDockPanel::Channel channel) { return static_cast<int>(channel); }
// Cyan..Black as 0..3.
std::size_t ink_index(ColorDockPanel::Channel channel) {
  return static_cast<std::size_t>(channel_index(channel) - channel_index(ColorDockPanel::Channel::Cyan));
}
bool is_ink(ColorDockPanel::Channel channel) {
  return channel_index(channel) >= channel_index(ColorDockPanel::Channel::Cyan);
}

bool is_vertical_look(const ColorPanelParts& parts) {
  return parts.slider_sets() > 0 && parts.orientation == ColorPanelOrientation::Vertical;
}

// 0..100 percent from 0..255 and back; every percent survives the round trip.
int percent_from_byte(int value) { return static_cast<int>(std::lround(value * 100.0 / 255.0)); }
int byte_from_percent(int percent) { return static_cast<int>(std::lround(std::clamp(percent, 0, 100) * 2.55)); }

// The least size a compact number box shows any number of `digits` digits in, with room for the
// caret and a pixel free on each side.
QSize compact_box_size(QSpinBox& spin, int digits) {
  spin.ensurePolished();
  const QFontMetrics text(spin.font());
  int digit = 0;
  for (char value = '0'; value <= '9'; ++value) {
    digit = std::max(digit, text.horizontalAdvance(QString(digits, QLatin1Char(value))));
  }
  // What the theme's frame takes of a box.
  const auto field = spin_box_edit_field(spin, QSize(100, 100));
  return {digit + 3 + 100 - field.width(), text.height() + 2 + 100 - field.height()};
}

// "RRGGBB" or "#RRGGBB": a value complete enough to apply while it is typed or pasted.
bool is_whole_hex(const QString& text) {
  const auto digits = QStringView(text).trimmed();
  const auto hex = digits.startsWith(QLatin1Char('#')) ? digits.mid(1) : digits;
  const auto is_hex_digit = [](QChar c) {
    return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')) ||
           (c >= QLatin1Char('A') && c <= QLatin1Char('F'));
  };
  return hex.size() == 6 && std::all_of(hex.begin(), hex.end(), is_hex_digit);
}

}  // namespace

// One channel's slider: the color across the channel's range with the other channels
// held, and a two-tone line at the foreground's value, like the hue strip's. A press
// or drag sets the channel. A vertical one has its highest value at the top.
class ColorChannelTrack final : public QWidget {
public:
  ColorChannelTrack(ColorDockPanel& panel, ColorDockPanel::Channel channel, QWidget* parent)
      : QWidget(parent), panel_(panel), channel_(channel) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    coalesce_widget_drag_moves(*this);
  }

  void set_vertical(bool vertical) {
    if (vertical_ != vertical) {
      vertical_ = vertical;
      update();
    }
  }

protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    const int length = track_length();
    const int maximum = ColorDockPanel::channel_maximum(channel_);
    QImage track(vertical_ ? QSize(1, length) : QSize(length, 1), QImage::Format_RGB32);
    for (int along = 0; along < length; ++along) {
      const auto color = panel_.channel_color(channel_, rounded_scaled_channel(along, length - 1, maximum)).rgb();
      if (vertical_) {
        reinterpret_cast<QRgb*>(track.scanLine(length - 1 - along))[0] = color;
      } else {
        reinterpret_cast<QRgb*>(track.scanLine(0))[along] = color;
      }
    }
    QPainter painter(this);
    painter.drawImage(rect(), track);
    painter.setPen(QPen(theme().field_border, 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));

    // The marker reads over any color, as the hue strip's does.
    const double marker = static_cast<double>(panel_.channel_value(channel_)) / std::max(1, maximum) * (length - 1);
    const QLineF line = vertical_ ? QLineF(0.0, length - 1 - marker, width() - 1.0, length - 1 - marker)
                                  : QLineF(marker, 0.0, marker, height() - 1.0);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(0, 0, 0), 3.0));
    painter.drawLine(line);
    painter.setPen(QPen(QColor(245, 245, 245), 1.0));
    painter.drawLine(line);
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      panel_.begin_channel_drag();
      set_from_point(event->position().toPoint());
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if ((event->buttons() & Qt::LeftButton) != 0) {
      set_from_point(event->position().toPoint());
      event->accept();
      return;
    }
    QWidget::mouseMoveEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      panel_.end_channel_drag();
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

private:
  [[nodiscard]] int track_length() const { return std::max(1, vertical_ ? height() : width()); }

  void set_from_point(QPoint point) {
    const int length = track_length();
    const int along = std::clamp(vertical_ ? length - 1 - point.y() : point.x(), 0, length - 1);
    panel_.set_channel(channel_, rounded_scaled_channel(along, length - 1, ColorDockPanel::channel_maximum(channel_)));
  }

  ColorDockPanel& panel_;
  ColorDockPanel::Channel channel_;
  bool vertical_{false};
};

// What color_panel_layout places: the swatches and, under them, the page with every other part.
class ColorPanelPartsArea final : public QWidget {
public:
  explicit ColorPanelPartsArea(ColorDockPanel& panel) : QWidget(&panel), panel_(panel) {}

  [[nodiscard]] QSize sizeHint() const override { return minimumSizeHint(); }
  [[nodiscard]] QSize minimumSizeHint() const override { return panel_.parts_minimum(); }

protected:
  void resizeEvent(QResizeEvent* event) override {
    QWidget::resizeEvent(event);
    panel_.lay_out_parts();
  }

  void showEvent(QShowEvent* event) override {
    QWidget::showEvent(event);
    panel_.refresh_parts();
  }

private:
  ColorDockPanel& panel_;
};

ColorDockPanel::ColorDockPanel(QAction* swap_colors, QAction* default_colors, QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("colorPanel"));
  // A click in the field or the strip (both NoFocus) gives the PANEL the focus rather than
  // whatever container above it accepts click focus, so MainWindow can tell a pick here from
  // clicking off an open text session, which commits it (GitHub issue 371).
  setFocusPolicy(Qt::ClickFocus);

  area_ = new ColorPanelPartsArea(*this);
  area_->setObjectName(QStringLiteral("colorPanelParts"));
  page_ = new QWidget(area_);
  page_->setObjectName(QStringLiteral("colorPanelViews"));
  // The well, laid out by hand like the tool palette's: the foreground swatch over the
  // background swatch, swap glyph in the free upper-right corner, default glyph in the
  // free lower-left one. Over the page: in the wheel's corner it covers part of it.
  auto* well = new QWidget(area_);
  well_ = well;
  well->setObjectName(QStringLiteral("colorPanelWell"));
  well->setFixedSize(kColorPanelWellWidth, kColorPanelWellHeight);
  background_chip_ = new ColorWellSwatch(well);
  background_chip_->setObjectName(QStringLiteral("colorPanelBackgroundChip"));
  background_chip_->setText(QStringLiteral("BG"));
  background_chip_->move(16, 18);
  foreground_chip_ = new ColorWellSwatch(well);
  foreground_chip_->setObjectName(QStringLiteral("colorPanelForegroundChip"));
  foreground_chip_->setText(QStringLiteral("FG"));
  foreground_chip_->move(2, 4);
  foreground_chip_->raise();
  swap_ = new ColorWellGlyphButton(ColorWellGlyphButton::Glyph::Swap, well);
  swap_->setObjectName(QStringLiteral("colorPanelSwapButton"));
  swap_->setDefaultAction(swap_colors);
  swap_->move(26, 2);
  default_ = new ColorWellGlyphButton(ColorWellGlyphButton::Glyph::Default, well);
  default_->setObjectName(QStringLiteral("colorPanelDefaultButton"));
  default_->setDefaultAction(default_colors);
  default_->move(0, 28);

  // What the panel shows is picked from the settings gear (GitHub issues 404, 870 and 872),
  // which MainWindow puts at the right end of the panel's title row
  // (PanelSpec::header_widget). It is the only place to do so.
  settings_button_ = new QToolButton(this);
  settings_button_->setObjectName(QStringLiteral("colorPanelSettingsButton"));
  settings_button_->setIcon(simple_icon(QStringLiteral("gear")));
  settings_button_->setIconSize(QSize(14, 14));
  settings_button_->setFixedSize(18, 18);
  settings_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  settings_button_->setPopupMode(QToolButton::InstantPopup);
  settings_button_->setFocusPolicy(Qt::NoFocus);
  view_menu_ = new QMenu(settings_button_);
  view_menu_->setObjectName(QStringLiteral("colorPanelViewMenu"));
  build_settings_menu();
  settings_button_->setMenu(view_menu_);

  // The Hue Cube.
  field_ = new ColorPlaneWidget(*this, page_);
  field_->setObjectName(QStringLiteral("colorPanelField"));
  hue_strip_ = new HueSliderWidget(*this, page_);
  hue_strip_->setObjectName(QStringLiteral("colorPanelHueStrip"));
  // Alt over either shows the background cursor, and a right press does too (a right
  // pick sets the background). The Foreground Color window does the same through its
  // background pick handler; the other picker windows edit one color and do neither.
  field_cursor_ = new BackgroundPickCursor(field_, true);
  hue_strip_cursor_ = new BackgroundPickCursor(hue_strip_, true);
  // The Wheel (GitHub issue 865): the Foreground Color window's hue ring and square, with the
  // cube's picks, Alt and right button included.
  wheel_ = new ColorWheelWidget(*this, page_);
  wheel_->setObjectName(QStringLiteral("colorPanelWheel"));
  wheel_cursor_ = new BackgroundPickCursor(wheel_, true);
  for (QWidget* control : std::array<QWidget*, 3>{field_, hue_strip_, wheel_}) {
    // color_panel_layout sizes them, under their window's minimum.
    control->setMinimumSize(0, 0);
    control->setFocusPolicy(Qt::NoFocus);
  }

  // The foreground as numbers (GitHub issue 577): a hex field that typing or Ctrl+V replaces,
  // like the color window's HTML field, and R, G, B boxes. Each commit of a value is one pick
  // of the foreground; showing a color never is one. The "#" is a label before the field, so
  // the field holds and copies the bare digits.
  hex_row_ = new QWidget(page_);
  hex_row_->setObjectName(QStringLiteral("colorPanelHexRow"));
  auto* hex_label = new QLabel(QStringLiteral("#"), hex_row_);
  hex_label->setObjectName(QStringLiteral("colorPanelHexLabel"));
  hex_label_ = hex_label;
  hex_edit_ = new QLineEdit(hex_row_);
  hex_edit_->setObjectName(QStringLiteral("colorPanelHexEdit"));
  hex_edit_->setMinimumWidth(hex_edit_->fontMetrics().horizontalAdvance(QStringLiteral("DDDDDD")) + 12);
  hex_label->setBuddy(hex_edit_);
  select_all_on_focus(*hex_edit_);
  connect(hex_edit_, &QLineEdit::textEdited, this, [this] { apply_hex_text(false); });
  connect(hex_edit_, &QLineEdit::editingFinished, this, [this] { apply_hex_text(true); });
  rgb_group_ = new QWidget(hex_row_);
  rgb_group_->setObjectName(QStringLiteral("colorPanelCubeRgb"));
  static constexpr std::array<const char*, 3> rgb_names = {"Red", "Green", "Blue"};
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    const auto channel = static_cast<Channel>(index);
    const auto name = QString::fromLatin1(rgb_names[index]);
    auto* label = new QLabel(rgb_group_);
    label->setObjectName(QStringLiteral("colorPanelCube%1Label").arg(name));
    auto* spin = new QSpinBox(rgb_group_);
    spin->setObjectName(QStringLiteral("colorPanelCube%1Spin").arg(name));
    spin->setRange(0, 255);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // A typed number applies on Return or focus out, not per keystroke.
    spin->setKeyboardTracking(false);
    select_all_on_focus(*spin);
    connect(spin, qOverload<int>(&QSpinBox::valueChanged), this,
            [this, channel](int level) { set_channel(channel, level); });
    cube_rgb_labels_[index] = label;
    cube_rgb_spins_[index] = spin;
  }
  build_channel_rows();
  // A size hint that changes (a font, a style, a language) posts these a layout request.
  for (auto* holder : {page_, hex_row_, rgb_group_}) {
    holder->installEventFilter(this);
  }

  hdr_controls_ = new HdrColorControls(HdrColorControls::Form::Compact, this);
  hdr_controls_->setObjectName(QStringLiteral("colorPanelHdrControls"));
  hdr_controls_->hide();
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(kPanelMargin, kPanelMargin, kPanelMargin, kPanelMargin);
  layout->setSpacing(kPanelSpacing);
  layout->addWidget(area_, 1);
  layout->addWidget(hdr_controls_);
  sync_settings_menu();
  update_cmyk();
  refresh_channel_views();
  retranslate();
}

QSpinBox* ColorDockPanel::make_channel_spin(Channel channel, QWidget* parent) {
  QSpinBox* spin = nullptr;
  if (channel == Channel::Hue) {
    spin = new UnitIntSpinBox(SpinUnit::Degrees, parent);
  } else if (channel == Channel::Saturation || channel == Channel::Brightness || is_ink(channel)) {
    spin = new UnitIntSpinBox(SpinUnit::Percent, parent);
  } else {
    spin = new QSpinBox(parent);
  }
  spin->setRange(0, channel_maximum(channel));
  spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  connect(spin, qOverload<int>(&QSpinBox::valueChanged), this,
          [this, channel](int level) { set_channel(channel, level); });
  return spin;
}

QSpinBox* ColorDockPanel::make_compact_spin(Channel channel, QWidget* parent) {
  auto* spin = make_channel_spin(channel, parent);
  if (auto* with_unit = qobject_cast<UnitIntSpinBox*>(spin)) {
    with_unit->set_suffix_shown(false);
  }
  spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
  spin->setAlignment(Qt::AlignCenter);
  // The theme lets such a box be lower than a field (main_window_theme.cpp).
  spin->setProperty("compactNumber", true);
  // The number may reach the frame.
  if (auto* edit = spin->findChild<QLineEdit*>()) {
    edit->setTextMargins(-kLineEditMargin, 0, -kLineEditMargin, 0);
  }
  select_all_on_focus(*spin);
  return spin;
}

void ColorDockPanel::build_channel_rows() {
  // Object names (colorPanelRedTrack, colorPanelWheelHueSpin...), never translated.
  static constexpr std::array<const char*, kChannelCount> names = {
      "Red", "Green", "Blue", "Hue", "Saturation", "Brightness", "Cyan", "Magenta", "Yellow", "Black"};
  const auto build = [this](std::size_t index, const QString& prefix) {
    const auto channel = static_cast<Channel>(index);
    const auto name = prefix + QString::fromLatin1(names[index]);
    ChannelRow row{.label = new QLabel(page_),
                   .track = new ColorChannelTrack(*this, channel, page_),
                   .spin = make_channel_spin(channel, page_)};
    row.label->setObjectName(name + QStringLiteral("Label"));
    row.track->setObjectName(name + QStringLiteral("Track"));
    row.spin->setObjectName(name + QStringLiteral("Spin"));
    return row;
  };
  for (std::size_t index = 0; index < full_rows_.size(); ++index) {
    full_rows_[index] = build(index, QStringLiteral("colorPanel"));
    show_panel_spin_step_buttons(full_rows_[index].spin);
  }
  for (std::size_t index = 0; index < plain_rows_.size(); ++index) {
    plain_rows_[index] = build(index, QStringLiteral("colorPanelWheel"));
    // As plain as the hex field and the R, G, B boxes beside them.
    plain_rows_[index].spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    select_all_on_focus(*plain_rows_[index].spin);
    compact_spins_[index] = make_compact_spin(static_cast<Channel>(index), page_);
    compact_spins_[index]->setObjectName(QStringLiteral("colorPanelVertical%1Spin").arg(QLatin1String(names[index])));
  }
}

void ColorDockPanel::build_settings_menu() {
  const auto add_action = [this](QMenu* menu, const char* name, QActionGroup* group, auto change) {
    auto* action = new QAction(this);
    action->setObjectName(QString::fromLatin1(name));
    action->setCheckable(true);
    action->setMenuRole(QAction::NoRole);
    if (group != nullptr) {
      group->addAction(action);
    }
    menu->addAction(action);
    connect(action, &QAction::triggered, this, change);
    return action;
  };
  const auto add_part = [&](QMenu* menu, const char* name, QActionGroup* group, auto change) {
    return add_action(menu, name, group, [this, change] {
      auto parts = parts_;
      change(parts);
      set_parts(parts);
    });
  };
  const auto add_menu = [this](const char* name) {
    auto* menu = new QMenu(view_menu_);
    menu->setObjectName(QString::fromLatin1(name));
    menu->menuAction()->setMenuRole(QAction::NoRole);
    view_menu_->addMenu(menu);
    return menu;
  };

  quick_menu_ = add_menu("colorPanelQuickLayoutsMenu");
  auto* views = new QActionGroup(this);
  // None is checked while the panel shows anything else.
  views->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
  static constexpr std::array<const char*, kViewCount> view_names = {
      "colorPanelViewHueCubeAction", "colorPanelViewRgbSlidersAction", "colorPanelViewHsbSlidersAction",
      "colorPanelViewCmykSlidersAction", "colorPanelViewWheelAction"};
  for (const auto view : kViews) {
    const auto index = static_cast<std::size_t>(view_index(view));
    view_actions_[index] = add_action(quick_menu_, view_names[index], views, [this, view] { set_view(view); });
  }
  view_menu_->addSeparator();

  static constexpr std::array<const char*, kColorPanelSetCount> set_names = {
      "colorPanelRgbSlidersAction", "colorPanelHsbSlidersAction", "colorPanelCmykSlidersAction"};
  for (std::size_t set = 0; set < set_names.size(); ++set) {
    set_actions_[set] = add_part(view_menu_, set_names[set], nullptr,
                                 [set](ColorPanelParts& parts) { parts.sliders[set] = !parts.sliders[set]; });
  }
  orientation_menu_ = add_menu("colorPanelSliderOrientationMenu");
  auto* orientations = new QActionGroup(this);
  static constexpr std::array<const char*, 2> orientation_names = {"colorPanelHorizontalSlidersAction",
                                                                   "colorPanelVerticalSlidersAction"};
  for (std::size_t index = 0; index < orientation_names.size(); ++index) {
    orientation_actions_[index] =
        add_part(orientation_menu_, orientation_names[index], orientations, [index](ColorPanelParts& parts) {
          parts.orientation = static_cast<ColorPanelOrientation>(index);
        });
  }
  view_menu_->addSeparator();

  auto* controls = new QActionGroup(this);
  static constexpr std::array<const char*, 3> control_names = {
      "colorPanelNoControlAction", "colorPanelHueCubeAction", "colorPanelWheelAction"};
  for (std::size_t index = 0; index < control_names.size(); ++index) {
    control_actions_[index] = add_part(view_menu_, control_names[index], controls, [index](ColorPanelParts& parts) {
      parts.control = static_cast<ColorPanelControl>(index);
    });
  }
  position_menu_ = add_menu("colorPanelControlPositionMenu");
  auto* positions = new QActionGroup(this);
  // The menu's order, not the enum's.
  static constexpr std::array<std::pair<ColorPanelPosition, const char*>, 3> position_names = {
      {{ColorPanelPosition::Above, "colorPanelControlAboveAction"},
       {ColorPanelPosition::Beside, "colorPanelControlBesideAction"},
       {ColorPanelPosition::Below, "colorPanelControlBelowAction"}}};
  for (const auto& [position, name] : position_names) {
    position_actions_[static_cast<std::size_t>(position)] = add_part(
        position_menu_, name, positions, [position = position](ColorPanelParts& parts) { parts.set_position(position); });
  }
  view_menu_->addSeparator();

  fields_action_ = add_part(view_menu_, "colorPanelFieldsAction", nullptr,
                            [](ColorPanelParts& parts) { parts.fields = !parts.fields; });
  swatches_action_ = add_part(view_menu_, "colorPanelSwatchesAction", nullptr,
                              [](ColorPanelParts& parts) { parts.swatches = !parts.swatches; });
}

void ColorDockPanel::sync_settings_menu() {
  const auto shown_view = view_of_parts(parts_);
  for (const auto view : kViews) {
    view_action(view)->setChecked(view == shown_view);
  }
  // The last part on cannot go: the panel is never empty.
  const bool only_part = parts_.count() == 1;
  for (std::size_t set = 0; set < set_actions_.size(); ++set) {
    set_actions_[set]->setChecked(parts_.sliders[set]);
    set_actions_[set]->setEnabled(!(only_part && parts_.sliders[set]));
  }
  fields_action_->setChecked(parts_.fields);
  fields_action_->setEnabled(!(only_part && parts_.fields));
  swatches_action_->setChecked(parts_.swatches);
  swatches_action_->setEnabled(!(only_part && parts_.swatches));
  control_actions_[static_cast<std::size_t>(parts_.control)]->setChecked(true);
  control_actions_[static_cast<std::size_t>(ColorPanelControl::None)]->setEnabled(
      !(only_part && parts_.control != ColorPanelControl::None));
  orientation_actions_[static_cast<std::size_t>(parts_.orientation)]->setChecked(true);
  orientation_menu_->menuAction()->setEnabled(parts_.slider_sets() > 0);
  position_actions_[static_cast<std::size_t>(parts_.position())]->setChecked(true);
  position_menu_->menuAction()->setEnabled(parts_.control != ColorPanelControl::None && parts_.has_rows());
}

ColorPanelParts ColorDockPanel::parts_of_view(View view) {
  ColorPanelParts parts;
  switch (view) {
    case View::HueCube:
      break;
    case View::RgbSliders:
    case View::HsbSliders:
    case View::CmykSliders:
      parts.sliders[static_cast<std::size_t>(view_index(view) - view_index(View::RgbSliders))] = true;
      parts.control = ColorPanelControl::None;
      parts.fields = false;
      break;
    case View::Wheel:
      parts.sliders[1] = true;
      parts.control = ColorPanelControl::Wheel;
      break;
  }
  return parts;
}

std::optional<ColorDockPanel::View> ColorDockPanel::view_of_parts(const ColorPanelParts& parts) {
  auto shown = parts.normalized();
  shown.orientation = ColorPanelOrientation::Horizontal;
  for (const auto view : kViews) {
    if (shown == parts_of_view(view).normalized()) {
      return view;
    }
  }
  return std::nullopt;
}

bool ColorDockPanel::shows_fixed_view() const {
  return !is_vertical_look(parts_) && view_of_parts(parts_).has_value();
}

void ColorDockPanel::set_view(View view) {
  if (view_of_parts(parts_) == view) {
    sync_settings_menu();
    return;
  }
  // The sliders stay horizontal or vertical (Seth, December 22, 2026), and a control the view does
  // not show keeps the place it was given.
  auto parts = parts_of_view(view);
  parts.orientation = parts_.orientation;
  if (view != View::HueCube) {
    parts.cube_position = parts_.cube_position;
  }
  if (view != View::Wheel) {
    parts.wheel_position = parts_.wheel_position;
  }
  set_parts(parts);
}

void ColorDockPanel::set_parts(const ColorPanelParts& parts) {
  if (parts == parts_ || parts.count() == 0) {
    sync_settings_menu();
    return;
  }
  const bool looks_same = parts.normalized() == parts_.normalized();
  if (auto* kept = kept_size(); kept != nullptr) {
    *kept = {dragged_size(), parts_.normalized()};
  }
  parts_ = parts;
  if (const auto view = view_of_parts(parts_)) {
    view_ = *view;
  }
  metrics_stale_ = true;
  sync_settings_menu();
  {
    // The refit below looks at the new limits itself.
    const QScopedValueRollback quiet(refit_follows_, !looks_same);
    lay_out_parts();
  }
  emit parts_changed();
  if (looks_same) {
    return;
  }
  // The control keeps its size through a change of the other parts, and comes back at the one it was
  // left with after another control was shown.
  DraggedSize size;
  if (const auto* kept = kept_size(); kept != nullptr) {
    size = kept->size;
    if (kept->look != parts_.normalized()) {
      size.height = 0;
    }
  }
  request_refit(size);
}

ColorDockPanel::KeptSize* ColorDockPanel::kept_size() {
  if (parts_.control == ColorPanelControl::None && !is_vertical_look(parts_)) {
    return nullptr;  // horizontal rows have one height
  }
  // Over and under the rows a size is the control's own, beside them it is the area's height.
  const bool beside = color_panel_position(parts_, metrics(), area_->width()) == ColorPanelPosition::Beside;
  return &kept_sizes_[static_cast<std::size_t>(parts_.control)][beside ? 1 : 0];
}

ColorDockPanel::DraggedSize ColorDockPanel::dragged_size() const {
  if (shown_extent_ < 0 || (shown_extent_ == settled_extent_ && area_->height() == settled_height_)) {
    return wanted_size_;
  }
  // A panel at its opening height, after a restart or an expand, was not dragged: other parts may
  // open at less.
  if (area_->height() == color_panel_heights(parts_, metrics(), area_->width()).opening) {
    return {};
  }
  return {shown_extent_, area_->height()};
}

void ColorDockPanel::request_refit(DraggedSize size) {
  refit_size_ = size;
  wanted_size_ = size;
  emit refit_requested();
  refit_size_ = {};
  settled_extent_ = shown_extent_;
  settled_height_ = area_->height();
}

void ColorDockPanel::forget_dragged_heights() {
  kept_sizes_ = {};
  wanted_size_ = {};
  settled_extent_ = shown_extent_;
  settled_height_ = area_->height();
}

const ColorPanelMetrics& ColorDockPanel::metrics() const {
  if (!metrics_stale_) {
    return metrics_;
  }
  metrics_stale_ = false;
  ColorPanelMetrics m;
  const auto hint = [](QWidget* widget) {
    widget->ensurePolished();
    return widget->sizeHint().expandedTo(widget->minimumSize());
  };
  const auto measure_minimum = [&m](const QWidget* field) {
    m.row_minimum = std::max({m.row_minimum, field->minimumHeight(), field->fontMetrics().height() + 4});
  };
  if (parts_.fields) {
    const auto hash = hint(hex_label_);
    const auto field = hint(hex_edit_);
    m.hex_label_width = hash.width();
    m.hex_field_minimum = std::max(hex_edit_->minimumSizeHint().width(), hex_edit_->minimumWidth());
    m.hex_field_height = field.height();
    m.fields_row_height = std::max(hash.height(), field.height());
    m.plain_row_height = field.height();
    measure_minimum(hex_edit_);
    for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
      const auto box = hint(cube_rgb_spins_[index]);
      m.rgb_label_widths[index] = hint(cube_rgb_labels_[index]).width();
      m.rgb_box_widths[index] = box.width();
      m.fields_row_height = std::max(m.fields_row_height, box.height());
      if (parts_.slider_sets() == 0) {
        m.plain_row_height = std::max(m.plain_row_height, box.height());
      }
      measure_minimum(cube_rgb_spins_[index]);
    }
  }
  for (std::size_t set = 0; set < parts_.sliders.size(); ++set) {
    if (!parts_.sliders[set]) {
      continue;
    }
    for (int channel = kColorPanelSetFirst[set]; channel < kColorPanelSetFirst[set] + kColorPanelSetSize[set]; ++channel) {
      const auto index = static_cast<std::size_t>(channel);
      const auto label = hint(full_rows_[index].label).expandedTo(hint(plain_rows_[index].label));
      // As wide as its numbers need: the track gets what a style's size hint would add.
      const QSize full(spin_box_fitting_width(*full_rows_[index].spin), hint(full_rows_[index].spin).height());
      const auto plain = hint(plain_rows_[index].spin);
      m.label_widths[index] = label.width();
      m.letter_height = std::max(m.letter_height, label.height());
      m.full_box_widths[index] = full.width();
      m.full_row_height = std::max({m.full_row_height, label.height(), full.height(), kColorPanelTrackHeight});
      m.plain_box_widths[index] = plain.width();
      m.plain_box_minimums[index] =
          std::max(plain_rows_[index].spin->minimumSizeHint().width(), plain_rows_[index].spin->minimumWidth());
      m.plain_row_height = std::max(m.plain_row_height, plain.height());
      const auto digits = static_cast<int>(QString::number(compact_spins_[index]->maximum()).size());
      const auto compact = compact_box_size(*compact_spins_[index], digits);
      m.compact_box_widths[index] = compact.width();
      m.compact_box_height = std::max(m.compact_box_height, compact.height());
      measure_minimum(full_rows_[index].spin);
      measure_minimum(plain_rows_[index].spin);
    }
  }
  metrics_ = m;
  return metrics_;
}

QSize ColorDockPanel::parts_minimum() const {
  const int width = shown_extent_ >= 0 ? area_->width() : kDefaultPartsWidth;
  return {color_panel_minimum_width(parts_, metrics()), color_panel_heights(parts_, metrics(), width).minimum};
}

void ColorDockPanel::refresh_parts() {
  if (hdr_controls_ == nullptr) {
    return;  // still being built
  }
  metrics_stale_ = true;
  lay_out_parts();
}

void ColorDockPanel::lay_out_parts() {
  const auto geometry = color_panel_geometry(parts_, metrics(), area_->size());
  const auto place = [](QWidget* widget, const QRect& rect, QPoint origin) {
    if (!rect.isNull()) {
      widget->setGeometry(rect.translated(-origin));
    }
    widget->setVisible(!rect.isNull());
  };
  const QPoint page = geometry.content.topLeft();
  page_->setGeometry(geometry.content);
  place(well_, geometry.well, QPoint());
  place(field_, geometry.field, page);
  place(hue_strip_, geometry.hue_strip, page);
  place(wheel_, geometry.wheel, page);

  QRect rgb;
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    rgb |= geometry.rgb_labels[index] | geometry.rgb_boxes[index];
  }
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    place(cube_rgb_labels_[index], geometry.rgb_labels[index], rgb.topLeft());
    place(cube_rgb_spins_[index], geometry.rgb_boxes[index], rgb.topLeft());
    cube_rgb_spins_[index]->setAlignment((geometry.rgb_left_aligned ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
  }
  place(rgb_group_, rgb, geometry.hex_row.topLeft());
  place(hex_label_, geometry.hex_label, geometry.hex_row.topLeft());
  place(hex_edit_, geometry.hex_field, geometry.hex_row.topLeft());
  place(hex_row_, geometry.hex_row, page);

  for (std::size_t index = 0; index < full_rows_.size(); ++index) {
    const auto& row = geometry.plain_rows ? plain_rows_[index] : full_rows_[index];
    const auto& other = geometry.plain_rows ? full_rows_[index] : plain_rows_[index];
    auto* spin = geometry.vertical ? compact_spins_[index] : row.spin;
    for (QWidget* widget : std::array<QWidget*, 5>{other.label, other.track, full_rows_[index].spin,
                                                   plain_rows_[index].spin, compact_spins_[index]}) {
      if (widget != spin) {
        widget->hide();
      }
    }
    row.label->setAlignment(geometry.vertical ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
    row.track->set_vertical(geometry.vertical);
    place(row.label, geometry.rows[index].label, page);
    place(row.track, geometry.rows[index].track, page);
    place(spin, geometry.rows[index].box, page);
  }

  if (const auto minimum = parts_minimum(); minimum != reported_minimum_) {
    reported_minimum_ = minimum;
    area_->updateGeometry();
  }
  if (!area_->isVisible()) {
    return;
  }
  const bool first = shown_extent_ < 0;
  shown_extent_ = geometry.extent;
  auto heights = color_panel_heights(parts_, metrics(), area_->width());
  if (shows_fixed_view()) {
    heights.maximum = kOrdinarySectionHeight;  // the section's, whatever the width
  }
  const bool minimum_changed = first || heights.minimum != shown_heights_.minimum;
  const bool maximum_changed = first || heights.maximum != shown_heights_.maximum;
  shown_heights_ = heights;
  if ((minimum_changed || maximum_changed) && !refit_follows_) {
    emit height_limits_changed(minimum_changed);
  }
}

QString ColorDockPanel::view_token(View view) {
  switch (view) {
    case View::HueCube:
      return QStringLiteral("hueCube");
    case View::RgbSliders:
      return QStringLiteral("rgbSliders");
    case View::HsbSliders:
      return QStringLiteral("hsbSliders");
    case View::CmykSliders:
      return QStringLiteral("cmykSliders");
    case View::Wheel:
      return QStringLiteral("wheel");
  }
  return QStringLiteral("hueCube");
}

std::optional<ColorDockPanel::View> ColorDockPanel::view_from_token(const QString& token) {
  for (const auto view : kViews) {
    if (token == view_token(view)) {
      return view;
    }
  }
  return std::nullopt;
}

int ColorDockPanel::chrome_height() const {
  const int hdr = hdr_controls_->isVisibleTo(this) ? hdr_controls_->sizeHint().height() + kPanelSpacing : 0;
  return 2 * kPanelMargin + hdr;
}

int ColorDockPanel::fitted_height() const {
  // Asked for an expand or a refit only, which can come before the layout request that a new
  // style or language posts.
  metrics_stale_ = true;
  if (refit_size_.height > 0) {
    return chrome_height() + refit_size_.height;
  }
  if (refit_size_.extent == 0 && view_of_parts(parts_) == View::HueCube) {
    return 0;
  }
  const int width = shown_extent_ >= 0 ? area_->width() : kDefaultPartsWidth;
  return chrome_height() + color_panel_heights(parts_, metrics(), width, refit_size_.extent).opening;
}

int ColorDockPanel::maximum_section_height(int header_height) const {
  if (shows_fixed_view()) {
    return kOrdinarySectionHeight;
  }
  if (shown_extent_ < 0) {
    return QWIDGETSIZE_MAX;
  }
  const auto heights = color_panel_heights(parts_, metrics(), area_->width());
  const int height = header_height + chrome_height() + heights.maximum;
  return heights.ordinary_cap ? std::max(kOrdinarySectionHeight, height) : height;
}

void ColorDockPanel::set_hdr_controls_visible(bool visible) {
  if (hdr_controls_->isVisibleTo(this) == visible) {
    return;
  }
  const auto size = shows_fixed_view() ? DraggedSize{} : dragged_size();
  hdr_controls_->setVisible(visible);
  request_refit(size);
}

QAction* ColorDockPanel::view_action(View view) const {
  return view_actions_[static_cast<std::size_t>(view_index(view))];
}

QWidget* ColorDockPanel::channel_track(Channel channel) const {
  return full_rows_[static_cast<std::size_t>(channel_index(channel))].track;
}

QSpinBox* ColorDockPanel::channel_spin(Channel channel) const {
  return full_rows_[static_cast<std::size_t>(channel_index(channel))].spin;
}

QSpinBox* ColorDockPanel::cube_rgb_spin(Channel channel) const {
  const auto index = static_cast<std::size_t>(channel_index(channel));
  return index < cube_rgb_spins_.size() ? cube_rgb_spins_[index] : nullptr;
}

QWidget* ColorDockPanel::wheel_channel_track(Channel channel) const {
  return plain_rows_[static_cast<std::size_t>(channel_index(channel))].track;
}

QSpinBox* ColorDockPanel::wheel_channel_spin(Channel channel) const {
  return plain_rows_[static_cast<std::size_t>(channel_index(channel))].spin;
}

QSpinBox* ColorDockPanel::vertical_channel_spin(Channel channel) const {
  return compact_spins_[static_cast<std::size_t>(channel_index(channel))];
}

int ColorDockPanel::channel_value(Channel channel) const {
  switch (channel) {
    case Channel::Red:
      return rgb_.red();
    case Channel::Green:
      return rgb_.green();
    case Channel::Blue:
      return rgb_.blue();
    case Channel::Hue:
      return hue_;
    case Channel::Saturation:
      return percent_from_byte(saturation_);
    case Channel::Brightness:
      return percent_from_byte(value_);
    case Channel::Cyan:
    case Channel::Magenta:
    case Channel::Yellow:
    case Channel::Black:
      return cmyk_[ink_index(channel)];
  }
  return 0;
}

int ColorDockPanel::channel_maximum(Channel channel) {
  switch (channel) {
    case Channel::Hue:
      return 359;
    case Channel::Saturation:
    case Channel::Brightness:
    case Channel::Cyan:
    case Channel::Magenta:
    case Channel::Yellow:
    case Channel::Black:
      return 100;
    default:
      return 255;
  }
}

QColor ColorDockPanel::channel_color(Channel channel, int level) const {
  switch (channel) {
    case Channel::Red:
      return QColor(level, rgb_.green(), rgb_.blue());
    case Channel::Green:
      return QColor(rgb_.red(), level, rgb_.blue());
    case Channel::Blue:
      return QColor(rgb_.red(), rgb_.green(), level);
    case Channel::Hue:
      return QColor::fromHsv(std::clamp(level, 0, 359), saturation_, value_);
    case Channel::Saturation:
      return QColor::fromHsv(hue_, byte_from_percent(level), value_);
    case Channel::Brightness:
      return QColor::fromHsv(hue_, saturation_, byte_from_percent(level));
    case Channel::Cyan:
    case Channel::Magenta:
    case Channel::Yellow:
    case Channel::Black: {
      auto cmyk = cmyk_;
      cmyk[ink_index(channel)] = std::clamp(level, 0, 100);
      return color_from_cmyk(cmyk);
    }
  }
  return rgb_;
}

QColor ColorDockPanel::color_from_cmyk(const std::array<int, 4>& cmyk) const {
  const auto space = cmyk_space_ != nullptr ? cmyk_space_ : working_cmyk_space();
  const auto rgb = space->rgb_from_cmyk({static_cast<double>(cmyk[0]), static_cast<double>(cmyk[1]),
                                         static_cast<double>(cmyk[2]), static_cast<double>(cmyk[3])});
  return QColor(rgb.red, rgb.green, rgb.blue);
}

void ColorDockPanel::update_cmyk() {
  auto space = working_cmyk_space();
  if (space == cmyk_space_ && cmyk_color_.isValid() && cmyk_color_.rgb() == rgb_.rgb()) {
    return;
  }
  // The Color Picker window's conversion and rounding, so both show the same numbers.
  const auto ink = space->cmyk_from_rgb({static_cast<std::uint8_t>(rgb_.red()),
                                         static_cast<std::uint8_t>(rgb_.green()),
                                         static_cast<std::uint8_t>(rgb_.blue())});
  cmyk_ = {static_cast<int>(std::lround(ink.cyan)), static_cast<int>(std::lround(ink.magenta)),
           static_cast<int>(std::lround(ink.yellow)), static_cast<int>(std::lround(ink.black))};
  cmyk_color_ = rgb_;
  cmyk_space_ = std::move(space);
}

void ColorDockPanel::working_cmyk_space_changed() {
  cmyk_color_ = QColor();
  update_cmyk();
  refresh_channel_views();
}

void ColorDockPanel::set_channel(Channel channel, int level) {
  level = std::clamp(level, 0, channel_maximum(channel));
  if (level == channel_value(channel)) {
    return;
  }
  QColor color;
  switch (channel) {
    case Channel::Red:
    case Channel::Green:
    case Channel::Blue:
      color = channel_color(channel, level);
      take_slider_color(color);
      break;
    case Channel::Cyan:
    case Channel::Magenta:
    case Channel::Yellow:
    case Channel::Black:
      // The inks stay as set: they are the source of this color.
      cmyk_[ink_index(channel)] = level;
      color = color_from_cmyk(cmyk_);
      cmyk_color_ = color;
      take_slider_color(color);
      break;
    case Channel::Hue:
      hue_ = level;
      color = QColor::fromHsv(hue_, saturation_, value_);
      break;
    case Channel::Saturation:
      saturation_ = byte_from_percent(level);
      color = QColor::fromHsv(hue_, saturation_, value_);
      break;
    case Channel::Brightness:
      value_ = byte_from_percent(level);
      color = QColor::fromHsv(hue_, saturation_, value_);
      break;
  }
  produce_foreground(color);
  update_hsv_views(true);
  emit_pick(color);
}

void ColorDockPanel::take_slider_color(QColor color) {
  int color_hue = 0;
  int color_saturation = 0;
  int color_value = 0;
  color.getHsv(&color_hue, &color_saturation, &color_value);
  // A gray has no hue: keep the one shown. Black has no saturation either.
  if (color_hue >= 0) {
    hue_ = std::clamp(color_hue, 0, 359);
  }
  if (color_value > 0) {
    saturation_ = std::clamp(color_saturation, 0, 255);
  }
  value_ = std::clamp(color_value, 0, 255);
}

void ColorDockPanel::begin_channel_drag() {
  picking_ = true;
  pick_background_ = false;
}

void ColorDockPanel::end_channel_drag() {
  end_field_pick();
}

void ColorDockPanel::set_colors(QColor foreground, QColor background) {
  foreground_chip_->set_color(foreground);
  background_chip_->set_color(background);
  // A foreground drag owns the field until its release; the canvas may hand back a
  // palette-snapped color, which must not move the crosshair under the pointer.
  if (picking_ && !pick_background_) {
    return;
  }
  if (foreground.rgb() != produced_foreground_.rgb() || !produced_foreground_.isValid()) {
    adopt_foreground(foreground);
  }
}

void ColorDockPanel::adopt_foreground(QColor color) {
  if (!color.isValid()) {
    return;
  }
  int color_hue = 0;
  int color_saturation = 0;
  int color_value = 0;
  color.getHsv(&color_hue, &color_saturation, &color_value);
  // A gray has no hue: keep the field on the one it showed.
  const auto new_hue = color_hue >= 0 ? std::clamp(color_hue, 0, 359) : hue_;
  const auto new_saturation = std::clamp(color_saturation, 0, 255);
  const auto new_value = std::clamp(color_value, 0, 255);
  produce_foreground(color);
  if (new_hue == hue_ && new_saturation == saturation_ && new_value == value_) {
    return;
  }
  const bool hue_changed = new_hue != hue_;
  hue_ = new_hue;
  saturation_ = new_saturation;
  value_ = new_value;
  update_hsv_views(hue_changed);
  refresh_channel_views();
}

void ColorDockPanel::produce_foreground(QColor color) {
  produced_foreground_ = color;
  rgb_ = QColor(color.rgb());
  update_cmyk();
  refresh_channel_views();
}

void ColorDockPanel::refresh_channel_views() {
  // Signals blocked: showing a value is not an edit, so nothing loops back.
  const auto show = [this](Channel channel, QSpinBox* spin) {
    const QSignalBlocker blocker(spin);
    spin->setValue(channel_value(channel));
  };
  for (const auto* rows : {&full_rows_, &plain_rows_}) {
    for (std::size_t index = 0; index < rows->size(); ++index) {
      show(static_cast<Channel>(index), (*rows)[index].spin);
      if ((*rows)[index].track->isVisible()) {
        (*rows)[index].track->update();
      }
    }
  }
  for (std::size_t index = 0; index < compact_spins_.size(); ++index) {
    show(static_cast<Channel>(index), compact_spins_[index]);
  }
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    show(static_cast<Channel>(index), cube_rgb_spins_[index]);
  }
  show_hex(false);
}

void ColorDockPanel::show_hex(bool force) {
  if (hex_edit_ == nullptr) {
    return;
  }
  // Text being typed that already names the foreground stays as typed, so applying a
  // whole value never rewrites the field under the caret.
  if (!force && hex_edit_->hasFocus()) {
    const auto typed = parse_panel_color(hex_edit_->text());
    if (typed.isValid() && QColor(typed.rgb()).rgb() == rgb_.rgb()) {
      return;
    }
  }
  const QSignalBlocker blocker(hex_edit_);
  hex_edit_->setText(rgb_.name(QColor::HexRgb).mid(1).toUpper());
}

void ColorDockPanel::apply_hex_text(bool finished) {
  auto text = hex_edit_->text();
  // A typed or pasted "#" comes out at once; the caret keeps its place among the digits.
  if (text.contains(QLatin1Char('#'))) {
    const auto caret = hex_edit_->cursorPosition() - text.left(hex_edit_->cursorPosition()).count(QLatin1Char('#'));
    text.remove(QLatin1Char('#'));
    const QSignalBlocker blocker(hex_edit_);
    hex_edit_->setText(text);
    hex_edit_->setCursorPosition(static_cast<int>(caret));
  }
  const auto parsed = finished || is_whole_hex(text) ? parse_panel_color(text) : QColor();
  if (parsed.isValid()) {
    // The stored foreground is opaque RGB: a "#RRGGBBAA" entry's alpha is dropped.
    const QColor color(parsed.red(), parsed.green(), parsed.blue());
    if (color.rgb() != rgb_.rgb()) {
      take_slider_color(color);
      produce_foreground(color);
      update_hsv_views(true);
      emit_pick(color);
    }
  }
  if (finished) {
    show_hex(true);
  }
}

bool ColorDockPanel::begin_field_pick(Qt::KeyboardModifiers modifiers, Qt::MouseButton button) {
  if (button != Qt::LeftButton && button != Qt::RightButton) {
    return false;
  }
  // Decided once per press from the press event itself: releasing Alt mid-drag keeps
  // setting the background, as the Pick tool's Alt-click does.
  picking_ = true;
  pick_background_ = button == Qt::RightButton || (modifiers & Qt::AltModifier) != 0;
  return true;
}

void ColorDockPanel::end_field_pick() {
  const bool was_picking = picking_;
  picking_ = false;
  pick_background_ = false;
  if (was_picking) {
    emit pick_finished();
  }
}

void ColorDockPanel::emit_pick(QColor color) {
  emit color_picked(color, picking_ && pick_background_);
}

void ColorDockPanel::set_saturation_value_from_point(QPoint point, QSize size) {
  // The same mapping as the picker window's field, edges snapping to 0 and 255.
  const auto max_x = std::max(1, size.width() - 1);
  const auto max_y = std::max(1, size.height() - 1);
  const int x = std::clamp(point.x(), 0, max_x);
  const int y = std::clamp(point.y(), 0, max_y);
  const int saturation = x <= 2 ? 0 : (x >= max_x - 2 ? 255 : rounded_scaled_channel(x, max_x, 255));
  const int value = y <= 2 ? 255 : (y >= max_y - 2 ? 0 : 255 - rounded_scaled_channel(y, max_y, 255));
  const auto color = QColor::fromHsv(hue_, saturation, value);
  if (picking_ && pick_background_) {
    // The background takes the color under the pointer; the field keeps showing the
    // foreground.
    emit_pick(color);
    return;
  }
  saturation_ = saturation;
  value_ = value;
  produce_foreground(color);
  update_hsv_views(false);
  emit_pick(color);
}

void ColorDockPanel::set_hue_degrees(int hue) {
  hue = std::clamp(hue, 0, 359);
  if (picking_ && pick_background_) {
    // The color under the pointer: the strip and the wheel's ring show each hue at full
    // strength.
    emit_pick(QColor::fromHsv(hue, 255, 255));
    return;
  }
  hue_ = hue;
  const auto color = QColor::fromHsv(hue_, saturation_, value_);
  produce_foreground(color);
  update_hsv_views(true);
  emit_pick(color);
}

void ColorDockPanel::update_hsv_views(bool hue_changed) {
  field_->update();
  wheel_->update();
  if (hue_changed) {
    hue_strip_->update();
  }
}

void ColorDockPanel::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event->type() == QEvent::LanguageChange) {
    retranslate();
  }
  if (event->type() == QEvent::LanguageChange || event->type() == QEvent::FontChange ||
      event->type() == QEvent::StyleChange) {
    refresh_parts();
  }
}

bool ColorDockPanel::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::LayoutRequest) {
    refresh_parts();
  }
  return QWidget::eventFilter(watched, event);
}

void ColorDockPanel::retranslate() {
  const auto hint = resolve_modifier_names(
      tr("Click or drag to set the foreground color. Right-click, right-drag, %ALT%-click or %ALT%-drag to set the background color."));
  field_->setToolTip(hint);
  hue_strip_->setToolTip(hint);
  wheel_->setToolTip(hint);
  settings_button_->setToolTip(tr("Color panel settings"));
  settings_button_->setAccessibleName(tr("Color panel settings"));
  const std::array<QString, kViewCount> view_names = {tr("Hue Cube"), tr("RGB Sliders"), tr("HSV Sliders"),
                                                       tr("CMYK Sliders"), tr("Wheel")};
  for (std::size_t index = 0; index < view_names.size(); ++index) {
    view_actions_[index]->setText(view_names[index]);
    view_actions_[index]->setToolTip(view_names[index]);
  }
  const auto name_action = [](QAction* action, const QString& text) {
    action->setText(text);
    action->setToolTip(text);
  };
  name_action(quick_menu_->menuAction(), tr("Quick Layouts"));
  for (std::size_t set = 0; set < set_actions_.size(); ++set) {
    name_action(set_actions_[set], view_names[set + 1]);
  }
  name_action(orientation_menu_->menuAction(), tr("Slider Orientation"));
  name_action(orientation_actions_[0], tr("Horizontal"));
  name_action(orientation_actions_[1], tr("Vertical"));
  name_action(control_actions_[0], tr("No Cube or Wheel"));
  name_action(control_actions_[1], view_names[0]);
  name_action(control_actions_[2], view_names[4]);
  name_action(position_menu_->menuAction(), tr("Cube or Wheel Position"));
  name_action(position_actions_[0], tr("Above Sliders"));
  name_action(position_actions_[1], tr("Below Sliders"));
  name_action(position_actions_[2], tr("Beside Sliders"));
  name_action(fields_action_, tr("Hex and RGB Fields"));
  name_action(swatches_action_, tr("Color Swatches"));
  // One-letter row labels, the channel's name in the tooltip. Channel::Brightness is V and Value, as in
  // the color windows: a second B would read as blue (GitHub issue 872).
  const std::array<QString, kChannelCount> letters = {
      tr("R", "Red channel"), tr("G", "Green channel"), tr("B", "Blue channel"), tr("H", "Hue"),
      tr("S", "Saturation"),  tr("V", "Value"),         tr("C", "Cyan ink"),     tr("M", "Magenta ink"),
      tr("Y", "Yellow ink"),  tr("K", "Black ink")};
  const std::array<QString, kChannelCount> names = {
      tr("Red"),  tr("Green"),   tr("Blue"),   tr("Hue"),  tr("Saturation"), tr("Value", "HSV color channel"),
      tr("Cyan"), tr("Magenta"), tr("Yellow"), tr("Black")};
  const auto name_row = [&](std::size_t channel, QLabel* label, QWidget* track, QSpinBox* spin) {
    label->setText(letters[channel]);
    label->setToolTip(names[channel]);
    if (track != nullptr) {
      track->setToolTip(names[channel]);
    }
    spin->setToolTip(names[channel]);
    spin->setAccessibleName(names[channel]);
  };
  for (std::size_t index = 0; index < full_rows_.size(); ++index) {
    for (const auto* row : {&full_rows_[index], &plain_rows_[index]}) {
      name_row(index, row->label, row->track, row->spin);
    }
    // A bare number names its unit here.
    const auto* with_unit = qobject_cast<const UnitIntSpinBox*>(compact_spins_[index]);
    const auto name = with_unit != nullptr
                          ? tr("%1 (%2)", "color channel and its unit").arg(names[index], spin_unit_suffix(with_unit->native_unit()).trimmed())
                          : names[index];
    compact_spins_[index]->setToolTip(name);
    compact_spins_[index]->setAccessibleName(name);
  }
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    name_row(index, cube_rgb_labels_[index], nullptr, cube_rgb_spins_[index]);
  }
  hex_edit_->setToolTip(tr("Foreground color as hexadecimal (#RRGGBB). Type or paste a value or a color name."));
  hex_edit_->setAccessibleName(tr("Foreground color hex value"));
}

}  // namespace patchy::ui
