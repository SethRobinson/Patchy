#pragma once

#include "ui/curved_slider.hpp"
#include "ui/theme_qss.hpp"
#include "ui/unit_spin_box.hpp"

#include <QCheckBox>
#include <QColor>
#include <QPoint>
#include <QFont>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QMessageBox>
#include <QRadioButton>
#include <QSizeGrip>
#include <QStyleOptionButton>

#include <exception>
#include <initializer_list>
#include <limits>
#include <optional>
#include <vector>

class QAction;
class QBoxLayout;
class QComboBox;
class QDialog;
class QIcon;
class QAbstractSpinBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QStyleOptionMenuItem;
class QDialogButtonBox;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace patchy::ui {

// Derived font sizes. A QFont carries its size in EITHER points OR pixels, and
// the unused accessor returns -1; macOS resolves inherited widget fonts by pixel
// size, so pointSizeF() is -1 there. That makes the obvious
// `f.setPointSizeF(f.pointSizeF() * 0.85)` ask for -0.85, which Qt refuses with
// "QFont::setPointSizeF: Point size <= 0" while leaving the font untouched, so
// text meant to be smaller renders at full size. Clamping the result with
// std::max(7.0, ...) only silences the warning; the size is then pinned to the
// floor instead of scaled, which is the same bug without the diagnostic. These
// helpers adjust whichever unit the font actually carries and leave a font that
// declares neither alone.
void scale_font_size(QFont& font, double scale);
[[nodiscard]] QFont scaled_font(QFont font, double scale);
// Additive sibling: shifts the size by `size_delta` points or pixels, and sets bold.
[[nodiscard]] QFont offset_font(QFont font, int size_delta, bool bold);

// Selects the whole text whenever the edit gains focus, so typing replaces the
// old value instead of appending to it (GitHub issues 66 and 68). The select
// runs queued, after the click that gave focus has placed its caret; a drag
// that follows the click still selects its own range.
void select_all_on_focus(QLineEdit& edit);
// Same for a spin box, which takes the focus itself and forwards the event to
// its line edit directly (a filter on the line edit never sees it).
void select_all_on_focus(QAbstractSpinBox& spin);

// `width` is a minimum: the box grows to keep its widest possible value text
// (prefix + min/max + suffix) clear of the trailing popup chevron. Set the
// range, decimals, prefix, and suffix BEFORE calling this.
void configure_toolbar_spinbox(QSpinBox* spin, int width);
void configure_toolbar_spinbox(QDoubleSpinBox* spin, int width);
// Set this double property on a toolbar spin box to cap its popup SLIDER below the
// spin box's maximum (the spin box itself keeps accepting larger typed values; the
// slider extends to the current value when it already sits above the cap).
inline constexpr char kToolbarSpinboxSliderMaxProperty[] = "patchy.popupSliderMax";
// Set this double property on a toolbar QDoubleSpinBox (before configure_toolbar_spinbox)
// to size it for that value's text instead of the min/max, for a field whose display
// drops trailing zeros (UnitSpinBox::set_trim_trailing_zeros) so the max text is not
// its widest realistic value.
inline constexpr char kToolbarSpinboxWidthSampleProperty[] = "patchy.toolbarSpinboxWidthSample";
// Set this bool property on a toolbar spin box (before configure_toolbar_spinbox) to make the
// measured width a minimum instead of a fixed width, so its layout can widen the box (the
// Layers panel's Opacity and Fill fields reach the panel's right edge, issue 680 follow-up).
inline constexpr char kToolbarSpinboxStretchProperty[] = "patchy.toolbarSpinboxStretch";
// A toolbar spin box whose prefix gives way when its row runs out of room (the Layers panel's
// "Opacity: " and "Fill: ", GitHub issue 693 follow-up). `set_toolbar_spinbox_prefix` replaces
// setPrefix: it records the label and shows it unless the prefix is dropped, so a language
// switch never brings a dropped label back. `set_toolbar_spinbox_prefix_dropped` hides or
// restores it and re-measures the box. `toolbar_spinbox_width_with_prefix` is the measured
// width of the box with or without its label, from the font and whichever state shows, so a
// layout decides from both before it changes anything.
void set_toolbar_spinbox_prefix(QSpinBox* spin, const QString& prefix);
void set_toolbar_spinbox_prefix_dropped(QSpinBox* spin, bool dropped);
[[nodiscard]] bool toolbar_spinbox_prefix_dropped(const QSpinBox* spin);
[[nodiscard]] int toolbar_spinbox_width_with_prefix(const QSpinBox* spin, bool with_prefix);
// Set this bool property on an integer toolbar spin box to give its popup slider the
// SliderCurve::FineLowEnd response (curved_slider.hpp) for size-like ranges.
inline constexpr char kToolbarSpinboxSliderCurvedProperty[] = "patchy.popupSliderCurved";
// Scrub handles (GitHub issue 46; docs/ui-conventions-dialogs.md). A label,
// the gap between it and its field, and the field itself form one scrub zone:
// - A horizontal drag past the drag distance changes `spin`'s value by one singleStep
//   per pixel, ten with Shift, a tenth with Alt (integer fields then move every ten
//   pixels); changing a modifier mid-drag continues from the current value. The
//   pointer wraps at the screen edge while the value can move farther in that direction,
//   on platforms that support pointer warping.
// - Moves between edges coalesce to the newest position in an event-loop pass (GitHub #700; the rule and
//   its test switch are at set_scrub_move_coalescing_for_testing below).
// - A scrub ends with the spin box's editingFinished, so undo paths that coalesce an
//   edit session record one step per scrub.
// - The SizeHor cursor shows wherever a press scrubs.
// - A press on the label or gap without a drag changes nothing. A press on the field
//   released without a drag enters text editing with the number selected. While the
//   field is being edited (after that click, Tab, or typing; until Enter, Esc or focus
//   loss) it is an ordinary text field: drags select text, clicks place the caret, the
//   I-beam shows. A scrub that started on an unfocused field gives focus back.
// `install_prefix_scrub` gives a prefixed spin box with no label (Layers panel
// Opacity/Fill) the field handle and makes its prefix text a label-like handle whose
// click also enters editing; so is the empty room left of the number, which is all that
// is left of the handle once the prefix is dropped. `install_scrub_labels_in` walks a
// container's layout (nested layouts, child containers, QScrollArea contents and
// QTabWidget pages included) and pairs every QLabel with letters in its text with the
// spin box it names: the label's buddy when that is a spin box, else the next item in
// layout order, looking past one QSlider; a spin box pairs directly, and a sub-layout
// or container widget pairs when its first control (sliders, spacers and unlettered
// labels passed over) is a spin box: a form row's "[slider] [spin]" or "[spin] - +"
// field pairs, a "[color button] [spin]" field does not, and a container whose own
// "Width" label comes first keeps its spins for that label. exec_dialog and run_non_modal_dialog call
// it on every dialog, and build_options_bar on the options bar, so a new label+field
// pair opts in by itself; surfaces built after their window is shown (the Filter
// Gallery's parameter panel) call it again. A spin box that received a handle carries
// the bool property kScrubHandleInstalledProperty, so repeated installs are no-ops. A
// label that must not become a handle (the "to" between a range's two fields) sets
// kScrubLabelExemptProperty. Tests: ui_dialog_scrub_labels_pair_every_row_shape,
// ui_options_bar_label_scrub_changes_spin_value, ui_options_bar_field_drag_scrubs_and_click_edits,
// ui_scrub_gap_and_modifiers_follow_the_zone_rules, ui_layer_opacity_prefix_scrub_is_one_undo_entry,
// ui_scrub_moves_coalesce_to_the_latest_position.
inline constexpr char kScrubHandleInstalledProperty[] = "patchy.scrubHandleInstalled";
inline constexpr char kScrubLabelExemptProperty[] = "patchy.scrubLabelExempt";
// True on a spin box while a scrub drags its value: set once the drag passes the drag
// distance, cleared just before the scrub's editingFinished. A field whose edits are
// expensive previews those values and commits once at editingFinished (the artboard
// X/Y/W/H fields); typed values and arrow steps arrive with it false.
inline constexpr char kScrubActiveProperty[] = "patchy.scrubActive";
[[nodiscard]] bool spin_box_scrub_active(const QAbstractSpinBox* spin);
// Whether a left press at `position` on `widget` is a scrub gesture's: `widget` is a label with a
// scrub handle, or the parent of one and `position` lies in the gap beside it. False while the
// field is disabled or read-only. The field itself is not asked about here.
[[nodiscard]] bool scrub_handle_at(const QWidget& widget, QPoint position);
// True while a scrub of any field is changing its value: from the move that passed the drag
// distance until just before the scrub's editingFinished. An edit that groups a field's
// values into one undo step by a pause between them (the shape bars' fields) does not end
// the group while this holds, so a drag that rests is still one step.
[[nodiscard]] bool scrub_in_progress();
void install_scrub_label(QLabel* label, QAbstractSpinBox* spin);
void install_prefix_scrub(QSpinBox* spin);
void install_scrub_labels_in(QWidget* container);
// Where `menu` starts the text of `reference` (one of its text actions), in pixels from the
// left of the item: the item padding plus the check/icon column, as the menu's own style
// (stylesheet, theme, platform) draws it. A QWidgetAction row indents its first label by this
// so the label lines up with the menu's item text (GitHub issue 517). Measured by drawing the
// item with and without its text and taking the first column the text changes, less the first
// glyph's left bearing; 0 when nothing could be measured.
[[nodiscard]] int menu_item_text_indent(QMenu& menu, QAction& reference);
// What `menu` hands its style to draw `action`, for a widget that draws the item itself: fills
// `option` but for the rects, which are the caller's.
void init_menu_item_option(const QMenu& menu, const QAction& action, QStyleOptionMenuItem& option);
void configure_dialog_spinbox(QSpinBox* spin, int width = 92);
// Number fields never rewrite their own text while the user types in them
// (docs/ui-conventions.md#number-fields): with keyboard tracking on, valueChanged fires
// per keystroke, and a handler that writes a value back (setValue, even an equal one,
// or setSuffix/setDecimals) reformats the text and moves the caret, so "2." turns into
// "2.00 in" and the next digit is refused. A handler that may be running for the field
// it updates sets the value through these: they leave a field that has keyboard focus
// alone when it already holds the value (to its decimals), so the typed text stays; a
// different value (a clamp or fold the handler applied) is still shown. Qt reformats the
// field itself on Enter and focus out.
[[nodiscard]] bool spin_box_is_being_typed_in(const QAbstractSpinBox* spin);
void set_spin_value_unless_typing(QDoubleSpinBox* spin, double value);
void set_spin_value_unless_typing(QSpinBox* spin, int value);
void configure_dialog_spinbox(QDoubleSpinBox* spin, int width = 92);
// Gives a dialog's OK and Cancel one width, the wider of the two (#591, #614): the older name
// of equalize_dialog_button_widths, for a dialog that sizes itself before it is shown.
void match_ok_cancel_widths(QDialogButtonBox& buttons);
// Large-button spin box styling (24px - / + buttons with readable glyphs; decrement left,
// increment far right). Append to a dialog's stylesheet AFTER all child widgets exist, and keep
// the selectors unprefixed: Qt ignores ::up-button/::down-button geometry under a descendant
// prefix, and applies sub-control rules unreliably to children created after the stylesheet.
[[nodiscard]] ThemedQss dialog_spinbox_button_style();
// The same buttons on one field, styled on the field itself, so the dialog's other fields keep
// their look and the field needs no more room than its number and the buttons. For a field that
// is made late, sits in a popup or a shared control, or is one of few. Call it after
// configure_dialog_spinbox, which hides the buttons, and after the range, decimals and suffix:
// a field without a minimum width gets spin_box_fitting_width.
void show_dialog_spin_step_buttons(QAbstractSpinBox* spin);
// The same for a field in a panel or a tight row: 20 px buttons in a lower field, whose width is
// the caller's.
void show_panel_spin_step_buttons(QAbstractSpinBox* spin);
// The least width in which `spin` shows every number of its range whole, beside its buttons and
// frame. The style's own size hint can be wider (the Windows 11 style's, by about 28 px) or a few
// pixels short (Fusion's).
[[nodiscard]] int spin_box_fitting_width(QAbstractSpinBox& spin);
void configure_compact_symbol_button(QPushButton* button);
// Button rows have one width (#544, #575, #606, #773): the buttons that answer the dialog (OK,
// Cancel, Yes, No, Apply, Discard, Close, and custom labels in those roles such as Export or
// Print) all take the widest of their size hints, in every language and theme. A button in
// another role (Reset, Help, an action such as "Save PDF...") is at least that wide and keeps
// its own width when its label needs more, so one long action label never widens OK and
// Cancel. A hidden button, and one its dialog gave a fixed width, is left alone; a minimum
// width a dialog set itself is kept. Safe to call again at any time.
//
// No dialog needs to call this: an app-wide filter (ensure_dialog_button_rows_stay_even, set up
// by exec_dialog, run_non_modal_dialog and the MainWindow constructor) runs it for every
// QDialogButtonBox when the box is polished or shown and after any change to a button's text,
// font or style, and exec_dialog and run_non_modal_dialog run equalize_dialog_button_rows
// before they place the dialog. Call it by hand only in a dialog that fixes its own size from
// its size hint before it is shown, so the hint already counts the wider buttons.
void equalize_dialog_button_widths(QDialogButtonBox* buttons);
void equalize_dialog_button_rows(QWidget& dialog);
void ensure_dialog_button_rows_stay_even();
// For an answer row built by hand from push buttons instead of a QDialogButtonBox (New
// Document, Export for Web): gives each the widest size hint among them. Null entries are skipped.
void equalize_button_widths(std::initializer_list<QAbstractButton*> buttons);
// A chevron drop-down of preset values against a spin box (Preferences > Interface scale,
// File > Export for Web's Quality fields). Picking a preset sets the field; the preset the
// field holds is ticked when the list opens, a value off the list ticks none. Put the button
// right after the spin box (spacing 1) and style it with spin_presets_button_style().
struct SpinPreset {
  QString text;
  int value{0};
};
[[nodiscard]] QToolButton* make_spin_presets_button(QSpinBox* spin, QWidget* parent, const QString& button_object_name,
                                                    const QString& menu_object_name, const QString& tooltip,
                                                    const std::vector<SpinPreset>& presets);
// The same drop-down against a decimal field (the animation timing rows' frame delay, GitHub
// issue 854). A preset is ticked when it equals the field's value at the field's decimals.
struct DoubleSpinPreset {
  QString text;
  double value{0.0};
};
[[nodiscard]] QToolButton* make_spin_presets_button(QDoubleSpinBox* spin, QWidget* parent,
                                                    const QString& button_object_name,
                                                    const QString& menu_object_name, const QString& tooltip,
                                                    const std::vector<DoubleSpinPreset>& presets);
// The field-faced chevron button as tall as the spin box beside it (QToolButton[spinPresetsButton]).
[[nodiscard]] ThemedQss spin_presets_button_style();
// The chain toggle that ties fields together (Shape Appearance's Width / Height and Radius
// links, the Shape dialog's Radius link): a checkable 24 px button with the link icon and
// its own frame, lit while on. Append link_toggle_button_style() to the sheet of the dialog
// or page that holds it. The rule selects the button by its own property
// (QToolButton[linkToggleButton]), never by its host's name: the same rows are built into a
// modal dialog and into a page of a stay-open window, and a rule that named the dialog left
// the window's buttons with the app's tool button look (GitHub issue 723).
inline constexpr int kLinkToggleButtonSize = 24;
[[nodiscard]] QToolButton* make_link_toggle_button(QWidget* parent, const QString& object_name,
                                                   const QString& tooltip);
[[nodiscard]] ThemedQss link_toggle_button_style();
// A small "Patchy" pill placed beside a control whose setting Photoshop cannot
// represent (the Patchy-only marker convention in docs/ui-conventions.md).
// `explanation` becomes the badge's tooltip; callers put the same text on the
// control itself so hovering either one explains what Photoshop will do.
[[nodiscard]] QLabel* make_patchy_only_badge(QWidget* parent, const QString& explanation);
// The shared wording for Patchy-only options that Photoshop ignores safely
// (the file opens without warnings; the setting is dropped on a Photoshop
// resave). `photoshop_behavior` completes the sentence "Photoshop ...".
[[nodiscard]] QString patchy_only_explanation(const QString& photoshop_behavior);
struct SpinStepButtons {
  QPushButton* decrease{nullptr};
  QPushButton* increase{nullptr};

