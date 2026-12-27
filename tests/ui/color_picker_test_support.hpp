#pragma once

// Where the color window's palette grid (patchyColorPaletteGrid) draws its swatches, from the
// geometry it publishes as dynamic properties. The columns have no fixed spacing: they spread
// over the grid's width when the palette needs no scroll bar.

#include "test_harness.hpp"

#include <QRect>
#include <QVariant>
#include <QWidget>

namespace patchy::test::ui {

// The cell of swatch `index`, in the grid's coordinates.
inline QRect picker_palette_cell(const QWidget& grid, int index) {
  const auto lefts = grid.property("paletteColumnLefts").toList();
  const int size = grid.property("paletteCellSize").toInt();
  const int row_pitch = size + grid.property("paletteCellGap").toInt();
  CHECK(size > 0 && !lefts.isEmpty());
  CHECK(index >= 0 && index < grid.property("paletteColorCount").toInt());
  const int columns = static_cast<int>(lefts.size());
  return QRect(lefts[index % columns].toInt(), (index / columns) * row_pitch, size, size);
}

}  // namespace patchy::test::ui
