#include "ui/color_dock_panel.hpp"

#include "color/color_management.hpp"
#include "ui/action_icons.hpp"
#include "ui/background_pick_cursor.hpp"
#include "ui/color_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/modifier_names.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/unit_spin_box.hpp"

#include <QAction>
#include <QActionGroup>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace patchy::ui {

namespace {

// The well, laid out by hand like the tool palette's: the foreground swatch over the
// background swatch, swap glyph in the free upper-right corner, default glyph in the
// free lower-left one.
constexpr int kWellWidth = 42;
constexpr int kWellHeight = 44;
constexpr int kFieldMinimum = 72;
// The cube's field and strip may get shorter than wide: with the hex and RGB row under
// them (GitHub issue 577) the cube still needs no more height than a slider view, so
// switching to one can shrink the section.
constexpr int kFieldMinimumHeight = 40;
constexpr int kTrackHeight = 14;
// The smallest the wheel gets. The Wheel view's minimum height is usually its four rows'.
constexpr int kWheelMinimum = 64;
// The height the Wheel view opens at, and so the wheel's size (GitHub issue 870).
constexpr int kWheelPreferredHeight = 156;
// The rows beside the wheel: the gap between a letter and its field, the smallest gap between
// rows (on a short panel), and the gap between box rows and between slider rows.
constexpr int kColumnLabelSpacing = 4;
constexpr int kColumnRowSpacing = 2;
constexpr int kBoxRowSpacing = 4;
constexpr int kSliderRowSpacing = 6;

constexpr std::array<ColorDockPanel::View, 5> kViews = {
    ColorDockPanel::View::HueCube, ColorDockPanel::View::RgbSliders, ColorDockPanel::View::HsbSliders,
    ColorDockPanel::View::CmykSliders, ColorDockPanel::View::Wheel};

int view_index(ColorDockPanel::View view) { return static_cast<int>(view); }
int channel_index(ColorDockPanel::Channel channel) { return static_cast<int>(channel); }
// Cyan..Black as 0..3.
std::size_t ink_index(ColorDockPanel::Channel channel) {
  return static_cast<std::size_t>(channel_index(channel) - channel_index(ColorDockPanel::Channel::Cyan));
}
bool is_ink(ColorDockPanel::Channel channel) {
  return channel_index(channel) >= channel_index(ColorDockPanel::Channel::Cyan);
}
// Hue, Saturation and Brightness as 0..2, the rows beside the wheel; nullopt for the others.
std::optional<std::size_t> wheel_row_index(ColorDockPanel::Channel channel) {
  const int row = channel_index(channel) - channel_index(ColorDockPanel::Channel::Hue);
  return row >= 0 && row < 3 ? std::optional<std::size_t>(static_cast<std::size_t>(row)) : std::nullopt;
}

// 0..100 percent from 0..255 and back; every percent survives the round trip.
int percent_from_byte(int value) { return static_cast<int>(std::lround(value * 100.0 / 255.0)); }
int byte_from_percent(int percent) { return static_cast<int>(std::lround(std::clamp(percent, 0, 100) * 2.55)); }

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
// or drag sets the channel.
class ColorChannelTrack final : public QWidget {
public:
  ColorChannelTrack(ColorDockPanel& panel, ColorDockPanel::Channel channel, QWidget* parent)
      : QWidget(parent), panel_(panel), channel_(channel) {
    setCursor(Qt::PointingHandCursor);
    setMinimumSize(48, kTrackHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFocusPolicy(Qt::NoFocus);
  }

  [[nodiscard]] QSize sizeHint() const override { return {120, kTrackHeight}; }

protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    const int track_width = std::max(1, width());
    const int maximum = ColorDockPanel::channel_maximum(channel_);
    QImage track(track_width, 1, QImage::Format_RGB32);
    auto* scanline = reinterpret_cast<QRgb*>(track.scanLine(0));
    for (int x = 0; x < track_width; ++x) {
      scanline[x] = panel_.channel_color(channel_, rounded_scaled_channel(x, track_width - 1, maximum)).rgb();
    }
    QPainter painter(this);
    painter.drawImage(rect(), track);
    painter.setPen(QPen(theme().field_border, 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));

    // The marker reads over any color, as the hue strip's does.
    const double marker_x =
        static_cast<double>(panel_.channel_value(channel_)) / std::max(1, maximum) * (track_width - 1);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(0, 0, 0), 3.0));
    painter.drawLine(QPointF(marker_x, 0.0), QPointF(marker_x, height() - 1.0));
    painter.setPen(QPen(QColor(245, 245, 245), 1.0));
    painter.drawLine(QPointF(marker_x, 0.0), QPointF(marker_x, height() - 1.0));
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      panel_.begin_channel_drag();
      set_from_x(event->position().toPoint().x());
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if ((event->buttons() & Qt::LeftButton) != 0) {
      set_from_x(event->position().toPoint().x());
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
  void set_from_x(int x) {
    const int track_width = std::max(1, width());
    panel_.set_channel(channel_, rounded_scaled_channel(std::clamp(x, 0, track_width - 1), track_width - 1,
                                                        ColorDockPanel::channel_maximum(channel_)));
  }

  ColorDockPanel& panel_;
  ColorDockPanel::Channel channel_;
};

// The Wheel view's page (GitHub issues 865 and 870), laid out by hand: the wheel at the left,
// a square as tall as the page, and a column of four rows to its right: the hex field, then H,
// S and B. The wheel is sized first; the room left beside it, never a fixed page width, picks
// the column's form:
//  - H, S and B as slider rows (letter, track, box) once a track gets kTrackMinimumWidth, and
//    the R, G and B boxes after the hex field once its line has room for them;
//  - with less room (a tall page has a larger wheel) a letter and a box in each row and the
//    track under the box, when the page is tall enough for these lines;
//  - on a page too narrow and too short for either, a letter and a box in each row, the column
//    at most kBoxColumnMaximumWidth wide.
// Tracks and hex field then grow until the column is kSliderColumnMaximumWidth wide, and the
// block of wheel and column is centered across a wider page. When the page is too narrow for
// the letters and boxes, the wheel first shrinks toward kUsableWheel with the boxes at their
// minimum width, then the letters hide, then the column is clipped at its right edge; the wheel
// never goes below min(page height, kUsableWheel) for it. Every choice follows from the page's
// size and size hints that do not depend on the form shown, so no width can switch back and
// forth, and the sliders never go away as the page gets wider or taller.
class ColorWheelViewPage final : public QWidget {
public:
  static constexpr int kGap = 8;
  static constexpr int kUsableWheel = 96;
  static constexpr int kBoxColumnMaximumWidth = 116;
  static constexpr int kSliderColumnMaximumWidth = 300;
  static constexpr int kTrackMinimumWidth = 60;
  static constexpr int kTrackSpacing = 6;
  // A track under its box: the lowest it gets, and the gap to the box.
  static constexpr int kLowTrackHeight = 10;
  static constexpr int kTrackBelowBoxSpacing = 2;
  // The hex row and the H, S and B rows.
  static constexpr int kRowCount = 4;
  static constexpr int kTrackCount = 3;

