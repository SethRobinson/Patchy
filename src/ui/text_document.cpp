#include "ui/text_document.hpp"
#include "ui/text_font_service.hpp"
#include "ui/text_language_font.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_list_markers.hpp"
#include "ui/text_area_layout.hpp"
#include "ui/text_path_layout.hpp"
#include "ui/text_picture_glyphs.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/edit_conversions.hpp"
#include "core/opentype_tables.hpp"
#include "core/pixel_grid.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_area.hpp"
#include "psd/psd_text_runs.hpp"
#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include <QBrush>
#include <QByteArray>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextFrame>
#include <QTextFrameFormat>
#include <QTextLayout>
#include <QTextOption>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace patchy::ui {
void scale_font_width(QFont& font, double scale);
void scale_document_font_widths(QTextDocument& document, double scale);
QString normalized_rich_text_html(const QTextDocument& source);
void apply_plain_text_format(QTextDocument& document, const QFont& font, QColor color);
void resolve_document_font_styles(QTextDocument& document);
void apply_faux_bold_to_document(QTextDocument& document, double magnification);

bool is_text_runs_version_line(const QString& line) {
  if (line.size() < 2 || line.front() != QLatin1Char('v')) {
    return false;
  }
  return std::all_of(line.begin() + 1, line.end(), [](QChar ch) { return ch >= QLatin1Char('0') && ch <= QLatin1Char('9'); });
}

namespace {

psd::PsdTextStyleRun psd_run_with_styles(const TextCharacterStyles& styles) {
  psd::PsdTextStyleRun run;
  run.font_caps = styles.caps;
  run.font_baseline = styles.baseline;
  run.underline = styles.underline;
  run.strikethrough = styles.strikethrough;
  run.ordinals = styles.ordinals;
  run.fractions = styles.fractions;
  run.ligatures = styles.ligatures;
  run.contextual_alternates = styles.contextual_alternates;
  run.discretionary_ligatures = styles.discretionary_ligatures;
  run.swash = styles.swash;
  run.stylistic_alternates = styles.stylistic_alternates;
  run.titling_alternates = styles.titling_alternates;
  if (styles.language >= 0) {
    run.language = styles.language;
  }
  run.digit_set = styles.digit_set;
  run.diacritic_x_offset = styles.diacritic_x_offset;
  run.diacritic_y_offset = styles.diacritic_y_offset;
  run.mark_y_distance = styles.mark_y_distance;
  run.justification_alternates = styles.justification_alternates;
  run.kerning_mode = styles.kerning_mode;
  run.kerning = styles.kerning;
  run.picked_glyph = styles.picked_glyph;
  run.stylistic_sets = styles.stylistic_sets;
  return run;
}

void copy_middle_eastern_settings(const psd::PsdTextStyleRun& run, TextCharacterStyles& styles) {
  styles.digit_set = run.digit_set;
  styles.diacritic_x_offset = run.diacritic_x_offset;
  styles.diacritic_y_offset = run.diacritic_y_offset;
  styles.mark_y_distance = run.mark_y_distance;
  styles.justification_alternates = run.justification_alternates;
  styles.kerning_mode = run.kerning_mode;
  styles.kerning = run.kerning;
  styles.picked_glyph = run.picked_glyph;
  styles.stylistic_sets = run.stylistic_sets;
}

int format_choice(const QTextCharFormat& format, int property_id) {
  const auto value = format.property(property_id).toInt();
  return value == 1 || value == 2 ? value : 0;
}

// Letters whose forms join their neighbours': a run must not be cut inside them.
bool text_has_cursive_letters(const QString& text) {
  return std::any_of(text.begin(), text.end(), [](QChar letter) {
    switch (letter.script()) {
      case QChar::Script_Arabic:
      case QChar::Script_Syriac:
      case QChar::Script_Nko:
      case QChar::Script_Mandaic:
      case QChar::Script_Mongolian:
      case QChar::Script_PhagsPa:
      case QChar::Script_Manichaean:
      case QChar::Script_PsalterPahlavi:
        return true;
      default:
        return false;
    }
  });
}

// Whether two formats draw with one face at one size, so that the font's kerning applies between
// their letters.
bool text_formats_share_font(const QTextCharFormat& first, const QTextCharFormat& second) {
  auto a = first.font();
  auto b = second.font();
  for (auto* font : {&a, &b}) {
    font->setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
    font->setKerning(true);
    font->setUnderline(false);
    font->setStrikeOut(false);
  }
  return a == b && photoshop_char_exact_size(first) == photoshop_char_exact_size(second) &&
         format_choice(first, kTextFontCapsFormatProperty) == format_choice(second, kTextFontCapsFormatProperty) &&
         format_choice(first, kTextFontBaselineFormatProperty) == format_choice(second, kTextFontBaselineFormatProperty);
}

}  // namespace

TextCharacterStyles text_character_styles_from_format(const QTextCharFormat& format) {
  TextCharacterStyles styles;
  styles.caps = format_choice(format, kTextFontCapsFormatProperty);
  styles.baseline = format_choice(format, kTextFontBaselineFormatProperty);
  styles.underline = format.property(kTextUnderlineFormatProperty).toBool();
  styles.strikethrough = format.property(kTextStrikethroughFormatProperty).toBool();
  styles.ordinals = format.property(kTextOrdinalsFormatProperty).toBool();
  styles.fractions = format.property(kTextFractionsFormatProperty).toBool();
  styles.ligatures = !format.property(kTextLigaturesOffFormatProperty).toBool();
  styles.contextual_alternates = format.property(kTextContextualAlternatesFormatProperty).toBool();
  styles.discretionary_ligatures = format.property(kTextDiscretionaryLigaturesFormatProperty).toBool();
  styles.swash = format.property(kTextSwashFormatProperty).toBool();
  styles.stylistic_alternates = format.property(kTextStylisticAlternatesFormatProperty).toBool();
  styles.titling_alternates = format.property(kTextTitlingAlternatesFormatProperty).toBool();
  if (format.hasProperty(kTextLanguageFormatProperty)) {
    const auto language = format.property(kTextLanguageFormatProperty).toInt();
    styles.language = psd::valid_photoshop_text_language(language) ? language : -1;
  }
  if (format.hasProperty(kTextMiddleEasternFormatProperty)) {
    psd::PsdTextStyleRun run;
    psd::parse_text_run_character_styles(format.property(kTextMiddleEasternFormatProperty).toString().toStdString(),
                                         run);
    copy_middle_eastern_settings(run, styles);
  }
  return styles;
}

double text_manual_kerning(const QTextCharFormat& format) {
  const auto styles = text_character_styles_from_format(format);
  if (styles.kerning_mode != psd::kTextKerningManual || !std::isfinite(styles.kerning)) {
    return 0.0;
  }
  auto horizontal_scale = 1.0;
  if (const auto value = format.property(kTextHorizontalScaleFormatProperty).toDouble();
      std::isfinite(value) && value > 0.01 && value < 100.0) {
    horizontal_scale = value;
  }
  return styles.kerning / 1000.0 * photoshop_char_exact_size(format) * horizontal_scale;
}

void set_text_character_styles_on_format(QTextCharFormat& format, const TextCharacterStyles& styles) {
  // Off is written as an explicit 0/false rather than cleared, so a mergeCharFormat of the
  // change reaches runs that had the style on.
  format.setProperty(kTextFontCapsFormatProperty, styles.caps == 1 || styles.caps == 2 ? styles.caps : 0);
  format.setProperty(kTextFontBaselineFormatProperty,
                     styles.baseline == 1 || styles.baseline == 2 ? styles.baseline : 0);
  format.setProperty(kTextUnderlineFormatProperty, styles.underline);
  format.setProperty(kTextStrikethroughFormatProperty, styles.strikethrough);
  format.setProperty(kTextOrdinalsFormatProperty, styles.ordinals);
  format.setProperty(kTextFractionsFormatProperty, styles.fractions);
  format.setProperty(kTextLigaturesOffFormatProperty, !styles.ligatures);
  format.setProperty(kTextContextualAlternatesFormatProperty, styles.contextual_alternates);
  format.setProperty(kTextDiscretionaryLigaturesFormatProperty, styles.discretionary_ligatures);
  format.setProperty(kTextSwashFormatProperty, styles.swash);
  format.setProperty(kTextStylisticAlternatesFormatProperty, styles.stylistic_alternates);
  format.setProperty(kTextTitlingAlternatesFormatProperty, styles.titling_alternates);
  if (styles.language >= 0) {
    format.setProperty(kTextLanguageFormatProperty, styles.language);
  } else {
    format.clearProperty(kTextLanguageFormatProperty);
  }
  // The Middle Eastern settings, the kept kerning, a picked glyph and the stylistic sets ride as their
  // own column 16 tokens, one property for all of them.
  TextCharacterStyles middle_eastern;
  middle_eastern.digit_set = styles.digit_set;
  middle_eastern.diacritic_x_offset = styles.diacritic_x_offset;
  middle_eastern.diacritic_y_offset = styles.diacritic_y_offset;
  middle_eastern.mark_y_distance = styles.mark_y_distance;
  middle_eastern.justification_alternates = styles.justification_alternates;
  middle_eastern.kerning_mode = styles.kerning_mode;
  middle_eastern.kerning = styles.kerning;
  middle_eastern.picked_glyph = styles.picked_glyph;
  middle_eastern.stylistic_sets = styles.stylistic_sets;
  if (middle_eastern.any()) {
    format.setProperty(kTextMiddleEasternFormatProperty, serialize_text_character_styles(middle_eastern));
  } else {
    format.clearProperty(kTextMiddleEasternFormatProperty);
  }
}

QString serialize_text_character_styles(const TextCharacterStyles& styles) {
  return QString::fromStdString(psd::serialize_text_run_character_styles(psd_run_with_styles(styles)));
}

TextCharacterStyles parse_text_character_styles(const QString& field) {
  psd::PsdTextStyleRun run;
  psd::parse_text_run_character_styles(field.trimmed().toStdString(), run);
  TextCharacterStyles styles;
  styles.caps = run.font_caps;
  styles.baseline = run.font_baseline;
  styles.underline = run.underline;
  styles.strikethrough = run.strikethrough;
  styles.ordinals = run.ordinals;
  styles.fractions = run.fractions;
  styles.ligatures = run.ligatures;
  styles.contextual_alternates = run.contextual_alternates;
  styles.discretionary_ligatures = run.discretionary_ligatures;
  styles.swash = run.swash;
  styles.stylistic_alternates = run.stylistic_alternates;
  styles.titling_alternates = run.titling_alternates;
  styles.language = run.language.value_or(-1);
  copy_middle_eastern_settings(run, styles);
  return styles;
}

void set_text_display_family(QTextCharFormat& format, const QString& family) {
  format.setProperty(kTextDisplayFamilyFormatProperty, canonical_text_display_family(family));
}

QString text_display_family_from_format(const QTextCharFormat& format, const QString& fallback) {
  const auto stored = format.property(kTextDisplayFamilyFormatProperty).toString().trimmed();
  if (!stored.isEmpty()) {
    return stored;
  }
  const auto families = format.font().families();
  if (families.size() >= 2 && text_family_uses_photoshop_latin_fallback(families.at(1))) {
    return families.at(1);
  }
  const auto family = format.font().family().trimmed();
  if (!family.isEmpty()) {
    return family;
  }
  return fallback.trimmed().isEmpty() ? default_text_family() : fallback.trimmed();
}

namespace {

struct ParagraphAlignmentName {
  const char* name;
  Qt::Alignment alignment;
  TextJustifyLastLine last_line;
};

constexpr std::array<ParagraphAlignmentName, 7> kParagraphAlignmentNames{{
    {"left", Qt::AlignLeft, TextJustifyLastLine::Left},
    {"center", Qt::AlignHCenter, TextJustifyLastLine::Left},
    {"right", Qt::AlignRight, TextJustifyLastLine::Left},
    {"justify", Qt::AlignJustify, TextJustifyLastLine::Left},
    {"justifyCenter", Qt::AlignJustify, TextJustifyLastLine::Center},
    {"justifyRight", Qt::AlignJustify, TextJustifyLastLine::Right},
    {"justifyAll", Qt::AlignJustify, TextJustifyLastLine::All},
}};

const ParagraphAlignmentName* find_paragraph_alignment_name(const QString& name) {
  const auto trimmed = name.trimmed();
  for (const auto& entry : kParagraphAlignmentNames) {
    if (trimmed.compare(QLatin1String(entry.name), Qt::CaseInsensitive) == 0) {
      return &entry;
    }
  }
  return nullptr;
}

}  // namespace

QString paragraph_alignment_name(const QTextBlockFormat& format) {
  const auto alignment = format.alignment();
  if ((alignment & Qt::AlignHCenter) != 0) {
    return QStringLiteral("center");
  }
  if ((alignment & Qt::AlignRight) != 0) {
    return QStringLiteral("right");
  }
  if ((alignment & Qt::AlignJustify) != 0) {
    switch (text_justify_last_line(format)) {
      case TextJustifyLastLine::Center:
        return QStringLiteral("justifyCenter");
      case TextJustifyLastLine::Right:
        return QStringLiteral("justifyRight");
      case TextJustifyLastLine::All:
        return QStringLiteral("justifyAll");
      case TextJustifyLastLine::Left:
        break;
    }
    return QStringLiteral("justify");
  }
  return QStringLiteral("left");
}

QString canonical_paragraph_alignment_name(const QString& name) {
  const auto* entry = find_paragraph_alignment_name(name);
  return entry != nullptr ? QString::fromLatin1(entry->name) : QString();
}

Qt::Alignment paragraph_alignment_from_name(const QString& name) {
  const auto* entry = find_paragraph_alignment_name(name);
  return entry != nullptr ? entry->alignment : Qt::Alignment(Qt::AlignLeft);
}

void set_paragraph_alignment(QTextBlockFormat& format, const QString& name) {
  const auto* entry = find_paragraph_alignment_name(name);
  if (entry == nullptr) {
    return;
  }
  format.setAlignment(entry->alignment);
  format.setProperty(kTextBlockJustifyLastLineProperty, static_cast<int>(entry->last_line));
}

QString paragraph_alignment_name_for_direction(const QString& name, Qt::LayoutDirection direction) {
  if (direction != Qt::RightToLeft) {
    return name;
  }
  if (name == QLatin1String("left")) {
    return QStringLiteral("right");
  }
  if (name == QLatin1String("right")) {
    return QStringLiteral("left");
  }
  if (name == QLatin1String("justify")) {
    return QStringLiteral("justifyRight");
  }
  if (name == QLatin1String("justifyRight")) {
    return QStringLiteral("justify");
  }
  return name;
}