  // Disables whichever button cannot move the value any further.
  void sync(const QSpinBox& spin) const;
  void sync(const QDoubleSpinBox& spin) const;
};
// Appends compact - / + push buttons after `spin` in `layout`. They step the spin
// box, auto-repeat while held, and disable at the range ends. Object names are
// <spin objectName>DecreaseButton / <spin objectName>IncreaseButton so UI tests can
// find them. `field_name` is the field's label ("Size"; a trailing colon is dropped)
// and feeds the "Decrease %1" / "Increase %1" accessible names and tooltips.
SpinStepButtons add_spin_step_buttons(QSpinBox* spin, QBoxLayout* layout, const QString& field_name);
SpinStepButtons add_spin_step_buttons(QDoubleSpinBox* spin, QBoxLayout* layout,
                                      const QString& field_name);
// Wraps a QSpinBox/QDoubleSpinBox in a tight "[spin] - +" row widget (for
// QFormLayout::addRow(label, row)); the buttons come from add_spin_step_buttons.
// Hide or disable the ROW, not the spin, so the buttons follow.
QWidget* wrap_spin_with_step_buttons(QAbstractSpinBox* spin, QWidget* parent,
                                     const QString& field_name);
// Adds a "label: [slider ------] [spin]" form row whose slider and spin box mirror
// each other. Object names are passed explicitly (never derived here): UI tests look
// these widgets up by exact objectName, so each call site keeps its own naming
// scheme. row_spacing < 0 keeps the layout's default spacing. step_buttons appends
// the add_spin_step_buttons pair after the spin box for one-unit adjustments.
// A slider_maximum below `maximum` stops the slider short of the spin box: the
// slider covers the practical range while the spin box still accepts `maximum`
// (a typed value past the slider parks the slider at its end). SliderCurve::FineLowEnd
// suits size-like ranges; find the slider's value with slider_value(), never value().
QSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                     const QString& slider_object_name, const QString& spin_object_name,
                                     int minimum, int maximum, int value, const QString& suffix = QString(),
                                     int spin_width = 72, int row_spacing = -1, bool step_buttons = false,
                                     int slider_maximum = std::numeric_limits<int>::max(),
                                     SliderCurve curve = SliderCurve::Linear);
