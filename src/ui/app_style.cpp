#include "ui/app_style.hpp"

#include "ui/icon_theme.hpp"
#include "ui/theme_palette.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QFormLayout>
#include <QIcon>
#include <QPainter>
#include <QStyleOptionSpinBox>
#include <QWidget>

#include <algorithm>

namespace patchy::ui {

namespace {

class KeyboardFocusMarks final : public QObject {
 public:
  using QObject::QObject;

  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::KeyPress:
        last_input_was_key_ = true;
        return false;
      case QEvent::MouseButtonPress:
      case QEvent::MouseButtonDblClick:
      case QEvent::TouchBegin:
      case QEvent::TabletPress:
        last_input_was_key_ = false;
        return false;
      case QEvent::FocusIn:
        break;
      default:
        return false;
    }
    auto* button = qobject_cast<QAbstractButton*>(watched);
    if (button == nullptr) {
      return false;
    }
    const auto reason = static_cast<QFocusEvent*>(event)->reason();
    if (reason == Qt::PopupFocusReason || reason == Qt::ActiveWindowFocusReason) {
      return false;
    }
    // Qt also gives a newly activated window its first focus with the Tab reason
    // (focusNextPrevChild), so a Tab or Backtab focus counts only after a key press: a dialog
    // opened by a click shows no mark on its first button (GitHub issue 862 follow-up).
    const bool tab = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason;
    const bool keyboard = (tab && last_input_was_key_) || reason == Qt::ShortcutFocusReason;
    if (button->property(kKeyboardFocusProperty).toBool() != keyboard) {
      button->setProperty(kKeyboardFocusProperty, keyboard);
      // The sheet's attribute selectors are matched at polish time.
      button->style()->unpolish(button);
      button->style()->polish(button);
      button->update();
    }
    return false;
  }

 private:
  // The last press of any kind was a key (none yet: not a key).
  bool last_input_was_key_ = false;
};

}  // namespace

void install_keyboard_focus_marks() {
  static KeyboardFocusMarks* marks = nullptr;
  if (marks == nullptr && qApp != nullptr) {
    marks = new KeyboardFocusMarks(qApp);
    qApp->installEventFilter(marks);
  }
}

int AppStyle::pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const {
  // QToolBarLayout asks with the bar, QToolBarExtension::sizeHint with the button itself.
  if (metric == PM_ToolBarExtensionExtent && widget != nullptr) {
    const auto* bar = widget->property(kToolBarExtensionHiddenProperty).isValid() ? widget : widget->parentWidget();
    if (bar != nullptr && bar->property(kToolBarExtensionHiddenProperty).toBool()) {
      return 0;
    }
  }
  if (metric == PM_ToolBarHandleExtent && widget != nullptr) {
    if (const auto extent = widget->property(kToolPaletteHandleExtentProperty); extent.isValid()) {
      return extent.toInt();
    }
  }
  return QProxyStyle::pixelMetric(metric, option, widget);
}

int AppStyle::styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                        QStyleHintReturn* return_data) const {
  // Sliders: a left-click anywhere on the groove jumps straight to that value and begins
  // dragging, instead of Qt's default page-step that crawls toward the cursor in chunks.
  if (hint == SH_Slider_AbsoluteSetButtons) {
    return Qt::LeftButton;
  }
  // Tool-button flyouts (DelayedPopup, e.g. the marquee/shape buttons in the tool
  // palette) open after a short Photoshop-like hold instead of Qt's much longer default
  // (600 ms). A left double-click opens them too; that lives in configure_tool_flyout
  // (main_window_actions_tool_palette.cpp).
  if (hint == SH_ToolButton_PopupDelay) {
    return 200;  // ms; press-and-hold flyout delay (300 felt sluggish)
  }
  // Dialog buttons carry text only, as on Windows. On Linux the desktop's icon theme
  // supplies OK/Cancel glyphs drawn for its own light or dark scheme, which need not match
  // Patchy's (dark checkmarks on dark buttons, GitHub issue 99).
  if (hint == SH_DialogButtonBox_ButtonsHaveIcons) {
    return 0;
  }
#ifdef Q_OS_MACOS
  // Form layouts consult the style: QMacStyle keeps fields at their size hint and
  // right-aligns labels (Aqua HIG), which shrinks line edits and combos to slivers in
  // dialogs designed around the roomy Windows form behavior (Brush Tips manager, Layer
  // Style pages). Pin the Windows behavior everywhere.
  if (hint == SH_FormLayoutFieldGrowthPolicy) {
    return QFormLayout::AllNonFixedFieldsGrow;
  }
  if (hint == SH_FormLayoutLabelAlignment) {
    return Qt::AlignLeft | Qt::AlignVCenter;
  }
#endif
  return QProxyStyle::styleHint(hint, option, widget, return_data);
}