  // The hex row, which the cube shares: its "#" label, its field and its R, G, B group.
  struct HexRow {
    QWidget* row{nullptr};
    QWidget* label{nullptr};
    QWidget* field{nullptr};
    QWidget* rgb_group{nullptr};
  };
  struct ChannelRow {
    QWidget* label{nullptr};
    QWidget* track{nullptr};
    QWidget* spin{nullptr};
  };

  ColorWheelViewPage(ColorWheelWidget* wheel, const HexRow& hex, QWidget* parent)
      : QWidget(parent), wheel_(wheel), hex_(hex) {
    wheel_->setParent(this);
  }

  void set_channel_rows(const std::array<ChannelRow, 3>& rows) { rows_ = rows; }

  [[nodiscard]] QSize sizeHint() const override {
    return {kUsableWheel + kGap + kBoxColumnMaximumWidth, std::max(kUsableWheel, minimum_height())};
  }
  [[nodiscard]] QSize minimumSizeHint() const override { return {kWheelMinimum, minimum_height()}; }

  // Places everything for the page's current size. Nothing to do while the cube has the hex row.
  void relayout() {
    if (hex_.row->parentWidget() != this) {
      return;
    }
    const int w = width();
    const int h = height();
    int label_width = hex_.label->sizeHint().width();
    int spin_width = 0;
    int box_height = hex_.field->sizeHint().height();
    const int hex_minimum = std::max(hex_.field->minimumSizeHint().width(), hex_.field->minimumWidth());
    int box_minimum = hex_minimum;
    for (const auto& row : rows_) {
      const auto hint = row.spin->sizeHint();
      label_width = std::max(label_width, row.label->sizeHint().width());
      spin_width = std::max(spin_width, hint.width());
      box_height = std::max(box_height, hint.height());
      box_minimum = std::max({box_minimum, row.spin->minimumSizeHint().width(), row.spin->minimumWidth()});
    }
    // From the column's left edge to its fields.
    const int lead = label_width + kColumnLabelSpacing;

    const int usable = std::min(h, kUsableWheel);
    int side = std::min(h, w - kGap - (lead + box_minimum));
    const bool show_labels = side >= usable;
    if (!show_labels) {
      side = std::max(std::min(h, w - kGap - box_minimum), usable);
    }
    side = std::clamp(side, 0, std::max(0, std::min(w, h)));
    const int room = std::max(0, w - side - kGap);

    // The tracks under the boxes are as wide as the boxes, so that form needs only the height.
    const int stacked_height =
        kRowCount * std::min(minimum_row_height(), box_height) +
        kTrackCount * (kTrackBelowBoxSpacing + kLowTrackHeight + kColumnRowSpacing);
    const int sliders_need = lead + kTrackMinimumWidth + kTrackSpacing + spin_width;
    const int rgb_needs = lead + hex_minimum + kColumnLabelSpacing + hex_.rgb_group->minimumSizeHint().width();
    // Slider rows only on a page wide enough to keep them until it is tall enough for tracks
    // under the boxes: on a narrower one they would go and come back as it gets taller.
    const bool sliders = show_labels && room >= sliders_need && w >= stacked_height + kGap + sliders_need;
    const bool stacked = show_labels && !sliders && h >= stacked_height;
    const bool rgb = sliders && room >= rgb_needs;
    const int widest = sliders   ? std::max({kSliderColumnMaximumWidth, sliders_need, rgb ? rgb_needs : 0})
                       : stacked ? sliders_need
                                 : kBoxColumnMaximumWidth;
    const int column_width = std::min(room, widest);
    // Width the block does not need is split evenly on both sides (the #865 follow-up).
    const int left = std::max(0, w - (side + kGap + column_width)) / 2;
    const int column_x = left + side + kGap;
    const int field_x = column_x + (show_labels ? lead : 0);
    const int field_width = std::max(0, column_x + column_width - field_x);

    // The rows close up, then get lower, before they would leave a short page. Tracks under the
    // boxes get lower before the gap to the next box does, so each reads as its own box's.
    constexpr int kSmallestGaps = (kRowCount - 1) * kColumnRowSpacing;
    const int below_boxes = stacked ? kTrackCount * (kTrackBelowBoxSpacing + kLowTrackHeight) : 0;
    const int row_height = std::clamp((h - below_boxes - kSmallestGaps) / kRowCount, 0, box_height);
    const int track_height =
        stacked ? std::clamp((h - kRowCount * row_height) / kTrackCount - kBoxRowSpacing - kTrackBelowBoxSpacing,
                             kLowTrackHeight, kTrackHeight)
                : kTrackHeight;
    const int track_step = stacked ? kTrackBelowBoxSpacing + track_height : 0;
    const int lines_height = kRowCount * row_height + kTrackCount * track_step;
    const int gap = std::clamp((h - lines_height) / (kRowCount - 1), kColumnRowSpacing,
                               sliders || stacked ? kSliderRowSpacing : kBoxRowSpacing);
    int y = std::max(0, h - (lines_height + (kRowCount - 1) * gap)) / 2;

    wheel_->setGeometry(left, (h - side) / 2, side, side);
    // "#" takes the letters' width, so the hex field starts where the other rows' fields do.
    hex_.label->setFixedWidth(label_width);
    hex_.label->setVisible(show_labels);
    hex_.rgb_group->setVisible(rgb);
    hex_.row->setGeometry(column_x, y, column_width, row_height);
    hex_.row->layout()->activate();
    y += row_height + gap;
    for (const auto& row : rows_) {
      row.label->setGeometry(column_x, y, label_width, row_height);
      if (sliders) {
        row.track->setGeometry(field_x, y + (row_height - track_height) / 2,
                               field_width - kTrackSpacing - spin_width, track_height);
        row.spin->setGeometry(column_x + column_width - spin_width, y, spin_width, row_height);
      } else {
        row.spin->setGeometry(field_x, y, field_width, row_height);
        if (stacked) {
          row.track->setGeometry(field_x, y + row_height + kTrackBelowBoxSpacing, field_width, track_height);
        }
      }
      row.label->setVisible(show_labels);
      row.track->setVisible(sliders || stacked);
      y += row_height + track_step + gap;
    }
  }

protected:
  void resizeEvent(QResizeEvent* event) override {
    QWidget::resizeEvent(event);
    relayout();
  }