QString plain_paragraph_alignment_name(const QString& name, TextAlignmentFlow flow) {
  if (flow == TextAlignmentFlow::Box || !name.startsWith(QLatin1String("justify"))) {
    return name;
  }
  if (flow == TextAlignmentFlow::Path) {
    if (name == QLatin1String("justifyCenter")) {
      return QStringLiteral("center");
    }
    if (name == QLatin1String("justifyRight")) {
      return QStringLiteral("right");
    }
  }
  return QStringLiteral("left");
}

QString shown_paragraph_alignment_name(const QString& stored, Qt::LayoutDirection direction,
                                       TextAlignmentFlow flow) {
  return paragraph_alignment_name_for_direction(plain_paragraph_alignment_name(stored, flow), direction);
}

QString stored_paragraph_alignment_name(const QString& shown, Qt::LayoutDirection direction,
                                        TextAlignmentFlow flow) {
  return plain_paragraph_alignment_name(paragraph_alignment_name_for_direction(shown, direction), flow);
}

namespace {
// Properties of the root frame's format; the character and block format properties are in
// text_layout.hpp (UserProperty + 31 to + 63).
constexpr int kTextDocumentFormatZoomProperty = QTextFormat::UserProperty + 64;
constexpr int kTextDocumentProgrammaticSerialProperty = QTextFormat::UserProperty + 65;
constexpr int kTextDocumentFitLinesProperty = QTextFormat::UserProperty + 73;
constexpr int kTextDocumentFitLinesSerialProperty = QTextFormat::UserProperty + 76;
}  // namespace

ProgrammaticTextEdit::ProgrammaticTextEdit(QTextDocument& document)
    : document_(document), cursor_(&document), steps_before_(document.availableUndoSteps()) {
  cursor_.beginEditBlock();
}

ProgrammaticTextEdit::~ProgrammaticTextEdit() {
  // Undo items were added, so something changed: mark the step. (With undo off the count
  // stays 0 and there is nothing to mark.)
  const bool changed = document_.availableUndoSteps() != steps_before_;
  if (changed) {
    if (auto* root = document_.rootFrame(); root != nullptr) {
      auto format = root->frameFormat();
      format.setProperty(kTextDocumentProgrammaticSerialProperty, programmatic_text_edit_serial(document_) + 1);
      root->setFrameFormat(format);
    }
  }
  cursor_.endEditBlock();
  if (changed && steps_before_ == 0) {
    // Nothing of the user's to undo yet: the undo list stays empty.
    document_.clearUndoRedoStacks();
  }
}

int programmatic_text_edit_serial(const QTextDocument& document) {
  const auto* root = document.rootFrame();
  return root == nullptr ? 0 : root->frameFormat().property(kTextDocumentProgrammaticSerialProperty).toInt();
}

std::optional<double> text_document_format_zoom(const QTextDocument& document) {
  const auto* root = document.rootFrame();
  if (root == nullptr) {
    return std::nullopt;
  }
  bool ok = false;
  const auto zoom = root->frameFormat().property(kTextDocumentFormatZoomProperty).toDouble(&ok);
  return ok && std::isfinite(zoom) && zoom > 0.0 ? std::optional<double>(zoom) : std::nullopt;
}

void set_text_document_format_zoom(QTextDocument& document, double zoom) {
  auto* root = document.rootFrame();
  if (root == nullptr) {
    return;
  }
  auto format = root->frameFormat();
  format.setProperty(kTextDocumentFormatZoomProperty, zoom);
  root->setFrameFormat(format);
}

std::optional<TextFitLines> text_document_fit_lines(const QTextDocument& document) {
  const auto* root = document.rootFrame();
  const auto value = root == nullptr ? QVariant() : root->frameFormat().property(kTextDocumentFitLinesProperty);
  return value.isValid() ? parse_text_fit_lines(value.toString().toStdString()) : std::nullopt;
}

void set_text_document_fit_lines(QTextDocument& document, const std::optional<TextFitLines>& fit) {
  auto* root = document.rootFrame();
  const auto before = text_document_fit_lines(document);
  if (root == nullptr || before == fit) {
    return;
  }
  auto format = root->frameFormat();
  if (fit.has_value()) {
    format.setProperty(kTextDocumentFitLinesProperty, QString::fromStdString(serialize_text_fit_lines(*fit)));
    if (!before.has_value()) {
      static int last_serial = 0;
      format.setProperty(kTextDocumentFitLinesSerialProperty, ++last_serial);
    }
  } else {
    format.clearProperty(kTextDocumentFitLinesProperty);
    format.clearProperty(kTextDocumentFitLinesSerialProperty);
  }
  root->setFrameFormat(format);
}

int text_document_fit_lines_serial(const QTextDocument& document) {
  const auto* root = document.rootFrame();
  return root == nullptr ? 0 : root->frameFormat().property(kTextDocumentFitLinesSerialProperty).toInt();
}

QTextCharFormat text_format_with_smoothing(QTextCharFormat format, int anti_alias) {
  auto font = format.font();
  configure_text_font_smoothing(font, anti_alias);
  format.setFont(font);
  return format;
}

void apply_text_smoothing_to_document(QTextDocument& document, int anti_alias) {
  auto default_font = document.defaultFont();
  configure_text_font_smoothing(default_font, anti_alias);
  document.setDefaultFont(default_font);

  // Only the runs that are not smoothed this way yet. A text session runs this after every
  // keystroke, and a format merge is a step in the editor's undo list even when it changes
  // nothing: Ctrl+Z then took those steps back one at a time, moving the caret and leaving
  // the typing (GitHub issue 806). The session runs it inside a ProgrammaticTextEdit.
  struct FormatRange {
    int position{0};
    int length{0};
    QTextCharFormat format;
  };
  std::vector<FormatRange> ranges;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto current = fragment.charFormat();
      auto smoothed = text_format_with_smoothing(current, anti_alias);
      if (smoothed != current) {
        ranges.push_back(FormatRange{fragment.position(), fragment.length(), std::move(smoothed)});
      }
    }
  }
  for (const auto& range : ranges) {
    QTextCursor cursor(&document);
    cursor.setPosition(range.position);
    cursor.setPosition(range.position + range.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(range.format);
  }
}

double font_advance_stretch(const QFont& font) {
  if (font.stretch() == QFont::AnyStretch) {
    return 1.0;
  }
  QFont measured = font;
  measured.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
  const auto current = QFontMetricsF(measured).horizontalAdvance(QLatin1Char('H'));
  measured.setStretch(QFont::AnyStretch);
  const auto reference = QFontMetricsF(measured).horizontalAdvance(QLatin1Char('H'));
  return reference > 0.0 && current > 0.0 ? current / reference : 1.0;
}

double font_width_class_stretch(const QFont& font) {
  QFont normal = font;
  normal.setStretch(100);
  const auto stretch = font_advance_stretch(normal);
  // The classes next to normal are 87.5 and 112.5: anything nearer is not one.
  return std::abs(stretch - 1.0) > 0.05 ? stretch : 1.0;
}

namespace {
// Qt also picks the face by the stretch: below about 87, "Arial" becomes the Arial Narrow installed
// beside it, which is narrow already and came out a tenth too wide. Naming the face the letters had
// keeps it; only a font that would change face gets the name.
void keep_font_face_when_stretched(QFont& font, int stretch) {
  if (!font.styleName().isEmpty()) {
    return;
  }
  QFont probe = font;
  probe.setStretch(QFont::AnyStretch);
  const auto face = QFontInfo(probe).styleName();
  probe.setStretch(stretch);
  if (!face.isEmpty() && QFontInfo(probe).styleName() != face) {
    font.setStyleName(face);
  }
}
}  // namespace

// Sets the stretch whose RENDERED advances scale by `ratio` of the unstretched face.
// `naive_value` is the caller's historical round(ratio * 100) encoding, computed by the
// caller so each site's arithmetic stays exactly what it always was. That value is correct
// on DirectWrite/GDI and FreeType, whose advances scale linearly with the stored stretch,
// but Qt's CoreText engine applies a synthesized stretch to advances TWICE -- once baked
// into the CTFont matrix and once as an explicit multiply on the already-scaled advances
// (qfontengine_coretext.mm, loadAdvancesForGlyphs, Qt 6.8) -- so stretch 90 rendered at 81%
// and the SNES box blurb lost 10% of its line length against Photoshop's raster on macOS.
// The sqrt encoding lands the requested ratio on that engine. Which one is right is decided
// by MEASURING this font, not by platform or by a per-process probe: fonts with a native
// width axis answer setStretch through real width matching (.AppleSystemUIFont measured
// x0.39 at stretch 50, neither linear nor squared, and a per-process probe cached off it),
// and a missing family's fallback engine ignores stretch entirely. On a linear engine the
// naive candidate measures ~exact and always wins (ties keep it too), so Windows and Linux
// pinned pixel output stays bit for bit; a Qt release that fixes CoreText flips macOS back
// by itself, and the imported-PSD text tests pin the rendered result on every platform.
//
// On a face whose own width class is not normal neither value is right: Qt divides the stretch by
// the class, so 101 made Impact a third wider and 50 left it at 67% (GitHub issue 901). There both
// encodings start from what a stretch of 100 makes of the face.
void set_stretch_for_advance_ratio(QFont& font, double ratio, int naive_value) {
  if (!std::isfinite(ratio) || ratio <= 0.0) {
    font.setStretch(naive_value);
    return;
  }
  keep_font_face_when_stretched(font, naive_value);
  auto class_ratio = ratio;
  if (const auto width_class = font_width_class_stretch(font); width_class != 1.0) {
    class_ratio = std::min(ratio, kLargestFontStretch / 100.0) / width_class;
    naive_value = std::clamp(static_cast<int>(std::lround(class_ratio * 100.0)), 1, kLargestFontStretch);
  }
  const auto sqrt_value =
      std::clamp(static_cast<int>(std::lround(std::sqrt(class_ratio) * 100.0)), 1, kLargestFontStretch);
  if (sqrt_value == naive_value) {
    font.setStretch(naive_value);
    return;
  }
  QFont unstretched = font;
  unstretched.setStretch(QFont::AnyStretch);
  const auto reference = QFontMetricsF(unstretched).horizontalAdvance(QLatin1Char('H'));
  if (!(reference > 0.0)) {
    font.setStretch(naive_value);
    return;
  }
  const auto target = reference * ratio;
  const auto advance_error = [&font, target](int value) {
    QFont probe = font;
    probe.setStretch(value);
    return std::abs(QFontMetricsF(probe).horizontalAdvance(QLatin1Char('H')) - target);
  };
  font.setStretch(advance_error(sqrt_value) < advance_error(naive_value) ? sqrt_value
                                                                         : naive_value);
}

void scale_font_width(QFont& font, double scale) {
  if (scale <= 0.0 || !std::isfinite(scale) || std::abs(scale - 1.0) < 0.0001) {
    return;
  }
  const auto stretch = font.stretch() > 0 ? font.stretch() : 100;
  // The historical encoding, byte for byte, for the linear engines.
  const auto naive =
      std::clamp(static_cast<int>(std::round(static_cast<double>(stretch) * scale)), 1, kLargestFontStretch);
  // The current advance ratio is MEASURED rather than decoded from the stored value, so a
  // sqrt-compensated stretch (see set_stretch_for_advance_ratio) rescales correctly too.
  QFont unstretched = font;
  unstretched.setStretch(QFont::AnyStretch);
  const auto reference = QFontMetricsF(unstretched).horizontalAdvance(QLatin1Char('H'));
  const auto current = QFontMetricsF(font).horizontalAdvance(QLatin1Char('H'));
  const auto current_ratio =
      reference > 0.0 && current > 0.0 ? current / reference : stretch / 100.0;
  set_stretch_for_advance_ratio(font, current_ratio * scale, naive);
}

bool scale_text_char_format(QTextCharFormat& format, double scale) {
  auto format_font = format.font();
  const auto before_pixel_size = format_font.pixelSize();
  const auto before_point_size = format_font.pointSizeF();
  const auto before_shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
  const auto before_leading = format.hasProperty(kTextLeadingFormatProperty)
                                  ? format.property(kTextLeadingFormatProperty).toDouble()
                                  : 0.0;
  // The exact (fractional) size scales alongside the int pixel size so Photoshop-layout
  // math stays sub-pixel across editor zoom changes and editor->document conversion.
  const auto before_exact_size = format.hasProperty(kTextExactSizeFormatProperty)
                                     ? format.property(kTextExactSizeFormatProperty).toDouble()
                                     : 0.0;
  scale_font_size(format_font, scale);
  bool changed = format_font.pixelSize() != before_pixel_size ||
                 std::abs(format_font.pointSizeF() - before_point_size) >= 0.0001;
  if (format.hasProperty(kTextBaselineShiftFormatProperty) && std::isfinite(before_shift)) {
    const auto scaled_shift = before_shift * scale;
    format.setProperty(kTextBaselineShiftFormatProperty, scaled_shift);
    changed = changed || std::abs(scaled_shift - before_shift) >= 0.0001;
  }
  if (format.hasProperty(kTextLeadingFormatProperty) && std::isfinite(before_leading) && before_leading > 0.0) {
    const auto scaled_leading = before_leading * scale;
    format.setProperty(kTextLeadingFormatProperty, scaled_leading);
    changed = changed || std::abs(scaled_leading - before_leading) >= 0.0001;
  }
  if (std::isfinite(before_exact_size) && before_exact_size > 0.0) {
    const auto scaled_exact = before_exact_size * scale;
    format.setProperty(kTextExactSizeFormatProperty, scaled_exact);
    if (format.hasProperty(kTextFitSizeFormatProperty)) {
      format.setProperty(kTextFitSizeFormatProperty, format.property(kTextFitSizeFormatProperty).toDouble() * scale);
    }
    // Re-derive the int pixel size from the exact value so repeated zoom round trips
    // do not accumulate integer-rounding drift. The exact size is the FontSize basis;
    // the glyph pixel size folds the character panel's vertical scale back in.
    if (format_font.pixelSize() > 0) {
      auto vertical_glyph_scale = 1.0;
      if (format.hasProperty(kTextVerticalScaleFormatProperty)) {
        const auto value = format.property(kTextVerticalScaleFormatProperty).toDouble();
        if (std::isfinite(value) && value > 0.01 && value < 100.0) {
          vertical_glyph_scale = value;
        }
      }
      format_font.setPixelSize(std::max(1, static_cast<int>(std::lround(scaled_exact * vertical_glyph_scale))));
    }
    changed = true;
  }
  if (format.hasProperty(kTextTrackingFormatProperty) && format_font.letterSpacingType() == QFont::AbsoluteSpacing) {
    const auto tracking = format.property(kTextTrackingFormatProperty).toDouble();
    if (std::isfinite(tracking) && std::abs(tracking) > 0.0001) {
      const auto exact = std::isfinite(before_exact_size) && before_exact_size > 0.0
                             ? before_exact_size * scale
                             : static_cast<double>(format_font.pixelSize());
      auto horizontal_glyph_scale = 1.0;
      if (format.hasProperty(kTextHorizontalScaleFormatProperty)) {
        const auto value = format.property(kTextHorizontalScaleFormatProperty).toDouble();
        if (std::isfinite(value) && value > 0.01 && value < 100.0) {
          horizontal_glyph_scale = value;
        }
      }
      format_font.setLetterSpacing(QFont::AbsoluteSpacing, tracking / 1000.0 * exact * horizontal_glyph_scale);
      changed = true;
    }
  }
  if (changed) {
    format.setFont(format_font);
  }
  return changed;
}

