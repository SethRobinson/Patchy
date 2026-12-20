#pragma once

#include "ui/image_document_io.hpp"

#include <QColor>
#include <QSize>
#include <QString>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QAbstractSpinBox;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace patchy::ui {

// Fills a combo with the PDF image-quality presets (ui/pdf_export.hpp; item data is the
// preset id) and selects `current_id`, or the default preset when that id is unknown.
// Shared by the PDF Options and Export Multi-Page PDF dialogs.
void populate_pdf_image_quality_combo(QComboBox& combo, const QString& current_id);
// The "keep original image data" checkbox text, shared by the same two dialogs.
[[nodiscard]] QString pdf_keep_original_images_label();
[[nodiscard]] QString pdf_keep_original_images_tooltip();
// The "recognized text" check both PDF option dialogs show for a document that holds some.
[[nodiscard]] QString pdf_searchable_text_label();
[[nodiscard]] QString pdf_searchable_text_tooltip();

// The animation timing controls every animated export shows (the WebP, JPEG XL, Animated
// PNG and GIF options dialogs and File > Export for Web, docs/web-export.md): "Default frame
// delay:" in seconds with a presets drop-down (animation_frame_delay_presets_ms), "Play count:"
// with Forever beside it where the format stores a play count, and "Keep earlier frames" in the
// field column (GitHub issues 780, 854). GIF keeps its centisecond wire range (2 decimals, up to
// 655.35 s) and loops forever, so it has no play count; the others take 3 decimals up to
// animation::kMaxFrameDelayMs. Object names are `<prefix>FrameDelaySpin`,
// `<prefix>FrameDelayPresetsButton` (menu `<prefix>FrameDelayPresetsMenu`), `<prefix>ForeverCheck`,
// `<prefix>PlayCountSpin`, `<prefix>KeepEarlierFramesCheck` and `<prefix>AnimationExplanationLabel`.
// `controls` holds the rows in a form. With `explanation_label` the explanation of layer-name
// delays (animation_explanation_text) is a separate word-wrapped label the caller places (Export
// for Web); the save options dialogs pass false and show the text behind an info mark by their
// Animation group's title instead. ImageSaveOptions::animation_keep_earlier_frames is the
// checkbox's value; the Animation Preview's checkbox takes its text from
// animation_keep_earlier_frames_label.
// The export Metadata choices in order: None, Basic, Copyright and Contact Info, All
// (metadata_policy_key data, a tooltip each). Export for Web and the Export section share it.
void add_export_metadata_choices(QComboBox& combo);

enum class AnimationTimingKind { Gif, Webp, Jxl, Apng };
struct AnimationTimingControls {
  AnimationTimingKind kind{AnimationTimingKind::Webp};
  QWidget* controls{nullptr};
  QFormLayout* form{nullptr};
  QDoubleSpinBox* frame_delay{nullptr};
  QToolButton* delay_presets{nullptr};
  QCheckBox* forever_check{nullptr};  // null for GIF
  QSpinBox* plays{nullptr};           // null for GIF
  QCheckBox* keep_earlier_check{nullptr};
  QLabel* explanation{nullptr};       // null without explanation_label
};
[[nodiscard]] AnimationTimingControls create_animation_timing_controls(QWidget* parent, AnimationTimingKind kind,
                                                                       const QString& object_prefix, int delay_ms,
                                                                       int loop_count, bool keep_earlier_frames,
                                                                       bool explanation_label = true);
// How visible layers become frames, the "all" rules and name delays (GIF: always loops), one
// rule per line ('\n' between them) so each shows as its own paragraph.
[[nodiscard]] QString animation_explanation_text(AnimationTimingKind kind);
// The frame delays (milliseconds) every delay field's presets drop-down offers: the Animation
// Preview's fields and the animation timing rows.
[[nodiscard]] const std::array<int, 5>& animation_frame_delay_presets_ms();
[[nodiscard]] QString animation_keep_earlier_frames_label();
// The default delay the controls show, in milliseconds (GIF: whole centiseconds times 10).
[[nodiscard]] int animation_timing_delay_ms(const AnimationTimingControls& controls);
void set_animation_timing_delay_ms(const AnimationTimingControls& controls, int delay_ms);
// 0 for Forever (and always for GIF), else the play count.
[[nodiscard]] int animation_timing_loop_count(const AnimationTimingControls& controls);
void set_animation_timing_loop_count(const AnimationTimingControls& controls, int loop_count);