  void showEvent(QShowEvent* event) override {
    QWidget::showEvent(event);
    refresh_hints();
  }

  bool event(QEvent* event) override {
    // A child's size hint changed (a font, a language): this page has no layout to tell.
    if (event->type() == QEvent::LayoutRequest) {
      refresh_hints();
    }
    return QWidget::event(event);
  }

private:
  // A row at its lowest: the theme's minimum height for a field, or its text's.
  [[nodiscard]] int minimum_row_height() const {
    int row_height = 0;
    for (auto* field : {hex_.field, rows_[0].spin, rows_[1].spin, rows_[2].spin}) {
      if (field != nullptr) {
        field->ensurePolished();
        row_height = std::max({row_height, field->minimumHeight(), field->fontMetrics().height() + 4});
      }
    }
    return row_height;
  }

  [[nodiscard]] int minimum_height() const {
    return std::max(kWheelMinimum, kRowCount * minimum_row_height() + (kRowCount - 1) * kColumnRowSpacing);
  }

  void refresh_hints() {
    if (const int minimum = minimum_height(); minimum != reported_minimum_) {
      reported_minimum_ = minimum;
      updateGeometry();
    }
    relayout();
  }

  ColorWheelWidget* wheel_;
  HexRow hex_;
  std::array<ChannelRow, 3> rows_{};
  int reported_minimum_{0};
};

ColorDockPanel::ColorDockPanel(QAction* swap_colors, QAction* default_colors, QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("colorPanel"));
  // A click in the field or the strip (both NoFocus) gives the PANEL the focus rather than
  // whatever container above it accepts click focus, so MainWindow can tell a pick here from
  // clicking off an open text session, which commits it (GitHub issue 371).
  setFocusPolicy(Qt::ClickFocus);

