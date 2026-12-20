#pragma once

// The application style: the platform style with a few hints and icons overridden,
// leaving all other rendering (including the app stylesheet) unchanged. main.cpp
// installs it; tests construct it directly.

#include <QProxyStyle>

namespace patchy::ui {

// A QToolBar whose property of this name is true reserves no band for its overflow
// extension button (AppStyle answers PM_ToolBarExtensionExtent with 0), and the window
// sheet gives the tool palette's button no height (main_window_theme.cpp). The tool palette
// sets it in wheel-scroll mode with its scroll arrows hidden (GitHub issue 668), where the
// band would only be blank space under the tools.
inline constexpr const char* kToolBarExtensionHiddenProperty = "toolBarExtensionHidden";

// The tool palette's drag grip (GitHub issue 865; docs/tool-palette-position.md): a bar
// carrying this int property gets that handle extent (PM_ToolBarHandleExtent) and AppStyle
// draws its grip in the theme's palette separator color.
inline constexpr const char* kToolPaletteHandleExtentProperty = "toolPaletteHandleExtent";
// True while the tool palette sits on the right (at the window's right edge or beside the
// panel column): its overflow arrow points left while collapsed, as the columns open
// leftward, and the window sheet moves its border to the left side.
inline constexpr const char* kToolPaletteOnRightProperty = "toolPaletteOnRight";

// True on a button or check box (any QAbstractButton) that last took focus from the keyboard:
// Tab, Backtab or its mnemonic. A Tab-reason focus counts only when the last press was a key, so
// the first focus Qt gives a window opened by a click does not. A click or a programmatic focus
// sets it false; a popup or a window switch round trip keeps it. The window sheet draws the focus mark only then
// (main_window_theme.cpp; docs/ui-conventions.md), so a click leaves no frame, as the Options
// bar's own optionsKeyboardFocus does.
inline constexpr const char* kKeyboardFocusProperty = "keyboardFocus";

// Keeps kKeyboardFocusProperty current on every button of the application. main.cpp and the
// UI suite install it; a second call does nothing.
void install_keyboard_focus_marks();

class AppStyle : public QProxyStyle {
 public:
  using QProxyStyle::QProxyStyle;

  int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override;
  int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                QStyleHintReturn* return_data) const override;
  QIcon standardIcon(StandardPixmap standard_icon, const QStyleOption* option,
                     const QWidget* widget) const override;
  void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override;
};

}  // namespace patchy::ui