// The Transparency choice of the Export section and File > Export for Web: "Keep transparent"
// or "Fill with:" and a background color swatch that opens Patchy's color picker. Object
// names `<prefix>KeepTransparencyRadio`, `<prefix>FillTransparencyRadio`,
// `<prefix>BackgroundLabel`, `<prefix>BackgroundColorSwatch`. With forced fill (JPEG, no alpha)
// the radios hide and "Background:" labels the swatch. `changed` runs when the choice or the
// picked color changes. `one_row` puts both radios on one row (File > Export for Web).
// With `keep_shown_when_forced` (Export for Web), forced fill keeps both radios in sight: Keep
// transparent disabled and Fill with selected, the user's own choice held aside until the
// fill is no longer forced (read it with transparency_choice_fills).
struct TransparencyChoiceWidgets {
  QRadioButton* keep{nullptr};
  QRadioButton* fill{nullptr};
  QLabel* background_label{nullptr};
  QPushButton* swatch{nullptr};
  QWidget* fill_row{nullptr};
  bool keep_shown_when_forced{false};
};
[[nodiscard]] TransparencyChoiceWidgets add_transparency_choice(QVBoxLayout* layout, QWidget* parent,
                                                                QWidget& picker_parent, const QString& object_prefix,
                                                                QColor color, bool fill, bool forced_fill,
                                                                std::function<void()> changed = {},
                                                                bool one_row = false);
// Switches a choice between forced fill (JPEG) and the free choice without changing which
// radio is checked, so a format switch keeps the user's choice for the formats with alpha.
void set_transparency_choice_forced_fill(const TransparencyChoiceWidgets& widgets, bool forced);
// The user's choice (Fill with or not), also while a forced fill shows Fill with selected.
[[nodiscard]] bool transparency_choice_fills(const TransparencyChoiceWidgets& widgets);
void set_transparency_choice_fills(const TransparencyChoiceWidgets& widgets, bool fill);
[[nodiscard]] QColor transparency_choice_color(const TransparencyChoiceWidgets& widgets);
void set_transparency_choice_color(const TransparencyChoiceWidgets& widgets, QColor color);

// The Quality fields of File > Export for Web and the JPEG, JPEG XL and JPEG 2000 options
// dialogs (GitHub issues 571, 845): a chevron of web_export_quality_presets against the spin
// box, which sits in a box-layout row (add_dialog_slider_spin_row's or one built alike). The
// button is `<object_name>Button`, its menu `<object_name>Menu`.
QToolButton* add_quality_presets_button(QSpinBox* quality, const QString& object_name);
// Puts a hidden stand-in for that chevron after `spin` in its row (sized like the chevron), so
// a field without presets lines up with a Quality field above it (JPEG XL Effort, GitHub issue
// 854).
void reserve_quality_presets_room(QSpinBox* spin);
// Shows a dialog spin box's own - and + buttons, styled on the field itself
// (dialog_spinbox_button_style), so the dialog's other fields keep their look. Call it after
// configure_dialog_spinbox, which hides them.
void show_dialog_spin_step_buttons(QAbstractSpinBox* spin);

// The JPEG XL Compression row of JPEG XL Options and File > Export for Web (GitHub issue 854):
// "Lossy (smaller file)" (item data false) and "Lossless (larger file)" (true), sized to its
// entries.
[[nodiscard]] QComboBox* make_lossless_compression_combo(QWidget* parent, const QString& object_name, bool lossless);
// The Type row of PNG Options (File > Export As PNG) and File > Export for Web (GitHub issue
// 855): "Full color" (item data "full") and "Palette" ("palette").
[[nodiscard]] QComboBox* make_png_type_combo(QWidget* parent, const QString& object_name, bool palette);
// The Palette row above Colors in GIF and PNG Options (GitHub issue 863), combo
// `<prefix>PaletteSourceCombo`: Optimized (item data "optimized", the default and the only
// choice Colors applies to), Current palette ("current": the document's Palette panel palette,
// disabled without one), each built-in preset ("preset:<id>", the Convert to Indexed list) and
// From file... ("file", the Palette panel's file chooser). Dither applies to every choice. The
// choice is kept as <settings_prefix>PaletteSource ("optimized", "current", "preset", "file"),
// <settings_prefix>PalettePreset and <settings_prefix>PaletteFile; a remembered file that is
// gone, or Current palette on a document without one, falls back to Optimized quietly.
struct PaletteSourceSetup {
  const Document* document{nullptr};
  QString settings_prefix;  // "saveOptions/gif" or "saveOptions/png"
};
struct PaletteSourceChoice {
  QComboBox* combo{nullptr};
  QString settings_prefix;
  std::vector<RgbColor> current_colors;
  std::vector<RgbColor> file_colors;
  QString file_path;
  int last_row{0};
  // The palette to write (ImageSaveOptions::palette_fixed_colors), empty for Optimized.
  [[nodiscard]] std::vector<RgbColor> colors() const;
  [[nodiscard]] bool optimized() const { return colors().empty(); }
  void persist() const;
};
// The Colors (2 to 256) and Dither (None or Diffusion, with its Amount) rows of a quantized
// palette: PNG Options, GIF Options and Export for Web's PNG and GIF settings. Object names are
// `<prefix>ColorsSlider`, `<prefix>ColorsSpin`, `<prefix>DitherCombo` (item data "none",
// "diffusion") and `<prefix>DitherAmountSpin`. Amount is enabled only with Diffusion. With
// `source`, the Palette row above them (`source` in the result) and Colors follows it; without
// (Export for Web), the rows are as they were.
struct PaletteColorRows {
  QSpinBox* colors{nullptr};
  QComboBox* dither{nullptr};
  QSpinBox* amount{nullptr};
  std::shared_ptr<PaletteSourceChoice> source;
};
[[nodiscard]] PaletteColorRows add_palette_color_rows(QFormLayout* form, QWidget* parent, const QString& prefix,
                                                      int colors, bool dither, int amount,
                                                      const PaletteSourceSetup* source = nullptr);