  auto* well = new QWidget(this);
  well->setObjectName(QStringLiteral("colorPanelWell"));
  well->setFixedSize(kWellWidth, kWellHeight);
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

  // The views (GitHub issue 404) are picked from the settings gear, which MainWindow puts
  // at the right end of the panel's title row (PanelSpec::header_widget). It is the only
  // place to switch them.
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
  view_group_ = new QActionGroup(this);
  view_group_->setExclusive(true);
  const std::array<const char*, kViewCount> action_names = {
      "colorPanelViewHueCubeAction", "colorPanelViewRgbSlidersAction", "colorPanelViewHsbSlidersAction",
      "colorPanelViewCmykSlidersAction", "colorPanelViewWheelAction"};
  for (const auto view : kViews) {
    auto* action = new QAction(this);
    action->setObjectName(QString::fromLatin1(action_names[static_cast<std::size_t>(view_index(view))]));
    action->setCheckable(true);
    action->setMenuRole(QAction::NoRole);
    view_group_->addAction(action);
    view_menu_->addAction(action);
    connect(action, &QAction::triggered, this, [this, view] { set_view(view); });
    view_actions_[static_cast<std::size_t>(view_index(view))] = action;
  }
  view_actions_[0]->setChecked(true);
  settings_button_->setMenu(view_menu_);