void scale_document_font_sizes(QTextDocument& document, double scale) {
  if (scale <= 0.0 || !std::isfinite(scale) || std::abs(scale - 1.0) < 0.0001) {
    return;
  }

  auto default_font = document.defaultFont();
  scale_font_size(default_font, scale);
  document.setDefaultFont(default_font);

  struct FormatRange {
    int position{0};
    int length{0};
    QTextCharFormat format;
  };
  struct BlockFormatRange {
    int position{0};
    int length{0};
    QTextBlockFormat format;
  };
  std::vector<FormatRange> ranges;
  std::vector<BlockFormatRange> block_ranges;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto block_format = block.blockFormat();
    auto scaled_block_format = block_format;
    scaled_block_format.setLeftMargin(block_format.leftMargin() * scale);
    scaled_block_format.setRightMargin(block_format.rightMargin() * scale);
    scaled_block_format.setTextIndent(block_format.textIndent() * scale);
    scaled_block_format.setTopMargin(block_format.topMargin() * scale);
    scaled_block_format.setBottomMargin(block_format.bottomMargin() * scale);
    if (std::abs(scaled_block_format.leftMargin() - block_format.leftMargin()) > 0.0001 ||
        std::abs(scaled_block_format.rightMargin() - block_format.rightMargin()) > 0.0001 ||
        std::abs(scaled_block_format.textIndent() - block_format.textIndent()) > 0.0001 ||
        std::abs(scaled_block_format.topMargin() - block_format.topMargin()) > 0.0001 ||
        std::abs(scaled_block_format.bottomMargin() - block_format.bottomMargin()) > 0.0001) {
      block_ranges.push_back(BlockFormatRange{block.position(), std::max(1, block.length()), scaled_block_format});
    }

    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }

      auto format = fragment.charFormat();
      if (scale_text_char_format(format, scale)) {
        ranges.push_back(FormatRange{fragment.position(), fragment.length(), format});
      }
    }
    // The paragraph separator too: it is the next block's char format, the only format a blank
    // paragraph has, and its size and leading set that blank line's height.
    if (const auto next = block.next(); next.isValid()) {
      auto format = next.charFormat();
      if (scale_text_char_format(format, scale)) {
        ranges.push_back(FormatRange{block.position() + block.length() - 1, 1, format});
      }
    }
  }

  for (const auto& range : block_ranges) {
    // The block's own positions only (its last is its paragraph break): one further is the next
    // block, which mergeBlockFormat would then give this block's whole format.
    QTextCursor cursor(&document);
    cursor.setPosition(range.position);
    cursor.setPosition(range.position + range.length - 1, QTextCursor::KeepAnchor);
    cursor.mergeBlockFormat(range.format);
  }

  for (const auto& range : ranges) {
    QTextCursor cursor(&document);
    cursor.setPosition(range.position);
    cursor.setPosition(range.position + range.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(range.format);
  }
}

void scale_document_font_widths(QTextDocument& document, double scale) {
  if (scale <= 0.0 || !std::isfinite(scale) || std::abs(scale - 1.0) < 0.0001) {
    return;
  }

  auto default_font = document.defaultFont();
  scale_font_width(default_font, scale);
  document.setDefaultFont(default_font);

  struct FormatRange {
    int position{0};
    int length{0};
    QTextCharFormat format;
  };
  std::vector<FormatRange> ranges;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }

      auto format = fragment.charFormat();
      auto format_font = format.font();
      const auto before_stretch = format_font.stretch();
      scale_font_width(format_font, scale);
      if (format_font.stretch() == before_stretch) {
        continue;
      }
      format.setFont(format_font);
      ranges.push_back(FormatRange{fragment.position(), fragment.length(), format});
    }
  }

  for (const auto& range : ranges) {
    QTextCursor cursor(&document);
    cursor.setPosition(range.position);
    cursor.setPosition(range.position + range.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(range.format);
  }
}

QString normalized_rich_text_html(const QTextDocument& source) {
  QTextDocument copy;
  copy.setDocumentMargin(0);
  copy.setDefaultFont(source.defaultFont());
  copy.setDefaultTextOption(source.defaultTextOption());
  copy.setHtml(source.toHtml());
  return copy.toHtml();
}

// The vertical-scale-free FontSize basis of a format, tolerating formats whose pixel size
// already folds an older vertical scale in (photoshop_char_exact_size would double-fold it).
double character_format_size_basis(const QTextCharFormat& format) {
  if (format.hasProperty(kTextExactSizeFormatProperty)) {
    const auto exact = format.property(kTextExactSizeFormatProperty).toDouble();
    if (std::isfinite(exact) && exact > 0.0) {
      return exact;
    }
  }
  double old_vertical = 1.0;
  if (format.hasProperty(kTextVerticalScaleFormatProperty)) {
    const auto value = format.property(kTextVerticalScaleFormatProperty).toDouble();
    if (std::isfinite(value) && value > 0.01 && value < 100.0) {
      old_vertical = value;
    }
  }
  const auto font = format.font();
  if (font.pixelSize() > 0) {
    return static_cast<double>(font.pixelSize()) / old_vertical;
  }
  return font.pointSizeF() > 0.0 ? font.pointSizeF() : 12.0;
}

double character_format_scale_property(const QTextCharFormat& format, int property_id) {
  if (format.hasProperty(property_id)) {
    const auto value = format.property(property_id).toDouble();
    if (std::isfinite(value) && value > 0.01 && value < 100.0) {
      return value;
    }
  }
  return 1.0;
}

// The font a format's exact size, tracking and glyph scales ask for: V is in the pixel size and the
// stretch carries the width-to-height ratio.
void apply_character_format_glyph_scale(QTextCharFormat& format) {
  const auto exact = character_format_size_basis(format);
  const auto horizontal = character_format_scale_property(format, kTextHorizontalScaleFormatProperty);
  const auto vertical = character_format_scale_property(format, kTextVerticalScaleFormatProperty);
  auto font = format.font();
  if (font.pixelSize() > 0 || font.pointSizeF() <= 0.0) {
    font.setPixelSize(std::max(1, static_cast<int>(std::lround(exact * vertical))));
  }
  const auto stretch_ratio = horizontal / vertical;
  set_stretch_for_advance_ratio(
      font, stretch_ratio,
      std::clamp(static_cast<int>(std::lround(stretch_ratio * 100.0)), 1, kLargestFontStretch));
  const auto tracking = format.hasProperty(kTextTrackingFormatProperty)
                            ? format.property(kTextTrackingFormatProperty).toDouble()
                            : 0.0;
  if (std::isfinite(tracking) && std::abs(tracking) > 0.0001) {
    font.setLetterSpacing(QFont::AbsoluteSpacing, tracking / 1000.0 * exact * horizontal);
  }
  format.setFont(font);
}

std::unique_ptr<QTextDocument> copy_text_document_formats(const QTextDocument& source) {
  auto document = std::make_unique<QTextDocument>();
  document->setDocumentMargin(0);
  document->setDefaultFont(source.defaultFont());
  document->setDefaultTextOption(source.defaultTextOption());
  document->setPlainText(text_of_document(source));

  const int plain_length = static_cast<int>(document->toPlainText().size());
  for (auto block = source.begin(); block.isValid(); block = block.next()) {
    QTextCursor block_cursor(document.get());
    const auto block_start = std::clamp(block.position(), 0, std::max(0, plain_length));
    // Up to the block's paragraph break, not past it: the next position is the next block, and
    // a merge there left it every property this block has and it lacks (the kept Photoshop
    // settings of an Every-line paragraph reached the Single-line one after it).
    const auto block_end =
        std::clamp(block.position() + std::max(1, block.length()) - 1, 0, std::max(0, plain_length));
    block_cursor.setPosition(block_start);
    block_cursor.setPosition(block_end, QTextCursor::KeepAnchor);
    block_cursor.mergeBlockFormat(block.blockFormat());

    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto start = std::clamp(fragment.position(), 0, std::max(0, plain_length));
      const auto end = std::clamp(fragment.position() + fragment.length(), 0, std::max(0, plain_length));
      if (start >= end) {
        continue;
      }
      QTextCursor cursor(document.get());
      cursor.setPosition(start);
      cursor.setPosition(end, QTextCursor::KeepAnchor);
      cursor.mergeCharFormat(fragment.charFormat());
    }
    // The paragraph separator's format is the next block's char format: a blank paragraph has no
    // fragment, so this is where its size and leading live (dropping it gave blank lines between
    // fixed-leading lines auto leading instead).
    if (const auto next = block.next(); next.isValid()) {
      const auto separator = block.position() + block.length() - 1;
      if (separator >= 0 && separator < plain_length) {
        QTextCursor cursor(document.get());
        cursor.setPosition(separator);
        cursor.setPosition(separator + 1, QTextCursor::KeepAnchor);
        cursor.mergeCharFormat(next.charFormat());
      }
    }
  }
  set_text_document_fit_lines(*document, text_document_fit_lines(source));
  return document;
}