// A form label with an info mark after it whose tooltip (and click) shows `note`: the label is
// `label_object_name`, the mark `mark_object_name`. Pass it as the row's label widget.
[[nodiscard]] QWidget* make_info_marked_form_label(QWidget* parent, const QString& text,
                                                   const QString& label_object_name,
                                                   const QString& mark_object_name, const QString& note);

// "Show in Explorer when done" (Finder, file manager), the export dialogs' reveal checkbox.
[[nodiscard]] QString export_reveal_check_label();
[[nodiscard]] bool image_save_options_apply_to_extension(const QString& extension);
[[nodiscard]] ImageSaveOptions load_image_save_option_defaults();
void save_image_save_option_defaults(const ImageSaveOptions& options);
// for_export appends the shared Export section (smooth resize, pixel-art scale, keep or
// fill transparency, trim, reveal when done) to every raster format's dialog, including a
// section-only dialog for formats that otherwise have no options, and is passed only by
// the export flows, never Save/Save As. document_size drives the Resize row; an empty size
// hides it. ICO/CUR never get the section (their size list defines the output).
// `document` (optional) is what a preview can read: the DDS form's Preview Mipmaps button
// encodes it at the dialog's current choices and is hidden without one, PNG Options locks its
// Type to Palette for a Palette mode document, and the JPEG, WebP,
// JPEG 2000, AVIF, JPEG XL and (for_export) PNG forms show "File size:" by OK and Cancel,
// encoded in the background (GitHub issues 855 and 856).
[[nodiscard]] std::optional<ImageSaveOptions> prompt_image_save_options(QWidget* parent, const QString& extension,
                                                                        ImageSaveOptions options,
                                                                        bool for_export = false,
                                                                        QSize document_size = {},
                                                                        const Document* document = nullptr);

// TIFF Options for a layered document (Save As only, docs/tiff.md): "Keep layers", on
// unless options.tiff_layers says otherwise. Returns options with tiff_layers set, or
// nullopt on cancel. Outside image_save_options_apply_to_extension, like GIF: a flat
// document saves TIFF without a dialog.
[[nodiscard]] std::optional<ImageSaveOptions> prompt_tiff_save_options(QWidget* parent, ImageSaveOptions options);

// GIF options dialog, deliberately outside image_save_options_apply_to_extension so only
// its three call sites raise it (Save As and Export Flat Image with a 2+ layer document,
// and the Export Layers as Animated GIF action); prompt_image_save_options' Export As GIF
// opens its still form (no animation check, no Animation group) for other documents. Colors, Dither
// and the Palette swatches come first (GitHub issue 863, docs/web-export.md "GIF Options"),
// remembered as saveOptions/gif* and read only by this dialog. offer_flatten_choice shows the
// "Animation from visible layers" check under them (Save As / Export form, remembered as
// saveOptions/gifSaveMode; unticked, one flattened image, until an animation was chosen, GitHub
// issues 854 and 863, as in the WebP and JPEG XL dialogs) and shows the Animation group only
// while it is ticked; false is the animated-export form: no check, gif_animate always true. for_export adds the shared Export section (applied per frame when
// animating); document_size drives its Resize row. has_visible_frames false disables the
// animation check and forces the flattened choice. Returns options with gif_animate,
// gif_frame_delay_cs, and the export fields set, or nullopt on cancel. With `document` the
// dialog shows "File size:" for the GIF it would write, animation included (GitHub issue 855).
[[nodiscard]] std::optional<ImageSaveOptions> prompt_gif_save_options(QWidget* parent, ImageSaveOptions options,
                                                                      bool offer_flatten_choice, bool for_export,
                                                                      bool has_visible_frames,
                                                                      QSize document_size = {},
                                                                      const Document* document = nullptr);

}  // namespace patchy::ui