  // The Hue Cube.
  auto* cube = new QWidget(this);
  cube->setObjectName(QStringLiteral("colorPanelHueCubeView"));
  field_ = new ColorPlaneWidget(*this, cube);
  field_->setObjectName(QStringLiteral("colorPanelField"));
  field_->setMinimumSize(kFieldMinimum, kFieldMinimumHeight);
  field_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  field_->setFocusPolicy(Qt::NoFocus);
  hue_strip_ = new HueSliderWidget(*this, cube);
  hue_strip_->setObjectName(QStringLiteral("colorPanelHueStrip"));
  hue_strip_->setMinimumSize(HueSliderWidget::kDefaultWidth, kFieldMinimumHeight);
  hue_strip_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  hue_strip_->setFocusPolicy(Qt::NoFocus);
  // Alt over either shows the background cursor, and a right press does too (a right
  // pick sets the background). The Foreground Color window does the same through its
  // background pick handler; the other picker windows edit one color and do neither.
  field_cursor_ = new BackgroundPickCursor(field_, true);
  hue_strip_cursor_ = new BackgroundPickCursor(hue_strip_, true);
  auto* cube_row = new QHBoxLayout;
  cube_row->setContentsMargins(0, 0, 0, 0);
  cube_row->setSpacing(8);
  cube_row->addWidget(field_, 1);
  cube_row->addWidget(hue_strip_);
  // The foreground as numbers under the cube (GitHub issue 577): a hex field that typing or
  // Ctrl+V replaces, like the color window's HTML field, and R, G, B boxes. Each commit of a
  // value is one pick of the foreground; showing a color never is one. The "#" is a label
  // before the field, so the field holds and copies the bare digits. The row is one widget
  // that place_hex_row moves beside the wheel in the Wheel view (GitHub issue 865), with the
  // same fields and wiring; there R, G and B come off it while the panel is narrow.
  hex_row_ = new QWidget(cube);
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
  auto* rgb_row = new QHBoxLayout(rgb_group_);
  // 8 px from the hex field with the row's own spacing, 6 px from one box to the next letter.
  rgb_row->setContentsMargins(4, 0, 0, 0);
  rgb_row->setSpacing(kColumnLabelSpacing);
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
    if (index > 0) {
      rgb_row->addSpacing(2);
    }
    rgb_row->addWidget(label);
    rgb_row->addWidget(spin);
  }
  auto* input_row = new QHBoxLayout(hex_row_);
  input_row->setContentsMargins(0, 0, 0, 0);
  input_row->setSpacing(kColumnLabelSpacing);
  input_row->addWidget(hex_label_);
  input_row->addWidget(hex_edit_, 1);
  input_row->addWidget(rgb_group_);
  cube_layout_ = new QVBoxLayout(cube);
  cube_layout_->setContentsMargins(0, 0, 0, 0);
  cube_layout_->setSpacing(6);
  cube_layout_->addLayout(cube_row, 1);
  cube_layout_->addWidget(hex_row_);

  views_ = new QStackedWidget(this);
  views_->setObjectName(QStringLiteral("colorPanelViews"));
  views_->addWidget(cube);
  auto* rgb = build_slider_page(Channel::Red, 3);
  rgb->setObjectName(QStringLiteral("colorPanelRgbSlidersView"));
  views_->addWidget(rgb);
  auto* hsb = build_slider_page(Channel::Hue, 3);
  hsb->setObjectName(QStringLiteral("colorPanelHsbSlidersView"));
  views_->addWidget(hsb);
  auto* cmyk = build_slider_page(Channel::Cyan, 4);
  cmyk->setObjectName(QStringLiteral("colorPanelCmykSlidersView"));
  views_->addWidget(cmyk);
  // The Wheel (GitHub issue 865): the Foreground Color window's hue ring and square, as tall
  // as the view, with the cube's picks, Alt and right button included. To its right, the
  // cube's hex row while the view shows and H, S and B rows of its own (GitHub issue 870).
  wheel_ = new ColorWheelWidget(*this, this);
  wheel_->setObjectName(QStringLiteral("colorPanelWheel"));
  wheel_->setMinimumSize(kWheelMinimum, kWheelMinimum);
  wheel_->setFocusPolicy(Qt::NoFocus);
  wheel_cursor_ = new BackgroundPickCursor(wheel_, true);
  wheel_page_ = new ColorWheelViewPage(
      wheel_, {.row = hex_row_, .label = hex_label_, .field = hex_edit_, .rgb_group = rgb_group_}, this);
  auto* wheel_page = static_cast<QWidget*>(wheel_page_);
  wheel_page->setObjectName(QStringLiteral("colorPanelWheelView"));
  static constexpr std::array<const char*, 3> hsb_names = {"Hue", "Saturation", "Brightness"};
  std::array<ColorWheelViewPage::ChannelRow, 3> wheel_rows;
  for (std::size_t index = 0; index < wheel_rows.size(); ++index) {
    const auto channel = static_cast<Channel>(channel_index(Channel::Hue) + static_cast<int>(index));
    const auto name = QString::fromLatin1(hsb_names[index]);
    auto* label = new QLabel(wheel_page);
    label->setObjectName(QStringLiteral("colorPanelWheel%1Label").arg(name));
    auto* track = new ColorChannelTrack(*this, channel, wheel_page);
    track->setObjectName(QStringLiteral("colorPanelWheel%1Track").arg(name));
    track->setMinimumHeight(ColorWheelViewPage::kLowTrackHeight);
    auto* spin = make_channel_spin(channel, wheel_page);
    spin->setObjectName(QStringLiteral("colorPanelWheel%1Spin").arg(name));
    // As plain as the hex field and the R, G, B boxes beside them.
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    select_all_on_focus(*spin);
    wheel_labels_[index] = label;
    wheel_tracks_[index] = track;
    wheel_spins_[index] = spin;
    wheel_rows[index] = {.label = label, .track = track, .spin = spin};
  }
  wheel_page_->set_channel_rows(wheel_rows);
  views_->addWidget(wheel_page);
  // The stack's size hints take every page but an Ignored one; each view asks only for
  // its own (set_view moves this).
  for (auto* page : {rgb, hsb, cmyk, wheel_page}) {
    page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  }

  well_column_ = new QVBoxLayout;
  well_column_->setContentsMargins(0, 0, 0, 0);
  well_column_->setSpacing(4);
  well_column_->addWidget(well);
  well_column_->addStretch(1);
  auto* row = new QHBoxLayout;
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(8);
  row->addLayout(well_column_);
  row->addWidget(views_, 1);
  hdr_controls_ = new HdrColorControls(HdrColorControls::Form::Compact, this);
  hdr_controls_->setObjectName(QStringLiteral("colorPanelHdrControls"));
  hdr_controls_->hide();
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);
  layout->addLayout(row, 1);
  layout->addWidget(hdr_controls_);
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

