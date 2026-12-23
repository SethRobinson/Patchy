#pragma once

// Where the Color panel's parts go (docs/right-docks-color-panel.md, "Layout"; GitHub issues 870
// and 872): the swatch pair, the hex and RGB fields, any mix of RGB, HSV and CMYK sliders,
// horizontal or vertical, and the Hue Cube or the Wheel above, below or beside them. Pure
// arithmetic on the panel's choices, its size and its widgets' size hints, never on the form
// shown before, so no size can switch back and forth. ColorDockPanel applies the result.

#include <QRect>
#include <QSize>

#include <array>

namespace patchy::ui {

enum class ColorPanelControl { None, Cube, Wheel };
enum class ColorPanelPosition { Above, Below, Beside };
enum class ColorPanelOrientation { Horizontal, Vertical };

// The swatch pair with its glyphs.
inline constexpr int kColorPanelWellWidth = 42;
inline constexpr int kColorPanelWellHeight = 44;
// How thick a slider's track is.
inline constexpr int kColorPanelTrackHeight = 14;

inline constexpr int kColorPanelSetCount = 3;
inline constexpr int kColorPanelChannelCount = 10;
// The channels of the RGB, HSV and CMYK sets, in ColorDockPanel::Channel order.
inline constexpr std::array<int, kColorPanelSetCount> kColorPanelSetFirst = {0, 3, 6};
inline constexpr std::array<int, kColorPanelSetCount> kColorPanelSetSize = {3, 3, 4};

// What the panel shows, as its settings menu picks it.
struct ColorPanelParts {
  // RGB, HSV and CMYK.
  std::array<bool, kColorPanelSetCount> sliders{};
  ColorPanelOrientation orientation{ColorPanelOrientation::Horizontal};
  ColorPanelControl control{ColorPanelControl::Cube};
  // Each control keeps its own place, so the Wheel's default stays beside the sliders.
  ColorPanelPosition cube_position{ColorPanelPosition::Above};
  ColorPanelPosition wheel_position{ColorPanelPosition::Beside};
  bool fields{true};
  bool swatches{true};

  [[nodiscard]] int slider_sets() const noexcept;
  // Sliders or fields: what the cube or the wheel is placed against.
  [[nodiscard]] bool has_rows() const noexcept { return fields || slider_sets() > 0; }
  // How many parts are on; the menu never lets the last one go.
  [[nodiscard]] int count() const noexcept;
  // The place of the control that shows (the cube's without one).
  [[nodiscard]] ColorPanelPosition position() const noexcept;
  void set_position(ColorPanelPosition position) noexcept;
  // The same choices with those that change nothing now (a hidden control's place, the
  // orientation of no sliders) at their defaults: two equal ones look the same.
  [[nodiscard]] ColorPanelParts normalized() const noexcept;

  friend bool operator==(const ColorPanelParts&, const ColorPanelParts&) = default;
};

// Size hints of the widgets the choices show. Rows come in two kinds: full ones with arrows on
// their boxes, and plain ones, narrower, beside a control. A vertical slider has a compact box, a
// bare number as wide as its track.
struct ColorPanelMetrics {
  int hex_label_width{0};
  int hex_field_minimum{0};
  int hex_field_height{0};
  std::array<int, 3> rgb_label_widths{};
  std::array<int, 3> rgb_box_widths{};
  std::array<int, kColorPanelChannelCount> label_widths{};
  std::array<int, kColorPanelChannelCount> full_box_widths{};
  std::array<int, kColorPanelChannelCount> plain_box_widths{};
  std::array<int, kColorPanelChannelCount> plain_box_minimums{};
  // The least width a compact box shows every number of its channel in, and its height.
  std::array<int, kColorPanelChannelCount> compact_box_widths{};
  int compact_box_height{0};
  int fields_row_height{0};
  int full_row_height{0};
  int plain_row_height{0};
  // A row at its lowest: the theme's minimum height for a field, or its text's.
  int row_minimum{0};
  int letter_height{0};
};

struct ColorPanelRow {
  QRect label;
  QRect track;
  QRect box;
};

// Rectangles in the panel's parts area; a null one is not shown.
struct ColorPanelGeometry {
  QRect well;
  // The area without the swatches' column, where no other part is under them.
  QRect content;
  QRect field;
  QRect hue_strip;
  QRect wheel;
  // The fields' lines together, and what is on them.
  QRect hex_row;
  QRect hex_label;
  QRect hex_field;
  std::array<QRect, 3> rgb_labels{};
  std::array<QRect, 3> rgb_boxes{};
  // R, G and B stand under the hex field, and their numbers under its text.
  bool rgb_left_aligned{false};
  std::array<ColorPanelRow, kColorPanelChannelCount> rows{};
  bool plain_rows{false};
  bool vertical{false};
  // The control's size as color_panel_heights takes it: the wheel's side, the cube's height,
  // the area's height for a control beside the rows, or a vertical slider's length without one.
  int extent{0};
};

struct ColorPanelHeights {
  int minimum{0};
  int opening{0};
  int maximum{0};
  // The panel's ordinary cap applies where `maximum` is less.
  bool ordinary_cap{false};
};

// The heights the area takes at `width`; `extent` above 0 opens it with the control that size.
[[nodiscard]] ColorPanelHeights color_panel_heights(const ColorPanelParts& parts, const ColorPanelMetrics& metrics,
                                                    int width, int extent = 0);
// The width under which the panel scrolls sideways.
[[nodiscard]] int color_panel_minimum_width(const ColorPanelParts& parts, const ColorPanelMetrics& metrics);
// Where the control really goes at `width`: Above too for one asked beside rows that leave it
// no room, and for one alone in the panel.
[[nodiscard]] ColorPanelPosition color_panel_position(const ColorPanelParts& parts, const ColorPanelMetrics& metrics,
                                                      int width);
[[nodiscard]] ColorPanelGeometry color_panel_geometry(const ColorPanelParts& parts, const ColorPanelMetrics& metrics,
                                                      QSize size);

// The Wheel view of GitHub issue 870 (HSV sliders beside the wheel, fields and swatches): it keeps
// its own rules for a narrow panel, where the sliders and then the letters give way.
[[nodiscard]] bool is_color_panel_wheel_view(const ColorPanelParts& parts) noexcept;

}  // namespace patchy::ui