// Same row with a slider the caller made (a painted track, for one); the row takes it over
// and keeps its object name.
QSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label, QSlider* slider,
                                     const QString& spin_object_name, int minimum, int maximum, int value,
                                     const QString& suffix = QString(), int spin_width = 72);
// Same row with a unit-entry spin box: the suffix comes from the native unit and typed
// unit tokens convert on entry (px/in/cm/mm/pt/%/deg; see unit_spin_box.hpp). `provider`
// supplies the PPI and percent basis; leave it empty for a plain 300 ppi, no-percent field.
UnitIntSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                           const QString& slider_object_name, const QString& spin_object_name,
                                           int minimum, int maximum, int value, SpinUnit unit,
                                           UnitIntSpinBox::ContextProvider provider = {}, int spin_width = 72,
                                           int row_spacing = -1, bool step_buttons = false,
                                           SliderCurve curve = SliderCurve::Linear);
// Gives the label column of every form the width of the widest label among them, so the
// fields of forms stacked in separate group boxes start at one x (the Develop Raw and
// Camera Raw Filter control columns, GitHub issue 392).
void align_form_label_columns(std::initializer_list<QFormLayout*> forms);
// Moves a popup (already resized to its final size) directly below `anchor`:
// clamps it inside the screen's available horizontal range and flips it above
// the anchor when it would run past the bottom. Call before show().
void position_popup_below(const QWidget& anchor, QWidget& popup);
// Gives the window under the pointer the cursor of the widget there, the way Qt sets it when
// the pointer enters that widget. A widget that changes its cursor while the pointer is in
// another window (a popup) has Qt apply that cursor to its whole window, which then shows it
// over every widget until the pointer crosses into another one (GitHub issue 293: the brush
// cursor over the options bar after a quick value in a slider popup). MainWindow calls this
// once a popup closes. Test: ui_slider_popup_close_restores_cursor_under_pointer.
void refresh_cursor_under_pointer();
// Pattern and gradient pickers can list hundreds of entries (a document's embedded patterns
// ahead of the library). Fusion (the Linux desktop style) and the macOS style show a
// non-editable combo box's list as a menu as tall as every row, placed so the current row
// covers the box; on Wayland Qt cannot see where the window is, so that menu ran off the top
// of the screen and its first rows could not be reached (GitHub issue 271). This gives `combo`
// the scrolling list form on every style: at most kLongListPopupRows rows, opened below the
// box (above it near the screen's bottom). Call it on every long list picker. The open list
// always stays inside the screen's available area (fit_combo_popup_to_screen), scrolling when
// the rows do not fit; blend mode lists pass a larger `max_rows` (GitHub issue 414).
// Tests: ui_shape_pattern_list_popup_fits_the_screen, ui_blend_mode_lists_fit_a_small_screen.
inline constexpr int kLongListPopupRows = 14;
void use_scrolling_list_popup(QComboBox& combo, int max_rows = kLongListPopupRows);
// Whether use_scrolling_list_popup already set `combo` up.
[[nodiscard]] bool uses_scrolling_list_popup(const QComboBox& combo);
// Moves and shortens `combo`'s open list window `popup` so it sits inside the available
// geometry of the combo's screen: below the box, else above it, else on the taller side.
void fit_combo_popup_to_screen(const QComboBox& combo, QWidget& popup);
// Widens `combo`'s open list, each time it opens, to its widest entry (combo_list_entry_width,
// plus the list's frame and scroll bar), never narrower than the box. Qt opens the list as wide
// as the box, and the list's row padding then elided entries the box shows whole (GitHub issue
// 489). Measured from the entries at that moment, so a language change or new entries need no
// call. Preferences applies it to every combo. Test: ui_preferences_combo_lists_fit_their_entries.
void fit_combo_popup_to_entries(QComboBox& combo);
// The width `combo`'s open list needs for entry `row` to show whole, as its delegate and the
// style draw it (the menu-style rows of Fusion and macOS, the inset text of Windows 11's list
// rows); 0 for a separator.
[[nodiscard]] int combo_list_entry_width(const QComboBox& combo, int row);
// The room `combo`'s closed box has for its text when `box_width` wide (its own width when
// negative), as its style and style sheet draw the label: the edit field, drop-down arrow and
// padding taken off, less a pixel a side.
[[nodiscard]] int combo_box_text_room(const QComboBox& combo, int box_width = -1);
// The width `combo`'s closed box shows entry `row` in: its text with the combo's font, plus the
// icon and its gap when the entry has one; 0 for a separator.
[[nodiscard]] int combo_box_entry_width(const QComboBox& combo, int row);
// Sizes `combo` so every entry shows whole, closed and open (GitHub issue 655): the box gets a
// minimum width from its widest entry, measured with the font, style and style sheet it is drawn
// with (combo_box_text_room), and the open list is widened to its entries
// (fit_combo_popup_to_entries), which matters where the list is a menu (Fusion, Linux), whose
// rows need more room than the box. Remeasured when the entries, font or style change and each
// time the box is shown. `also_fits` names entries the list adds later (New Layer's neutral
// color), so the box does not grow when they arrive. Call it on every combo built from a list
// the code does not size by hand (dialog choice lists, generated filter settings). Test helper:
// tests/ui/combo_fit_checks.hpp.
void fit_combo_to_entries(QComboBox& combo, const QStringList& also_fits = {});
// For a dialog whose pages scroll (GitHub issue 92): a combo box, spin box or slider inside
// a scroll area under `root` ignores the mouse wheel unless it holds keyboard focus (a click
// or Tab; their focus policy drops from WheelFocus to StrongFocus), so a wheel that passes
// over one scrolls the page instead of changing a setting. Covers controls created later.
// Call once the dialog is built; repeated calls are no-ops. Preferences is the one user so
// far. Test: ui_preferences_wheel_over_unfocused_control_scrolls_the_page.
void install_wheel_scroll_guard(QWidget& root);
// QSizeGrip paints through the platform style, which is close to invisible on the dark QSS
// theme; repaint it as three light diagonal strokes so the resize corner is discoverable.
// The resize handle for frameless windows (chrome dialogs, popups), which have no native border.
class VisibleSizeGrip : public QSizeGrip {
public:
  explicit VisibleSizeGrip(QWidget* parent);

protected:
  void paintEvent(QPaintEvent* event) override;
};
// A check box or radio button whose text wraps onto more lines when its row is narrower
// than the text (Qt's never wrap, so one long option sets the whole dialog's minimum width;
// GitHub issue 451). The indicator sits beside the first line, the height follows the width
// the layout gives it, a click on the indicator or the text toggles it, and the minimum
// width is the indicator plus kWrappingToggleMinimumTextWidth (less for a shorter text).
// Preferences uses them for every option whose text could outgrow a narrow page.
inline constexpr int kWrappingToggleMinimumTextWidth = 220;
class WrappingCheckBox : public QCheckBox {
public:
  explicit WrappingCheckBox(const QString& text, QWidget* parent = nullptr);
  [[nodiscard]] QSize minimumSizeHint() const override;
  [[nodiscard]] bool hasHeightForWidth() const override;
  [[nodiscard]] int heightForWidth(int width) const override;

protected:
  [[nodiscard]] bool hitButton(const QPoint& pos) const override;
  void paintEvent(QPaintEvent* event) override;

private:
  [[nodiscard]] QStyleOptionButton style_option() const;
};
class WrappingRadioButton : public QRadioButton {
public:
  explicit WrappingRadioButton(const QString& text, QWidget* parent = nullptr);
  [[nodiscard]] QSize minimumSizeHint() const override;
  [[nodiscard]] bool hasHeightForWidth() const override;
  [[nodiscard]] int heightForWidth(int width) const override;

protected:
  [[nodiscard]] bool hitButton(const QPoint& pos) const override;
  void paintEvent(QPaintEvent* event) override;

private:
  [[nodiscard]] QStyleOptionButton style_option() const;
};
// Width of the outline a frameless window draws at its edge: 1 px where the window
// server shadows the window (Windows DWM, macOS), 2 px on X11, Wayland and wasm, which
// draw no shadow for a client-decorated window, so the outline is all that separates
// a dialog or the main window from whatever sits behind it (a check of the Linux
// chrome on October 17, 2026: 1 px dialogs blended into the window behind them).
[[nodiscard]] int frameless_window_edge_width();
// Logical pixels of the screen's height to leave free for a desktop panel the window system does
// not report: Wayland has no protocol for one, and an X11 window under KWin's Xwayland, or on one
// of several X11 screens, is told the whole screen is available (GitHub issue 832). Zero on other
// platforms and wherever the available area is already smaller than the screen.
[[nodiscard]] int unreported_panel_allowance(const QScreen& screen);
[[nodiscard]] int unreported_panel_allowance(const QString& platform, const QRect& screen, const QRect& available);
// Closes every open popup (menus, combo lists), innermost first. A window move or resize
// the OS runs from a caption or frame-edge press is a non-client press Qt never sees, so
// an open menu would otherwise stay behind at its old screen position.
void close_open_popup_widgets();
enum class DialogChromeCloseMode { Reject, Accept };
QVBoxLayout* install_dark_dialog_chrome(QDialog& dialog, QVBoxLayout* root, const QString& title,
                                        DialogChromeCloseMode close_mode = DialogChromeCloseMode::Reject);
