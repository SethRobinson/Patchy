#pragma once

// The right column's Color panel (docs/right-docks-color-panel.md, "Color panel"; GitHub issue 365):
// parts picked from the settings gear (GitHub issues 404, 870 and 872): the
// foreground/background pair with its swap and default glyphs, the hex field with R, G, B
// boxes (GitHub issue 577), any mix of RGB, HSV and CMYK sliders, horizontal or vertical, and
// the Hue Cube (a saturation/value field and a hue strip) or the Wheel (a hue ring around a
// saturation/value square, GitHub issue 865) above, below or beside them. Five views, the
// panel's fixed layouts before that, stay one click each. color_panel_layout.hpp decides where
// every part goes. All of them show and edit the foreground. In the cube or the wheel a click
// or drag sets the foreground; with Alt (Option on macOS) held at the press, or with the right
// button, it sets the background for the whole drag, as the Pick tool's Alt-click does. A
// slider, a number or the hex field sets the foreground.
// MainWindow applies each pick and pushes every color change back through set_colors.

#include "ui/color_field_widgets.hpp"
#include "ui/color_panel_layout.hpp"

#include <QColor>
#include <QSize>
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
class QResizeEvent;
class QSpinBox;
class QToolButton;

namespace patchy {
class CmykWorkingSpace;
}

namespace patchy::ui {

class BackgroundPickCursor;
class ColorPanelPartsArea;
class HdrColorControls;
class ColorChannelTrack;
class ColorWellSwatch;
class ColorWellGlyphButton;

class ColorDockPanel final : public QWidget, public HsvFieldSource {
  Q_OBJECT

public:
  // The quick layouts. Append only: the order is their menu's.
  enum class View { HueCube, RgbSliders, HsbSliders, CmykSliders, Wheel };
  Q_ENUM(View)
  // Red, Green and Blue are 0..255, Hue 0..359 degrees, Saturation and Brightness
  // 0..100 percent, Cyan, Magenta, Yellow and Black 0..100 percent ink in the working
  // CMYK space, the Color Picker window's numbers.
  enum class Channel { Red, Green, Blue, Hue, Saturation, Brightness, Cyan, Magenta, Yellow, Black };

  ColorDockPanel(QAction* swap_colors, QAction* default_colors, QWidget* parent = nullptr);

  // Shows the current pair. Cheap: it stores the colors and repaints only what changed.
  void set_colors(QColor foreground, QColor background);

  // What the panel shows now, and the change of it: the menu's entries follow, parts_changed
  // and then refit_requested are emitted. Parts with nothing on are ignored.
  [[nodiscard]] const ColorPanelParts& parts() const noexcept { return parts_; }
  void set_parts(const ColorPanelParts& parts);
  // The view last shown: the one the parts still match, or the one they started from.
  [[nodiscard]] View view() const noexcept { return view_; }
  // Shows `view`: its parts, with the sliders as they lie now, horizontal or vertical.
  void set_view(View view);
  // The next cube or wheel shown opens at its own height again (Reset Panels).
  void forget_dragged_heights();
  [[nodiscard]] static ColorPanelParts parts_of_view(View view);
  // The view that shows what `parts` do, whichever way their sliders lie.
  [[nodiscard]] static std::optional<View> view_of_parts(const ColorPanelParts& parts);
  // The settings value for a view ("hueCube", "rgbSliders", "hsbSliders", "cmykSliders",
  // "wheel"; persisted, never renamed) and back (nullopt for anything else).
  [[nodiscard]] static QString view_token(View view);
  [[nodiscard]] static std::optional<View> view_from_token(const QString& token);
  // The panel's height, margins included, for what it shows: the rows and, over or under them,
  // the cube or the wheel at its opening size, or during a refit_requested at the size it is to
  // keep. 0 for the Hue Cube view, which takes the panel's own preferred height.
  [[nodiscard]] int fitted_height() const;
  // The most its section takes with `header_height` above the panel: where the wheel is as wide
  // as the panel, the cube or the vertical sliders are at their largest, or everything fits.
  // Known once the panel was laid out; QWIDGETSIZE_MAX before.
  [[nodiscard]] int maximum_section_height(int header_height) const;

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
  // The fields' row: the foreground as "#RRGGBB" and its Red, Green and Blue boxes, which show
  // without the RGB sliders and, beside the cube or the wheel, once they fit.
  [[nodiscard]] QLineEdit* hex_edit() const noexcept { return hex_edit_; }
  [[nodiscard]] QSpinBox* cube_rgb_spin(Channel channel) const;
  // The plain rows, without buttons on the boxes, in place of the channel's other row: beside the
  // cube or the wheel, and as vertical sliders, whose boxes are the compact ones.
  [[nodiscard]] QWidget* wheel_channel_track(Channel channel) const;
  [[nodiscard]] QSpinBox* wheel_channel_spin(Channel channel) const;
  // The bare number under a vertical slider.
  [[nodiscard]] QSpinBox* vertical_channel_spin(Channel channel) const;

