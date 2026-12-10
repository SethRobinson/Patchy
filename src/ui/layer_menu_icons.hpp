#pragma once

#include "core/adjustment_layer.hpp"
#include "ui/layer_style_dialog.hpp"

#include "ui/theme_palette.hpp"

#include <QIcon>
#include <QWidget>

class QPaintEvent;

namespace patchy::ui {

// Icons for the menus that create fill and adjustment layers and open layer style effects
// (GitHub issue 803): the Layers panel's New Fill or Adjustment Layer and Layer Styles
// buttons, Layer > New Fill Layer, Layer > New Adjustment Layer and the row menu's New
// Adjustment Layer. Every icon paints at the size and pixel ratio it is asked for and reads
// its colors when painted, so it stays sharp on a scaled screen and follows a theme change.

// A small copy of the adjustment layer's thumbnail tile: the same symbol code as the Layers
// panel row (draw_adjustment_kind_thumbnail_symbol, main_window_layer_panel.cpp, where this is
// defined), with the kind's default settings. Curves gets a gentle S so it reads as a curve.
[[nodiscard]] QIcon adjustment_kind_menu_icon(AdjustmentKind kind);

// A tile filled the way the new fill layer is: one color, a ramp, or a hatch for a pattern.
enum class FillLayerMenuIcon { SolidColor, Gradient, Pattern };
[[nodiscard]] QIcon fill_layer_menu_icon(FillLayerMenuIcon kind);

// One mark per layer style effect, Patchy's own drawings: a small chip with the effect
// shown on it (a shadow behind it, a band inside it, a ring around it and so on).
[[nodiscard]] QIcon layer_style_effect_menu_icon(LayerStyleEffect effect);

// Style Presets...: four small chips, a tray of saved styles.
[[nodiscard]] QIcon layer_style_presets_menu_icon();

// A small picture beside a row's name: an effect's mark in the Layer Style dialog's list and
// in the Layers panel's effect rows. It paints its icon when the widget is painted, at the
// widget's size and pixel ratio, so a themed icon follows a theme change with no setIcon call
// and stays sharp on a scaled screen. A disabled mark draws the icon's disabled look. Mouse
// input passes through to the row under it.
class IconMark final : public QWidget {
  Q_OBJECT

public:
  // `icon_size` is the size the icon is drawn at, centered in a widget `padding` larger on
  // every side (room for the plate, see set_surface_roles).
  IconMark(QIcon icon, QSize icon_size, int padding = 0, QWidget* parent = nullptr);

  [[nodiscard]] const QIcon& icon() const { return icon_; }
  [[nodiscard]] QSize icon_size() const { return icon_size_; }

  // The role of the color the mark sits on (null: the row's ordinary surface), and of a plate
  // to paint under the icon when the theme's icon ink or accent would not read on that color:
  // a selected row whose highlight is close to the icon's own blue, as in Light.
  void set_surface_roles(QColor ThemePalette::* surface, QColor ThemePalette::* plate);
  // True when the next paint draws the plate. Decided from the active theme, so it changes
  // with the theme.
  [[nodiscard]] bool plate_shown() const;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  QIcon icon_;
  QSize icon_size_;
  QColor ThemePalette::* surface_role_ = nullptr;
  QColor ThemePalette::* plate_role_ = nullptr;
};

}  // namespace patchy::ui