QWidget* ColorDockPanel::build_slider_page(Channel first, int rows) {
  auto* page = new QWidget(this);
  auto* grid = new QGridLayout(page);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(6);
  grid->setVerticalSpacing(4);
  grid->setColumnStretch(1, 1);
  // Object names (colorPanelRedTrack, colorPanelCyanSpin...), never translated.
  static constexpr std::array<const char*, kChannelCount> names = {
      "Red", "Green", "Blue", "Hue", "Saturation", "Brightness", "Cyan", "Magenta", "Yellow", "Black"};
  for (int row = 0; row < rows; ++row) {
    const auto channel = static_cast<Channel>(channel_index(first) + row);
    const auto index = static_cast<std::size_t>(channel_index(channel));
    const auto name = QString::fromLatin1(names[index]);
    auto* label = new QLabel(page);
    label->setObjectName(QStringLiteral("colorPanel%1Label").arg(name));
    auto* track = new ColorChannelTrack(*this, channel, page);
    track->setObjectName(QStringLiteral("colorPanel%1Track").arg(name));
    auto* spin = make_channel_spin(channel, page);
    spin->setObjectName(QStringLiteral("colorPanel%1Spin").arg(name));
    channel_labels_[index] = label;
    channel_tracks_[index] = track;
    channel_spins_[index] = spin;
    grid->addWidget(label, row, 0);
    grid->addWidget(track, row, 1);
    grid->addWidget(spin, row, 2);
  }
  // Spare height goes below the rows.
  grid->setRowStretch(rows, 1);
  return page;
}