QString rich_text_runs_from_document(const QTextDocument& document, const TextToolSettings& fallback,
                                     QColor fallback_color) {
  QStringList lines;
  lines << QStringLiteral("v1");
  bool includes_leading = false;
  bool photoshop_layout = false;
  bool includes_faux_bold = false;
  bool includes_style = false;
  bool includes_faux_italic = false;
  bool includes_rotated = false;
  bool includes_shift = false;
  bool includes_character_styles = false;
  const auto fallback_family = fallback.family.isEmpty() ? default_text_family() : fallback.family;
  const auto fallback_size = std::max(1, fallback.size);
  const auto fallback_color_name = (fallback_color.isValid() ? fallback_color : QColor(Qt::black)).name(QColor::HexRgb);

  struct SerializedRun {
    int start{0};
    int length{0};
    double size{1.0};
    bool bold{false};
    bool italic{false};
    QString color;
    QString family;
    bool auto_leading{false};
    double leading{0.0};
    double tracking{0.0};
    double horizontal_scale{1.0};
    double vertical_scale{1.0};
    bool faux_bold{false};
    bool faux_italic{false};
    bool rotated_roman{false};
    double baseline_shift{0.0};
    QString style;
    QString character_styles;
  };
  std::vector<SerializedRun> collected;

  const auto append_run = [&collected, &includes_leading, &photoshop_layout, &includes_faux_bold, &includes_style,
                           &includes_faux_italic, &includes_rotated, &includes_shift, &includes_character_styles,
                           &fallback_family, fallback_size,
                           &fallback_color_name](int start, int length, const QTextCharFormat& format) {
    if (length <= 0) {
      return;
    }
    auto format_font = format.font();
    auto family = text_display_family_from_format(format, fallback_family);
    int size = format_font.pixelSize();
    if (size <= 0) {
      size = format_font.pointSizeF() > 0.0 ? static_cast<int>(std::round(format_font.pointSizeF())) : fallback_size;
    }
    QColor color = format.foreground().color();
    if (!color.isValid()) {
      color = QColor(fallback_color_name);
    }
    SerializedRun run;
    run.start = start;
    run.length = length;
    if (format.hasProperty(kTextHorizontalScaleFormatProperty)) {
      const auto value = format.property(kTextHorizontalScaleFormatProperty).toDouble();
      if (std::isfinite(value) && value > 0.01 && value < 100.0) {
        run.horizontal_scale = value;
      }
    }
    if (format.hasProperty(kTextVerticalScaleFormatProperty)) {
      const auto value = format.property(kTextVerticalScaleFormatProperty).toDouble();
      if (std::isfinite(value) && value > 0.01 && value < 100.0) {
        run.vertical_scale = value;
      }
    }
    // The serialized size is the FontSize basis; the font's pixel size folds the vertical
    // glyph scale in, so divide it back out when no exact value survives.
    run.size = std::max(1, size) / run.vertical_scale;
    // The exact (fractional) size wins while it still agrees with the int pixel size; a UI
    // size change only touches the pixel size, which orphans the stale exact value.
    if (format.hasProperty(kTextExactSizeFormatProperty)) {
      const auto exact = format.property(kTextExactSizeFormatProperty).toDouble();
      if (std::isfinite(exact) && exact > 0.0 &&
          static_cast<int>(std::lround(exact * run.vertical_scale)) == std::max(1, size)) {
        run.size = exact;
        // Only a fractional size (or a vertical glyph scale) needs the Photoshop-layout
        // columns; every run carries an exact size now, and a whole-pixel one serializes
        // exactly as it always did.
        if (std::abs(exact - std::round(exact)) > 0.0001 || std::abs(run.vertical_scale - 1.0) > 0.0001) {
          photoshop_layout = true;
        }
      }
    }
    run.bold = format_font.weight() >= QFont::Bold;
    run.italic = format_font.italic();
    run.color = color.name(QColor::HexRgb);
    run.family = QString::fromLatin1(family.toUtf8().toPercentEncoding());
    run.auto_leading = format.hasProperty(kTextAutoLeadingFormatProperty) &&
                       format.property(kTextAutoLeadingFormatProperty).toBool();
    const auto leading = format.hasProperty(kTextLeadingFormatProperty)
                             ? format.property(kTextLeadingFormatProperty).toDouble()
                             : 0.0;
    if (!run.auto_leading && std::isfinite(leading) && leading > 0.0) {
      run.leading = leading;
      includes_leading = true;
    }
    if (format.hasProperty(kTextTrackingFormatProperty)) {
      const auto tracking = format.property(kTextTrackingFormatProperty).toDouble();
      if (std::isfinite(tracking) && std::abs(tracking) > 0.0001 && std::abs(tracking) < 10000.0) {
        run.tracking = tracking;
      }
    }
    run.faux_bold = format.hasProperty(kTextFauxBoldFormatProperty) &&
                    format.property(kTextFauxBoldFormatProperty).toBool();
    includes_faux_bold = includes_faux_bold || run.faux_bold;
    run.style = format.property(kTextStyleNameFormatProperty).toString().trimmed();
    includes_style = includes_style || !run.style.isEmpty();
    run.faux_italic = format.hasProperty(kTextFauxItalicFormatProperty) &&
                      format.property(kTextFauxItalicFormatProperty).toBool();
    includes_faux_italic = includes_faux_italic || run.faux_italic;
    run.rotated_roman = format.hasProperty(kTextRotatedRomanFormatProperty) &&
                        format.property(kTextRotatedRomanFormatProperty).toBool();
    includes_rotated = includes_rotated || run.rotated_roman;
    run.baseline_shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
    includes_shift = includes_shift || std::abs(run.baseline_shift) > 0.0001;
    const auto styles = text_character_styles_from_format(format);
    const bool has_styles = styles.any();
    run.character_styles = serialize_text_character_styles(styles);
    includes_character_styles = includes_character_styles || has_styles;
    photoshop_layout = photoshop_layout || has_styles || run.auto_leading || run.faux_bold || run.faux_italic ||
                       run.rotated_roman ||
                       !run.style.isEmpty() || std::abs(run.baseline_shift) > 0.0001 ||
                       std::abs(run.tracking) > 0.0001 ||
                       std::abs(run.horizontal_scale - 1.0) > 0.0001 ||
                       std::abs(run.vertical_scale - 1.0) > 0.0001;
    collected.push_back(std::move(run));
  };

  auto fallback_format = [&fallback_family, fallback_size, &fallback_color_name, &fallback]() {
    QTextCharFormat format;
    auto font = render_text_font_for_display_family(fallback_family, fallback_size, fallback.bold,
                                                    fallback.italic, fallback.anti_alias);
    format.setFont(font);
    set_text_display_family(format, fallback_family);
    format.setForeground(QBrush(QColor(fallback_color_name)));
    return format;
  }();

  bool found_run = false;
  QTextCharFormat last_format = fallback_format;
  const int plain_length = static_cast<int>(document.toPlainText().size());
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    bool block_has_fragment = false;
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      block_has_fragment = true;
      found_run = true;
      last_format = fragment.charFormat();
      append_run(fragment.position(), fragment.length(), fragment.charFormat());
    }
    if (const auto next = block.next(); next.isValid()) {
      const auto separator_position = block.position() + block.length() - 1;
      if (separator_position >= 0 && separator_position < plain_length) {
        // A blank paragraph's run is its own separator, whose format Qt reports as the NEXT
        // block's char format (block.charFormat() is the separator before it, one line up).
        const auto separator_format = block_has_fragment ? last_format
                                                         : (next.charFormat().isValid() ? next.charFormat()
                                                                                        : last_format);
        found_run = true;
        append_run(separator_position, 1, separator_format);
        last_format = separator_format;
      }
    }
  }

  if (!found_run) {
    append_run(0, document.toPlainText().size(), fallback_format);
  }
  if (includes_character_styles) {
    lines[0] = QStringLiteral("v9");
  } else if (includes_shift) {
    lines[0] = QStringLiteral("v8");
  } else if (includes_rotated) {
    lines[0] = QStringLiteral("v7");
  } else if (includes_faux_italic) {
    lines[0] = QStringLiteral("v6");
  } else if (includes_style) {
    lines[0] = QStringLiteral("v5");
  } else if (includes_faux_bold) {
    lines[0] = QStringLiteral("v4");
  } else if (photoshop_layout) {
    lines[0] = QStringLiteral("v3");
  } else if (includes_leading) {
    lines[0] = QStringLiteral("v2");
  }
  for (const auto& run : collected) {
    auto line = QStringLiteral("%1\t%2\t%3\t%4\t%5\t%6\t%7")
                    .arg(run.start)
                    .arg(run.length)
                    .arg(photoshop_layout ? QString::number(run.size, 'g', 17)
                                          : QString::number(static_cast<int>(std::lround(run.size))))
                    .arg(run.bold ? 1 : 0)
                    .arg(run.italic ? 1 : 0)
                    .arg(run.color)
                    .arg(run.family);
    if (photoshop_layout) {
      // v3 leading column: fixed value or the literal "auto" (paragraph fraction x size).
      line += QStringLiteral("\t%1").arg(
          run.auto_leading || run.leading <= 0.0 ? QStringLiteral("auto")
                                                 : QString::number(run.leading, 'g', 17));
      line += QStringLiteral("\t%1").arg(QString::number(run.tracking, 'g', 17));
      line += QStringLiteral("\t%1").arg(QString::number(run.horizontal_scale, 'g', 17));
      line += QStringLiteral("\t%1").arg(QString::number(run.vertical_scale, 'g', 17));
      // Column 11 is faux bold and column 12 the style name; the style column needs the faux
      // one in front of it, so a styled run emits both.
      const bool through_shift = includes_shift || includes_character_styles;
      if (includes_faux_bold || includes_style || includes_faux_italic || includes_rotated || through_shift) {
        line += QStringLiteral("\t%1").arg(run.faux_bold ? 1 : 0);
      }
      if (includes_style || includes_faux_italic || includes_rotated || through_shift) {
        line += QStringLiteral("\t%1").arg(QString::fromLatin1(run.style.toUtf8().toPercentEncoding()));
      }
      if (includes_faux_italic || includes_rotated || through_shift) {
        line += QStringLiteral("\t%1").arg(run.faux_italic ? 1 : 0);
      }
      if (includes_rotated || through_shift) {
        line += QStringLiteral("\t%1").arg(run.rotated_roman ? 2 : 0);
      }
      if (through_shift) {
        line += QStringLiteral("\t%1").arg(QString::number(run.baseline_shift, 'g', 17));
      }
      if (includes_character_styles) {
        line += QStringLiteral("\t%1").arg(run.character_styles);
      }
    } else if (includes_leading) {
      line += QStringLiteral("\t%1").arg(QString::number(run.leading, 'g', 17));
    }
    lines << line;
  }
  return lines.join(QLatin1Char('\n'));
}

QString paragraph_runs_from_document(const QTextDocument& document) {
  struct ParagraphRunLine {
    int start{0};
    int length{0};
    QString alignment;
    double first_line_indent{0.0};
    double start_indent{0.0};
    double end_indent{0.0};
    double space_before{0.0};
    double space_after{0.0};
    double auto_lead_fraction{1.2};
    QString direction;  // "ltr" / "rtl", empty for auto
    int composer{1};    // Photoshop's paragraph composer; 1 World-Ready (the default)
    QString settings;   // the kept Photoshop settings (column 11 tokens), empty for none
  };
  const auto normalized_metric = [](double value) {
    return std::isfinite(value) && std::abs(value) >= 0.0001 ? value : 0.0;
  };
  const auto metric_text = [](double value) {
    value = std::isfinite(value) && std::abs(value) >= 0.0001 ? value : 0.0;
    return QString::number(value, 'g', 17);
  };

  std::vector<ParagraphRunLine> run_lines;
  bool include_layout = false;
  bool include_fraction = false;
  bool include_direction = false;
  bool include_composer = false;
  bool include_settings = false;
  const int plain_length = static_cast<int>(document.toPlainText().size());
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto start = std::clamp(block.position(), 0, std::max(0, plain_length));
    const auto length = std::max(0, std::min(block.length(), std::max(0, plain_length - start)));
    const auto format = block.blockFormat();
    ParagraphRunLine run;
    run.start = start;
    run.length = length;
    run.alignment = paragraph_alignment_name(format);
    run.first_line_indent = normalized_metric(format.textIndent());
    run.start_indent = normalized_metric(format.leftMargin());
    run.end_indent = normalized_metric(format.rightMargin());
    run.space_before = normalized_metric(format.topMargin());
    run.space_after = normalized_metric(format.bottomMargin());
    if (format.hasProperty(kTextBlockAutoLeadFractionProperty)) {
      const auto fraction = format.property(kTextBlockAutoLeadFractionProperty).toDouble();
      if (std::isfinite(fraction) && fraction > 0.01 && fraction < 10.0) {
        run.auto_lead_fraction = fraction;
        include_fraction = include_fraction || std::abs(fraction - 1.2) > 0.0001;
      }
    }
    include_layout = include_layout || run.first_line_indent != 0.0 || run.start_indent != 0.0 ||
                     run.end_indent != 0.0 || run.space_before != 0.0 || run.space_after != 0.0;
    // An explicit paragraph direction is a v4 column; auto (the bidi default) leaves the
    // paragraph on the older formats so ordinary text stays byte-identical.
    if (format.layoutDirection() == Qt::LeftToRight) {
      run.direction = QStringLiteral("ltr");
    } else if (format.layoutDirection() == Qt::RightToLeft) {
      run.direction = QStringLiteral("rtl");
    }
    include_direction = include_direction || !run.direction.isEmpty();
    if (format.hasProperty(kTextBlockComposerProperty)) {
      run.composer = std::clamp(format.intProperty(kTextBlockComposerProperty), 0, 2);
    }
    include_composer = include_composer || run.composer != 1;
    run.settings = format.property(kTextBlockPhotoshopSettingsProperty).toString().trimmed();
    if (run.settings == QStringLiteral("-")) {
      run.settings.clear();
    }
    include_settings = include_settings || !run.settings.isEmpty();
    run_lines.push_back(std::move(run));
  }
  include_composer = include_composer || include_settings;
  include_direction = include_direction || include_composer;
  include_fraction = include_fraction || include_direction;
  include_layout = include_layout || include_fraction;

  QStringList lines;
  lines << (include_settings
                ? QStringLiteral("v6")
                : (include_composer
                       ? QStringLiteral("v5")
                       : (include_direction
                              ? QStringLiteral("v4")
                              : (include_fraction ? QStringLiteral("v3")
                                                  : (include_layout ? QStringLiteral("v2") : QStringLiteral("v1"))))));
  for (const auto& run : run_lines) {
    auto line = QStringLiteral("%1\t%2\t%3").arg(run.start).arg(run.length).arg(run.alignment);
    if (include_layout) {
      line += QStringLiteral("\t%1\t%2\t%3\t%4\t%5")
                  .arg(metric_text(run.first_line_indent))
                  .arg(metric_text(run.start_indent))
                  .arg(metric_text(run.end_indent))
                  .arg(metric_text(run.space_before))
                  .arg(metric_text(run.space_after));
    }
    if (include_fraction) {
      line += QStringLiteral("\t%1").arg(QString::number(run.auto_lead_fraction, 'g', 17));
    }
    if (include_direction) {
      line += QStringLiteral("\t%1").arg(run.direction.isEmpty() ? QStringLiteral("auto") : run.direction);
    }
    if (include_composer) {
      line += QStringLiteral("\t%1").arg(run.composer);
    }
    if (include_settings) {
      line += QLatin1Char('\t') + (run.settings.isEmpty() ? QStringLiteral("-") : run.settings);
    }
    lines << line;
  }
  return lines.join(QLatin1Char('\n'));
}

void apply_paragraph_runs_to_document(QTextDocument& document, const QString& paragraph_runs, double scale) {
  const auto lines = paragraph_runs.split(QLatin1Char('\n'));
  const int plain_length = static_cast<int>(document.toPlainText().size());
  const auto metric_value = [scale](const QString& field) {
    bool ok = false;
    const auto value = field.toDouble(&ok);
    if (!ok || !std::isfinite(value)) {
      return 0.0;
    }
    return value * std::max(0.0, scale);
  };
  for (const auto& raw_line : lines) {
    const auto line = raw_line.trimmed();
    if (line.isEmpty() || is_text_runs_version_line(line)) {
      continue;
    }
    const auto fields = line.split(QLatin1Char('\t'));
    if (fields.size() < 3) {
      continue;
    }
    bool start_ok = false;
    bool length_ok = false;
    const auto start = std::clamp(fields[0].toInt(&start_ok), 0, std::max(0, plain_length));
    const auto length = std::max(0, fields[1].toInt(&length_ok));
    if (!start_ok || !length_ok || start > plain_length) {
      continue;
    }
    QTextCursor cursor(&document);
    cursor.setPosition(start);
    // Up to the run's last character, not one past it: a run ends with its paragraph break, the
    // position after that is the next paragraph's first, and mergeBlockFormat reaches every
    // block the selection touches. The next paragraph then kept whatever this run set and its
    // own run leaves unset (the kept Photoshop settings, a composer, an explicit direction).
    cursor.setPosition(std::min(plain_length, start + std::max(1, length) - 1), QTextCursor::KeepAnchor);
    QTextBlockFormat format;
    format.setAlignment(Qt::AlignLeft);
    set_paragraph_alignment(format, fields[2]);
    if (fields.size() >= 10) {
      if (fields[9] == QStringLiteral("rtl")) {
        format.setLayoutDirection(Qt::RightToLeft);
      } else if (fields[9] == QStringLiteral("ltr")) {
        format.setLayoutDirection(Qt::LeftToRight);
      }
    }
    if (fields.size() >= 8) {
      format.setTextIndent(metric_value(fields[3]));
      format.setLeftMargin(metric_value(fields[4]));
      format.setRightMargin(metric_value(fields[5]));
      format.setTopMargin(metric_value(fields[6]));
      format.setBottomMargin(metric_value(fields[7]));
    }
    if (fields.size() >= 9) {
      bool fraction_ok = false;
      const auto fraction = fields[8].toDouble(&fraction_ok);
      if (fraction_ok && std::isfinite(fraction) && fraction > 0.01 && fraction < 10.0) {
        // Unscaled: the auto-leading fraction multiplies each run's own size at layout time.
        format.setProperty(kTextBlockAutoLeadFractionProperty, fraction);
      }
    }
    if (fields.size() >= 11) {
      bool composer_ok = false;
      const auto composer = fields[10].toInt(&composer_ok);
      if (composer_ok && composer != 1) {
        format.setProperty(kTextBlockComposerProperty, std::clamp(composer, 0, 2));
      }
    }
    if (fields.size() >= 12) {
      // Normalized through the core parser, so only known tokens with valid values are kept.
      psd::PsdTextParagraphRun settings;
      psd::parse_paragraph_run_settings(fields[11].trimmed().toStdString(), settings);
      const auto tokens = psd::serialize_paragraph_run_settings(settings);
      if (tokens != "-") {
        format.setProperty(kTextBlockPhotoshopSettingsProperty, QString::fromStdString(tokens));
      }
    }
    cursor.mergeBlockFormat(format);
  }
}