// Overrides the settings group used by remember_dialog_position (defaults to the
// dialog's objectName). Lets dialogs that share an objectName (for tests/styling)
// keep separate remembered positions. Set before remember_dialog_position runs.
void set_dialog_position_memory_id(QDialog& dialog, const QString& id);
// Opts a dialog out of position memory: it centers on its owner every time
// and drops any saved position (what About and every message box want).
void mark_dialog_always_centered(QDialog& dialog);
// Places the complete window frame inside the available screen area, then
// rechecks after Show/Resize when Qt has finalized its size and frame margins.
void remember_dialog_position(QDialog& dialog);
// The nearest position for a dialog's frame top-left that keeps the whole frame on the
// screen holding its center (the parent's screen, else the primary, when no screen does).
// The clamp remember_dialog_position applies; script windows use it for moveTo (#792).
[[nodiscard]] QPoint keep_dialog_position_on_screen(const QDialog& dialog, QPoint position);
// Keeps a dialog as tall as its layout wants at its current width, for a dialog whose
// word-wrapped label changes text while it is open. Qt sizes a window's minimum from a
// wrapped label's width-independent hint, so text that wraps to more lines squeezes the
// rows around it instead of growing the dialog (GitHub #612). The minimum height follows
// the layout's height-for-width: a longer text or a narrower window grows the dialog.
void keep_dialog_tall_enough_for_wrapped_text(QDialog& dialog);
// Resizes a window that is already showing, and keeps the new size if the window system
// puts the old one back right after. On Wayland a compositor's configure carries the size the
// compositor has for the window, and Qt takes it: a resize made as a modal child closes loses
// to the activation configure that is already on its way with the old size (GitHub issue 775:
// the dialog shrank and grew back within a millisecond). For kHeldWindowSizeMs after the
// call, a resize back to exactly the size the window had is answered by resizing again, at
// most kHeldWindowSizeAttempts times; any other size, and anything after that time, is the
// user's. A new call replaces the hold of an earlier one. `stale` names the size to answer
// when the window no longer has it at the call (a layout pass in between already grew the
// window to a new minimum); left out, it is the size the window has. Use it for a resize of a visible
// window that code makes on its own, above all one made as another window closes
// (docs/wayland.md, "A resize that the compositor undoes").
inline constexpr int kHeldWindowSizeMs = 1500;
inline constexpr int kHeldWindowSizeAttempts = 3;
void resize_window_and_hold(QWidget& window, const QSize& size, const QSize& stale = QSize());
// The title of a small progress dialog that names a file or folder ("Opening %1",
// "Saving %1"). The window manager draws a title in its own font beside its icon and
// buttons and cuts what does not fit (KDE showed "Ope...psd", GitHub #704), so the dialog
// is made wide enough for the whole title, up to a cap (kProgressTitleMaximumWidth or
// three fifths of the screen, or the dialog's own size hint when wider); past the cap the name is elided in the middle so the words
// around it and the file's extension still show. `title_format` holds `%1` for `name`;
// an empty `name` takes `title_format` as the whole title.
struct ProgressDialogTitleFit {
  QString title;
  int minimum_width{0};
};
inline constexpr int kProgressTitleMaximumWidth = 520;
// Room the title bar takes besides the text: the window icon and up to four buttons.
[[nodiscard]] int progress_dialog_title_reserved_width(const QWidget& dialog);
// The widest the title text draws in the fonts a title bar may use.
[[nodiscard]] int progress_dialog_title_text_width(const QWidget& dialog, const QString& text);
[[nodiscard]] int progress_dialog_title_width_cap(const QWidget& dialog);
[[nodiscard]] ProgressDialogTitleFit fit_progress_dialog_title(const QWidget& dialog, const QString& title_format,
                                                               const QString& name);
