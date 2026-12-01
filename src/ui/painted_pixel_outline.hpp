#pragma once

#include <QColor>

#include <functional>
#include <optional>

class QWidget;

namespace patchy::ui {

// View > Show > Painted Pixel Outline (GitHub discussion 745,
// docs/painted-pixel-outline.md): how the outline around the active layer's pixels looks.
inline constexpr int kMinPaintedPixelOutlineWidth = 1;
inline constexpr int kMaxPaintedPixelOutlineWidth = 10;
inline constexpr int kDefaultPaintedPixelOutlineWidth = 3;

struct PaintedPixelOutlineStyle {
  // The user's color, always opaque; empty means the theme's color.
  std::optional<QColor> color;
  // In logical screen pixels, the same at every zoom.
  int width{kDefaultPaintedPixelOutlineWidth};

  friend bool operator==(const PaintedPixelOutlineStyle&, const PaintedPixelOutlineStyle&) = default;
};

// The color the style draws with: its own, else the theme's.
[[nodiscard]] QColor painted_pixel_outline_color(const PaintedPixelOutlineStyle& style);

// view/paintedPixelOutlineColor (only present for a user color) and
// view/paintedPixelOutlineWidth. Persisted identifiers.
[[nodiscard]] PaintedPixelOutlineStyle load_painted_pixel_outline_style();
void save_painted_pixel_outline_style(const PaintedPixelOutlineStyle& style);

// View > Show > Painted Pixel Outline Options: color and width. `changed` gets every
// choice as it is made, for a live preview. Returns the style on OK, nothing on Cancel
// (the caller puts the old style back). Does not save.
[[nodiscard]] std::optional<PaintedPixelOutlineStyle> request_painted_pixel_outline_options(
    QWidget* parent, const PaintedPixelOutlineStyle& initial,
    std::function<void(const PaintedPixelOutlineStyle&)> changed = {});

}  // namespace patchy::ui