void apply_patchy_text_runs_to_document(QTextDocument& document, const QString& runs_text, const QFont& fallback_font,
                                        QColor fallback_color, double scale, int anti_alias) {
  const auto lines = runs_text.split(QLatin1Char('\n'));
  const int plain_length = static_cast<int>(document.toPlainText().size());
  bool applied_run = false;
  for (const auto& raw_line : lines) {
    const auto line = raw_line.trimmed();
    if (line.isEmpty() || is_text_runs_version_line(line)) {
      continue;
    }
    const auto fields = line.split(QLatin1Char('\t'));
    if (fields.size() < 7) {
      continue;
    }
    bool start_ok = false;
    bool length_ok = false;
    bool size_ok = false;
    const auto start = std::clamp(fields[0].toInt(&start_ok), 0, std::max(0, plain_length));
    const auto length = std::max(0, fields[1].toInt(&length_ok));
    const auto exact_document_size = std::max(1.0, fields[2].toDouble(&size_ok));
    if (!start_ok || !length_ok || !size_ok || length <= 0 || start >= plain_length) {
      continue;
    }

    // Character-panel glyph scales (v3 fields 10/11): glyph height x vertical, width x
    // horizontal. Read before the font so the pixel size can fold the vertical scale in.
    double horizontal_glyph_scale = 1.0;
    double vertical_glyph_scale = 1.0;
    if (fields.size() >= 10) {
      bool scale_ok = false;
      const auto value = fields[9].toDouble(&scale_ok);
      if (scale_ok && std::isfinite(value) && value > 0.01 && value < 100.0) {
        horizontal_glyph_scale = value;
      }
    }
    if (fields.size() >= 11) {
      bool scale_ok = false;
      const auto value = fields[10].toDouble(&scale_ok);
      if (scale_ok && std::isfinite(value) && value > 0.01 && value < 100.0) {
        vertical_glyph_scale = value;
      }
    }

    auto family = QString::fromUtf8(QByteArray::fromPercentEncoding(fields[6].toLatin1()));
    if (family.trimmed().isEmpty()) {
      family = display_text_family_from_font(fallback_font);
    } else {
      family = canonical_text_display_family(family);
    }
    const auto style_name =
        fields.size() >= 13 ? QString::fromUtf8(QByteArray::fromPercentEncoding(fields[12].toLatin1())) : QString();
    auto font = render_text_font_for_display_family(
        family, std::max(1, static_cast<int>(std::round(exact_document_size * vertical_glyph_scale * scale))),
        fields[3].toInt() != 0, fields[4].toInt() != 0, anti_alias, style_name);
    // Photoshop scales glyph width by H and height by V; Qt's pixel size scales both, so the
    // stretch carries the width-to-height ratio.
    if (std::abs(horizontal_glyph_scale - vertical_glyph_scale) > 0.0001) {
      const auto ratio = horizontal_glyph_scale / vertical_glyph_scale;
      set_stretch_for_advance_ratio(
          font, ratio, std::clamp(static_cast<int>(std::lround(ratio * 100.0)), 1, kLargestFontStretch));
    }

    QColor color(fields[5]);
    if (!color.isValid()) {
      color = fallback_color.isValid() ? fallback_color : QColor(Qt::black);
    }

    QTextCharFormat format;
    format.setFont(font);
    set_text_display_family(format, family);
    if (!style_name.trimmed().isEmpty()) {
      format.setProperty(kTextStyleNameFormatProperty, style_name.trimmed());
    }
    format.setForeground(QBrush(color));
    // The exact size excludes the vertical glyph scale: it is the leading/tracking basis
    // (FontSize), while the font's pixel size above folds V in. Every run carries it, integral
    // sizes included: the editor's font is whole editor pixels (document px x zoom), and a
    // commit that had only that to go on recovered the document size as round(px / zoom),
    // which at a 15% zoom turned an untouched 60 px layer into 58 px (the "text shrinks when I
    // click into it" report). The commit re-derives the pixel size from this value instead.
    const auto scaled_exact_size = exact_document_size * std::max(0.0, scale);
    format.setProperty(kTextExactSizeFormatProperty, scaled_exact_size);
    if (std::abs(horizontal_glyph_scale - 1.0) > 0.0001) {
      format.setProperty(kTextHorizontalScaleFormatProperty, horizontal_glyph_scale);
    }
    if (std::abs(vertical_glyph_scale - 1.0) > 0.0001) {
      format.setProperty(kTextVerticalScaleFormatProperty, vertical_glyph_scale);
    }
    if (fields.size() >= 8) {
      if (fields[7] == QStringLiteral("auto")) {
        format.setProperty(kTextAutoLeadingFormatProperty, true);
      } else {
        bool leading_ok = false;
        const auto leading = fields[7].toDouble(&leading_ok);
        if (leading_ok && std::isfinite(leading) && leading > 0.0) {
          format.setProperty(kTextLeadingFormatProperty, leading * std::max(0.0, scale));
        }
      }
    }
    if (fields.size() >= 9) {
      bool tracking_ok = false;
      const auto tracking = fields[8].toDouble(&tracking_ok);
      if (tracking_ok && std::isfinite(tracking) && std::abs(tracking) > 0.0001 && std::abs(tracking) < 10000.0) {
        // Photoshop tracking: 1/1000 em per inter-glyph gap, applied as absolute letter
        // spacing; the horizontal glyph scale multiplies the whole advance, tracking included.
        format.setProperty(kTextTrackingFormatProperty, tracking);
        format.setFontLetterSpacingType(QFont::AbsoluteSpacing);
        format.setFontLetterSpacing(tracking / 1000.0 * scaled_exact_size * horizontal_glyph_scale);
      }
    }
    // v4 faux bold: a flag only. The stroke and the advance it adds are applied by
    // apply_faux_bold_to_document at render time, so they track later colour/size edits.
    if (fields.size() >= 12 && fields[11].toInt() != 0) {
      format.setProperty(kTextFauxBoldFormatProperty, true);
    }
    if (fields.size() >= 14 && fields[13].toInt() != 0) {
      format.setProperty(kTextFauxItalicFormatProperty, true);
    }
    if (fields.size() >= 15 && fields[14].toInt() == 2) {
      format.setProperty(kTextRotatedRomanFormatProperty, true);
    }
    if (fields.size() >= 16) {
      const auto shift = fields[15].toDouble();
      if (std::isfinite(shift) && std::abs(shift) < 100000.0) {
        const auto scaled_shift = shift * std::max(0.0, scale);
        format.setProperty(kTextBaselineShiftFormatProperty, scaled_shift);
        // Qt reads the offset as a percentage of the font's height (ascent + descent), so a
        // percentage of its size would draw the letters about a fifth too far off the line.
        const auto height = QFontMetricsF(font).height();
        format.setBaselineOffset(100.0 * scaled_shift / (height > 0.0 ? height : std::max(1, font.pixelSize())));
      }
    }
    if (fields.size() >= 17) {
      set_text_character_styles_on_format(format, parse_text_character_styles(fields[16]));
    }
    QTextCursor cursor(&document);
    cursor.setPosition(start);
    cursor.setPosition(std::min(plain_length, start + length), QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(format);
    applied_run = true;
  }

  if (!applied_run && plain_length > 0) {
    auto font = fallback_font;
    scale_font_size(font, scale);
    configure_text_font_smoothing(font, anti_alias);
    QTextCharFormat format;
    format.setFont(font);
    set_text_display_family(format, display_text_family_from_font(font));
    format.setForeground(QBrush(fallback_color.isValid() ? fallback_color : QColor(Qt::black)));
    QTextCursor cursor(&document);
    cursor.select(QTextCursor::Document);
    cursor.mergeCharFormat(format);
  }
}

QString document_html_from_text_runs(const QString& text, const QString& rich_text_runs,
                                     const TextToolSettings& fallback, QColor fallback_color) {
  const auto fallback_family = fallback.family.isEmpty() ? default_text_family() : fallback.family;
  auto fallback_font = render_text_font_for_display_family(fallback_family, std::max(1, fallback.size),
                                                          fallback.bold, fallback.italic, fallback.anti_alias);

  QTextDocument document;
  document.setDocumentMargin(0);
  document.setDefaultFont(fallback_font);
  document.setPlainText(text);
  apply_patchy_text_runs_to_document(document, rich_text_runs, fallback_font, fallback_color, 1.0,
                                     fallback.anti_alias);
  apply_text_smoothing_to_document(document, fallback.anti_alias);
  return normalized_rich_text_html(document);
}

void apply_plain_text_format(QTextDocument& document, const QFont& font, QColor color) {
  QTextCursor cursor(&document);
  cursor.select(QTextCursor::Document);
  QTextCharFormat format;
  format.setFont(font);
  set_text_display_family(format, display_text_family_from_font(font));
  format.setForeground(QBrush(color));
  cursor.mergeCharFormat(format);
}

// Re-resolve character formats whose primary family is not an available family but matches a
// family + style pair (see available_text_family_style_match).  HTML round-trips drop the style
// name, so documents built from settings.html would otherwise fall back to a regular-weight face
// on platforms whose font database splits GDI-style names.
void resolve_document_font_styles(QTextDocument& document) {
  struct StylePatch {
    int position{0};
    int length{0};
    QFont font;
  };
  std::vector<StylePatch> patches;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto format = fragment.charFormat();
      const auto families = format.font().families();
      if (families.isEmpty()) {
        continue;
      }
      const auto& primary = families.front();
      if (available_text_family_match(primary).has_value()) {
        continue;
      }
      const auto match = available_text_family_style_match(primary);
      if (!match.has_value()) {
        continue;
      }
      auto font = format.font();
      font.setFamilies(QStringList{match->family});
      font.setStyleName(match->style);
      patches.push_back(StylePatch{fragment.position(), fragment.length(), std::move(font)});
    }
  }
  for (const auto& patch : patches) {
    QTextCharFormat format;
    format.setFont(patch.font);
    QTextCursor cursor(&document);
    cursor.setPosition(patch.position);
    cursor.setPosition(patch.position + patch.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(format);
  }
}

// Move every run whose family cannot draw its own characters onto the face that is actually
// drawing it (see substituted_text_family), so the runs the commit serializes name the font the
// user is looking at. Paragraph separators hold no fragment (each is the next block's char format)
// and blank paragraphs exist only as their block char format: rich_text_runs_from_document still
// emits runs from them, so a missed one leaves the whole layer flagged. Patch-then-apply like resolve_document_font_styles -- mutating
// while iterating invalidates the fragment iterators.
bool substitute_missing_document_font_families(QTextDocument& document, const TextFontReplacements* replacements) {
  struct FamilyPatch {
    int position{0};
    int length{0};
    bool block_format{false};
    QString family;
    std::optional<TextCharacterStyles> styles;  // where a glyph picked in the missing font goes
  };
  std::vector<FamilyPatch> patches;
  // One substitute per requested family, so a layer never splits one missing font across two faces.
  QHash<QString, QString> substitutes;
  const auto substitute_for = [&substitutes, replacements](const QString& family, const QString& demanded) {
    QStringList missing;
    append_missing_text_family(missing, family, demanded);
    if (missing.isEmpty()) {
      return QString();
    }
    const auto key = text_font_replacement_key(family);
    if (replacements != nullptr) {
      const auto chosen = replacements->value(key);
      return chosen.compare(family.trimmed(), Qt::CaseInsensitive) == 0 ? QString() : chosen;
    }
    auto found = substitutes.constFind(key);
    if (found == substitutes.constEnd()) {
      found = substitutes.insert(key, substituted_text_family(family, demanded));
    }
    return found->compare(family.trimmed(), Qt::CaseInsensitive) == 0 ? QString() : *found;
  };
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    bool block_has_fragment = false;
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      block_has_fragment = true;
      const auto family = text_display_family_from_format(fragment.charFormat(), QString());
      const auto substitute = substitute_for(family, fragment.text());
      if (!substitute.isEmpty()) {
        FamilyPatch patch{fragment.position(), fragment.length(), false, substitute, std::nullopt};
        if (auto format = fragment.charFormat(); clear_text_picked_glyph(format)) {
          patch.styles = text_character_styles_from_format(format);
        }
        patches.push_back(std::move(patch));
      }
    }
    // The paragraph separator (the next block's char format) is serialized as a run too.
    if (const auto next = block.next(); next.isValid()) {
      const auto family = text_display_family_from_format(next.charFormat(), QString());
      if (const auto substitute = substitute_for(family, QString()); !substitute.isEmpty()) {
        patches.push_back(FamilyPatch{block.position() + block.length() - 1, 1, false, substitute, std::nullopt});
      }
    }
    if (block_has_fragment) {
      continue;
    }
    const auto family = text_display_family_from_format(block.charFormat(), QString());
    if (const auto substitute = substitute_for(family, QString()); !substitute.isEmpty()) {
      patches.push_back(FamilyPatch{block.position(), 0, true, substitute, std::nullopt});
    }
  }
  for (const auto& patch : patches) {
    QTextCharFormat format;
    format.setFontFamilies(render_text_families_for_display_family(patch.family));
    set_text_display_family(format, patch.family);
    if (patch.styles.has_value()) {
      set_text_character_styles_on_format(format, *patch.styles);
    }
    QTextCursor cursor(&document);
    cursor.setPosition(patch.position);
    if (patch.block_format) {
      cursor.mergeBlockCharFormat(format);
      continue;
    }
    cursor.setPosition(patch.position + patch.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(format);
  }
  return !patches.empty();
}

void apply_faux_bold_to_document(QTextDocument& document, double magnification) {
  struct FauxBoldRange {
    int start{0};
    int length{0};
    QTextCharFormat format;
  };
  // Collect first: merging a format re-splits the block's fragments, which invalidates the
  // iterator mid-walk.
  std::vector<FauxBoldRange> ranges;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto format = fragment.charFormat();
      if (!format.hasProperty(kTextFauxBoldFormatProperty) ||
          !format.property(kTextFauxBoldFormatProperty).toBool()) {
        continue;
      }
      auto font = format.font();
      const auto pixel_size = font.pixelSize() > 0 ? static_cast<double>(font.pixelSize())
                                                   : std::max(1.0, font.pointSizeF());
      const auto advance = kFauxBoldAdvanceEmFraction * pixel_size;
      const auto stroke = std::min(advance, kFauxBoldMaxStrokePixels * magnification);
      if (!(stroke > 0.0)) {
        continue;
      }
      auto color = format.foreground().color();
      if (!color.isValid()) {
        color = QColor(Qt::black);
      }
      QPen pen(color, stroke);
      pen.setJoinStyle(Qt::RoundJoin);
      pen.setCapStyle(Qt::RoundCap);
      // Photoshop's synthetic bold pushes the glyph out on BOTH sides and pays for it in the
      // advance, so tracked text keeps its gaps instead of colliding. Past the stroke cap the
      // advance still grows with the em: a 62.5px line gains 1.69px per glyph, its ink 1px.
      const auto spacing =
          font.letterSpacingType() == QFont::AbsoluteSpacing ? font.letterSpacing() : 0.0;
      font.setLetterSpacing(QFont::AbsoluteSpacing, spacing + advance);
      QTextCharFormat overlay;
      overlay.setFont(font);
      overlay.setTextOutline(pen);
      ranges.push_back(FauxBoldRange{fragment.position(), fragment.length(), std::move(overlay)});
    }
  }
  for (const auto& range : ranges) {
    QTextCursor cursor(&document);
    cursor.setPosition(range.start);
    cursor.setPosition(range.start + range.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(range.format);
  }
}

