#pragma once

// The right column's Color panel (docs/right-docks-color-panel.md, "Color panel"; GitHub issue 365):
// the foreground/background pair with its swap and default glyphs, and one of five
// views picked from the settings gear (GitHub issue 404): the Hue Cube (a saturation/value
// field and a hue strip), RGB Sliders, HSB Sliders, CMYK Sliders or the Wheel (a hue ring
// around a saturation/value square, GitHub issue 865). Every view shows and edits the
// foreground. In the cube or the wheel a click or drag sets the foreground; with Alt
// (Option on macOS) held at the press, or with the right button, it sets the background
// for the whole drag, as the Pick tool's Alt-click does. A slider or its number sets the
// foreground, as do the hex field and R, G, B boxes under the cube (GitHub issue 577) and
// the hex field and H, S, B rows beside the wheel (GitHub issue 870).
// MainWindow applies each pick and pushes every color change back through set_colors.

#include "ui/color_field_widgets.hpp"

#include <QColor>
#include <QString>
#include <QWidget>

#include <array>
#include <memory>
#include <optional>

class QAction;
class QActionGroup;
class QEvent;
class QLabel;
class QLineEdit;
class QMenu;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace patchy {
class CmykWorkingSpace;
}

namespace patchy::ui {

class BackgroundPickCursor;
class ColorWheelViewPage;
class HdrColorControls;
class ColorChannelTrack;
class ColorWellSwatch;
class ColorWellGlyphButton;

class ColorDockPanel final : public QWidget, public HsvFieldSource {
  Q_OBJECT

public:
  // Append only: the order is the menu's.
  enum class View { HueCube, RgbSliders, HsbSliders, CmykSliders, Wheel };
  Q_ENUM(View)
  // Red, Green and Blue are 0..255, Hue 0..359 degrees, Saturation and Brightness
  // 0..100 percent, Cyan, Magenta, Yellow and Black 0..100 percent ink in the working
  // CMYK space, the Color Picker window's numbers.
  enum class Channel { Red, Green, Blue, Hue, Saturation, Brightness, Cyan, Magenta, Yellow, Black };

  ColorDockPanel(QAction* swap_colors, QAction* default_colors, QWidget* parent = nullptr);

  // Shows the current pair. Cheap: it stores the colors and repaints only what changed.
  void set_colors(QColor foreground, QColor background);

  [[nodiscard]] View view() const noexcept { return view_; }
  // Shows `view` and checks its menu entry; emits view_changed when it changes.
  void set_view(View view);
  // The settings value for a view ("hueCube", "rgbSliders", "hsbSliders", "cmykSliders",
  // "wheel"; persisted, never renamed) and back (nullopt for anything else).
  [[nodiscard]] static QString view_token(View view);
  [[nodiscard]] static std::optional<View> view_from_token(const QString& token);
  // The panel's height for the current view, margins included, when the view asks for one:
  // the slider views' rows, or the height the Wheel opens at (GitHub issue 870). 0 for the
  // Hue Cube, which takes the panel's own preferred height.
  [[nodiscard]] int fitted_height() const;

