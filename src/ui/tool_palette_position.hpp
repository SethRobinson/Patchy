#pragma once

// Where the tool palette sits (GitHub issue 865; docs/tool-palette-position.md): the
// window's left edge (the default), its right edge past the panel column, or between the
// canvas and the panel column. Saved under window/toolPalettePosition.

#include <QLatin1StringView>
#include <QString>

#include <array>

namespace patchy::ui {

enum class ToolPalettePosition { Left, RightEdge, BesidePanels };

inline constexpr std::array<ToolPalettePosition, 3> kToolPalettePositions = {
    ToolPalettePosition::Left, ToolPalettePosition::RightEdge, ToolPalettePosition::BesidePanels};

// The settings key and its tokens are compatibility contracts: Left is stored as no key, the
// others as "right_edge" and "beside_panels"; an unknown token reads as Left.
inline QString tool_palette_position_key() { return QStringLiteral("window/toolPalettePosition"); }

[[nodiscard]] inline QString tool_palette_position_token(ToolPalettePosition position) {
  switch (position) {
    case ToolPalettePosition::RightEdge:
      return QStringLiteral("right_edge");
    case ToolPalettePosition::BesidePanels:
      return QStringLiteral("beside_panels");
    case ToolPalettePosition::Left:
      break;
  }
  return QStringLiteral("left");
}

[[nodiscard]] inline ToolPalettePosition tool_palette_position_from_token(const QString& token) {
  if (token == QLatin1StringView("right_edge")) {
    return ToolPalettePosition::RightEdge;
  }
  if (token == QLatin1StringView("beside_panels")) {
    return ToolPalettePosition::BesidePanels;
  }
  return ToolPalettePosition::Left;
}

// patchy.ui.toolPalette's "position" values, permanent script identifiers.
[[nodiscard]] inline QString tool_palette_position_script_name(ToolPalettePosition position) {
  switch (position) {
    case ToolPalettePosition::RightEdge:
      return QStringLiteral("rightEdge");
    case ToolPalettePosition::BesidePanels:
      return QStringLiteral("besidePanels");
    case ToolPalettePosition::Left:
      break;
  }
  return QStringLiteral("left");
}

// False when the name is none of the three.
[[nodiscard]] inline bool tool_palette_position_from_script_name(const QString& name, ToolPalettePosition& out) {
  for (const auto position : kToolPalettePositions) {
    if (name == tool_palette_position_script_name(position)) {
      out = position;
      return true;
    }
  }
  return false;
}

[[nodiscard]] constexpr bool tool_palette_position_on_right(ToolPalettePosition position) {
  return position != ToolPalettePosition::Left;
}

}  // namespace patchy::ui