// Sets the fitted title and raises the dialog's minimum width to fit it. Call before the
// dialog is placed (remember_dialog_position) so it centers at its final width.
void set_progress_dialog_title(QDialog& dialog, const QString& title_format, const QString& name = {});
int exec_dialog(QDialog& dialog);
// Leaving Patchy from a run_non_modal_dialog dialog and coming back (Alt+Tab, the taskbar) puts
// activation back in that dialog when the window system hands it to a window under the dialog
// (KWin gives it to the main window; GitHub issue 862 follow-up). The check runs this long after
// the application becomes active, and a mouse, tablet or touch press in any Patchy window
// meanwhile or that long before (KWin on Wayland delivers the activating click first; a click on
// the canvas under a filter dialog, or on a window frame) leaves activation where the press put it. A float window, another dialog or another app keeps its activation.
inline constexpr int kNonModalDialogReturnDelayMs = 150;
int run_non_modal_dialog(QDialog& dialog);
// Waits, in a local event loop that leaves user input queued, until a window that was just
// shown is where the window system puts it, so a dialog opened next centers on the final
// frame. A dialog opened straight after the first show() is placed against a window the
// window system has not answered yet: X11 reports a maximized size some turns after the map,
// and on Wayland MainWindow asks for its restored maximize one turn after the first show
// (GitHub issue 132) while the compositor centers the dialog on the parent as it is at that
// moment (GitHub issue 811: What's New opened off to one side of a maximized window).
// Settled means exposed, no move, resize or state change for kWindowSettleQuietMs, and a
// maximized or full-screen window that has reached about its screen's size; the wait ends
// after `limit_ms` whatever the window does. Returns at once for a window that is not
// showing. False when the window was closed meanwhile.
inline constexpr int kWindowSettleQuietMs = 80;
inline constexpr int kWindowSettleLimitMs = 1000;
bool wait_for_window_to_settle(QWidget& widget, int limit_ms = kWindowSettleLimitMs);
// Coalesces the mouse moves of a slider or splitter drag app-wide (GitHub #601): the first
// move of an event-loop pass reaches the slider at once, later ones in the same
// pass only replace a pending move that a queued call delivers once the queued
// input has been read, and a press, release or key flushes it first. Wayland
// delivers every pointer motion uncompressed, so without this each one ran the
// dialog's whole valueChanged chain and a fast drag left the handle seconds
// behind the pointer. Only window-system (spontaneous) moves coalesce unless
// the testing switch says otherwise. exec_dialog, run_non_modal_dialog and the
// MainWindow constructor install it; idempotent.
void ensure_slider_drag_coalescing();
// Every custom widget with a drag of its own opts in with this in its constructor: while a
// button is held, its moves coalesce through the same filter as a slider's (the newest move of
// each event-loop pass; a press, release, key or wheel step applies the recorded one first).
// Not a widget whose drag builds a path from its points: that one needs them all (Liquify's
// strokes, on a base class that opted in, opt out again with `on` false).
// ui_widget_drags_follow_the_wayland_drag_rule fails on a mouseMoveEvent nobody classified.
// Sets kCoalesceDragMovesProperty and installs the filter
// (docs/interactive-previews-drag-coalescing.md, "Rule for new drags").
inline constexpr char kCoalesceDragMovesProperty[] = "patchy.coalesceDragMoves";
void coalesce_widget_drag_moves(QWidget& widget, bool on = true);
// A widget whose drag an event filter handles instead (the Type tool's box handles: MainWindow's
// filter sees their moves, on the handle or on the canvas, before this one would) skips the
// property: that filter calls defer_widget_drag_move(widget, event) at the top of its move
// handling and returns at once when it is true (the move was recorded; the replay is sent to
// `widget` and comes back through the filter), and flush_widget_drag_move() before it handles
// the release, so the drop is where the pointer is.
bool defer_widget_drag_move(QWidget& widget, const QMouseEvent& event);
void flush_widget_drag_move();
// Tests: also coalesce posted (non-spontaneous) moves; returns the number of
// moves coalesced so far.
void set_slider_drag_coalescing_all_moves_for_testing(bool all_moves);
[[nodiscard]] int slider_drag_moves_coalesced_for_testing();
// Scrub handles coalesce their moves the same way (GitHub #700; docs/ui-conventions-dialogs.md,
// "Scrub move coalescing"): each value a scrub sets runs the field's whole valueChanged
// chain, so the first window-system move of an event-loop pass is applied at once, later
// ones are only recorded, and the pass end applies the newest. The release, a key, another
// button, and a move with Shift or Alt changed apply the recorded move first, so the final
// value is where the pointer is and a rate change continues from it. Default coalesces
// window-system (spontaneous) moves only, so moves a test sends one by one are each
// applied; AllMoves also coalesces posted and sent moves; Off applies every move.
enum class ScrubMoveCoalescing { Default, AllMoves, Off };
void set_scrub_move_coalescing_for_testing(ScrubMoveCoalescing mode);
[[nodiscard]] int scrub_moves_coalesced_for_testing();
// While set, record scrub warps here so offscreen tests can drive the next pointer move.
void set_scrub_warp_destination_for_testing(QPoint* destination);
// The X glyph the dark dialog chrome's title bar uses, for a frameless dialog
// that draws its own corner close button (About).
QIcon dialog_chrome_close_icon();
#ifdef Q_OS_WASM
// Installs the app-wide wasm dialog guards: the modal burial raise and the
// initial-focus repair (see dialog_utils.cpp). exec_dialog and
// run_non_modal_dialog ensure them before showing anything; the MainWindow
// constructor ensures them for the wasm-only dialogs that call QDialog::exec
// directly (dialog_utils_wasm.cpp). Idempotent.
void ensure_wasm_dialog_guards();
#endif
// Leaves the innermost run_non_modal_dialog loop on this thread by exception.
// Stores `error` for that loop's frame and quits the loop, so
// run_non_modal_dialog rethrows it on its own frame once exec() returns (the
// dialog's result() is never consulted on that path). Returns false, storing
// nothing, when no run_non_modal_dialog loop is running on this thread.
//
// This is the only supported way to leave a running dialog loop with an
// exception. Throwing straight out of a slot crosses Qt's event dispatcher,
// which Qt does not support: MSVC happens to unwind through the dispatcher
// frames, but macOS reaches std::terminate inside the CFRunLoop frames and
// aborts. Catch at the slot boundary, pass std::current_exception() here, and
// return from the slot.
bool unwind_non_modal_dialog_loop(std::exception_ptr error);
// macOS: anchors the dialog's native window as a child window of its parent
// widget's window whenever it is visible, so it can never drop behind the parent
// (macOS has no Win32-style owned-window z-order; clicking the main window would
// otherwise bury a non-modal dialog, which reads as the app breaking). Implemented
// in dialog_utils_mac.mm; a no-op on other platforms, where the window system
// already keeps owned/transient dialogs above their parent.
void keep_dialog_above_parent_window(QDialog& dialog);
// Moves the mouse pointer. Use this, never QCursor::setPos: on macOS Qt moves the
// pointer by posting a synthetic mouse event, which makes the system ask the user to
// let Patchy control the computer (Accessibility). The macOS half
// (dialog_utils_mac.mm) warps the pointer directly, which needs no permission.
void move_pointer_to_global_position(QPoint global_position);
// The color under a global point, for eyedroppers that reach outside the document.
// own_window_* renders the Patchy window under the point (nullopt when there is none,
// or the point is on its native frame). screen_color_* reads the composited screen;
// on macOS that raises the Screen Recording permission prompt, so there it tries the
// own-window render first and only a pick outside Patchy's windows reads the screen.
[[nodiscard]] std::optional<QColor> own_window_color_at_global_position(QPoint global_position);
[[nodiscard]] std::optional<QColor> screen_color_at_global_position(QPoint global_position);
// Stops a QTabWidget's tab bar from painting the light native tab-bar base across
// its width (the ::tab stylesheet rules still apply). On macOS the base turns the
// whole empty area next to the tabs bright white on the dark theme; on Windows it
// stays covered until the tabs overflow, when a 1px white base line shows through
// the transparent scroll buttons at the bar's right edge.
void suppress_native_tab_bar_base(QTabWidget& tabs);
// Plain letter keys answer the box (native-message-box style; Qt itself only
// wires Alt+mnemonic): Y/N for Yes/No, S/D for Save/Discard, and Y/N also
// stand in for Save/Discard, A answers No to All. With Save and Discard the buttons
// read Yes, No (and No to All) and Cancel.
[[nodiscard]] QMessageBox::StandardButton show_warning_message(
    QWidget* parent, const QString& title, const QString& text, QMessageBox::StandardButtons buttons,
    QMessageBox::StandardButton default_button = QMessageBox::NoButton, const QString& object_name = QString());