void ColorDockPanel::set_view(View view) {
  view_actions_[static_cast<std::size_t>(view_index(view))]->setChecked(true);
  if (view == view_) {
    return;
  }
  view_ = view;
  place_hex_row(view);
  views_->setCurrentIndex(view_index(view));
  for (int index = 0; index < views_->count(); ++index) {
    views_->widget(index)->setSizePolicy(index == view_index(view) ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                                         index == view_index(view) ? QSizePolicy::Preferred : QSizePolicy::Ignored);
  }
  refresh_channel_views();
  emit view_changed(view);
}

void ColorDockPanel::place_hex_row(View view) {
  // The slider views have their own numbers; the row stays on the page it was on.
  if (view != View::HueCube && view != View::Wheel) {
    return;
  }
  QWidget* wheel_page = wheel_page_;
  const bool beside_wheel = view == View::Wheel;
  if ((hex_row_->parentWidget() == wheel_page) == beside_wheel) {
    return;
  }
  if (beside_wheel) {
    cube_layout_->removeWidget(hex_row_);
    hex_row_->setParent(wheel_page);
    hex_row_->show();
    wheel_page_->relayout();
    return;
  }
  hex_row_->setParent(cube_layout_->parentWidget());
  // The Wheel view may have hidden R, G and B or the "#", and fixes the "#" label's width.
  hex_label_->setMinimumWidth(0);
  hex_label_->setMaximumWidth(QWIDGETSIZE_MAX);
  hex_label_->setVisible(true);
  rgb_group_->setVisible(true);
  cube_layout_->addWidget(hex_row_);
  hex_row_->show();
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

int ColorDockPanel::fitted_height() const {
  if (view_ == View::HueCube) {
    return 0;
  }
  const auto margins = layout()->contentsMargins();
  const auto* page = views_->currentWidget();
  const int view_height = view_ == View::Wheel ? std::max(kWheelPreferredHeight, page->minimumSizeHint().height())
                                               : page->layout()->sizeHint().height();
  const int hdr = hdr_controls_->isVisibleTo(this) ? hdr_controls_->sizeHint().height() + layout()->spacing() : 0;
  return margins.top() + margins.bottom() + hdr +
         std::max(well_column_->sizeHint().height(), view_height);
}

bool ColorDockPanel::set_hdr_controls_visible(bool visible) {
  if (hdr_controls_->isVisibleTo(this) == visible) {
    return false;
  }
  hdr_controls_->setVisible(visible);
  return true;
}

QAction* ColorDockPanel::view_action(View view) const {
  return view_actions_[static_cast<std::size_t>(view_index(view))];
}

QWidget* ColorDockPanel::channel_track(Channel channel) const {
  return channel_tracks_[static_cast<std::size_t>(channel_index(channel))];
}

QSpinBox* ColorDockPanel::channel_spin(Channel channel) const {
  return channel_spins_[static_cast<std::size_t>(channel_index(channel))];
}

QSpinBox* ColorDockPanel::cube_rgb_spin(Channel channel) const {
  const auto index = static_cast<std::size_t>(channel_index(channel));
  return index < cube_rgb_spins_.size() ? cube_rgb_spins_[index] : nullptr;
}

QWidget* ColorDockPanel::wheel_channel_track(Channel channel) const {
  const auto row = wheel_row_index(channel);
  return row ? wheel_tracks_[*row] : nullptr;
}

QSpinBox* ColorDockPanel::wheel_channel_spin(Channel channel) const {
  const auto row = wheel_row_index(channel);
  return row ? wheel_spins_[*row] : nullptr;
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
  const auto show = [this](Channel channel, QSpinBox* spin, QWidget* track) {
    if (spin != nullptr) {
      const QSignalBlocker blocker(spin);
      spin->setValue(channel_value(channel));
    }
    if (track != nullptr && track->isVisible()) {
      track->update();
    }
  };
  for (std::size_t index = 0; index < channel_spins_.size(); ++index) {
    show(static_cast<Channel>(index), channel_spins_[index], channel_tracks_[index]);
  }
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    show(static_cast<Channel>(index), cube_rgb_spins_[index], nullptr);
  }
  for (std::size_t index = 0; index < wheel_spins_.size(); ++index) {
    show(static_cast<Channel>(channel_index(Channel::Hue) + static_cast<int>(index)), wheel_spins_[index],
         wheel_tracks_[index]);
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

void ColorDockPanel::set_hue_from_point(QPoint point, QSize size) {
  const auto max_y = std::max(1, size.height() - 1);
  set_hue_degrees(rounded_scaled_channel(std::clamp(point.y(), 0, max_y), max_y, 359));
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
}

void ColorDockPanel::retranslate() {
  const auto hint = resolve_modifier_names(
      tr("Click or drag to set the foreground color. Right-click, right-drag, %ALT%-click or %ALT%-drag to set the background color."));
  field_->setToolTip(hint);
  hue_strip_->setToolTip(hint);
  wheel_->setToolTip(hint);
  settings_button_->setToolTip(tr("Color panel settings"));
  settings_button_->setAccessibleName(tr("Color panel settings"));
  const std::array<QString, kViewCount> view_names = {tr("Hue Cube"), tr("RGB Sliders"), tr("HSB Sliders"),
                                                       tr("CMYK Sliders"), tr("Wheel")};
  for (std::size_t index = 0; index < view_names.size(); ++index) {
    view_actions_[index]->setText(view_names[index]);
    view_actions_[index]->setToolTip(view_names[index]);
  }
  // One-letter row labels, the channel's name in the tooltip.
  const std::array<QString, kChannelCount> letters = {
      tr("R", "Red channel"), tr("G", "Green channel"), tr("B", "Blue channel"), tr("H", "Hue"),
      tr("S", "Saturation"),  tr("B", "Brightness"),    tr("C", "Cyan ink"),     tr("M", "Magenta ink"),
      tr("Y", "Yellow ink"),  tr("K", "Black ink")};
  const std::array<QString, kChannelCount> names = {
      tr("Red"),        tr("Green"), tr("Blue"),    tr("Hue"),    tr("Saturation"),
      tr("Brightness"), tr("Cyan"),  tr("Magenta"), tr("Yellow"), tr("Black")};
  const auto name_row = [&](std::size_t channel, QLabel* label, QWidget* track, QSpinBox* spin) {
    if (label == nullptr || spin == nullptr) {
      return;
    }
    label->setText(letters[channel]);
    label->setToolTip(names[channel]);
    if (track != nullptr) {
      track->setToolTip(names[channel]);
    }
    spin->setToolTip(names[channel]);
    spin->setAccessibleName(names[channel]);
  };
  for (std::size_t index = 0; index < channel_labels_.size(); ++index) {
    name_row(index, channel_labels_[index], channel_tracks_[index], channel_spins_[index]);
  }
  for (std::size_t index = 0; index < cube_rgb_spins_.size(); ++index) {
    name_row(index, cube_rgb_labels_[index], nullptr, cube_rgb_spins_[index]);
  }
  for (std::size_t index = 0; index < wheel_spins_.size(); ++index) {
    name_row(index + static_cast<std::size_t>(channel_index(Channel::Hue)), wheel_labels_[index],
             wheel_tracks_[index], wheel_spins_[index]);
  }
  hex_edit_->setToolTip(tr("Foreground color as hexadecimal (#RRGGBB). Type or paste a value or a color name."));
  hex_edit_->setAccessibleName(tr("Foreground color hex value"));
}

}  // namespace patchy::ui