namespace {

constexpr QFont::Tag kSmallCapsFeature("smcp");
constexpr QFont::Tag kOrdinalsFeature("ordn");
constexpr QFont::Tag kFractionsFeature("frac");
constexpr QFont::Tag kLigaturesFeature("liga");
constexpr QFont::Tag kContextualAlternatesFeature("calt");
constexpr QFont::Tag kDiscretionaryLigaturesFeature("dlig");
constexpr QFont::Tag kSwashFeature("swsh");
constexpr QFont::Tag kStylisticAlternatesFeature("salt");
constexpr QFont::Tag kTitlingAlternatesFeature("titl");

// kTextRenderFeaturesFormatProperty entries: "tag" turns a feature on, "-tag" off, "tag=3" takes its third
// choice.
QString render_feature_name(QFont::Tag tag, quint32 value) {
  const auto name = QString::fromLatin1(tag.toString());
  return value == 0 ? QLatin1Char('-') + name : value == 1 ? name : name + QLatin1Char('=') + QString::number(value);
}

void apply_render_feature_names(QFont& font, const QStringList& names) {
  for (const auto& name : names) {
    const bool off = name.startsWith(QLatin1Char('-'));
    const auto letters = QStringView(name).mid(off ? 1 : 0);
    const auto value = letters.size() > 5 && letters[4] == QLatin1Char('=') ? letters.mid(5).toUInt() : 1U;
    if (const auto tag = QFont::Tag::fromString(letters.left(4)); tag.has_value()) {
      font.setFeature(*tag, off ? 0U : value);
    }
  }
}

struct ShapedText {
  QList<quint32> glyphs;
  double advance{0.0};
};

// One line of `text` shaped the way the render document lays it out (design metrics, no wrap).
ShapedText shape_text_line(const QString& text, const QFont& font) {
  ShapedText shaped;
  QTextLayout layout(text, font);
  QTextOption option;
  option.setWrapMode(QTextOption::NoWrap);
  option.setUseDesignMetrics(true);
  layout.setTextOption(option);
  layout.beginLayout();
  auto line = layout.createLine();
  layout.endLayout();
  if (!line.isValid()) {
    return shaped;
  }
  shaped.advance = line.horizontalAdvance();
  for (const auto& run : line.glyphRuns()) {
    shaped.glyphs += run.glyphIndexes();
  }
  return shaped;
}

std::uint32_t raw_font_glyph_count(const QRawFont& font) {
  const auto table = font.fontTable("maxp");
  return font_glyph_count({reinterpret_cast<const std::uint8_t*>(table.constData()), static_cast<std::size_t>(table.size())});
}

double absolute_letter_spacing(const QFont& font) {
  return font.letterSpacingType() == QFont::AbsoluteSpacing ? font.letterSpacing() : 0.0;
}

}  // namespace

QList<quint32> shaped_text_glyphs(const QString& text, const QFont& font) {
  auto shaping_font = font;
  if (!shaping_font.isFeatureSet(kContextualAlternatesFeature)) {
    shaping_font.setFeature(kContextualAlternatesFeature, 0);  // as the render document shapes
  }
  return shape_text_line(text, shaping_font).glyphs;
}

QFont::Tag stylistic_set_feature(int index) {
  const int number = std::clamp(index, 0, 19) + 1;
  const char name[4] = {'s', 's', static_cast<char>('0' + number / 10), static_cast<char>('0' + number % 10)};
  return *QFont::Tag::fromString(QLatin1StringView(name, 4));
}

std::optional<QRawFont> text_own_raw_font(const QFont& font) {
  const auto families = font.families();
  // Asked for a writing system the face has: for any other Qt answers with a stand-in.
  const auto systems = QFontDatabase::writingSystems(families.isEmpty() ? font.family() : families.front());
  if (systems.isEmpty()) {
    return std::nullopt;
  }
  auto raw = QRawFont::fromFont(font, systems.front());
  return raw.isValid() ? std::optional<QRawFont>(std::move(raw)) : std::nullopt;
}

QFont text_render_featured_font(const QTextCharFormat& format) {
  auto font = format.font();
  font.setLetterSpacing(QFont::AbsoluteSpacing,
                        format.property(kTextRenderBaseLetterSpacingFormatProperty).toDouble());
  apply_render_feature_names(font, format.property(kTextRenderFeaturesFormatProperty).toStringList());
  if (const auto families = format.property(kTextRenderLanguageFamiliesFormatProperty).toStringList();
      !families.isEmpty()) {
    font.setFamilies(families);
  }
  return font;
}

namespace {

// The horizontal scale stretches a letter of vertical text across its column and the vertical one along
// it (Photoshop 2027 captures, docs/text-render-calibration-vertical-rtl.md). A letter lying on its side
// has its height across the column, so its font takes the horizontal scale as its size, and
// draw_vertical_text_plan scales it along the column: a font stretch takes whole percents and is not
// exact (a word in Arial made 150% across came out 8% too long). The format keeps the Character panel's
// values.
void turn_scales_of_letters_on_their_side(QTextDocument& document) {
  struct Range {
    int start{0};
    int end{0};
    QFont font;
  };
  std::vector<Range> ranges;  // collected first: merging splits the fragments
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto format = fragment.charFormat();
      if (!format.property(kTextRotatedRomanFormatProperty).toBool()) {
        continue;
      }
      const auto scale_of = [&format](int property) {
        const auto value = format.property(property).toDouble();
        return std::isfinite(value) && value > 0.01 && value < 100.0 ? value : 1.0;
      };
      const auto horizontal = scale_of(kTextHorizontalScaleFormatProperty);
      const auto vertical = scale_of(kTextVerticalScaleFormatProperty);
      if (std::abs(horizontal - vertical) <= 0.0001) {
        continue;
      }
      auto font = format.font();
      font.setPixelSize(
          std::max(1, static_cast<int>(std::lround(photoshop_char_exact_size(format) * horizontal))));
      font.setStretch(QFont::AnyStretch);
      const auto text = fragment.text();
      QTextBoundaryFinder clusters(QTextBoundaryFinder::Grapheme, text);
      for (int start = 0; start < text.size();) {
        const auto next = static_cast<int>(clusters.toNextBoundary());
        const auto end = next > start ? next : static_cast<int>(text.size());
        if (!vertical_cluster_stands(text, start, end)) {
          const auto from = fragment.position() + start;
          if (!ranges.empty() && ranges.back().end == from && ranges.back().font == font) {
            ranges.back().end = fragment.position() + end;
          } else {
            ranges.push_back(Range{from, fragment.position() + end, font});
          }
        }
        start = end;
      }
    }
  }
  QTextCursor cursor(&document);
  for (const auto& range : ranges) {
    cursor.setPosition(range.start);
    cursor.setPosition(range.end, QTextCursor::KeepAnchor);
    QTextCharFormat overlay;
    overlay.setFont(range.font);
    overlay.setProperty(kTextScaledWhenDrawnFormatProperty, true);
    cursor.mergeCharFormat(overlay);
  }
}

}  // namespace

namespace {

double font_pair_kerning(QFont font, int caps, const QString& letter, const QString& next) {
  font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
  font.setWordSpacing(0.0);
  font.setKerning(true);
  font.setFeature(kContextualAlternatesFeature, 0);  // as the render document shapes
  if (caps == 2) {
    font.setCapitalization(QFont::AllUppercase);
  }
  const auto first = shape_text_line(letter, font);
  const auto second = shape_text_line(next, font);
  const auto pair = shape_text_line(letter + next, font);
  // A ligature or joined forms: no gap between two letters.
  if (pair.glyphs != first.glyphs + second.glyphs) {
    return 0.0;
  }
  const auto kerning = pair.advance - first.advance - second.advance;
  return std::isfinite(kerning) && std::abs(kerning) > 1.0 / 128.0 ? kerning : 0.0;
}

}  // namespace

double text_pair_kerning(const QTextCharFormat& format, const QString& letter, const QString& next) {
  return font_pair_kerning(format.font(), format_choice(format, kTextFontCapsFormatProperty), letter, next);
}

double text_gap_kerning_number(const QTextCharFormat& format, const QString& letter,
                               const QTextCharFormat& next_format, const QString& next, bool vertical) {
  const auto styles = text_character_styles_from_format(format);
  if (styles.kerning_mode == psd::kTextKerningManual) {
    return std::isfinite(styles.kerning) ? styles.kerning : 0.0;
  }
  const bool on_its_side = format.property(kTextRotatedRomanFormatProperty).toBool() &&
                           !vertical_cluster_stands(letter, 0, static_cast<int>(letter.size()));
  if (!text_formats_share_font(format, next_format) || (vertical && !on_its_side)) {
    return 0.0;
  }
  // Measured at 1000 px and without the scales: the letters' own size is a whole number of editor pixels,
  // which would make the number depend on the zoom.
  auto font = format.font();
  font.setPixelSize(1000);
  for (const auto property : {kTextHorizontalScaleFormatProperty, kTextVerticalScaleFormatProperty}) {
    if (const auto scale = format.property(property).toDouble(); scale != 0.0 && scale != 1.0) {
      font.setStretch(QFont::AnyStretch);
    }
  }
  return std::round(font_pair_kerning(font, styles.caps, letter, next));
}

std::optional<TextLetterGap> text_letter_gap(const QTextDocument& document, int position, bool vertical) {
  const auto block = document.findBlock(position);
  if (!block.isValid()) {
    return std::nullopt;
  }
  const auto text = block.text();
  const auto place = position - block.position();
  const auto at_edge = [&text](int index) {
    return index < 0 || index >= text.size() || text.at(index) == QChar::LineSeparator;
  };
  if (at_edge(place - 1) || at_edge(place)) {
    return std::nullopt;
  }
  QTextBoundaryFinder letters(QTextBoundaryFinder::Grapheme, text);
  letters.setPosition(place);
  const auto next_end = static_cast<int>(letters.toNextBoundary());
  letters.setPosition(place);
  const auto start = static_cast<int>(letters.toPreviousBoundary());
  if (start < 0 || next_end <= place) {
    return std::nullopt;
  }
  const auto format_at = [&](int end) {  // of the letter that ends there
    QTextCursor cursor(block);
    cursor.setPosition(block.position() + end);
    return cursor.charFormat();
  };
  const auto next_format = format_at(next_end);
  TextLetterGap gap;
  gap.letter_start = block.position() + start;
  gap.letter_end = position;
  gap.format = format_at(place);
  const auto letter = text.mid(start, place - start);
  const auto next = text.mid(place, next_end - place);
  gap.number = text_gap_kerning_number(gap.format, letter, next_format, next, vertical);
  auto by_font = gap.format;
  auto styles = text_character_styles_from_format(by_font);
  styles.kerning_mode = psd::kTextKerningMetrics;
  styles.kerning = 0.0;
  set_text_character_styles_on_format(by_font, styles);
  gap.font_number = text_gap_kerning_number(by_font, letter, next_format, next, vertical);
  return gap;
}

bool clear_text_kerning_number(QTextCharFormat& format) {
  auto styles = text_character_styles_from_format(format);
  if (styles.kerning_mode != psd::kTextKerningManual || styles.kerning == 0.0) {
    return false;
  }
  styles.kerning_mode = psd::kTextKerningMetrics;
  styles.kerning = 0.0;
  set_text_character_styles_on_format(format, styles);
  return true;
}

bool clear_text_picked_glyph(QTextCharFormat& format) {
  auto styles = text_character_styles_from_format(format);
  if (!styles.picked_glyph.has_value()) {
    return false;
  }
  styles.picked_glyph.reset();
  set_text_character_styles_on_format(format, styles);
  return true;
}

bool clear_text_settings_of_one_letter(QTextCharFormat& format) {
  const bool had_number = clear_text_kerning_number(format);
  return clear_text_picked_glyph(format) || had_number;
}

void state_font_kerning_before_manual_letters(QTextDocument& document, bool vertical) {
  struct Fragment {
    int start{0};
    QString text;
    QTextCharFormat format;
  };
  struct Number {
    int start{0};
    int length{0};
    QTextCharFormat format;
  };
  std::vector<Number> numbers;  // collected first: setting them splits the fragments
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    std::vector<Fragment> fragments;
    bool any = false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (fragment.isValid() && fragment.length() > 0) {
        fragments.push_back(Fragment{fragment.position(), fragment.text(), fragment.charFormat()});
        any = any || text_character_styles_from_format(fragments.back().format).kerning_mode == psd::kTextKerningManual;
      }
    }
    if (!any) {
      continue;
    }
    // From the end, so a letter that gets a number here counts for the one before it.
    bool before_manual = false;
    QString next;
    QTextCharFormat next_format;
    for (auto fragment = fragments.rbegin(); fragment != fragments.rend(); ++fragment) {
      const auto styles = text_character_styles_from_format(fragment->format);
      const auto& text = fragment->text;
      QTextBoundaryFinder clusters(QTextBoundaryFinder::Grapheme, text);
      if (styles.kerning_mode == psd::kTextKerningManual) {
        before_manual = true;
      } else if (styles.kerning_mode != psd::kTextKerningMetrics || text_has_cursive_letters(text)) {
        before_manual = false;
      } else if (before_manual) {
        clusters.toEnd();
        for (auto end = text.size(); end > 0 && before_manual;) {
          const auto boundary = clusters.toPreviousBoundary();
          const auto start = boundary >= 0 && boundary < end ? boundary : 0;
          const auto letter = text.mid(start, end - start);
          const auto number = text_gap_kerning_number(fragment->format, letter, next_format, next, vertical);
          before_manual = number != 0.0;
          if (before_manual) {
            auto stated = styles;
            stated.kerning_mode = psd::kTextKerningManual;
            stated.kerning = number;
            auto format = fragment->format;
            set_text_character_styles_on_format(format, stated);
            numbers.push_back(Number{fragment->start + static_cast<int>(start), static_cast<int>(end - start),
                                     std::move(format)});
          }
          next = letter;
          next_format = fragment->format;
          end = start;
        }
      }
      clusters.toStart();
      const auto first_end = clusters.toNextBoundary();
      next = text.left(first_end > 0 ? first_end : text.size());
      next_format = fragment->format;
    }
  }
  for (const auto& number : numbers) {
    QTextCursor cursor(&document);
    cursor.setPosition(number.start);
    cursor.setPosition(number.start + number.length, QTextCursor::KeepAnchor);
    cursor.setCharFormat(number.format);
  }
}