void show_information_message(QWidget* parent, const QString& title, const QString& text,
                              const QString& object_name = QString());
void show_critical_message(QWidget* parent, const QString& title, const QString& text,
                           const QString& object_name = QString());
// Hidden shows only the filter descriptions in the file-type dropdown ("Supported
// Files" instead of "Supported Files (*.psd *.psb ... )"); the parenthesized patterns
// still filter, and nameFilters()/selectNameFilter() keep using the full strings. Use
// it for filters whose pattern list is too long for the dropdown (the all-formats open
// filter); short per-format filters stay Shown so users can see the expected extension.
enum class FilterNameDetails { Shown, Hidden };
// `browsed_directory`, when given, receives the folder the dialog showed last, whether the
// user picked files or cancelled, so a cancelled Open still remembers where it was
// (GitHub issue 183). It stays empty when there is no folder to report (the browser picker).
[[nodiscard]] QString get_open_file_name(QWidget* parent, const QString& caption, const QString& dir,
                                          const QString& filter, QString* selected_filter = nullptr,
                                          const QString& object_name = QString(),
                                          FilterNameDetails filter_details = FilterNameDetails::Shown,
                                          QString* browsed_directory = nullptr);
[[nodiscard]] QStringList get_open_file_names(QWidget* parent, const QString& caption, const QString& dir,
                                              const QString& filter, QString* selected_filter = nullptr,
                                              const QString& object_name = QString(),
                                              FilterNameDetails filter_details = FilterNameDetails::Shown,
                                              QString* browsed_directory = nullptr);
