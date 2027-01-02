#pragma once
// Text document construction and run formatting shared by editing and rendering.
// No window or canvas ownership crosses this interface.
#include "core/text_fit_lines.hpp"
#include "core/text_path.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_text_runs.hpp"
#include "ui/text_font_service.hpp"
#include <QColor>
#include <QFont>
#include <QRawFont>
#include <QString>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextCharFormat>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
namespace patchy::ui {
inline constexpr int kMinimumTextBoxDocumentSize = 16;

// The whole-pixel layout width (or height) of a Photoshop text frame edge: BoxBounds mapped
// through the TySh matrix, rounded up so a fractional box (100.3) never wraps a line Photoshop
// fits. The matrix doubles carry rounding noise (psd-tools type-layer.psd: xx
// 1.0000000000000002 makes its 32 px box 32.000000000000007), which a plain ceil grew to 33,
// and Qt then centred the line half a pixel right of Photoshop's
// (docs/text-render-calibration.md, "Tracking and alignment").
[[nodiscard]] inline int psd_text_frame_extent_pixels(double extent) {
  constexpr double kMatrixNoise = 1e-6;
  return std::max(kMinimumTextBoxDocumentSize, static_cast<int>(std::ceil(extent - kMatrixNoise)));
}
// The magnification the layout document of `settings` is built at (build_text_render_document), set on
// the document when the text has a "Fit lines to width" setting; absent for other text.
inline constexpr const char* kTextLayoutMagnificationProperty = "patchy.layoutMagnification";

// True when the settings describe text along a path (a horizontal story with a valid contour).
struct TextToolSettings;
[[nodiscard]] bool text_settings_on_path(const TextToolSettings& settings);

struct TextToolSettings {
  QString text;
  QString html;
  QString family;
  int size{36};
  bool bold{false};
  bool italic{false};
  int anti_alias{3};
  bool boxed{false};
  int box_width{0};
  int box_height{0};
  // Photoshop leading-model layout (kLayerMetadataTextLayoutMode == "photoshop"): baselines
  // advance by each entered line's max leading instead of Qt's natural spacing.
  bool photoshop_layout{false};
  // Vertical type (kLayerMetadataTextOrientation == "vertical"): upright glyphs stacked in
  // columns that advance right to left. See ui/text_layout.hpp.
  bool vertical{false};
  std::optional<VectorPath> area{std::nullopt};
  // Text along a path (docs/path-text.md): the contour in text-local coordinates and the range
  // the first line is set in. Excludes `area` and `boxed`; vertical type is not set on paths.
  std::optional<VectorPath> path{std::nullopt};
  TextPathRange path_range{};
  // Box text normally hides the lines whose baseline is past the frame (GitHub issue 621). The
  // imported-text metric calibration keeps them: a too-wide substituted font shows as extra lines.
  bool keep_overflow_lines{false};
  // "Fit lines to width" (docs/text-fit-lines.md), for a horizontal box under the Photoshop layout. On: a
  // paragraph is one line however wide, and no line hides. On or off: every size is drawn exactly
  // (text_layout_magnification).
  std::optional<TextFitLines> fit_lines{std::nullopt};
};
// Whether the setting applies to what the other settings describe.
[[nodiscard]] bool text_settings_fit_lines(const TextToolSettings& settings);


// The document a text layer is rasterized from, plus the font/width the layout was built against.
// Built by build_text_render_document -- the single construction shared by the rasterizer and the
// caret/selection layout so glyphs and caret geometry can never diverge.
struct TextRenderDocument {
  std::unique_ptr<QTextDocument> document;
  QFont font;
  int text_width{0};
};


// Paragraph alignment names: patchy.text.paragraph_runs column 2 and the script API's align
// values, persisted, so never rename one. left, center, right, then Photoshop's justify modes,
// which differ only in the last line: justify (last line left), justifyCenter, justifyRight and
// justifyAll (the last line spread too). A justified block is Qt::AlignJustify plus its
// kTextBlockJustifyLastLineProperty.
QString paragraph_alignment_name(const QTextBlockFormat& format);
// The canonical spelling of an alignment name (any letter case), empty when it is none.
QString canonical_paragraph_alignment_name(const QString& name);
// Qt's horizontal alignment for a name: every justify mode is Qt::AlignJustify.
Qt::Alignment paragraph_alignment_from_name(const QString& name);
// Sets the alignment and the justified last line of `format` (an unknown name is left).
void set_paragraph_alignment(QTextBlockFormat& format, const QString& name);

// What holds a paragraph's lines, for the alignment the controls offer: a text box (area text
// too) takes every mode; point text and text on a path are one line with no justify choice.
enum class TextAlignmentFlow { Box, Point, Path };

// Stored names are logical, as Qt and Photoshop keep them: "left" is the paragraph's start edge,
// which is the right in a right-to-left paragraph, and justifyRight sets the last line at the
// end edge. The controls show and take sides. This swaps left with right and justify with
// justifyRight for a right-to-left paragraph and is its own inverse, so it turns a stored name
// into the shown one and a picked one into the stored one.
QString paragraph_alignment_name_for_direction(const QString& name, Qt::LayoutDirection direction);
// The plain alignment a justify mode comes to where there is no justify choice (GitHub issue
// 717): point text sets every mode at its start edge; a line on a path follows the mode's last
// line (Photoshop draws it so), with Justify all read as Left. Other names pass through.
QString plain_paragraph_alignment_name(const QString& name, TextAlignmentFlow flow);
// The name the alignment controls show for a stored one: the plain alignment outside a box,
// then the side for the paragraph's direction.
QString shown_paragraph_alignment_name(const QString& stored, Qt::LayoutDirection direction,
                                       TextAlignmentFlow flow);
// The name to store for one a control picked: the inverse of shown_paragraph_alignment_name.
// A justify mode picked for point or path text is stored as its plain alignment.
QString stored_paragraph_alignment_name(const QString& shown, Qt::LayoutDirection direction,
                                        TextAlignmentFlow flow);
// A change Patchy itself makes to the document a text session is editing: a format sync or a
// font substitution after a keystroke, the rescale after a zoom. Everything changed while one
// of these is alive is one step of the editor's undo list, marked by a serial number kept in
// the document (on the root frame's format, so undoing the step puts the old number back). The
// session's Undo and Redo see the number change and step past it to the user's own edits
// (InlineTextEdit::step_history in main_window.cpp, GitHub issue 806). Qt cannot join such a
// change to the keystroke before it: a typed character is a single undo item, which
// QTextCursor::joinPreviousEditBlock does not extend. A block that changed nothing leaves no
// step, and one made before any user edit leaves the undo list empty.
class ProgrammaticTextEdit {
public:
  explicit ProgrammaticTextEdit(QTextDocument& document);
  ~ProgrammaticTextEdit();
  ProgrammaticTextEdit(const ProgrammaticTextEdit&) = delete;
  ProgrammaticTextEdit& operator=(const ProgrammaticTextEdit&) = delete;

private:
  QTextDocument& document_;
  QTextCursor cursor_;
  int steps_before_{0};
};
// The serial number of the last ProgrammaticTextEdit step the document holds (0: none).
[[nodiscard]] int programmatic_text_edit_serial(const QTextDocument& document);

// The canvas zoom a session's editor document is scaled to, kept in the document itself (on
// its root frame, so it is undone and redone with the formats): an Undo that takes back a
// rescale also says which zoom the formats are at now. Empty when the document carries none.
[[nodiscard]] std::optional<double> text_document_format_zoom(const QTextDocument& document);
void set_text_document_format_zoom(QTextDocument& document, double zoom);

// "Fit lines to width" for a whole text document (docs/text-fit-lines.md), on its root frame too: an Undo
// that takes back the sizes the setting led to takes back the setting. Empty for a document without one.
[[nodiscard]] std::optional<TextFitLines> text_document_fit_lines(const QTextDocument& document);
void set_text_document_fit_lines(QTextDocument& document, const std::optional<TextFitLines>& fit);
// Tells one time the setting came to a document from another: a Redo brings back the number of the time an Undo
// took back. 0 without the setting.
[[nodiscard]] int text_document_fit_lines_serial(const QTextDocument& document);

void set_text_display_family(QTextCharFormat& format, const QString& family);
QString text_display_family_from_format(const QTextCharFormat& format, const QString& fallback);
QTextCharFormat text_format_with_smoothing(QTextCharFormat format, int anti_alias);
void apply_text_smoothing_to_document(QTextDocument& document, int anti_alias);
void set_stretch_for_advance_ratio(QFont& font, double ratio, int naive_value);

// The largest stretch QFont takes (40 times the width).
inline constexpr int kLargestFontStretch = 4000;

// The advances `font` delivers over those of its face at the face's own width: measured, because a
// stretch of 100 is not that width on a face with another width class (docs/text-tool-layout.md).
[[nodiscard]] double font_advance_stretch(const QFont& font);

// What a stretch of 100 makes of the advances of `font`'s face: 1 for a normal face, 4/3 for a
// Condensed one (width class 75; Impact, Arial Narrow).
[[nodiscard]] double font_width_class_stretch(const QFont& font);
// The FontSize a format asks for, without its vertical scale (kTextExactSizeFormatProperty, or what the
// font's pixel size says).
[[nodiscard]] double character_format_size_basis(const QTextCharFormat& format);
// A glyph scale property of a format, 1 when it has none.
[[nodiscard]] double character_format_scale_property(const QTextCharFormat& format, int property_id);
// The font a format's exact size, tracking and glyph scales ask for: the vertical scale is in the pixel size
// and the stretch carries the width-to-height ratio.
void apply_character_format_glyph_scale(QTextCharFormat& format);
void scale_document_font_sizes(QTextDocument& document, double scale);
// The same for one format: its font, exact size, baseline shift, leading and tracking. False when
// nothing changed.
bool scale_text_char_format(QTextCharFormat& format, double scale);
std::unique_ptr<QTextDocument> copy_text_document_formats(const QTextDocument& source);
QString rich_text_runs_from_document(const QTextDocument& document, const TextToolSettings& fallback,
                                     QColor fallback_color);
// A runs-list version header ("v1" .. "v9", or a later one).
bool is_text_runs_version_line(const QString& line);
// The character-panel styles of one format (runs v9 column 16, GitHub issue 346): caps 1 Small
// Caps, 2 All Caps; baseline 1 superscript, 2 subscript.
struct TextCharacterStyles {
  int caps{0};
  int baseline{0};
  bool underline{false};
  bool strikethrough{false};
  bool ordinals{false};
  bool fractions{false};
  bool ligatures{true};
  bool contextual_alternates{false};
  bool discretionary_ligatures{false};
  bool swash{false};
  bool stylistic_alternates{false};
  bool titling_alternates{false};
  // Photoshop's hyphenation and spelling language, Txt2 numbering; -1 unset (GitHub issue 682).
  // Patchy draws nothing from it: it is kept so a Photoshop file's text keeps its tag.
  int language{-1};
  // Photoshop's Middle Eastern settings (digit set, diacritic x and y offsets, mark distance
  // from the baseline, Justification Alternates), kept for the file like the language (GitHub
  // issue 683; psd::PsdTextStyleRun has the values).
  int digit_set{0};
  double diacritic_x_offset{0.0};
  double diacritic_y_offset{0.0};
  double mark_y_distance{100.0};
  bool justification_alternates{false};
  // Photoshop's kerning: 0 manual, where `kerning` (1/1000 em) is the gap after each letter of the
  // run, 1 Metrics, the font's own, 2 Optical, which Patchy keeps and draws as Metrics.
  int kerning_mode{1};
  double kerning{0.0};
  // A glyph picked for the letter, and the stylistic sets that are on (GitHub issue 900;
  // psd::PsdTextStyleRun has the values).
  std::optional<psd::PsdPickedGlyph> picked_glyph;
  std::uint32_t stylistic_sets{0};
  [[nodiscard]] bool any() const noexcept {
    return caps != 0 || baseline != 0 || underline || strikethrough || ordinals || fractions || !ligatures ||
           contextual_alternates || discretionary_ligatures || swash || stylistic_alternates || titling_alternates ||
           language >= 0 || digit_set != 0 || diacritic_x_offset != 0.0 || diacritic_y_offset != 0.0 ||
           mark_y_distance != 100.0 || justification_alternates || kerning_mode != 1 || picked_glyph.has_value() ||
           stylistic_sets != 0;
  }
  // Any OpenType feature request other than Photoshop's defaults (ligatures on, the rest off).
  [[nodiscard]] bool any_features() const noexcept {
    return ordinals || fractions || !ligatures || contextual_alternates || discretionary_ligatures || swash ||
           stylistic_alternates || titling_alternates || stylistic_sets != 0;
  }
  friend bool operator==(const TextCharacterStyles&, const TextCharacterStyles&) = default;
};
TextCharacterStyles text_character_styles_from_format(const QTextCharFormat& format);
void set_text_character_styles_on_format(QTextCharFormat& format, const TextCharacterStyles& styles);
// Manual kerning of `format` (TextCharacterStyles::kerning), in the pixels of its size: what each of
// its letters adds to the gap after it. 0 for Metrics and Optical.
double text_manual_kerning(const QTextCharFormat& format);
// The font's own kerning between two letters set in `format`, in the pixels of its size.
double text_pair_kerning(const QTextCharFormat& format, const QString& letter, const QString& next);
// The gap after `letter` as a manual number would say it: the letter's own number, or what the
// font's kerning makes of the pair (0 between two faces or sizes, and between letters that stand
// upright in a column).
double text_gap_kerning_number(const QTextCharFormat& format, const QString& letter,
                               const QTextCharFormat& next_format, const QString& next, bool vertical);
// The gap between two letters, each a grapheme cluster, which kerning is about.
struct TextLetterGap {
  int letter_start{0};     // of the letter before the gap, whose format has the gap's setting
  int letter_end{0};       // the gap
  QTextCharFormat format;  // that letter's
  double number{0.0};      // text_gap_kerning_number
  double font_number{0.0};  // what the font makes of the pair, whatever the setting
};
// The gap at `position`; nullopt at either end of a paragraph and beside a line break.
std::optional<TextLetterGap> text_letter_gap(const QTextDocument& document, int position, bool vertical);
// A manual number belongs to one gap, so letters typed after it do not take it over.
bool clear_text_kerning_number(QTextCharFormat& format);
// A picked glyph belongs to one letter in one font: another font or style takes it away.
bool clear_text_picked_glyph(QTextCharFormat& format);
// What text typed or put in next to a letter never takes over from it: its kerning number and its picked
// glyph.
bool clear_text_settings_of_one_letter(QTextCharFormat& format);
// The glyphs one line of `text` is drawn with, shaped as the render document shapes it.
QList<quint32> shaped_text_glyphs(const QString& text, const QFont& font);
// The OpenType feature of bit `index` of TextCharacterStyles::stylistic_sets: ss01 for 0, ss20 for 19.
QFont::Tag stylistic_set_feature(int index);
// The face `font` names, never one Qt puts in its place; nullopt when its family is not installed.
std::optional<QRawFont> text_own_raw_font(const QFont& font);
// Photoshop draws no font kerning in the gap before a manual letter, whatever the file says, so the
// letters before one get the number the font's kerning amounts to, back to the first pair the font
// does not kern. Every program then draws those gaps as the editor shows them.
void state_font_kerning_before_manual_letters(QTextDocument& document, bool vertical);
// The way back, for a letter that starts at `position` and lost its manual number: the letters before
// it that only state the font's kerning are Metrics again.
void unstate_font_kerning_before(QTextDocument& document, int position, bool vertical);
QString serialize_text_character_styles(const TextCharacterStyles& styles);
TextCharacterStyles parse_text_character_styles(const QString& field);
// Render documents (build_text_render_document): turns the character styles into fonts, baseline
// shifts and OpenType feature fragments. Underline and strikethrough stay flags; the render plan
// draws them. Vertical text takes the caps, superscript and subscript only.
void apply_text_character_styles_to_document(QTextDocument& document, bool vertical);
// A render-document fragment drawn from its own featured shaping, and the font that shaping uses.
bool text_format_has_render_features(const QTextCharFormat& format);
QFont text_render_featured_font(const QTextCharFormat& format);
QString paragraph_runs_from_document(const QTextDocument& document);
void apply_paragraph_runs_to_document(QTextDocument& document, const QString& paragraph_runs, double scale = 1.0);
void apply_patchy_text_runs_to_document(QTextDocument& document, const QString& runs_text, const QFont& fallback_font,
                                        QColor fallback_color, double scale, int anti_alias);
QString document_html_from_text_runs(const QString& text, const QString& rich_text_runs,
                                     const TextToolSettings& fallback, QColor fallback_color);
// `replacements` (Resolve Missing Fonts) swaps only the families it names and leaves every other
// missing family as it is; without it each missing family moves to the face drawing it. True when a
// family was replaced.
bool substitute_missing_document_font_families(QTextDocument& document,
                                               const TextFontReplacements* replacements = nullptr);
// `magnification` is the part of both scales that is there for precision alone
// (text_layout_magnification); what is measured in pixels grows by it.
TextRenderDocument build_text_render_document(const TextToolSettings& settings, QColor color,
                                              std::int32_t max_width, const QString& paragraph_runs,
                                              const QString& rich_text_runs, double metric_scale,
                                              double layout_scale = 1.0, double box_scale = 1.0,
                                              double magnification = 1.0);
// Qt lays text out at whole pixel sizes only, so lines of many fractional sizes are laid out this many
// times larger and drawn through the inverse. A power of two; 1 for everything but text with
// TextToolSettings::fit_lines. `scale` is what the run sizes are multiplied by otherwise.
[[nodiscard]] double text_layout_magnification(const TextToolSettings& settings, const QString& rich_text_runs,
                                               double scale);
// The magnification `document` was built at.
[[nodiscard]] double text_layout_magnification_of(const QTextDocument& document);
// The face stored runs open with: the first run's bold and italic (nullopt without a run), and the
// first recorded style name.
std::optional<TextStyleFlags> first_text_run_flags(const QString& rich_text_runs);
QString first_text_run_style_name(const QString& rich_text_runs);

}  // namespace patchy::ui