  [[nodiscard]] ColorWellSwatch* foreground_chip() const noexcept { return foreground_chip_; }
  [[nodiscard]] ColorWellSwatch* background_chip() const noexcept { return background_chip_; }
  [[nodiscard]] ColorPlaneWidget* field() const noexcept { return field_; }
  [[nodiscard]] HueSliderWidget* hue_strip() const noexcept { return hue_strip_; }
  [[nodiscard]] BackgroundPickCursor* field_cursor() const noexcept { return field_cursor_; }
  [[nodiscard]] BackgroundPickCursor* hue_strip_cursor() const noexcept { return hue_strip_cursor_; }
  [[nodiscard]] ColorWheelWidget* wheel() const noexcept { return wheel_; }
  [[nodiscard]] BackgroundPickCursor* wheel_cursor() const noexcept { return wheel_cursor_; }
  // The settings gear with the view menu. MainWindow places it in the panel's title row,
  // so it is not a child of the panel.
  [[nodiscard]] QToolButton* settings_button() const noexcept { return settings_button_; }
  [[nodiscard]] QAction* view_action(View view) const;
  [[nodiscard]] QWidget* channel_track(Channel channel) const;
  [[nodiscard]] QSpinBox* channel_spin(Channel channel) const;
  // The row under the cube: the foreground as "#RRGGBB" and its Red, Green and Blue boxes. In
  // the Wheel view it is the first row beside the wheel, the boxes shown once they fit.
  [[nodiscard]] QLineEdit* hex_edit() const noexcept { return hex_edit_; }
  [[nodiscard]] QSpinBox* cube_rgb_spin(Channel channel) const;
  // The Hue, Saturation and Brightness rows beside the wheel, apart from the HSB Sliders
  // view's own; nullptr for any other channel. The tracks show once they fit.
  [[nodiscard]] QWidget* wheel_channel_track(Channel channel) const;
  [[nodiscard]] QSpinBox* wheel_channel_spin(Channel channel) const;

  // The foreground in a channel's own range, as its slider and number show it.
  [[nodiscard]] int channel_value(Channel channel) const;
  [[nodiscard]] static int channel_maximum(Channel channel);
  // The color a channel's track shows at `level`, the other channels held.
  [[nodiscard]] QColor channel_color(Channel channel, int level) const;
  // Sets one channel of the foreground and emits the pick.
  void set_channel(Channel channel, int level);
  // The compact 32-bit controls under the views (ui/hdr_color_controls.hpp): the
  // foreground's linear value and Intensity. MainWindow shows them while the active
  // document is 32-bit and connects their signals.
  [[nodiscard]] HdrColorControls* hdr_controls() const noexcept { return hdr_controls_; }
  // Returns whether that changed (the slider views' fitted height did too).
  bool set_hdr_controls_visible(bool visible);
  // The working CMYK space changed (Preferences): the same foreground has other ink numbers.
  void working_cmyk_space_changed();
  // A press on a channel track: until its release the canvas's answer does not move it.
  void begin_channel_drag();
  void end_channel_drag();
  // A press in the field, the hue strip, the wheel or a track is held: its moves are picks of one drag.
  [[nodiscard]] bool picking() const noexcept { return picking_; }

  // HsvFieldSource: the foreground's hue, saturation and value.
  [[nodiscard]] int hue() const override { return hue_; }
  [[nodiscard]] int saturation() const override { return saturation_; }
  [[nodiscard]] int value() const override { return value_; }
  bool begin_field_pick(Qt::KeyboardModifiers modifiers, Qt::MouseButton button = Qt::LeftButton) override;
  void end_field_pick() override;
  void set_saturation_value_from_point(QPoint point, QSize size) override;
  void set_hue_from_point(QPoint point, QSize size) override;
  void set_hue_degrees(int hue) override;

signals:
  // A pick in the field, the hue strip, the wheel or a slider, on the press and on every move of
  // its drag, and a number edit.
  void color_picked(QColor color, bool background);
  // The release that ends a drag in the field, the hue strip, the wheel or a track. MainWindow
  // writes the settings the drag's picks left for it here (GitHub issue 464).
  void pick_finished();
  // The user (or set_view) picked another view.
  void view_changed(patchy::ui::ColorDockPanel::View view);

protected:
  void changeEvent(QEvent* event) override;

private:
  static constexpr int kChannelCount = 10;
  static constexpr int kViewCount = 5;