QIcon AppStyle::standardIcon(StandardPixmap standard_icon, const QStyleOption* option,
                             const QWidget* widget) const {
  // A toolbar's overflow button: Patchy's own chevron in the scheme's icon ink, not the
  // platform's glyph (issue 99: the desktop theme's dark chevron on a dark button).
  if (standard_icon == SP_ToolBarHorizontalExtensionButton) {
    return themed_svg_icon(QStringLiteral("chevron-right"));
  }
  // A vertical bar's overflow opens extra columns to the RIGHT, so its arrow
  // points right too (GitHub issue 122: the old down arrow suggested the tools
  // would slide up). The tool palette flips it to a left arrow while expanded
  // (apply_extension_chevron in main_window_actions_tool_palette.cpp).
  // On the right side of the window the columns open to the left (GitHub issue 865).
  if (standard_icon == SP_ToolBarVerticalExtensionButton) {
    const auto* bar = widget != nullptr ? widget->parentWidget() : nullptr;
    const bool on_right = bar != nullptr && bar->property(kToolPaletteOnRightProperty).toBool();
    return themed_svg_icon(on_right ? QStringLiteral("chevron-left") : QStringLiteral("chevron-right"));
  }
  return QProxyStyle::standardIcon(standard_icon, option, widget);
}

void AppStyle::drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                             const QWidget* widget) const {
  // A separator row of a combo box's list (QComboBox::insertSeparator). Qt's list delegate
  // paints it as the base style's toolbar separator from a default option, so in that
  // style's shape and the application palette's window color, neither of which the theme
  // sets: a faint dark line on a Windows desktop in dark mode, two gray pixels in light
  // mode, and a two pixel near-white bar on Fusion with a light palette (Linux, and every
  // offscreen capture) over the Dark scheme's list (GitHub issue 696 follow-up). One line in
  // the theme's menu separator color, with the menus' side margins, in the row Qt gives it
  // (one frame width tall).
  if (element == PE_IndicatorToolBarSeparator && option != nullptr && painter != nullptr &&
      qobject_cast<const QComboBox*>(widget) != nullptr) {
    constexpr int kSideMargin = 6;
    const QRect row = option->rect;
    painter->fillRect(QRect(row.left() + kSideMargin, row.top() + (row.height() - 1) / 2,
                            std::max(0, row.width() - 2 * kSideMargin), 1),
                      theme().menu_separator);
    return;
  }
  // A spin box framed by the app stylesheet alone, without dialog_spinbox_button_style, gets its
  // step arrows from the base style. Fusion, the Linux desktop style and the style of every
  // offscreen run (Qt's offscreen platform names no other), receives an arrow rect one frame
  // width too small and draws nothing in it, so the buttons came out blank (the internal
  // screenshots of GitHub issue 404). Hand it the frame back; the Windows style draws there
  // already.
  if ((element == PE_IndicatorSpinUp || element == PE_IndicatorSpinDown) && option != nullptr &&
      baseStyle()->name().compare(QStringLiteral("fusion"), Qt::CaseInsensitive) == 0) {
    const int frame = baseStyle()->pixelMetric(PM_DefaultFrameWidth, option, widget);
    if (const auto* spin = qstyleoption_cast<const QStyleOptionSpinBox*>(option)) {
      QStyleOptionSpinBox widened(*spin);
      widened.rect = spin->rect.adjusted(-frame, -frame, frame, frame);
      QProxyStyle::drawPrimitive(element, &widened, painter, widget);
      return;
    }
    QStyleOption widened(*option);
    widened.rect = option->rect.adjusted(-frame, -frame, frame, frame);
    QProxyStyle::drawPrimitive(element, &widened, painter, widget);
    return;
  }
  // The tool palette's drag grip (GitHub issue 865): two short lines across the handle band
  // in the separator color, Patchy's own mark rather than the platform's dotted handle.
  if (element == PE_IndicatorToolBarHandle && option != nullptr && painter != nullptr && widget != nullptr &&
      widget->property(kToolPaletteHandleExtentProperty).isValid()) {
    const QRect band = option->rect;
    const int length = std::min(band.width(), std::max(8, band.width() * 2 / 5));
    const int left = band.left() + (band.width() - length) / 2;
    const int middle = band.top() + band.height() / 2;
    painter->fillRect(QRect(left, middle - 2, length, 1), theme().tool_palette_separator);
    painter->fillRect(QRect(left, middle + 1, length, 1), theme().tool_palette_separator);
    return;
  }
  QProxyStyle::drawPrimitive(element, option, painter, widget);
}

}  // namespace patchy::ui