[[nodiscard]] QString get_save_file_name(QWidget* parent, const QString& caption, const QString& dir,
                                          const QString& filter, QString* selected_filter = nullptr,
                                          const QString& object_name = QString(),
                                          const QStringList& recent_files = QStringList());
// Save dialogs: the file name follows the picked file type (GitHub issue 651). Returns
// `name` (a file name or a whole path) with its extension replaced by the first extension
// of `filter` when the name ends in an extension some row of `filters` lists and `filter`
// is a single-type row that does not list it ("Test.png" under JPEG becomes "Test.jpg";
// an all-capitals extension stays in capitals). Everything else comes back unchanged:
// no extension, an extension no row lists ("photo.final", "notes.tar.gz"), one the
// picked row already lists ("Test.jpeg" under JPEG), and any name under a catch-all row
// ("*", "*.*", or a row that lists the extensions of two or more other rows).
// get_save_file_name applies it while the dialog is open where the dialog allows it and
// again to the accepted name, so the picked type wins over a typed extension.
[[nodiscard]] QString save_name_for_picked_filter(const QString& name, const QString& filter,
                                                  const QStringList& filters);
// A folder picker with an object name (tests find it like the file dialogs). Empty when
// cancelled. The browser build has no folders to pick: it returns a fresh MEMFS folder, and
// each file written there goes out through offer_browser_download_for_saved_file.
[[nodiscard]] QString get_existing_directory(QWidget* parent, const QString& caption, const QString& dir,
                                              const QString& object_name = QString());