  // The foreground in a channel's own range, as its slider and number show it.
  [[nodiscard]] int channel_value(Channel channel) const;
  [[nodiscard]] static int channel_maximum(Channel channel);
  // The color a channel's track shows at `level`, the other channels held.
  [[nodiscard]] QColor channel_color(Channel channel, int level) const;
  // Sets one channel of the foreground and emits the pick.
  void set_channel(Channel channel, int level);
  // The compact 32-bit controls under the parts (ui/hdr_color_controls.hpp): the
  // foreground's linear value and Intensity. MainWindow shows them while the active
  // document is 32-bit and connects their signals.
  [[nodiscard]] HdrColorControls* hdr_controls() const noexcept { return hdr_controls_; }
  // Emits refit_requested when that changed, since the panel's height did too.
  void set_hdr_controls_visible(bool visible);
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
  void set_hue_degrees(int hue) override;

signals:
  // A pick in the field, the hue strip, the wheel or a slider, on the press and on every move of
  // its drag, and a number edit.
  void color_picked(QColor color, bool background);
  // The release that ends a drag in the field, the hue strip, the wheel or a track. MainWindow
  // writes the settings the drag's picks left for it here (GitHub issue 464).
  void pick_finished();
  // The user (or set_parts, set_view) picked other parts.
  void parts_changed();
  // The panel's section should take fitted_height() now.
  void refit_requested();
  // The panel's least or largest height changed with its width; `minimum_changed` for the least.
  void height_limits_changed(bool minimum_changed);

protected:
  void changeEvent(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  static constexpr int kChannelCount = kColorPanelChannelCount;
  static constexpr int kViewCount = 5;

  friend class ColorPanelPartsArea;

  // A slider's widgets: its letter, its track and its number box.
  struct ChannelRow {
    QLabel* label{nullptr};
    ColorChannelTrack* track{nullptr};
    QSpinBox* spin{nullptr};
  };

  // A height the user dragged, as what it gave: the control's size (color_panel_heights' `extent`),
  // which stays when other parts change, and the area's height, exact for the very same parts.
  // Both 0 for a control nobody dragged, which opens at its own height.
  struct DraggedSize {
    int extent{0};
    int height{0};
  };
  struct KeptSize {
    DraggedSize size;
    ColorPanelParts look;
  };
  void build_settings_menu();
  void sync_settings_menu();
  // Both rows of every channel, named colorPanel<Channel>... and colorPanelWheel<Channel>...
  void build_channel_rows();
  // A channel's number box in its range and unit; each new value is a pick of the foreground.
  QSpinBox* make_channel_spin(Channel channel, QWidget* parent);
  // The same without its unit, centered and as narrow as its number.
  QSpinBox* make_compact_spin(Channel channel, QWidget* parent);
  // One of the five views as the panel had them, with their own height limit.
  [[nodiscard]] bool shows_fixed_view() const;
  void retranslate();
  void adopt_foreground(QColor color);
  void produce_foreground(QColor color);
  void refresh_channel_views();
  // Places every part for the area's current size.
  void lay_out_parts();
  // The same after a widget's size hint may have changed.
  void refresh_parts();
  // The shown widgets' size hints, measured again after a change of parts, font, style or text.
  const ColorPanelMetrics& metrics() const;
  [[nodiscard]] QSize parts_minimum() const;
  // Everything in the panel but the parts: its margins and the 32-bit controls.
  [[nodiscard]] int chrome_height() const;
  // The dragged size of what shows now, or the one it is to have again after a panel too short for it.
  [[nodiscard]] DraggedSize dragged_size() const;
  // Where the shown control's size is kept while another one shows; null where nothing can be dragged.
  [[nodiscard]] KeptSize* kept_size();
  // Emits refit_requested for that size.
  void request_refit(DraggedSize size);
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
  QWidget* well_{nullptr};
  HdrColorControls* hdr_controls_{nullptr};
  QToolButton* settings_button_{nullptr};
  QMenu* view_menu_{nullptr};
  QMenu* quick_menu_{nullptr};
  QMenu* orientation_menu_{nullptr};
  QMenu* position_menu_{nullptr};
  std::array<QAction*, kViewCount> view_actions_{};
  std::array<QAction*, kColorPanelSetCount> set_actions_{};
  std::array<QAction*, 2> orientation_actions_{};
  std::array<QAction*, 3> control_actions_{};
  std::array<QAction*, 3> position_actions_{};
  QAction* fields_action_{nullptr};
  QAction* swatches_action_{nullptr};
  // The parts: the area holds the well and, under it, the page with everything else.
  ColorPanelPartsArea* area_{nullptr};
  QWidget* page_{nullptr};
  ColorPlaneWidget* field_{nullptr};
  HueSliderWidget* hue_strip_{nullptr};
  BackgroundPickCursor* field_cursor_{nullptr};
  BackgroundPickCursor* hue_strip_cursor_{nullptr};
  ColorWheelWidget* wheel_{nullptr};
  BackgroundPickCursor* wheel_cursor_{nullptr};
  std::array<ChannelRow, kChannelCount> full_rows_{};
  std::array<ChannelRow, kChannelCount> plain_rows_{};
  std::array<QSpinBox*, kChannelCount> compact_spins_{};
  QWidget* hex_row_{nullptr};
  QLabel* hex_label_{nullptr};
  QLineEdit* hex_edit_{nullptr};
  std::array<QLabel*, 3> cube_rgb_labels_{};
  std::array<QSpinBox*, 3> cube_rgb_spins_{};
  // The R, G, B letters and boxes as one widget.
  QWidget* rgb_group_{nullptr};
  ColorPanelParts parts_;
  View view_{View::HueCube};
  mutable ColorPanelMetrics metrics_;
  mutable bool metrics_stale_{true};
  // The last layout of a visible panel: the control's size (-1: none yet) and the limits its
  // width gave.
  int shown_extent_{-1};
  ColorPanelHeights shown_heights_;
  QSize reported_minimum_;
  // A layout that request_refit follows at once, which tells the column about the limits.
  bool refit_follows_{false};
  // During refit_requested, the size the control is to have.
  DraggedSize refit_size_;
  // The size it was last asked to have, and the one the panel had room for: while it still has
  // that one, the next change of parts asks for the first again.
  DraggedSize wanted_size_;
  int settled_extent_{-1};
  int settled_height_{-1};
  // The cube's, the wheel's and lone vertical sliders' dragged sizes, by ColorPanelControl, over or
  // under the rows and beside them (GitHub issue 872). They last until the window closes.
  std::array<std::array<KeptSize, 2>, 3> kept_sizes_{};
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