void unstate_font_kerning_before(QTextDocument& document, int position, bool vertical) {
  for (auto gap = text_letter_gap(document, position, vertical); gap.has_value();
       gap = text_letter_gap(document, gap->letter_start, vertical)) {
    if (gap->number != gap->font_number || !clear_text_kerning_number(gap->format)) {
      return;
    }
    QTextCursor letter(&document);
    letter.setPosition(gap->letter_start);
    letter.setPosition(gap->letter_end, QTextCursor::KeepAnchor);
    letter.setCharFormat(gap->format);
  }
}

namespace {

// Manual kerning (docs/text-render-calibration-kerning.md): a manual letter takes the font's own
// pair kerning off the gap after it and adds its number, in 1/1000 of the size as the horizontal
// scale widens it. Text that is all Metrics is left as it is.
//
// Qt shapes each run of one format alone, so the letter before a manual one would lose the font's
// kerning with it. That gap is not manual: it gets the same amount back as letter spacing, on a
// run of its own, and so does each gap before it that the new cut would undo.
void apply_manual_kerning_to_document(QTextDocument& document, bool vertical) {
  struct Fragment {
    int start{0};
    QString text;
    QTextCharFormat format;
    bool manual{false};
  };
  struct Edit {
    int start{0};
    int length{0};
    QTextCharFormat format;
  };
  const auto spacing_of = [](const QFont& font) {
    return font.letterSpacingType() == QFont::AbsoluteSpacing ? font.letterSpacing() : 0.0;
  };
  std::vector<Edit> edits;  // collected first: merging splits the fragments
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    std::vector<Fragment> fragments;
    bool any = false;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto format = fragment.charFormat();
      const bool manual = text_character_styles_from_format(format).kerning_mode == psd::kTextKerningManual;
      any = any || manual;
      fragments.push_back(Fragment{fragment.position(), fragment.text(), format, manual});
    }
    if (!any) {
      continue;
    }
    for (std::size_t index = 0; index < fragments.size(); ++index) {
      const auto& fragment = fragments[index];
      if (fragment.manual) {
        auto font = fragment.format.font();
        font.setKerning(false);
        font.setLetterSpacing(QFont::AbsoluteSpacing, spacing_of(font) + text_manual_kerning(fragment.format));
        QTextCharFormat overlay;
        overlay.setFont(font);
        edits.push_back(Edit{fragment.start, static_cast<int>(fragment.text.size()), std::move(overlay)});
        continue;
      }
      if (index + 1U >= fragments.size() || !fragments[index + 1U].manual ||
          !text_formats_share_font(fragment.format, fragments[index + 1U].format) ||
          text_has_cursive_letters(fragment.text)) {
        continue;
      }
      // The letters of this run, from its end.
      QTextBoundaryFinder clusters(QTextBoundaryFinder::Grapheme, fragment.text);
      const auto& after = fragments[index + 1U].text;
      QTextBoundaryFinder after_clusters(QTextBoundaryFinder::Grapheme, after);
      const auto after_end = after_clusters.toNextBoundary();
      auto next = after.left(after_end > 0 ? after_end : after.size());
      clusters.toEnd();
      for (auto end = fragment.text.size(); end > 0;) {
        const auto boundary = clusters.toPreviousBoundary();
        const auto start = boundary >= 0 && boundary < end ? boundary : 0;
        const auto letter = fragment.text.mid(start, end - start);
        const auto kerning = text_pair_kerning(fragment.format, letter, next);
        if (kerning == 0.0) {
          break;
        }
        auto font = fragment.format.font();
        font.setLetterSpacing(QFont::AbsoluteSpacing, spacing_of(font) + kerning);
        QTextCharFormat overlay;
        overlay.setFont(font);
        if (vertical) {
          overlay.setProperty(kTextRenderPairKerningFormatProperty, kerning);
        }
        edits.push_back(Edit{fragment.start + static_cast<int>(start), static_cast<int>(end - start),
                             std::move(overlay)});
        next = letter;
        end = start;
      }
    }
  }
  for (const auto& edit : edits) {
    QTextCursor cursor(&document);
    cursor.setPosition(edit.start);
    cursor.setPosition(edit.start + edit.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(edit.format);
  }
}

}  // namespace

void apply_text_character_styles_to_document(QTextDocument& document, bool vertical) {
  struct StyleRange {
    int start{0};
    int length{0};
    QTextCharFormat format;
  };
  // Collect first: merging re-splits the block's fragments (see apply_faux_bold_to_document).
  std::vector<StyleRange> ranges;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
      const auto fragment = fragment_it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      const auto format = fragment.charFormat();
      const auto styles = text_character_styles_from_format(format);
      // A run in a language the font has its own forms for (Photoshop's Character panel language,
      // GitHub issue 683) is shaped with the face's language copy (text_language_font.hpp).
      const bool language_forms =
          !vertical && !opentype_language_tags_for_photoshop_language(styles.language).isEmpty();
      const auto& picked = styles.picked_glyph;
      if (styles.caps == 0 && styles.baseline == 0 && !styles.any_features() && !language_forms && !picked.has_value()) {
        continue;  // underline and strikethrough are drawn by the render plan
      }
      auto font = format.font();
      // The document's default features (contextual alternates off, build_text_render_document)
      // reach every run through the layout, so the reference shaping below takes them too.
      const auto document_font = document.defaultFont();
      for (const auto& tag : document_font.featureTags()) {
        if (!font.isFeatureSet(tag)) {
          font.setFeature(tag, document_font.featureValue(tag));
        }
      }
      QTextCharFormat overlay;
      if (styles.caps == 2) {
        font.setCapitalization(QFont::AllUppercase);
      }
      if (styles.baseline != 0) {
        // Photoshop draws a superscript or subscript at 58.3% of the size with its baseline moved
        // 33.3% of the size (COM captures of five faces at 100 px: the H moves 33 px). The size
        // is the run's glyph em (FontSize x vertical scale), not the shrunken one.
        const auto exact = photoshop_char_exact_size(format);
        auto vertical_scale = format.property(kTextVerticalScaleFormatProperty).toDouble();
        if (!(std::isfinite(vertical_scale) && vertical_scale > 0.01 && vertical_scale < 100.0)) {
          vertical_scale = 1.0;
        }
        const auto em = exact * vertical_scale;
        const auto pixel_size = font.pixelSize() > 0 ? font.pixelSize() : std::max(1, static_cast<int>(std::lround(em)));
        font.setPixelSize(std::max(1, static_cast<int>(std::lround(pixel_size * psd::kTextScriptSizeFraction))));
        // Tracking is per em of the drawn size: "script" at tracking 100 in the issue's sample
        // is 11 px narrower in Photoshop than at the run's full size.
        if (font.letterSpacingType() == QFont::AbsoluteSpacing) {
          font.setLetterSpacing(QFont::AbsoluteSpacing,
                                font.letterSpacing() * font.pixelSize() / static_cast<double>(pixel_size));
        }
        // In a column the letters move sideways, by a fraction of the size as the horizontal scale
        // widens it (Photoshop 2027 captures, docs/text-render-calibration-vertical-rtl.md).
        auto across = em;
        if (vertical) {
          const auto horizontal_scale = format.property(kTextHorizontalScaleFormatProperty).toDouble();
          across = exact * (std::isfinite(horizontal_scale) && horizontal_scale > 0.01 ? horizontal_scale : 1.0);
        }
        const auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble() +
                           (styles.baseline == 1 ? 1.0 : -1.0) * psd::kTextScriptPositionFraction * across;
        overlay.setProperty(kTextBaselineShiftFormatProperty, shift);
        // Qt reads the offset as a percentage of the font's HEIGHT (ascent + descent), not of its
        // pixel size; the glyph-run path reads the property above instead.
        const auto height = QFontMetricsF(font).height();
        overlay.setBaselineOffset(100.0 * shift / (height > 0.0 ? height : std::max(1, font.pixelSize())));
      }
      // OpenType features the font really has: Photoshop uses the face's own small capitals,
      // ordinals and fractions (Arial's smcp lowercase stand 0.56 em, not the 0.7 x cap height a
      // synthesized small cap would), and leaves text whose font lacks a feature unchanged.
      QStringList features;
      QStringList language_families;
      std::optional<double> numbered_advance;  // of a glyph drawn by its number, in each letter's place
      const auto text = fragment.text();
      if (picked.has_value() && !picked->feature.empty()) {
        // A picked letter takes its own feature and no other, upright letters of a column too: the rest
        // of what the run asks for is about the letter the glyph was picked for. As in Photoshop the
        // feature decides, and a font without it draws the letter itself.
        if (const auto tag = QFont::Tag::fromString(QString::fromStdString(picked->feature)); tag.has_value()) {
          const auto name = render_feature_name(*tag, static_cast<quint32>(picked->choice));
          auto featured = font;
          apply_render_feature_names(featured, {name});
          if (shape_text_line(text, featured).glyphs != shape_text_line(text, font).glyphs) {
            features << name;
          }
        }
      } else if (picked.has_value()) {
        // A glyph that stands for no character is drawn by its number, in the font it is from alone.
        const auto raw = text_own_raw_font(font);
        if (raw.has_value() && static_cast<std::uint32_t>(picked->glyph) < raw_font_glyph_count(*raw) &&
            std::all_of(text.begin(), text.end(), [](QChar letter) { return letter == QChar(psd::kGlyphWithoutCharacter); })) {
          const auto advances = raw->advancesForGlyphIndexes({static_cast<quint32>(picked->glyph)});
          numbered_advance = advances.isEmpty() ? 0.0 : advances.front().x();
          overlay.setProperty(kTextRenderGlyphFormatProperty, picked->glyph);
        }
      } else if (!vertical) {
        // The features are tried in the run's language (a face may file a feature's lookups
        // under that language only).
        auto shaping_font = font;
        auto candidate_families = language_forms ? text_language_font_families(font, styles.language) : QStringList{};
        // Contextual Alternates stay on in an Arabic or Farsi run (Photoshop 2018 builds Adobe Arabic
        // 3.005's Allah ligature, an ARA calt rule, with the run's calt at its default, off).
        const bool language_calt = !candidate_families.isEmpty() && !styles.contextual_alternates &&
                                   text_language_keeps_contextual_alternates(styles.language);
        if (!candidate_families.isEmpty()) {
          shaping_font.setFamilies(candidate_families);
        }
        if (language_calt) {
          shaping_font.setFeature(kContextualAlternatesFeature, 1);
        }
        const auto plain = shape_text_line(text, shaping_font);
        const auto try_feature = [&](QFont::Tag tag, quint32 value = 1U) {
          auto featured = shaping_font;
          apply_render_feature_names(featured, features);
          featured.setFeature(tag, value);
          if (shape_text_line(text, featured).glyphs != plain.glyphs) {
            features << render_feature_name(tag, value);
          }
        };
        if (styles.caps == 1) try_feature(kSmallCapsFeature);
        if (styles.ordinals) try_feature(kOrdinalsFeature);
        if (styles.fractions) try_feature(kFractionsFeature);
        if (!styles.ligatures) try_feature(kLigaturesFeature, 0U);
        if (styles.contextual_alternates) try_feature(kContextualAlternatesFeature);
        if (styles.discretionary_ligatures) try_feature(kDiscretionaryLigaturesFeature);
        if (styles.swash) try_feature(kSwashFeature);
        if (styles.stylistic_alternates) try_feature(kStylisticAlternatesFeature);
        if (styles.titling_alternates) try_feature(kTitlingAlternatesFeature);
        for (int set = 0; set < 20; ++set) {
          if ((styles.stylistic_sets >> set & 1U) != 0U) {
            try_feature(stylistic_set_feature(set));
          }
        }
        if (!candidate_families.isEmpty()) {
          // Kept only when the language changes the glyphs, like the features above.
          auto featured = font;
          apply_render_feature_names(featured, features);
          auto in_language = featured;
          in_language.setFamilies(candidate_families);
          if (language_calt) {
            in_language.setFeature(kContextualAlternatesFeature, 1);
          }
          if (shape_text_line(text, in_language).glyphs != shape_text_line(text, featured).glyphs) {
            language_families = std::move(candidate_families);
            if (language_calt) {
              features << render_feature_name(kContextualAlternatesFeature, 1U);
            }
          }
        }
      }
      const bool takes_picked_glyph = picked.has_value() && (!features.isEmpty() || numbered_advance.has_value());
      if (features.isEmpty() && language_families.isEmpty() && styles.caps == 0 && styles.baseline == 0 &&
          !takes_picked_glyph) {
        continue;  // the face has none of the requested features: the run draws exactly as typed
      }
      if (styles.caps == 1 && !takes_picked_glyph && !features.contains(render_feature_name(kSmallCapsFeature, 1U))) {
        // No small capitals in the face: Qt synthesizes them at 70%, Photoshop's /SmallCapSize.
        font.setCapitalization(QFont::SmallCaps);
      }
      if (numbered_advance.has_value()) {
        // Room for the glyph in place of the U+FFFD the layout sets, as for the featured text below.
        const auto base_spacing = absolute_letter_spacing(font);
        const auto count = std::max(1, static_cast<int>(text.size()));
        const auto plain_advance = shape_text_line(text, font).advance;
        font.setLetterSpacing(QFont::AbsoluteSpacing, 2.0 * base_spacing + *numbered_advance - plain_advance / count);
        overlay.setProperty(kTextRenderBaseLetterSpacingFormatProperty, base_spacing);
      }
      if (!features.isEmpty() || !language_families.isEmpty()) {
        // The layout cannot shape with features, so it reserves the featured width instead:
        // the difference is spread over the fragment's characters as letter spacing, and the
        // plan draws the featured glyphs from their own shaping (draw_featured_glyph_runs).
        const auto base_spacing = absolute_letter_spacing(font);
        auto featured_font = font;
        apply_render_feature_names(featured_font, features);
        if (!language_families.isEmpty()) {
          featured_font.setFamilies(language_families);
          overlay.setProperty(kTextRenderLanguageFamiliesFormatProperty, language_families);
        }
        const auto plain_advance = shape_text_line(text, font).advance;
        const auto featured_advance = shape_text_line(text, featured_font).advance;
        const auto count = std::max(1, static_cast<int>(text.size()));
        font.setLetterSpacing(QFont::AbsoluteSpacing, base_spacing + (featured_advance - plain_advance) / count);
        // The draw path rebuilds the font from the format, which cannot carry the document's
        // default features, so they lead the list (a requested feature after them wins).
        QStringList draw_features;
        for (const auto& tag : document_font.featureTags()) {
          draw_features << render_feature_name(tag, document_font.featureValue(tag));
        }
        draw_features << features;
        overlay.setProperty(kTextRenderFeaturesFormatProperty, draw_features);
        overlay.setProperty(kTextRenderBaseLetterSpacingFormatProperty, base_spacing);
      }
      overlay.setFont(font);
      ranges.push_back(StyleRange{fragment.position(), fragment.length(), std::move(overlay)});
    }
  }
  for (const auto& range : ranges) {
    QTextCursor cursor(&document);
    cursor.setPosition(range.start);
    cursor.setPosition(range.start + range.length, QTextCursor::KeepAnchor);
    cursor.mergeCharFormat(range.format);
  }
}