// Call after successfully writing `path`. On wasm the write landed in MEMFS,
// which the user cannot see, so this hands the file to the browser as a
// download; desktop builds write real files and this is a no-op.
void offer_browser_download_for_saved_file(const QString& path);
// Hides the icon of every action in `menu` and its submenus: the menu bar and the row menus
// list their commands without icons. An action marked with keep_menu_action_icon is left alone.
void hide_menu_action_icons(QMenu* menu);
// Marks an action whose icon tells its entry apart from its neighbours (the fill and adjustment
// kinds, GitHub issue 803): it shows in every menu the action is in, hide_menu_action_icons
// included. Not on macOS, where the menu bar is the system's and stays without icons: there the
// mark does nothing, and a menu of Patchy's own asks for its icons with show_menu_action_icons.
void keep_menu_action_icon(QAction* action);
[[nodiscard]] bool menu_action_icon_is_kept(const QAction* action);
// For a popup menu Patchy draws itself (a Layers panel button's menu): shows the icon of every
// action in it that has one. An action the menu owns shows it from now on; an action shared
// with the menu bar shows it only while this menu is open and gets its old setting back when
// the menu closes. The icons are centered (center_menu_icons).
void show_menu_action_icons(QMenu* menu);
// Centers a menu's icons between its left edge and its text, as the tool flyouts do; the app
// sheet alone draws them against the menu's border. For a menu whose icons are meant to be
// read (the fill and adjustment kinds, the layer style effects).
void center_menu_icons(QMenu* menu);
// Qt reserves the check-and-icon column only in a menu where some action has an
// icon or a check mark, so a menu with neither draws its text further left than
// its neighbours (GitHub issue 131). This gives such a menu's first action a
// blank, hidden icon so every menu keeps the column.
void reserve_menu_icon_column(QMenu* menu);
// Qt's QMenu closes on a click released over a separator, as if the click
// landed outside the menu (GitHub issue 317). This installs one application
// event filter that swallows such clicks so every QMenu (menu bar menus,
// submenus, context menus, tool flyouts) stays open, the way a click on a
// disabled item already does. Safe to call more than once.
void install_menu_separator_click_guard();
// Hotkeys are application-wide shortcuts, so with a menu open a letter ran its hotkey (P
// picked the Pen tool) and never reached the menu's underlined letters (GitHub issue 857).
// This installs one application event filter that gives an open menu, and the menu bar while
// the keyboard is in it, the characters Qt matches against them. Safe to call more than once.
void install_menu_letter_key_guard();
// A translated sentence on a QAction saying why it is disabled right now
// ("Select an editable pixel layer first"); empty or unset when it is not.
inline constexpr char kActionDisabledReasonProperty[] = "patchy.disabledReason";
// In `menu`, hovering a disabled action that carries kActionDisabledReasonProperty
// shows that reason as a tooltip; every other action keeps showing none (unlike
// QMenu::setToolTipsVisible, which would show each action's own label).
void install_disabled_reason_tooltips(QMenu& menu);

}  // namespace patchy::ui