  QWidget* build_slider_page(Channel first, int rows);
  // A channel's number box in its range and unit; each new value is a pick of the foreground.
  QSpinBox* make_channel_spin(Channel channel, QWidget* parent);
  void retranslate();
  void adopt_foreground(QColor color);
  void produce_foreground(QColor color);
  void refresh_channel_views();
  // Moves the hex and RGB row under the cube, or beside the wheel, for whichever `view`
  // shows.
  void place_hex_row(View view);
  // Repaints the views drawn from the HSV state: the field, the wheel and, when the hue
  // changed, the hue strip.
  void update_hsv_views(bool hue_changed);
  // The hex field's text as the foreground, with any "#" taken out of the field. While typing (`finished` false) only a whole
  // six-digit value applies; on Return or focus out anything parse_panel_color reads does,
  // and the field then shows the foreground again.
  void apply_hex_text(bool finished);
  void show_hex(bool force);
  // Takes an RGB or CMYK slider's color: HSV follows, keeping the hue of a gray and the
  // hue and saturation of black.
  void take_slider_color(QColor color);
  // The inks for rgb_, unless they already are the ones it came from.
  void update_cmyk();
  [[nodiscard]] QColor color_from_cmyk(const std::array<int, 4>& cmyk) const;
  void emit_pick(QColor color);

  ColorWellSwatch* foreground_chip_{nullptr};
  ColorWellSwatch* background_chip_{nullptr};
  ColorWellGlyphButton* swap_{nullptr};
  ColorWellGlyphButton* default_{nullptr};
  QVBoxLayout* well_column_{nullptr};
  HdrColorControls* hdr_controls_{nullptr};
  QToolButton* settings_button_{nullptr};
  QMenu* view_menu_{nullptr};
  QActionGroup* view_group_{nullptr};
  std::array<QAction*, kViewCount> view_actions_{};
  QStackedWidget* views_{nullptr};
  ColorPlaneWidget* field_{nullptr};
  HueSliderWidget* hue_strip_{nullptr};
  BackgroundPickCursor* field_cursor_{nullptr};
  BackgroundPickCursor* hue_strip_cursor_{nullptr};
  ColorWheelWidget* wheel_{nullptr};
  BackgroundPickCursor* wheel_cursor_{nullptr};
  std::array<QLabel*, kChannelCount> channel_labels_{};
  std::array<ColorChannelTrack*, kChannelCount> channel_tracks_{};
  std::array<QSpinBox*, kChannelCount> channel_spins_{};
  QWidget* hex_row_{nullptr};
  QVBoxLayout* cube_layout_{nullptr};
  ColorWheelViewPage* wheel_page_{nullptr};
  QLabel* hex_label_{nullptr};
  QLineEdit* hex_edit_{nullptr};
  std::array<QLabel*, 3> cube_rgb_labels_{};
  std::array<QSpinBox*, 3> cube_rgb_spins_{};
  // The R, G, B letters and boxes of the hex row as one widget, so the Wheel view can take
  // them off its line.
  QWidget* rgb_group_{nullptr};
  // Hue, Saturation and Brightness beside the wheel.
  std::array<QLabel*, 3> wheel_labels_{};
  std::array<ColorChannelTrack*, 3> wheel_tracks_{};
  std::array<QSpinBox*, 3> wheel_spins_{};
  View view_{View::HueCube};
  int hue_{0};
  int saturation_{0};
  int value_{0};
  // The foreground as RGB: the RGB sliders edit it directly, never through HSV, whose
  // 8-bit round trip can move a channel by one.
  QColor rgb_{Qt::black};
  // The foreground as ink percentages. They keep what the user set: RGB cannot hold every
  // ink mix, so they are re-derived only when the foreground is no longer cmyk_color_ (the
  // color those inks gave) or the working space changed.
  std::array<int, 4> cmyk_{0, 0, 0, 100};
  QColor cmyk_color_;
  std::shared_ptr<const CmykWorkingSpace> cmyk_space_;
  // The foreground this panel last produced: when the canvas hands the same color
  // back, the field keeps its own hue and saturation rather than re-deriving them
  // through RGB, which would move the crosshair under the pointer.
  QColor produced_foreground_;
  bool picking_{false};
  bool pick_background_{false};
};

}  // namespace patchy::ui