bool text_format_has_render_features(const QTextCharFormat& format) {
  return format.hasProperty(kTextRenderGlyphFormatProperty) ||
         !format.property(kTextRenderFeaturesFormatProperty).toStringList().isEmpty() ||
         !format.property(kTextRenderLanguageFamiliesFormatProperty).toStringList().isEmpty();
}

// Build the QTextDocument a text layer is rasterized from.  The caret/selection layout is built
// through this same function (build_text_editor_document_space_layout), so the painted glyphs and
// the caret geometry always come from one identical document -- any divergence in construction
// (formats, blank-line heights, wrapping width) shows up as the caret drifting off the text.
bool text_settings_on_path(const TextToolSettings& settings) {
  return settings.path.has_value() && !settings.vertical && !settings.area.has_value() &&
         valid_text_path(*settings.path);
}

bool text_settings_fit_lines(const TextToolSettings& settings) {
  return settings.fit_lines.has_value() && settings.boxed && settings.photoshop_layout && !settings.vertical &&
         !settings.area.has_value() && !settings.path.has_value();
}

double text_layout_magnification(const TextToolSettings& settings, const QString& rich_text_runs, double scale) {
  if (!text_settings_fit_lines(settings) || !std::isfinite(scale) || !(scale > 0.0)) {
    return 1.0;
  }
  // A size is rounded by up to half a layout pixel, so 4096 of them keep a line of 2000 px within a
  // quarter of a pixel. The rest are Qt's own limits: a face's largest pixel size, and its 26.6
  // positions, which end at 33 million.
  constexpr double kFineSize = 4096.0;
  constexpr double kLargestSize = 32768.0;
  constexpr double kLargestExtent = 1.0e7;
  constexpr double kLargestMagnification = 4096.0;
  double smallest = 0.0;
  double largest = 0.0;
  for (const auto& raw_line : rich_text_runs.split(QLatin1Char('\n'))) {
    const auto fields = raw_line.trimmed().split(QLatin1Char('\t'));
    if (fields.size() < 7) {
      continue;  // version header / malformed line
    }
    const auto vertical_scale = fields.size() >= 11 ? fields[10].toDouble() : 1.0;
    const auto size = fields[2].toDouble() * scale *
                      (std::isfinite(vertical_scale) && vertical_scale > 0.01 && vertical_scale < 100.0 ? vertical_scale : 1.0);
    if (!std::isfinite(size) || !(size > 0.0)) {
      continue;
    }
    smallest = smallest > 0.0 ? std::min(smallest, size) : size;
    largest = std::max(largest, size);
  }
  if (!(largest > 0.0)) {
    return 1.0;
  }
  const auto line_count = static_cast<double>(settings.text.count(QLatin1Char('\n')) + 1);
  const auto extent = std::max(settings.box_width * scale, line_count * largest * 1.5);
  double magnification = 1.0;
  while (smallest * magnification < kFineSize && largest * magnification * 2.0 <= kLargestSize &&
         extent * magnification * 2.0 <= kLargestExtent && magnification < kLargestMagnification) {
    magnification *= 2.0;
  }
  return magnification;
}

double text_layout_magnification_of(const QTextDocument& document) {
  const auto value = document.property(kTextLayoutMagnificationProperty);
  const auto magnification = value.isValid() ? value.toDouble() : 1.0;
  return std::isfinite(magnification) && magnification > 0.0 ? magnification : 1.0;
}

namespace {

// Qt lays no line out past its frame: a negative margin counts as none. Photoshop does (a paragraph's
// negative indents widen its lines beyond the box; COM probe, January 2027). So the document's frame
// widens by the largest of them, every paragraph's margins grow by as much, and what was negative is the
// rest. The paragraphs remember their own margins, as the items of a list do.
void let_paragraphs_reach_past_the_box(QTextDocument& document) {
  double left = 0.0;
  double right = 0.0;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto format = block.blockFormat();
    left = std::max(left, -format.leftMargin());
    right = std::max(right, -format.rightMargin());
  }
  if (!(left > 0.0) && !(right > 0.0)) {
    return;
  }
  left = std::ceil(left);
  right = std::ceil(right);
  QTextCursor cursor(&document);
  cursor.beginEditBlock();
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    cursor.setPosition(block.position());
    auto format = cursor.blockFormat();
    if (!format.hasProperty(kTextBlockListOwnMarginsProperty)) {
      format.setProperty(kTextBlockListOwnMarginsProperty, QPointF(format.leftMargin(), format.rightMargin()));
    }
    format.setLeftMargin(format.leftMargin() + left);
    format.setRightMargin(format.rightMargin() + right);
    cursor.setBlockFormat(format);
  }
  auto frame = document.rootFrame()->frameFormat();
  frame.setLeftMargin(-left);
  frame.setRightMargin(-right);
  frame.setTopMargin(0.0);
  frame.setBottomMargin(0.0);
  document.rootFrame()->setFrameFormat(frame);
  cursor.endEditBlock();
}

}  // namespace

TextRenderDocument build_text_render_document(const TextToolSettings& settings, QColor color,
                                              std::int32_t max_width, const QString& paragraph_runs,
                                              const QString& rich_text_runs, double metric_scale,
                                              double layout_scale, double box_scale, double magnification) {
  TextRenderDocument result;
  metric_scale = std::clamp(std::isfinite(metric_scale) ? metric_scale : 1.0, 0.5, 1.5);
  layout_scale = std::isfinite(layout_scale) && layout_scale > 0.01 ? layout_scale : 1.0;
  // Box dims scale separately from glyph sizes: a transform fold scales both (raw box, raw
  // runs), but a PSD-frame session's box is already in document space while its runs are raw.
  box_scale = std::isfinite(box_scale) && box_scale > 0.01 ? box_scale : 1.0;
  result.font = render_text_font_for_display_family(
      settings.family, std::max(1, static_cast<int>(std::lround(settings.size * layout_scale))), settings.bold,
      settings.italic, settings.anti_alias);
  scale_font_width(result.font, metric_scale);

  // Text along a path wraps at the arc length of its range and shows its first line only.
  const bool on_path = text_settings_on_path(settings);
  const double path_width =
      on_path ? text_path_layout_width(*settings.path, settings.path_range, box_scale) : 0.0;
  result.text_width = on_path ? std::max(1, static_cast<int>(std::ceil(path_width)))
                      : settings.boxed
                          ? std::max(kMinimumTextBoxDocumentSize,
                                     static_cast<int>(std::lround(settings.box_width * box_scale)))
                          : std::max(64, max_width);
  if (settings.vertical) {
    // Vertical forms (a rotated long-vowel mark, brackets that open downward, small kana
    // shifted to the upper right) come from the OpenType 'vert' feature. QTextCharFormat
    // cannot carry features (Qt 6.8), so it rides on the default font every run resolves
    // against. Fonts without the feature are unaffected.
    result.font.setFeature(QFont::Tag("vert"), 1);
  }
  // Photoshop shapes with Contextual Alternates off unless a run turns them on (Txt2 /20 false
  // in its default sheets; Segoe Script draws wider without them, COM captures, November 2026),
  // where HarfBuzz turns calt on by default. Same route as 'vert' above.
  result.font.setFeature(kContextualAlternatesFeature, 0);
  result.document = std::make_unique<QTextDocument>();
  auto& document = *result.document;
  document.setDocumentMargin(0);
  document.setDefaultFont(result.font);
  if (text_settings_fit_lines(settings) || magnification != 1.0) {
    document.setProperty(kTextLayoutMagnificationProperty, magnification);
  }
  QTextOption option;
  // Vertical text is laid out horizontally with NoWrap for shaping only; the vertical plan
  // wraps it by cells at the frame height.
  // A word longer than the path range breaks inside the word, as Photoshop cuts it.
  const bool one_line_each = text_settings_fit_lines(settings) && settings.fit_lines->on;
  option.setWrapMode(on_path ? QTextOption::WrapAtWordBoundaryOrAnywhere
                     : settings.boxed && !settings.vertical && !one_line_each ? QTextOption::WordWrap
                                                                              : QTextOption::NoWrap);
  option.setUseDesignMetrics(true);
  document.setDefaultTextOption(option);
  if (!rich_text_runs.trimmed().isEmpty()) {
    // Build from the plain text + serialized runs -- the same construction the editor uses.  The
    // HTML round-trip below loses character formats on empty paragraphs (old PSDs separate lines
    // with control characters that import as blank paragraphs), which made the drawn text and the
    // selection highlights drift apart.
    document.setPlainText(settings.text);
    apply_patchy_text_runs_to_document(document, rich_text_runs, result.font, color, layout_scale,
                                       settings.anti_alias);
    scale_document_font_widths(document, metric_scale);
  } else if (!settings.html.trimmed().isEmpty()) {
    document.setHtml(settings.html);
    document.setDocumentMargin(0);
    document.setDefaultTextOption(option);
    // HTML carries family names only; re-resolve names that exist as family + style (e.g.
    // "Arial Black" on platforms whose database splits them) so the correct faces render.
    resolve_document_font_styles(document);
    scale_document_font_widths(document, metric_scale);
    scale_document_font_sizes(document, layout_scale);
  } else {
    document.setPlainText(settings.text);
    apply_plain_text_format(document, result.font, color);
  }
  if (settings.vertical) {
    turn_scales_of_letters_on_their_side(document);
  }
  // Kerning first, so that a superscript's smaller size scales it with the tracking.
  apply_manual_kerning_to_document(document, settings.vertical);
  // Character-panel styles, then faux bold, before any layout: both change advances (and faux
  // bold strokes the shrunken superscript size, not the run's).
  apply_text_character_styles_to_document(document, settings.vertical);
  // Faux bold before any layout: its stroke widens every advance, so the lines have to be laid
  // out with it already in place.
  apply_faux_bold_to_document(document, magnification);
  if (magnification != 1.0) {
    correct_picture_glyph_advances(document);
  }
  // NoWrap point text must size to the tight glyph idealWidth.  Passing an explicit textWidth makes
  // Qt report THAT width from document.size().width() (not the ideal width) whenever it exceeds the
  // content, which -- when max_width is a layer's already-scaled pixel bounds -- inflated the rendered
  // image and, after the document transform re-scaled it, produced a free-transform rect several times
  // wider than the glyphs.  Use -1 (auto) for point text so size().width() is the ideal content width.
  document.setTextWidth(on_path ? static_cast<qreal>(path_width)
                        : settings.boxed && !settings.vertical ? static_cast<qreal>(result.text_width) : -1.0);
  if (!paragraph_runs.trimmed().isEmpty()) {
    apply_paragraph_runs_to_document(document, paragraph_runs, layout_scale);
    if (settings.text.isEmpty() && text_document_has_list(document)) {
      // No letter carries the format a lone marker is drawn in.
      QTextCharFormat format;
      format.setFont(result.font);
      format.setForeground(QBrush(color));
      QTextCursor(&document).setBlockCharFormat(format);
    }
    // Before anything that depends on where the lines break.
    apply_list_markers_to_document(document, layout_scale,
                                   settings.vertical                                         ? TextListFlow::Vertical
                                   : settings.boxed || settings.area.has_value() || on_path ? TextListFlow::Frame
                                                                                             : TextListFlow::Point);
    if (settings.boxed && !settings.area.has_value() && !settings.vertical) {
      let_paragraphs_reach_past_the_box(document);
    }
  }
  if (settings.boxed && !settings.area.has_value() && !settings.vertical) {
    // Before the forced flag below: this relays the document out once more.
    apply_word_space_justification_to_document(document);
  }
  // A line on a path is justified like a one-line box (Photoshop 2027 probes, GitHub issue 717).
  if ((settings.boxed || settings.area.has_value() || on_path) && !settings.vertical) {
    apply_justify_all_to_document(document);
  }
  apply_text_smoothing_to_document(document, settings.anti_alias);
  if (!on_path && (!settings.boxed || settings.vertical)) {
    // Qt only honors paragraph alignment against a finite layout width; leaving point text
    // unconstrained (-1) silently lays every line out flush-left, so centered/right-justified
    // multi-line point text (Photoshop aligns each line around the type anchor) collapsed to
    // left-justified on commit.  The ideal width is the tight content width, so this keeps the
    // glyph-snug bounds the -1 form was chosen for while letting alignment position the lines.
    document.setTextWidth(document.idealWidth());
  }
  return result;
}

std::optional<TextStyleFlags> first_text_run_flags(const QString& rich_text_runs) {
  for (const auto& raw_line : rich_text_runs.split(QLatin1Char('\n'))) {
    const auto fields = raw_line.trimmed().split(QLatin1Char('\t'));
    if (fields.size() < 7) {
      continue;  // version header / malformed line
    }
    return TextStyleFlags{fields[3].toInt() != 0, fields[4].toInt() != 0};
  }
  return std::nullopt;
}

// The face name of the first serialized run (runs v5 column 12), for the options-bar style
// picker at session start. Empty when the runs predate v5 or the run uses Regular.
QString first_text_run_style_name(const QString& rich_text_runs) {
  for (const auto& raw_line : rich_text_runs.split(QLatin1Char('\n'))) {
    const auto fields = raw_line.trimmed().split(QLatin1Char('\t'));
    if (fields.size() < 13) {
      continue;  // version header, or a run format without the style column
    }
    const auto style = QString::fromUtf8(QByteArray::fromPercentEncoding(fields[12].toLatin1())).trimmed();
    if (!style.isEmpty()) {
      return style;
    }
  }
  return {};
}

}  // namespace patchy::ui
