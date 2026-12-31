// MainWindow::build_options_bar(): the Options-bar phase of create_actions()
// (the top toolbar, its FlowLayout/OptionsFlowContainer hosts from
// options_flow_layout.hpp, and every
// per-tool option control), split out of main_window_actions.cpp along with
// the anonymous-namespace widget helpers only this phase uses.
// Pure function move; behavior must stay identical, and the construction
// order is load-bearing (see create_actions() for the phase order).

#include "core/vector_live_shapes.hpp"
#include "core/layer_alignment.hpp"
#include "ui/custom_shape_library.hpp"
#include "ui/custom_shape_picker.hpp"
#include "ui/canvas_types.hpp"
#include "ui/main_window.hpp"
#include "ui/gradient_stops_editor.hpp"
#include <QApplication>
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "ui/clone_source_panel.hpp"
#include "ui/appearance_edits.hpp"
#include "ui/appearance_properties.hpp"
#include "ui/artboard_preset_picker.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/main_window_actions_internal.hpp"
#include "ui/options_flow_layout.hpp"

#include "ai/segmentation_engine.hpp"
#include "ui/object_selection_model_download.hpp"

#include "core/vector_shape.hpp"
#include "core/pixel_tools.hpp"
#include "ui/action_icons.hpp"
#include "ui/app_settings.hpp"
#include "ui/brush_dynamics_popup.hpp"
#include "ui/brush_presets.hpp"
#include "ui/brush_automation.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/brush_tip_library.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/brush_tip_picker.hpp"
#include "ui/modifier_names.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/curved_slider.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/document_float_window.hpp"
#include "ui/font_picker.hpp"
#include "ui/color_panel.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/localization.hpp"
#include "ui/measurement_units.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/pattern_library.hpp"
#include "ui/pattern_manager_dialog.hpp"
#include "ui/scanner_import.hpp"
#include "ui/shape_appearance_dialog.hpp"
#include "ui/shape_pixel_options.hpp"
#include "ui/stroke_preset_manager_dialog.hpp"
#include "ui/text_font_service.hpp"
#include "ui/text_layout.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tile_preview_window.hpp"
#include "ui/unit_spin_box.hpp"
#include "ui/warp_text_dialog.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/update_checker.hpp"
#include "ui/ui_text_size.hpp"
#include "ui/zoom_status_bar.hpp"

#include <QAction>
#include <QAbstractButton>
#include <QActionGroup>
#include <QAbstractSpinBox>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFocusEvent>
#include <QFont>
#include <QFontComboBox>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMargins>
#include <QMouseEvent>
#include <QLatin1String>
#include <QMenu>
#include <QObject>
#include <QOverload>
#include <QPaintEvent>
#include <QScopedValueRollback>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QPainter>
#include <QPen>
#include <QPointF>
#include <QPointer>
#include <QPushButton>
#include <QRect>
#include <QSignalBlocker>
#include <QSize>
#include <QSizeF>
#include <QSizePolicy>
#include <QSlider>
#include <QSpinBox>
#include <QString>
#include <QStyle>
#include <QStringLiteral>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QToolBar>
#include <QTimer>
#include <QToolButton>
#include <QVariant>
#include <QWidget>
#include <QWidgetAction>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <tuple>
#include <array>
#include <cstddef>
#include <numeric>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <functional>
#include <initializer_list>
#include <optional>
#include <qlatin1stringview.h>
#include <utility>
#include <vector>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

namespace {

// The first and last columns `widget` paints inside `scan` over the bar's background, rendered
// as it draws there (a column counts when it differs from the background as the separator test
// reads it). Font metrics alone miss by up to 2 px on some platforms: macOS draws a label's
// first glyph left of its tightBoundingRect, which put the separator beside it off center.
std::optional<std::pair<int, int>> painted_ink_columns(const QWidget& widget, const QRect& scan) {
  if (widget.width() <= 0 || widget.height() <= 0) {
    return std::nullopt;
  }
  // Not from inside a render of ours. The first show of a bar that was never shown (the Home
  // Screen keeps it hidden from startup until a document opens) lays it out while its controls
  // still wait for their first resize: render() sends it, the resize lays the bar out again, and
  // that layout came back here without end. The inner pass measures from font metrics; the
  // outer one finishes after it and places the separators from the painted ink.
  static bool rendering = false;
  if (rendering) {
    return std::nullopt;
  }
  const QScopedValueRollback guard(rendering, true);
  const QColor background = theme().options_bar_bg;
  QImage image(widget.size(), QImage::Format_RGB32);
  image.fill(background);
  const_cast<QWidget&>(widget).render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
  const auto differs = [&background](QRgb pixel) {
    return std::abs(qRed(pixel) - background.red()) + std::abs(qGreen(pixel) - background.green()) +
               std::abs(qBlue(pixel) - background.blue()) >
           30;
  };
  const QRect area = scan.intersected(image.rect());
  int first = -1;
  int last = -1;
  for (int x = area.left(); x <= area.right(); ++x) {
    for (int y = area.top(); y <= area.bottom(); ++y) {
      if (differs(image.pixel(x, y))) {
        first = first < 0 ? x : first;
        last = x;
        break;
      }
    }
  }
  if (first < 0) {
    return std::nullopt;
  }
  return std::make_pair(first, last);
}

class CheckGlyphBox final : public QCheckBox {
public:
  explicit CheckGlyphBox(const QString& text, QWidget* parent = nullptr) : QCheckBox(text, parent) {
    setMinimumHeight(24);
  }

  // Text plus the glyph; the 58 px floor keeps a one-word box from looking cramped. The old
  // 92 px floor (chip-era) left "End" or "Stroke" wider than their text and pushed long
  // rows onto a second line at 1366 px (GitHub issue 91).
  QSize sizeHint() const override {
    const auto text_width = fontMetrics().horizontalAdvance(text());
    return QSize(std::max(58, text_width + 34), 24);
  }

  // The glyph's left edge and the text's last inked column (options_bar_ink_insets).
  [[nodiscard]] QMargins ink_insets() const {
    // The text as painted, inside the keyboard-focus outline (that must not move the line).
    const auto painted = painted_ink_columns(*this, QRect(kTextLeft, 1, width() - kTextLeft - 1, height() - 2));
    const int last = painted ? painted->second : kTextLeft + fontMetrics().tightBoundingRect(text()).right();
    // The box's antialiased 1 px outline reaches half a pixel left of kGlyphLeft.
    return QMargins(kGlyphLeft - 1, 0, std::max(0, width() - 1 - last), 0);
  }

protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // Every color here is a role: this glyph is painted, not styled, so it would
    // otherwise stay dark-on-dark in the Light scheme. No box ever gets a field
    // frame behind it: Auto-Select and Anti-alias once did and read as buttons
    // beside their plain neighbours (GitHub issue 167).
    const auto& colors = theme();
    const QRect box(kGlyphLeft, (height() - 14) / 2, 14, 14);
    painter.setBrush(isChecked() ? colors.accent : colors.checkbox_compact_bg);
    painter.setPen(
        QPen(isChecked() ? colors.checkbox_accent_border : colors.checkbox_compact_border, 1));
    painter.drawRect(box);
    if (isChecked()) {
      painter.setPen(QPen(colors.text_on_accent, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawLine(QPointF(box.left() + 3.0, box.center().y() + 0.5), QPointF(box.left() + 6.0, box.bottom() - 3.0));
      painter.drawLine(QPointF(box.left() + 6.0, box.bottom() - 3.0), QPointF(box.right() - 2.0, box.top() + 3.0));
    }

    painter.setPen(isEnabled() ? colors.text_bright : colors.text_disabled);
    painter.drawText(QRect(kTextLeft, 0, width() - kTextLeft - 3, height()), Qt::AlignVCenter | Qt::AlignLeft, text());

    // Keyboard focus only: the bar's focus outline around the glyph and its text (GitHub
    // issue 440). A click focuses without it, so the box never reads as a framed button.
    if (hasFocus() && property(kOptionsBarKeyboardFocusProperty).toBool()) {
      painter.setRenderHint(QPainter::Antialiasing, false);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(colors.accent_border_bright, 1));
      painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
  }

private:
  static constexpr int kGlyphLeft = 7;
  static constexpr int kTextLeft = kGlyphLeft + 14 + 6;  // box.right() + 7
};

// The columns inside the icon's pixmap that hold any ink, cached per icon and size.
std::pair<int, int> icon_ink_columns(const QIcon& icon, const QSize& size) {
  static QHash<QString, std::pair<int, int>> cache;
  const QString key = QString::number(icon.cacheKey()) + QLatin1Char('/') + QString::number(size.width()) +
                      QLatin1Char('x') + QString::number(size.height());
  if (const auto found = cache.constFind(key); found != cache.constEnd()) {
    return *found;
  }
  const QImage image = icon.pixmap(size, 1.0).toImage().convertToFormat(QImage::Format_ARGB32);
  int first = -1;
  int last = -1;
  for (int x = 0; x < image.width(); ++x) {
    for (int y = 0; y < image.height(); ++y) {
      if (qAlpha(image.pixel(x, y)) > 16) {
        first = first < 0 ? x : first;
        last = x;
        break;
      }
    }
  }
  const auto columns = first < 0 ? std::make_pair(0, size.width() - 1) : std::make_pair(first, last);
  cache.insert(key, columns);
  return columns;
}

// How far a bar control's visible ink sits inside its box on the left and right, so each
// separator's line can sit halfway between the ink on either side (GitHub issue 181
// follow-up; FlowLayout::set_ink_insets). Fields, push buttons, swatches and
// pickers draw their frame at the box edge: zero.
QMargins options_bar_ink_insets(const QWidget& widget) {
  if (const auto* check = dynamic_cast<const CheckGlyphBox*>(&widget)) {
    return check->ink_insets();
  }
  const auto text_insets = [&widget](const QString& text, int text_x) {
    const QRect ink = widget.fontMetrics().tightBoundingRect(text);
    if (text.trimmed().isEmpty() || ink.isEmpty()) {
      return QMargins();
    }
    return QMargins(std::max(0, text_x + ink.left()), 0, std::max(0, widget.width() - 1 - (text_x + ink.right())), 0);
  };
  if (const auto* label = qobject_cast<const QLabel*>(&widget)) {
    if (label->textFormat() == Qt::RichText || label->text().isEmpty()) {
      return {};
    }
    if (const auto painted = painted_ink_columns(*label, label->rect())) {
      return QMargins(painted->first, 0, label->width() - 1 - painted->second, 0);
    }
    const QRect contents = label->contentsRect().adjusted(label->margin(), 0, -label->margin(), 0);
    const int advance = label->fontMetrics().horizontalAdvance(label->text());
    // QLabel's own indent (QLabelPrivate::documentRect): half an 'x' once it has a frame.
    int indent = label->indent();
    if (indent < 0 && label->frameWidth() > 0) {
      indent = label->fontMetrics().horizontalAdvance(QLatin1Char('x')) / 2 - label->margin();
    }
    // No horizontal flag reads as left (QStyle::visualAlignment), the bar's labels included.
    const auto align = label->alignment();
    int text_x = contents.left() + std::max(0, indent);
    if ((align & Qt::AlignHCenter) != 0) {
      text_x = contents.left() + (contents.width() - advance) / 2;
    } else if ((align & Qt::AlignRight) != 0) {
      text_x = contents.right() + 1 - std::max(0, indent) - advance;
    }
    return text_insets(label->text(), text_x);
  }
  // A plain tool button shows a transparent frame until it is hovered or checked, so its
  // icon or text is the ink; so does the Dynamics icon toggle. Other subclasses (the tip and
  // preset pickers) and swatches are framed.
  const auto* button = qobject_cast<const QToolButton*>(&widget);
  if (button == nullptr ||
      (button->metaObject() != &QToolButton::staticMetaObject &&
       qobject_cast<const BrushDynamicsButton*>(button) == nullptr) ||
      button->property("optionsBarSwatch").toBool() || button->property("optionsBarFramedButton").toBool()) {
    return {};
  }
  if (button->toolButtonStyle() == Qt::ToolButtonIconOnly && !button->icon().isNull()) {
    const QSize shown = button->icon().actualSize(button->iconSize());
    const int icon_x = (button->width() - shown.width()) / 2;
    const auto [first, last] = icon_ink_columns(button->icon(), shown);
    return QMargins(icon_x + first, 0, std::max(0, button->width() - 1 - (icon_x + last)), 0);
  }
  if (button->toolButtonStyle() == Qt::ToolButtonTextOnly || button->icon().isNull()) {
    const QString text = button->text();
    return text_insets(text, (button->width() - button->fontMetrics().horizontalAdvance(text)) / 2);
  }
  return {};
}

// Photoshop's Useful Mixer Brush Combinations as Wet/Load/Mix triples,
// VERIFIED against Photoshop 2026 on 2026-08-14 by selecting each preset in
// the real UI and reading currentToolOptions back over COM
// (local-test-fixtures/mixer-calibration/preset-readings.txt). Photoshop sets
// Mix to 0 on the dry rows even though the control is greyed there. Names are
// generic descriptive English words, tr()'d for display.
struct MixerCombination {
  const char* name;
  int wet;
  int load;
  int mix;
};

const std::array<MixerCombination, 12>& mixer_useful_combinations() {
  static constexpr std::array<MixerCombination, 12> kCombinations = {{
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Dry"), 0, 50, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Dry, Light Load"), 0, 5, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Dry, Heavy Load"), 0, 100, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Moist"), 10, 5, 50},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Moist, Light Mix"), 10, 5, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Moist, Heavy Mix"), 10, 5, 100},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Wet"), 50, 50, 50},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Wet, Light Mix"), 50, 50, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Wet, Heavy Mix"), 50, 50, 100},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Very Wet"), 100, 50, 50},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Very Wet, Light Mix"), 100, 50, 0},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Very Wet, Heavy Mix"), 100, 50, 100},
  }};
  return kCombinations;
}

}  // namespace

namespace {

// The transform types on the Move bar and the transform session bar (GitHub issue
// 299), in Edit > Transform's order. Scale and Rotate stay in the menu: the plain box
// does both, and the session row must keep one line in a 1180 px window.
struct TransformTypeButton {
  const char* tooltip;
  const char* icon;
  const char* move_object_name;
  const char* session_object_name;
  TransformDistortMode mode;
  bool warp;
};

constexpr std::array<TransformTypeButton, 4> kTransformTypeButtons{{
    {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Skew"), "transform-skew", "moveTransformSkewButton",
     "transformSkewModeButton", TransformDistortMode::Skew, false},
    {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Distort"), "transform-distort", "moveTransformDistortButton",
     "transformDistortModeButton", TransformDistortMode::Distort, false},
    {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Perspective"), "transform-perspective",
     "moveTransformPerspectiveButton", "transformPerspectiveModeButton", TransformDistortMode::Perspective, false},
    {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Warp Transform"), "warp", "moveWarpButton",
     "transformWarpModeButton", TransformDistortMode::None, true},
}};

// The session button's TransformDistortMode, read by sync_transform_type_buttons.
constexpr const char* kTransformTypeModeProperty = "patchy.transformTypeMode";

// The sample squares of the Pick tool's Size and the Magic Wand's Sample (GitHub issues
// 151 and 435): two separate settings with the same entries.
constexpr std::array<int, 7> kEyedropperSampleSizes{1, 3, 5, 11, 31, 51, 101};

QString eyedropper_sample_size_text(int size) {
  return size == 1 ? QCoreApplication::translate(kMainWindowTranslationContext, "Point Sample")
                   : QCoreApplication::translate(kMainWindowTranslationContext, "%1 by %1 Average").arg(size);
}

void fill_sample_size_combo(QComboBox* combo, int current_size) {
  for (const int size : kEyedropperSampleSizes) {
    combo->addItem(eyedropper_sample_size_text(size), size);
  }
  combo->setCurrentIndex(std::max(0, combo->findData(current_size)));
}

void retranslate_sample_size_combo(QComboBox* combo) {
  const QSignalBlocker blocker(combo);
  for (int index = 0; index < combo->count(); ++index) {
    combo->setItemText(index, eyedropper_sample_size_text(combo->itemData(index).toInt()));
  }
}

}  // namespace

namespace {

// An options-bar button that opens a menu of further options (Move's align
// menu, Crop options, Smoothing options): the gear icon, InstantPopup, and the
// optionsBarMenuButton QSS rule (main_window_theme.cpp), which pins the height
// to 20 px so the bar row holds (ui_brush_tip_picker_keeps_options_bar_height)
// and hides the menu arrow.
void make_options_menu_button(QToolButton* button) {
  button->setIcon(simple_icon(QStringLiteral("gear")));
  button->setIconSize(QSize(16, 16));
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setProperty("optionsBarMenuButton", true);
  button->setFocusPolicy(Qt::NoFocus);
  button->setPopupMode(QToolButton::InstantPopup);
}

// The closed combo is deliberately compact (the Options bar must keep the
// mixer row on one line), so the popup list needs its own width or every
// entry truncates to "Dry...oad".
void widen_combo_popup_to_items(QComboBox* combo) {
  const QFontMetrics metrics(combo->font());
  int width = 0;
  for (int i = 0; i < combo->count(); ++i) {
    width = std::max(width, metrics.horizontalAdvance(combo->itemText(i)));
  }
  combo->view()->setMinimumWidth(width + 36);
}

// Gives every combo box on the bar (`toolbar` and the popups it owns) the scrolling list
// popup, which opens below the box (above it only when the screen has no room below), at
// least as wide as the box and widened to its longest entry. Fusion and the macOS style
// otherwise open a menu placed so the current entry covers the box, so with a later entry
// chosen the list ran up over the bar (GitHub issue 613). A combo that already chose its
// row count (blend modes, gradients, patterns, the font picker) keeps it. Runs once the bar
// is built; ui_options_bar_lists_open_below_their_box checks every combo on it.
void open_options_bar_lists_below(QToolBar& toolbar) {
  for (auto* combo : toolbar.findChildren<QComboBox*>()) {
    if (uses_scrolling_list_popup(*combo)) {
      continue;
    }
    use_scrolling_list_popup(*combo, std::max(combo->maxVisibleItems(), kLongListPopupRows));
    fit_combo_popup_to_entries(*combo);
  }
}

// A combo box of fixed width whose entries can be longer than the box (the Crop bar's Preset
// list: "1080 x 1350 px (Portrait Post)", a saved preset's name): the closed box ends a long
// entry in an ellipsis instead of cutting it mid-letter. The open list shows entries whole.
class ElidingComboBox final : public QComboBox {
 public:
  using QComboBox::QComboBox;

 protected:
  void paintEvent(QPaintEvent*) override {
    QStylePainter painter(this);
    QStyleOptionComboBox option;
    initStyleOption(&option);
    painter.drawComplexControl(QStyle::CC_ComboBox, option);
    const int room =
        style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, this).width() - 2;
    option.currentText = option.fontMetrics.elidedText(option.currentText, Qt::ElideRight, std::max(0, room));
    painter.drawControl(QStyle::CE_ComboBoxLabel, option);
  }
};

// Runs `callback` once, on the first click, key press or wheel turn on `widget`, before the
// widget handles it. Owned by the widget.
class FirstUseHook final : public QObject {
 public:
  FirstUseHook(QWidget* widget, std::function<void()> callback) : QObject(widget), callback_(std::move(callback)) {
    widget->installEventFilter(this);
  }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    const auto type = event->type();
    if (callback_ && (type == QEvent::MouseButtonPress || type == QEvent::KeyPress || type == QEvent::Wheel)) {
      watched->removeEventFilter(this);
      const auto callback = std::move(callback_);
      callback_ = nullptr;
      callback();
    }
    return false;
  }

 private:
  std::function<void()> callback_;
};

// The control a focus or key event in the Options bar belongs to: a spin box or combo box
// for its line edit.
QWidget* options_bar_focus_control(QWidget* widget) {
  if (auto* parent = widget->parentWidget();
      qobject_cast<QLineEdit*>(widget) != nullptr &&
      (qobject_cast<QAbstractSpinBox*>(parent) != nullptr || qobject_cast<QComboBox*>(parent) != nullptr)) {
    return parent;
  }
  return widget;
}

// A control the keyboard types into, where Enter commits.
bool is_options_bar_text_field(const QWidget* widget) {
  if (qobject_cast<const QAbstractSpinBox*>(widget) != nullptr || qobject_cast<const QLineEdit*>(widget) != nullptr) {
    return true;
  }
  const auto* combo = qobject_cast<const QComboBox*>(widget);
  return combo != nullptr && combo->isEditable();
}

constexpr char kOptionsBarFocusTextProperty[] = "patchy.optionsFocusText";

void set_options_bar_keyboard_focus(QWidget* control, bool keyboard) {
  if (control->property(kOptionsBarKeyboardFocusProperty).toBool() == keyboard) {
    return;
  }
  control->setProperty(kOptionsBarKeyboardFocusProperty, keyboard);
  // Dynamic properties are matched at polish time only.
  control->style()->unpolish(control);
  control->style()->polish(control);
  control->update();
}

// The exclusive button group a bar control belongs to (the selection modes, Zoom In/Out, the
// Pick tool's Sets, text alignment): an exclusive QActionGroup behind a tool button's action,
// or an exclusive QButtonGroup. Null for any other control.
QObject* options_bar_exclusive_group(QWidget* widget) {
  if (auto* tool_button = qobject_cast<QToolButton*>(widget);
      tool_button != nullptr && tool_button->defaultAction() != nullptr) {
    auto* group = tool_button->defaultAction()->actionGroup();
    return group != nullptr && group->exclusionPolicy() != QActionGroup::ExclusionPolicy::None ? group : nullptr;
  }
  if (auto* button = qobject_cast<QAbstractButton*>(widget); button != nullptr && button->group() != nullptr) {
    return button->group()->exclusive() ? button->group() : nullptr;
  }
  return nullptr;
}

bool options_bar_button_checked(QWidget* widget) {
  const auto* button = qobject_cast<QAbstractButton*>(widget);
  return button != nullptr && button->isChecked();
}

// Whether a bar control takes Tab focus. Qt moves Qt::TabFocus within a QButtonGroup to the
// button that last had focus (QAbstractButton's focusInEvent), so a group's button counts
// when any button of its group takes Tab focus.
bool options_bar_takes_tab_focus(QWidget* widget) {
  if ((widget->focusPolicy() & Qt::TabFocus) != 0) {
    return true;
  }
  const auto* button = qobject_cast<QAbstractButton*>(widget);
  if (button == nullptr || button->group() == nullptr || !button->group()->exclusive()) {
    return false;
  }
  const auto buttons = button->group()->buttons();
  return std::any_of(buttons.begin(), buttons.end(),
                     [](const QAbstractButton* other) { return (other->focusPolicy() & Qt::TabFocus) != 0; });
}

// A group's visible, enabled buttons, left to right.
std::vector<QAbstractButton*> options_bar_group_members(QWidget* container, QObject* group) {
  std::vector<QAbstractButton*> members;
  for (auto* button : container->findChildren<QAbstractButton*>()) {
    if (button->isVisible() && button->isEnabled() && options_bar_exclusive_group(button) == group) {
      members.push_back(button);
    }
  }
  std::sort(members.begin(), members.end(), [container](QAbstractButton* a, QAbstractButton* b) {
    return a->mapTo(container, QPoint()).x() < b->mapTo(container, QPoint()).x();
  });
  return members;
}

// The bar's Tab stops in reading order: visible, enabled controls that take Tab focus, row by
// row, left to right (a spin box or combo once, not its line edit). An exclusive button group
// is one stop, its checked button, as a radio group is (GitHub issue 440 follow-up).
std::vector<QWidget*> options_bar_tab_stops(QWidget* container) {
  struct Stop {
    QWidget* widget;
    QPoint center;
  };
  std::vector<Stop> stops;
  for (auto* widget : container->findChildren<QWidget*>()) {
    if (options_bar_focus_control(widget) != widget || widget->focusProxy() != nullptr ||
        !options_bar_takes_tab_focus(widget) || !widget->isVisible() || !widget->isEnabled()) {
      continue;
    }
    stops.push_back({widget, widget->mapTo(container, widget->rect().center())});
  }
  // Rows first (a wrapped bar), then x. Controls on one row are centered on it, so their
  // centers sit within a few pixels; rows are a field height apart.
  std::sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) { return a.center.y() < b.center.y(); });
  constexpr int kSameRowSlack = 8;
  auto row_start = stops.begin();
  while (row_start != stops.end()) {
    auto row_end = row_start;
    while (row_end != stops.end() && row_end->center.y() - row_start->center.y() <= kSameRowSlack) {
      ++row_end;
    }
    std::stable_sort(row_start, row_end, [](const Stop& a, const Stop& b) { return a.center.x() < b.center.x(); });
    row_start = row_end;
  }
  // Each group's stop sits where its first button does, and is its checked button.
  std::vector<std::pair<QObject*, QWidget*>> group_stops;
  for (const auto& stop : stops) {
    if (auto* group = options_bar_exclusive_group(stop.widget); group != nullptr) {
      const auto found = std::find_if(group_stops.begin(), group_stops.end(),
                                      [group](const auto& entry) { return entry.first == group; });
      if (found == group_stops.end()) {
        group_stops.emplace_back(group, stop.widget);
      } else if (options_bar_button_checked(stop.widget) && !options_bar_button_checked(found->second)) {
        found->second = stop.widget;
      }
    }
  }
  std::vector<QWidget*> widgets;
  widgets.reserve(stops.size());
  std::vector<QObject*> placed;
  for (const auto& stop : stops) {
    auto* group = options_bar_exclusive_group(stop.widget);
    if (group == nullptr) {
      widgets.push_back(stop.widget);
    } else if (std::find(placed.begin(), placed.end(), group) == placed.end()) {
      placed.push_back(group);
      widgets.push_back(std::find_if(group_stops.begin(), group_stops.end(), [group](const auto& entry) {
                          return entry.first == group;
                        })->second);
    }
  }
  return widgets;
}

// The editor of a live inline text session, which keeps the keyboard (GitHub issue 175); null
// without one.
QTextEdit* live_text_session_editor(const CanvasWidget* canvas) {
  if (canvas == nullptr) {
    return nullptr;
  }
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  if (editor == nullptr || editor->property(kTextEditorFinishedProperty).toBool() || !editor->isVisible()) {
    return nullptr;
  }
  return editor;
}

// Whether a press at `position` on `widget` lands on an empty part of the options bar, the tool
// palette or the document tab strip: the space between and beside their controls, a separator, or
// a label that is no scrub handle. A press that a control let through (a disabled button) comes
// by again on the control's parent: that is still the control's, so it does not count.
bool press_is_on_empty_strip(const QWidget& widget, QPoint position, const QWidget& options_content,
                             const QTabWidget* document_tabs) {
  if (!widget.rect().contains(position) || widget.childAt(position) != nullptr) {
    return false;
  }
  if (&widget == &options_content || &widget == options_content.parentWidget()) {
    return !scrub_handle_at(widget, position);
  }
  if (options_content.isAncestorOf(&widget)) {
    return dynamic_cast<const OptionsBarSeparator*>(&widget) != nullptr ||
           (qobject_cast<const QLabel*>(&widget) != nullptr && !scrub_handle_at(widget, position));
  }
  if (document_tabs != nullptr && document_tabs->isAncestorOf(&widget)) {
    const auto* tabs = document_tabs->tabBar();
    return &widget == tabs && tabs->tabAt(position) < 0;
  }
  // The palette's own surface, its color cell, a two-column row and the lines between groups.
  const auto name = widget.objectName();
  if (name == QLatin1String("toolPalette")) {
    return true;
  }
  const auto* parent = widget.parentWidget();
  return parent != nullptr && parent->objectName() == QLatin1String("toolPalette") &&
         (name == QLatin1String("toolPaletteFooter") || name == QLatin1String("toolPaletteRow") ||
          widget.inherits("QToolBarSeparator"));
}

}  // namespace

bool MainWindow::handle_options_bar_focus_event(QObject* watched, QEvent* event) {
  const auto type = event->type();
  if ((type != QEvent::FocusIn && type != QEvent::FocusOut && type != QEvent::KeyPress &&
       type != QEvent::ShortcutOverride && type != QEvent::MouseButtonPress) ||
      options_flow_container_ == nullptr || !watched->isWidgetType()) {
    return false;
  }
  auto* widget = static_cast<QWidget*>(watched);
  if (type == QEvent::MouseButtonPress) {
    // Nothing takes the keyboard on an empty part of the bar, the tool palette or the tab strip,
    // so a click there left it in the field. It counts as a click away, like one on the canvas:
    // the field keeps its typed value (GitHub issue 890). The press itself goes on, for the
    // palette's grip.
    const auto* mouse = static_cast<QMouseEvent*>(event);
    if (auto* focus = QApplication::focusWidget();
        mouse->button() == Qt::LeftButton && focus != nullptr && options_flow_container_->isAncestorOf(focus) &&
        press_is_on_empty_strip(*widget, mouse->position().toPoint(), *options_flow_container_, document_tabs_)) {
      queue_keyboard_return_from_options_bar(focus);
      return false;
    }
  }
  if (!options_flow_container_->isAncestorOf(widget)) {
    return false;
  }
  auto* control = options_bar_focus_control(widget);
  if (type == QEvent::MouseButtonPress) {
    // A click on a control that takes only Tab focus (a tool button, a mode button) focuses it
    // like a click into a field, so Tab moves on from there; without the outline, and Space
    // still pans the canvas. A live text session keeps the keyboard instead (issue 175).
    if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton && control->isEnabled() &&
        options_bar_takes_tab_focus(control) && (control->focusPolicy() & Qt::ClickFocus) == 0 &&
        !control->hasFocus() && live_text_session_editor(canvas_) == nullptr) {
      control->setFocus(Qt::MouseFocusReason);
    }
    return false;
  }
  if (type == QEvent::FocusIn || type == QEvent::FocusOut) {
    // Tab and Backtab show the focus outline; a click or a programmatic focus clears it. A popup
    // or a window switch round trip keeps whatever the control had.
    const auto reason = static_cast<QFocusEvent*>(event)->reason();
    if (type == QEvent::FocusIn) {
      // The text Esc puts back in an editable combo (the font box).
      if (auto* combo = qobject_cast<QComboBox*>(control); combo != nullptr && combo->isEditable() &&
                                                           reason != Qt::PopupFocusReason &&
                                                           reason != Qt::ActiveWindowFocusReason) {
        combo->setProperty(kOptionsBarFocusTextProperty, combo->currentText());
      }
      if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason) {
        set_options_bar_keyboard_focus(control, true);
      } else if (reason != Qt::PopupFocusReason && reason != Qt::ActiveWindowFocusReason) {
        set_options_bar_keyboard_focus(control, false);
      }
    } else if (reason != Qt::PopupFocusReason && reason != Qt::ActiveWindowFocusReason) {
      set_options_bar_keyboard_focus(control, false);
    }
    return false;
  }
  // Keys: only the delivery to the focused control itself (a spin box hands the key to its line
  // edit by a direct call no filter sees, and a sent event may target an unfocused field).
  if (widget != QApplication::focusWidget()) {
    return false;
  }
  auto* key_event = static_cast<QKeyEvent*>(event);
  const bool escape = key_event->key() == Qt::Key_Escape && key_event->modifiers() == Qt::NoModifier;
  const bool enter = (key_event->key() == Qt::Key_Return || key_event->key() == Qt::Key_Enter) &&
                     is_options_bar_text_field(control);
  const auto tab_modifiers = key_event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier);
  const bool backtab = key_event->key() == Qt::Key_Backtab ||
                       (key_event->key() == Qt::Key_Tab && (key_event->modifiers() & Qt::ShiftModifier) != 0);
  const bool tab = (key_event->key() == Qt::Key_Tab || key_event->key() == Qt::Key_Backtab) &&
                   tab_modifiers == Qt::NoModifier && QApplication::activePopupWidget() == nullptr;
  // In an exclusive button group the arrow keys move to the neighbouring button and select it
  // (wrapping), and Enter selects the focused one, as in a radio group; Space presses it as any
  // button does (GitHub issue 440 follow-up).
  auto* group = options_bar_exclusive_group(control);
  const bool plain_key = (key_event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier;
  const bool group_arrow = group != nullptr && plain_key &&
                           (key_event->key() == Qt::Key_Left || key_event->key() == Qt::Key_Right ||
                            key_event->key() == Qt::Key_Up || key_event->key() == Qt::Key_Down);
  const bool group_enter =
      group != nullptr && plain_key && (key_event->key() == Qt::Key_Return || key_event->key() == Qt::Key_Enter);
  if (type == QEvent::ShortcutOverride) {
    // Esc belongs to the field (revert, then leave): no window shortcut runs on the same press.
    // Tab and Shift+Tab move within the bar below, and the arrows within a button group.
    if (escape || tab || group_arrow || group_enter) {
      key_event->accept();
      return true;
    }
    return false;
  }
  if (tab) {
    // Tab and Shift+Tab cycle through the bar's controls in reading order and wrap at either end;
    // the keyboard never walks on into the panels or the document tabs (GitHub issue 439
    // follow-up). Esc or Enter hand it back to the canvas.
    const auto stops = options_bar_tab_stops(options_flow_container_);
    const auto found = std::find(stops.begin(), stops.end(), control);
    std::size_t next = 0;
    if (found == stops.end()) {
      next = backtab ? stops.size() - 1 : 0;
    } else {
      const auto index = static_cast<std::size_t>(found - stops.begin());
      next = backtab ? (index + stops.size() - 1) % stops.size() : (index + 1) % stops.size();
    }
    if (found == stops.end() && group != nullptr) {
      // Focus on a group's unchecked button: its stop is the group's.
      const auto group_stop = std::find_if(stops.begin(), stops.end(), [group](QWidget* stop) {
        return options_bar_exclusive_group(stop) == group;
      });
      if (group_stop != stops.end()) {
        const auto index = static_cast<std::size_t>(group_stop - stops.begin());
        next = backtab ? (index + stops.size() - 1) % stops.size() : (index + 1) % stops.size();
      }
    }
    stops[next]->setFocus(backtab ? Qt::BacktabFocusReason : Qt::TabFocusReason);
    key_event->accept();
    return true;
  }
  if (group_arrow || group_enter) {
    auto* target = qobject_cast<QAbstractButton*>(control);
    if (group_arrow) {
      const auto members = options_bar_group_members(options_flow_container_, group);
      const auto found = std::find(members.begin(), members.end(), target);
      if (members.empty() || found == members.end()) {
        return false;
      }
      const bool back = key_event->key() == Qt::Key_Left || key_event->key() == Qt::Key_Up;
      const auto index = static_cast<std::size_t>(found - members.begin());
      target = members[back ? (index + members.size() - 1) % members.size() : (index + 1) % members.size()];
    }
    const QPointer<QAbstractButton> guarded(target);
    if (!target->isChecked()) {
      target->click();
    }
    if (guarded != nullptr && guarded->isVisible() && guarded->isEnabled() && !guarded->hasFocus()) {
      guarded->setFocus(Qt::TabFocusReason);
    }
    key_event->accept();
    return true;
  }
  if (!escape && !enter) {
    return false;
  }
  if (escape) {
    // A spin box puts back its value from before the edit itself (ToolbarSpinboxEscapeReverter,
    // GitHub issue 186). An editable combo (the font box) puts back its text from focus-in.
    if (auto* combo = qobject_cast<QComboBox*>(control); combo != nullptr && combo->isEditable()) {
      if (const auto before = combo->property(kOptionsBarFocusTextProperty);
          before.isValid() && combo->currentText() != before.toString()) {
        combo->setEditText(before.toString());
      }
    }
  }
  // The control handles the key first (a field commits on Enter), then the keyboard goes back to
  // the canvas, after this press, so the canvas never sees it (an Esc there would cancel a
  // transform or drop the selection). A control that lost the keyboard meanwhile keeps its place.
  queue_keyboard_return_from_options_bar(control);
  return false;
}

void MainWindow::queue_keyboard_return_from_options_bar(QWidget* control) {
  QTimer::singleShot(0, this, [this, control = QPointer<QWidget>(control)] {
    // The window's own focus widget, not the application's: a list can close because another
    // window took over, and the control would have the keyboard again on the way back.
    if (control != nullptr && control->window()->focusWidget() == control &&
        QApplication::activePopupWidget() == nullptr && QApplication::activeModalWidget() == nullptr) {
      return_keyboard_from_options_bar();
    }
  });
}

void MainWindow::return_keyboard_from_options_bar() {
  if (canvas_ == nullptr) {
    if (auto* focus = QApplication::focusWidget();
        focus != nullptr && options_flow_container_ != nullptr && options_flow_container_->isAncestorOf(focus)) {
      focus->clearFocus();
    }
    return;
  }
  auto* editor = live_text_session_editor(canvas_);
  if (const auto* bar_window = options_flow_container_ != nullptr ? options_flow_container_->window() : nullptr;
      bar_window != nullptr && !bar_window->isActiveWindow()) {
    // Another window has the keyboard and keeps it; only this window's remembered focus moves.
    // A canvas in a float window has a window of its own to remember it.
    if (auto* target = editor != nullptr ? static_cast<QWidget*>(editor) : canvas_; target->window() == bar_window) {
      target->setFocus(Qt::OtherFocusReason);
    } else if (auto* focus = bar_window->focusWidget();
               focus != nullptr && options_flow_container_->isAncestorOf(focus)) {
      focus->clearFocus();
    }
    return;
  }
  if (editor != nullptr) {
    return_keyboard_to_text_editor();
    return;
  }
  // The active document may sit in a float window.
  if (auto* window = canvas_->window(); window != nullptr && !window->isActiveWindow()) {
    window->activateWindow();
  }
  canvas_->setFocus(Qt::OtherFocusReason);
}

void MainWindow::retranslate_mixer_combination_combo() {
  if (mixer_combination_combo_ == nullptr) {
    return;
  }
  const QSignalBlocker blocker(mixer_combination_combo_);
  mixer_combination_combo_->setItemText(0, tr("Custom"));
  const auto& combinations = mixer_useful_combinations();
  for (std::size_t i = 0; i < combinations.size(); ++i) {
    mixer_combination_combo_->setItemText(static_cast<int>(i) + 1, tr(combinations[i].name));
  }
  widen_combo_popup_to_items(mixer_combination_combo_);
}

void MainWindow::sync_mixer_combination_combo() {
  if (mixer_combination_combo_ == nullptr) {
    return;
  }
  const auto* wet_spin = findChild<QSpinBox*>(QStringLiteral("mixerWetSpin"));
  const auto* load_spin = findChild<QSpinBox*>(QStringLiteral("mixerLoadSpin"));
  const auto* mix_spin = findChild<QSpinBox*>(QStringLiteral("mixerMixSpin"));
  if (wet_spin == nullptr || load_spin == nullptr || mix_spin == nullptr) {
    return;
  }
  int selection = 0;  // Custom
  const auto& combinations = mixer_useful_combinations();
  for (std::size_t i = 0; i < combinations.size(); ++i) {
    const auto& combination = combinations[i];
    if (combination.wet != wet_spin->value() || combination.load != load_spin->value()) {
      continue;
    }
    if (combination.mix >= 0 && combination.mix != mix_spin->value()) {
      continue;
    }
    selection = static_cast<int>(i) + 1;
    break;
  }
  const QSignalBlocker blocker(mixer_combination_combo_);
  mixer_combination_combo_->setCurrentIndex(selection);
}

void MainWindow::rebuild_vector_stroke_dash_combo() {
  auto* combo = vector_stroke_dash_combo_;
  if (combo == nullptr) return;
  {
    const QSignalBlocker blocker(combo);
    combo->clear();
    for (const auto preset : stroke_dash_presets_in_menu_order()) {
      combo->addItem(stroke_dash_preset_label(preset), static_cast<int>(preset));
    }
    const auto presets = load_stroke_style_presets();
    if (!presets.empty()) combo->insertSeparator(combo->count());
    for (std::size_t i = 0; i < presets.size(); ++i) {
      combo->addItem(presets[i].name, kSavedStrokePresetRow + static_cast<int>(i));
      combo->setItemData(combo->count() - 1, stroke_style_preset_summary(presets[i]), Qt::ToolTipRole);
    }
    combo->addItem(QObject::tr("Custom"), kStrokeComboCustomRow);
    combo->insertSeparator(combo->count());
    combo->addItem(tr("Manage Presets..."), kStrokeComboManageRow);
  }
  widen_combo_popup_to_items(combo);
  refresh_vector_stroke_dash_combo();
}

void MainWindow::build_options_bar(ActionBuildContext& ctx) {
  // The startup-defaults donor canvas resolved by create_actions() (see the
  // comment there); a local alias keeps the moved body identical.
  auto* canvas_defaults = ctx.canvas_defaults;
  shape_pixel_options_ = std::make_unique<ShapePixelOptions>();
  auto* toolbar = new QToolBar(tr("Tool Options"), this);
  toolbar->setObjectName(QStringLiteral("Options"));
  toolbar->setMovable(false);
  toolbar->setFloatable(false);
  toolbar->setAllowedAreas(Qt::TopToolBarArea);
  toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
  toolbar->setIconSize(QSize(18, 18));
  addToolBar(Qt::TopToolBarArea, toolbar);

  // Host the tool options in a wrapping flow layout so they fold onto a second
  // row when the window is too narrow, instead of being clipped off the edge.
  auto* options_content = new OptionsFlowContainer(toolbar);
  options_content->setObjectName(QStringLiteral("OptionsContent"));
  options_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  // 4 px between controls (was 5): every long row must fit one line at 1366 px (GitHub issue 91).
  auto* options_flow = new FlowLayout(options_content, 4, 4);
  // Side padding so the first control does not butt against the window edge.
  // 4 px above and below: one 26 px row fills the 34 px strip exactly, so it sits evenly,
  // and a wrapped bar has 4 px above, between and below its rows (GitHub issue 409).
  options_flow->setContentsMargins(6, 4, 0, 4);
  // Controls sit on their row's middle; rows keep their place from the top.
  options_flow->set_center_rows(true);
  options_content->setLayout(options_flow);
  toolbar->addWidget(options_content);
  options_flow_container_ = options_content;
  // A resize across the slider-collapse width re-runs the visibility pass.
  options_content->set_collapse_changed_callback([this] { refresh_options_bar(); });

  option_actions_.clear();
  transform_option_actions_.clear();
  warp_option_actions_.clear();
  transform_session_actions_.clear();
  // Separator lines sit halfway between the ink on either side (GitHub issue 181 follow-up).
  options_flow->set_ink_insets(options_bar_ink_insets);
  const auto make_option_separator = [options_content, options_flow]() -> QWidget* {
    auto* line = new OptionsBarSeparator(options_content);
    options_flow->addWidget(line);
    return line;
  };
  const auto add_option_separator = [this, make_option_separator](std::initializer_list<CanvasTool> tools) {
    register_option_action(make_option_separator(), tools);
  };
  const auto add_option_action = [this, options_content, options_flow](const QIcon& icon, const char* source,
                                                                       std::initializer_list<CanvasTool> tools) {
    auto* action = new QAction(icon, tr(source), this);
    bind_action_text(action, source);
    auto* button = new QToolButton(options_content);
    button->setDefaultAction(action);
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setIconSize(QSize(18, 18));
    button->setAutoRaise(true);
    // Tagged for the compact Options-bar button style (see the app stylesheet).
    // The default QToolButton min-height + padding makes it the tallest item in
    // the row, which grows the whole Options toolbar when a selection tool is
    // active. The icon keeps its full size; only the padding around it shrinks.
    button->setProperty("optionsBarButton", true);
    options_flow->addWidget(button);
    register_option_action(button, tools);
    return action;
  };
  const auto add_option_widget = [this, options_flow](QWidget* widget, std::initializer_list<CanvasTool> tools) {
    options_flow->addWidget(widget);
    register_option_action(widget, tools);
    return widget;
  };
  const auto add_transform_option_widget = [this, options_flow](QWidget* widget) {
    options_flow->addWidget(widget);
    transform_option_actions_.push_back(widget);
    return widget;
  };
  const auto add_option_label = [options_content, add_option_widget](const char* source,
                                                                     std::initializer_list<CanvasTool> tools) {
    auto* label = new QLabel(options_content);
    label->setProperty(kTranslationStripsTrailingColonProperty, true);  // issue 127
    bind_widget_text(label, source);
    label->setProperty("optionLabel", true);
    label->setAlignment(Qt::AlignVCenter);
    return add_option_widget(label, tools);
  };

  move_auto_select_check_ = new CheckGlyphBox(tr("Auto-Select"), toolbar);
  move_auto_select_check_->setObjectName(QStringLiteral("moveAutoSelectCheck"));
  bind_tooltip(move_auto_select_check_, QT_TR_NOOP("Select layers by clicking artwork or dragging a rectangle from empty space"));
  move_auto_select_check_->setChecked(canvas_defaults->auto_select_layer());
  add_option_widget(move_auto_select_check_, {CanvasTool::Move});
  connect(move_auto_select_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_auto_select_layer(checked);
    }
    // Remembered across runs (GitHub issue 73). Written here, by the user's
    // click, rather than by save_tool_settings: tests set the canvas flag
    // directly and must not leak it into later windows.
    app_settings().setValue(QStringLiteral("tools/moveAutoSelect"), checked);
  });
  // Photoshop's Auto-Select Layer/Group choice (GitHub issue 168). It also
  // decides what a Ctrl/Cmd+click picks with Auto-Select off, so it stays enabled.
  move_auto_select_target_combo_ = new QComboBox(toolbar);
  move_auto_select_target_combo_->setObjectName(QStringLiteral("moveAutoSelectTargetCombo"));
  move_auto_select_target_combo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  move_auto_select_target_combo_->setMinimumWidth(ui_text_length(72));
  move_auto_select_target_combo_->addItem(tr("Layer"), move_auto_select_target_token(MoveAutoSelectTarget::Layer));
  move_auto_select_target_combo_->addItem(tr("Group"), move_auto_select_target_token(MoveAutoSelectTarget::Group));
  move_auto_select_target_combo_->setCurrentIndex(
      canvas_defaults->auto_select_target() == MoveAutoSelectTarget::Group ? 1 : 0);
  bind_tooltip(move_auto_select_target_combo_,
               QT_TR_NOOP("What a click or a selection rectangle selects: the layer itself, or the outermost "
                          "group that holds it"));
  register_retranslation([this] {
    if (move_auto_select_target_combo_ == nullptr || move_auto_select_target_combo_->count() < 2) {
      return;
    }
    QSignalBlocker blocker(move_auto_select_target_combo_);
    move_auto_select_target_combo_->setItemText(0, tr("Layer"));
    move_auto_select_target_combo_->setItemText(1, tr("Group"));
  });
  add_option_widget(move_auto_select_target_combo_, {CanvasTool::Move});
  // Auto-Select and its target are one group, set apart from the transform types (GitHub
  // issue 350).
  add_option_separator({CanvasTool::Move});
  connect(move_auto_select_target_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || move_auto_select_target_combo_ == nullptr) {
      return;
    }
    const auto token = move_auto_select_target_combo_->itemData(index).toString();
    if (canvas_ != nullptr) {
      canvas_->set_auto_select_target(move_auto_select_target_from_token(token));
    }
    // Written by the user's choice, like tools/moveAutoSelect above.
    app_settings().setValue(QLatin1String(kMoveAutoSelectTargetSettingsKey), token);
  });
  // Transform types straight from the Move bar (GitHub issues 225 and 299): the
  // same entries as Edit > Free Transform and Edit > Transform, so any type is one
  // click away before a transform starts. During a session the bar swaps to the
  // transform row, which leads with the same group as checkable buttons.
  for (const auto& type : kTransformTypeButtons) {
    auto* button = new QToolButton(toolbar);
    button->setObjectName(QLatin1String(type.move_object_name));
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setIcon(simple_icon(QLatin1String(type.icon)));
    button->setIconSize(QSize(18, 18));
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setProperty("optionsBarButton", true);
    bind_tooltip(button, type.tooltip);
    add_option_widget(button, {CanvasTool::Move});
    connect(button, &QToolButton::clicked, this, [this, type] {
      if (type.warp) {
        warp_transform_active_layer();
      } else if (type.mode == TransformDistortMode::None) {
        transform_active_layer_dialog();
      } else {
        transform_active_layer_mode(type.mode);
      }
    });
  }
  // Align buttons MIRROR the Layer > Arrange > Align QActions (docs/alignment.md)
  // rather than wrapping them as default actions: refresh_options_bar hides
  // and re-enables a button's default action with the tool row, which would
  // override the menu commands' own enabled state whenever Move is not active.
  add_option_separator({CanvasTool::Move});
  const auto add_option_action_mirror = [this, options_content, options_flow](QAction* action,
                                                                             const QString& object_name,
                                                                             std::initializer_list<CanvasTool> tools) {
    auto* button = new QToolButton(options_content);
    button->setObjectName(object_name);
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setIconSize(QSize(18, 18));
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setProperty("optionsBarButton", true);
    // refresh_options_bar leaves the enabled state to the mirrored action.
    button->setProperty("optionsBarMirrorsAction", true);
    const auto sync = [button, action] {
      button->setIcon(action->icon());
      button->setToolTip(action->toolTip());
      button->setEnabled(action->isEnabled());
    };
    sync();
    connect(action, &QAction::changed, button, sync);
    connect(button, &QToolButton::clicked, action, [action] { action->trigger(); });
    options_flow->addWidget(button);
    register_option_action(button, tools);
    return button;
  };
  {
    const char* const align_button_names[] = {"moveAlignLeftButton", "moveAlignHCenterButton",
                                              "moveAlignRightButton", "moveAlignTopButton",
                                              "moveAlignVCenterButton", "moveAlignBottomButton"};
    for (std::size_t i = 0; i < layer_align_actions_.size(); ++i) {
      if (layer_align_actions_[i] != nullptr) {
        add_option_action_mirror(layer_align_actions_[i], QLatin1String(align_button_names[i]),
                                 {CanvasTool::Move});
      }
    }
  }
  // The six feature Distribute commands follow as buttons, like Photoshop's bar
  // (GitHub issue 172), vertical modes first in Photoshop's order (GitHub issue 405);
  // the two spacing modes stay in the gear menu below.
  add_option_separator({CanvasTool::Move});
  {
    struct DistributeButton {
      DistributeMode mode;
      const char* object_name;
    };
    const DistributeButton distribute_buttons[] = {
        {DistributeMode::Top, "moveDistributeTopButton"},
        {DistributeMode::VerticalCenter, "moveDistributeVCenterButton"},
        {DistributeMode::Bottom, "moveDistributeBottomButton"},
        {DistributeMode::Left, "moveDistributeLeftButton"},
        {DistributeMode::HorizontalCenter, "moveDistributeHCenterButton"},
        {DistributeMode::Right, "moveDistributeRightButton"},
    };
    for (const auto& button : distribute_buttons) {
      if (auto* action = layer_distribute_actions_[static_cast<std::size_t>(button.mode)]; action != nullptr) {
        add_option_action_mirror(action, QLatin1String(button.object_name), {CanvasTool::Move});
      }
    }
  }
  move_align_more_button_ = new QToolButton(toolbar);
  move_align_more_button_->setObjectName(QStringLiteral("moveAlignMoreButton"));
  make_options_menu_button(move_align_more_button_);
  bind_tooltip(move_align_more_button_, QT_TR_NOOP("Distribute spacing and choose what to align to"));
  {
    auto* more_menu = new QMenu(move_align_more_button_);
    more_menu->setObjectName(QStringLiteral("moveAlignMoreMenu"));
    for (const auto mode : {DistributeMode::HorizontalSpacing, DistributeMode::VerticalSpacing}) {
      if (auto* action = layer_distribute_actions_[static_cast<std::size_t>(mode)]; action != nullptr) {
        more_menu->addAction(action);
      }
    }
    more_menu->addSeparator();
    if (layer_align_to_selection_action_ != nullptr) {
      more_menu->addAction(layer_align_to_selection_action_);
    }
    if (layer_align_to_canvas_action_ != nullptr) {
      more_menu->addAction(layer_align_to_canvas_action_);
    }
    move_align_more_button_->setMenu(more_menu);
  }
  add_option_widget(move_align_more_button_, {CanvasTool::Move});

  // Transform session types (GitHub issue 299): tool modes lead the row (options
  // bar grouping rule 1), shown with both the free transform and the warp controls.
  // Each is a toggle: a click on the checked type (Warp included) goes back to plain
  // Free Transform. sync_transform_type_buttons checks the session's type.
  transform_type_buttons_.clear();
  for (const auto& type : kTransformTypeButtons) {
    auto* button = new QPushButton(toolbar);
    button->setObjectName(QLatin1String(type.session_object_name));
    button->setCheckable(true);
    button->setIcon(simple_icon(QLatin1String(type.icon)));
    bind_tooltip(button, type.tooltip);
    button->setFixedWidth(30);
    // Session buttons render their icons at 20px (the QPushButton default of 16px
    // reads tiny on the bar); optionsSessionButton relaxes the QSS side padding so
    // the larger icon is not clipped.
    button->setIconSize(QSize(20, 20));
    button->setProperty("optionsSessionButton", true);
    options_flow->addWidget(button);
    transform_session_actions_.push_back(button);
    if (type.warp) {
      transform_warp_mode_button_ = button;
      continue;
    }
    button->setProperty(kTransformTypeModeProperty, static_cast<int>(type.mode));
    transform_type_buttons_.push_back(button);
    connect(button, &QPushButton::clicked, this, [this, mode = type.mode] {
      // Like the Warp toggle, a click on the checked type goes back to Free Transform.
      const bool checked_type = canvas_ != nullptr && canvas_->free_transform_active() &&
                                canvas_->free_transform_distort_mode() == mode;
      transform_active_layer_mode(checked_type ? TransformDistortMode::None : mode);
      // Re-sync the checks (a refused switch leaves the type unchanged).
      sync_transform_type_buttons();
    });
  }
  transform_session_actions_.push_back(make_option_separator());
  {
    auto* pivot_label = new QLabel(QCoreApplication::translate(kMainWindowTranslationContext, "Pivot:"), toolbar);
    pivot_label->setObjectName(QStringLiteral("freeTransformPivotLabel"));
    pivot_label->setProperty("optionLabel", true);
    pivot_label->setProperty(kTranslationStripsTrailingColonProperty, true);
    pivot_label->setAlignment(Qt::AlignVCenter);
    bind_widget_text(pivot_label, QT_TR_NOOP("Pivot:"));
    add_transform_option_widget(pivot_label);
  }
  transform_reference_combo_ = new QComboBox(toolbar);
  transform_reference_combo_->setObjectName(QStringLiteral("freeTransformReferenceCombo"));
  bind_tooltip(transform_reference_combo_, QT_TR_NOOP("Reference point"));
  transform_reference_combo_->setMinimumWidth(ui_text_length(96));
  add_transform_option_widget(transform_reference_combo_);
  register_retranslation([this] {
    if (transform_reference_combo_ == nullptr) {
      return;
    }
    const auto current = transform_reference_combo_->currentData();
    QSignalBlocker blocker(transform_reference_combo_);
    transform_reference_combo_->clear();
    transform_reference_combo_->addItem(tr("Top Left"), static_cast<int>(CanvasAnchor::TopLeft));
    transform_reference_combo_->addItem(tr("Top"), static_cast<int>(CanvasAnchor::Top));
    transform_reference_combo_->addItem(tr("Top Right"), static_cast<int>(CanvasAnchor::TopRight));
    transform_reference_combo_->addItem(tr("Left"), static_cast<int>(CanvasAnchor::Left));
    transform_reference_combo_->addItem(tr("Center"), static_cast<int>(CanvasAnchor::Center));
    transform_reference_combo_->addItem(tr("Right"), static_cast<int>(CanvasAnchor::Right));
    transform_reference_combo_->addItem(tr("Bottom Left"), static_cast<int>(CanvasAnchor::BottomLeft));
    transform_reference_combo_->addItem(tr("Bottom"), static_cast<int>(CanvasAnchor::Bottom));
    transform_reference_combo_->addItem(tr("Bottom Right"), static_cast<int>(CanvasAnchor::BottomRight));
    const auto index = transform_reference_combo_->findData(current.isValid() ? current : QVariant(static_cast<int>(CanvasAnchor::Center)));
    transform_reference_combo_->setCurrentIndex(index >= 0 ? index : transform_reference_combo_->findData(static_cast<int>(CanvasAnchor::Center)));
  });
  connect(transform_reference_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (updating_transform_controls_ || canvas_ == nullptr || transform_reference_combo_ == nullptr || index < 0) {
      return;
    }
    canvas_->set_transform_reference_point(
        static_cast<CanvasAnchor>(transform_reference_combo_->itemData(index).toInt()));
    sync_transform_controls_from_canvas();
  });

  const auto make_transform_label = [toolbar, add_transform_option_widget](const char* source) {
    auto* label = new QLabel(QCoreApplication::translate(kMainWindowTranslationContext, source), toolbar);
    label->setProperty("optionLabel", true);
    label->setProperty(kTranslationStripsTrailingColonProperty, true);
    label->setAlignment(Qt::AlignVCenter);
    bind_widget_text(label, source);
    add_transform_option_widget(label);
    return label;
  };
  // Unit-entry fields (Photoshop behavior): the display stays in the native unit,
  // but "2 in", "50%" or "200 px" typed into any of them converts on entry. The
  // context providers supply the document PPI and what 100% means per field: X/Y
  // percent is relative to the document extent, W/H pixels are relative to the
  // session's original extent.
  const auto make_transform_spin = [toolbar, add_transform_option_widget](const QString& object_name,
                                                                          double minimum, double maximum,
                                                                          int decimals, SpinUnit native) {
    auto* spin = new UnitSpinBox(native, toolbar);
    spin->setObjectName(object_name);
    spin->setRange(minimum, maximum);
    spin->setDecimals(decimals);
    spin->setKeyboardTracking(false);
    spin->setMinimumWidth(ui_text_length(82));
    configure_dialog_spinbox(spin, 82);
    add_transform_option_widget(spin);
    return spin;
  };
  const auto document_ppi = [this]() -> double {
    return has_active_document() ? text_size_ppi(document()) : 300.0;
  };
  const auto document_axis_context = [this, document_ppi](bool horizontal) {
    return [this, document_ppi, horizontal]() -> UnitConversionContext {
      UnitConversionContext context;
      context.ppi = document_ppi();
      if (has_active_document()) {
        context.percent_reference_pixels =
            static_cast<double>(horizontal ? document().width() : document().height());
      }
      return context;
    };
  };
  const auto transform_extent_context = [this, document_ppi](bool horizontal) {
    return [this, document_ppi, horizontal]() -> UnitConversionContext {
      UnitConversionContext context;
      context.ppi = document_ppi();
      const auto state = canvas_ != nullptr ? canvas_->transform_controls_state()
                                            : std::optional<CanvasWidget::TransformControlsState>{};
      if (state.has_value()) {
        context.percent_reference_pixels = horizontal ? state->original_size.width() : state->original_size.height();
      }
      return context;
    };
  };

  // Separators group the row: pivot | position | size | angle | interpolation and the
  // warp toggle | apply and cancel (GitHub issue 181).
  const auto add_transform_separator = [this, make_option_separator] {
    transform_option_actions_.push_back(make_option_separator());
  };
  add_transform_separator();
  make_transform_label(QT_TR_NOOP("X:"));
  transform_x_spin_ = make_transform_spin(QStringLiteral("freeTransformXSpin"), -30000.0, 30000.0, 2,
                                          SpinUnit::Pixels);
  transform_x_spin_->set_context_provider(document_axis_context(true));
  register_ruler_unit_field(transform_x_spin_);  // starts in the ruler unit (Photoshop)
  bind_tooltip(transform_x_spin_, QT_TR_NOOP("Reference X position"));
  make_transform_label(QT_TR_NOOP("Y:"));
  transform_y_spin_ = make_transform_spin(QStringLiteral("freeTransformYSpin"), -30000.0, 30000.0, 2,
                                          SpinUnit::Pixels);
  transform_y_spin_->set_context_provider(document_axis_context(false));
  register_ruler_unit_field(transform_y_spin_);
  bind_tooltip(transform_y_spin_, QT_TR_NOOP("Reference Y position"));
  add_transform_separator();
  make_transform_label(QT_TR_NOOP("W:"));
  transform_scale_x_spin_ = make_transform_spin(QStringLiteral("freeTransformScaleXSpin"), -10000.0, 10000.0, 2,
                                                 SpinUnit::Percent);
  transform_scale_x_spin_->set_context_provider(transform_extent_context(true));
  transform_scale_x_spin_->set_display_unit_switchable(true);
  bind_tooltip(transform_scale_x_spin_, QT_TR_NOOP("Horizontal scale"));
  transform_link_scale_button_ = new QPushButton(toolbar);
  transform_link_scale_button_->setObjectName(QStringLiteral("freeTransformLinkScaleButton"));
  transform_link_scale_button_->setCheckable(true);
  transform_link_scale_button_->setChecked(true);
  transform_link_scale_button_->setIcon(simple_icon(QStringLiteral("link"), QColor(220, 226, 235)));
  bind_tooltip(transform_link_scale_button_, QT_TR_NOOP("Link horizontal and vertical scale"));
  transform_link_scale_button_->setFixedWidth(28);
  add_transform_option_widget(transform_link_scale_button_);
  make_transform_label(QT_TR_NOOP("H:"));
  transform_scale_y_spin_ = make_transform_spin(QStringLiteral("freeTransformScaleYSpin"), -10000.0, 10000.0, 2,
                                                 SpinUnit::Percent);
  transform_scale_y_spin_->set_context_provider(transform_extent_context(false));
  transform_scale_y_spin_->set_display_unit_switchable(true);
  // The linked W/H pair reads as one control, so a unit switch on either side
  // carries the other along (X and Y stay independent, like Photoshop).
  connect(transform_scale_x_spin_, &UnitSpinBox::display_unit_changed, transform_scale_y_spin_,
          &UnitSpinBox::set_display_unit);
  connect(transform_scale_y_spin_, &UnitSpinBox::display_unit_changed, transform_scale_x_spin_,
          &UnitSpinBox::set_display_unit);
  bind_tooltip(transform_scale_y_spin_, QT_TR_NOOP("Vertical scale"));
  add_transform_separator();
  make_transform_label(QT_TR_NOOP("Angle:"));
  transform_rotation_spin_ = make_transform_spin(QStringLiteral("freeTransformRotationSpin"), -3600.0, 3600.0, 2,
                                                 SpinUnit::Degrees);
  bind_tooltip(transform_rotation_spin_, QT_TR_NOOP("Rotation angle"));
  register_retranslation([this] {
    for (auto* spin : {transform_x_spin_, transform_y_spin_, transform_scale_x_spin_, transform_scale_y_spin_,
                       transform_rotation_spin_}) {
      if (spin != nullptr) {
        spin->refresh_suffix();
      }
    }
  });
  add_transform_separator();
  transform_interpolation_combo_ = new QComboBox(toolbar);
  transform_interpolation_combo_->setObjectName(QStringLiteral("freeTransformInterpolationCombo"));
  bind_tooltip(transform_interpolation_combo_, QT_TR_NOOP("Interpolation"));
  transform_interpolation_combo_->setMinimumWidth(ui_text_length(132));
  add_transform_option_widget(transform_interpolation_combo_);
  register_retranslation([this] {
    if (transform_interpolation_combo_ == nullptr) {
      return;
    }
    const auto current = transform_interpolation_combo_->currentData();
    QSignalBlocker blocker(transform_interpolation_combo_);
    transform_interpolation_combo_->clear();
    transform_interpolation_combo_->addItem(tr("Nearest Neighbor"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::NearestNeighbor));
    transform_interpolation_combo_->addItem(tr("Bilinear"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::Bilinear));
    transform_interpolation_combo_->addItem(tr("Bicubic"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::Bicubic));
    // Photoshop's Free Transform set, in its order; the kernels are Image Size's.
    transform_interpolation_combo_->addItem(tr("Bicubic Smoother"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::BicubicSmoother));
    transform_interpolation_combo_->addItem(tr("Bicubic Sharper"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::BicubicSharper));
    transform_interpolation_combo_->addItem(tr("Bicubic Automatic"),
                                            static_cast<int>(CanvasWidget::TransformInterpolation::Automatic));
    const auto fallback = static_cast<int>(CanvasWidget::TransformInterpolation::Bicubic);
    const auto index = transform_interpolation_combo_->findData(current.isValid() ? current : QVariant(fallback));
    transform_interpolation_combo_->setCurrentIndex(index >= 0 ? index : transform_interpolation_combo_->findData(fallback));
  });
  const auto apply_transform_from_spin = [this] { apply_transform_controls_from_ui(); };
  connect(transform_x_spin_, &QDoubleSpinBox::valueChanged, this, apply_transform_from_spin);
  connect(transform_y_spin_, &QDoubleSpinBox::valueChanged, this, apply_transform_from_spin);
  connect(transform_scale_x_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    if (!updating_transform_controls_ && transform_link_scale_button_ != nullptr && transform_link_scale_button_->isChecked() &&
        transform_scale_y_spin_ != nullptr) {
      QSignalBlocker blocker(transform_scale_y_spin_);
      transform_scale_y_spin_->setValue(value);
    }
    apply_transform_controls_from_ui();
  });
  connect(transform_scale_y_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    if (!updating_transform_controls_ && transform_link_scale_button_ != nullptr && transform_link_scale_button_->isChecked() &&
        transform_scale_x_spin_ != nullptr) {
      QSignalBlocker blocker(transform_scale_x_spin_);
      transform_scale_x_spin_->setValue(value);
    }
    apply_transform_controls_from_ui();
  });
  connect(transform_link_scale_button_, &QPushButton::toggled, this, [this](bool checked) {
    if (checked && transform_scale_x_spin_ != nullptr && transform_scale_y_spin_ != nullptr) {
      QSignalBlocker blocker(transform_scale_y_spin_);
      transform_scale_y_spin_->setValue(transform_scale_x_spin_->value());
      apply_transform_controls_from_ui();
    }
  });
  connect(transform_rotation_spin_, &QDoubleSpinBox::valueChanged, this, apply_transform_from_spin);
  connect(transform_interpolation_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (updating_transform_controls_ || canvas_ == nullptr || transform_interpolation_combo_ == nullptr || index < 0) {
      return;
    }
    canvas_->set_transform_interpolation(
        static_cast<CanvasWidget::TransformInterpolation>(transform_interpolation_combo_->itemData(index).toInt()));
  });
  // Warp Transform options: visible only while the warp cage is active.
  const auto add_warp_option_widget = [this, options_flow](QWidget* widget) {
    options_flow->addWidget(widget);
    warp_option_actions_.push_back(widget);
    return widget;
  };
  {
    auto* label = new QLabel(QObject::tr("Warp:"), toolbar);
    label->setProperty("optionLabel", true);
    label->setProperty(kTranslationStripsTrailingColonProperty, true);
    label->setAlignment(Qt::AlignVCenter);
    bind_widget_text(label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Warp:"));
    add_warp_option_widget(label);
  }
  warp_style_combo_ = new QComboBox(toolbar);
  warp_style_combo_->setObjectName(QStringLiteral("warpStyleCombo"));
  bind_tooltip(warp_style_combo_, QT_TR_NOOP("Warp style"));
  warp_style_combo_->setMinimumWidth(ui_text_length(110));
  add_warp_option_widget(warp_style_combo_);
  register_retranslation([this] {
    if (warp_style_combo_ == nullptr) {
      return;
    }
    const auto current = warp_style_combo_->currentData();
    QSignalBlocker blocker(warp_style_combo_);
    warp_style_combo_->clear();
    warp_style_combo_->addItem(tr("Custom"), QStringLiteral("warpCustom"));
    warp_style_combo_->addItem(tr("Arc"), QStringLiteral("warpArc"));
    warp_style_combo_->addItem(tr("Arc Lower"), QStringLiteral("warpArcLower"));
    warp_style_combo_->addItem(tr("Arc Upper"), QStringLiteral("warpArcUpper"));
    warp_style_combo_->addItem(tr("Arch"), QStringLiteral("warpArch"));
    warp_style_combo_->addItem(tr("Bulge"), QStringLiteral("warpBulge"));
    warp_style_combo_->addItem(tr("Shell Lower"), QStringLiteral("warpShellLower"));
    warp_style_combo_->addItem(tr("Shell Upper"), QStringLiteral("warpShellUpper"));
    warp_style_combo_->addItem(tr("Flag"), QStringLiteral("warpFlag"));
    warp_style_combo_->addItem(tr("Wave"), QStringLiteral("warpWave"));
    warp_style_combo_->addItem(tr("Fish"), QStringLiteral("warpFish"));
    warp_style_combo_->addItem(tr("Rise"), QStringLiteral("warpRise"));
    warp_style_combo_->addItem(tr("Fisheye"), QStringLiteral("warpFisheye"));
    warp_style_combo_->addItem(tr("Inflate"), QStringLiteral("warpInflate"));
    warp_style_combo_->addItem(tr("Squeeze"), QStringLiteral("warpSqueeze"));
    warp_style_combo_->addItem(tr("Twist"), QStringLiteral("warpTwist"));
    // Patchy's own style, last in the list (GitHub issue 719).
    warp_style_combo_->addItem(tr("Cylinder"), QString::fromLatin1(kCylinderWrapWarpStyle.data(),
                                                                 static_cast<qsizetype>(kCylinderWrapWarpStyle.size())));
    const auto index = warp_style_combo_->findData(current.isValid() ? current : QVariant(QStringLiteral("warpCustom")));
    warp_style_combo_->setCurrentIndex(std::max(0, index));
  });
  {
    auto* label = new QLabel(QObject::tr("Bend:"), toolbar);
    label->setProperty("optionLabel", true);
    label->setProperty(kTranslationStripsTrailingColonProperty, true);
    label->setAlignment(Qt::AlignVCenter);
    bind_widget_text(label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Bend:"));
    add_warp_option_widget(label);
  }
  warp_bend_spin_ = new QDoubleSpinBox(toolbar);
  warp_bend_spin_->setObjectName(QStringLiteral("warpBendSpin"));
  warp_bend_spin_->setRange(-100.0, 100.0);
  warp_bend_spin_->setDecimals(0);
  warp_bend_spin_->setKeyboardTracking(false);
  warp_bend_spin_->setSuffix(percent_suffix());
  warp_bend_spin_->setValue(50.0);
  bind_tooltip(warp_bend_spin_, QT_TR_NOOP("Warp bend"));
  configure_dialog_spinbox(warp_bend_spin_, 74);
  add_warp_option_widget(warp_bend_spin_);
  // A slider beside Bend for every style (GitHub issue 719 follow-up): it only sets the
  // field's value. While it is held the canvas renders the newest bend once per painted
  // frame (begin/end_warp_style_drag) and the whole drag is one session step; the app-wide
  // slider filter coalesces its moves (docs/interactive-previews-drag-coalescing.md).
  warp_bend_slider_ = new QSlider(Qt::Horizontal, toolbar);
  warp_bend_slider_->setObjectName(QStringLiteral("warpBendSlider"));
  warp_bend_slider_->setRange(-100, 100);
  warp_bend_slider_->setValue(50);
  warp_bend_slider_->setFixedWidth(110);
  bind_tooltip(warp_bend_slider_, QT_TR_NOOP("Warp bend: drag to watch the layer change"));
  add_warp_option_widget(warp_bend_slider_);
  const auto apply_warp_style_from_ui = [this] {
    if (updating_transform_controls_ || canvas_ == nullptr || warp_style_combo_ == nullptr ||
        warp_bend_spin_ == nullptr) {
      return;
    }
    canvas_->apply_warp_style_preset(warp_style_combo_->currentData().toString(), warp_bend_spin_->value());
  };
  connect(warp_style_combo_, &QComboBox::currentIndexChanged, this,
          [apply_warp_style_from_ui](int index) {
            if (index >= 0) {
              apply_warp_style_from_ui();
            }
          });
  connect(warp_bend_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    if (warp_bend_slider_ != nullptr) {
      const QSignalBlocker blocker(warp_bend_slider_);
      warp_bend_slider_->setValue(qRound(value));
    }
  });
  connect(warp_bend_spin_, &QDoubleSpinBox::valueChanged, this,
          [apply_warp_style_from_ui](double) { apply_warp_style_from_ui(); });
  connect(warp_bend_slider_, &QSlider::valueChanged, this, [this](int value) {
    if (warp_bend_spin_ != nullptr) {
      warp_bend_spin_->setValue(value);  // the field applies the bend
    }
  });
  connect(warp_bend_slider_, &QSlider::sliderPressed, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->begin_warp_style_drag();
    }
  });
  connect(warp_bend_slider_, &QSlider::sliderReleased, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->end_warp_style_drag();
    }
  });

  // Shared session trio, laid out after both control sets so it closes the row in
  // either mode (Photoshop's options-bar order: mode toggle, then cancel/commit).
  // Apply/cancel dispatch on whichever session is active.
  const auto add_session_option_widget = [this, options_flow](QWidget* widget) {
    options_flow->addWidget(widget);
    transform_session_actions_.push_back(widget);
    return widget;
  };
  transform_session_actions_.push_back(make_option_separator());
  // Apply/Cancel are the same pair on the Transform, Crop and Type bars: the
  // authored apply and cancel SVGs take their green and red from icon_success and
  // icon_danger at paint time. Cancel's round stop sign is its own glyph, not the
  // square "clear" one, which is also Layer > Fill > Clear Layer / Selection (GitHub issue 182).
  transform_apply_button_ = new QPushButton(toolbar);
  transform_apply_button_->setObjectName(QStringLiteral("freeTransformApplyButton"));
  transform_apply_button_->setIcon(simple_icon(QStringLiteral("ok")));
  bind_tooltip(transform_apply_button_, QT_TR_NOOP("Apply transform"));
  transform_apply_button_->setFixedWidth(30);
  transform_apply_button_->setIconSize(QSize(20, 20));
  transform_apply_button_->setProperty("optionsSessionButton", true);
  add_session_option_widget(transform_apply_button_);
  transform_cancel_button_ = new QPushButton(toolbar);
  transform_cancel_button_->setObjectName(QStringLiteral("freeTransformCancelButton"));
  transform_cancel_button_->setIcon(simple_icon(QStringLiteral("cancel")));
  bind_tooltip(transform_cancel_button_, QT_TR_NOOP("Cancel transform"));
  transform_cancel_button_->setFixedWidth(30);
  transform_cancel_button_->setIconSize(QSize(20, 20));
  transform_cancel_button_->setProperty("optionsSessionButton", true);
  add_session_option_widget(transform_cancel_button_);
  connect(transform_warp_mode_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ == nullptr) {
      return;
    }
    if (canvas_->warp_transform_active()) {
      canvas_->switch_warp_to_free_transform();
    } else if (canvas_->free_transform_active()) {
      canvas_->begin_warp_transform();  // refusal reasons land in the status bar
    }
    // Re-sync the checked state (a refused switch leaves the mode unchanged).
    refresh_options_bar();
    sync_transform_type_buttons();
  });
  connect(transform_apply_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ == nullptr) {
      return;
    }
    if (canvas_->warp_transform_active()) {
      canvas_->finish_warp_transform();
    } else {
      canvas_->finish_free_transform();
    }
  });
  connect(transform_cancel_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ == nullptr) {
      return;
    }
    if (canvas_->warp_transform_active()) {
      canvas_->cancel_warp_transform();
    } else {
      canvas_->cancel_free_transform();
    }
  });

  auto* selection_new = add_option_action(
      simple_icon(QStringLiteral("N")), QT_TR_NOOP("New Selection"),
      {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
       CanvasTool::MagneticLasso, CanvasTool::MagicWand, CanvasTool::QuickSelect, CanvasTool::PatchTool,
       CanvasTool::ContentAwareMove, CanvasTool::ObjectSelect});
  selection_new->setObjectName(QStringLiteral("selectionNewModeAction"));
  auto* selection_add = add_option_action(
      simple_icon(QStringLiteral("+")), QT_TR_NOOP("Add to Selection"),
      {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
       CanvasTool::MagneticLasso, CanvasTool::MagicWand, CanvasTool::QuickSelect, CanvasTool::PatchTool,
       CanvasTool::ContentAwareMove, CanvasTool::ObjectSelect, CanvasTool::SelectionBrush});
  selection_add->setObjectName(QStringLiteral("selectionAddModeAction"));
  auto* selection_subtract = add_option_action(
      simple_icon(QStringLiteral("-")), QT_TR_NOOP("Subtract from Selection"),
      {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
       CanvasTool::MagneticLasso, CanvasTool::MagicWand, CanvasTool::QuickSelect, CanvasTool::PatchTool,
       CanvasTool::ContentAwareMove, CanvasTool::ObjectSelect, CanvasTool::SelectionBrush});
  selection_subtract->setObjectName(QStringLiteral("selectionSubtractModeAction"));
  auto* selection_intersect = add_option_action(simple_icon(QStringLiteral("Ix")), QT_TR_NOOP("Intersect Selection"),
                                                {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso,
                                                 CanvasTool::PolygonLasso, CanvasTool::MagneticLasso,
                                                 CanvasTool::MagicWand, CanvasTool::PatchTool,
                                                 CanvasTool::ContentAwareMove});
  selection_intersect->setObjectName(QStringLiteral("selectionIntersectModeAction"));
  selection_new_mode_action_ = selection_new;
  selection_add_mode_action_ = selection_add;
  selection_subtract_mode_action_ = selection_subtract;
  selection_intersect_mode_action_ = selection_intersect;
  auto* selection_mode_group = new QActionGroup(this);
  selection_mode_group->setExclusive(true);
  const auto configure_selection_mode_action = [selection_mode_group](QAction* action) {
    action->setCheckable(true);
    selection_mode_group->addAction(action);
  };
  configure_selection_mode_action(selection_new);
  configure_selection_mode_action(selection_add);
  configure_selection_mode_action(selection_subtract);
  configure_selection_mode_action(selection_intersect);
  selection_new->setChecked(true);
  const auto set_selection_mode = [this](CanvasWidget::SelectionMode mode) {
    // Each selection tool keeps its own combine mode; store it for the active
    // tool (so new documents inherit it) and apply it to the live canvas.
    if (const auto index = CanvasWidget::selection_tool_index(current_tool_); index >= 0) {
      selection_modes_[static_cast<std::size_t>(index)] = mode;
    }
    if (canvas_ != nullptr) {
      canvas_->set_selection_mode(mode);
    }
    refresh_options_bar();
  };
  connect(selection_new, &QAction::triggered, this,
          [set_selection_mode] { set_selection_mode(CanvasWidget::SelectionMode::Replace); });
  connect(selection_add, &QAction::triggered, this,
          [set_selection_mode] { set_selection_mode(CanvasWidget::SelectionMode::Add); });
  connect(selection_subtract, &QAction::triggered, this,
          [set_selection_mode] { set_selection_mode(CanvasWidget::SelectionMode::Subtract); });
  connect(selection_intersect, &QAction::triggered, this,
          [set_selection_mode] { set_selection_mode(CanvasWidget::SelectionMode::Intersect); });
  add_option_separator({CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
                        CanvasTool::MagneticLasso, CanvasTool::MagicWand, CanvasTool::QuickSelect,
                        CanvasTool::ObjectSelect, CanvasTool::PatchTool, CanvasTool::ContentAwareMove,
                        CanvasTool::SelectionBrush});

  // Content-Aware Move (docs/content-aware-move.md): Move fills the spot the region
  // left, Extend keeps it. Session-only like the Patch tool's Mode: every start is Move.
  // The tool's own controls (Mode, Destination, Object Selection) are built here, ahead of
  // the shared Feather and Anti-alias, so they come first on its bar (GitHub issue 599
  // follow-up 3); the other selection tools never show them.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::ContentAwareMove});
  content_aware_move_mode_combo_ = new QComboBox(toolbar);
  content_aware_move_mode_combo_->setObjectName(QStringLiteral("contentAwareMoveModeCombo"));
  content_aware_move_mode_combo_->addItem(tr("Move"), static_cast<int>(CanvasWidget::ContentAwareMoveMode::Move));
  content_aware_move_mode_combo_->addItem(tr("Extend"),
                                          static_cast<int>(CanvasWidget::ContentAwareMoveMode::Extend));
  content_aware_move_mode_combo_->setCurrentIndex(std::max(
      0, content_aware_move_mode_combo_->findData(static_cast<int>(canvas_defaults->content_aware_move_mode()))));
  content_aware_move_mode_combo_->setFixedWidth(ui_text_length(104));
  bind_tooltip(content_aware_move_mode_combo_,
               QT_TR_NOOP("Move fills the spot the selection leaves; Extend keeps the original and adds a copy"));
  {
    QPointer<QComboBox> mode_combo(content_aware_move_mode_combo_);
    register_retranslation([mode_combo] {
      if (mode_combo == nullptr || mode_combo->count() < 2) {
        return;
      }
      QSignalBlocker blocker(mode_combo);
      mode_combo->setItemText(0, QObject::tr("Move"));
      mode_combo->setItemText(1, QObject::tr("Extend"));
    });
  }
  add_option_widget(content_aware_move_mode_combo_, {CanvasTool::ContentAwareMove});
  connect(content_aware_move_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || content_aware_move_mode_combo_ == nullptr || canvas_ == nullptr) {
      return;
    }
    canvas_->set_content_aware_move_mode(
        static_cast<CanvasWidget::ContentAwareMoveMode>(content_aware_move_mode_combo_->itemData(index).toInt()));
  });

  // Destination (GitHub issue 599 follow-up): the active layer, or a new layer above it
  // holding the filled spot and the moved object. Stored (tools/contentAwareMoveDestination).
  add_option_label(QT_TR_NOOP("Destination:"), {CanvasTool::ContentAwareMove});
  content_aware_move_destination_combo_ = new QComboBox(toolbar);
  content_aware_move_destination_combo_->setObjectName(QStringLiteral("contentAwareMoveDestinationCombo"));
  content_aware_move_destination_combo_->addItem(
      tr("Current Layer"), static_cast<int>(CanvasWidget::ContentAwareMoveDestination::CurrentLayer));
  content_aware_move_destination_combo_->addItem(
      tr("New Layer"), static_cast<int>(CanvasWidget::ContentAwareMoveDestination::NewLayer));
  content_aware_move_destination_combo_->setCurrentIndex(
      std::max(0, content_aware_move_destination_combo_->findData(
                      static_cast<int>(canvas_defaults->content_aware_move_destination()))));
  content_aware_move_destination_combo_->setFixedWidth(ui_text_length(120));
  bind_tooltip(content_aware_move_destination_combo_,
               QT_TR_NOOP("Current Layer edits the active layer; New Layer leaves it untouched and puts the "
                          "filled spot and the moved object on a new layer above it"));
  {
    QPointer<QComboBox> destination_combo(content_aware_move_destination_combo_);
    register_retranslation([destination_combo] {
      if (destination_combo == nullptr || destination_combo->count() < 2) {
        return;
      }
      QSignalBlocker blocker(destination_combo);
      destination_combo->setItemText(0, QObject::tr("Current Layer"));
      destination_combo->setItemText(1, QObject::tr("New Layer"));
    });
  }
  add_option_widget(content_aware_move_destination_combo_, {CanvasTool::ContentAwareMove});
  connect(content_aware_move_destination_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || content_aware_move_destination_combo_ == nullptr || canvas_ == nullptr) {
      return;
    }
    canvas_->set_content_aware_move_destination(static_cast<CanvasWidget::ContentAwareMoveDestination>(
        content_aware_move_destination_combo_->itemData(index).toInt()));
    save_tool_settings();
  });

  // Object Selection (GitHub issue 599 follow-up): a New outline becomes the object inside it
  // on release, grown a little and feathered. Stored (tools/contentAwareMoveObjectSelection);
  // left out of builds without the Object Selection model.
  configure_automatic_selection_models();
  if (patchy::ai::segmentation_available()) {
    content_aware_move_object_selection_check_ = new CheckGlyphBox(tr("Object Selection"), toolbar);
    content_aware_move_object_selection_check_->setObjectName(QStringLiteral("contentAwareMoveObjectSelectionCheck"));
    content_aware_move_object_selection_check_->setChecked(canvas_defaults->content_aware_move_object_selection());
    bind_tooltip(content_aware_move_object_selection_check_,
                 QT_TR_NOOP("When you finish drawing a new outline, select the object inside it, grow that a few "
                            "pixels and apply the Feather, before you drag"));
    add_option_widget(content_aware_move_object_selection_check_, {CanvasTool::ContentAwareMove});
    connect(content_aware_move_object_selection_check_, &QCheckBox::toggled, this, [this](bool checked) {
      if (canvas_ != nullptr) {
        canvas_->set_content_aware_move_object_selection(checked);
        save_tool_settings();
      }
    });
  }
  add_option_separator({CanvasTool::ContentAwareMove});

  // The Magic Wand's Sample (GitHub issue 435): the seed color averages this square
  // around the click. The sizes are the Pick tool's, but the setting is the wand's own
  // (tools/wandSampleSize, Point Sample by default): changing one never changes the other.
  add_option_label(QT_TR_NOOP("Sample:"), {CanvasTool::MagicWand});
  wand_sample_size_combo_ = new QComboBox(toolbar);
  wand_sample_size_combo_->setObjectName(QStringLiteral("wandSampleSizeCombo"));
  fill_sample_size_combo(wand_sample_size_combo_, canvas_defaults->wand_sample_size());
  bind_tooltip(wand_sample_size_combo_,
               QT_TR_NOOP("Compare against the average color of a square around the click instead of one pixel"));
  add_option_widget(wand_sample_size_combo_, {CanvasTool::MagicWand});
  connect(wand_sample_size_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || wand_sample_size_combo_ == nullptr) {
      return;
    }
    if (canvas_ != nullptr) {
      canvas_->set_wand_sample_size(wand_sample_size_combo_->itemData(index).toInt());
      save_tool_settings();
    }
  });
  add_option_separator({CanvasTool::MagicWand});

  // Quick Select leads with its brush Size, set apart from Feather (GitHub issue 291).
  add_option_label(QT_TR_NOOP("Size:"), {CanvasTool::QuickSelect});
  auto* quick_select_size = new QSpinBox(toolbar);
  quick_select_size->setObjectName(QStringLiteral("quickSelectSizeSpin"));
  quick_select_size->setRange(1, 512);
  quick_select_size->setValue(canvas_defaults->quick_select_size());
  configure_toolbar_spinbox(quick_select_size, 46);
  add_option_widget(quick_select_size, {CanvasTool::QuickSelect});
  auto* quick_select_size_slider = new QSlider(Qt::Horizontal, toolbar);
  quick_select_size_slider->setObjectName(QStringLiteral("quickSelectSizeSlider"));
  quick_select_size_slider->setProperty(kOptionsBarCollapsibleProperty, true);
  bind_curved_slider(*quick_select_size_slider, *quick_select_size);
  quick_select_size_slider->setFixedWidth(150);
  bind_tooltip(quick_select_size_slider, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Quick Select brush size: press [ or ]"));
  add_option_widget(quick_select_size_slider, {CanvasTool::QuickSelect});
  connect(quick_select_size, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_quick_select_size(value);
      canvas_->refresh_tool_cursor();
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_separator({CanvasTool::QuickSelect});

  // The Selection Brush (GitHub issue 801; docs/selection-brush.md): its own Size and Hardness,
  // then the tint a stroke shows while it is painted. All four are stored
  // (tools/selectionBrush*).
  add_option_label(QT_TR_NOOP("Size:"), {CanvasTool::SelectionBrush});
  auto* selection_brush_size = new QSpinBox(toolbar);
  selection_brush_size->setObjectName(QStringLiteral("selectionBrushSizeSpin"));
  selection_brush_size->setRange(patchy::kMinSelectionBrushSize, patchy::kMaxSelectionBrushSize);
  selection_brush_size->setValue(canvas_defaults->selection_brush_size());
  configure_toolbar_spinbox(selection_brush_size, 52);
  add_option_widget(selection_brush_size, {CanvasTool::SelectionBrush});
  auto* selection_brush_size_slider = new QSlider(Qt::Horizontal, toolbar);
  selection_brush_size_slider->setObjectName(QStringLiteral("selectionBrushSizeSlider"));
  selection_brush_size_slider->setProperty(kOptionsBarCollapsibleProperty, true);
  bind_curved_slider(*selection_brush_size_slider, *selection_brush_size);
  selection_brush_size_slider->setFixedWidth(150);
  bind_tooltip(selection_brush_size_slider,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Selection Brush size: press [ or ]"));
  add_option_widget(selection_brush_size_slider, {CanvasTool::SelectionBrush});
  connect(selection_brush_size, &QSpinBox::valueChanged, this, [this](int value) {
    current_selection_brush_size_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_selection_brush_size(value);
      canvas_->refresh_tool_cursor();
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_label(QT_TR_NOOP("Hardness:"), {CanvasTool::SelectionBrush});
  auto* selection_brush_hardness = new QSpinBox(toolbar);
  selection_brush_hardness->setObjectName(QStringLiteral("selectionBrushHardnessSpin"));
  selection_brush_hardness->setRange(0, 100);
  selection_brush_hardness->setSuffix(percent_suffix());
  selection_brush_hardness->setValue(canvas_defaults->selection_brush_hardness());
  bind_tooltip(selection_brush_hardness,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "100% paints a hard edge; lower values fade the edge, so it is partly selected"));
  configure_toolbar_spinbox(selection_brush_hardness, 60);
  add_option_widget(selection_brush_hardness, {CanvasTool::SelectionBrush});
  connect(selection_brush_hardness, &QSpinBox::valueChanged, this, [this](int value) {
    current_selection_brush_hardness_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_selection_brush_hardness(value);
      canvas_->refresh_tool_cursor();
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_label(QT_TR_NOOP("Opacity:"), {CanvasTool::SelectionBrush});
  auto* selection_brush_opacity = new QSpinBox(toolbar);
  selection_brush_opacity->setObjectName(QStringLiteral("selectionBrushOpacitySpin"));
  selection_brush_opacity->setRange(0, 100);
  selection_brush_opacity->setSuffix(percent_suffix());
  selection_brush_opacity->setValue(canvas_defaults->selection_brush_opacity());
  configure_toolbar_spinbox(selection_brush_opacity, 60);
  bind_tooltip(selection_brush_opacity, QT_TR_NOOP("Selection strength of each stroke"));
  add_option_widget(selection_brush_opacity, {CanvasTool::SelectionBrush});
  connect(selection_brush_opacity, &QSpinBox::valueChanged, this, [this](int value) {
    current_selection_brush_opacity_ = value;
    if (canvas_) {
      canvas_->set_selection_brush_opacity(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_separator({CanvasTool::SelectionBrush});
  add_option_label(QT_TR_NOOP("Overlay:"), {CanvasTool::SelectionBrush});
  selection_brush_overlay_color_button_ = new QPushButton(toolbar);
  selection_brush_overlay_color_button_->setObjectName(QStringLiteral("selectionBrushOverlayColorButton"));
  selection_brush_overlay_color_button_->setFixedSize(36, 20);
  set_themed_style(*selection_brush_overlay_color_button_, color_button_style(current_selection_brush_overlay_color_));
  bind_tooltip(selection_brush_overlay_color_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Color shown over the selection"));
  add_option_widget(selection_brush_overlay_color_button_, {CanvasTool::SelectionBrush});
  connect(selection_brush_overlay_color_button_, &QPushButton::clicked, this,
          [this] { choose_selection_brush_overlay_color(); });
  selection_brush_overlay_opacity_spin_ = new QSpinBox(toolbar);
  selection_brush_overlay_opacity_spin_->setObjectName(QStringLiteral("selectionBrushOverlayOpacitySpin"));
  selection_brush_overlay_opacity_spin_->setRange(0, 100);
  selection_brush_overlay_opacity_spin_->setSuffix(percent_suffix());
  selection_brush_overlay_opacity_spin_->setValue(current_selection_brush_overlay_opacity_);
  bind_tooltip(selection_brush_overlay_opacity_spin_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Opacity of that color"));
  configure_toolbar_spinbox(selection_brush_overlay_opacity_spin_, 60);
  add_option_widget(selection_brush_overlay_opacity_spin_, {CanvasTool::SelectionBrush});
  connect(selection_brush_overlay_opacity_spin_, &QSpinBox::valueChanged, this, [this](int percent) {
    apply_selection_brush_overlay(current_selection_brush_overlay_color_, percent);
    schedule_save_tool_settings();
  });

  // A plain label and field like every other option. Feather used to share one
  // nested group widget, whose height clipped the field's bottom edge on some
  // desktops (GitHub issue 160).
  // Content-Aware Move shows them for its own outline (GitHub issue 599 follow-up): the
  // feathered coverage is what softens the moved object's edge where it lands.
  add_option_label(QT_TR_NOOP("Feather:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso,
                                            CanvasTool::PolygonLasso, CanvasTool::MagneticLasso, CanvasTool::MagicWand,
                                            CanvasTool::QuickSelect, CanvasTool::ObjectSelect,
                                            CanvasTool::ContentAwareMove})
      ->setObjectName(QStringLiteral("selectionFeatherLabel"));
  auto* feather = new UnitIntSpinBox(SpinUnit::Pixels, options_content);
  feather->setObjectName(QStringLiteral("selectionFeatherSpin"));
  feather->set_context_provider(document_unit_context_provider(true));  // "2 mm" converts at the document PPI
  feather->setRange(0, kMaxSelectionFeatherRadius);
  feather->setValue(current_selection_feather_radius_);
  feather->setProperty(kToolbarSpinboxSliderCurvedProperty, true);
  configure_toolbar_spinbox(feather, 64);
  add_option_widget(feather, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso,
                              CanvasTool::PolygonLasso, CanvasTool::MagneticLasso, CanvasTool::MagicWand,
                              CanvasTool::QuickSelect, CanvasTool::ObjectSelect, CanvasTool::ContentAwareMove});
  // Quick Select has no Anti-alias, so its checkboxes stand apart from Feather (GitHub
  // issue 291); everywhere else Anti-alias stays beside Feather.
  add_option_separator({CanvasTool::QuickSelect});
  auto* anti_alias = new CheckGlyphBox(tr("Anti-alias"), toolbar);
  bind_widget_text(anti_alias, QT_TR_NOOP("Anti-alias"));
  anti_alias->setObjectName(QStringLiteral("selectionAntiAliasCheck"));
  anti_alias->setChecked(current_selection_antialias_);
  add_option_widget(anti_alias,
                    {CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
                     CanvasTool::MagneticLasso, CanvasTool::MagicWand, CanvasTool::ObjectSelect,
                     CanvasTool::ContentAwareMove});
  // Feather and Anti-alias are one group. The Lassos and the Magic Wand get their separator
  // after the marquee fields below, which they do not show. Object Selection runs Feather,
  // Anti-alias and Sample All Layers together up to Model (GitHub issue 292).
  add_option_separator({CanvasTool::Marquee, CanvasTool::EllipticalMarquee});
  const auto apply_selection_edge_settings = [this, feather, anti_alias] {
    current_selection_feather_radius_ = feather->value();
    current_selection_antialias_ = anti_alias->isChecked();
    // Each selection tool keeps its own Feather and Anti-alias.
    if (const auto index = CanvasWidget::selection_tool_index(current_tool_); index >= 0) {
      selection_feather_by_tool_[static_cast<std::size_t>(index)] = current_selection_feather_radius_;
      selection_antialias_by_tool_[static_cast<std::size_t>(index)] = current_selection_antialias_;
    }
    if (canvas_ != nullptr) {
      canvas_->set_selection_feather_radius(current_selection_feather_radius_);
      canvas_->set_selection_antialias(current_selection_antialias_);
    }
    refresh_document_info();
  };
  connect(feather, &QSpinBox::valueChanged, this, [this, apply_selection_edge_settings](int) {
    apply_selection_edge_settings();
    schedule_save_tool_settings();
  });
  connect(anti_alias, &QCheckBox::toggled, this, [this, apply_selection_edge_settings](bool) {
    apply_selection_edge_settings();
    save_tool_settings();
  });
  add_option_label(QT_TR_NOOP("Radius:"), {CanvasTool::Marquee});
  auto* marquee_corner_radius = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  marquee_corner_radius->setObjectName(QStringLiteral("selectionCornerRadiusSpin"));
  marquee_corner_radius->set_context_provider(document_unit_context_provider(true));
  marquee_corner_radius->setRange(0, 512);
  marquee_corner_radius->setValue(current_marquee_corner_radius_);
  bind_tooltip(marquee_corner_radius, QT_TR_NOOP("Rounded-corner radius for the rectangular marquee (0 = sharp corners)"));
  configure_toolbar_spinbox(marquee_corner_radius, 64);
  add_option_widget(marquee_corner_radius, {CanvasTool::Marquee});
  connect(marquee_corner_radius, &QSpinBox::valueChanged, this, [this](int value) {
    current_marquee_corner_radius_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_marquee_corner_radius(value);
    }
  });
  add_option_label(QT_TR_NOOP("Style:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee});
  auto* style_combo = new QComboBox(toolbar);
  style_combo->setObjectName(QStringLiteral("selectionStyleCombo"));
  style_combo->addItems({tr("Normal"), tr("Fixed Ratio"), tr("Fixed Size")});
  style_combo->setCurrentText(tr("Normal"));
  style_combo->setFixedWidth(ui_text_length(92));
  QPointer<QComboBox> selection_style_combo(style_combo);
  register_retranslation([selection_style_combo] {
    if (selection_style_combo == nullptr || selection_style_combo->count() < 3) {
      return;
    }
    QSignalBlocker blocker(selection_style_combo);
    selection_style_combo->setItemText(0, QObject::tr("Normal"));
    selection_style_combo->setItemText(1, QObject::tr("Fixed Ratio"));
    selection_style_combo->setItemText(2, QObject::tr("Fixed Size"));
  });
  add_option_widget(style_combo, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee});
  add_option_separator({CanvasTool::Marquee, CanvasTool::EllipticalMarquee});
  // Fixed Ratio has its own unitless pair (1 : 1 by default, as Photoshop); Fixed Size
  // shows the pixel fields (GitHub issue 201) and Normal neither (GitHub issue 602).
  // marquee_option_widget_visible picks the set.
  marquee_ratio_option_widgets_.push_back(
      add_option_label(QT_TR_NOOP("Width:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  auto* ratio_width = new TrimmedDoubleSpinBox(toolbar);
  ratio_width->setObjectName(QStringLiteral("selectionRatioWidthSpin"));
  ratio_width->setRange(0.01, 1000.0);
  ratio_width->setDecimals(2);
  ratio_width->setValue(current_marquee_ratio_w_);
  bind_tooltip(ratio_width, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Width part of the selection's aspect ratio"));
  configure_toolbar_spinbox(ratio_width, 56);
  marquee_ratio_option_widgets_.push_back(
      add_option_widget(ratio_width, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  // Width and Height trade places with one click (GitHub issue 286), here, on the Crop and
  // Perspective Crop bars and on the Artboard bar: two opposed arrows in the icon ink. The
  // button wears the bar's push-button frame (the optionsBarFramedButton QSS rule; GitHub
  // issue 697), so it reads as a button and matches the framed link button beside it.
  // Each pair has its own button.
  const auto make_swap_dimensions_button = [toolbar](const char* object_name) {
    auto* button = new QToolButton(toolbar);
    button->setObjectName(QLatin1String(object_name));
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setIcon(simple_icon(QStringLiteral("swap-dimensions")));
    button->setIconSize(QSize(18, 18));
    button->setAutoRaise(false);  // a tool button made on a toolbar starts raised (frameless)
    button->setFocusPolicy(Qt::NoFocus);
    button->setProperty("optionsBarFramedButton", true);
    bind_tooltip(button, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Swap width and height (portrait or landscape)"));
    // Even space on both sides (GitHub issue 286): the Height label after the button drops
    // its text padding (label_after_swap_button), so the frame sits as far from the Width
    // field's edge as from the label's text, like the shape bar's keep-proportions toggle.
    return button;
  };
  const auto label_after_swap_button = [](QWidget* label) {
    label->setStyleSheet(QStringLiteral("QLabel { padding-left: 0; }"));
    return label;
  };
  auto* ratio_swap = make_swap_dimensions_button("selectionRatioSwapButton");
  marquee_ratio_option_widgets_.push_back(
      add_option_widget(ratio_swap, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  marquee_ratio_option_widgets_.push_back(label_after_swap_button(
      add_option_label(QT_TR_NOOP("Height:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee})));
  auto* ratio_height = new TrimmedDoubleSpinBox(toolbar);
  ratio_height->setObjectName(QStringLiteral("selectionRatioHeightSpin"));
  ratio_height->setRange(0.01, 1000.0);
  ratio_height->setDecimals(2);
  ratio_height->setValue(current_marquee_ratio_h_);
  bind_tooltip(ratio_height, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Height part of the selection's aspect ratio"));
  configure_toolbar_spinbox(ratio_height, 56);
  marquee_ratio_option_widgets_.push_back(
      add_option_widget(ratio_height, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  marquee_size_option_widgets_.push_back(
      add_option_label(QT_TR_NOOP("Width:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  auto* fixed_width = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  fixed_width->set_context_provider(document_axis_context(true));
  fixed_width->setObjectName(QStringLiteral("selectionFixedWidthSpin"));
  fixed_width->setRange(1, 30000);
  fixed_width->setValue(has_active_document() ? document().width() : 1024);
  configure_toolbar_spinbox(fixed_width, 78);
  marquee_size_option_widgets_.push_back(
      add_option_widget(fixed_width, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  auto* size_swap = make_swap_dimensions_button("selectionFixedSizeSwapButton");
  marquee_size_option_widgets_.push_back(
      add_option_widget(size_swap, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  marquee_size_option_widgets_.push_back(label_after_swap_button(
      add_option_label(QT_TR_NOOP("Height:"), {CanvasTool::Marquee, CanvasTool::EllipticalMarquee})));
  auto* fixed_height = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  fixed_height->set_context_provider(document_axis_context(false));
  fixed_height->setObjectName(QStringLiteral("selectionFixedHeightSpin"));
  fixed_height->setRange(1, 30000);
  fixed_height->setValue(has_active_document() ? document().height() : 768);
  configure_toolbar_spinbox(fixed_height, 78);
  marquee_size_option_widgets_.push_back(
      add_option_widget(fixed_height, {CanvasTool::Marquee, CanvasTool::EllipticalMarquee}));
  const auto apply_marquee_settings = [this, style_combo, fixed_width, fixed_height, ratio_width, ratio_height] {
    // Normal ignores the size fields: they hide (GitHub issue 602), and greying them
    // also closes a value popup left open on one.
    fixed_width->setEnabled(style_combo->currentIndex() != 0);
    fixed_height->setEnabled(style_combo->currentIndex() != 0);
    switch (style_combo->currentIndex()) {
      case 1:
        current_marquee_style_ = CanvasWidget::MarqueeStyle::FixedRatio;
        break;
      case 2:
        current_marquee_style_ = CanvasWidget::MarqueeStyle::FixedSize;
        break;
      default:
        current_marquee_style_ = CanvasWidget::MarqueeStyle::Normal;
        break;
    }
    current_marquee_width_ = fixed_width->value();
    current_marquee_height_ = fixed_height->value();
    current_marquee_ratio_w_ = ratio_width->value();
    current_marquee_ratio_h_ = ratio_height->value();
    if (canvas_ != nullptr) {
      canvas_->set_marquee_style(current_marquee_style_);
      const auto fixed = marquee_fixed_size_for_canvas();
      canvas_->set_marquee_fixed_size(fixed.width(), fixed.height());
    }
  };
  connect(style_combo, &QComboBox::currentIndexChanged, this, [this, apply_marquee_settings](int) {
    apply_marquee_settings();
    refresh_options_bar();
  });
  connect(ratio_width, &QDoubleSpinBox::valueChanged, this, [apply_marquee_settings](double) {
    apply_marquee_settings();
  });
  connect(ratio_height, &QDoubleSpinBox::valueChanged, this, [apply_marquee_settings](double) {
    apply_marquee_settings();
  });
  connect(fixed_width, &QSpinBox::valueChanged, this, [apply_marquee_settings](int) {
    apply_marquee_settings();
  });
  connect(fixed_height, &QSpinBox::valueChanged, this, [apply_marquee_settings](int) {
    apply_marquee_settings();
  });
  connect(ratio_swap, &QToolButton::clicked, this, [ratio_width, ratio_height] {
    const double width = ratio_width->value();
    ratio_width->setValue(ratio_height->value());
    ratio_height->setValue(width);
  });
  connect(size_swap, &QToolButton::clicked, this, [fixed_width, fixed_height] {
    const int width = fixed_width->value();
    fixed_width->setValue(fixed_height->value());
    fixed_height->setValue(width);
  });
  apply_marquee_settings();
  add_option_separator({CanvasTool::Marquee, CanvasTool::EllipticalMarquee, CanvasTool::Lasso, CanvasTool::PolygonLasso,
                        CanvasTool::MagneticLasso, CanvasTool::MagicWand});

  // Crop (GitHub issue 696): one Preset list picks what the fields mean and fills them. Its
  // free modes are Ratio (the unitless W : H pair, constraining the box) and Size (unit
  // Width / Height fields that mirror the box and resize it about its center); the ratio
  // presets, the pixel sizes taken from the New Document templates and the user's saved
  // presets switch to the mode they belong to. The rows come from ui/crop_presets.hpp.
  add_option_label(QT_TR_NOOP("Preset:"), {CanvasTool::Crop});
  crop_preset_combo_ = new ElidingComboBox(toolbar);
  crop_preset_combo_->setObjectName(QStringLiteral("cropPresetCombo"));
  // A fixed width: a saved preset's name never changes the bar's row (the popup widens to
  // the entries; the closed box elides a longer one).
  crop_preset_combo_->setFixedWidth(ui_text_length(128));
  bind_tooltip(crop_preset_combo_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "Crop presets: Ratio and Size show their fields; a ratio or a pixel size fills "
                                 "them. A size sets the crop box to that many pixels and does not resample"));
  register_retranslation([this] { rebuild_crop_preset_combo(); });
  add_option_widget(crop_preset_combo_, {CanvasTool::Crop});
  rebuild_crop_preset_combo();
  // The whole list at once (about twenty rows with the separators), scrolling only once the
  // saved presets outgrow it; open_options_bar_lists_below leaves a combo set up here alone.
  use_scrolling_list_popup(*crop_preset_combo_, 28);
  fit_combo_popup_to_entries(*crop_preset_combo_);
  add_option_separator({CanvasTool::Crop});
  crop_ratio_w_spin_ = new TrimmedDoubleSpinBox(toolbar);
  crop_ratio_w_spin_->setObjectName(QStringLiteral("cropRatioWidthSpin"));
  crop_ratio_w_spin_->setRange(0.0, 10000.0);
  crop_ratio_w_spin_->setDecimals(2);
  crop_ratio_w_spin_->setValue(0.0);
  bind_tooltip(crop_ratio_w_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Aspect ratio width (0 = unconstrained)"));
  configure_toolbar_spinbox(crop_ratio_w_spin_, 64);
  crop_ratio_option_widgets_.push_back(add_option_widget(crop_ratio_w_spin_, {CanvasTool::Crop}));
  // The swap button stands where the ":" was (GitHub issue 697): 16 : 9 becomes 9 : 16.
  crop_ratio_swap_button_ = make_swap_dimensions_button("cropRatioSwapButton");
  crop_ratio_option_widgets_.push_back(add_option_widget(crop_ratio_swap_button_, {CanvasTool::Crop}));
  crop_ratio_h_spin_ = new TrimmedDoubleSpinBox(toolbar);
  crop_ratio_h_spin_->setObjectName(QStringLiteral("cropRatioHeightSpin"));
  crop_ratio_h_spin_->setRange(0.0, 10000.0);
  crop_ratio_h_spin_->setDecimals(2);
  crop_ratio_h_spin_->setValue(0.0);
  bind_tooltip(crop_ratio_h_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Aspect ratio height (0 = unconstrained)"));
  configure_toolbar_spinbox(crop_ratio_h_spin_, 64);
  crop_ratio_option_widgets_.push_back(add_option_widget(crop_ratio_h_spin_, {CanvasTool::Crop}));
  crop_ratio_clear_button_ = new QPushButton(tr("Clear"), toolbar);
  crop_ratio_clear_button_->setObjectName(QStringLiteral("cropRatioClearButton"));
  bind_widget_text(crop_ratio_clear_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear"));
  bind_tooltip(crop_ratio_clear_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear the aspect ratio constraint"));
  crop_ratio_option_widgets_.push_back(add_option_widget(crop_ratio_clear_button_, {CanvasTool::Crop}));
  // Size fields are pixel-native with unit-token conversion at the document
  // PPI, like the marquee's Fixed Size pair; the box is the source of truth
  // (sync_tool_option_controls_from_canvas mirrors it after every change). Width, the swap
  // button, Height, then the link button (GitHub issue 697).
  crop_size_option_widgets_.push_back(add_option_label(QT_TR_NOOP("Width:"), {CanvasTool::Crop}));
  crop_width_spin_ = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  crop_width_spin_->set_context_provider(document_axis_context(true));
  crop_width_spin_->setObjectName(QStringLiteral("cropWidthSpin"));
  crop_width_spin_->setRange(1, 30000);
  crop_width_spin_->setKeyboardTracking(false);
  bind_tooltip(crop_width_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Width of the crop box"));
  configure_toolbar_spinbox(crop_width_spin_, 78);
  crop_size_option_widgets_.push_back(add_option_widget(crop_width_spin_, {CanvasTool::Crop}));
  crop_size_swap_button_ = make_swap_dimensions_button("cropSizeSwapButton");
  crop_size_option_widgets_.push_back(add_option_widget(crop_size_swap_button_, {CanvasTool::Crop}));
  crop_size_option_widgets_.push_back(
      label_after_swap_button(add_option_label(QT_TR_NOOP("Height:"), {CanvasTool::Crop})));
  crop_height_spin_ = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  crop_height_spin_->set_context_provider(document_axis_context(false));
  crop_height_spin_->setObjectName(QStringLiteral("cropHeightSpin"));
  crop_height_spin_->setRange(1, 30000);
  crop_height_spin_->setKeyboardTracking(false);
  bind_tooltip(crop_height_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Height of the crop box"));
  configure_toolbar_spinbox(crop_height_spin_, 78);
  crop_size_option_widgets_.push_back(add_option_widget(crop_height_spin_, {CanvasTool::Crop}));
  crop_link_size_button_ = new QPushButton(toolbar);
  crop_link_size_button_->setObjectName(QStringLiteral("cropLinkSizeButton"));
  crop_link_size_button_->setCheckable(true);
  crop_link_size_button_->setChecked(false);
  crop_link_size_button_->setIcon(simple_icon(QStringLiteral("link"), QColor(220, 226, 235)));
  bind_tooltip(crop_link_size_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Keep the crop box's width and height in proportion"));
  crop_link_size_button_->setFixedWidth(28);
  crop_size_option_widgets_.push_back(add_option_widget(crop_link_size_button_, {CanvasTool::Crop}));
  // Composition overlay (GitHub issue 325): the guides inside the box. The Crop
  // options menu below turns the Triangle and Golden Spiral and chooses whether
  // the guides show all the time or only while the box is dragged. No label (the
  // entries name themselves, "No Overlay" first) and a fixed width keep the Crop
  // bar on one row at the 1180 px test width. Items follow
  // CanvasWidget::CropOverlay; the data is the persisted tools/cropOverlay token.
  static constexpr std::array<std::pair<const char*, const char*>, 7> kCropOverlayItems = {{
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "No Overlay"), "none"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Rule of Thirds"), "thirds"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Grid"), "grid"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Diagonal"), "diagonal"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Triangle"), "triangle"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Golden Ratio"), "goldenRatio"},
      {QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Golden Spiral"), "goldenSpiral"},
  }};
  add_option_separator({CanvasTool::Crop});
  crop_overlay_combo_ = new QComboBox(toolbar);
  crop_overlay_combo_->setObjectName(QStringLiteral("cropOverlayCombo"));
  for (const auto& [source, token] : kCropOverlayItems) {
    crop_overlay_combo_->addItem(tr(source), QString::fromLatin1(token));
  }
  crop_overlay_combo_->setCurrentIndex(current_crop_overlay_);
  crop_overlay_combo_->setFixedWidth(ui_text_length(112));
  QPointer<QComboBox> crop_overlay_combo(crop_overlay_combo_);
  register_retranslation([crop_overlay_combo] {
    if (crop_overlay_combo == nullptr || crop_overlay_combo->count() != static_cast<int>(kCropOverlayItems.size())) {
      return;
    }
    QSignalBlocker blocker(crop_overlay_combo);
    for (int i = 0; i < crop_overlay_combo->count(); ++i) {
      crop_overlay_combo->setItemText(
          i, QCoreApplication::translate("patchy::ui::MainWindow", kCropOverlayItems[static_cast<std::size_t>(i)].first));
    }
  });
  // The tooltip names the O key while it applies (refresh_crop_key_hints, GitHub issue 698).
  register_retranslation([this] { refresh_crop_key_hints(); });
  // Straighten (GitHub issue 702, docs/crop-tool-straighten.md): a momentary toggle that
  // leads the Overlay group. On, the next drag on the canvas draws a line and its release
  // turns the pending box so the line is level or upright; the canvas turns it off again
  // (crop_straighten_armed, mirrored in refresh_options_bar). Nothing is persisted. A framed
  // push button with its name beside the icon, like the Ruler's Straighten buttons: an icon
  // alone read as part of the overlay list (issue 702 follow-up). Checked, it takes the
  // bar's checked colors while a line is armed.
  crop_straighten_button_ = new QPushButton(tr("Straighten"), toolbar);
  crop_straighten_button_->setObjectName(QStringLiteral("cropStraightenButton"));
  bind_widget_text(crop_straighten_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Straighten"));
  crop_straighten_button_->setIcon(simple_icon(QStringLiteral("crop-straighten")));
  crop_straighten_button_->setIconSize(QSize(16, 16));
  crop_straighten_button_->setCheckable(true);
  bind_tooltip(crop_straighten_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "Straighten: drag along something that should be level or upright, and the "
                                 "crop box turns to match (or hold Ctrl and drag)"));
  add_option_widget(crop_straighten_button_, {CanvasTool::Crop});
  connect(crop_straighten_button_, &QPushButton::toggled, this, [this](bool on) {
    if (canvas_ == nullptr) {
      return;
    }
    canvas_->set_crop_straighten_armed(on);
    if (on && canvas_->crop_straighten_armed()) {
      statusBar()->showMessage(tr("Drag along something that should be level or upright"));
    }
    refresh_options_bar();
  });
  add_option_widget(crop_overlay_combo_, {CanvasTool::Crop});
  connect(crop_overlay_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0) {
      return;
    }
    current_crop_overlay_ = index;
    apply_crop_guide_options();
    schedule_save_tool_settings();
  });
  // Crop options (GitHub issues 325 and 326): the overlay's turn and when it
  // shows, then how the area outside the box draws. Its
  // own group after the checkboxes (options-bar rule 1: advanced options), on a
  // gear menu button (make_options_menu_button).
  crop_options_button_ = new QToolButton(toolbar);
  crop_options_button_->setObjectName(QStringLiteral("cropOptionsButton"));
  make_options_menu_button(crop_options_button_);
  bind_tooltip(crop_options_button_, QT_TR_NOOP("Crop options: overlay, cropped area and crop shield"));
  {
    auto* crop_menu = new QMenu(crop_options_button_);
    crop_menu->setObjectName(QStringLiteral("cropOptionsMenu"));
    // The keys shown beside Next Overlay, Turn Overlay and Show Cropped Area are the crop
    // keys (GitHub issue 698), set when the menu opens so they follow the hotkeys.
    connect(crop_menu, &QMenu::aboutToShow, this, [this] { refresh_crop_key_hints(true); });
    // Steps through the six overlays (No Overlay is not a stop; from it the step lands on
    // Rule of Thirds).
    crop_overlay_next_action_ = crop_menu->addAction(tr("Next Overlay"));
    crop_overlay_next_action_->setObjectName(QStringLiteral("cropOverlayNextAction"));
    bind_action_text(crop_overlay_next_action_, QT_TR_NOOP("Next Overlay"));
    connect(crop_overlay_next_action_, &QAction::triggered, this, [this] {
      const int count = crop_overlay_combo_ != nullptr ? crop_overlay_combo_->count() : 0;
      if (count < 2) {
        return;
      }
      current_crop_overlay_ = current_crop_overlay_ >= count - 1 ? 1 : std::max(1, current_crop_overlay_ + 1);
      apply_crop_guide_options();
      schedule_save_tool_settings();
    });
    // Steps the orientation 0-3: the Triangle mirrors, the Golden Spiral visits
    // each corner. Enabled for those two only.
    crop_overlay_turn_action_ = crop_menu->addAction(tr("Turn Overlay"));
    crop_overlay_turn_action_->setObjectName(QStringLiteral("cropOverlayTurnAction"));
    bind_action_text(crop_overlay_turn_action_, QT_TR_NOOP("Turn Overlay"));
    connect(crop_overlay_turn_action_, &QAction::triggered, this, [this] {
      current_crop_overlay_orientation_ = (current_crop_overlay_orientation_ + 1) % 4;
      apply_crop_guide_options();
      schedule_save_tool_settings();
    });
    crop_menu->addSeparator();
    auto* show_group = new QActionGroup(crop_menu);
    show_group->setExclusive(true);
    const auto add_show_choice = [this, crop_menu, show_group](const char* source, const char* object_name,
                                                                  bool while_dragging) {
      auto* action = crop_menu->addAction(tr(source));
      action->setObjectName(QLatin1String(object_name));
      bind_action_text(action, source);
      action->setCheckable(true);
      action->setChecked(current_crop_overlay_while_dragging_ == while_dragging);
      show_group->addAction(action);
      connect(action, &QAction::triggered, this, [this, while_dragging] {
        current_crop_overlay_while_dragging_ = while_dragging;
        apply_crop_guide_options();
        schedule_save_tool_settings();
      });
      return action;
    };
    crop_overlay_show_always_action_ =
        add_show_choice(QT_TR_NOOP("Always Show Overlay"), "cropOverlayShowAlwaysAction", false);
    crop_overlay_show_while_dragging_action_ =
        add_show_choice(QT_TR_NOOP("Show Overlay Only While Dragging"), "cropOverlayShowWhileDraggingAction", true);
    crop_menu->addSeparator();
    crop_show_cropped_area_action_ = crop_menu->addAction(tr("Show Cropped Area"));
    crop_show_cropped_area_action_->setObjectName(QStringLiteral("cropShowCroppedAreaAction"));
    bind_action_text(crop_show_cropped_area_action_, QT_TR_NOOP("Show Cropped Area"));
    crop_show_cropped_area_action_->setCheckable(true);
    connect(crop_show_cropped_area_action_, &QAction::toggled, this, [this](bool on) {
      auto options = current_crop_overlay_options_;
      options.show_cropped_area = on;
      apply_crop_overlay_options(options);
    });
    crop_menu->addSeparator();
    crop_shield_action_ = crop_menu->addAction(tr("Enable Crop Shield"));
    crop_shield_action_->setObjectName(QStringLiteral("cropShieldAction"));
    bind_action_text(crop_shield_action_, QT_TR_NOOP("Enable Crop Shield"));
    crop_shield_action_->setCheckable(true);
    connect(crop_shield_action_, &QAction::toggled, this, [this](bool on) {
      auto options = current_crop_overlay_options_;
      options.shield_enabled = on;
      apply_crop_overlay_options(options);
    });
    // The shield's color and opacity share one row under the toggle.
    auto* shield_row = new QWidget(crop_menu);
    shield_row->setObjectName(QStringLiteral("cropShieldRow"));
    auto* shield_layout = new QHBoxLayout(shield_row);
    shield_layout->setContentsMargins(24, 2, 10, 4);
    shield_layout->setSpacing(6);
    auto* color_label = new QLabel(tr("Color:"), shield_row);
    bind_widget_text(color_label, QT_TR_NOOP("Color:"));
    shield_layout->addWidget(color_label);
    crop_shield_color_button_ = new QPushButton(shield_row);
    crop_shield_color_button_->setObjectName(QStringLiteral("cropShieldColorButton"));
    crop_shield_color_button_->setFixedSize(36, 20);
    bind_tooltip(crop_shield_color_button_, QT_TR_NOOP("Color of the crop shield"));
    shield_layout->addWidget(crop_shield_color_button_);
    shield_layout->addSpacing(8);
    auto* opacity_label = new QLabel(tr("Opacity:"), shield_row);
    bind_widget_text(opacity_label, QT_TR_NOOP("Opacity:"));
    shield_layout->addWidget(opacity_label);
    crop_shield_opacity_spin_ = new QSpinBox(shield_row);
    crop_shield_opacity_spin_->setObjectName(QStringLiteral("cropShieldOpacitySpin"));
    crop_shield_opacity_spin_->setRange(0, 100);
    crop_shield_opacity_spin_->setSuffix(percent_suffix());
    bind_tooltip(crop_shield_opacity_spin_, QT_TR_NOOP("Opacity of the crop shield"));
    configure_dialog_spinbox(crop_shield_opacity_spin_, 64);
    shield_layout->addWidget(crop_shield_opacity_spin_);
    auto* shield_action = new QWidgetAction(crop_menu);
    shield_action->setDefaultWidget(shield_row);
    crop_menu->addAction(shield_action);
    connect(crop_shield_opacity_spin_, &QSpinBox::valueChanged, this, [this](int percent) {
      auto options = current_crop_overlay_options_;
      options.shield_opacity_percent = percent;
      apply_crop_overlay_options(options);
    });
    // The picker is a dialog: close the popup first so it does not hold the input grab.
    connect(crop_shield_color_button_, &QPushButton::clicked, this, [this, crop_menu] {
      crop_menu->close();
      QTimer::singleShot(0, this, [this] { choose_crop_shield_color(); });
    });
    // Move Image Under Crop Box (GitHub issue 699): the box keeps its place on screen and
    // the view pans and turns behind it. Off by default; the limits it keeps are in
    // docs/legal-constraints.md ("Crop interaction"). Last in the menu.
    crop_menu->addSeparator();
    crop_move_image_action_ = crop_menu->addAction(tr("Move Image Under Crop Box"));
    crop_move_image_action_->setObjectName(QStringLiteral("cropMoveImageAction"));
    bind_action_text(crop_move_image_action_, QT_TR_NOOP("Move Image Under Crop Box"));
    crop_move_image_action_->setCheckable(true);
    connect(crop_move_image_action_, &QAction::toggled, this, [this](bool on) {
      auto options = current_crop_overlay_options_;
      options.move_image = on;
      apply_crop_overlay_options(options);
      statusBar()->showMessage(on ? tr("Crop: the image moves under the crop box")
                                  : tr("Crop: the crop box moves over the image"));
    });
    // The command (Search Commands, Keyboard Shortcuts) is its own action: the menu
    // entry's text carries the built-in P key while that applies.
    auto* crop_move_image_command = new QAction(tr("Move Image Under Crop Box"), this);
    crop_move_image_command->setObjectName(QStringLiteral("cropMoveImageCommand"));
    bind_action_text(crop_move_image_command, QT_TR_NOOP("Move Image Under Crop Box"));
    register_hotkey(crop_move_image_command, "crop.move_image_under_box");
    addAction(crop_move_image_command);
    connect(crop_move_image_command, &QAction::triggered, this, [this] {
      if (crop_move_image_action_ != nullptr) {
        crop_move_image_action_->toggle();
      }
    });
    crop_options_button_->setMenu(crop_menu);
  }
  sync_crop_overlay_controls();
  apply_crop_guide_options();
  // Canvas Size's two layer options, as Photoshop's "Delete Cropped Pixels"
  // (on by default there too) plus Patchy's own off-canvas layer delete.
  crop_delete_pixels_check_ = new CheckGlyphBox(tr("Delete Cropped Pixels"), toolbar);
  crop_delete_pixels_check_->setObjectName(QStringLiteral("cropDeletePixelsCheck"));
  crop_delete_pixels_check_->setChecked(current_crop_delete_pixels_);
  bind_tooltip(crop_delete_pixels_check_,
               QT_TR_NOOP("Crop every layer to the new canvas; off, layers keep their pixels beyond it"));
  add_option_separator({CanvasTool::Crop});
  add_option_widget(crop_delete_pixels_check_, {CanvasTool::Crop});
  connect(crop_delete_pixels_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_crop_delete_pixels_ = checked;
    save_tool_settings();
  });
  crop_delete_layers_check_ = new CheckGlyphBox(tr("Delete Off-Canvas Layers"), toolbar);
  crop_delete_layers_check_->setObjectName(QStringLiteral("cropDeleteLayersCheck"));
  crop_delete_layers_check_->setChecked(current_crop_delete_layers_);
  bind_tooltip(crop_delete_layers_check_,
               QT_TR_NOOP("Delete layers that end up fully outside the crop box"));
  add_option_widget(crop_delete_layers_check_, {CanvasTool::Crop});
  connect(crop_delete_layers_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_crop_delete_layers_ = checked;
    save_tool_settings();
  });
  add_option_separator({CanvasTool::Crop});
  add_option_widget(crop_options_button_, {CanvasTool::Crop});
  crop_apply_button_ = new QPushButton(toolbar);
  crop_apply_button_->setObjectName(QStringLiteral("cropApplyButton"));
  crop_apply_button_->setIcon(simple_icon(QStringLiteral("ok")));
  bind_tooltip(crop_apply_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Apply crop (Enter)"));
  crop_apply_button_->setFixedWidth(30);
  crop_apply_button_->setIconSize(QSize(20, 20));
  crop_apply_button_->setProperty("optionsSessionButton", true);
  add_option_separator({CanvasTool::Crop});
  add_option_widget(crop_apply_button_, {CanvasTool::Crop});
  crop_cancel_button_ = new QPushButton(toolbar);
  crop_cancel_button_->setObjectName(QStringLiteral("cropCancelButton"));
  crop_cancel_button_->setIcon(simple_icon(QStringLiteral("cancel")));
  bind_tooltip(crop_cancel_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Reset the crop box to the canvas (Esc)"));
  crop_cancel_button_->setFixedWidth(30);
  crop_cancel_button_->setIconSize(QSize(20, 20));
  crop_cancel_button_->setProperty("optionsSessionButton", true);
  add_option_widget(crop_cancel_button_, {CanvasTool::Crop});

  // Perspective Crop (GitHub issue 328, docs/crop-tool-perspective.md): the result's size and
  // resolution. A blank W or H takes the quad's mean edge lengths, a blank Resolution
  // keeps the document's; Front Image fills all three from the active document and
  // Clear empties them, as in Photoshop. The fields are pixel native with typed unit
  // tokens converting at the document PPI, like the Crop tool's Size fields.
  add_option_label(QT_TR_NOOP("W:"), {CanvasTool::PerspectiveCrop});
  perspective_crop_width_spin_ = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  perspective_crop_width_spin_->set_context_provider(document_axis_context(true));
  perspective_crop_width_spin_->setObjectName(QStringLiteral("perspectiveCropWidthSpin"));
  perspective_crop_width_spin_->setRange(0, 300000);
  perspective_crop_width_spin_->setSpecialValueText(QStringLiteral(" "));  // 0 = from the corners
  perspective_crop_width_spin_->setKeyboardTracking(false);
  bind_tooltip(perspective_crop_width_spin_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Width of the result; blank uses the spacing of the corners"));
  configure_toolbar_spinbox(perspective_crop_width_spin_, 78);
  add_option_widget(perspective_crop_width_spin_, {CanvasTool::PerspectiveCrop});
  auto* perspective_swap = make_swap_dimensions_button("perspectiveCropSwapButton");
  add_option_widget(perspective_swap, {CanvasTool::PerspectiveCrop});
  label_after_swap_button(add_option_label(QT_TR_NOOP("H:"), {CanvasTool::PerspectiveCrop}));
  perspective_crop_height_spin_ = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  perspective_crop_height_spin_->set_context_provider(document_axis_context(false));
  perspective_crop_height_spin_->setObjectName(QStringLiteral("perspectiveCropHeightSpin"));
  perspective_crop_height_spin_->setRange(0, 300000);
  perspective_crop_height_spin_->setSpecialValueText(QStringLiteral(" "));
  perspective_crop_height_spin_->setKeyboardTracking(false);
  bind_tooltip(perspective_crop_height_spin_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Height of the result; blank uses the spacing of the corners"));
  configure_toolbar_spinbox(perspective_crop_height_spin_, 78);
  add_option_widget(perspective_crop_height_spin_, {CanvasTool::PerspectiveCrop});
  // Resolution is its own group after the W/H pair (GitHub issue 328 follow-up).
  add_option_separator({CanvasTool::PerspectiveCrop});
  add_option_label(QT_TR_NOOP("Resolution:"), {CanvasTool::PerspectiveCrop});
  auto* perspective_resolution = new TrimmedDoubleSpinBox(toolbar);
  perspective_crop_resolution_spin_ = perspective_resolution;
  perspective_resolution->setObjectName(QStringLiteral("perspectiveCropResolutionSpin"));
  perspective_resolution->setRange(0.0, 9999.0);
  perspective_resolution->setDecimals(2);
  perspective_resolution->setSpecialValueText(QStringLiteral(" "));  // 0 = keep the document's
  perspective_resolution->setKeyboardTracking(false);
  bind_tooltip(perspective_resolution, QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                                         "Resolution of the result in pixels per inch; blank keeps the "
                                                         "document's"));
  configure_toolbar_spinbox(perspective_resolution, 64);
  add_option_widget(perspective_resolution, {CanvasTool::PerspectiveCrop});
  add_option_separator({CanvasTool::PerspectiveCrop});
  auto* perspective_front_image = new QPushButton(tr("Front Image"), toolbar);
  perspective_front_image->setObjectName(QStringLiteral("perspectiveCropFrontImageButton"));
  bind_widget_text(perspective_front_image, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Front Image"));
  bind_tooltip(perspective_front_image, QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                                          "Fill in the width, height and resolution of this document"));
  add_option_widget(perspective_front_image, {CanvasTool::PerspectiveCrop});
  auto* perspective_clear = new QPushButton(tr("Clear"), toolbar);
  perspective_clear->setObjectName(QStringLiteral("perspectiveCropClearButton"));
  bind_widget_text(perspective_clear, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear"));
  bind_tooltip(perspective_clear, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear the width, height and resolution"));
  add_option_widget(perspective_clear, {CanvasTool::PerspectiveCrop});
  add_option_separator({CanvasTool::PerspectiveCrop});
  // Moves the up marker to the next side: the result turns a quarter clockwise
  // without refitting the corners (a page photographed sideways).
  perspective_crop_turn_button_ = new QToolButton(toolbar);
  perspective_crop_turn_button_->setObjectName(QStringLiteral("perspectiveCropTurnButton"));
  perspective_crop_turn_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  perspective_crop_turn_button_->setIcon(simple_icon(QStringLiteral("rotate")));
  perspective_crop_turn_button_->setIconSize(QSize(18, 18));
  perspective_crop_turn_button_->setAutoRaise(true);
  perspective_crop_turn_button_->setFocusPolicy(Qt::NoFocus);
  perspective_crop_turn_button_->setProperty("optionsBarButton", true);
  bind_tooltip(perspective_crop_turn_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "Turn the result a quarter turn: the top marker moves to the next side"));
  add_option_widget(perspective_crop_turn_button_, {CanvasTool::PerspectiveCrop});
  // Show Grid is the bar's checkbox group, apart from the Turn action.
  add_option_separator({CanvasTool::PerspectiveCrop});
  perspective_crop_grid_check_ = new CheckGlyphBox(tr("Show Grid"), toolbar);
  perspective_crop_grid_check_->setObjectName(QStringLiteral("perspectiveCropShowGridCheck"));
  perspective_crop_grid_check_->setChecked(current_perspective_crop_show_grid_);
  bind_tooltip(perspective_crop_grid_check_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Draw a grid inside the corners to line them up with the area"));
  add_option_widget(perspective_crop_grid_check_, {CanvasTool::PerspectiveCrop});
  perspective_crop_apply_button_ = new QPushButton(toolbar);
  perspective_crop_apply_button_->setObjectName(QStringLiteral("perspectiveCropApplyButton"));
  perspective_crop_apply_button_->setIcon(simple_icon(QStringLiteral("ok")));
  bind_tooltip(perspective_crop_apply_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Apply perspective crop (Enter)"));
  perspective_crop_apply_button_->setFixedWidth(30);
  perspective_crop_apply_button_->setIconSize(QSize(20, 20));
  perspective_crop_apply_button_->setProperty("optionsSessionButton", true);
  add_option_separator({CanvasTool::PerspectiveCrop});
  add_option_widget(perspective_crop_apply_button_, {CanvasTool::PerspectiveCrop});
  perspective_crop_cancel_button_ = new QPushButton(toolbar);
  perspective_crop_cancel_button_->setObjectName(QStringLiteral("perspectiveCropCancelButton"));
  perspective_crop_cancel_button_->setIcon(simple_icon(QStringLiteral("cancel")));
  bind_tooltip(perspective_crop_cancel_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear the corners (Esc)"));
  perspective_crop_cancel_button_->setFixedWidth(30);
  perspective_crop_cancel_button_->setIconSize(QSize(20, 20));
  perspective_crop_cancel_button_->setProperty("optionsSessionButton", true);
  add_option_widget(perspective_crop_cancel_button_, {CanvasTool::PerspectiveCrop});
  connect(perspective_swap, &QToolButton::clicked, this, [this] {
    const int width = perspective_crop_width_spin_->value();
    perspective_crop_width_spin_->setValue(perspective_crop_height_spin_->value());
    perspective_crop_height_spin_->setValue(width);
  });
  connect(perspective_front_image, &QPushButton::clicked, this, [this] {
    if (!has_active_document()) {
      return;
    }
    const auto& doc = std::as_const(document());
    perspective_crop_width_spin_->setValue(doc.width());
    perspective_crop_height_spin_->setValue(doc.height());
    const auto ppi = doc.print_settings().horizontal_ppi;
    perspective_crop_resolution_spin_->setValue(std::isfinite(ppi) && ppi > 0.0 ? ppi : 0.0);
  });
  connect(perspective_clear, &QPushButton::clicked, this, [this] {
    perspective_crop_width_spin_->setValue(0);
    perspective_crop_height_spin_->setValue(0);
    perspective_crop_resolution_spin_->setValue(0.0);
  });
  connect(perspective_crop_grid_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_perspective_crop_show_grid_ = checked;
    for (const auto& target_session : sessions_) {
      if (target_session != nullptr && target_session->canvas != nullptr) {
        target_session->canvas->set_perspective_crop_show_grid(checked);
      }
    }
    save_tool_settings();
  });
  connect(perspective_crop_turn_button_, &QToolButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->turn_perspective_crop_top();
    }
  });
  connect(perspective_crop_apply_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->commit_perspective_crop_session();
    }
  });
  connect(perspective_crop_cancel_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->cancel_perspective_crop_session();
    }
  });

  // Artboard tool (docs/artboards.md): the size and background show the selected
  // artboard and edit it; with none selected they are what a new artboard gets.
  add_option_label(QT_TR_NOOP("Size:"), {CanvasTool::Artboard});
  // The presets grouped by template group, with a search field (GitHub issue 285 follow-up):
  // the flat list of every New Document preset was too long to scan.
  artboard_preset_picker_ = new ArtboardPresetPicker(toolbar);
  QPointer<ArtboardPresetPicker> artboard_presets(artboard_preset_picker_);
  register_retranslation([artboard_presets] {
    if (artboard_presets != nullptr) {
      artboard_presets->rebuild();
    }
  });
  bind_tooltip(artboard_preset_picker_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Size preset for the selected artboard, or for new artboards"));
  add_option_widget(artboard_preset_picker_, {CanvasTool::Artboard});
  const auto make_artboard_size_spin = [this, toolbar](const char* name, const char* tooltip) {
    auto* spin = new QSpinBox(toolbar);
    spin->setObjectName(QLatin1String(name));
    spin->setRange(1, 30000);
    spin->setSuffix(pixel_suffix());
    QPointer<QSpinBox> guarded(spin);
    register_retranslation([guarded] {
      if (guarded != nullptr) {
        guarded->setSuffix(pixel_suffix());
      }
    });
    spin->setKeyboardTracking(false);
    bind_tooltip(spin, tooltip);
    configure_toolbar_spinbox(spin, 84);
    return spin;
  };
  // Separators set the size fields, the background and Add Artboard apart (GitHub issue 285).
  add_option_separator({CanvasTool::Artboard});
  add_option_label(QT_TR_NOOP("Width:"), {CanvasTool::Artboard});
  artboard_width_spin_ = make_artboard_size_spin(
      "artboardWidthSpin", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Width of the selected artboard, or of new artboards"));
  add_option_widget(artboard_width_spin_, {CanvasTool::Artboard});
  auto* artboard_swap = make_swap_dimensions_button("artboardSwapSizeButton");
  add_option_widget(artboard_swap, {CanvasTool::Artboard});
  label_after_swap_button(add_option_label(QT_TR_NOOP("Height:"), {CanvasTool::Artboard}));
  artboard_height_spin_ = make_artboard_size_spin(
      "artboardHeightSpin", QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Height of the selected artboard, or of new artboards"));
  add_option_widget(artboard_height_spin_, {CanvasTool::Artboard});
  add_option_separator({CanvasTool::Artboard});
  add_option_label(QT_TR_NOOP("Background:"), {CanvasTool::Artboard});
  artboard_background_combo_ = new QComboBox(toolbar);
  artboard_background_combo_->setObjectName(QStringLiteral("artboardBackgroundCombo"));
  populate_artboard_background_combo(artboard_background_combo_);
  QPointer<QComboBox> artboard_backgrounds(artboard_background_combo_);
  register_retranslation([artboard_backgrounds] {
    if (artboard_backgrounds != nullptr) {
      const QSignalBlocker blocker(artboard_backgrounds);
      const auto index = artboard_backgrounds->currentIndex();
      populate_artboard_background_combo(artboard_backgrounds);
      artboard_backgrounds->setCurrentIndex(index);
    }
  });
  bind_tooltip(artboard_background_combo_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Background of the selected artboard, or of new artboards"));
  add_option_widget(artboard_background_combo_, {CanvasTool::Artboard});
  add_option_separator({CanvasTool::Artboard});
  auto* artboard_add = new QPushButton(tr("Add Artboard"), toolbar);
  artboard_add->setObjectName(QStringLiteral("artboardAddButton"));
  bind_widget_text(artboard_add, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Add Artboard"));
  bind_tooltip(artboard_add, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Add an artboard of this size beside the others"));
  add_option_widget(artboard_add, {CanvasTool::Artboard});
  // Set apart from the Add Artboard button and the Move bar's Distribute buttons (GitHub issue 211).
  add_option_separator({CanvasTool::Artboard, CanvasTool::Move});
  // The Move bar's checkboxes form one group with Auto-Nest Layers (GitHub issue 350,
  // docs/options-bar.md rule 3): Transform Controls, Snap, Auto-Nest Layers.
  move_show_transform_controls_check_ = new CheckGlyphBox(tr("Transform Controls"), toolbar);
  move_show_transform_controls_check_->setObjectName(QStringLiteral("moveShowTransformControlsCheck"));
  bind_tooltip(move_show_transform_controls_check_, QT_TR_NOOP("Show transform controls when selecting a layer with Move"));
  // One app-wide choice (tools/showTransformControls), read here so the start panel
  // shows it before any canvas exists.
  move_show_transform_controls_check_->setChecked(
      app_settings()
          .value(QStringLiteral("tools/showTransformControls"), canvas_defaults->show_transform_controls())
          .toBool());
  add_option_widget(move_show_transform_controls_check_, {CanvasTool::Move});
  connect(move_show_transform_controls_check_, &QCheckBox::toggled, this, [this](bool checked) {
    // Every open document follows, so a tab switch never flips the box back.
    for (const auto& session : sessions_) {
      if (session->canvas != nullptr) {
        session->canvas->set_show_transform_controls(checked);
      }
    }
    // Written here, by the user's click, rather than by save_tool_settings, like
    // Auto-Select: a click with no document open (no canvas to save from) still
    // counts, and a canvas flag set directly (tests, the stress harness) never leaks.
    app_settings().setValue(QStringLiteral("tools/showTransformControls"), checked);
  });
  // Snap mirrors View > Snap: one persisted setting (view/snapEnabled), two
  // surfaces. The action owns the state; the checkbox follows its toggled signal.
  move_snap_check_ = new CheckGlyphBox(tr("Snap"), toolbar);
  move_snap_check_->setObjectName(QStringLiteral("moveSnapCheck"));
  bind_tooltip(move_snap_check_,
               QT_TR_NOOP("Snap moved layers to other layers, guides, the grid, and the canvas (View > Snap). "
                          "Choose the targets under View > Snap To."));
  move_snap_check_->setChecked(view_snap_action_ != nullptr ? view_snap_action_->isChecked() : view_snap_enabled_);
  add_option_widget(move_snap_check_, {CanvasTool::Move});
  connect(move_snap_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (view_snap_action_ != nullptr) {
      view_snap_action_->setChecked(checked);
    }
  });
  if (view_snap_action_ != nullptr) {
    connect(view_snap_action_, &QAction::toggled, this, [this](bool checked) {
      if (move_snap_check_ != nullptr) {
        QSignalBlocker blocker(move_snap_check_);
        move_snap_check_->setChecked(checked);
      }
    });
  }
  artboard_auto_nest_ = app_settings().value(QStringLiteral("tools/artboardAutoNest"), true).toBool();
  auto* artboard_auto_nest = new CheckGlyphBox(tr("Auto-Nest Layers"), toolbar);
  artboard_auto_nest->setObjectName(QStringLiteral("artboardAutoNestCheck"));
  bind_widget_text(artboard_auto_nest, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Auto-Nest Layers"));
  artboard_auto_nest->setChecked(artboard_auto_nest_);
  bind_tooltip(artboard_auto_nest,
               QT_TR_NOOP("A layer moved onto an artboard joins it, and one moved off every artboard leaves it"));
  add_option_widget(artboard_auto_nest, {CanvasTool::Artboard, CanvasTool::Move});
  connect(artboard_auto_nest, &QCheckBox::toggled, this, [this](bool checked) {
    artboard_auto_nest_ = checked;
    app_settings().setValue(QStringLiteral("tools/artboardAutoNest"), checked);
    for (const auto& target_session : sessions_) {
      if (target_session != nullptr && target_session->canvas != nullptr) {
        target_session->canvas->set_artboard_auto_nest(checked);
      }
    }
  });
  connect(artboard_preset_picker_, &ArtboardPresetPicker::preset_chosen, this,
          [this](QSize size) { apply_artboard_size_option(size); });
  // A scrub previews on the canvas and commits at its editingFinished; typed values and
  // arrow steps apply at once, one undo step per run (artboard_field_edit_run_).
  for (auto* spin : {artboard_width_spin_, artboard_height_spin_}) {
    connect(spin, &QSpinBox::valueChanged, this, [this, spin](int) {
      if (!spin_box_scrub_active(spin) || !preview_artboard_field_rect(false)) {
        apply_artboard_size_option(QSize(artboard_width_spin_->value(), artboard_height_spin_->value()), true);
      }
    });
    connect(spin, &QAbstractSpinBox::editingFinished, this, [this] {
      commit_artboard_field_preview();
      artboard_field_edit_run_ = ArtboardNudgeRun{};
    });
  }
  connect(artboard_swap, &QToolButton::clicked, this, [this] {
    apply_artboard_size_option(QSize(artboard_height_spin_->value(), artboard_width_spin_->value()));
  });
  connect(artboard_background_combo_, &QComboBox::activated, this, [this](int index) {
    apply_artboard_background_option(artboard_background_combo_->itemData(index).toString(), false);
  });
  connect(artboard_add, &QPushButton::clicked, this, [this] { add_artboard_beside(); });
  const auto apply_crop_ratio = [this] {
    if (crop_ratio_w_spin_ == nullptr || crop_ratio_h_spin_ == nullptr) {
      return;
    }
    current_crop_ratio_w_ = crop_ratio_w_spin_->value();
    current_crop_ratio_h_ = crop_ratio_h_spin_->value();
    if (canvas_ != nullptr) {
      canvas_->set_crop_ratio(effective_crop_ratio_width(), effective_crop_ratio_height());
    }
    sync_crop_preset_combo();
    if (crop_ratio_swap_button_ != nullptr) {
      crop_ratio_swap_button_->setEnabled(current_crop_ratio_w_ > 0.0 || current_crop_ratio_h_ > 0.0);
    }
    schedule_save_tool_settings();
  };
  connect(crop_preset_combo_, &QComboBox::currentIndexChanged, this,
          [this](int index) { apply_crop_preset_row(index); });
  // Swap in Ratio (GitHub issue 697): the two fields trade values and a custom box trades
  // its width and height about its center, so 16 : 9 turns into 9 : 16 in place; the
  // automatic frame re-fits to the turned ratio.
  connect(crop_ratio_swap_button_, &QAbstractButton::clicked, this, [this] {
    if (crop_ratio_w_spin_ == nullptr || crop_ratio_h_spin_ == nullptr) {
      return;
    }
    const double width = crop_ratio_w_spin_->value();
    const double height = crop_ratio_h_spin_->value();
    if (width == height) {
      return;
    }
    {
      const QSignalBlocker w_blocker(crop_ratio_w_spin_);
      const QSignalBlocker h_blocker(crop_ratio_h_spin_);
      crop_ratio_w_spin_->setValue(height);
      crop_ratio_h_spin_->setValue(width);
    }
    current_crop_ratio_w_ = height;
    current_crop_ratio_h_ = width;
    if (canvas_ != nullptr) {
      canvas_->swap_crop_ratio();
    }
    sync_crop_preset_combo();
    schedule_save_tool_settings();
  });
  // Swap in Size: the pending box trades its width and height about its center.
  connect(crop_size_swap_button_, &QAbstractButton::clicked, this, [this] {
    if (canvas_ == nullptr) {
      return;
    }
    if (const auto rect = canvas_->crop_session_rect(); rect.has_value() && !rect->isEmpty()) {
      canvas_->set_crop_session_size(rect->size().transposed());  // notifies, which re-syncs the fields
    }
  });
  connect(crop_width_spin_, &QSpinBox::valueChanged, this,
          [this](int value) { handle_crop_size_value_changed(true, value); });
  // The link also binds handle drags on the canvas (GitHub issue 332).
  connect(crop_link_size_button_, &QPushButton::toggled, this, [this](bool) {
    if (canvas_ != nullptr) {
      canvas_->set_crop_keep_proportions(crop_size_link_active());
    }
  });
  connect(crop_height_spin_, &QSpinBox::valueChanged, this,
          [this](int value) { handle_crop_size_value_changed(false, value); });
  connect(crop_ratio_w_spin_, &QDoubleSpinBox::valueChanged, this,
          [apply_crop_ratio](double) { apply_crop_ratio(); });
  connect(crop_ratio_h_spin_, &QDoubleSpinBox::valueChanged, this,
          [apply_crop_ratio](double) { apply_crop_ratio(); });
  connect(crop_ratio_clear_button_, &QPushButton::clicked, this, [this] {
    if (crop_ratio_w_spin_ != nullptr) {
      crop_ratio_w_spin_->setValue(0.0);
    }
    if (crop_ratio_h_spin_ != nullptr) {
      crop_ratio_h_spin_->setValue(0.0);
    }
  });
  connect(crop_apply_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->commit_crop_session();
    }
  });
  connect(crop_cancel_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->reset_crop_session_to_canvas();
    }
  });

  add_option_label(QT_TR_NOOP("Preset:"),
                   {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::Smudge,
                    CanvasTool::Eraser});
  brush_preset_combo_ = new QComboBox(toolbar);
  brush_preset_combo_->setObjectName(QStringLiteral("brushPresetCombo"));
  // 112 (was 132): reclaims room for the labeled Smoothing controls on the
  // one-line Brush row (ui_brush_tip_picker_keeps_options_bar_height).
  brush_preset_combo_->setMinimumWidth(ui_text_length(112));
  brush_preset_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  brush_preset_combo_->setMinimumContentsLength(8);
  for (const auto& preset : builtin_brush_presets()) {
    brush_preset_combo_->addItem(brush_preset_display_name(preset), preset.id);
  }
  {
    const auto preset_index = brush_preset_combo_->findData(default_startup_brush_preset_id());
    if (preset_index >= 0) {
      brush_preset_combo_->setCurrentIndex(preset_index);
    }
  }
  brush_preset_combo_->setProperty("lastBrushPresetId", brush_preset_combo_->currentData());
  add_option_widget(
      brush_preset_combo_,
      {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::Smudge,
       CanvasTool::Eraser});
  // The tip and its Dynamics join the Preset group at the start of the bar: what the brush
  // is comes before how it paints (GitHub issue 364 follow-up). Pattern Stamp has no Preset,
  // so its bar starts with Tip.
  add_option_label(QT_TR_NOOP("Tip:"),
                   {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp,
                   CanvasTool::Eraser, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser});
  brush_tip_picker_ = new BrushTipPicker(brush_tip_library(), toolbar);
  // The options bar is built after load_tool_settings() reset the active tip to Round.
  brush_tip_picker_->set_current_tip_id(active_brush_tip_id_);
  add_option_widget(brush_tip_picker_,
                    {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp,
                     CanvasTool::Eraser, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser});
  // The floating Brush Tips window hands the keys it does not use to the active canvas.
  brush_tip_picker_->set_window_key_target([this]() -> QWidget* { return canvas_; });
  connect(brush_tip_picker_, &BrushTipPicker::tip_selected, this,
          [this](const QString& id) { set_active_brush_tip(id, true); });
  connect(brush_tip_picker_, &BrushTipPicker::import_requested, this,
          [this] { import_brush_tips_from_abr(); });
  connect(brush_tip_picker_, &BrushTipPicker::define_requested, this,
          [this] { define_brush_tip_from_selection(); });
  connect(brush_tip_picker_, &BrushTipPicker::manage_requested, this, [this] { open_brush_tip_manager(); });
  connect(brush_tip_picker_, &BrushTipPicker::window_visibility_changed, this,
          [this] { refresh_brush_window_actions(); });
  connect(&brush_tip_library(), &BrushTipLibrary::changed, this, [this] {
    // A removed tip must not stay active; re-resolving also refreshes renamed/respaced tips.
    // Re-applying after a library edit must not reset Flow/Airbrush to imported tool settings.
    if (!active_automation_brush_) set_active_brush_tip(active_brush_tip_id_, false, false);
  });
  QPointer<BrushTipPicker> tip_picker(brush_tip_picker_);
  register_retranslation([tip_picker] {
    if (tip_picker != nullptr) {
      tip_picker->refresh();
    }
  });

  brush_dynamics_button_ = new BrushDynamicsButton(toolbar);
  brush_dynamics_button_->set_preview_tip_provider(
      [this](const QString& tip_id) { return brush_tip_library().tip(tip_id); });
  brush_dynamics_button_->set_window_key_target([this]() -> QWidget* { return canvas_; });
  add_option_widget(brush_dynamics_button_, {CanvasTool::Brush});
  connect(brush_dynamics_button_, &BrushDynamicsButton::window_visibility_changed, this,
          [this] { refresh_brush_window_actions(); });
  connect(brush_dynamics_button_, &BrushDynamicsButton::dynamics_edited, this,
          [this](const QString& tip_id, const patchy::BrushDynamics& dynamics, double base_angle,
                 double base_roundness) {
            if (is_builtin_brush_tip_id(tip_id)) {
              // Session-only: the Round and Square brushes' dynamics live in the window, not
              // the library, and deliberately reset on the next launch.
              round_brush_dynamics_ = dynamics;
              round_brush_base_angle_degrees_ = base_angle;
              round_brush_base_roundness_ = base_roundness;
              if (canvas_ != nullptr &&
                  (active_preset_tip_ || active_brush_tip_id_.isEmpty() ||
                   is_builtin_brush_tip_id(active_brush_tip_id_))) {
                canvas_->set_brush_dynamics(dynamics);
                canvas_->set_brush_base_shape(base_angle, static_cast<int>(std::lround(base_roundness)));
              }
              return;
            }
            // The panel's values carry any turn made by the keys (set_base_angle), so a
            // turn of this tip still waiting on its save is covered by this write.
            if (pending_brush_rotation_.has_value() && pending_brush_rotation_->tip_id == tip_id) {
              pending_brush_rotation_.reset();
            }
            if (canvas_ != nullptr && tip_id == active_brush_tip_id_) {
              canvas_->set_brush_dynamics(dynamics);
              canvas_->set_brush_base_shape(base_angle, static_cast<int>(std::lround(base_roundness)));
            }
            // Persisting to the sidecar emits changed(), which re-applies the (identical) values.
            brush_tip_library().set_tip_dynamics(tip_id, dynamics, base_angle, base_roundness);
          });
  // The options bar is built after load_tool_settings() already selected the startup tip, so
  // seed the button's model now (Round session values, or the entry if a tip is active).
  if (active_brush_tip_id_.isEmpty() || is_builtin_brush_tip_id(active_brush_tip_id_)) {
    brush_dynamics_button_->set_round_session(
        active_brush_tip_id_.isEmpty() ? builtin_round_brush_tip_id() : active_brush_tip_id_, round_brush_dynamics_,
                                              round_brush_base_angle_degrees_,
                                              round_brush_base_roundness_);
  } else if (const auto* entry = brush_tip_library().find_entry(active_brush_tip_id_);
             entry != nullptr) {
    brush_dynamics_button_->set_active_entry(entry);
  }
  QPointer<BrushDynamicsButton> dynamics_button(brush_dynamics_button_);
  register_retranslation([dynamics_button] {
    if (dynamics_button != nullptr) {
      dynamics_button->retranslate();
    }
  });

  // Separators follow the grouping rules in docs/options-bar.md; a group a tool or mode hides
  // drops its separator by itself (stray_option_separators).
  add_option_separator({CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp, CanvasTool::Clone,
                        CanvasTool::Healing, CanvasTool::Smudge, CanvasTool::Eraser, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser});

  // Mode sits FIRST for the shape tools so it never moves when the Pixels-mode
  // brush controls below appear (Seth, September 2026).
  // Shape | Path | Pixels for the vector-capable draw tools (Shape is the
  // Photoshop-parity default; Pixels is the legacy raster behavior). The
  // vector appearance/combine widgets below register for the same tools and
  // refresh_vector_tool_options_visibility() refines them per mode.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Line, CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Pen,
                     CanvasTool::CustomShape});
  // The Polygon bar has its own copy, which drops before its row wraps (the list reads Shape,
  // Path or Pixels by itself): a selected polygon's row at 1366 px needs the room, and its
  // Radius label, one of three number fields in a row, has to stay (GitHub #798 follow-up;
  // docs/options-bar-shape-rows-widths.md).
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Polygon})->setProperty(kOptionsBarCollapsibleProperty, true);
  vector_mode_combo_ = new QComboBox(toolbar);
  vector_mode_combo_->setObjectName(QStringLiteral("vectorModeCombo"));
  vector_mode_combo_->addItems({tr("Shape"), tr("Path"), tr("Pixels")});
  vector_mode_combo_->setCurrentIndex(0);
  vector_mode_combo_->setFixedWidth(ui_text_length(76));
  bind_tooltip(vector_mode_combo_, QT_TR_NOOP("What the shape tools create: a shape layer, work-path subpaths, or raster pixels"));
  QPointer<QComboBox> vector_mode_combo_pointer(vector_mode_combo_);
  register_retranslation([vector_mode_combo_pointer] {
    if (vector_mode_combo_pointer == nullptr || vector_mode_combo_pointer->count() < 3) {
      return;
    }
    QSignalBlocker blocker(vector_mode_combo_pointer);
    // MainWindow::tr (not QObject::tr): "Pixels"/"Subtract" exist in the
    // QObject context with unrelated meanings (color mode, blend mode).
    vector_mode_combo_pointer->setItemText(0, MainWindow::tr("Shape"));
    vector_mode_combo_pointer->setItemText(1, MainWindow::tr("Path"));
    vector_mode_combo_pointer->setItemText(2, MainWindow::tr("Pixels"));
  });
  add_option_widget(vector_mode_combo_, {CanvasTool::Line, CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Pen,
                     CanvasTool::Polygon, CanvasTool::CustomShape});
  connect(vector_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    current_vector_tool_mode_ = index == 1   ? VectorToolMode::Path
                                : index == 2 ? VectorToolMode::Pixels
                                             : VectorToolMode::Shape;
    if (canvas_ != nullptr) {
      canvas_->set_vector_tool_mode(current_vector_tool_mode_);
      schedule_save_tool_settings();
    }
    refresh_options_bar();
  });

  add_option_separator({CanvasTool::Line, CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Pen,
                        CanvasTool::Polygon, CanvasTool::CustomShape});

  // The raster brush controls double as the Line tool's Pixels-mode options;
  // vector_option_widget_visible hides them in the vector modes. Rectangle and Ellipse have
  // a Pixels row of their own further down (GitHub issue 716), whose Stroke width, Opacity
  // and Soft fields mirror these.
  vector_pixel_only_option_widgets_.push_back(add_option_label(
      QT_TR_NOOP("Size:"),
      {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::Smudge,
       CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
       CanvasTool::BlurBrush, CanvasTool::SharpenBrush, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser,
       CanvasTool::Eraser, CanvasTool::Line}));
  auto* brush_size = new QSpinBox(toolbar);
  brush_size->setObjectName(QStringLiteral("brushSizeSpin"));
  brush_size->setRange(1, kMaxBrushSize);
  brush_size->setValue(canvas_defaults->brush_size());
  brush_size->setProperty(kToolbarSpinboxSliderCurvedProperty, true);
  configure_toolbar_spinbox(brush_size, 58);
  add_option_widget(brush_size,
                    {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::Smudge,
                     CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
                     CanvasTool::BlurBrush, CanvasTool::SharpenBrush, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser,
                     CanvasTool::Eraser, CanvasTool::Line});
  auto* brush_size_slider = new QSlider(Qt::Horizontal, toolbar);
  brush_size_slider->setObjectName(QStringLiteral("brushSizeSlider"));
  brush_size_slider->setProperty(kOptionsBarCollapsibleProperty, true);
  bind_curved_slider(*brush_size_slider, *brush_size);
  // 84 (was 124, 150 before that): the Brush row must keep one Options-bar line,
  // slider included, at 1366 px with the fixed-width Tip picker and the separator
  // after Opacity (GitHub issue 364; ui_brush_tip_picker_keeps_a_fixed_width).
  brush_size_slider->setFixedWidth(84);
  register_retranslation([brush_size_slider] {
    brush_size_slider->setToolTip(resolve_modifier_names(MainWindow::tr("Brush size: press [ or ], or %ALT%+Right-drag on the canvas")));
  });
  add_option_widget(brush_size_slider,
                    {CanvasTool::Brush, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::Smudge,
                     CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
                     CanvasTool::BlurBrush, CanvasTool::SharpenBrush, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser,
                     CanvasTool::Eraser, CanvasTool::Line});
  add_option_separator({CanvasTool::Brush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing,
                        CanvasTool::Smudge, CanvasTool::Eraser, CanvasTool::Line, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser});
  // Brush Mode (core/paint_mode.hpp), Brush only: the Eraser's Mode would mean its tip
  // shape (Round/Square already cover that) and the retouch tools paint by their own math.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Brush});
  brush_mode_combo_ = new QComboBox(toolbar);
  brush_mode_combo_->setObjectName(QStringLiteral("brushModeCombo"));
  add_paint_mode_items(brush_mode_combo_);
  brush_mode_combo_->setCurrentIndex(
      std::max(0, brush_mode_combo_->findData(paint_mode_item_data(current_brush_paint_mode_))));
  // Compact closed width (the list still shows full names), like the mixer combinations.
  brush_mode_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  brush_mode_combo_->setMinimumContentsLength(7);
  widen_combo_popup_to_items(brush_mode_combo_);
  bind_tooltip(brush_mode_combo_, QT_TR_NOOP("Brush mode: how the paint combines with the pixels under it"));
  add_option_widget(brush_mode_combo_, {CanvasTool::Brush});
  connect(brush_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || brush_mode_combo_ == nullptr) {
      return;
    }
    current_brush_paint_mode_ = paint_mode_from_item_data(brush_mode_combo_->itemData(index).toInt());
    if (canvas_ != nullptr) {
      canvas_->set_brush_paint_mode(current_brush_paint_mode_);
      save_tool_settings();
      refresh_document_info();
    }
  });
  QPointer<QComboBox> brush_mode_combo(brush_mode_combo_);
  register_retranslation([brush_mode_combo] {
    if (brush_mode_combo != nullptr) {
      const QSignalBlocker blocker(brush_mode_combo);
      retranslate_paint_mode_items(brush_mode_combo);
    }
  });
  // Color Replacement's Mode (GitHub issue 720): the four modes that keep part of the pixel's
  // own color, in the Brush Mode's slot. Item data is the ColorReplaceMode value.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::ColorReplace});
  color_replace_mode_combo_ = new QComboBox(toolbar);
  color_replace_mode_combo_->setObjectName(QStringLiteral("colorReplaceModeCombo"));
  for (const auto mode : {patchy::ColorReplaceMode::Hue, patchy::ColorReplaceMode::Saturation,
                          patchy::ColorReplaceMode::Color, patchy::ColorReplaceMode::Luminosity}) {
    color_replace_mode_combo_->addItem(blend_mode_name(patchy::color_replace_blend_mode(mode)),
                                       static_cast<int>(mode));
  }
  color_replace_mode_combo_->setCurrentIndex(
      std::max(0, color_replace_mode_combo_->findData(static_cast<int>(current_color_replace_options_.mode))));
  bind_tooltip(color_replace_mode_combo_,
               QT_TR_NOOP("Which part of the foreground color replaces the matching pixels' own: its hue, its "
                          "saturation, both (Color), or its lightness (Luminosity)"));
  add_option_widget(color_replace_mode_combo_, {CanvasTool::ColorReplace});
  connect(color_replace_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || color_replace_mode_combo_ == nullptr) {
      return;
    }
    current_color_replace_options_.mode =
        static_cast<patchy::ColorReplaceMode>(color_replace_mode_combo_->itemData(index).toInt());
    apply_color_replace_settings();
  });
  {
    QPointer<QComboBox> mode_combo(color_replace_mode_combo_);
    register_retranslation([mode_combo] {
      if (mode_combo == nullptr) {
        return;
      }
      const QSignalBlocker blocker(mode_combo);
      for (int index = 0; index < mode_combo->count(); ++index) {
        mode_combo->setItemText(index, blend_mode_name(patchy::color_replace_blend_mode(
                                           static_cast<patchy::ColorReplaceMode>(mode_combo->itemData(index).toInt()))));
      }
    });
  }
  // The Healing Brush's Mode (GitHub issue 381). Item data is the HealingMode value.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Healing});
  healing_mode_combo_ = new QComboBox(toolbar);
  healing_mode_combo_->setObjectName(QStringLiteral("healingModeCombo"));
  const auto healing_mode_text = [](HealingMode mode) {
    return mode == HealingMode::Replace ? QCoreApplication::translate(kMainWindowTranslationContext, "Replace")
                                        : blend_mode_name(healing_mode_blend(mode));
  };
  static_cast<void>(QT_TR_NOOP("Replace"));
  for (const auto mode : {HealingMode::Normal, HealingMode::Replace, HealingMode::Multiply, HealingMode::Screen,
                          HealingMode::Darken, HealingMode::Lighten, HealingMode::Color, HealingMode::Luminosity}) {
    healing_mode_combo_->addItem(healing_mode_text(mode), static_cast<int>(mode));
  }
  healing_mode_combo_->setCurrentIndex(
      std::max(0, healing_mode_combo_->findData(static_cast<int>(canvas_defaults->healing_mode()))));
  bind_tooltip(healing_mode_combo_,
               QT_TR_NOOP("Healing mode: Replace keeps the source texture as sampled; the blend modes combine the "
                          "healed color with the pixels under it"));
  add_option_widget(healing_mode_combo_, {CanvasTool::Healing});
  connect(healing_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || healing_mode_combo_ == nullptr || canvas_ == nullptr) {
      return;
    }
    canvas_->set_healing_mode(static_cast<HealingMode>(healing_mode_combo_->itemData(index).toInt()));
    save_tool_settings();
  });
  {
    QPointer<QComboBox> healing_combo(healing_mode_combo_);
    register_retranslation([healing_combo, healing_mode_text] {
      if (healing_combo == nullptr) {
        return;
      }
      const QSignalBlocker blocker(healing_combo);
      for (int index = 0; index < healing_combo->count(); ++index) {
        healing_combo->setItemText(index,
                                   healing_mode_text(static_cast<HealingMode>(healing_combo->itemData(index).toInt())));
      }
    });
  }
  // Smudge has no Opacity: its own Strength sits in this slot (GitHub issue 675).
  vector_pixel_only_option_widgets_.push_back(add_option_label(
      QT_TR_NOOP("Opacity:"),
      {CanvasTool::Brush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing,
       CanvasTool::Eraser, CanvasTool::Line}));
  // Also takes an exact alpha, #FE (GitHub issue 891).
  auto* brush_opacity = new OpacitySpinBox(toolbar);
  brush_opacity->setObjectName(QStringLiteral("brushOpacitySpin"));
  // 0..100 like Soft and Smooth (issue 253): a 0% stroke paints nothing. Photoshop stops
  // both Opacity and Flow at 1%; Patchy keeps one range for every options-bar percentage.
  brush_opacity->set_opacity(canvas_defaults->brush_opacity_value());
  configure_toolbar_spinbox(brush_opacity, 52);
  add_option_widget(brush_opacity,
                    {CanvasTool::Brush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing,
                     CanvasTool::Eraser, CanvasTool::Line});
  // Opacity and Soft have no inline slider (Flow and Smooth never did): the field's
  // popup slider, a drag on its label or inside the field, and the number keys set them.
  bind_tooltip(brush_opacity, QT_TR_NOOP("Brush opacity, 0% to 100%: press number keys (5 = 50%, 0 = 100%, 00 = 0%). "
                                          "For an exact alpha, type it in hex: #FE is 254 of 255"));
  // Smudge's Strength (GitHub issue 675): how much of the carried color each dab lays down
  // and keeps. Before, Smudge read the shared Opacity, whose default 100% dragged the press
  // color along the whole stroke.
  add_option_label(QT_TR_NOOP("Strength:"), {CanvasTool::Smudge});
  smudge_strength_spin_ = new QSpinBox(toolbar);
  smudge_strength_spin_->setObjectName(QStringLiteral("smudgeStrengthSpin"));
  smudge_strength_spin_->setRange(0, 100);  // 0..100 like Opacity (issue 253)
  smudge_strength_spin_->setValue(current_smudge_strength_);
  smudge_strength_spin_->setSuffix(percent_suffix());
  configure_toolbar_spinbox(smudge_strength_spin_, 52);
  add_option_widget(smudge_strength_spin_, {CanvasTool::Smudge});
  bind_tooltip(smudge_strength_spin_,
               QT_TR_NOOP("How far Smudge drags color: higher values carry it further, and 100% drags the "
                          "starting color through the whole stroke. Number keys set it (5 = 50%, 0 = 100%)"));
  connect(smudge_strength_spin_, &QSpinBox::valueChanged, this, [this](int value) {
    current_smudge_strength_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_smudge_strength(value);
    }
    schedule_save_tool_settings();
    refresh_document_info();
  });
  // Mode and Opacity | the tip's own settings (GitHub issue 364). Pixels mode only on the
  // Line tool, like the controls on either side.
  {
    auto* separator = make_option_separator();
    register_option_action(separator, {CanvasTool::Brush, CanvasTool::PatternStamp, CanvasTool::Clone,
                                       CanvasTool::Healing, CanvasTool::Smudge, CanvasTool::Eraser,
                                       CanvasTool::Line, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser});
    vector_pixel_only_option_widgets_.push_back(separator);
  }
  vector_pixel_only_option_widgets_.push_back(add_option_label(
      QT_TR_NOOP("Soft:"),
      {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::Smudge,
       CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
       CanvasTool::BlurBrush, CanvasTool::SharpenBrush, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser,
       CanvasTool::Eraser, CanvasTool::Line}));
  auto* brush_softness = new QSpinBox(toolbar);
  brush_softness->setObjectName(QStringLiteral("brushSoftnessSpin"));
  brush_softness->setRange(0, 100);
  brush_softness->setValue(canvas_defaults->brush_softness());
  brush_softness->setSuffix(percent_suffix());
  configure_toolbar_spinbox(brush_softness, 52);
  add_option_widget(brush_softness,
                    {CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::PatternStamp, CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::Smudge,
                     CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
                     CanvasTool::BlurBrush, CanvasTool::SharpenBrush, CanvasTool::ColorReplace, CanvasTool::BackgroundEraser,
                     CanvasTool::Eraser, CanvasTool::Line});
  register_retranslation([brush_softness] {
    brush_softness->setToolTip(resolve_modifier_names(MainWindow::tr("Brush edge softness: %ALT%+Right-drag up or down on the canvas")));
  });
  for (auto* raster_only :
       std::initializer_list<QWidget*>{brush_size, brush_size_slider, brush_opacity, brush_softness}) {
    vector_pixel_only_option_widgets_.push_back(raster_only);
  }
  connect(brush_size, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_brush_size(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  connect(brush_opacity, &OpacitySpinBox::opacity_changed, this, [this](OpacityValue value) {
    if (canvas_ != nullptr) {
      canvas_->set_brush_opacity(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });

  auto* brush_flow_label = add_option_label(QT_TR_NOOP("Flow:"), {CanvasTool::Brush, CanvasTool::PatternStamp});
  bind_widget_text(brush_flow_label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Flow:"));
  auto* brush_flow = new QSpinBox(toolbar);
  brush_flow->setObjectName(QStringLiteral("brushFlowSpin"));
  brush_flow->setRange(0, 100);  // 0..100 like Opacity (issue 253)
  brush_flow->setValue(canvas_defaults->brush_flow());
  brush_flow->setSuffix(percent_suffix());
  bind_tooltip(brush_flow, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Brush flow: Shift+number keys (number keys with Airbrush)"));
  configure_toolbar_spinbox(brush_flow, 60);
  add_option_widget(brush_flow, {CanvasTool::Brush, CanvasTool::PatternStamp});
  auto* brush_airbrush = new CheckGlyphBox(tr("Airbrush"), toolbar);
  brush_airbrush->setObjectName(QStringLiteral("brushAirbrushCheck"));
  bind_widget_text(brush_airbrush, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Airbrush"));
  brush_airbrush->setChecked(canvas_defaults->brush_build_up());
  bind_tooltip(brush_airbrush, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Build paint while the pointer is held still"));
  add_option_widget(brush_airbrush, {CanvasTool::Brush});
  connect(brush_flow, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_brush_flow(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  connect(brush_airbrush, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_brush_build_up(checked);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });

  // Stroke Smoothing (Brush, Mixer Brush, Eraser): the percent spin plus a
  // gear button whose menu holds the four Photoshop smoothing toggles.
  const std::initializer_list<CanvasTool> smoothing_tools = {
      CanvasTool::Brush, CanvasTool::MixerBrush, CanvasTool::Eraser};
  // Created here, APPENDED to the bar after the mixer cluster below so every
  // row reads Photoshop-style (..., Flow, Sample All Layers, Smooth).
  auto* brush_smoothing = new QSpinBox(toolbar);
  brush_smoothing->setObjectName(QStringLiteral("brushSmoothingSpin"));
  brush_smoothing->setRange(0, 100);
  brush_smoothing->setValue(current_brush_smoothing_);
  brush_smoothing->setSuffix(percent_suffix());
  bind_tooltip(brush_smoothing, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Stroke smoothing - 0% paints the raw pointer path"));
  configure_toolbar_spinbox(brush_smoothing, 48);
  connect(brush_smoothing, &QSpinBox::valueChanged, this, [this](int value) {
    current_brush_smoothing_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_brush_smoothing(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  brush_smoothing_options_button_ = new QToolButton(toolbar);
  brush_smoothing_options_button_->setObjectName(QStringLiteral("brushSmoothingOptionsButton"));
  make_options_menu_button(brush_smoothing_options_button_);
  bind_tooltip(brush_smoothing_options_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Smoothing options"));
  auto* smoothing_menu = new QMenu(brush_smoothing_options_button_);
  const auto add_smoothing_option = [this, smoothing_menu](const char* source, bool checked,
                                                           auto setter) {
    auto* action = smoothing_menu->addAction(tr(source));
    bind_action_text(action, source);
    action->setCheckable(true);
    action->setChecked(checked);
    connect(action, &QAction::toggled, this, [this, setter](bool on) {
      setter(*this, on);
      schedule_save_tool_settings();
      refresh_document_info();
    });
    return action;
  };
  brush_smoothing_pulled_string_action_ = add_smoothing_option(
      QT_TR_NOOP("Pulled String Mode"), current_brush_smoothing_pulled_string_,
      [](MainWindow& window, bool on) {
        window.current_brush_smoothing_pulled_string_ = on;
        if (window.canvas_ != nullptr) {
          window.canvas_->set_brush_smoothing_pulled_string(on);
        }
      });
  brush_smoothing_catch_up_action_ = add_smoothing_option(
      QT_TR_NOOP("Stroke Catch-up"), current_brush_smoothing_catch_up_,
      [](MainWindow& window, bool on) {
        window.current_brush_smoothing_catch_up_ = on;
        if (window.canvas_ != nullptr) {
          window.canvas_->set_brush_smoothing_catch_up(on);
        }
      });
  brush_smoothing_catch_up_end_action_ = add_smoothing_option(
      QT_TR_NOOP("Catch-up on Stroke End"), current_brush_smoothing_catch_up_end_,
      [](MainWindow& window, bool on) {
        window.current_brush_smoothing_catch_up_end_ = on;
        if (window.canvas_ != nullptr) {
          window.canvas_->set_brush_smoothing_catch_up_end(on);
        }
      });
  brush_smoothing_zoom_adjust_action_ = add_smoothing_option(
      QT_TR_NOOP("Adjust for Zoom"), current_brush_smoothing_zoom_adjust_,
      [](MainWindow& window, bool on) {
        window.current_brush_smoothing_zoom_adjust_ = on;
        if (window.canvas_ != nullptr) {
          window.canvas_->set_brush_smoothing_zoom_adjust(on);
        }
      });
  // The Brush overlay (GitHub issue 517): Show Outline (on by default; off leaves a plain
  // crosshair) and a live dab of the tip in the foreground color under the pointer, off at
  // 100% by default. The Mixer Brush and the Eraser share this gear; sync_brush_overlay_menu
  // shows these entries for the Brush only.
  brush_overlay_separator_ = smoothing_menu->addSeparator();
  brush_outline_action_ = smoothing_menu->addAction(tr("Show Outline"));
  brush_outline_action_->setObjectName(QStringLiteral("brushOutlineAction"));
  bind_action_text(brush_outline_action_, QT_TR_NOOP("Show Outline"));
  brush_outline_action_->setCheckable(true);
  brush_outline_action_->setChecked(current_brush_outline_shown_);
  connect(brush_outline_action_, &QAction::toggled, this, [this](bool on) { apply_brush_outline_shown(on); });
  brush_overlay_action_ = smoothing_menu->addAction(tr("Show Overlay"));
  brush_overlay_action_->setObjectName(QStringLiteral("brushOverlayAction"));
  bind_action_text(brush_overlay_action_, QT_TR_NOOP("Show Overlay"));
  brush_overlay_action_->setCheckable(true);
  brush_overlay_action_->setChecked(current_brush_overlay_shown_);
  connect(brush_overlay_action_, &QAction::toggled, this,
          [this](bool on) { apply_brush_overlay_settings(on, current_brush_overlay_opacity_); });
  {
    auto* row = new QWidget(smoothing_menu);
    row->setObjectName(QStringLiteral("brushOverlayOpacityRow"));
    brush_overlay_opacity_row_ = row;
    auto* row_layout = new QHBoxLayout(row);
    // The left margin is the menu's item text indent, set in sync_brush_overlay_menu.
    row_layout->setContentsMargins(24, 3, 10, 3);
    row_layout->setSpacing(6);
    auto* label = new QLabel(tr("Overlay Opacity:"), row);
    bind_widget_text(label, QT_TR_NOOP("Overlay Opacity:"));
    label->setIndent(0);  // the row margin alone places the text
    brush_overlay_opacity_label_ = label;
    brush_overlay_opacity_spin_ = new QSpinBox(row);
    brush_overlay_opacity_spin_->setObjectName(QStringLiteral("brushOverlayOpacitySpin"));
    brush_overlay_opacity_spin_->setRange(1, 100);
    brush_overlay_opacity_spin_->setValue(current_brush_overlay_opacity_);
    brush_overlay_opacity_spin_->setSuffix(percent_suffix());
    configure_toolbar_spinbox(brush_overlay_opacity_spin_, 60);
    bind_tooltip(brush_overlay_opacity_spin_, QT_TR_NOOP("Opacity of the brush overlay"));
    label->setBuddy(brush_overlay_opacity_spin_);
    row_layout->addWidget(label);
    row_layout->addWidget(brush_overlay_opacity_spin_);
    row_layout->addStretch(1);
    // Label and field scrub like every other numeric option (built after the bar's
    // install_scrub_labels_in pass, which never reaches a menu).
    install_scrub_label(label, brush_overlay_opacity_spin_);
    auto* opacity_action = new QWidgetAction(smoothing_menu);
    opacity_action->setObjectName(QStringLiteral("brushOverlayOpacityAction"));
    opacity_action->setDefaultWidget(row);
    smoothing_menu->addAction(opacity_action);
    brush_overlay_opacity_action_ = opacity_action;
    connect(brush_overlay_opacity_spin_, &QSpinBox::valueChanged, this,
            [this](int value) { apply_brush_overlay_settings(current_brush_overlay_shown_, value); });
  }
  connect(smoothing_menu, &QMenu::aboutToShow, this, [this] { sync_brush_overlay_menu(); });
  brush_smoothing_options_button_->setMenu(smoothing_menu);

  // Photoshop's "Useful Mixer Brush Combinations" dropdown: each entry is one
  // Wet/Load/Mix triple from the verified kCombinations table above. Selection
  // is derived from the current spin values and never persisted separately.
  mixer_combination_combo_ = new QComboBox(toolbar);
  mixer_combination_combo_->setObjectName(QStringLiteral("mixerCombinationCombo"));
  mixer_combination_combo_->addItem(tr("Custom"));
  for (const auto& combination : mixer_useful_combinations()) {
    mixer_combination_combo_->addItem(tr(combination.name));
  }
  // Compact closed width (the popup still shows full names): the Options bar
  // must hold the whole mixer row in one line or the bar height changes on
  // tool switch (ui_brush_tip_picker_keeps_options_bar_height).
  mixer_combination_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  mixer_combination_combo_->setMinimumContentsLength(7);
  widen_combo_popup_to_items(mixer_combination_combo_);
  bind_tooltip(mixer_combination_combo_, QT_TR_NOOP("Useful mixer brush combinations"));
  add_option_separator({CanvasTool::MixerBrush});
  add_option_widget(mixer_combination_combo_, {CanvasTool::MixerBrush});

  const auto add_mixer_percentage = [this, toolbar, add_option_label, add_option_widget](
                                        const char* label_source, const char* object_name,
                                        int minimum, int value, auto setter) {
    auto* label = add_option_label(label_source, {CanvasTool::MixerBrush});
    bind_widget_text(label, label_source);
    auto* spin = new QSpinBox(toolbar);
    spin->setObjectName(QString::fromLatin1(object_name));
    spin->setRange(minimum, 100);
    spin->setValue(value);
    spin->setSuffix(percent_suffix());
    configure_toolbar_spinbox(spin, 60);
    add_option_widget(spin, {CanvasTool::MixerBrush});
    connect(spin, &QSpinBox::valueChanged, this, [this, setter](int new_value) {
      setter(*this, new_value);
      schedule_save_tool_settings();
      refresh_document_info();
    });
    return spin;
  };
  auto* mixer_wet_spin =
      add_mixer_percentage(QT_TR_NOOP("Wet:"), "mixerWetSpin", 0, current_mixer_wet_,
                           [](MainWindow& window, int value) {
                             window.current_mixer_wet_ = value;
                             if (window.canvas_ != nullptr) {
                               window.canvas_->set_mixer_wet(value);
                             }
                           });
  auto* mixer_load_spin =
      add_mixer_percentage(QT_TR_NOOP("Load:"), "mixerLoadSpin", 1, current_mixer_load_,
                           [](MainWindow& window, int value) {
                             window.current_mixer_load_ = value;
                             if (window.canvas_ != nullptr) {
                               window.canvas_->set_mixer_load(value);
                             }
                           });
  auto* mixer_mix_spin =
      add_mixer_percentage(QT_TR_NOOP("Mix:"), "mixerMixSpin", 0, current_mixer_mix_,
                           [](MainWindow& window, int value) {
                             window.current_mixer_mix_ = value;
                             if (window.canvas_ != nullptr) {
                               window.canvas_->set_mixer_mix(value);
                             }
                           });
  // Wet 0 is a dry brush with no pickup, so Mix has nothing to blend;
  // Photoshop greys the control out the same way.
  mixer_mix_spin->setEnabled(current_mixer_wet_ > 0);
  connect(mixer_wet_spin, &QSpinBox::valueChanged, mixer_mix_spin,
          [mixer_mix_spin](int wet) { mixer_mix_spin->setEnabled(wet > 0); });

  const auto apply_mixer_combination = [mixer_wet_spin, mixer_load_spin, mixer_mix_spin](
                                           int combo_index) {
    if (combo_index <= 0) {
      return;  // Custom
    }
    const auto& combinations = mixer_useful_combinations();
    const auto table_index = static_cast<std::size_t>(combo_index - 1);
    if (table_index >= combinations.size()) {
      return;
    }
    const auto& combination = combinations[table_index];
    mixer_wet_spin->setValue(combination.wet);
    mixer_load_spin->setValue(combination.load);
    if (combination.mix >= 0) {
      mixer_mix_spin->setValue(combination.mix);
    }
  };
  // currentIndexChanged (not activated) so programmatic selection also applies;
  // sync_mixer_combination_combo() sets the index under a QSignalBlocker, so
  // derive-and-set never loops back through this handler.
  connect(mixer_combination_combo_, &QComboBox::currentIndexChanged, this, apply_mixer_combination);
  const auto resync_combination = [this] { sync_mixer_combination_combo(); };
  connect(mixer_wet_spin, &QSpinBox::valueChanged, this, resync_combination);
  connect(mixer_load_spin, &QSpinBox::valueChanged, this, resync_combination);
  connect(mixer_mix_spin, &QSpinBox::valueChanged, this, resync_combination);
  sync_mixer_combination_combo();

  add_mixer_percentage(QT_TR_NOOP("Flow:"), "mixerFlowSpin", 1, current_mixer_flow_,
                       [](MainWindow& window, int value) {
                         window.current_mixer_flow_ = value;
                         if (window.canvas_ != nullptr) {
                           window.canvas_->set_mixer_flow(value);
                         }
                       });

  mixer_sample_all_layers_check_ = new CheckGlyphBox(tr("Sample All Layers"), toolbar);
  mixer_sample_all_layers_check_->setObjectName(QStringLiteral("mixerSampleAllLayersCheck"));
  mixer_sample_all_layers_check_->setChecked(canvas_defaults->mixer_sample_all_layers());
  bind_tooltip(mixer_sample_all_layers_check_, QT_TR_NOOP("Sample the merged document instead of the active layer"));
  // No separator before the checkbox: the Mixer row has no room for it at 1366 px next to
  // the fixed-width Tip picker (docs/options-bar.md rule 9; GitHub issue 364).
  add_option_widget(mixer_sample_all_layers_check_, {CanvasTool::MixerBrush});
  connect(mixer_sample_all_layers_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_mixer_sample_all_layers(checked);
      save_tool_settings();
    }
  });

  // Smoothing lands after the mixer cluster so every row that shows it reads
  // Photoshop-style: ..., Flow, (Sample All Layers,) Smooth, gear.
  add_option_separator(smoothing_tools);
  auto* brush_smoothing_label = add_option_label(QT_TR_NOOP("Smooth:"), smoothing_tools);
  bind_widget_text(brush_smoothing_label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Smooth:"));
  add_option_widget(brush_smoothing, smoothing_tools);
  add_option_widget(brush_smoothing_options_button_, smoothing_tools);

  connect(brush_softness, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_brush_softness(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  connect(brush_preset_combo_, &QComboBox::currentIndexChanged, this,
          [this, brush_size, brush_opacity, brush_flow, brush_softness,
           brush_airbrush](int index) {
    if (brush_preset_combo_ == nullptr || canvas_ == nullptr || index < 0) {
      return;
    }
    const auto preset_id = brush_preset_combo_->itemData(index).toString();
    if (preset_id.startsWith("__")) {
      const QSignalBlocker block(brush_preset_combo_);
      brush_preset_combo_->setCurrentIndex(brush_preset_combo_->findData(brush_preset_combo_->property("lastBrushPresetId")));
    } else {
      brush_preset_combo_->setProperty("lastBrushPresetId", preset_id);
    }
    const auto* preset = find_brush_preset(preset_id);
    if (preset == nullptr) {
      if (preset_id == "__saveBrush") save_current_automation_brush();
      else if (preset_id == "__manageBrushes") manage_automation_brush_presets();
      else if (!preset_id.isEmpty()) {
        try {
          auto& library = brush_automation_library(); library.refresh();
          auto s = library.resolve(QJsonObject{{"presetId", preset_id}});
          if (!library.preset(preset_id)["includeColors"].toBool()) {
            s.color = canvas_->primary_color(); s.background = canvas_->secondary_color();
          }
          activate_automation_brush(s);
        } catch (const std::exception& e) { show_status_error(tr("Brush preset operation failed: %1").arg(translate_data_text(e.what()))); }
      }
      return;
    }
    if (active_automation_brush_) set_active_brush_tip(builtin_round_brush_tip_id(), false, false);
    // A built-in preset names its procedural tip (Square, or Round for the rest), so switching
    // presets never leaves a stale bitmap tip behind.
    const auto preset_tip = preset->tip_id.isEmpty() ? builtin_round_brush_tip_id() : preset->tip_id;
    if (active_brush_tip_id_ != preset_tip) {
      set_active_brush_tip(preset_tip, false, false);
    }
    if (preset_id == QStringLiteral("airbrush")) {
      // The quick Airbrush preset is a predictable soft Round brush. Existing sampled tips
      // already cover Smoke/Spray/Spatter/Stipple, so do not invent a duplicate airbrush tip or
      // carry a surprising Round dynamics session into this basic preset.
      round_brush_dynamics_ = {};
      round_brush_base_angle_degrees_ = 0.0;
      round_brush_base_roundness_ = 100.0;
      set_active_brush_tip(builtin_round_brush_tip_id(), false, false);
    }
    apply_brush_preset(*canvas_, *preset);
    brush_size->setValue(preset->size);
    brush_opacity->set_opacity(OpacityValue::from_percent(preset->opacity));
    brush_flow->setValue(preset->flow);
    brush_softness->setValue(preset->softness);
    brush_airbrush->setChecked(preset->build_up);
    save_tool_settings();
    refresh_document_info();
    statusBar()->showMessage(tr("Brush preset: %1").arg(brush_preset_display_name(*preset)));
  });

  (void)brush_automation_library();
  refresh_automation_brush_presets();
  register_retranslation([this] { refresh_automation_brush_presets(); });

  add_option_separator({CanvasTool::PatternStamp});
  auto* pattern_label = add_option_label(QT_TR_NOOP("Pattern:"), {CanvasTool::PatternStamp});
  bind_widget_text(pattern_label, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Pattern:"));
  pattern_stamp_pattern_combo_ = new QComboBox(toolbar);
  pattern_stamp_pattern_combo_->setObjectName(QStringLiteral("patternStampPatternCombo"));
  pattern_stamp_pattern_combo_->setIconSize(QSize(18, 18));
  pattern_stamp_pattern_combo_->setMinimumWidth(ui_text_length(150));
  use_scrolling_list_popup(*pattern_stamp_pattern_combo_);
  register_retranslation([this] { refresh_pattern_stamp_pattern_combo(); });
  // The list fills when the startup pattern preload lands; using it before then loads it now.
  new FirstUseHook(pattern_stamp_pattern_combo_, [this] { (void)pattern_library(); });
  add_option_widget(pattern_stamp_pattern_combo_, {CanvasTool::PatternStamp});
  connect(pattern_stamp_pattern_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (pattern_stamp_pattern_combo_ == nullptr || index < 0) {
      return;
    }
    current_pattern_stamp_pattern_id_ = pattern_stamp_pattern_combo_->itemData(index).toString();
    apply_pattern_stamp_settings_to_canvas(canvas_);
    schedule_save_tool_settings();
  });

  auto* manage_patterns = new QPushButton(toolbar);
  manage_patterns->setObjectName(QStringLiteral("patternStampManageButton"));
  manage_patterns->setText(tr("Manage..."));
  bind_widget_text(manage_patterns, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Manage..."));
  bind_tooltip(manage_patterns, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Import or manage patterns"));
  add_option_widget(manage_patterns, {CanvasTool::PatternStamp});
  connect(manage_patterns, &QPushButton::clicked, this, [this] { open_pattern_manager(); });

  pattern_stamp_aligned_check_ = new CheckGlyphBox(tr("Aligned"), toolbar);

  bind_widget_text(pattern_stamp_aligned_check_, QT_TR_NOOP("Aligned"));
  pattern_stamp_aligned_check_->setObjectName(QStringLiteral("patternStampAlignedCheck"));
  pattern_stamp_aligned_check_->setChecked(current_pattern_stamp_aligned_);
  bind_tooltip(pattern_stamp_aligned_check_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Keep pattern alignment continuous across strokes"));
  add_option_separator({CanvasTool::PatternStamp});
  add_option_widget(pattern_stamp_aligned_check_, {CanvasTool::PatternStamp});
  connect(pattern_stamp_aligned_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_pattern_stamp_aligned_ = checked;
    apply_pattern_stamp_settings_to_canvas(canvas_);
    save_tool_settings();
  });

  // Mode sits first, as on the shape tools (GitHub issue 580): Pixels paints the layer,
  // Fill Layer makes a Gradient Fill layer or rewrites the active one.
  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Gradient});
  gradient_mode_combo_ = new QComboBox(toolbar);
  gradient_mode_combo_->setObjectName(QStringLiteral("gradientModeCombo"));
  gradient_mode_combo_->addItem(tr("Pixels"), static_cast<int>(GradientToolMode::Pixels));
  gradient_mode_combo_->addItem(tr("Fill Layer"), static_cast<int>(GradientToolMode::FillLayer));
  gradient_mode_combo_->setFixedWidth(ui_text_length(86));
  use_scrolling_list_popup(*gradient_mode_combo_, 2);
  bind_tooltip(gradient_mode_combo_,
               QT_TR_NOOP("What a drag makes: painted pixels, or a Gradient Fill layer (a new one, or the "
                          "selected Gradient Fill layer redrawn)"));
  add_option_widget(gradient_mode_combo_, {CanvasTool::Gradient});
  add_option_separator({CanvasTool::Gradient});
  QPointer<QComboBox> gradient_mode_combo(gradient_mode_combo_);
  register_retranslation([gradient_mode_combo] {
    if (gradient_mode_combo == nullptr || gradient_mode_combo->count() < 2) {
      return;
    }
    const QSignalBlocker blocker(gradient_mode_combo);
    // MainWindow::tr: "Pixels" exists in the QObject context with another meaning.
    gradient_mode_combo->setItemText(0, MainWindow::tr("Pixels"));
    gradient_mode_combo->setItemText(1, MainWindow::tr("Fill Layer"));
  });
  connect(gradient_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (canvas_ == nullptr || gradient_mode_combo_ == nullptr || index < 0) {
      return;
    }
    canvas_->set_gradient_tool_mode(static_cast<GradientToolMode>(gradient_mode_combo_->itemData(index).toInt()));
    save_tool_settings();
  });

  // Style (GitHub issue 610): the Gradient Fill dialog's five styles in its order. Like the
  // Mode list, it opens as a list below the box, never as a menu with the current row over it.
  add_option_label(QT_TR_NOOP("Style:"), {CanvasTool::Gradient});
  gradient_method_combo_ = new QComboBox(toolbar);
  gradient_method_combo_->setObjectName(QStringLiteral("gradientMethodCombo"));
  static constexpr std::array<std::pair<const char*, GradientMethod>, 5> kGradientStyles{{
      {QT_TR_NOOP("Linear"), GradientMethod::Linear},
      {QT_TR_NOOP("Radial"), GradientMethod::Radial},
      {QT_TR_NOOP("Angle"), GradientMethod::Angle},
      {QT_TR_NOOP("Reflected"), GradientMethod::Reflected},
      {QT_TR_NOOP("Diamond"), GradientMethod::Diamond},
  }};
  for (const auto& [name, method] : kGradientStyles) {
    gradient_method_combo_->addItem(tr(name), static_cast<int>(method));
  }
  gradient_method_combo_->setFixedWidth(ui_text_length(86));
  use_scrolling_list_popup(*gradient_method_combo_, static_cast<int>(kGradientStyles.size()));
  add_option_widget(gradient_method_combo_, {CanvasTool::Gradient});
  add_option_separator({CanvasTool::Gradient});
  QPointer<QComboBox> gradient_method_combo(gradient_method_combo_);
  register_retranslation([gradient_method_combo] {
    if (gradient_method_combo == nullptr || gradient_method_combo->count() < static_cast<int>(kGradientStyles.size())) {
      return;
    }
    const QSignalBlocker blocker(gradient_method_combo);
    for (int index = 0; index < static_cast<int>(kGradientStyles.size()); ++index) {
      gradient_method_combo->setItemText(
          index, QCoreApplication::translate(kMainWindowTranslationContext,
                                             kGradientStyles[static_cast<std::size_t>(index)].first));
    }
  });

  add_option_label(QT_TR_NOOP("Opacity:"), {CanvasTool::Gradient});
  gradient_opacity_spin_ = new QSpinBox(toolbar);
  gradient_opacity_spin_->setObjectName(QStringLiteral("gradientOpacitySpin"));
  gradient_opacity_spin_->setRange(0, 100);
  gradient_opacity_spin_->setValue(canvas_defaults->gradient_opacity());
  gradient_opacity_spin_->setSuffix(percent_suffix());
  configure_toolbar_spinbox(gradient_opacity_spin_, 52);
  add_option_widget(gradient_opacity_spin_, {CanvasTool::Gradient});
  gradient_opacity_slider_ = new QSlider(Qt::Horizontal, toolbar);
  gradient_opacity_slider_->setObjectName(QStringLiteral("gradientOpacitySlider"));
  gradient_opacity_slider_->setProperty(kOptionsBarCollapsibleProperty, true);
  gradient_opacity_slider_->setRange(0, 100);
  gradient_opacity_slider_->setValue(canvas_defaults->gradient_opacity());
  gradient_opacity_slider_->setFixedWidth(110);
  bind_tooltip(gradient_opacity_slider_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Gradient opacity"));
  add_option_widget(gradient_opacity_slider_, {CanvasTool::Gradient});
  gradient_reverse_check_ = new CheckGlyphBox(tr("Reverse"), toolbar);
  gradient_reverse_check_->setObjectName(QStringLiteral("gradientReverseCheck"));
  gradient_reverse_check_->setChecked(canvas_defaults->gradient_reverse());
  add_option_separator({CanvasTool::Gradient});
  add_option_widget(gradient_reverse_check_, {CanvasTool::Gradient});
  gradient_preview_button_ = new QPushButton(toolbar);
  gradient_preview_button_->setObjectName(QStringLiteral("gradientPreviewButton"));
  bind_tooltip(gradient_preview_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Gradient preview"));
  add_option_separator({CanvasTool::Gradient});
  add_option_widget(gradient_preview_button_, {CanvasTool::Gradient});
  gradient_presets_button_ = new QPushButton(toolbar);
  gradient_presets_button_->setObjectName(QStringLiteral("gradientPresetsButton"));
  gradient_presets_button_->setText(tr("Presets"));
  bind_widget_text(gradient_presets_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Presets"));
  bind_tooltip(gradient_presets_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Choose a gradient preset"));
  add_option_widget(gradient_presets_button_, {CanvasTool::Gradient});
  gradient_edit_stops_button_ = new QPushButton(tr("Edit Stops..."), toolbar);
  gradient_edit_stops_button_->setObjectName(QStringLiteral("gradientEditStopsButton"));
  add_option_widget(gradient_edit_stops_button_, {CanvasTool::Gradient});
  refresh_gradient_controls_from_canvas();
  connect(gradient_method_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (canvas_ == nullptr || gradient_method_combo_ == nullptr || index < 0) {
      return;
    }
    canvas_->set_gradient_method(static_cast<GradientMethod>(gradient_method_combo_->itemData(index).toInt()));
    save_tool_settings();
    refresh_document_info();
  });
  connect(gradient_opacity_spin_, &QSpinBox::valueChanged, gradient_opacity_slider_, &QSlider::setValue);
  connect(gradient_opacity_slider_, &QSlider::valueChanged, gradient_opacity_spin_, &QSpinBox::setValue);
  connect(gradient_opacity_spin_, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_gradient_opacity(value);
      refresh_gradient_controls_from_canvas();
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  connect(gradient_reverse_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_gradient_reverse(checked);
      refresh_gradient_controls_from_canvas();
      save_tool_settings();
      refresh_document_info();
    }
  });
  connect(gradient_preview_button_, &QPushButton::clicked, this, [this] { edit_gradient_stops(); });
  connect(gradient_presets_button_, &QPushButton::clicked, this, [this] { choose_gradient_preset(); });
  connect(gradient_edit_stops_button_, &QPushButton::clicked, this, [this] { edit_gradient_stops(); });

  add_option_separator({CanvasTool::Healing});
  add_option_label(QT_TR_NOOP("Diffusion:"), {CanvasTool::Healing});
  auto* healing_diffusion = new QSpinBox(toolbar);
  healing_diffusion->setObjectName(QStringLiteral("healingDiffusionSpin"));
  healing_diffusion->setRange(1, 7);
  healing_diffusion->setValue(current_healing_diffusion_);
  bind_tooltip(healing_diffusion, QT_TR_NOOP("Lower values preserve fine texture; higher values adapt more quickly"));
  configure_toolbar_spinbox(healing_diffusion, 42);
  add_option_widget(healing_diffusion, {CanvasTool::Healing});
  connect(healing_diffusion, &QSpinBox::valueChanged, this, [this](int value) {
    current_healing_diffusion_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_healing_diffusion(value);
      save_tool_settings();
    }
  });

  add_option_separator({CanvasTool::Clone, CanvasTool::Healing});
  clone_aligned_check_ = new CheckGlyphBox(tr("Aligned"), toolbar);
  clone_aligned_check_->setObjectName(QStringLiteral("cloneAlignedCheck"));
  clone_aligned_check_->setChecked(canvas_defaults->clone_aligned());
  bind_tooltip(clone_aligned_check_, QT_TR_NOOP("Keep sample source offset aligned across strokes"));
  add_option_widget(clone_aligned_check_, {CanvasTool::Clone, CanvasTool::Healing});
  connect(clone_aligned_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_clone_aligned(checked);
      save_tool_settings();
      refresh_clone_source_panel();
    }
  });
  // Clone source settings (GitHub issue 424): the slots, offset, scale and rotation and
  // the overlay, in a popup on a gear button (rule 8) after Aligned. Show Overlay lives only
  // there: on the bar it wrapped the Healing Brush row at 1366 px (GitHub issue 458).
  clone_source_options_button_ = new QToolButton(toolbar);
  clone_source_options_button_->setObjectName(QStringLiteral("cloneSourceOptionsButton"));
  make_options_menu_button(clone_source_options_button_);
  bind_tooltip(clone_source_options_button_,
               QT_TR_NOOP("Clone source settings: sources, offset, scale, rotation, flip and overlay"));
  {
    clone_source_menu_ = new QMenu(clone_source_options_button_);
    clone_source_menu_->setObjectName(QStringLiteral("cloneSourceMenu"));
    clone_source_panel_ = new CloneSourcePanel(clone_source_menu_);
    auto* panel_action = new QWidgetAction(clone_source_menu_);
    panel_action->setDefaultWidget(clone_source_panel_);
    clone_source_menu_->addAction(panel_action);
    connect(clone_source_menu_, &QMenu::aboutToShow, this, [this] { refresh_clone_source_panel(); });
    connect(clone_source_panel_, &CloneSourcePanel::slot_picked, this, [this](int slot) {
      if (canvas_ != nullptr) {
        canvas_->set_clone_source_slot(slot);
      }
      refresh_clone_source_panel();
    });
    connect(clone_source_panel_, &CloneSourcePanel::clear_source_requested, this, [this](int slot) {
      // The panel shows the canvas's active slot, so this clears the one it named.
      if (canvas_ != nullptr && canvas_->clone_source_slot() == slot) {
        canvas_->clear_clone_source();
      }
      refresh_clone_source_panel();
    });
    connect(clone_source_panel_, &CloneSourcePanel::offset_edited, this, [this](QPoint offset) {
      if (canvas_ != nullptr) {
        canvas_->set_clone_source_offset(offset);
      }
      refresh_clone_source_panel();
    });
    connect(clone_source_panel_, &CloneSourcePanel::transform_edited, this,
            [this](patchy::CloneSourceTransform transform) {
              if (canvas_ != nullptr) {
                canvas_->set_clone_source_transform(transform);
              }
              refresh_clone_source_panel();
            });
    connect(clone_source_panel_, &CloneSourcePanel::overlay_edited, this,
            [this](bool shown, int opacity) { apply_clone_overlay_settings(shown, opacity); });
    clone_source_options_button_->setMenu(clone_source_menu_);
  }
  add_option_widget(clone_source_options_button_, {CanvasTool::Clone, CanvasTool::Healing});

  add_option_label(QT_TR_NOOP("Patch:"), {CanvasTool::PatchTool});
  patch_mode_combo_ = new QComboBox(toolbar);
  patch_mode_combo_->setObjectName(QStringLiteral("patchModeCombo"));
  patch_mode_combo_->addItem(tr("Source"), static_cast<int>(CanvasWidget::PatchToolMode::Source));
  patch_mode_combo_->addItem(tr("Destination"), static_cast<int>(CanvasWidget::PatchToolMode::Destination));
  patch_mode_combo_->setCurrentIndex(std::max(
      0, patch_mode_combo_->findData(static_cast<int>(canvas_defaults->patch_tool_mode()))));
  patch_mode_combo_->setFixedWidth(ui_text_length(104));
  bind_tooltip(patch_mode_combo_, QT_TR_NOOP("Source heals the dragged-from region; Destination copies it onto the drop point"));
  {
    QPointer<QComboBox> patch_mode_combo(patch_mode_combo_);
    register_retranslation([patch_mode_combo] {
      if (patch_mode_combo == nullptr || patch_mode_combo->count() < 2) {
        return;
      }
      QSignalBlocker blocker(patch_mode_combo);
      patch_mode_combo->setItemText(0, QObject::tr("Source"));
      patch_mode_combo->setItemText(1, QObject::tr("Destination"));
    });
  }
  add_option_widget(patch_mode_combo_, {CanvasTool::PatchTool});
  connect(patch_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || patch_mode_combo_ == nullptr) {
      return;
    }
    if (canvas_ != nullptr) {
      canvas_->set_patch_tool_mode(
          static_cast<CanvasWidget::PatchToolMode>(patch_mode_combo_->itemData(index).toInt()));
      save_tool_settings();
    }
  });

  patch_transparent_check_ = new CheckGlyphBox(tr("Transparent"), toolbar);
  patch_transparent_check_->setObjectName(QStringLiteral("patchTransparentCheck"));
  patch_transparent_check_->setChecked(canvas_defaults->patch_tool_transparent());
  bind_tooltip(patch_transparent_check_, QT_TR_NOOP("Keep the region and add only the sampled texture instead of replacing it; clearest when the "
         "source has distinct marks over a plain background"));
  add_option_separator({CanvasTool::PatchTool});
  add_option_widget(patch_transparent_check_, {CanvasTool::PatchTool});
  connect(patch_transparent_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_patch_tool_transparent(checked);
      save_tool_settings();
    }
  });

  // Sample (GitHub issue 382): which layers the retouch tools read. Item data is the
  // settings token; the texts are the Pick tool's Sample texts.
  const std::initializer_list<CanvasTool> retouch_tools{CanvasTool::Clone, CanvasTool::Healing,
                                                        CanvasTool::SpotHealing, CanvasTool::PatchTool,
                                                        CanvasTool::ContentAwareMove};
  add_option_separator({CanvasTool::Clone, CanvasTool::Healing, CanvasTool::SpotHealing, CanvasTool::PatchTool,
                        CanvasTool::ContentAwareMove});
  add_option_label(QT_TR_NOOP("Sample:"), retouch_tools);
  retouch_sample_layers_combo_ = new QComboBox(toolbar);
  retouch_sample_layers_combo_->setObjectName(QStringLiteral("retouchSampleLayersCombo"));
  const auto retouch_sample_text = [](SampleLayers mode) {
    static constexpr std::array<const char*, 3> kRetouchSampleTexts{
        QT_TR_NOOP("Current Layer"), QT_TR_NOOP("Current & Below"), QT_TR_NOOP("All Layers")};
    return QCoreApplication::translate(kMainWindowTranslationContext,
                                       kRetouchSampleTexts[static_cast<std::size_t>(mode)]);
  };
  for (const auto mode : {SampleLayers::CurrentLayer, SampleLayers::CurrentAndBelow, SampleLayers::AllLayers}) {
    retouch_sample_layers_combo_->addItem(retouch_sample_text(mode), QString::fromLatin1(sample_layers_token(mode)));
  }
  retouch_sample_layers_combo_->setCurrentIndex(std::max(
      0, retouch_sample_layers_combo_->findData(
             QString::fromLatin1(sample_layers_token(canvas_defaults->retouch_sample_layers())))));
  bind_tooltip(retouch_sample_layers_combo_,
               QT_TR_NOOP("Which layers the tool reads: the active layer, it and the layers below (heal on an "
                          "empty layer above the image), or the merged image"));
  add_option_widget(retouch_sample_layers_combo_, retouch_tools);
  connect(retouch_sample_layers_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || retouch_sample_layers_combo_ == nullptr || canvas_ == nullptr) {
      return;
    }
    canvas_->set_retouch_sample_layers(sample_layers_from_settings(
        retouch_sample_layers_combo_->itemData(index).toString().toStdString(), std::nullopt));
    sync_retouch_sample_controls_from_canvas();
    save_tool_settings();
  });
  // Ignore Adjustment Layers (GitHub issue 383): only the composite choices read it.
  retouch_ignore_adjustments_check_ = new CheckGlyphBox(tr("Ignore Adjustment Layers"), toolbar);
  retouch_ignore_adjustments_check_->setObjectName(QStringLiteral("retouchIgnoreAdjustmentsCheck"));
  retouch_ignore_adjustments_check_->setChecked(canvas_defaults->retouch_ignore_adjustments());
  retouch_ignore_adjustments_check_->setEnabled(canvas_defaults->retouch_sample_layers() !=
                                                SampleLayers::CurrentLayer);
  bind_tooltip(retouch_ignore_adjustments_check_,
               QT_TR_NOOP("Leave adjustment layers out of the sampled image, so an adjustment above the "
                          "retouched layer is not applied twice"));
  add_option_widget(retouch_ignore_adjustments_check_, retouch_tools);
  connect(retouch_ignore_adjustments_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_retouch_ignore_adjustments(checked);
      save_tool_settings();
    }
  });
  {
    QPointer<QComboBox> retouch_combo(retouch_sample_layers_combo_);
    register_retranslation([retouch_combo, retouch_sample_text] {
      if (retouch_combo == nullptr) {
        return;
      }
      const QSignalBlocker blocker(retouch_combo);
      for (int index = 0; index < retouch_combo->count(); ++index) {
        const auto token = retouch_combo->itemData(index).toString().toStdString();
        retouch_combo->setItemText(index, retouch_sample_text(sample_layers_from_settings(token, std::nullopt)));
      }
    });
  }

  add_option_separator({CanvasTool::PatchTool});
  // Patch tool: Remove Object heals the drawn selection automatically, the
  // same command as Edit > Remove Object and the Enter key.
  patch_remove_object_button_ = new QPushButton(tr("Remove Object"), toolbar);
  patch_remove_object_button_->setObjectName(QStringLiteral("patchRemoveObjectButton"));
  bind_widget_text(patch_remove_object_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Remove Object"));
  bind_tooltip(patch_remove_object_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                 "Fill the selection from its surroundings with the content-aware search (Enter)"));
  add_option_widget(patch_remove_object_button_, {CanvasTool::PatchTool});
  connect(patch_remove_object_button_, &QPushButton::clicked, this, [this] {
    if (remove_object_action_ != nullptr) {
      remove_object_action_->trigger();
    }
  });

  // Color Replacement (canvas_widget_color_replace.cpp, GitHub issue 720): which color is
  // replaced and which matching pixels, then how close a match must be. Mode sits after Size.
  {
    struct Choice {
      const char* source;
      int value;
    };
    // A combo whose items are MainWindow strings, retranslated in place; item data is the enum value.
    const auto add_choice_combo = [&](const char* label, const char* object_name, const char* tooltip,
                                      std::initializer_list<Choice> choices, int current,
                                      CanvasTool tool = CanvasTool::ColorReplace) {
      add_option_label(label, {tool});
      auto* combo = new QComboBox(toolbar);
      combo->setObjectName(QString::fromLatin1(object_name));
      const std::vector<Choice> items(choices);
      for (const auto& choice : items) {
        combo->addItem(tr(choice.source), choice.value);
      }
      combo->setCurrentIndex(std::max(0, combo->findData(current)));
      bind_tooltip(combo, tooltip);
      add_option_widget(combo, {tool});
      QPointer<QComboBox> guarded(combo);
      register_retranslation([guarded, items] {
        if (guarded == nullptr) {
          return;
        }
        const QSignalBlocker blocker(guarded);
        for (int index = 0; index < guarded->count() && index < static_cast<int>(items.size()); ++index) {
          guarded->setItemText(index, MainWindow::tr(items[static_cast<std::size_t>(index)].source));
        }
      });
      return combo;
    };
    add_option_separator({CanvasTool::ColorReplace});
    color_replace_sampling_combo_ = add_choice_combo(
        QT_TR_NOOP("Sampling:"), "colorReplaceSamplingCombo",
        QT_TR_NOOP("The color that gets replaced: Continuous takes the color under the pointer as you drag, Once "
                   "the color where the stroke starts, Background Swatch the background color"),
        {{QT_TR_NOOP("Continuous"), static_cast<int>(patchy::ColorReplaceSampling::Continuous)},
         {QT_TR_NOOP("Once"), static_cast<int>(patchy::ColorReplaceSampling::Once)},
         {QT_TR_NOOP("Background Swatch"), static_cast<int>(patchy::ColorReplaceSampling::BackgroundSwatch)}},
        static_cast<int>(current_color_replace_sampling_));
    connect(color_replace_sampling_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
      if (index < 0 || color_replace_sampling_combo_ == nullptr) {
        return;
      }
      current_color_replace_sampling_ =
          static_cast<patchy::ColorReplaceSampling>(color_replace_sampling_combo_->itemData(index).toInt());
      apply_color_replace_settings();
    });
    color_replace_limits_combo_ = add_choice_combo(
        QT_TR_NOOP("Limits:"), "colorReplaceLimitsCombo",
        QT_TR_NOOP("Which matching pixels change: Discontiguous any under the brush, Contiguous only those "
                   "connected to the pointer, Find Edges connected ones while keeping sharp edges sharp"),
        {{QT_TR_NOOP("Discontiguous"), static_cast<int>(patchy::ColorReplaceLimits::Discontiguous)},
         {QT_TR_NOOP("Contiguous"), static_cast<int>(patchy::ColorReplaceLimits::Contiguous)},
         {QT_TR_NOOP("Find Edges"), static_cast<int>(patchy::ColorReplaceLimits::FindEdges)}},
        static_cast<int>(current_color_replace_options_.limits));
    connect(color_replace_limits_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
      if (index < 0 || color_replace_limits_combo_ == nullptr) {
        return;
      }
      current_color_replace_options_.limits =
          static_cast<patchy::ColorReplaceLimits>(color_replace_limits_combo_->itemData(index).toInt());
      apply_color_replace_settings();
    });
    add_option_separator({CanvasTool::ColorReplace});
    add_option_label(QT_TR_NOOP("Tolerance:"), {CanvasTool::ColorReplace});
    color_replace_tolerance_spin_ = new QSpinBox(toolbar);
    color_replace_tolerance_spin_->setObjectName(QStringLiteral("colorReplaceToleranceSpin"));
    color_replace_tolerance_spin_->setRange(patchy::kMinColorReplaceTolerance, patchy::kMaxColorReplaceTolerance);
    color_replace_tolerance_spin_->setValue(current_color_replace_options_.tolerance);
    color_replace_tolerance_spin_->setSuffix(percent_suffix());
    configure_toolbar_spinbox(color_replace_tolerance_spin_, 52);
    bind_tooltip(color_replace_tolerance_spin_,
                 QT_TR_NOOP("How close a color must be to the sampled color to be replaced; 0% replaces exact "
                            "matches only"));
    add_option_widget(color_replace_tolerance_spin_, {CanvasTool::ColorReplace});
    connect(color_replace_tolerance_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      current_color_replace_options_.tolerance = value;
      apply_color_replace_settings();
    });
    color_replace_anti_alias_check_ = new CheckGlyphBox(tr("Anti-alias"), toolbar);
    bind_widget_text(color_replace_anti_alias_check_, QT_TR_NOOP("Anti-alias"));
    color_replace_anti_alias_check_->setObjectName(QStringLiteral("colorReplaceAntiAliasCheck"));
    color_replace_anti_alias_check_->setChecked(current_color_replace_options_.anti_alias);
    bind_tooltip(color_replace_anti_alias_check_, QT_TR_NOOP("Soften the edge of the replaced area"));
    add_option_widget(color_replace_anti_alias_check_, {CanvasTool::ColorReplace});
    connect(color_replace_anti_alias_check_, &QCheckBox::toggled, this, [this](bool checked) {
      current_color_replace_options_.anti_alias = checked;
      apply_color_replace_settings();
    });

    // Background Eraser (canvas_widget_erasers.cpp, GitHub issue 727): the same Sampling and
    // Limits choices and the same Tolerance scale, with its own values and settings keys.
    add_option_separator({CanvasTool::BackgroundEraser});
    background_eraser_sampling_combo_ = add_choice_combo(
        QT_TR_NOOP("Sampling:"), "backgroundEraserSamplingCombo",
        QT_TR_NOOP("The color that gets erased: Continuous takes the color under the pointer as you drag, Once "
                   "the color where the stroke starts, Background Swatch the background color"),
        {{QT_TR_NOOP("Continuous"), static_cast<int>(patchy::ColorMatchSampling::Continuous)},
         {QT_TR_NOOP("Once"), static_cast<int>(patchy::ColorMatchSampling::Once)},
         {QT_TR_NOOP("Background Swatch"), static_cast<int>(patchy::ColorMatchSampling::BackgroundSwatch)}},
        static_cast<int>(current_background_eraser_sampling_), CanvasTool::BackgroundEraser);
    connect(background_eraser_sampling_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
      if (index < 0 || background_eraser_sampling_combo_ == nullptr) {
        return;
      }
      current_background_eraser_sampling_ =
          static_cast<patchy::ColorMatchSampling>(background_eraser_sampling_combo_->itemData(index).toInt());
      apply_eraser_tool_settings();
    });
    background_eraser_limits_combo_ = add_choice_combo(
        QT_TR_NOOP("Limits:"), "backgroundEraserLimitsCombo",
        QT_TR_NOOP("Which matching pixels are erased: Discontiguous any under the brush, Contiguous only those "
                   "connected to the pointer, Find Edges connected ones while keeping sharp edges sharp"),
        {{QT_TR_NOOP("Discontiguous"), static_cast<int>(patchy::ColorMatchLimits::Discontiguous)},
         {QT_TR_NOOP("Contiguous"), static_cast<int>(patchy::ColorMatchLimits::Contiguous)},
         {QT_TR_NOOP("Find Edges"), static_cast<int>(patchy::ColorMatchLimits::FindEdges)}},
        static_cast<int>(current_background_eraser_options_.limits), CanvasTool::BackgroundEraser);
    connect(background_eraser_limits_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
      if (index < 0 || background_eraser_limits_combo_ == nullptr) {
        return;
      }
      current_background_eraser_options_.limits =
          static_cast<patchy::ColorMatchLimits>(background_eraser_limits_combo_->itemData(index).toInt());
      apply_eraser_tool_settings();
    });
    add_option_separator({CanvasTool::BackgroundEraser});
    add_option_label(QT_TR_NOOP("Tolerance:"), {CanvasTool::BackgroundEraser});
    background_eraser_tolerance_spin_ = new QSpinBox(toolbar);
    background_eraser_tolerance_spin_->setObjectName(QStringLiteral("backgroundEraserToleranceSpin"));
    background_eraser_tolerance_spin_->setRange(patchy::kMinColorMatchTolerance, patchy::kMaxColorMatchTolerance);
    background_eraser_tolerance_spin_->setValue(current_background_eraser_options_.tolerance);
    background_eraser_tolerance_spin_->setSuffix(percent_suffix());
    configure_toolbar_spinbox(background_eraser_tolerance_spin_, 52);
    bind_tooltip(background_eraser_tolerance_spin_,
                 QT_TR_NOOP("How close a color must be to the sampled color to be erased; 0% erases exact "
                            "matches only"));
    add_option_widget(background_eraser_tolerance_spin_, {CanvasTool::BackgroundEraser});
    connect(background_eraser_tolerance_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      current_background_eraser_options_.tolerance = value;
      apply_eraser_tool_settings();
    });
    // Protect Foreground Color (GitHub issue 727 follow-up): pixels closer to the foreground
    // color than to the sampled color are left alone; Alt+click picks that color in the tool.
    add_option_separator({CanvasTool::BackgroundEraser});
    background_eraser_protect_foreground_check_ = new CheckGlyphBox(tr("Protect Foreground Color"), toolbar);
    bind_widget_text(background_eraser_protect_foreground_check_, QT_TR_NOOP("Protect Foreground Color"));
    background_eraser_protect_foreground_check_->setObjectName(
        QStringLiteral("backgroundEraserProtectForegroundCheck"));
    background_eraser_protect_foreground_check_->setChecked(current_background_eraser_options_.protect_foreground);
    {
      // %ALT% names Option on macOS (resolve_modifier_names), so the tooltip is set by a
      // callback rather than bound.
      QPointer<QCheckBox> guarded(background_eraser_protect_foreground_check_);
      const auto apply_tooltip = [guarded] {
        if (guarded != nullptr) {
          guarded->setToolTip(resolve_modifier_names(
              tr("Keep pixels that are closer to the foreground color than to the erased color. "
                 "%ALT%+click picks the foreground color from the image")));
        }
      };
      apply_tooltip();
      register_retranslation(apply_tooltip);
    }
    add_option_widget(background_eraser_protect_foreground_check_, {CanvasTool::BackgroundEraser});
    connect(background_eraser_protect_foreground_check_, &QCheckBox::toggled, this, [this](bool checked) {
      current_background_eraser_options_.protect_foreground = checked;
      apply_eraser_tool_settings();
    });

    // Magic Eraser (core magic_erase): the Fill tool's Tolerance and Contiguous on the Magic
    // Wand's 0..255 scale, then how the edge and the sampled layers are treated, then Opacity.
    add_option_label(QT_TR_NOOP("Tolerance:"), {CanvasTool::MagicEraser});
    magic_eraser_tolerance_spin_ = new QSpinBox(toolbar);
    magic_eraser_tolerance_spin_->setObjectName(QStringLiteral("magicEraserToleranceSpin"));
    magic_eraser_tolerance_spin_->setRange(0, 255);
    magic_eraser_tolerance_spin_->setValue(current_magic_eraser_options_.tolerance);
    configure_toolbar_spinbox(magic_eraser_tolerance_spin_, 46);
    bind_tooltip(magic_eraser_tolerance_spin_,
                 QT_TR_NOOP("How far a pixel's color may differ from the clicked color and still be erased"));
    add_option_widget(magic_eraser_tolerance_spin_, {CanvasTool::MagicEraser});
    connect(magic_eraser_tolerance_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      current_magic_eraser_options_.tolerance = value;
      apply_eraser_tool_settings();
    });
    add_option_separator({CanvasTool::MagicEraser});
    const auto add_magic_eraser_check = [&](const char* text, const char* object_name, const char* tooltip,
                                            bool MagicEraserOptions::* field) {
      auto* check = new CheckGlyphBox(tr(text), toolbar);
      bind_widget_text(check, text);
      check->setObjectName(QString::fromLatin1(object_name));
      check->setChecked(current_magic_eraser_options_.*field);
      bind_tooltip(check, tooltip);
      add_option_widget(check, {CanvasTool::MagicEraser});
      connect(check, &QCheckBox::toggled, this, [this, field](bool checked) {
        current_magic_eraser_options_.*field = checked;
        apply_eraser_tool_settings();
      });
      return check;
    };
    magic_eraser_anti_alias_check_ =
        add_magic_eraser_check(QT_TR_NOOP("Anti-alias"), "magicEraserAntiAliasCheck",
                               QT_TR_NOOP("Soften the edge of the erased area"), &MagicEraserOptions::anti_alias);
    magic_eraser_contiguous_check_ =
        add_magic_eraser_check(QT_TR_NOOP("Contiguous"), "magicEraserContiguousCheck",
                               QT_TR_NOOP("Limit the erase to pixels connected to the click"),
                               &MagicEraserOptions::contiguous);
    magic_eraser_sample_all_layers_check_ = add_magic_eraser_check(
        QT_TR_NOOP("Sample All Layers"), "magicEraserSampleAllLayersCheck",
        QT_TR_NOOP("Find the area to erase in the whole image instead of the active layer alone"),
        &MagicEraserOptions::sample_all_layers);
    add_option_separator({CanvasTool::MagicEraser});
    add_option_label(QT_TR_NOOP("Opacity:"), {CanvasTool::MagicEraser});
    magic_eraser_opacity_spin_ = new QSpinBox(toolbar);
    magic_eraser_opacity_spin_->setObjectName(QStringLiteral("magicEraserOpacitySpin"));
    magic_eraser_opacity_spin_->setRange(0, 100);  // 0% erases nothing, as the Fill tool's 0% fills nothing
    magic_eraser_opacity_spin_->setValue(current_magic_eraser_options_.opacity);
    magic_eraser_opacity_spin_->setSuffix(percent_suffix());
    configure_toolbar_spinbox(magic_eraser_opacity_spin_, 52);
    add_option_widget(magic_eraser_opacity_spin_, {CanvasTool::MagicEraser});
    magic_eraser_opacity_slider_ = new QSlider(Qt::Horizontal, toolbar);
    magic_eraser_opacity_slider_->setObjectName(QStringLiteral("magicEraserOpacitySlider"));
    magic_eraser_opacity_slider_->setProperty(kOptionsBarCollapsibleProperty, true);
    magic_eraser_opacity_slider_->setRange(0, 100);
    magic_eraser_opacity_slider_->setValue(current_magic_eraser_options_.opacity);
    magic_eraser_opacity_slider_->setFixedWidth(120);
    add_option_widget(magic_eraser_opacity_slider_, {CanvasTool::MagicEraser});
    connect(magic_eraser_opacity_spin_, &QSpinBox::valueChanged, magic_eraser_opacity_slider_, &QSlider::setValue);
    connect(magic_eraser_opacity_slider_, &QSlider::valueChanged, magic_eraser_opacity_spin_, &QSpinBox::setValue);
    connect(magic_eraser_opacity_spin_, &QSpinBox::valueChanged, this, [this](int value) {
      current_magic_eraser_options_.opacity = value;
      apply_eraser_tool_settings();
    });
  }

  // Red Eye (canvas_widget_red_eye.cpp): Pupil Size and Darken Amount, a spin box and a
  // slider each like the Fill tool's Opacity.
  const auto add_red_eye_percent = [&](const char* label, const char* spin_name, const char* slider_name,
                                       const char* tooltip, int value, QSpinBox*& spin_out, QSlider*& slider_out,
                                       void (MainWindow::*apply)(int)) {
    add_option_label(label, {CanvasTool::RedEye});
    auto* spin = new QSpinBox(toolbar);
    spin->setObjectName(QString::fromLatin1(spin_name));
    spin->setRange(1, 100);
    spin->setValue(value);
    spin->setSuffix(percent_suffix());
    configure_toolbar_spinbox(spin, 52);
    bind_tooltip(spin, tooltip);
    add_option_widget(spin, {CanvasTool::RedEye});
    auto* slider = new QSlider(Qt::Horizontal, toolbar);
    slider->setObjectName(QString::fromLatin1(slider_name));
    slider->setProperty(kOptionsBarCollapsibleProperty, true);
    slider->setRange(1, 100);
    slider->setValue(value);
    slider->setFixedWidth(110);
    bind_tooltip(slider, tooltip);
    add_option_widget(slider, {CanvasTool::RedEye});
    connect(spin, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    connect(slider, &QSlider::valueChanged, spin, &QSpinBox::setValue);
    connect(spin, &QSpinBox::valueChanged, this, apply);
    spin_out = spin;
    slider_out = slider;
  };
  add_red_eye_percent(QT_TR_NOOP("Pupil Size:"), "redEyePupilSizeSpin", "redEyePupilSizeSlider",
                      QT_TR_NOOP("Higher values take in more of the reddish rim around the pupil"),
                      current_red_eye_pupil_size_, red_eye_pupil_spin_, red_eye_pupil_slider_,
                      &MainWindow::set_red_eye_pupil_size);
  add_option_separator({CanvasTool::RedEye});
  add_red_eye_percent(QT_TR_NOOP("Darken Amount:"), "redEyeDarkenAmountSpin", "redEyeDarkenAmountSlider",
                      QT_TR_NOOP("How much darker the corrected pupil gets"), current_red_eye_darken_amount_,
                      red_eye_darken_spin_, red_eye_darken_slider_, &MainWindow::set_red_eye_darken_amount);

  add_option_separator({CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge, CanvasTool::BlurBrush,
                        CanvasTool::SharpenBrush});
  add_option_label(QT_TR_NOOP("Strength:"), {CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
                                      CanvasTool::BlurBrush, CanvasTool::SharpenBrush});
  local_adjustment_strength_spin_ = new QSpinBox(toolbar);
  local_adjustment_strength_spin_->setObjectName(QStringLiteral("localAdjustmentStrengthSpin"));
  local_adjustment_strength_spin_->setRange(1, 100);
  local_adjustment_strength_spin_->setValue(current_local_adjustment_strength_);
  local_adjustment_strength_spin_->setSuffix(percent_suffix());
  bind_tooltip(local_adjustment_strength_spin_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Maximum adjustment applied during one stroke"));
  configure_toolbar_spinbox(local_adjustment_strength_spin_, 52);
  add_option_widget(local_adjustment_strength_spin_,
                    {CanvasTool::Dodge, CanvasTool::Burn, CanvasTool::Sponge,
                     CanvasTool::BlurBrush, CanvasTool::SharpenBrush});
  connect(local_adjustment_strength_spin_, &QSpinBox::valueChanged, this, [this](int value) {
    current_local_adjustment_strength_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_local_adjustment_strength(value);
    }
    schedule_save_tool_settings();
    refresh_document_info();
  });

  add_option_label(QT_TR_NOOP("Range:"), {CanvasTool::Dodge, CanvasTool::Burn});
  local_tone_range_combo_ = new QComboBox(toolbar);
  local_tone_range_combo_->setObjectName(QStringLiteral("localToneRangeCombo"));
  local_tone_range_combo_->addItem(tr("Shadows"), static_cast<int>(CanvasWidget::LocalToneRange::Shadows));
  local_tone_range_combo_->addItem(tr("Midtones"), static_cast<int>(CanvasWidget::LocalToneRange::Midtones));
  local_tone_range_combo_->addItem(tr("Highlights"), static_cast<int>(CanvasWidget::LocalToneRange::Highlights));
  local_tone_range_combo_->setCurrentIndex(
      std::max(0, local_tone_range_combo_->findData(static_cast<int>(current_local_tone_range_))));
  local_tone_range_combo_->setFixedWidth(ui_text_length(92));
  add_option_widget(local_tone_range_combo_, {CanvasTool::Dodge, CanvasTool::Burn});
  connect(local_tone_range_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || local_tone_range_combo_ == nullptr) {
      return;
    }
    current_local_tone_range_ =
        static_cast<CanvasWidget::LocalToneRange>(local_tone_range_combo_->itemData(index).toInt());
    if (canvas_ != nullptr) {
      canvas_->set_local_tone_range(current_local_tone_range_);
    }
    save_tool_settings();
    refresh_document_info();
  });
  QPointer<QComboBox> local_tone_range_combo(local_tone_range_combo_);
  register_retranslation([local_tone_range_combo] {
    if (local_tone_range_combo == nullptr || local_tone_range_combo->count() < 3) {
      return;
    }
    const QSignalBlocker blocker(local_tone_range_combo);
    local_tone_range_combo->setItemText(
        0, QCoreApplication::translate(kMainWindowTranslationContext, "Shadows"));
    local_tone_range_combo->setItemText(
        1, QCoreApplication::translate(kMainWindowTranslationContext, "Midtones"));
    local_tone_range_combo->setItemText(
        2, QCoreApplication::translate(kMainWindowTranslationContext, "Highlights"));
  });

  local_protect_tones_check_ = new CheckGlyphBox(tr("Protect Tones"), toolbar);
  local_protect_tones_check_->setObjectName(QStringLiteral("localProtectTonesCheck"));
  local_protect_tones_check_->setChecked(current_local_protect_tones_);
  bind_tooltip(local_protect_tones_check_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Preserve local color differences while lightening or darkening"));
  bind_widget_text(local_protect_tones_check_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Protect Tones"));
  add_option_separator({CanvasTool::Dodge, CanvasTool::Burn});
  add_option_widget(local_protect_tones_check_, {CanvasTool::Dodge, CanvasTool::Burn});
  connect(local_protect_tones_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_local_protect_tones_ = checked;
    if (canvas_ != nullptr) {
      canvas_->set_local_protect_tones(checked);
    }
    save_tool_settings();
  });

  add_option_label(QT_TR_NOOP("Mode:"), {CanvasTool::Sponge});
  sponge_mode_combo_ = new QComboBox(toolbar);
  sponge_mode_combo_->setObjectName(QStringLiteral("spongeModeCombo"));
  sponge_mode_combo_->addItem(tr("Saturate"), static_cast<int>(CanvasWidget::SpongeMode::Saturate));
  sponge_mode_combo_->addItem(tr("Desaturate"), static_cast<int>(CanvasWidget::SpongeMode::Desaturate));
  sponge_mode_combo_->setCurrentIndex(
      std::max(0, sponge_mode_combo_->findData(static_cast<int>(current_sponge_mode_))));
  sponge_mode_combo_->setFixedWidth(ui_text_length(94));
  add_option_widget(sponge_mode_combo_, {CanvasTool::Sponge});
  connect(sponge_mode_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || sponge_mode_combo_ == nullptr) {
      return;
    }
    current_sponge_mode_ =
        static_cast<CanvasWidget::SpongeMode>(sponge_mode_combo_->itemData(index).toInt());
    if (canvas_ != nullptr) {
      canvas_->set_sponge_mode(current_sponge_mode_);
    }
    save_tool_settings();
    refresh_document_info();
  });
  QPointer<QComboBox> sponge_mode_combo(sponge_mode_combo_);
  register_retranslation([sponge_mode_combo] {
    if (sponge_mode_combo == nullptr || sponge_mode_combo->count() < 2) {
      return;
    }
    const QSignalBlocker blocker(sponge_mode_combo);
    sponge_mode_combo->setItemText(
        0, QCoreApplication::translate(kMainWindowTranslationContext, "Saturate"));
    sponge_mode_combo->setItemText(
        1, QCoreApplication::translate(kMainWindowTranslationContext, "Desaturate"));
  });

  sponge_vibrance_check_ = new CheckGlyphBox(tr("Vibrance"), toolbar);
  sponge_vibrance_check_->setObjectName(QStringLiteral("spongeVibranceCheck"));
  sponge_vibrance_check_->setChecked(current_sponge_vibrance_);
  bind_tooltip(sponge_vibrance_check_, QT_TR_NOOP("Reduce the adjustment on colors that are already strongly saturated"));
  bind_tooltip(sponge_vibrance_check_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Reduce the adjustment on colors that are already strongly saturated"));
  bind_widget_text(sponge_vibrance_check_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Vibrance"));
  add_option_separator({CanvasTool::Sponge});
  add_option_widget(sponge_vibrance_check_, {CanvasTool::Sponge});
  connect(sponge_vibrance_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_sponge_vibrance_ = checked;
    if (canvas_ != nullptr) {
      canvas_->set_sponge_vibrance(checked);
    }
    save_tool_settings();
  });

  quick_select_sample_all_layers_check_ = new CheckGlyphBox(tr("Sample All Layers"), toolbar);
  quick_select_sample_all_layers_check_->setObjectName(QStringLiteral("quickSelectSampleAllLayersCheck"));
  quick_select_sample_all_layers_check_->setChecked(canvas_defaults->quick_select_sample_all_layers());
  bind_tooltip(quick_select_sample_all_layers_check_, QT_TR_NOOP("Sample the merged document instead of the active layer"));
  add_option_widget(quick_select_sample_all_layers_check_, {CanvasTool::QuickSelect});
  connect(quick_select_sample_all_layers_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_quick_select_sample_all_layers(checked);
      save_tool_settings();
      refresh_document_info();
    }
  });

  quick_select_enhance_edge_check_ = new CheckGlyphBox(tr("Enhance Edge"), toolbar);
  quick_select_enhance_edge_check_->setObjectName(QStringLiteral("quickSelectEnhanceEdgeCheck"));
  quick_select_enhance_edge_check_->setChecked(canvas_defaults->quick_select_enhance_edge());
  bind_tooltip(quick_select_enhance_edge_check_, QT_TR_NOOP("Smooth the selection boundary after each stroke"));
  add_option_widget(quick_select_enhance_edge_check_, {CanvasTool::QuickSelect});
  connect(quick_select_enhance_edge_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_quick_select_enhance_edge(checked);
      save_tool_settings();
      refresh_document_info();
    }
  });

  // Object Selection (docs/ai-selection.md): what the encoder samples, plus the Select
  // Subject command, which Quick Select's bar also offers (Photoshop parity).
  object_select_sample_all_layers_check_ = new CheckGlyphBox(tr("Sample All Layers"), toolbar);
  object_select_sample_all_layers_check_->setObjectName(QStringLiteral("objectSelectSampleAllLayersCheck"));
  object_select_sample_all_layers_check_->setChecked(canvas_defaults->object_select_sample_all_layers());
  bind_tooltip(object_select_sample_all_layers_check_,
               QT_TR_NOOP("Sample the merged document instead of the active layer"));
  add_option_widget(object_select_sample_all_layers_check_, {CanvasTool::ObjectSelect});
  connect(object_select_sample_all_layers_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_object_select_sample_all_layers(checked);
      save_tool_settings();
      refresh_document_info();
    }
  });
#if !defined(Q_OS_WASM)
  // The model Object Selection runs (docs/ai-selection-models.md): the bundled Standard model,
  // or the High Quality model once downloaded. Choosing High Quality offers the download.
  configure_automatic_selection_models();
  if (patchy::ai::segmentation_available()) {
    add_option_separator({CanvasTool::ObjectSelect});  // GitHub issue 292
    add_option_label(QT_TR_NOOP("Model:"), {CanvasTool::ObjectSelect});
    object_select_model_combo_ = new QComboBox(toolbar);
    object_select_model_combo_->setObjectName(QStringLiteral("objectSelectModelCombo"));
    object_select_model_combo_->addItems({tr("Standard"), tr("High Quality")});
    QPointer<QComboBox> model_combo(object_select_model_combo_);
    register_retranslation([model_combo] {
      if (model_combo == nullptr || model_combo->count() < 2) {
        return;
      }
      QSignalBlocker blocker(model_combo);
      model_combo->setItemText(0, MainWindow::tr("Standard"));
      model_combo->setItemText(1, MainWindow::tr("High Quality"));
    });
    bind_tooltip(object_select_model_combo_,
                 QT_TRANSLATE_NOOP("patchy::ui::MainWindow",
                                   "Standard is built in. High Quality finds objects more accurately and is "
                                   "downloaded once."));
    add_option_widget(object_select_model_combo_, {CanvasTool::ObjectSelect});
    refresh_object_select_model_combo();
    connect(object_select_model_combo_, &QComboBox::activated, this, [this](int index) {
      if (index == 0) {
        set_object_selection_high_quality_setting(false);
      } else if (patchy::ai::high_quality_model_available()) {
        set_object_selection_high_quality_setting(true);
      } else {
        offer_high_quality_object_selection_model();
      }
      refresh_object_select_model_combo();
    });
  }
#endif
  select_subject_button_ = new QPushButton(tr("Select Subject"), toolbar);
  select_subject_button_->setObjectName(QStringLiteral("selectSubjectButton"));
  bind_widget_text(select_subject_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Select Subject"));
  bind_tooltip(select_subject_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Select the main subject of the image automatically"));
  // Both buttons run the subject model, which builds can leave out (subject_selection_available).
  configure_automatic_selection_models();
  if (patchy::ai::subject_selection_available()) {
    add_option_widget(select_subject_button_, {CanvasTool::QuickSelect, CanvasTool::ObjectSelect});
  } else {
    select_subject_button_->hide();
  }
  remove_background_button_ = new QPushButton(tr("Remove Background"), toolbar);
  remove_background_button_->setObjectName(QStringLiteral("removeBackgroundButton"));
  bind_widget_text(remove_background_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Remove Background"));
  bind_tooltip(remove_background_button_,
               QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Hide the background with a layer mask on the active layer"));
  if (patchy::ai::subject_selection_available()) {
    add_option_widget(remove_background_button_, {CanvasTool::ObjectSelect});
  } else {
    remove_background_button_->hide();
  }
  connect(remove_background_button_, &QPushButton::clicked, this, [this] { remove_background(); });
  connect(select_subject_button_, &QPushButton::clicked, this, [this] {
    // The tool's own combine mode applies, so Add grows an existing selection.
    auto mode = canvas_ != nullptr ? canvas_->selection_mode() : CanvasWidget::SelectionMode::Replace;
    if (mode == CanvasWidget::SelectionMode::Intersect) {
      mode = CanvasWidget::SelectionMode::Add;
    }
    select_subject(mode);
  });

  add_option_label(QT_TR_NOOP("Width:"), {CanvasTool::MagneticLasso});
  auto* magnetic_width = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  magnetic_width->setObjectName(QStringLiteral("magneticLassoWidthSpin"));
  magnetic_width->set_context_provider(document_unit_context_provider(true));
  magnetic_width->setRange(1, 256);
  magnetic_width->setValue(canvas_defaults->magnetic_lasso_width());
  bind_tooltip(magnetic_width, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Edge search width in document pixels: press [ or ]"));
  configure_toolbar_spinbox(magnetic_width, 64);
  add_option_widget(magnetic_width, {CanvasTool::MagneticLasso});
  connect(magnetic_width, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_magnetic_lasso_width(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_label(QT_TR_NOOP("Contrast:"), {CanvasTool::MagneticLasso});
  auto* magnetic_contrast = new QSpinBox(toolbar);
  magnetic_contrast->setObjectName(QStringLiteral("magneticLassoContrastSpin"));
  magnetic_contrast->setRange(1, 100);
  magnetic_contrast->setSuffix(percent_suffix());
  magnetic_contrast->setValue(canvas_defaults->magnetic_lasso_edge_contrast());
  bind_tooltip(magnetic_contrast, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Minimum edge contrast the trace snaps to"));
  configure_toolbar_spinbox(magnetic_contrast, 56);
  add_option_widget(magnetic_contrast, {CanvasTool::MagneticLasso});
  connect(magnetic_contrast, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_magnetic_lasso_edge_contrast(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });
  add_option_label(QT_TR_NOOP("Frequency:"), {CanvasTool::MagneticLasso});
  auto* magnetic_frequency = new QSpinBox(toolbar);
  magnetic_frequency->setObjectName(QStringLiteral("magneticLassoFrequencySpin"));
  magnetic_frequency->setRange(0, 100);
  magnetic_frequency->setValue(canvas_defaults->magnetic_lasso_frequency());
  bind_tooltip(magnetic_frequency, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "How often anchor points are placed while tracing"));
  configure_toolbar_spinbox(magnetic_frequency, 46);
  add_option_widget(magnetic_frequency, {CanvasTool::MagneticLasso});
  connect(magnetic_frequency, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_magnetic_lasso_frequency(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });

  auto* brush_smaller_action = new QAction(tr("Brush Smaller"), this);
  auto* brush_larger_action = new QAction(tr("Brush Larger"), this);
  auto* brush_much_smaller_action = new QAction(tr("Brush Much Smaller"), this);
  auto* brush_much_larger_action = new QAction(tr("Brush Much Larger"), this);
  brush_smaller_action->setObjectName(QStringLiteral("brushSmallerAction"));
  brush_larger_action->setObjectName(QStringLiteral("brushLargerAction"));
  brush_much_smaller_action->setObjectName(QStringLiteral("brushMuchSmallerAction"));
  brush_much_larger_action->setObjectName(QStringLiteral("brushMuchLargerAction"));
  register_hotkey(brush_smaller_action, "brush.smaller", QKeySequence(Qt::Key_BracketLeft), QStringLiteral("brush"));
  register_hotkey(brush_larger_action, "brush.larger", QKeySequence(Qt::Key_BracketRight), QStringLiteral("brush"));
  // Much Smaller / Much Larger gave Shift+[ and Shift+] to the hardness steps below
  // (GitHub issue 522); they keep their ids and can be bound again in Keyboard Shortcuts.
  register_hotkey(brush_much_smaller_action, "brush.much_smaller", QKeySequence(), QStringLiteral("brush"));
  register_hotkey(brush_much_larger_action, "brush.much_larger", QKeySequence(), QStringLiteral("brush"));
  addAction(brush_smaller_action);
  addAction(brush_larger_action);
  addAction(brush_much_smaller_action);
  addAction(brush_much_larger_action);
  // The bracket keys resize whichever brush the active tool uses (Quick Select
  // has its own; for the Magnetic Lasso they adjust the edge search width).
  // fixed_step > 0 moves the size by exactly that many pixels (Brush Size -1/+1/-10/+10).
  const auto adjust_brush_size = [this, brush_size, quick_select_size, selection_brush_size,
                                  magnetic_width](int direction, bool coarse, int fixed_step = 0) {
    // The shape tools' Pixels mode draws its outline as wide as the bar's Stroke field (GitHub
    // issue 716; the brush size before), so the size keys step that field. With the stroke off
    // (Fill only) they do nothing.
    if (shape_tool_has_draw_modes(current_tool_) && current_vector_tool_mode_ == VectorToolMode::Pixels) {
      if (auto* width = findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
          width != nullptr && current_vector_stroke_enabled_) {
        const int value = std::max(1, static_cast<int>(std::lround(width->value())));
        const int step = fixed_step > 0 ? fixed_step : proportional_brush_step(value, direction, coarse);
        width->setValue(static_cast<double>(std::clamp(value + direction * step, 1, 1000)));
      }
      return;
    }
    const bool quick_select = current_tool_ == CanvasTool::QuickSelect;
    const bool magnetic = current_tool_ == CanvasTool::MagneticLasso;
    const bool selection_brush = current_tool_ == CanvasTool::SelectionBrush;
    auto* spin = quick_select      ? quick_select_size
                 : magnetic        ? magnetic_width
                 : selection_brush ? selection_brush_size
                                   : brush_size;
    const int cap = quick_select      ? 512
                    : magnetic        ? 256
                    : selection_brush ? patchy::kMaxSelectionBrushSize
                                      : kMaxBrushSize;
    const int value = spin->value();
    const int step = fixed_step > 0 ? fixed_step : proportional_brush_step(value, direction, coarse);
    spin->setValue(std::clamp(value + direction * step, 1, cap));
  };
  connect(brush_smaller_action, &QAction::triggered, brush_size,
          [adjust_brush_size] { adjust_brush_size(-1, false); });
  connect(brush_larger_action, &QAction::triggered, brush_size,
          [adjust_brush_size] { adjust_brush_size(1, false); });
  connect(brush_much_smaller_action, &QAction::triggered, brush_size,
          [adjust_brush_size] { adjust_brush_size(-1, true); });
  connect(brush_much_larger_action, &QAction::triggered, brush_size,
          [adjust_brush_size] { adjust_brush_size(1, true); });
  for (auto* action : {brush_smaller_action, brush_larger_action, brush_much_smaller_action,
                       brush_much_larger_action}) {
    register_document_action(action);
  }
  // Fixed steps for the size and the tool's opacity (GitHub issue 645): by 1 and by 10 pixels or
  // percent. No default keys; the GIMP-style set binds them to GIMP's (docs/hotkey-sets.md).
  for (const auto& [object_name, text, hotkey_id, step, opacity] :
       {std::tuple{"brushSizeMinus1Action", QT_TR_NOOP("Brush Size -1"), "brush.size_minus_1", -1, false},
        std::tuple{"brushSizePlus1Action", QT_TR_NOOP("Brush Size +1"), "brush.size_plus_1", 1, false},
        std::tuple{"brushSizeMinus10Action", QT_TR_NOOP("Brush Size -10"), "brush.size_minus_10", -10, false},
        std::tuple{"brushSizePlus10Action", QT_TR_NOOP("Brush Size +10"), "brush.size_plus_10", 10, false},
        std::tuple{"toolOpacityMinus1Action", QT_TR_NOOP("Tool Opacity -1"), "brush.opacity_minus_1", -1, true},
        std::tuple{"toolOpacityPlus1Action", QT_TR_NOOP("Tool Opacity +1"), "brush.opacity_plus_1", 1, true},
        std::tuple{"toolOpacityMinus10Action", QT_TR_NOOP("Tool Opacity -10"), "brush.opacity_minus_10", -10, true},
        std::tuple{"toolOpacityPlus10Action", QT_TR_NOOP("Tool Opacity +10"), "brush.opacity_plus_10", 10, true}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id), QKeySequence(), QStringLiteral("brush"));
    const int amount = step;
    if (opacity) {
      connect(action, &QAction::triggered, this, [this, amount] {
        if (canvas_ != nullptr) {
          (void)canvas_->step_tool_opacity(amount);
        }
      });
    } else {
      connect(action, &QAction::triggered, brush_size, [adjust_brush_size, amount] {
        adjust_brush_size(amount > 0 ? 1 : -1, false, std::abs(amount));
      });
    }
    addAction(action);
    register_document_action(action);
  }
  // Photoshop's Shift+[ / Shift+] (GitHub issue 522): brush hardness down or up a quarter,
  // landing on 0, 25, 50, 75 or 100% hardness. Patchy's bar shows Soft (100 - hardness), so the
  // step moves that field the other way. Only tools whose bar shows Soft react (a shape tool in
  // Pixels mode included); the others ignore the keys.
  for (const auto& [object_name, text, hotkey_id, key, direction] :
       {std::tuple{"brushSofterAction", QT_TR_NOOP("Brush Softer"), "brush.softer", Qt::Key_BracketLeft, -1},
        std::tuple{"brushHarderAction", QT_TR_NOOP("Brush Harder"), "brush.harder", Qt::Key_BracketRight, 1}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id), QKeySequence(Qt::SHIFT | key), QStringLiteral("brush"));
    const int hardness_direction = direction;
    connect(action, &QAction::triggered, brush_softness,
            [this, brush_softness, selection_brush_hardness, hardness_direction] {
      if (current_tool_ == CanvasTool::SelectionBrush) {
        // Its own Hardness field (GitHub issue 801).
        selection_brush_hardness->setValue(
            stepped_brush_hardness(selection_brush_hardness->value(), hardness_direction));
        statusBar()->showMessage(tr("Brush hardness: %1%").arg(selection_brush_hardness->value()));
        return;
      }
      if (!tool_shows_brush_softness(current_tool_)) {
        return;
      }
      const bool shape_tool = current_tool_ == CanvasTool::Line || current_tool_ == CanvasTool::Rectangle ||
                              current_tool_ == CanvasTool::Ellipse;
      if (shape_tool && current_vector_tool_mode_ != VectorToolMode::Pixels) {
        return;
      }
      brush_softness->setValue(100 - stepped_brush_hardness(100 - brush_softness->value(), hardness_direction));
      statusBar()->showMessage(tr("Brush hardness: %1%").arg(100 - brush_softness->value()));
    });
    addAction(action);
    register_document_action(action);
  }
  // Left and Right turn a brush tip that has a direction by a degree, Shift by 15 (GitHub
  // issue 708). Those are built-in canvas keys (CanvasWidget::keyPressEvent): the arrows are
  // reserved for the canvas and mean other things to Move, the selection tools and a pending
  // transform, so no command can hold them. The same one-degree turn is also two commands
  // with no default key, which Keyboard Shortcuts and a shortcut set can bind; they turn any
  // tip, a plain round one included. Tools whose strokes take no tip angle ignore them.
  for (const auto& [object_name, text, hotkey_id, degrees] :
       {std::tuple{"brushRotateLeftAction", QT_TR_NOOP("Rotate Brush Left"), "brush.rotate_left", -1},
        std::tuple{"brushRotateRightAction", QT_TR_NOOP("Rotate Brush Right"), "brush.rotate_right", 1}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id), QKeySequence(), QStringLiteral("brush"));
    const int turn = degrees;
    connect(action, &QAction::triggered, this, [this, turn] { (void)rotate_brush_tip(turn); });
    addAction(action);
    register_document_action(action);
  }
  // , and . step back and forward through the active tool's presets (GitHub issue 543): the
  // brush Preset list for the tools whose bar shows it, the gradient presets for the Gradient
  // tool. Other tools ignore them. A text field or the Text tool's editor takes the keys as text.
  // < and > (Shift+, and Shift+.) pick the first and the last preset of the same list (issue 645).
  for (const auto& [object_name, text, hotkey_id, key, direction, to_end] :
       {std::tuple{"previousPresetAction", QT_TR_NOOP("Previous Preset"), "brush.preset_previous",
                   QKeySequence(Qt::Key_Comma), -1, false},
        std::tuple{"nextPresetAction", QT_TR_NOOP("Next Preset"), "brush.preset_next", QKeySequence(Qt::Key_Period), 1,
                   false},
        std::tuple{"firstPresetAction", QT_TR_NOOP("First Preset"), "brush.preset_first",
                   QKeySequence(Qt::SHIFT | Qt::Key_Comma), -1, true},
        std::tuple{"lastPresetAction", QT_TR_NOOP("Last Preset"), "brush.preset_last",
                   QKeySequence(Qt::SHIFT | Qt::Key_Period), 1, true}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id), key, QStringLiteral("brush"));
    const int preset_direction = direction;
    const bool preset_to_end = to_end;
    connect(action, &QAction::triggered, this,
            [this, preset_direction, preset_to_end] { step_active_tool_preset(preset_direction, preset_to_end); });
    addAction(action);
    register_document_action(action);
  }
  // The Brush tool with one of the built-in presets (GitHub issue 645; GIMP's Pencil, Ink and
  // Airbrush tool keys in the GIMP-style set). A preset already chosen is left as it is, so the
  // key never undoes a size or opacity change made since.
  for (const auto& [object_name, text, hotkey_id, preset_id] :
       {std::tuple{"brushPencilPresetAction", QT_TR_NOOP("Brush Tool: Pencil Preset"), "brush.preset_pencil", "pencil"},
        std::tuple{"brushInkPresetAction", QT_TR_NOOP("Brush Tool: Ink Preset"), "brush.preset_ink", "ink"},
        std::tuple{"brushAirbrushPresetAction", QT_TR_NOOP("Brush Tool: Airbrush Preset"), "brush.preset_airbrush",
                   "airbrush"}}) {
    auto* action = new QAction(tr(text), this);
    action->setObjectName(QLatin1String(object_name));
    bind_action_text(action, text);
    action->setMenuRole(QAction::NoRole);
    register_hotkey(action, QLatin1String(hotkey_id), QKeySequence(), QStringLiteral("brush"));
    const auto preset = QString::fromLatin1(preset_id);
    connect(action, &QAction::triggered, this, [this, preset] { activate_brush_preset_tool(preset); });
    addAction(action);
    register_document_action(action);
  }

  // Spelled out and set apart from the checkboxes (GitHub issue 290).
  add_option_label(QT_TR_NOOP("Tolerance:"), {CanvasTool::MagicWand});
  auto* wand_tolerance = new QSpinBox(toolbar);
  wand_tolerance->setObjectName(QStringLiteral("wandToleranceSpin"));
  wand_tolerance->setRange(0, 255);
  wand_tolerance->setValue(canvas_defaults->wand_tolerance());
  configure_toolbar_spinbox(wand_tolerance, 46);
  add_option_widget(wand_tolerance, {CanvasTool::MagicWand});
  add_option_separator({CanvasTool::MagicWand});
  connect(wand_tolerance, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_wand_tolerance(value);
      schedule_save_tool_settings();
      refresh_document_info();
    }
  });

  wand_contiguous_check_ = new CheckGlyphBox(tr("Contiguous"), toolbar);
  wand_contiguous_check_->setObjectName(QStringLiteral("wandContiguousCheck"));
  wand_contiguous_check_->setChecked(canvas_defaults->wand_contiguous());
  bind_tooltip(wand_contiguous_check_, QT_TR_NOOP("Limit Magic Wand selection to connected pixels"));
  add_option_widget(wand_contiguous_check_, {CanvasTool::MagicWand});
  connect(wand_contiguous_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_wand_contiguous(checked);
      save_tool_settings();
      refresh_document_info();
    }
  });

  wand_sample_all_layers_check_ = new CheckGlyphBox(tr("Sample All Layers"), toolbar);
  wand_sample_all_layers_check_->setObjectName(QStringLiteral("wandSampleAllLayersCheck"));
  wand_sample_all_layers_check_->setChecked(canvas_defaults->wand_sample_all_layers());
  bind_tooltip(wand_sample_all_layers_check_, QT_TR_NOOP("Sample the merged document instead of the active layer"));
  add_option_widget(wand_sample_all_layers_check_, {CanvasTool::MagicWand});
  connect(wand_sample_all_layers_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_wand_sample_all_layers(checked);
      save_tool_settings();
      refresh_document_info();
    }
  });

  // Sets (GitHub issue 151): which color a click sets, a two-way choice like
  // GIMP's Pick Target. Alt inverts it for one click, and the cursor badge says
  // which color the click will set. The pair leads the bar as the tool's mode
  // group, unlabeled (GitHub issue 322; docs/options-bar.md rule 1).
  auto* eyedropper_sets_group = new QButtonGroup(toolbar);
  eyedropper_sets_group->setExclusive(true);
  const auto add_sets_button = [&](QPushButton*& button, const char* text, const char* tooltip,
                                   const QString& object_name, bool background) {
    button = new QPushButton(tr(text), toolbar);
    button->setObjectName(object_name);
    button->setCheckable(true);
    button->setChecked(current_eyedropper_picks_background_ == background);
    // One Tab stop for the pair (options_bar_tab_stops); a click focuses it through
    // handle_options_bar_focus_event.
    button->setFocusPolicy(Qt::TabFocus);
    bind_widget_text(button, text);
    // %ALT% names Option on macOS (resolve_modifier_names), so this tooltip is
    // set by a callback rather than bound.
    QPointer<QPushButton> guarded(button);
    const auto apply_tooltip = [guarded, tooltip] {
      if (guarded != nullptr) {
        guarded->setToolTip(resolve_modifier_names(tr(tooltip)));
      }
    };
    apply_tooltip();
    register_retranslation(apply_tooltip);
    eyedropper_sets_group->addButton(button);
    add_option_widget(button, {CanvasTool::Eyedropper});
    connect(button, &QPushButton::toggled, this, [this, background](bool checked) {
      if (!checked) {
        return;
      }
      current_eyedropper_picks_background_ = background;
      if (canvas_ != nullptr) {
        canvas_->set_eyedropper_picks_background(background);
      }
      save_tool_settings();
    });
  };
  add_sets_button(eyedropper_sets_foreground_button_, QT_TR_NOOP("Foreground"),
                  QT_TR_NOOP("A click sets the foreground color; %ALT%+click sets the background"),
                  QStringLiteral("eyedropperSetsForegroundButton"), false);
  add_sets_button(eyedropper_sets_background_button_, QT_TR_NOOP("Background"),
                  QT_TR_NOOP("A click sets the background color; %ALT%+click sets the foreground"),
                  QStringLiteral("eyedropperSetsBackgroundButton"), true);
  add_option_separator({CanvasTool::Eyedropper});

  // Photoshop's Eyedropper options (GitHub issue 151): Size averages a square
  // around the click, Layer picks from the merged document or the active layer
  // alone (labels shortened in GitHub issue 409). The paint tools' Alt
  // eyedropper uses the same settings.
  add_option_label(QT_TR_NOOP("Size:"), {CanvasTool::Eyedropper});
  eyedropper_sample_size_combo_ = new QComboBox(toolbar);
  eyedropper_sample_size_combo_->setObjectName(QStringLiteral("eyedropperSampleSizeCombo"));
  fill_sample_size_combo(eyedropper_sample_size_combo_, current_eyedropper_sample_size_);
  // Marked for lupdate; eyedropper_sample_size_text builds its texts from these sources.
  static_cast<void>(QT_TR_NOOP("Point Sample"));
  static_cast<void>(QT_TR_NOOP("%1 by %1 Average"));
  bind_tooltip(eyedropper_sample_size_combo_,
               QT_TR_NOOP("Average the colors in a square around the click instead of one pixel"));
  add_option_widget(eyedropper_sample_size_combo_, {CanvasTool::Eyedropper});
  connect(eyedropper_sample_size_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || eyedropper_sample_size_combo_ == nullptr) {
      return;
    }
    current_eyedropper_sample_size_ = eyedropper_sample_size_combo_->itemData(index).toInt();
    if (canvas_ != nullptr) {
      canvas_->set_eyedropper_sample_size(current_eyedropper_sample_size_);
    }
    save_tool_settings();
  });

  add_option_label(QT_TR_NOOP("Layer:"), {CanvasTool::Eyedropper});
  eyedropper_sample_layers_combo_ = new QComboBox(toolbar);
  eyedropper_sample_layers_combo_->setObjectName(QStringLiteral("eyedropperSampleLayersCombo"));
  // Item data is the settings token (GitHub issue 321); the language refresh below
  // relabels each item from its token.
  const auto sample_layers_text = [](SampleLayers mode) {
    static constexpr std::array<const char*, 5> kSampleLayersTexts{
        QT_TR_NOOP("Current Layer"), QT_TR_NOOP("Current & Below"), QT_TR_NOOP("All Layers"),
        QT_TR_NOOP("All Layers No Adjustments"), QT_TR_NOOP("Current & Below No Adjustments")};
    return QCoreApplication::translate(kMainWindowTranslationContext,
                                       kSampleLayersTexts[static_cast<std::size_t>(mode)]);
  };
  for (const auto mode : {SampleLayers::CurrentLayer, SampleLayers::CurrentAndBelow, SampleLayers::AllLayers,
                          SampleLayers::AllLayersNoAdjustments, SampleLayers::CurrentAndBelowNoAdjustments}) {
    eyedropper_sample_layers_combo_->addItem(sample_layers_text(mode),
                                             QString::fromLatin1(sample_layers_token(mode)));
  }
  eyedropper_sample_layers_combo_->setCurrentIndex(std::max(
      0, eyedropper_sample_layers_combo_->findData(
             QString::fromLatin1(sample_layers_token(current_eyedropper_sample_layers_)))));
  bind_tooltip(eyedropper_sample_layers_combo_,
               QT_TR_NOOP("Which layers a pick reads: the active layer, it and the layers below, or the merged "
                          "image, optionally without adjustment layers"));
  add_option_widget(eyedropper_sample_layers_combo_, {CanvasTool::Eyedropper});
  connect(eyedropper_sample_layers_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || eyedropper_sample_layers_combo_ == nullptr) {
      return;
    }
    current_eyedropper_sample_layers_ =
        sample_layers_from_settings(eyedropper_sample_layers_combo_->itemData(index).toString().toStdString(),
                                    std::nullopt);
    if (canvas_ != nullptr) {
      canvas_->set_eyedropper_sample_layers(current_eyedropper_sample_layers_);
    }
    save_tool_settings();
  });
  // Show Sample Ring (GitHub issue 320): the sample loupe while a pick is held,
  // for the Pick tool and the paint tools' Alt eyedropper alike.
  add_option_separator({CanvasTool::Eyedropper});
  eyedropper_show_sample_ring_check_ = new CheckGlyphBox(tr("Show Sample Ring"), toolbar);
  eyedropper_show_sample_ring_check_->setObjectName(QStringLiteral("eyedropperShowSampleRingCheck"));
  eyedropper_show_sample_ring_check_->setChecked(current_eyedropper_show_sample_ring_);
  bind_tooltip(eyedropper_show_sample_ring_check_,
               QT_TR_NOOP("While picking, show the pixels enlarged and the new color above the one it replaces"));
  add_option_widget(eyedropper_show_sample_ring_check_, {CanvasTool::Eyedropper});
  connect(eyedropper_show_sample_ring_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_eyedropper_show_sample_ring_ = checked;
    if (canvas_ != nullptr) {
      canvas_->set_eyedropper_show_sample_ring(checked);
    }
    save_tool_settings();
  });
  // Pick Opacity (GitHub issue 891): a foreground pick also sets the painting tools' Opacity,
  // for the Pick tool and the paint tools' Alt eyedropper alike (take_picked_opacity).
  eyedropper_picks_opacity_check_ = new CheckGlyphBox(tr("Pick Opacity"), toolbar);
  eyedropper_picks_opacity_check_->setObjectName(QStringLiteral("eyedropperPicksOpacityCheck"));
  eyedropper_picks_opacity_check_->setChecked(current_eyedropper_picks_opacity_);
  refresh_pick_opacity_tooltip();
  register_retranslation([this] { refresh_pick_opacity_tooltip(); });
  add_option_widget(eyedropper_picks_opacity_check_, {CanvasTool::Eyedropper});
  connect(eyedropper_picks_opacity_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_eyedropper_picks_opacity_ = checked;
    save_tool_settings();
  });
  QPointer<QComboBox> eyedropper_size_combo(eyedropper_sample_size_combo_);
  QPointer<QComboBox> eyedropper_layers_combo(eyedropper_sample_layers_combo_);
  QPointer<QComboBox> wand_size_combo(wand_sample_size_combo_);
  register_retranslation([eyedropper_size_combo, wand_size_combo, eyedropper_layers_combo, sample_layers_text] {
    for (QComboBox* combo : {eyedropper_size_combo.data(), wand_size_combo.data()}) {
      if (combo != nullptr) {
        retranslate_sample_size_combo(combo);
      }
    }
    if (eyedropper_layers_combo != nullptr) {
      const QSignalBlocker blocker(eyedropper_layers_combo);
      for (int index = 0; index < eyedropper_layers_combo->count(); ++index) {
        const auto token = eyedropper_layers_combo->itemData(index).toString().toStdString();
        eyedropper_layers_combo->setItemText(index, sample_layers_text(sample_layers_from_settings(token, std::nullopt)));
      }
    }
  });

  // Ruler (GitHub issue 331, docs/pick-tool.md): the measured values in the ruler unit,
  // then Straighten Layer, Straighten Image and Clear. The values are text, not fields:
  // the line is adjusted on the canvas.
  static constexpr std::array<const char*, 7> kRulerReadoutLabels{
      QT_TR_NOOP("X:"), QT_TR_NOOP("Y:"), QT_TR_NOOP("W:"), QT_TR_NOOP("H:"),
      QT_TR_NOOP("A:"), QT_TR_NOOP("L1:"), QT_TR_NOOP("L2:")};
  static constexpr std::array<const char*, 7> kRulerReadoutTooltips{
      QT_TR_NOOP("Horizontal position of the start point"),
      QT_TR_NOOP("Vertical position of the start point"),
      QT_TR_NOOP("Horizontal distance from the start point to the end"),
      QT_TR_NOOP("Vertical distance from the start point to the end (down is positive)"),
      QT_TR_NOOP("Angle of the line, counterclockwise from horizontal; with two legs, the angle between them"),
      QT_TR_NOOP("Length of the line"),
      QT_TR_NOOP("Length of the second leg (%ALT%+drag an end to add one)")};
  static constexpr std::array<const char*, 7> kRulerReadoutNames{
      "rulerReadoutX", "rulerReadoutY", "rulerReadoutW", "rulerReadoutH",
      "rulerReadoutA", "rulerReadoutL1", "rulerReadoutL2"};
  for (std::size_t i = 0; i < kRulerReadoutLabels.size(); ++i) {
    add_option_label(kRulerReadoutLabels[i], {CanvasTool::Ruler});
    auto* value = new QLabel(toolbar);
    value->setObjectName(QString::fromLatin1(kRulerReadoutNames[i]));
    value->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    // Room for a typical value, so the bar does not jump while a drag changes it.
    value->setMinimumWidth(value->fontMetrics().horizontalAdvance(QStringLiteral("-0000.0 px")));
    QPointer<QLabel> guarded(value);
    const auto apply_tooltip = [guarded, tooltip = kRulerReadoutTooltips[i]] {
      if (guarded != nullptr) {
        guarded->setToolTip(resolve_modifier_names(tr(tooltip)));
      }
    };
    apply_tooltip();
    register_retranslation(apply_tooltip);
    add_option_widget(value, {CanvasTool::Ruler});
    ruler_readout_labels_[i] = value;
  }
  add_option_separator({CanvasTool::Ruler});
  ruler_straighten_layer_button_ = new QPushButton(tr("Straighten Layer"), toolbar);
  ruler_straighten_layer_button_->setObjectName(QStringLiteral("rulerStraightenLayerButton"));
  bind_widget_text(ruler_straighten_layer_button_, QT_TR_NOOP("Straighten Layer"));
  bind_tooltip(ruler_straighten_layer_button_,
               QT_TR_NOOP("Rotate the active layer so the line is level (or upright, when it is closer to vertical)"));
  add_option_widget(ruler_straighten_layer_button_, {CanvasTool::Ruler});
  ruler_straighten_image_button_ = new QPushButton(tr("Straighten Image"), toolbar);
  ruler_straighten_image_button_->setObjectName(QStringLiteral("rulerStraightenImageButton"));
  bind_widget_text(ruler_straighten_image_button_, QT_TR_NOOP("Straighten Image"));
  bind_tooltip(ruler_straighten_image_button_,
               QT_TR_NOOP("Rotate the whole image so the line is level, and crop away the empty corners"));
  add_option_widget(ruler_straighten_image_button_, {CanvasTool::Ruler});
  ruler_clear_button_ = new QPushButton(tr("Clear"), toolbar);
  ruler_clear_button_->setObjectName(QStringLiteral("rulerClearButton"));
  bind_widget_text(ruler_clear_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Clear"));
  bind_tooltip(ruler_clear_button_, QT_TR_NOOP("Remove the measuring line"));
  add_option_widget(ruler_clear_button_, {CanvasTool::Ruler});
  connect(ruler_straighten_layer_button_, &QPushButton::clicked, this, [this] { straighten_with_ruler(false); });
  connect(ruler_straighten_image_button_, &QPushButton::clicked, this, [this] { straighten_with_ruler(true); });
  connect(ruler_clear_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->clear_ruler_line();
    }
  });


  // The appearance controls also register for the path-select tools: there
  // they show only while an editable shape layer is active and live-edit it
  // (refresh_vector_tool_options_visibility refines; Photoshop's behavior).
  const std::initializer_list<CanvasTool> vector_appearance_tools{
      CanvasTool::Line,    CanvasTool::Rectangle,  CanvasTool::Ellipse,
      CanvasTool::Pen,     CanvasTool::Polygon,    CanvasTool::CustomShape,
      CanvasTool::PathSelect, CanvasTool::DirectSelect};
  // Not on the Move bar (GitHub issue 350): there the shape's size is in the Properties panel.
  // The W [link] H readouts of the active shape: Line, Pen and the path selection tools.
  // Rectangle, Ellipse, Polygon and Custom Shape show that size in their Style row's pixel
  // pair instead (GitHub issue 716).
  const std::initializer_list<CanvasTool> vector_shape_size_tools{CanvasTool::Line, CanvasTool::Pen,
                                                                  CanvasTool::PathSelect, CanvasTool::DirectSelect};
  // One Fill / Stroke row serves Shape and Pixels modes (GitHub issue 716): the same controls
  // and the same values, so Mode only decides what a drag makes. Shape mode shows these
  // widgets on every tool that has them; Pixels mode on the tools that paint pixels with
  // them (shape_tool_has_draw_modes; vector_option_widget_visible).
  auto& shape_pixel = *shape_pixel_options_;
  const std::initializer_list<CanvasTool> shape_draw_tools{CanvasTool::Rectangle, CanvasTool::Ellipse,
                                                           CanvasTool::Polygon, CanvasTool::CustomShape};
  // The Fill only / Stroke only / Both buttons and the alignment list are on Line's bar too
  // (GitHub #716; shape_tool_has_draw_mode_buttons). They are Shape-mode widgets there:
  // Line's Pixels mode keeps its brush-like bar.
  const std::initializer_list<CanvasTool> shape_draw_button_tools{
      CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Polygon, CanvasTool::CustomShape, CanvasTool::Line};
  const auto add_appearance_widget = [this, &shape_pixel](QWidget* widget) {
    vector_shape_mode_option_widgets_.push_back(widget);
    shape_pixel.appearance_widgets.push_back(widget);
    return widget;
  };
  // Polygon's Sides and Custom Shape's Shape are the bar's own group, right after Mode and
  // before the draw-mode buttons, as Line's Weight is (GitHub #812 follow-up; they used to
  // follow Combine). They show in every mode: Path and Pixels modes draw these shapes too
  // (#716), so the group never moves when the mode changes. The Polygon's Star inset and
  // Radius stay with the options after Combine, where the Rectangle's Radius is (#812
  // follow-up 2).
  add_option_label(QT_TR_NOOP("Sides:"), {CanvasTool::Polygon});
  auto* polygon_sides = new QSpinBox(toolbar);
  polygon_sides->setObjectName(QStringLiteral("polygonSidesSpin"));
  polygon_sides->setRange(3, 100);
  polygon_sides->setValue(5);
  configure_toolbar_spinbox(polygon_sides, 52);
  add_option_widget(polygon_sides, {CanvasTool::Polygon});
  polygon_sides_spin_ = polygon_sides;
  // Sides, Star inset and Radius show the selected live polygon's values and the tool's own
  // when none is selected (sync_polygon_options_from_selection, GitHub #810). An edit sets
  // the tool's value and the selected polygon's; while it applies, the fields are not read
  // back, except Radius under an edit of Sides or Star inset: it shows the radius the
  // polygon is drawn with, which those two change (GitHub #834).
  connect(polygon_sides, &QSpinBox::valueChanged, this, [this](int value) {
    current_polygon_sides_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_polygon_sides(value);
      schedule_save_tool_settings();
      const QScopedValueRollback<QSpinBox*> editing(polygon_option_edit_field_, polygon_sides_spin_);
      // Like the rectangle Radius: the selected live polygon follows (GitHub #521), a scrub
      // or held arrow as one undo step (GitHub #822).
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_sides = value;
        }
      }, polygon_sides_spin_);
    }
  });

  // On the Custom Shape bar's long rows the picker's label drops before the row wraps: the
  // picker shows the shape and its name (docs/options-bar.md, "Duplicate sliders drop first").
  add_option_label(QT_TR_NOOP("Shape:"), {CanvasTool::CustomShape})
      ->setProperty(kOptionsBarCollapsibleProperty, true);
  // A folder-tree popup with search and a Shapes Manager... button (GitHub issue 486).
  custom_shape_combo_ = new CustomShapePickerCombo(
      [this]() -> const CustomShapeLibrary* { return &custom_shape_library_with_bundled(); },
      [this] { open_custom_shape_manager(nullptr); }, toolbar);
  custom_shape_combo_->setObjectName(QStringLiteral("customShapeCombo"));
  custom_shape_combo_->setIconSize(QSize(24, 24));
  // 150 before the Style row joined this bar (GitHub issue 716): at 1366 px the Pixels row
  // with a Fixed Size pair needs the 30 px. Longer names elide in the box, not in the picker.
  custom_shape_combo_->setFixedWidth(ui_text_length(120));
  register_retranslation([this] { refresh_custom_shape_combo(); });
  add_option_widget(custom_shape_combo_, {CanvasTool::CustomShape});
  connect(custom_shape_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
    apply_custom_shape_selection();
    schedule_save_tool_settings();
  });
  // A thickness has no percent basis: the document extent means nothing to it.
  const auto thickness_context = [this]() -> UnitConversionContext {
    auto context = document_unit_context(true);
    context.percent_reference_pixels = 0.0;
    return context;
  };
  // Line's Weight is the bar's size field, right after Mode like the Polygon's Sides (GitHub
  // #812; it used to follow Combine beside the arrowheads). In the vector modes only: Pixels
  // mode draws with the brush Size.
  vector_vector_mode_option_widgets_.push_back(
      add_option_label(QT_TR_NOOP("Weight:"), {CanvasTool::Line}));
  // Fractional so a 0.5 mm hairline survives a ruler unit of mm; the shape
  // model's line_weight is a double already.
  auto* vector_line_weight = new UnitSpinBox(SpinUnit::Pixels, toolbar);
  vector_line_weight->setObjectName(QStringLiteral("vectorLineWeightSpin"));
  vector_line_weight->setRange(1.0, 1000.0);
  vector_line_weight->setDecimals(1);
  vector_line_weight->setValue(current_vector_line_weight_);
  vector_line_weight->set_context_provider(thickness_context);
  bind_tooltip(vector_line_weight, QT_TR_NOOP("Line thickness"));
  vector_line_weight->setProperty(kToolbarSpinboxSliderCurvedProperty, true);
  configure_toolbar_spinbox(vector_line_weight, 58);
  add_option_widget(vector_line_weight, {CanvasTool::Line});
  vector_vector_mode_option_widgets_.push_back(vector_line_weight);
  register_ruler_unit_field(vector_line_weight);
  // A selected line follows, one undo step per edit like Radius (GitHub #622).
  connect(vector_line_weight, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    current_vector_line_weight_ = value;
    apply_selected_line_weight(value);
    schedule_save_tool_settings();
  });
  install_appearance_edit_intent(vector_line_weight, [this, vector_line_weight] {
    current_vector_line_weight_ = vector_line_weight->value();
    apply_selected_line_weight(current_vector_line_weight_);
    schedule_save_tool_settings();
  });
  connect(vector_line_weight, &QDoubleSpinBox::editingFinished, this,
          [this] { finish_pending_shape_appearance_edit(); });
  add_option_separator({CanvasTool::Line, CanvasTool::Polygon, CanvasTool::CustomShape});
  {
    // What the shape draws: [Fill only][Stroke only][Both]. They are the fill's "none" and the
    // stroke's switch as buttons: Stroke only sets the fill to none, Fill only turns the stroke
    // off (its width is kept), Both brings both back. Shape Appearance's No Fill and a width of 0 do
    // the same, and the buttons follow them (refresh_shape_draw_controls). In Shape mode a
    // click edits the selected shapes, one undo step.
    struct DrawModeButton {
      ShapeDrawMode mode;
      const char* object_name;
      const char* icon;
      const char* tooltip;
    };
    static constexpr std::array<DrawModeButton, 3> kDrawModeButtons{{
        {ShapeDrawMode::Fill, "shapeDrawFillButton", "shape-draw-fill",
         QT_TR_NOOP("Fill only: paint the inside of the shape")},
        {ShapeDrawMode::Stroke, "shapeDrawStrokeButton", "shape-draw-stroke",
         QT_TR_NOOP("Stroke only: paint the outline of the shape")},
        {ShapeDrawMode::Both, "shapeDrawBothButton", "shape-draw-both",
         QT_TR_NOOP("Fill and stroke: paint the inside and the outline")},
    }};
    // An exclusive group: one Tab stop, arrow keys move between the three (docs/options-bar.md,
    // "Keyboard focus").
    auto* draw_mode_group = new QButtonGroup(toolbar);
    draw_mode_group->setObjectName(QStringLiteral("shapeDrawModeGroup"));
    draw_mode_group->setExclusive(true);
    shape_pixel.mode_group = draw_mode_group;
    for (const auto& entry : kDrawModeButtons) {
      auto* button = new QToolButton(toolbar);
      button->setObjectName(QLatin1String(entry.object_name));
      button->setToolButtonStyle(Qt::ToolButtonIconOnly);
      button->setIcon(simple_icon(QLatin1String(entry.icon)));
      button->setIconSize(QSize(18, 18));
      // Framed like the swap buttons (the optionsBarFramedButton QSS rule), not raised: the
      // checked one fills its box, so a frameless group would put a separator off center
      // beside whichever end is checked (ui_options_bar_separators_sit_centered_in_their_gaps).
      button->setAutoRaise(false);
      button->setCheckable(true);
      button->setProperty("optionsBarFramedButton", true);
      bind_tooltip(button, entry.tooltip);
      QPointer<QToolButton> button_pointer(button);
      register_retranslation([button_pointer] {
        if (button_pointer != nullptr) {
          button_pointer->setAccessibleName(button_pointer->toolTip());
        }
      });
      button->setAccessibleName(button->toolTip());
      draw_mode_group->addButton(button, static_cast<int>(entry.mode));
      add_option_widget(button, shape_draw_button_tools);
      add_appearance_widget(button);
      shape_pixel.mode_buttons[static_cast<std::size_t>(entry.mode)] = button;
    }
    connect(draw_mode_group, &QButtonGroup::idToggled, this, [this](int id, bool checked) {
      if (!checked) {
        return;
      }
      const auto mode = static_cast<ShapeDrawMode>(id);
      const bool want_fill = mode != ShapeDrawMode::Stroke;
      const bool want_stroke = mode != ShapeDrawMode::Fill;
      auto& options = *shape_pixel_options_;
      std::vector<std::string> fields;
      if (want_fill != (current_vector_fill_.kind != VectorFillKind::None)) {
        if (want_fill) {
          current_vector_fill_.kind = options.fill_restore_kind == VectorFillKind::None ? VectorFillKind::Solid
                                                                                       : options.fill_restore_kind;
        } else {
          options.fill_restore_kind = current_vector_fill_.kind;
          current_vector_fill_.kind = VectorFillKind::None;
        }
        fields.emplace_back("fill.kind");
      }
      if (want_stroke != current_vector_stroke_enabled_) {
        current_vector_stroke_enabled_ = want_stroke;
        fields.emplace_back("stroke.enabled");
        if (auto* width = findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin")); width != nullptr) {
          const QSignalBlocker blocker(width);
          width->setValue(vector_stroke_field_value());  // 0 while the stroke is off
        }
      }
      if (fields.empty()) {
        return;  // a sync, not a click: the values already say this
      }
      schedule_save_tool_settings();
      apply_options_bar_appearance_to_active_shape(fields);
      update_vector_swatch_icons();  // also refreshes the buttons, the greying and the canvas's style
    });
  }
  add_option_separator(shape_draw_button_tools);
  shape_pixel.fill_widgets.push_back(
      add_appearance_widget(add_option_label(QT_TR_NOOP("Fill:"), vector_appearance_tools)));
  // The Fill and Stroke swatches are framed buttons with a wide chip, so they read as
  // something to click (GitHub issue 311); the frame is the QSS optionsBarSwatch rule.
  // The Text color button below is the same button (GitHub issue 343).
  const auto configure_swatch_button = [](QToolButton* button) {
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    button->setProperty("optionsBarSwatch", true);
    button->setIconSize(QSize(28, 16));
    button->setFixedSize(38, 26);
    button->setFocusPolicy(Qt::NoFocus);
  };
  vector_fill_swatch_button_ = new QToolButton(toolbar);
  vector_fill_swatch_button_->setObjectName(QStringLiteral("vectorFillSwatchButton"));
  bind_tooltip(vector_fill_swatch_button_, QT_TR_NOOP("Shape fill: none, solid color, gradient, or pattern"));
  configure_swatch_button(vector_fill_swatch_button_);
  add_option_widget(vector_fill_swatch_button_, vector_appearance_tools);
  shape_pixel.fill_widgets.push_back(add_appearance_widget(vector_fill_swatch_button_));
  connect(vector_fill_swatch_button_, &QToolButton::clicked, this,
          [this] { show_vector_paint_menu(false); });
  // Fill | Stroke [width] [swatch] (GitHub issue 311). There is no Stroke checkbox: the
  // width is the switch, 0 px for no stroke (set_vector_stroke_width_from_field).
  // The separators between these groups serve the path-select tools too (GitHub issue 689);
  // with no editable shape layer there the groups hide and stray_option_separators drops them.
  add_option_separator(vector_appearance_tools);
  auto* vector_stroke_width_label = add_option_label(QT_TR_NOOP("Stroke:"), vector_appearance_tools);
  vector_stroke_width_label->setObjectName(QStringLiteral("vectorStrokeWidthLabel"));
  shape_pixel.stroke_widgets.push_back(add_appearance_widget(vector_stroke_width_label));
  auto* vector_stroke_width = new UnitSpinBox(SpinUnit::Pixels, toolbar);
  vector_stroke_width->setObjectName(QStringLiteral("vectorStrokeWidthSpin"));
  vector_stroke_width->setRange(0.0, 1000.0);
  vector_stroke_width->setDecimals(1);
  vector_stroke_width->setValue(vector_stroke_field_value());
  vector_stroke_width->set_context_provider(thickness_context);
  bind_tooltip(vector_stroke_width, QT_TR_NOOP("Stroke width (0 for no stroke)"));
  configure_toolbar_spinbox(vector_stroke_width, 64);
  add_option_widget(vector_stroke_width, vector_appearance_tools);
  shape_pixel.stroke_widgets.push_back(add_appearance_widget(vector_stroke_width));
  register_ruler_unit_field(vector_stroke_width);  // print users think in mm strokes
  connect(vector_stroke_width, &QDoubleSpinBox::valueChanged, this,
          [this](double value) { set_vector_stroke_width_from_field(value); });

  install_appearance_edit_intent(vector_stroke_width, [this, vector_stroke_width] {
    set_vector_stroke_width_from_field(vector_stroke_width->value());
  });
  connect(vector_stroke_width, &QDoubleSpinBox::editingFinished, this, [this] {
    finish_pending_shape_appearance_edit();
    refresh_shape_draw_controls();  // a width left at 0 hides the Stroke group now
  });

  vector_stroke_swatch_button_ = new QToolButton(toolbar);
  vector_stroke_swatch_button_->setObjectName(QStringLiteral("vectorStrokeSwatchButton"));
  bind_tooltip(vector_stroke_swatch_button_, QT_TR_NOOP("Shape stroke: solid color, gradient, or pattern"));
  configure_swatch_button(vector_stroke_swatch_button_);
  add_option_widget(vector_stroke_swatch_button_, vector_appearance_tools);
  shape_pixel.stroke_widgets.push_back(add_appearance_widget(vector_stroke_swatch_button_));
  connect(vector_stroke_swatch_button_, &QToolButton::clicked, this,
          [this] { show_vector_paint_menu(true); });
  // One stroke list (GitHub #556 and the #557 follow-up): the built-in dash presets, the saved
  // stroke presets, Custom (only for a selected shape whose pattern nothing matches; Shape
  // Appearance edits it) and Manage Presets.... The closed combo keeps its width so the
  // Polygon bar stays one row at 1366 px; the popup widens to the names
  // (rebuild_vector_stroke_dash_combo).
  vector_stroke_dash_combo_ = new QComboBox(toolbar);
  vector_stroke_dash_combo_->setObjectName(QStringLiteral("vectorStrokeDashCombo"));
  // Every built-in name in full; a longer saved preset's name shows in the list and elides in
  // the box. 140 before the draw-mode buttons and the alignment list joined the row (#716).
  vector_stroke_dash_combo_->setFixedWidth(ui_text_length(104));
  bind_tooltip(vector_stroke_dash_combo_,
               QT_TR_NOOP("Stroke dashes and saved stroke presets. Dash presets use butt caps; dot presets use "
                          "round caps and corners"));
  register_retranslation([this] { rebuild_vector_stroke_dash_combo(); });
  add_option_widget(vector_stroke_dash_combo_, vector_appearance_tools);
  shape_pixel.stroke_widgets.push_back(add_appearance_widget(vector_stroke_dash_combo_));
  rebuild_vector_stroke_dash_combo();
  connect(vector_stroke_dash_combo_, &QComboBox::currentIndexChanged, this, [this](int index) {
    const auto item_data = vector_stroke_dash_combo_->itemData(index);
    if (!item_data.isValid()) return;  // a separator
    const auto row = item_data.toInt();
    if (row == kStrokeComboCustomRow) return;
    if (row == kStrokeComboManageRow) {
      // Back on the current entry, then the manager, once the popup has closed.
      QTimer::singleShot(0, this, [this] {
        refresh_vector_stroke_dash_combo();
        open_stroke_preset_manager();
      });
      return;
    }
    if (row >= kSavedStrokePresetRow) {
      const auto presets = load_stroke_style_presets();
      const auto saved = static_cast<std::size_t>(row - kSavedStrokePresetRow);
      if (saved < presets.size()) apply_vector_stroke_style_preset(presets[saved]);
      return;
    }
    set_vector_stroke_dash_preset_from_combo(static_cast<StrokeDashPreset>(row));
  });
  // Where the stroke sits on the outline (GitHub issue 716): the selected shapes' alignment in
  // Shape mode (one undo step, as Shape Appearance's Align does), and the one new shapes and
  // Pixels mode get. On the tools with the draw-mode buttons. On Line's bar the list keeps a
  // value of its own for new lines, Center until it is changed (ShapePixelOptions::
  // line_alignment): the shapes' Inside would only recolour a line, and a line's Outside
  // should not become every shape's.
  shape_pixel.align_combo = new QComboBox(toolbar);
  shape_pixel.align_combo->setObjectName(QStringLiteral("vectorStrokeAlignCombo"));
  shape_pixel.align_combo->addItem(tr("Inside"), static_cast<int>(VectorStrokeAlignment::Inside));
  shape_pixel.align_combo->addItem(tr("Center"), static_cast<int>(VectorStrokeAlignment::Center));
  shape_pixel.align_combo->addItem(tr("Outside"), static_cast<int>(VectorStrokeAlignment::Outside));
  shape_pixel.align_combo->setFixedWidth(ui_text_length(68));
  widen_combo_popup_to_items(shape_pixel.align_combo);
  bind_tooltip(shape_pixel.align_combo,
               QT_TR_NOOP("Where the stroke sits on the shape's outline: inside it, centered on it, or outside it"));
  add_option_widget(shape_pixel.align_combo, shape_draw_button_tools);
  shape_pixel.stroke_widgets.push_back(add_appearance_widget(shape_pixel.align_combo));
  connect(shape_pixel.align_combo, &QComboBox::currentIndexChanged, this, [this](int index) {
    const auto item_data = shape_pixel_options_->align_combo->itemData(index);
    if (!item_data.isValid()) {
      return;
    }
    const auto alignment = static_cast<VectorStrokeAlignment>(item_data.toInt());
    const bool line_bar = current_tool_ == CanvasTool::Line;
    if (line_bar) {
      shape_pixel_options_->line_alignment = alignment;  // new lines only; the shapes' value stays
    } else {
      shape_pixel_options_->alignment = alignment;
      if (current_vector_stroke_style_.has_value()) {
        current_vector_stroke_style_->alignment = alignment;  // a saved preset's line keeps its other settings
      }
    }
    schedule_save_tool_settings();
    finish_pending_shape_appearance_edit();
    if (has_active_document() && vector_appearance_controls_live()) {
      ShapeAppearanceSettings settings;
      settings.stroke.alignment = alignment;
      auto edits = std::make_shared<AppearanceEdits<ShapeAppearanceSettings>>();
      for (const auto& property : shape_appearance_properties()) {
        if (property.key == "stroke.alignment") {
          edits->append(property.capture(settings));
        }
      }
      settings.edits = std::move(edits);
      commit_shape_appearance_edit(options_bar_shape_layer_ids(), settings);
      if (alignment == VectorStrokeAlignment::Inside) {
        note_inside_stroke_on_selected_lines();  // why a line's Inside stroke does not show
      }
    }
    refresh_vector_stroke_dash_combo();  // a saved preset may no longer match
    refresh_shape_draw_controls();
  });
  register_retranslation([this] {
    auto* combo = shape_pixel_options_->align_combo;
    if (combo != nullptr && combo->count() >= 3) {
      const QSignalBlocker blocker(combo);
      combo->setItemText(0, MainWindow::tr("Inside"));
      combo->setItemText(1, MainWindow::tr("Center"));
      combo->setItemText(2, MainWindow::tr("Outside"));
      widen_combo_popup_to_items(combo);
    }
  });

  // W / H of the ACTIVE shape layer (Photoshop's options-bar readouts): they
  // mirror the selected shape's bounds and resize it live (top-left anchored,
  // axis-aligned scale, so live shapes stay live); disabled without one.
  const auto make_shape_size_spin = [this, toolbar, &vector_shape_size_tools,
                                     add_option_widget](const char* name, const char* tooltip) {
    auto* spin = new UnitSpinBox(SpinUnit::Pixels, toolbar);
    spin->setObjectName(QLatin1String(name));
    spin->setRange(0.0, 60000.0);
    spin->setDecimals(1);
    spin->setSpecialValueText(QStringLiteral(" "));  // 0 = no shape to show
    spin->setKeyboardTracking(false);
    spin->setEnabled(false);
    bind_tooltip(spin, tooltip);
    configure_toolbar_spinbox(spin, 84);
    add_option_widget(spin, vector_shape_size_tools);
    vector_shape_size_option_widgets_.push_back(spin);
    return spin;
  };
  add_option_separator(vector_shape_size_tools);
  vector_shape_size_option_widgets_.push_back(
      add_option_label(QT_TR_NOOP("W:"), vector_shape_size_tools));
  vector_shape_width_spin_ =
      make_shape_size_spin("vectorShapeWidthSpin", QT_TR_NOOP("Width of the active shape"));
  vector_shape_link_size_button_ = new QPushButton(toolbar);
  vector_shape_link_size_button_->setObjectName(QStringLiteral("vectorShapeLinkSizeButton"));
  vector_shape_link_size_button_->setCheckable(true);
  vector_shape_link_size_button_->setChecked(false);
  vector_shape_link_size_button_->setIcon(simple_icon(QStringLiteral("link"), QColor(220, 226, 235)));
  bind_tooltip(vector_shape_link_size_button_, QT_TR_NOOP("Keep the shape's width and height in proportion"));
  vector_shape_link_size_button_->setFixedWidth(28);
  vector_shape_link_size_button_->setEnabled(false);
  add_option_widget(vector_shape_link_size_button_, vector_shape_size_tools);
  vector_shape_size_option_widgets_.push_back(vector_shape_link_size_button_);
  connect(vector_shape_link_size_button_, &QPushButton::toggled, this, [this](bool checked) {
    if (properties_shape_link_size_button_ != nullptr) {
      const QSignalBlocker blocker(properties_shape_link_size_button_);
      properties_shape_link_size_button_->setChecked(checked);
    }
    if (canvas_ != nullptr) {
      canvas_->set_custom_shape_keep_proportions(checked);
    }
  });
  // Even space on both sides of the toggle (GitHub issue 311, the icon-button rule in
  // docs/options-bar.md): the H label drops its text padding, so its text sits as far from the
  // button as the W field does.
  vector_shape_size_option_widgets_.push_back(
      add_option_label(QT_TR_NOOP("H:"), vector_shape_size_tools));
  vector_shape_size_option_widgets_.back()->setObjectName(QStringLiteral("vectorShapeHeightLabel"));
  vector_shape_size_option_widgets_.back()->setStyleSheet(QStringLiteral("QLabel { padding-left: 0; }"));
  vector_shape_height_spin_ =
      make_shape_size_spin("vectorShapeHeightSpin", QT_TR_NOOP("Height of the active shape"));
  // The readouts follow the ruler unit; value() stays document pixels.
  vector_shape_width_spin_->set_context_provider(document_unit_context_provider(true));
  vector_shape_height_spin_->set_context_provider(document_unit_context_provider(false));
  register_ruler_unit_field(vector_shape_width_spin_);
  register_ruler_unit_field(vector_shape_height_spin_);
  connect(vector_shape_width_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    handle_vector_shape_size_value_changed(true, value);
  });
  connect(vector_shape_height_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    handle_vector_shape_size_value_changed(false, value);
  });
  // A scrub's release, Enter or leaving the field ends the size gesture (one undo step).
  for (auto* spin : {vector_shape_width_spin_, vector_shape_height_spin_}) {
    connect(spin, &QAbstractSpinBox::editingFinished, this, [this] { finish_pending_shape_appearance_edit(); });
  }

  add_option_separator(vector_appearance_tools);
  // The label drops before a long row wraps (the list's entries and tooltip say what it is):
  // the Polygon and Custom Shape rows need the room since the draw-mode buttons and the
  // alignment list joined them (GitHub issue 716; docs/options-bar-shape-rows.md).
  auto* vector_combine_label = add_option_label(
      QT_TR_NOOP("Combine:"), {CanvasTool::Line, CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Pen,
                       CanvasTool::Polygon, CanvasTool::CustomShape,
                       CanvasTool::PathSelect, CanvasTool::DirectSelect});
  vector_combine_label->setProperty(kOptionsBarCollapsibleProperty, true);
  vector_vector_mode_option_widgets_.push_back(vector_combine_label);
  auto* vector_combine_combo = new QComboBox(toolbar);
  vector_combine_combo->setObjectName(QStringLiteral("vectorCombineCombo"));
  vector_combine_combo->addItems(
      {tr("New Layer"), tr("Add"), tr("Subtract"), tr("Intersect"), tr("Exclude")});
  vector_combine_combo->setCurrentIndex(0);
  vector_combine_combo->setFixedWidth(ui_text_length(88));
  widen_combo_popup_to_items(vector_combine_combo);
  bind_tooltip(vector_combine_combo, QT_TR_NOOP("How the next shape combines with the active shape layer or work path"));
  QPointer<QComboBox> vector_combine_combo_pointer(vector_combine_combo);
  register_retranslation([vector_combine_combo_pointer] {
    if (vector_combine_combo_pointer == nullptr || vector_combine_combo_pointer->count() < 5) {
      return;
    }
    QSignalBlocker blocker(vector_combine_combo_pointer);
    vector_combine_combo_pointer->setItemText(0, MainWindow::tr("New Layer"));
    vector_combine_combo_pointer->setItemText(1, MainWindow::tr("Add"));
    vector_combine_combo_pointer->setItemText(2, MainWindow::tr("Subtract"));
    vector_combine_combo_pointer->setItemText(3, MainWindow::tr("Intersect"));
    vector_combine_combo_pointer->setItemText(4, MainWindow::tr("Exclude"));
  });
  add_option_widget(vector_combine_combo,
                    {CanvasTool::Line, CanvasTool::Rectangle, CanvasTool::Ellipse, CanvasTool::Pen,
                     CanvasTool::Polygon, CanvasTool::CustomShape,
                     CanvasTool::PathSelect, CanvasTool::DirectSelect});
  vector_vector_mode_option_widgets_.push_back(vector_combine_combo);
  // Path Select / Direct Select: apply the combine to the geometry (GitHub #555; the reporter's
  // "Apply operation"). A button, not a mode: the live combine stays the default and one click bakes it.
  // A framed push button like the bar's other text buttons: a text QToolButton takes the generic
  // 26 px content minimum and made the Path Select bar 34 px tall (issue 91 height test).
  // Combine | Merge Shapes, Split Shapes: the two buttons are the bar's actions (issue 689).
  add_option_separator({CanvasTool::PathSelect, CanvasTool::DirectSelect});
  path_merge_shapes_button_ = new QPushButton(toolbar);
  path_merge_shapes_button_->setObjectName(QStringLiteral("vectorMergeShapesButton"));
  path_merge_shapes_button_->setText(tr("Merge Shapes"));
  path_merge_shapes_button_->setFocusPolicy(Qt::TabFocus);
  bind_widget_text(path_merge_shapes_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Merge Shapes"));
  path_merge_shapes_button_->setEnabled(false);
  connect(path_merge_shapes_button_, &QPushButton::clicked, this, [this] { merge_selected_path_components(); });
  add_option_widget(path_merge_shapes_button_, {CanvasTool::PathSelect, CanvasTool::DirectSelect});
  // Split Shapes undoes a merge of shapes apart (#587): one shape per outer outline.
  path_split_shapes_button_ = new QPushButton(toolbar);
  path_split_shapes_button_->setObjectName(QStringLiteral("vectorSplitShapesButton"));
  path_split_shapes_button_->setText(tr("Split Shapes"));
  path_split_shapes_button_->setFocusPolicy(Qt::TabFocus);
  bind_widget_text(path_split_shapes_button_, QT_TRANSLATE_NOOP("patchy::ui::MainWindow", "Split Shapes"));
  path_split_shapes_button_->setEnabled(false);
  connect(path_split_shapes_button_, &QPushButton::clicked, this, [this] { split_selected_path_components(); });
  add_option_widget(path_split_shapes_button_, {CanvasTool::PathSelect, CanvasTool::DirectSelect});
  connect(vector_combine_combo, &QComboBox::currentIndexChanged, this, [this](int index) {
    current_vector_combine_index_ = index;
    // With a path-select selection, the combo edits the selected shapes'
    // combine operation in place (indices 1-4; "New Layer" is creation-only).
    if (canvas_ != nullptr && index >= 1 &&
        (canvas_->tool() == CanvasTool::PathSelect ||
         canvas_->tool() == CanvasTool::DirectSelect) &&
        canvas_->path_edit_has_selection()) {
      canvas_->set_selected_subpaths_combine_op(index == 1   ? patchy::PathCombineOp::Add
                                                : index == 2 ? patchy::PathCombineOp::Subtract
                                                : index == 3 ? patchy::PathCombineOp::Intersect
                                                             : patchy::PathCombineOp::Xor);
    }
  });
  update_vector_swatch_icons();

  // These tools' own settings follow Combine as one group (GitHub issue 311): Line's
  // arrowheads, Pen's Auto Add/Delete, Polygon's Star inset and Radius and Rectangle's Radius.
  // Line's Weight, Polygon's Sides and Custom Shape's Shape come right after Mode instead
  // (GitHub #812; Star inset and Radius went there too for a day and came back, #812
  // follow-up 2).
  add_option_separator({CanvasTool::Line, CanvasTool::Pen, CanvasTool::Polygon});

  // Photoshop's Pen "Auto Add/Delete": on, a click on the target path edits
  // its anchors (add on a segment, delete on a point); off, every click draws.
  auto* pen_auto_add_delete = new CheckGlyphBox(tr("Auto Add/Delete"), toolbar);
  bind_widget_text(pen_auto_add_delete, QT_TR_NOOP("Auto Add/Delete"));
  pen_auto_add_delete->setObjectName(QStringLiteral("penAutoAddDeleteCheck"));
  pen_auto_add_delete->setChecked(current_pen_auto_add_delete_);
  bind_tooltip(pen_auto_add_delete, QT_TR_NOOP("Clicking a segment of the path adds a point and clicking a point deletes it"));
  add_option_widget(pen_auto_add_delete, {CanvasTool::Pen});
  connect(pen_auto_add_delete, &QCheckBox::toggled, this, [this](bool checked) {
    current_pen_auto_add_delete_ = checked;
    if (canvas_ != nullptr) {
      canvas_->set_pen_auto_add_delete(checked);
    }
    schedule_save_tool_settings();
  });

  add_option_label(QT_TR_NOOP("Star inset:"), {CanvasTool::Polygon});
  auto* polygon_star_inset = new QSpinBox(toolbar);
  polygon_star_inset->setObjectName(QStringLiteral("polygonStarInsetSpin"));
  polygon_star_inset->setRange(0, 99);
  polygon_star_inset->setValue(0);
  polygon_star_inset->setSuffix(percent_suffix());
  bind_tooltip(polygon_star_inset, QT_TR_NOOP("0 makes a plain polygon; higher values pull in star points"));
  configure_toolbar_spinbox(polygon_star_inset, 56);
  add_option_widget(polygon_star_inset, {CanvasTool::Polygon});
  polygon_star_inset_spin_ = polygon_star_inset;
  connect(polygon_star_inset, &QSpinBox::valueChanged, this, [this](int value) {
    current_polygon_star_inset_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_polygon_star_inset(value);
      schedule_save_tool_settings();
      const QScopedValueRollback<QSpinBox*> editing(polygon_option_edit_field_, polygon_star_inset_spin_);
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_star_inset = value;
        }
      }, polygon_star_inset_spin_);
    }
  });

  // One radius for every corner (GitHub #798), like the Rectangle's Radius: a selected live
  // polygon follows, rounded at most as far as an edit may round it (every side keeps a
  // straight part, live_polygon_edit_corner_radius_limit). No canvas handle edits it
  // (docs/legal-constraints-interface.md, "Shape drag points"). Its label always shows: three
  // number fields in a row cannot be told apart without their names.
  add_option_label(QT_TR_NOOP("Radius:"), {CanvasTool::Polygon});
  auto* polygon_corner_radius = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  polygon_corner_radius->setObjectName(QStringLiteral("polygonCornerRadiusSpin"));
  polygon_corner_radius->set_context_provider(document_unit_context_provider(true));
  polygon_corner_radius->setRange(0, 512);
  polygon_corner_radius->setValue(current_polygon_corner_radius_);
  bind_tooltip(polygon_corner_radius,
               QT_TR_NOOP("Rounded-corner radius for the polygon tool, the same for every corner (0 = sharp corners)"));
  configure_toolbar_spinbox(polygon_corner_radius, 54);
  add_option_widget(polygon_corner_radius, {CanvasTool::Polygon});
  polygon_corner_radius_spin_ = polygon_corner_radius;
  connect(polygon_corner_radius, &QSpinBox::valueChanged, this, [this](int value) {
    current_polygon_corner_radius_ = value;
    if (canvas_ != nullptr) {
      canvas_->set_polygon_corner_radius(value);
      schedule_save_tool_settings();
      const QScopedValueRollback<QSpinBox*> editing(polygon_option_edit_field_, polygon_corner_radius_spin_);
      apply_live_shape_component_edit([value](LiveShapeParams& params) {
        if (params.kind == LiveShapeKind::Polygon) {
          params.polygon_corner_radius = std::min<double>(value, live_polygon_edit_corner_radius_limit(params));
        }
      }, polygon_corner_radius_spin_);
    }
  });
  // A typed radius past the limit is stored at the limit: the field settles on what the
  // selected polygon draws once the edit is done.
  connect(polygon_corner_radius, &QSpinBox::editingFinished, this, [this] { sync_polygon_options_from_selection(); });

  // Arrowheads are two glyph toggles like the Type bar's align buttons. The old
  // "Arrow start" / "Arrow end" checkboxes made the Line row the widest one that
  // cannot shrink, and it wrapped Appearance... onto a second line (GitHub issue 174).
  const auto make_line_arrow_button = [this, toolbar, add_option_widget](const char* object_name, bool at_end,
                                                                         const char* tooltip, bool& setting) {
    auto* button = new QPushButton(toolbar);
    button->setObjectName(QLatin1String(object_name));
    button->setIcon(line_arrowhead_icon(at_end));
    button->setCheckable(true);
    button->setChecked(setting);
    bind_tooltip(button, tooltip);
    button->setFixedSize(30, 26);
    button->setFocusPolicy(Qt::NoFocus);
    add_option_widget(button, {CanvasTool::Line});
    vector_vector_mode_option_widgets_.push_back(button);
    connect(button, &QPushButton::toggled, this, [this, &setting, at_end](bool checked) {
      setting = checked;
      apply_selected_line_arrowhead(at_end, checked);  // a selected line follows (GitHub #622)
      schedule_save_tool_settings();
    });
  };
  make_line_arrow_button("lineArrowStartButton", false, QT_TR_NOOP("Add an arrowhead at the line start"),
                         current_line_arrow_start_);
  make_line_arrow_button("lineArrowEndButton", true, QT_TR_NOOP("Add an arrowhead at the line end"),
                         current_line_arrow_end_);

  // Pixels mode's own controls follow the shared Fill / Stroke row (GitHub issue 716): Opacity
  // and Soft on every tool that paints pixels with it. The Style row after them serves every
  // mode, on the tools whose drag is a box.
  const std::initializer_list<CanvasTool> shape_style_tools{CanvasTool::Rectangle, CanvasTool::Ellipse,
                                                            CanvasTool::CustomShape};
  const auto add_shape_pixel_widget = [this, &add_option_widget](QWidget* widget,
                                                               std::initializer_list<CanvasTool> tools) {
    add_option_widget(widget, tools);
    vector_pixel_only_option_widgets_.push_back(widget);
    return widget;
  };
  const auto add_shape_pixel_label = [this, &add_option_label](const char* source,
                                                              std::initializer_list<CanvasTool> tools) {
    auto* label = add_option_label(source, tools);
    vector_pixel_only_option_widgets_.push_back(label);
    return label;
  };
  const auto add_shape_pixel_separator = [this, &make_option_separator](std::initializer_list<CanvasTool> tools) {
    auto* separator = make_option_separator();
    register_option_action(separator, tools);
    vector_pixel_only_option_widgets_.push_back(separator);
  };

  add_option_separator({CanvasTool::Rectangle});
  add_option_label(QT_TR_NOOP("Radius:"), {CanvasTool::Rectangle});
  auto* shape_corner_radius = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  shape_corner_radius->setObjectName(QStringLiteral("shapeCornerRadiusSpin"));
  shape_corner_radius->set_context_provider(document_unit_context_provider(true));
  shape_corner_radius->setRange(0, 512);
  shape_corner_radius->setValue(canvas_defaults->shape_corner_radius());
  bind_tooltip(shape_corner_radius, QT_TR_NOOP("Rounded-corner radius for the rectangle tool (0 = sharp corners)"));
  configure_toolbar_spinbox(shape_corner_radius, 54);
  add_option_widget(shape_corner_radius, {CanvasTool::Rectangle});
  connect(shape_corner_radius, &QSpinBox::valueChanged, this, [this](int value) {
    current_shape_corner_radius_ = value;
    apply_selected_shape_corner_radius(value);
    if (canvas_ != nullptr) {
      canvas_->set_shape_corner_radius(value);
      schedule_save_tool_settings();
    }
  });

  install_appearance_edit_intent(shape_corner_radius, [this, shape_corner_radius] {
    current_shape_corner_radius_ = shape_corner_radius->value();
    apply_selected_shape_corner_radius(current_shape_corner_radius_);
    if (canvas_ != nullptr) canvas_->set_shape_corner_radius(current_shape_corner_radius_);
    schedule_save_tool_settings();
  });
  connect(shape_corner_radius, &QSpinBox::editingFinished, this,
          [this] { finish_pending_shape_appearance_edit(); });

  // Opacity and Soft join the Rectangle's Radius and the Polygon's Star inset and Radius as
  // one group in Pixels mode (GitHub issue 716). The other two have nothing there (the
  // Ellipse has no settings of its own, and Custom Shape's Shape sits after Mode), so they
  // get the separator the pair brings. They are the brush's opacity and softness, mirrored:
  // the number keys and the hardness keys still set them.
  add_shape_pixel_separator({CanvasTool::Ellipse, CanvasTool::CustomShape});
  add_shape_pixel_label(QT_TR_NOOP("Opacity:"), shape_draw_tools);
  auto* shape_opacity = new OpacitySpinBox(toolbar);
  shape_opacity->setObjectName(QStringLiteral("shapePixelOpacitySpin"));
  shape_opacity->set_opacity(brush_opacity->opacity());
  configure_toolbar_spinbox(shape_opacity, 46);
  bind_tooltip(shape_opacity, QT_TR_NOOP("Brush opacity, 0% to 100%: press number keys (5 = 50%, 0 = 100%, 00 = 0%). "
                                          "For an exact alpha, type it in hex: #FE is 254 of 255"));
  add_shape_pixel_widget(shape_opacity, shape_draw_tools);
  shape_pixel.opacity_spin = shape_opacity;
  add_shape_pixel_label(QT_TR_NOOP("Soft:"), shape_draw_tools);
  auto* shape_softness = new QSpinBox(toolbar);
  shape_softness->setObjectName(QStringLiteral("shapePixelSoftSpin"));
  shape_softness->setRange(0, 100);
  shape_softness->setValue(brush_softness->value());
  shape_softness->setSuffix(percent_suffix());
  configure_toolbar_spinbox(shape_softness, 46);
  register_retranslation([shape_softness] {
    shape_softness->setToolTip(resolve_modifier_names(MainWindow::tr("Brush edge softness: %ALT%+Right-drag up or down on the canvas")));
  });
  add_shape_pixel_widget(shape_softness, shape_draw_tools);
  shape_pixel.softness_spin = shape_softness;
  // The brush field keeps applying the value; a blocked set there is caught by
  // sync_brush_controls_from_canvas.
  connect(shape_opacity, &OpacitySpinBox::opacity_changed, brush_opacity, &OpacitySpinBox::set_opacity);
  connect(brush_opacity, &OpacitySpinBox::opacity_changed, shape_opacity, [shape_opacity](OpacityValue value) {
    const QSignalBlocker blocker(shape_opacity);
    shape_opacity->set_opacity(value);
  });
  connect(shape_softness, &QSpinBox::valueChanged, brush_softness, &QSpinBox::setValue);
  connect(brush_softness, &QSpinBox::valueChanged, shape_softness, [shape_softness](int value) {
    const QSignalBlocker blocker(shape_softness);
    shape_softness->setValue(value);
  });

  // Style for the shape draw tools, as on the marquee bar (GitHub issue 602): Normal shows no
  // size fields, Fixed Ratio its own unitless pair and Fixed Size the pixel pair, each with
  // the swap button between Width and Height (GitHub issue 697). Session only, like the
  // marquee's. Every mode shows it (GitHub issue 716): a drag makes a shape layer, a path or
  // pixels of that size. The pixel pair also shows and edits the size of the shape being
  // worked on (a selected shape layer or path, a pending pixel shape), so the vector modes
  // need no W / H group of their own; with Style on Normal it shows only then, and the
  // Polygon, whose drag is not a box, has the pair without the Style list.
  // These are the bar's longest rows, so the labels that only name the control beside them
  // (Style, Width, Height) drop before a row wraps (docs/options-bar.md, "Duplicate sliders
  // drop first").
  const auto add_shape_style_label = [&add_option_label](const char* source,
                                                         std::initializer_list<CanvasTool> tools) {
    auto* label = add_option_label(source, tools);
    label->setProperty(kOptionsBarCollapsibleProperty, true);
    return label;
  };
  const auto add_shape_style_widget = [&add_option_widget](QWidget* widget,
                                                           std::initializer_list<CanvasTool> tools) {
    add_option_widget(widget, tools);
    return widget;
  };
  add_option_separator(shape_draw_tools);
  add_shape_style_label(QT_TR_NOOP("Style:"), shape_style_tools);
  auto* shape_style_combo = new QComboBox(toolbar);
  shape_style_combo->setObjectName(QStringLiteral("shapeStyleCombo"));
  shape_style_combo->addItems({tr("Normal"), tr("Fixed Ratio"), tr("Fixed Size")});
  shape_style_combo->setCurrentText(tr("Normal"));
  shape_style_combo->setFixedWidth(ui_text_length(86));
  QPointer<QComboBox> shape_style_combo_pointer(shape_style_combo);
  register_retranslation([shape_style_combo_pointer] {
    if (shape_style_combo_pointer == nullptr || shape_style_combo_pointer->count() < 3) {
      return;
    }
    QSignalBlocker blocker(shape_style_combo_pointer);
    shape_style_combo_pointer->setItemText(0, QObject::tr("Normal"));
    shape_style_combo_pointer->setItemText(1, QObject::tr("Fixed Ratio"));
    shape_style_combo_pointer->setItemText(2, QObject::tr("Fixed Size"));
  });
  add_option_widget(shape_style_combo, shape_style_tools);
  // No separator between Style and its size pair: the row has no room for one (rule 9).
  // Fixed Ratio: a unitless pair of its own (1 : 1 by default), separate from the pixel size.
  shape_pixel.ratio_widgets.push_back(add_shape_style_label(QT_TR_NOOP("Width:"), shape_style_tools));
  auto* shape_ratio_width = new TrimmedDoubleSpinBox(toolbar);
  shape_ratio_width->setObjectName(QStringLiteral("shapeRatioWidthSpin"));
  shape_ratio_width->setRange(0.01, 1000.0);
  shape_ratio_width->setDecimals(2);
  shape_ratio_width->setValue(shape_pixel.ratio_w);
  bind_tooltip(shape_ratio_width, QT_TR_NOOP("Width part of the shape's aspect ratio"));
  configure_toolbar_spinbox(shape_ratio_width, 56);
  shape_pixel.ratio_widgets.push_back(add_shape_style_widget(shape_ratio_width, shape_style_tools));
  auto* shape_ratio_swap = make_swap_dimensions_button("shapeRatioSwapButton");
  shape_pixel.ratio_widgets.push_back(add_shape_style_widget(shape_ratio_swap, shape_style_tools));
  shape_pixel.ratio_widgets.push_back(
      label_after_swap_button(add_shape_style_label(QT_TR_NOOP("Height:"), shape_style_tools)));
  auto* shape_ratio_height = new TrimmedDoubleSpinBox(toolbar);
  shape_ratio_height->setObjectName(QStringLiteral("shapeRatioHeightSpin"));
  shape_ratio_height->setRange(0.01, 1000.0);
  shape_ratio_height->setDecimals(2);
  shape_ratio_height->setValue(shape_pixel.ratio_h);
  bind_tooltip(shape_ratio_height, QT_TR_NOOP("Height part of the shape's aspect ratio"));
  configure_toolbar_spinbox(shape_ratio_height, 56);
  shape_pixel.ratio_widgets.push_back(add_shape_style_widget(shape_ratio_height, shape_style_tools));
  // Fixed Size, and the size of the shape being worked on: the pixel pair.
  shape_pixel.size_widgets.push_back(add_shape_style_label(QT_TR_NOOP("Width:"), shape_draw_tools));
  auto* shape_fixed_width = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  shape_fixed_width->set_context_provider(document_axis_context(true));
  shape_fixed_width->setObjectName(QStringLiteral("shapeFixedWidthSpin"));
  shape_fixed_width->setRange(1, 30000);
  shape_fixed_width->setValue(has_active_document() ? document().width() : 1024);
  configure_toolbar_spinbox(shape_fixed_width, 62);
  shape_fixed_width->setKeyboardTracking(false);  // a typed size resizes the shape once
  shape_pixel.size_widgets.push_back(add_shape_style_widget(shape_fixed_width, shape_draw_tools));
  shape_pixel.size_width_spin = shape_fixed_width;
  auto* shape_size_swap = make_swap_dimensions_button("shapeFixedSizeSwapButton");
  shape_pixel.size_widgets.push_back(add_shape_style_widget(shape_size_swap, shape_draw_tools));
  shape_pixel.size_widgets.push_back(
      label_after_swap_button(add_shape_style_label(QT_TR_NOOP("Height:"), shape_draw_tools)));
  auto* shape_fixed_height = new UnitIntSpinBox(SpinUnit::Pixels, toolbar);
  shape_fixed_height->set_context_provider(document_axis_context(false));
  shape_fixed_height->setObjectName(QStringLiteral("shapeFixedHeightSpin"));
  shape_fixed_height->setRange(1, 30000);
  shape_fixed_height->setValue(has_active_document() ? document().height() : 768);
  configure_toolbar_spinbox(shape_fixed_height, 62);
  shape_fixed_height->setKeyboardTracking(false);
  shape_pixel.size_widgets.push_back(add_shape_style_widget(shape_fixed_height, shape_draw_tools));
  shape_pixel.size_height_spin = shape_fixed_height;
  const auto apply_shape_style_settings = [this, shape_style_combo, shape_ratio_width, shape_ratio_height] {
    auto& options = *shape_pixel_options_;
    switch (shape_style_combo->currentIndex()) {
      case 1:
        options.size_style = CanvasWidget::MarqueeStyle::FixedRatio;
        break;
      case 2:
        options.size_style = CanvasWidget::MarqueeStyle::FixedSize;
        break;
      default:
        options.size_style = CanvasWidget::MarqueeStyle::Normal;
        break;
    }
    options.ratio_w = shape_ratio_width->value();
    options.ratio_h = shape_ratio_height->value();
    if (canvas_ != nullptr) {
      canvas_->set_shape_style(options.size_style);
      const auto fixed = options.fixed_size_for_canvas();
      canvas_->set_shape_fixed_size(fixed.width(), fixed.height());
    }
  };
  connect(shape_style_combo, &QComboBox::currentIndexChanged, this, [this, apply_shape_style_settings](int) {
    apply_shape_style_settings();
    refresh_options_bar();  // the size pair that shows follows the Style
  });
  connect(shape_ratio_width, &QDoubleSpinBox::valueChanged, this, [apply_shape_style_settings](double) {
    apply_shape_style_settings();
  });
  connect(shape_ratio_height, &QDoubleSpinBox::valueChanged, this, [apply_shape_style_settings](double) {
    apply_shape_style_settings();
  });
  // The pixel pair is the Style's Fixed Size, and while a shape's size is live it resizes
  // that shape: the pending pixel shape, or the selected shape layer or path through the
  // W / H fields' own (debounced, one undo step) path.
  const auto resize_live_shape = [this, shape_fixed_width, shape_fixed_height](bool width_changed) {
    if (!shape_pixel_options_->size_live) {
      return;
    }
    if (canvas_ != nullptr && canvas_->pending_pixel_shape_box().has_value()) {
      canvas_->set_pending_pixel_shape_size(QSize(shape_fixed_width->value(), shape_fixed_height->value()));
      return;
    }
    auto* target = width_changed ? vector_shape_width_spin_ : vector_shape_height_spin_;
    const int value = width_changed ? shape_fixed_width->value() : shape_fixed_height->value();
    if (target != nullptr && static_cast<int>(std::lround(target->value())) != value) {
      target->setValue(static_cast<double>(value));
    }
  };
  connect(shape_fixed_width, &QSpinBox::valueChanged, this,
          [this, apply_shape_style_settings, resize_live_shape](int value) {
            shape_pixel_options_->width = value;  // a typed size is also the next Fixed Size
            apply_shape_style_settings();
            resize_live_shape(true);
          });
  connect(shape_fixed_height, &QSpinBox::valueChanged, this,
          [this, apply_shape_style_settings, resize_live_shape](int value) {
            shape_pixel_options_->height = value;
            apply_shape_style_settings();
            resize_live_shape(false);
          });
  // Swap trades the values of the pair it sits in: the ratio's, or the pixel size's.
  connect(shape_ratio_swap, &QToolButton::clicked, this, [shape_ratio_width, shape_ratio_height] {
    const double width = shape_ratio_width->value();
    shape_ratio_width->setValue(shape_ratio_height->value());
    shape_ratio_height->setValue(width);
  });
  connect(shape_size_swap, &QToolButton::clicked, this, [shape_fixed_width, shape_fixed_height] {
    const int width = shape_fixed_width->value();
    shape_fixed_width->setValue(shape_fixed_height->value());
    shape_fixed_height->setValue(width);
  });
  shape_pixel.width = shape_fixed_width->value();
  shape_pixel.height = shape_fixed_height->value();
  apply_shape_style_settings();

  // Extra settings follow every shape-specific control at the end of the row.
  // A gear rather than an "Appearance..." text button (GitHub issue 556 follow-up): the room
  // went to the dash combo. Same 20 px rule as the bar's other icon buttons; it opens a dialog,
  // not a menu, and keeps focus so it is reachable by keyboard.
  vector_appearance_button_ = new QToolButton(toolbar);
  vector_appearance_button_->setObjectName(QStringLiteral("vectorAppearanceButton"));
  vector_appearance_button_->setIcon(simple_icon(QStringLiteral("gear")));
  vector_appearance_button_->setIconSize(QSize(16, 16));
  vector_appearance_button_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  vector_appearance_button_->setProperty("optionsBarMenuButton", true);
  bind_tooltip(vector_appearance_button_, QT_TR_NOOP("Shape Appearance..."));
  {
    QPointer<QToolButton> appearance_pointer(vector_appearance_button_);
    register_retranslation([appearance_pointer] {
      if (appearance_pointer != nullptr) {
        appearance_pointer->setAccessibleName(appearance_pointer->toolTip());
      }
    });
  }
  add_option_separator(vector_appearance_tools);
  add_option_widget(vector_appearance_button_, vector_appearance_tools);
  vector_shape_mode_option_widgets_.push_back(vector_appearance_button_);
  connect(vector_appearance_button_, &QToolButton::clicked, this, [this] { edit_active_shape_appearance(); });

  // Fill tool / Fill hotkey settings (independent of the brush; default 100% opacity, 0 softness).
  add_option_label(QT_TR_NOOP("Opacity:"), {CanvasTool::Fill});
  auto* fill_opacity = new QSpinBox(toolbar);
  fill_opacity->setObjectName(QStringLiteral("fillOpacitySpin"));
  fill_opacity->setRange(0, 100);  // 0..100 like the Brush bar's Opacity (issue 253); 0% fills nothing
  fill_opacity->setValue(canvas_defaults->fill_opacity());
  fill_opacity->setSuffix(percent_suffix());
  configure_toolbar_spinbox(fill_opacity, 52);
  add_option_widget(fill_opacity, {CanvasTool::Fill});
  auto* fill_opacity_slider = new QSlider(Qt::Horizontal, toolbar);
  fill_opacity_slider->setObjectName(QStringLiteral("fillOpacitySlider"));
  fill_opacity_slider->setProperty(kOptionsBarCollapsibleProperty, true);
  fill_opacity_slider->setRange(0, 100);
  fill_opacity_slider->setValue(canvas_defaults->fill_opacity());
  fill_opacity_slider->setFixedWidth(120);
  bind_tooltip(fill_opacity_slider, QT_TR_NOOP("Fill opacity for the Fill tool and Fill shortcut"));
  add_option_widget(fill_opacity_slider, {CanvasTool::Fill});
  add_option_label(QT_TR_NOOP("Soft:"), {CanvasTool::Fill});
  auto* fill_softness = new QSpinBox(toolbar);
  fill_softness->setObjectName(QStringLiteral("fillSoftnessSpin"));
  fill_softness->setRange(0, 100);
  fill_softness->setValue(canvas_defaults->fill_softness());
  fill_softness->setSuffix(percent_suffix());
  configure_toolbar_spinbox(fill_softness, 52);
  add_option_widget(fill_softness, {CanvasTool::Fill});
  auto* fill_softness_slider = new QSlider(Qt::Horizontal, toolbar);
  fill_softness_slider->setObjectName(QStringLiteral("fillSoftnessSlider"));
  fill_softness_slider->setProperty(kOptionsBarCollapsibleProperty, true);
  fill_softness_slider->setRange(0, 100);
  fill_softness_slider->setValue(canvas_defaults->fill_softness());
  fill_softness_slider->setFixedWidth(110);
  bind_tooltip(fill_softness_slider, QT_TR_NOOP("Soft edge feather for the Fill tool and Fill shortcut"));
  add_option_widget(fill_softness_slider, {CanvasTool::Fill});
  connect(fill_opacity, &QSpinBox::valueChanged, fill_opacity_slider, &QSlider::setValue);
  connect(fill_opacity_slider, &QSlider::valueChanged, fill_opacity, &QSpinBox::setValue);
  connect(fill_opacity, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_fill_opacity(value);
      schedule_save_tool_settings();
    }
  });
  connect(fill_softness, &QSpinBox::valueChanged, fill_softness_slider, &QSlider::setValue);
  connect(fill_softness_slider, &QSlider::valueChanged, fill_softness, &QSpinBox::setValue);
  connect(fill_softness, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_fill_softness(value);
      schedule_save_tool_settings();
    }
  });
  // Tolerance and Contiguous belong to the Fill tool's flood only (the Fill command fills the
  // whole selection). Same metric and range as the Magic Wand's Tol.
  add_option_separator({CanvasTool::Fill});
  add_option_label(QT_TR_NOOP("Tolerance:"), {CanvasTool::Fill});
  auto* fill_tolerance = new QSpinBox(toolbar);
  fill_tolerance->setObjectName(QStringLiteral("fillToleranceSpin"));
  fill_tolerance->setRange(0, 255);
  fill_tolerance->setValue(canvas_defaults->fill_tolerance());
  configure_toolbar_spinbox(fill_tolerance, 46);
  bind_tooltip(fill_tolerance,
               QT_TR_NOOP("How far a pixel's color may differ from the clicked color and still be filled"));
  add_option_widget(fill_tolerance, {CanvasTool::Fill});
  connect(fill_tolerance, &QSpinBox::valueChanged, this, [this](int value) {
    if (canvas_ != nullptr) {
      canvas_->set_fill_tolerance(value);
      schedule_save_tool_settings();
    }
  });
  fill_contiguous_check_ = new CheckGlyphBox(tr("Contiguous"), toolbar);
  fill_contiguous_check_->setObjectName(QStringLiteral("fillContiguousCheck"));
  fill_contiguous_check_->setChecked(canvas_defaults->fill_contiguous());
  bind_tooltip(fill_contiguous_check_, QT_TR_NOOP("Limit the fill to pixels connected to the click"));
  add_option_separator({CanvasTool::Fill});
  add_option_widget(fill_contiguous_check_, {CanvasTool::Fill});
  connect(fill_contiguous_check_, &QCheckBox::toggled, this, [this](bool checked) {
    if (canvas_ != nullptr) {
      canvas_->set_fill_contiguous(checked);
      save_tool_settings();
    }
  });

  // Zoom tool options (docs/view-navigation-zoom-tool.md), Photoshop's row: the Zoom In /
  // Zoom Out click direction (tools/zoomToolZoomsOut; Alt inverts it), Scrubby
  // Zoom, then the 100% / Fit Screen / Fill Screen view presets. Every widget
  // carries optionsBarAllowedWhileLocked: the Zoom tool works while a preview
  // dialog locks editing, so its row stays enabled then (refresh_options_bar).
  const auto allow_while_locked = [](QWidget* widget) {
    widget->setProperty("optionsBarAllowedWhileLocked", true);
  };
  zoom_in_mode_action_ =
      add_option_action(simple_icon(QStringLiteral("zoomIn")), QT_TR_NOOP("Zoom In"), {CanvasTool::Zoom});
  zoom_in_mode_action_->setObjectName(QStringLiteral("zoomInModeAction"));
  allow_while_locked(option_actions_.back().first);
  zoom_out_mode_action_ =
      add_option_action(simple_icon(QStringLiteral("zoomOut")), QT_TR_NOOP("Zoom Out"), {CanvasTool::Zoom});
  zoom_out_mode_action_->setObjectName(QStringLiteral("zoomOutModeAction"));
  allow_while_locked(option_actions_.back().first);
  auto* zoom_mode_group = new QActionGroup(this);
  zoom_mode_group->setExclusive(true);
  for (auto* action : {zoom_in_mode_action_, zoom_out_mode_action_}) {
    action->setCheckable(true);
    zoom_mode_group->addAction(action);
  }
  zoom_in_mode_action_->setChecked(!canvas_defaults->zoom_tool_zooms_out());
  zoom_out_mode_action_->setChecked(canvas_defaults->zoom_tool_zooms_out());
  connect(zoom_mode_group, &QActionGroup::triggered, this, [this](QAction* action) {
    const bool zooms_out = action == zoom_out_mode_action_;
    current_zoom_tool_zooms_out_ = zooms_out;
    if (canvas_ != nullptr) {
      canvas_->set_zoom_tool_zooms_out(zooms_out);
      save_tool_settings();
    }
  });
  add_option_separator({CanvasTool::Zoom});
  // Scrubby Zoom (GitHub issue 51, Photoshop's gesture): a persisted view
  // preference (tools/zoomScrubby, default off) mirrored into every session
  // canvas.
  zoom_scrubby_check_ = new CheckGlyphBox(tr("Scrubby Zoom"), toolbar);
  allow_while_locked(zoom_scrubby_check_);
  zoom_scrubby_check_->setObjectName(QStringLiteral("zoomScrubbyCheck"));
  zoom_scrubby_check_->setChecked(canvas_defaults->zoom_scrubby());
  bind_tooltip(zoom_scrubby_check_,
               QT_TR_NOOP("Drag right to zoom in and left to zoom out around the point you pressed. "
                          "Off: drag a rectangle to zoom to it"));
  add_option_widget(zoom_scrubby_check_, {CanvasTool::Zoom});
  connect(zoom_scrubby_check_, &QCheckBox::toggled, this, [this](bool checked) {
    current_zoom_scrubby_ = checked;
    if (canvas_ != nullptr) {
      canvas_->set_zoom_scrubby(checked);
      save_tool_settings();
    }
  });
  add_option_separator({CanvasTool::Zoom});
  // The view presets call the canvas directly (the View menu actions do the
  // same), so the row does not depend on the menu build order. The Hand tool's
  // row shows the same three buttons (GitHub issue 303); Photoshop's Scroll All
  // Windows is left out because Patchy has no multi-window scroll sync.
  const auto add_zoom_view_button = [this, toolbar, add_option_widget, allow_while_locked](
                                        const char* source, const QString& object_name, const char* tooltip,
                                        std::function<void(CanvasWidget&)> apply) {
    auto* button = new QPushButton(tr(source), toolbar);
    button->setObjectName(object_name);
    bind_tooltip(button, tooltip);
    allow_while_locked(button);
    add_option_widget(button, {CanvasTool::Zoom, CanvasTool::Pan});
    connect(button, &QPushButton::clicked, this, [this, apply] {
      if (canvas_ != nullptr) {
        apply(*canvas_);
      }
    });
    return button;
  };
  zoom_actual_pixels_button_ =
      add_zoom_view_button(QT_TR_NOOP("100%"), QStringLiteral("zoomActualPixelsButton"),
                           QT_TR_NOOP("Show the image at actual pixels (View > Actual Pixels)"),
                           [](CanvasWidget& canvas) { canvas.set_view_zoom_centered(1.0); });
  zoom_fit_screen_button_ =
      add_zoom_view_button(QT_TR_NOOP("Fit Screen"), QStringLiteral("zoomFitScreenButton"),
                           QT_TR_NOOP("Fit the whole image in the window (View > Fit on Screen)"),
                           [](CanvasWidget& canvas) { canvas.fit_to_view(); });
  zoom_fill_screen_button_ =
      add_zoom_view_button(QT_TR_NOOP("Fill Screen"), QStringLiteral("zoomFillScreenButton"),
                           QT_TR_NOOP("Zoom until the image fills the window (View > Fill Screen)"),
                           [](CanvasWidget& canvas) { canvas.fill_to_view(); });

  // Rotate View (docs/view-navigation-rotation.md): the view's angle, typed or read back
  // while dragging, and Reset View, which turns the view upright.
  add_option_label(QT_TR_NOOP("Rotation Angle:"), {CanvasTool::RotateView});
  rotate_view_angle_spin_ = new UnitSpinBox(SpinUnit::Degrees, toolbar);
  rotate_view_angle_spin_->setObjectName(QStringLiteral("rotateViewAngleSpin"));
  rotate_view_angle_spin_->setRange(-180.0, 180.0);
  rotate_view_angle_spin_->setDecimals(1);
  rotate_view_angle_spin_->setWrapping(true);
  rotate_view_angle_spin_->setSingleStep(15.0);
  rotate_view_angle_spin_->setKeyboardTracking(false);
  rotate_view_angle_spin_->setMinimumWidth(ui_text_length(72));
  configure_dialog_spinbox(rotate_view_angle_spin_, 72);
  allow_while_locked(rotate_view_angle_spin_);
  bind_tooltip(rotate_view_angle_spin_,
               QT_TR_NOOP("The view's angle, clockwise. Only the view turns; the image does not change"));
  add_option_widget(rotate_view_angle_spin_, {CanvasTool::RotateView});
  register_retranslation([this] {
    if (rotate_view_angle_spin_ != nullptr) {
      rotate_view_angle_spin_->refresh_suffix();
    }
  });
  connect(rotate_view_angle_spin_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    if (canvas_ != nullptr && !syncing_rotate_view_angle_) {
      canvas_->set_view_rotation(value);
    }
  });
  rotate_view_reset_button_ = new QPushButton(tr("Reset View"), toolbar);
  rotate_view_reset_button_->setObjectName(QStringLiteral("rotateViewResetButton"));
  bind_widget_text(rotate_view_reset_button_, QT_TR_NOOP("Reset View"));
  bind_tooltip(rotate_view_reset_button_,
               QT_TR_NOOP("Turn the view upright and turn its flips off (View > Rotate View > Reset View)"));
  allow_while_locked(rotate_view_reset_button_);
  add_option_widget(rotate_view_reset_button_, {CanvasTool::RotateView});
  connect(rotate_view_reset_button_, &QPushButton::clicked, this, [this] {
    if (canvas_ != nullptr) {
      canvas_->reset_view_turn();
    }
  });

  add_option_label(QT_TR_NOOP("Font:"), {CanvasTool::Text, CanvasTool::TypeMask});
  text_font_combo_ = new FontPickerCombo(toolbar);
  text_font_combo_->setObjectName(QStringLiteral("textFontCombo"));
  // GitHub issue 91: narrower closed controls keep the Text row on one line at
  // 1366 px; the family popup sizes itself, and the style list opens wider.
  text_font_combo_->setFixedWidth(ui_text_length(160));
  add_option_widget(text_font_combo_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Photoshop's style picker: the family's OWN face list, and the only face control in the bar
  // (no B/I buttons, like Photoshop). A family with no italic simply does not offer one, and
  // Ctrl+B / Ctrl+I toggle the real face during a session, falling back to faux when the family
  // lacks that axis.
  text_style_combo_ = new PopupAwareComboBox(toolbar);
  text_style_combo_->setObjectName(QStringLiteral("textStyleCombo"));
  bind_tooltip(text_style_combo_, QT_TR_NOOP("Font style"));
  text_style_combo_->setFixedWidth(ui_text_length(104));
  text_style_combo_->view()->setMinimumWidth(ui_text_length(170));
  // The font and style last used (GitHub issue 884). Here, not in load_tool_settings: that runs
  // with the first document, which may already show the font of a text layer it opened.
  show_startup_type_font(/*use_stored=*/true);
  add_option_widget(text_style_combo_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Font and style | Size | Bold, Italic, Underline (GitHub issues 343, 673).
  add_option_separator({CanvasTool::Text, CanvasTool::TypeMask});
  add_option_label(QT_TR_NOOP("Size:"), {CanvasTool::Text, CanvasTool::TypeMask});
  text_size_spin_ = new UnitSpinBox(SpinUnit::Points, toolbar);
  text_size_spin_->setObjectName(QStringLiteral("textSizeSpin"));
  text_size_spin_->set_context_provider([this] {
    return UnitConversionContext{has_active_document() ? text_size_ppi(document()) : 300.0, 0.0};
  });
  // Photoshop's type size shows at most two decimals and drops trailing zeros ("12 pt",
  // "14.45 pt"). Text sizes are whole pixels underneath (text_points_to_pixels), so two
  // decimals round-trip every pixel size below 7200 ppi; a third was false precision.
  text_size_spin_->setDecimals(2);
  text_size_spin_->set_trim_trailing_zeros(true);
  text_size_spin_->setRange(0.01, 10000.0);
  // Applies on Enter, focus loss or a step, like the Character panel fields: with no session
  // every value change commits a re-render of each selected text layer as an undo step, so
  // typing "120" must not land three of them.
  text_size_spin_->setKeyboardTracking(false);
  // Typing accepts up to 10000 pt, but the popup slider stays usable at 0..200.
  text_size_spin_->setProperty(kToolbarSpinboxSliderMaxProperty, 200.0);
  text_size_spin_->setSingleStep(0.25);
  // 48 px at the default document's 72 ppi = 48 pt (startup builds the bar with
  // no document open).
  text_size_spin_->setValue(has_active_document() ? text_pixels_to_points(48, document()) : 48.0);
  text_size_auto_points_ = text_size_spin_->value();
  // Sized for a realistic widest value; the trimmed max ("10000 pt") is narrower.
  text_size_spin_->setProperty(kToolbarSpinboxWidthSampleProperty, 888.88);
  configure_toolbar_spinbox(text_size_spin_, 60);
  add_option_widget(text_size_spin_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Anti-alias lives in the Character panel and Type > Anti-Alias (GitHub issue 673); the bar
  // keeps the next new layer's value in text_anti_alias_ (tools/textSmoothing).
  text_anti_alias_ = std::clamp(
      app_settings().value(QStringLiteral("tools/textSmoothing"), kDefaultTextAntiAlias).toInt(), 0, 16);
  // Size | Bold, Italic, Underline (GitHub issue 673): the Character panel's faux bold, faux
  // italic and underline toggles, the same state and apply path. Qt::NoFocus like the panel's
  // buttons, so a press never commits a live session.
  {
    const auto make_style_toggle = [toolbar](const char* object_name, int icon) {
      auto* button = new QPushButton(toolbar);
      button->setObjectName(QLatin1String(object_name));
      button->setIcon(text_character_style_icon(icon));
      // The panel's size: the letter glyphs read small at the default 16 px.
      button->setIconSize(QSize(20, 20));
      button->setCheckable(true);
      button->setFixedSize(30, 26);
      button->setFocusPolicy(Qt::NoFocus);
      return button;
    };
    text_faux_bold_button_ = make_style_toggle("textFauxBoldButton", 8);
    bind_tooltip(text_faux_bold_button_, QT_TR_NOOP("Bold (faux bold: thickens the current face)"));
    text_faux_italic_button_ = make_style_toggle("textFauxItalicButton", 9);
    bind_tooltip(text_faux_italic_button_, QT_TR_NOOP("Italic (faux italic: slants the current face)"));
    text_underline_button_ = make_style_toggle("textUnderlineButton", 4);
    bind_tooltip(text_underline_button_, QT_TR_NOOP("Underline"));
    add_option_separator({CanvasTool::Text, CanvasTool::TypeMask});
    for (QPushButton* button : {text_faux_bold_button_, text_faux_italic_button_, text_underline_button_}) {
      add_option_widget(button, {CanvasTool::Text, CanvasTool::TypeMask});
    }
    connect(text_faux_bold_button_, &QPushButton::clicked, this,
            [this](bool on) { apply_text_character_faux_bold_to_active_editor(on); });
    connect(text_faux_italic_button_, &QPushButton::clicked, this,
            [this](bool on) { apply_text_character_faux_italic_to_active_editor(on); });
    connect(text_underline_button_, &QPushButton::clicked, this,
            [this](bool on) { apply_text_character_style_to_active_editor(4, on); });
  }
  // No "Color:" label (Photoshop has none either): the swatch and its tooltip name it, and
  // the Type row must fit one line at 1366 px (GitHub issue 91). It is the shape bar's
  // Fill/Stroke swatch button, a framed chip of the color (GitHub issue 343).
  text_color_button_ = new QToolButton(toolbar);
  text_color_button_->setObjectName(QStringLiteral("textColorButton"));
  bind_tooltip(text_color_button_, QT_TR_NOOP("Text color"));
  // configure_swatch_button sets Qt::NoFocus like the session buttons below: keyboard focus
  // stays in the editor, so typing after a color pick replaces the selected "Type"
  // placeholder (GitHub issue 175). The alignment buttons take Tab focus only (one Tab stop for
  // the group, issue 440 follow-up): a click never takes the keyboard from a live session.
  configure_swatch_button(text_color_button_);
  add_option_separator({CanvasTool::Text});
  add_option_widget(text_color_button_, {CanvasTool::Text});
  // Ragged-lines glyphs instead of L / C / R letters, which needed an "Align:" label to
  // read; sync_text_orientation_controls_from_editor swaps in the column glyphs for
  // vertical type.
  auto* text_alignment_group = new QButtonGroup(toolbar);
  text_alignment_group->setExclusive(true);
  text_alignment_group_ = text_alignment_group;
  text_align_left_button_ = new QPushButton(toolbar);
  text_align_left_button_->setIcon(text_alignment_icon(Qt::AlignLeft, false));
  text_align_left_button_->setObjectName(QStringLiteral("textAlignLeftButton"));
  text_align_left_button_->setCheckable(true);
  text_align_left_button_->setChecked(true);
  bind_tooltip(text_align_left_button_, QT_TR_NOOP("Align Left"));
  text_align_left_button_->setFixedSize(30, 26);
  text_align_left_button_->setFocusPolicy(Qt::TabFocus);
  text_alignment_group->addButton(text_align_left_button_);
  add_option_separator({CanvasTool::Text, CanvasTool::TypeMask});
  add_option_widget(text_align_left_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  text_align_center_button_ = new QPushButton(toolbar);
  text_align_center_button_->setIcon(text_alignment_icon(Qt::AlignHCenter, false));
  text_align_center_button_->setObjectName(QStringLiteral("textAlignCenterButton"));
  text_align_center_button_->setCheckable(true);
  bind_tooltip(text_align_center_button_, QT_TR_NOOP("Align Center"));
  text_align_center_button_->setFixedSize(30, 26);
  text_align_center_button_->setFocusPolicy(Qt::TabFocus);
  text_alignment_group->addButton(text_align_center_button_);
  add_option_widget(text_align_center_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  text_align_right_button_ = new QPushButton(toolbar);
  text_align_right_button_->setIcon(text_alignment_icon(Qt::AlignRight, false));
  text_align_right_button_->setObjectName(QStringLiteral("textAlignRightButton"));
  text_align_right_button_->setCheckable(true);
  bind_tooltip(text_align_right_button_, QT_TR_NOOP("Align Right"));
  text_align_right_button_->setFixedSize(30, 26);
  text_align_right_button_->setFocusPolicy(Qt::TabFocus);
  text_alignment_group->addButton(text_align_right_button_);
  add_option_widget(text_align_right_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Justify on top of L / C / R (GitHub issue 673): L, C and R show the last line, so Center +
  // Justify is Justify (last line centered); Justify all shows Justify with none of the three.
  // An independent toggle, so it opens the Vertical / RTL section rather than joining the
  // exclusive L / C / R group (issue 673 follow-up). Qt::NoFocus like the Vertical toggle.
  text_justify_button_ = new QPushButton(toolbar);
  text_justify_button_->setIcon(text_alignment_icon(Qt::AlignJustify, false));
  text_justify_button_->setObjectName(QStringLiteral("textJustifyButton"));
  text_justify_button_->setCheckable(true);
  bind_tooltip(text_justify_button_,
               QT_TR_NOOP("Justify: spread lines to both edges; the last line follows Left, Center or Right"));
  text_justify_button_->setFixedSize(30, 26);
  text_justify_button_->setFocusPolicy(Qt::NoFocus);
  add_option_separator({CanvasTool::Text, CanvasTool::TypeMask});
  add_option_widget(text_justify_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Photoshop's "Toggle text orientation": one Type tool with a vertical switch instead of a
  // second tool. Qt::NoFocus like the session buttons, so toggling never auto-commits.
  // Vertical and RTL are icon buttons (a T with a down arrow, a T over a left arrow; issue 673
  // follow-up): the words stay as their accessible names and the tooltips explain them.
  text_orientation_button_ = new QPushButton(toolbar);
  text_orientation_button_->setIcon(text_flow_toggle_icon(true));
  text_orientation_button_->setIconSize(QSize(20, 20));
  text_orientation_button_->setObjectName(QStringLiteral("textOrientationButton"));
  text_orientation_button_->setCheckable(true);
  text_orientation_button_->setChecked(false);
  bind_tooltip(text_orientation_button_, QT_TR_NOOP("Vertical text: columns read top to bottom, right to left"));
  text_orientation_button_->setFixedSize(30, 26);
  text_orientation_button_->setFocusPolicy(Qt::NoFocus);
  add_option_widget(text_orientation_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  // Paragraph direction as one toggle (GitHub issue 673): checked only for an explicit right to
  // left paragraph; a press sets right to left, a second press left to right. The Paragraph
  // panel's Direction list and Type > Direction keep Auto.
  text_rtl_button_ = new QPushButton(toolbar);
  text_rtl_button_->setIcon(text_flow_toggle_icon(false));
  text_rtl_button_->setIconSize(QSize(20, 20));
  text_rtl_button_->setObjectName(QStringLiteral("textRtlButton"));
  text_rtl_button_->setCheckable(true);
  bind_tooltip(text_rtl_button_,
               QT_TR_NOOP("Right to left paragraph direction (press again for left to right)"));
  text_rtl_button_->setFixedSize(30, 26);
  text_rtl_button_->setFocusPolicy(Qt::NoFocus);
  add_option_widget(text_rtl_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  register_retranslation([this] {
    text_orientation_button_->setAccessibleName(tr("Vertical"));
    text_rtl_button_->setAccessibleName(tr("RTL"));
  });
  add_option_separator({CanvasTool::Text});
  text_warp_button_ = new QPushButton(tr("Warp..."), toolbar);
  bind_widget_text(text_warp_button_, QT_TR_NOOP("Warp..."));
  text_warp_button_->setObjectName(QStringLiteral("textWarpButton"));
  bind_tooltip(text_warp_button_, QT_TR_NOOP("Warp Text (Photoshop-style styles: arc, flag, fish, ...)"));
  // Qt::NoFocus so the press does not auto-commit the session before request_warp_text_dialog
  // can note its selection and reopen it afterwards (GitHub issue 175).
  text_warp_button_->setFocusPolicy(Qt::NoFocus);
  add_option_widget(text_warp_button_, {CanvasTool::Text});
  // Character panel: works on the LIVE editor session, so Qt::NoFocus is load-bearing here
  // exactly like the session apply/cancel buttons (a focus-taking button would fire the
  // editor's focus-loss auto-commit on mouse press).
  text_character_button_ = new QPushButton(tr("Character..."), toolbar);
  bind_widget_text(text_character_button_, QT_TR_NOOP("Character..."));
  text_character_button_->setObjectName(QStringLiteral("textCharacterButton"));
  bind_tooltip(text_character_button_, QT_TR_NOOP("Character panel (leading, tracking, glyph scales)"));
  text_character_button_->setFocusPolicy(Qt::NoFocus);
  add_option_separator({CanvasTool::Text, CanvasTool::TypeMask});
  add_option_widget(text_character_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  connect(text_character_button_, &QPushButton::clicked, this, [this] { open_text_character_dialog(); });
  // Paragraph panel: same live-session rules as the Character panel (Qt::NoFocus).
  text_paragraph_button_ = new QPushButton(tr("Paragraph..."), toolbar);
  bind_widget_text(text_paragraph_button_, QT_TR_NOOP("Paragraph..."));
  text_paragraph_button_->setObjectName(QStringLiteral("textParagraphButton"));
  bind_tooltip(text_paragraph_button_, QT_TR_NOOP("Paragraph panel (alignment, indents, spacing)"));
  text_paragraph_button_->setFocusPolicy(Qt::NoFocus);
  add_option_widget(text_paragraph_button_, {CanvasTool::Text, CanvasTool::TypeMask});
  connect(text_paragraph_button_, &QPushButton::clicked, this, [this] { open_text_paragraph_dialog(); });
  connect(text_font_combo_, &QFontComboBox::currentFontChanged, this, [this](const QFont& chosen) {
    // Repopulate before applying: apply_text_family_to_active_editor renders with the style the
    // combo is showing, and the outgoing family's style list may not contain it.
    refresh_text_style_combo(chosen.family(), current_text_style_name());
    text_family_changed_ = true;
    apply_text_family_to_active_editor();
  });
  // The row the list is on already changes nothing above, and the selected layer can have another
  // font all the same: after Find Matching Font's Use Font, or a cancelled edit.
  connect(text_font_combo_, &QComboBox::activated, this, [this](int) {
    if (!std::exchange(text_family_changed_, false)) {
      reapply_text_family_to_layers();
    }
  });
  connect(text_style_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { apply_text_style_to_active_editor(); });
  // The next launch starts with the pair the user picked (GitHub issue 884). `activated` is only
  // ever the user, the row the list is already on included, and it comes after the pick was
  // applied. A style whose edit was cancelled is not on show any more, so it is not a pick.
  connect(text_font_combo_, &QComboBox::activated, this, [this](int index) {
    remember_type_font(text_font_combo_->itemText(index), current_text_style_name());
  });
  connect(text_style_combo_, &QComboBox::activated, this, [this](int index) {
    if (text_style_combo_->currentIndex() == index) {
      remember_type_font(text_font_combo_->currentFont().family(), current_text_style_name());
    }
  });
  connect_text_list_previews();  // after the slots above: a pick is applied before it settles
  apply_text_value_typed_again(
      *text_size_spin_,
      [this] {
        return edited_letters_differ(
            [](const QTextCharFormat& format) { return format.property(kTextExactSizeFormatProperty).toDouble(); });
      },
      [this] { apply_text_size_to_active_editor(); });
  connect(text_size_spin_, &QDoubleSpinBox::valueChanged, this,
          [this](double) {
    apply_text_size_to_active_editor();
    refresh_document_info();
  });
  connect(text_color_button_, &QToolButton::clicked, this, [this] { choose_text_color(); });
  // The controls that need the keyboard while in use hand it back to a live session once the
  // pick lands: a popup choice, or Enter in the size field. editingFinished on focus loss finds
  // the spin no longer focused, except when its slider popup opens: Qt sends that FocusOut while
  // the field still holds focus, and an active popup tells the two apart.
  for (QComboBox* combo : {static_cast<QComboBox*>(text_font_combo_), text_style_combo_}) {
    connect(combo, QOverload<int>::of(&QComboBox::activated), this, [this](int) { return_keyboard_to_text_editor(); });
  }
  if (auto* fonts = qobject_cast<FontPickerCombo*>(text_font_combo_); fonts != nullptr) {
    // With or without a pick, and with no session too: the box is a text field, so a letter key
    // would go into the font's name (GitHub issue 890).
    connect(fonts, &FontPickerCombo::list_closed, this,
            [this, fonts] { queue_keyboard_return_from_options_bar(fonts); });
  }
  connect(text_size_spin_, &QAbstractSpinBox::editingFinished, this, [this] {
    if (text_size_spin_->hasFocus() && QApplication::activePopupWidget() == nullptr) {
      return_keyboard_to_text_editor();
    }
  });
  connect(text_align_left_button_, &QPushButton::clicked, this,
          [this] { apply_text_alignment_base_from_options_bar(QStringLiteral("left")); });
  connect(text_align_center_button_, &QPushButton::clicked, this,
          [this] { apply_text_alignment_base_from_options_bar(QStringLiteral("center")); });
  connect(text_align_right_button_, &QPushButton::clicked, this,
          [this] { apply_text_alignment_base_from_options_bar(QStringLiteral("right")); });
  connect(text_justify_button_, &QPushButton::clicked, this,
          [this](bool on) { apply_text_justify_from_options_bar(on); });
  connect(text_rtl_button_, &QPushButton::clicked, this, [this](bool on) {
    apply_text_direction_to_active_editor(on ? Qt::RightToLeft : Qt::LeftToRight);
  });
  connect(text_warp_button_, &QPushButton::clicked, this, [this] { request_warp_text_dialog(); });
  connect(text_orientation_button_, &QPushButton::toggled, this,
          [this](bool checked) { apply_text_orientation(checked); });
  // Session apply/cancel, shown only while an inline text editor is open (the
  // text controls above stay visible too -- they apply live to the editor, so
  // unlike a transform session the bar keeps them).  Qt::NoFocus is load-bearing:
  // a focus-taking button would fire the editor's focus-loss auto-commit on
  // mouse press, committing the text before a Cancel click could cancel it.
  text_apply_button_ = new QPushButton(toolbar);
  text_apply_button_->setObjectName(QStringLiteral("textApplyButton"));
  text_apply_button_->setIcon(simple_icon(QStringLiteral("ok")));
  bind_tooltip(text_apply_button_, QT_TR_NOOP("Apply text edit"));
  text_apply_button_->setFixedWidth(30);
  text_apply_button_->setIconSize(QSize(20, 20));
  text_apply_button_->setProperty("optionsSessionButton", true);
  text_apply_button_->setFocusPolicy(Qt::NoFocus);
  options_flow->addWidget(text_apply_button_);
  text_cancel_button_ = new QPushButton(toolbar);
  text_cancel_button_->setObjectName(QStringLiteral("textCancelButton"));
  text_cancel_button_->setIcon(simple_icon(QStringLiteral("cancel")));
  bind_tooltip(text_cancel_button_, QT_TR_NOOP("Cancel text edit"));
  text_cancel_button_->setFixedWidth(30);
  text_cancel_button_->setIconSize(QSize(20, 20));
  text_cancel_button_->setProperty("optionsSessionButton", true);
  text_cancel_button_->setFocusPolicy(Qt::NoFocus);
  options_flow->addWidget(text_cancel_button_);
  connect(text_apply_button_, &QPushButton::clicked, this, [this] { commit_active_text_editor(); });
  connect(text_cancel_button_, &QPushButton::clicked, this, [this] { cancel_active_text_editor(); });

  // Every "Label:" before a numeric field is that field's scrub handle
  // (GitHub issue 46; install_scrub_labels_in pairs them by layout order, nested
  // groups such as Feather included, so a new label+field pair opts in by itself).
  install_scrub_labels_in(options_content);

  // Every list on the bar opens below its box (GitHub issue 613), whatever the style.
  open_options_bar_lists_below(*toolbar);

  // Export the cross-phase locals bind_action_translations() still needs.
  ctx.options_toolbar = toolbar;
  ctx.brush_smaller_action = brush_smaller_action;
  ctx.brush_larger_action = brush_larger_action;
  ctx.brush_much_smaller_action = brush_much_smaller_action;
  ctx.brush_much_larger_action = brush_much_larger_action;
}

void MainWindow::sync_transform_type_buttons() {
  const bool free_transform = canvas_ != nullptr && canvas_->free_transform_active();
  const auto mode = canvas_ != nullptr ? canvas_->free_transform_distort_mode() : TransformDistortMode::None;
  for (auto* button : transform_type_buttons_) {
    if (button != nullptr) {
      button->setChecked(free_transform && button->property(kTransformTypeModeProperty).toInt() == static_cast<int>(mode));
    }
  }
}

}  // namespace patchy::ui
