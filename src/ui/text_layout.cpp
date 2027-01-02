#include "ui/text_layout.hpp"

#include "psd/psd_text_runs.hpp"
#include "ui/text_document.hpp"
#include "ui/text_list_markers.hpp"
#include "ui/text_picture_glyphs.hpp"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QHash>
#include <QLatin1Char>
#include <QLatin1String>
#include <QMutex>
#include <QMutexLocker>
#include <QPainterPath>
#include <QRawFont>
#include <QString>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr qreal kLineGateTolerance = 0.01;

// The char format of the line's last non-space character, whose tracking Qt adds after the
// final glyph (Photoshop tracks only the gaps between glyphs).
std::optional<QTextCharFormat> line_last_char_format(const QTextBlock& block, const QTextLine& line) {
  const auto text = block.text();
  auto last = line.textStart() + line.textLength() - 1;
  while (last >= line.textStart() && last < text.size() && text.at(last).isSpace()) {
    --last;
  }
  if (last < line.textStart() || last >= text.size()) {
    return std::nullopt;
  }
  const auto position = block.position() + last;
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (fragment.isValid() && position >= fragment.position() && position < fragment.position() + fragment.length()) {
      return fragment.charFormat();
    }
  }
  return std::nullopt;
}

bool is_last_line_of_block(const QTextBlock& block, const QTextLine& line) {
  return block.layout() != nullptr && line.lineNumber() == block.layout()->lineCount() - 1;
}

// Photoshop alignment of a left-to-right block's line as a fraction of the slack: 0.5 centred,
// 1 right, 0 for left and justified text (and right-to-left blocks, whose trailing gap Qt places
// elsewhere). In a frame, a justified paragraph's last line takes its Justify Last mode's.
double photoshop_alignment_fraction(const QTextBlock& block, const QTextLine& line, bool boxed) {
  if (block.textDirection() != Qt::LeftToRight) {
    return 0.0;
  }
  const auto format = block.blockFormat();
  const auto alignment = format.alignment();
  if ((alignment & Qt::AlignJustify) != 0) {
    if (!boxed || !is_last_line_of_block(block, line)) {
      return 0.0;
    }
    switch (text_justify_last_line(format)) {
      case TextJustifyLastLine::Center:
        return 0.5;
      case TextJustifyLastLine::Right:
        return 1.0;
      default:
        return 0.0;
    }
  }
  if ((alignment & Qt::AlignHCenter) != 0) {
    return 0.5;
  }
  if ((alignment & Qt::AlignRight) != 0) {
    return 1.0;
  }
  return 0.0;
}

// The spaces at a line's end, as positions in its block: [start, end), empty when it ends in
// anything else. A space and a no-break space only: Photoshop treats an ideographic space (U+3000)
// as a letter there (PS 2027 captures, docs/text-render-calibration.md, "Spaces at a line's ends").
// A line of nothing but spaces has none, as no letter is placed by them.
struct LineEndSpaces {
  int start{0};
  int end{0};
};

LineEndSpaces line_end_spaces(const QTextBlock& block, const QTextLine& line) {
  const auto text = block.text();
  auto end = std::min<int>(line.textStart() + line.textLength(), static_cast<int>(text.size()));
  if (end > line.textStart() && text.at(end - 1) == QChar::LineSeparator) {
    --end;
  }
  auto start = end;
  while (start > line.textStart() && (text.at(start - 1) == QLatin1Char(' ') || text.at(start - 1) == QChar::Nbsp)) {
    --start;
  }
  return start > line.textStart() ? LineEndSpaces{start, end} : LineEndSpaces{end, end};
}

// The Photoshop tracking Qt's absolute letter spacing adds after one letter of `format` (the
// run's tracking/1000 x size x horizontal scale, as the document applies it), 0 for an
// untracked run. Faux-bold or feature spacing in the same letter spacing is real advance and
// stays.
double photoshop_tracking_gap(const QTextCharFormat& format) {
  if (!format.hasProperty(kTextTrackingFormatProperty) ||
      format.font().letterSpacingType() != QFont::AbsoluteSpacing) {
    return 0.0;
  }
  const auto tracking = format.property(kTextTrackingFormatProperty).toDouble();
  if (!std::isfinite(tracking) || std::abs(tracking) <= 0.0001) {
    return 0.0;
  }
  auto horizontal_scale = 1.0;
  if (format.hasProperty(kTextHorizontalScaleFormatProperty)) {
    const auto value = format.property(kTextHorizontalScaleFormatProperty).toDouble();
    if (std::isfinite(value) && value > 0.01 && value < 100.0) {
      horizontal_scale = value;
    }
  }
  const auto gap = tracking / 1000.0 * photoshop_char_exact_size(format) * horizontal_scale;
  return std::isfinite(gap) ? gap : 0.0;
}

// The tracking after the line's last letter, which Photoshop leaves out of its width. Point text
// counts the spaces at the line's end, but not their tracking, so theirs is added; a box leaves
// those spaces out whole (box_line_end_space_advance).
double photoshop_line_trailing_tracking(const QTextBlock& block, const QTextLine& line, bool boxed) {
  const auto last = line_last_char_format(block, line);
  auto tracking = last.has_value() ? photoshop_tracking_gap(*last) : 0.0;
  const auto spaces = line_end_spaces(block, line);
  if (boxed || spaces.start >= spaces.end) {
    return tracking;
  }
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (!fragment.isValid()) {
      continue;
    }
    const auto start = std::max(spaces.start, fragment.position() - block.position());
    const auto end = std::min(spaces.end, fragment.position() + fragment.length() - block.position());
    if (start < end) {
      tracking += (end - start) * photoshop_tracking_gap(fragment.charFormat());
    }
  }
  return tracking;
}

// How much of a box line's width is the spaces at its end, which Photoshop leaves out when it
// centres or right-aligns the line. Qt leaves them out only where the line wraps; a paragraph's
// last line and a line before a forced break count them. 0 for right-to-left blocks, whose
// line-end spaces no capture covers.
double box_line_end_space_advance(const QTextBlock& block, const QTextLine& line) {
  const auto spaces = line_end_spaces(block, line);
  if (spaces.start >= spaces.end || block.textDirection() != Qt::LeftToRight) {
    return 0.0;
  }
  const auto advance =
      line.horizontalAdvance() - (line.cursorToX(spaces.start) - line.naturalTextRect().left());
  // Qt's fixed point leaves up to a 1/64 px on a line that wraps, where nothing was counted.
  return std::isfinite(advance) && advance > 1.0 / 32.0 ? advance : 0.0;
}

// Photoshop's World-Ready composer (Txt2 paragraph composer 1, Photoshop 2026's default) aligns a
// paragraph's last line as if a space followed its last glyph: that pair's kern joins the width
// (Arial "A" + space, -113 units: a lone "A" centred 0.83 px right at 30 px; PS 2026 COM probes,
// docs/text-render-calibration.md, "Tracking and alignment"). Qt shapes nothing after the
// paragraph end, so this is what its line lacks. 0 for other lines, the Latin composer, and a
// line ending in a space (Qt kerned the glyph against it already).
double photoshop_paragraph_end_kern(const QTextBlock& block, const QTextLine& line) {
  const auto block_format = block.blockFormat();
  if (block.layout() == nullptr || line.lineNumber() != block.layout()->lineCount() - 1 ||
      (block_format.hasProperty(kTextBlockComposerProperty) && block_format.intProperty(kTextBlockComposerProperty) == 0)) {
    return 0.0;
  }
  const auto text = block.text();
  const auto end = std::min<int>(line.textStart() + line.textLength(), static_cast<int>(text.size()));
  auto last = end - 1;
  if (last < line.textStart() || text.at(last).isSpace()) {
    return 0.0;
  }
  if (text.at(last).isLowSurrogate() && last > line.textStart() && text.at(last - 1).isHighSurrogate()) {
    --last;
  }
  const auto format = line_last_char_format(block, line);
  if (!format.has_value()) {
    return 0.0;
  }
  // Tracking and faux-bold spacing ride the letter spacing; the kern is the shaped pair alone.
  auto font = format->font();
  font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
  font.setWordSpacing(0.0);
  const QFontMetricsF metrics(font);
  const auto glyph = text.mid(last, end - last);
  const auto kern = metrics.horizontalAdvance(glyph + QLatin1Char(' ')) - metrics.horizontalAdvance(glyph) -
                    metrics.horizontalAdvance(QLatin1Char(' '));
  return std::isfinite(kern) && std::abs(kern) > 0.0001 ? kern : 0.0;
}

}  // namespace

double photoshop_line_width_excess(const QTextBlock& block, const QTextLine& line, bool boxed) {
  return photoshop_line_trailing_tracking(block, line, boxed) - photoshop_paragraph_end_kern(block, line);
}

TextJustifyLastLine text_justify_last_line(const QTextBlockFormat& format) {
  if ((format.alignment() & Qt::AlignJustify) == 0 || !format.hasProperty(kTextBlockJustifyLastLineProperty)) {
    return TextJustifyLastLine::Left;
  }
  switch (format.intProperty(kTextBlockJustifyLastLineProperty)) {
    case static_cast<int>(TextJustifyLastLine::Center):
      return TextJustifyLastLine::Center;
    case static_cast<int>(TextJustifyLastLine::Right):
      return TextJustifyLastLine::Right;
    case static_cast<int>(TextJustifyLastLine::All):
      return TextJustifyLastLine::All;
    default:
      return TextJustifyLastLine::Left;
  }
}

double box_line_alignment_shift(const QTextBlock& block, const QTextLine& line) {
  if (!line.isValid()) {
    return 0.0;
  }
  if ((block.blockFormat().alignment() & Qt::AlignJustify) == 0) {
    const auto fraction = photoshop_alignment_fraction(block, line, true);
    return fraction > 0.0 ? fraction * box_line_end_space_advance(block, line) : 0.0;
  }
  const auto mode = text_justify_last_line(block.blockFormat());
  if ((mode != TextJustifyLastLine::Center && mode != TextJustifyLastLine::Right) ||
      !is_last_line_of_block(block, line)) {
    return 0.0;
  }
  const auto slack = line.width() - line.naturalTextWidth() + box_line_end_space_advance(block, line);
  if (!std::isfinite(slack) || slack <= 0.0) {
    return 0.0;
  }
  // Qt sets the last line at the paragraph's start edge: the left, or the right in a
  // right-to-left paragraph, where "right" (the end edge) means the left.
  const auto fraction = mode == TextJustifyLastLine::Center ? 0.5 : 1.0;
  return block.textDirection() == Qt::RightToLeft ? -fraction * slack : fraction * slack;
}

namespace {

// Scripts whose letters Qt justifies before their word spaces (qt_getJustificationOpportunities
// in qtextengine.cpp): the cursive ones, where slack between letters breaks the joins.
bool block_has_cursive_script(const QTextBlock& block) {
  const auto text = block.text();
  for (qsizetype i = 0; i < text.size(); ++i) {
    char32_t code = text.at(i).unicode();
    if (text.at(i).isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
      code = QChar::surrogateToUcs4(text.at(i), text.at(i + 1));
      ++i;
    }
    switch (QChar::script(code)) {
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
        break;
    }
  }
  return false;
}

bool block_takes_word_space_justification(const QTextBlock& block) {
  return (block.blockFormat().alignment() & Qt::AlignJustify) != 0 && block.layout() != nullptr &&
         (block.textDirection() == Qt::RightToLeft || block_has_cursive_script(block));
}

// A space Qt's word spacing reaches (QTextEngine::shapeText): any whitespace but a tab or a
// line or paragraph separator.
bool is_word_space(QChar ch) {
  return ch.isSpace() && ch != QLatin1Char('\t') && ch != QLatin1Char('\n') && ch != QChar::LineSeparator &&
         ch != QChar::ParagraphSeparator;
}

// One justified line (from its first word to its end, trailing spaces included) and the extra
// advance each of its word gaps takes.
struct WordSpaceEdit {
  int position{0};      // document position of the line's first word
  int length{0};        // up to the end of the line
  double spacing{0.0};  // the extra advance per gap, a whole number of Qt's 1/64 px
};

std::vector<int> block_line_starts(const QTextBlock& block) {
  std::vector<int> starts;
  if (const auto* layout = block.layout(); layout != nullptr) {
    for (int i = 0; i < layout->lineCount(); ++i) {
      starts.push_back(layout->lineAt(i).textStart());
    }
  }
  return starts;
}

// The extra advance each word space of the block's justified lines takes so the line fills
// its width. Empty for a block Qt justifies on its own.
std::vector<WordSpaceEdit> word_space_justification_edits(const QTextBlock& block) {
  std::vector<WordSpaceEdit> edits;
  if (!block_takes_word_space_justification(block)) {
    return edits;
  }
  const auto* layout = block.layout();
  const auto text = block.text();
  const bool justify_all = text_justify_last_line(block.blockFormat()) == TextJustifyLastLine::All;
  for (int i = 0; i < layout->lineCount(); ++i) {
    const auto line = layout->lineAt(i);
    if (!line.isValid()) {
      continue;
    }
    const int start = line.textStart();
    const int end = std::min<int>(start + line.textLength(), static_cast<int>(text.size()));
    const bool last = i == layout->lineCount() - 1;
    // Like Qt: the paragraph's last line and a line ended by a forced break stay unjustified,
    // except under Justify All.
    if (!justify_all && (last || (end > start && text.at(end - 1) == QChar::LineSeparator))) {
      continue;
    }
    int content_end = end;
    while (content_end > start && text.at(content_end - 1).isSpace()) {
      --content_end;
    }
    int content_start = start;
    while (content_start < content_end && text.at(content_start).isSpace()) {
      ++content_start;
    }
    // One gap per run of spaces between words: Qt adds a font's word spacing once per run of
    // spaces it shapes together.
    int gaps = 0;
    for (int position = content_start; position < content_end; ++position) {
      if (is_word_space(text.at(position)) && !is_word_space(text.at(position + 1))) {
        ++gaps;
      }
    }
    if (gaps == 0) {
      continue;
    }
    // Qt keeps a word on the line only while the text plus the overhang of its last glyph (a
    // negative right bearing) fits, so the stretched line stays that much short of the width
    // or the relayout would move its last word down.
    double overhang = 0.0;
    if (const auto format = line_last_char_format(block, line); format.has_value() && content_end > content_start) {
      const auto bearing = QFontMetricsF(format->font()).rightBearing(text.at(content_end - 1));
      overhang = std::isfinite(bearing) && bearing < 0.0 ? -bearing : 0.0;
    }
    const auto slack = line.width() - line.naturalTextWidth() - overhang;
    if (!std::isfinite(slack) || slack <= 1.0 / 32.0) {
      continue;
    }
    // Whole 1/64 px, rounded down: Qt's fixed point truncates, and the sum must not pass the slack.
    const auto spacing = std::floor(slack * 64.0 / static_cast<double>(gaps)) / 64.0;
    if (spacing <= 0.0) {
      continue;
    }
    edits.push_back(WordSpaceEdit{block.position() + content_start, end - content_start, spacing});
  }
  return edits;
}

// Sets the word spacing over each line as one format range: the line stays one run per style (a
// format on every space alone split it into a run per word, and a re-render of a long paragraph
// took seconds). The line's trailing spaces widen with the rest; they hang outside the line
// either way. Nothing else in Patchy sets a font's word spacing, so clearing is setting 0.
void set_word_spacing(QTextDocument& document, const std::vector<WordSpaceEdit>& edits, bool clear) {
  QTextCursor cursor(&document);
  cursor.beginEditBlock();  // one relayout for the lot
  for (const auto& edit : edits) {
    cursor.setPosition(edit.position);
    cursor.setPosition(edit.position + edit.length, QTextCursor::KeepAnchor);
    QTextCharFormat format;
    format.setFontWordSpacing(clear ? 0.0 : edit.spacing);
    cursor.mergeCharFormat(format);
  }
  cursor.endEditBlock();
}

}  // namespace

void apply_justify_all_to_document(QTextDocument& document) {
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    if (text_justify_last_line(block.blockFormat()) == TextJustifyLastLine::All && block.layout() != nullptr &&
        !block_has_cursive_script(block)) {
      block.layout()->setFlags(Qt::TextJustificationForced);
    }
  }
}

void apply_word_space_justification_to_document(QTextDocument& document) {
  const auto* document_layout = document.documentLayout();
  if (document_layout == nullptr) {
    return;
  }
  (void)document_layout->documentSize();  // lines exist before they are measured
  struct BlockEdits {
    int block_position{0};
    std::vector<int> line_starts;
    std::vector<WordSpaceEdit> edits;
  };
  std::vector<BlockEdits> blocks;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    if (auto edits = word_space_justification_edits(block); !edits.empty()) {
      blocks.push_back(BlockEdits{block.position(), block_line_starts(block), std::move(edits)});
    }
  }
  if (blocks.empty()) {
    return;
  }
  for (const auto& entry : blocks) {
    set_word_spacing(document, entry.edits, false);
  }
  (void)document_layout->documentSize();
  // The wider spaces must not move a line break: every stretched line still fits by
  // construction, and a block whose lines moved anyway (a bearing Qt measured differently)
  // goes back to Qt's own justification.
  bool reverted = false;
  for (const auto& entry : blocks) {
    if (block_line_starts(document.findBlock(entry.block_position)) != entry.line_starts) {
      set_word_spacing(document, entry.edits, true);
      reverted = true;
    }
  }
  if (reverted) {
    (void)document_layout->documentSize();
  }
}

namespace {

// The height of `letter`'s outline above the baseline as a fraction of the em, read at one unit per em
// (an unhinted outline). 0 when the face has no such letter.
double glyph_height_fraction(QRawFont raw_font, QChar letter) {
  if (!raw_font.isValid() || raw_font.unitsPerEm() <= 0.0) {
    return 0.0;
  }
  const auto upem = raw_font.unitsPerEm();
  const auto glyphs = raw_font.glyphIndexesForString(QString(letter));
  if (glyphs.isEmpty() || glyphs.front() == 0) {
    return 0.0;
  }
  raw_font.setPixelSize(upem);
  const auto bounds = raw_font.pathForGlyph(glyphs.front()).boundingRect();
  return bounds.isValid() && bounds.top() < 0.0 ? -bounds.top() / upem : 0.0;
}

QString font_face_key(const QFont& font) {
  return font.families().join(QLatin1Char('|')) + QLatin1Char('#') + font.styleName() + QLatin1Char('#') +
         QString::number(font.weight()) + (font.italic() ? QLatin1String("i") : QLatin1String("r"));
}

}  // namespace

double photoshop_ascender_fraction(const QFont& font) {
  static QHash<QString, double> cache;
  static QMutex cache_mutex;
  const auto key = font_face_key(font);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return found.value();
    }
  }
  const auto raw_font = QRawFont::fromFont(font);
  double fraction = glyph_height_fraction(raw_font, QLatin1Char('d'));
  if ((fraction <= 0.0 || fraction > 2.0) && raw_font.isValid()) {
    // No "d" (a symbol or CJK-only face): the OS/2 typographic ascender.
    const auto table = raw_font.fontTable("OS/2");
    const auto upem = raw_font.unitsPerEm();
    if (table.size() >= 70 && upem > 0.0) {
      const auto* bytes = reinterpret_cast<const unsigned char*>(table.constData());
      const auto ascender = static_cast<qint16>(static_cast<quint16>((bytes[68] << 8) | bytes[69]));
      if (ascender > 0) {
        fraction = static_cast<double>(ascender) / upem;
      }
    }
  }
  if (fraction <= 0.0 || fraction > 2.0) {
    const QFontMetricsF metrics(font);
    const auto pixel_size = font.pixelSize() > 0 ? static_cast<double>(font.pixelSize())
                                                 : std::max(1.0, metrics.height());
    fraction = std::clamp(metrics.ascent() / pixel_size, 0.5, 1.2);
  }
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, fraction);
  return fraction;
}

double photoshop_cap_height_fraction(const QFont& font) {
  static QHash<QString, double> cache;
  static QMutex cache_mutex;
  const auto key = font_face_key(font);
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return found.value();
    }
  }
  auto fraction = glyph_height_fraction(QRawFont::fromFont(font), QLatin1Char('H'));
  if (fraction <= 0.0 || fraction > 2.0) {
    // No "H" (a symbol or CJK-only face): what puts the middle of the em box half an em from a box's
    // side (VerticalColumnMeasure::box_inset).
    fraction = std::clamp(2.0 * (photoshop_ascender_fraction(font) - 0.5), 0.4, 1.0);
  }
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, fraction);
  return fraction;
}

double photoshop_char_exact_size(const QTextCharFormat& format) {
  if (format.hasProperty(kTextExactSizeFormatProperty)) {
    const auto exact = format.property(kTextExactSizeFormatProperty).toDouble();
    if (std::isfinite(exact) && exact > 0.0) {
      return exact;
    }
  }
  const auto font = format.font();
  if (font.pixelSize() > 0) {
    return font.pixelSize();
  }
  if (font.pointSizeF() > 0.0) {
    return font.pointSizeF();
  }
  return 12.0;
}

double photoshop_char_leading(const QTextCharFormat& format, double paragraph_fraction) {
  const bool auto_leading = format.hasProperty(kTextAutoLeadingFormatProperty) &&
                            format.property(kTextAutoLeadingFormatProperty).toBool();
  if (!auto_leading && format.hasProperty(kTextLeadingFormatProperty)) {
    const auto fixed = format.property(kTextLeadingFormatProperty).toDouble();
    if (std::isfinite(fixed) && fixed > 0.0) {
      return fixed;
    }
  }
  return paragraph_fraction * photoshop_char_exact_size(format);
}

PhotoshopLineMetrics photoshop_line_metrics(const QTextBlock& block, const QTextLine& line,
                                            double paragraph_fraction) {
  PhotoshopLineMetrics metrics;
  const auto line_start = block.position() + line.textStart();
  const auto line_end = line_start + std::max(1, line.textLength());
  bool found_format = false;
  for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
    const auto fragment = fragment_it.fragment();
    if (!fragment.isValid() || fragment.length() <= 0) {
      continue;
    }
    const auto fragment_start = fragment.position();
    const auto fragment_end = fragment_start + fragment.length();
    if (fragment_end <= line_start || fragment_start >= line_end) {
      continue;
    }
    const auto format = fragment.charFormat();
    metrics.leading = std::max(metrics.leading, photoshop_char_leading(format, paragraph_fraction));
    metrics.first_baseline =
        std::max(metrics.first_baseline, photoshop_ascender_fraction(format.font()) * photoshop_char_exact_size(format));
    found_format = true;
  }
  if (!found_format) {
    // A blank paragraph is its own paragraph break, whose format Qt keeps as the next block's. The last
    // one has none: it goes on in the format before it.
    const auto next = block.next();
    const auto format = next.isValid() ? next.charFormat() : block.charFormat();
    metrics.leading = photoshop_char_leading(format, paragraph_fraction);
    metrics.first_baseline = photoshop_ascender_fraction(format.font()) * photoshop_char_exact_size(format);
  }
  return metrics;
}

bool box_text_line_overflows_frame(qreal line_top, qreal line_ascent, qreal frame_bottom, bool first_line) {
  // Half a pixel: Photoshop's cut is sharp (0.98 px past the bottom hides the line), and
  // Patchy's Qt-natural baselines carry sub-pixel noise a frame typed to fit should absorb.
  constexpr qreal kBaselineTolerance = 0.5;
  if (first_line || !std::isfinite(line_top) || !std::isfinite(line_ascent) || !std::isfinite(frame_bottom)) {
    return false;
  }
  return line_top + line_ascent > frame_bottom + kBaselineTolerance;
}

QRectF boxed_text_line_clip_rect(const QTextBlock& block, const QTextLine& line, QPointF line_origin,
                                 QRectF gate_rect, qreal top_bleed, qreal bottom_bleed, qreal horizontal_bleed) {
  const auto line_rect = line.rect().translated(line_origin);
  QRectF clip(gate_rect.left() - horizontal_bleed, line_rect.top() - top_bleed,
              gate_rect.width() + horizontal_bleed * 2.0,
              std::max<qreal>(1.0, line_rect.height() + top_bleed + bottom_bleed));
  const auto shifted = line_shifted_glyph_ink_rect(block, line, line_origin);
  if (!shifted.isNull()) {
    const qreal shifted_ink_bleed = 2.0 * text_layout_magnification_of(*block.document());
    clip.setTop(std::min(clip.top(), shifted.top() - shifted_ink_bleed));
    clip.setBottom(std::max(clip.bottom(), shifted.bottom() + shifted_ink_bleed));
  }
  // A negative indent takes the line past the box's side, where Photoshop draws it too.
  if (const auto own = own_paragraph_format(block); own.leftMargin() < 0.0 || own.rightMargin() < 0.0) {
    if (const auto ink = line_glyph_ink_rect(block, line, line_origin); !ink.isNull()) {
      clip.setLeft(std::min(clip.left(), ink.left() - horizontal_bleed));
      clip.setRight(std::max(clip.right(), ink.right() + horizontal_bleed));
    }
  }
  return clip;
}

std::vector<BoxTextLineRenderItem> boxed_text_line_render_items(const QTextDocument& document, QRectF gate_rect,
                                                                qreal frame_bottom, qreal top_bleed,
                                                                qreal bottom_bleed, qreal horizontal_bleed,
                                                                bool* hidden_lines) {
  if (hidden_lines != nullptr) {
    *hidden_lines = false;
  }
  gate_rect = gate_rect.normalized();
  std::vector<BoxTextLineRenderItem> items;
  if (!std::isfinite(gate_rect.left()) || !std::isfinite(gate_rect.top()) ||
      !std::isfinite(gate_rect.right()) || !std::isfinite(gate_rect.bottom()) ||
      gate_rect.width() <= 0.0 || gate_rect.height() <= 0.0) {
    return items;
  }

  const auto* layout = document.documentLayout();
  if (layout == nullptr) {
    return items;
  }

  bool first_line = true;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto block_rect = layout->blockBoundingRect(block);
    for (int i = 0; i < text_layout->lineCount(); ++i) {
      const auto line = text_layout->lineAt(i);
      if (!line.isValid()) {
        continue;
      }
      const auto line_rect = line.rect().translated(block_rect.topLeft());
      const auto line_top = line_rect.top();
      const auto line_bottom = line_rect.bottom();
      if (!std::isfinite(line_top) || !std::isfinite(line_bottom)) {
        continue;
      }
      if (box_text_line_overflows_frame(line_top, line.ascent(), frame_bottom, first_line)) {
        if (hidden_lines != nullptr) {
          *hidden_lines = true;
        }
        return items;  // hidden overflow, every later line included
      }
      first_line = false;
      if (line_top >= gate_rect.bottom() - kLineGateTolerance ||
          line_bottom <= gate_rect.top() - kLineGateTolerance) {
        continue;
      }
      items.push_back(BoxTextLineRenderItem{
          line, block_rect.topLeft() + QPointF(box_line_alignment_shift(block, line), 0.0),
          boxed_text_line_clip_rect(block, line, block_rect.topLeft(), gate_rect, top_bleed, bottom_bleed,
                                    horizontal_bleed),
          block.position()});
    }
  }
  return items;
}

BoxTextRenderPlan boxed_text_render_plan(const QTextDocument& document, const QFont& font, QRectF frame_rect,
                                         std::optional<QRectF> requested_local_rect, bool keep_overflow_lines) {
  frame_rect = frame_rect.normalized();
  QRectF gate_rect = frame_rect;
  if (requested_local_rect.has_value()) {
    gate_rect = gate_rect.united(requested_local_rect->normalized());
  }

  const QFontMetricsF metrics(font);
  const auto top_bleed = 2.0;
  const auto bottom_bleed =
      std::max<qreal>(2.0, std::ceil(std::max<qreal>(metrics.descent(), metrics.leading())) + 2.0);
  constexpr qreal kHorizontalBleed = 2.0;

  // The requested rect (a re-edit's old raster) only widens the buffer and the top gate: lines
  // are kept by the FRAME, or an overflow line baked into an older raster would keep itself.
  // A non-finite frame bottom keeps every line (box_text_line_overflows_frame).
  const auto frame_bottom = keep_overflow_lines ? std::numeric_limits<qreal>::infinity() : frame_rect.bottom();
  bool hidden_lines = false;
  auto lines = boxed_text_line_render_items(document, gate_rect, frame_bottom, top_bleed, bottom_bleed,
                                            kHorizontalBleed, &hidden_lines);
  BoxTextRenderPlan plan{gate_rect, std::move(lines), hidden_lines};
  if (plan.lines.empty()) {
    return plan;
  }
  for (const auto& item : plan.lines) {
    plan.local_rect = plan.local_rect.united(item.clip_rect);
  }
  return plan;
}

PhotoshopTextLayoutPlan photoshop_text_layout_plan(const QTextDocument& document, bool boxed) {
  PhotoshopTextLayoutPlan plan;
  const auto* layout = document.documentLayout();
  if (layout == nullptr) {
    return plan;
  }

  struct LineWidths {
    double natural{0.0};   // Qt's width, trailing letter spacing included
    double trailing{0.0};  // what Qt counts and Photoshop does not (photoshop_line_width_excess)
    double fraction{0.0};  // 0.5 centred, 1 right, 0 otherwise (or nothing to remove)
  };
  std::vector<LineWidths> widths;
  bool first_line = true;
  double baseline = 0.0;
  double previous_space_after = 0.0;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto block_format = block.blockFormat();
    const auto paragraph_fraction = [&block_format] {
      if (block_format.hasProperty(kTextBlockAutoLeadFractionProperty)) {
        const auto fraction = block_format.property(kTextBlockAutoLeadFractionProperty).toDouble();
        if (std::isfinite(fraction) && fraction > 0.01 && fraction < 10.0) {
          return fraction;
        }
      }
      return 1.2;
    }();
    const auto block_rect = layout->blockBoundingRect(block);
    for (int i = 0; i < text_layout->lineCount(); ++i) {
      const auto line = text_layout->lineAt(i);
      if (!line.isValid()) {
        continue;
      }
      const auto metrics = photoshop_line_metrics(block, line, paragraph_fraction);
      const auto natural_rect = line.rect().translated(block_rect.topLeft());
      if (first_line) {
        if (boxed) {
          // Box text: first baseline = box top + paragraph space-before + typographic ascent.
          baseline = std::max(0.0, block_format.topMargin()) + metrics.first_baseline;
        } else {
          // Point text: keep Qt's own first line so raster anchoring stays put.
          baseline = natural_rect.top() + line.ascent();
        }
        first_line = false;
      } else {
        const auto space_before = i == 0 ? std::max(0.0, block_format.topMargin()) : 0.0;
        baseline += std::max(0.01, metrics.leading) + space_before + previous_space_after;
      }
      previous_space_after =
          i == text_layout->lineCount() - 1 ? std::max(0.0, block_format.bottomMargin()) : 0.0;

      const auto target_top = baseline - line.ascent();
      const auto offset_y = target_top - natural_rect.top();
      const auto block_origin =
          block_rect.topLeft() + QPointF(boxed ? box_line_alignment_shift(block, line) : 0.0, offset_y);
      plan.lines.push_back(BoxTextLineRenderItem{line, block_origin, QRectF(), block.position()});
      const auto trailing = photoshop_line_width_excess(block, line, boxed);
      widths.push_back(LineWidths{line.naturalTextWidth(), trailing,
                                  trailing != 0.0 ? photoshop_alignment_fraction(block, line, boxed) : 0.0});
    }
  }
  // Photoshop tracks only the gaps BETWEEN glyphs, while Qt's absolute letter spacing also
  // follows the last glyph, so Qt centres and right-aligns a line one trailing gap too wide
  // (tracking -80 at 48 px: the centred line sat 1.92 px right of Photoshop's; PS 2026 sweep,
  // docs/text-render-calibration.md, "Tracking and alignment"), and a World-Ready paragraph's
  // last line one paragraph-end kern too wide. Move each centred or right line by its fraction
  // of the difference. Box text aligns in the fixed frame; point text aligns in its widest line,
  // whose own difference Qt counted as well.
  double qt_width = 0.0;
  double photoshop_width = 0.0;
  for (const auto& entry : widths) {
    qt_width = std::max(qt_width, entry.natural);
    photoshop_width = std::max(photoshop_width, entry.natural - entry.trailing);
  }
  const auto frame_correction = boxed ? 0.0 : photoshop_width - qt_width;
  for (std::size_t i = 0; i < plan.lines.size(); ++i) {
    auto& item = plan.lines[i];
    if (widths[i].fraction > 0.0) {
      item.block_origin.rx() += widths[i].fraction * (frame_correction + widths[i].trailing);
    }
    const auto positioned = item.line.rect().translated(item.block_origin);
    plan.ink_rect = plan.ink_rect.isNull() ? positioned : plan.ink_rect.united(positioned);
  }
  plan.valid = !plan.lines.empty();
  return plan;
}

namespace {

// The two font fractions Photoshop's warp box uses: cap height (OS/2 sCapHeight, else the H
// glyph's top for pre-v2 tables) and the head table's yMin below the baseline. Cached per face.
struct WarpBoxFontFractions {
  double cap_height{0.716};
  double bbox_descent{0.21};
};

WarpBoxFontFractions warp_box_font_fractions(const QFont& font) {
  static QHash<QString, WarpBoxFontFractions> cache;
  static QMutex cache_mutex;
  const auto key = font.families().join(QLatin1Char('|')) + QLatin1Char('#') + font.styleName() +
                   QLatin1Char('#') + QString::number(font.weight()) + (font.italic() ? QLatin1String("i") : QLatin1String("r"));
  {
    QMutexLocker lock(&cache_mutex);
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
      return found.value();
    }
  }
  WarpBoxFontFractions fractions;
  const auto raw_font = QRawFont::fromFont(font);
  const auto head = raw_font.isValid() ? raw_font.fontTable("head") : QByteArray();
  // The units of the tables. Of a face of bitmaps alone (Noto Color Emoji) Qt's own number is the pixels of
  // its bitmaps.
  const double upem = head.size() >= 54 ? static_cast<double>((static_cast<unsigned char>(head[18]) << 8) |
                                                              static_cast<unsigned char>(head[19]))
                                        : 0.0;
  if (upem > 0.0) {
    const auto read_i16 = [](const QByteArray& table, int offset) {
      const auto* bytes = reinterpret_cast<const unsigned char*>(table.constData());
      return static_cast<qint16>(static_cast<quint16>((bytes[offset] << 8) | bytes[offset + 1]));
    };
    if (const auto y_min = read_i16(head, 38); y_min < 0) {
      fractions.bbox_descent = -static_cast<double>(y_min) / upem;
    }
    std::optional<double> cap;
    const auto os2 = raw_font.fontTable("OS/2");
    if (os2.size() >= 90 && read_i16(os2, 0) >= 2 && read_i16(os2, 88) > 0) {
      cap = static_cast<double>(read_i16(os2, 88)) / upem;
    } else if (const auto glyphs = raw_font.glyphIndexesForString(QStringLiteral("H")); !glyphs.isEmpty() &&
                                                                                     glyphs.front() != 0) {
      const auto rect = raw_font.boundingRect(glyphs.front());
      if (rect.top() < 0.0 && raw_font.pixelSize() > 0.0) {
        cap = -rect.top() / raw_font.pixelSize();
      }
    }
    if (cap.has_value() && *cap > 0.05 && *cap < 2.0) {
      fractions.cap_height = *cap;
    }
  }
  QMutexLocker lock(&cache_mutex);
  cache.insert(key, fractions);
  return fractions;
}

// Calls `visit(format)` for every char format intersecting one visual line (the block's own
// char format for an empty line).
template <typename Visit>
void for_each_line_format(const QTextBlock& block, const QTextLine& line, Visit&& visit) {
  const auto line_start = block.position() + line.textStart();
  const auto line_end = line_start + std::max(1, line.textLength());
  bool found = false;
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (!fragment.isValid() || fragment.length() <= 0 || fragment.position() + fragment.length() <= line_start ||
        fragment.position() >= line_end) {
      continue;
    }
    visit(fragment.charFormat());
    found = true;
  }
  if (!found) {
    visit(block.charFormat());
  }
}

}  // namespace

std::optional<QRectF> photoshop_warp_box(const QTextDocument& document, bool boxed, QRectF frame) {
  const auto* layout = document.documentLayout();
  if (layout == nullptr) {
    return std::nullopt;
  }
  bool first_line = true;
  double first_top = 0.0;
  double baseline = 0.0;
  double last_descent = 0.0;
  double left = std::numeric_limits<double>::infinity();
  double right = -std::numeric_limits<double>::infinity();
  double previous_space_after = 0.0;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto block_format = block.blockFormat();
    auto paragraph_fraction = 1.2;
    if (block_format.hasProperty(kTextBlockAutoLeadFractionProperty)) {
      const auto fraction = block_format.property(kTextBlockAutoLeadFractionProperty).toDouble();
      if (std::isfinite(fraction) && fraction > 0.01 && fraction < 10.0) {
        paragraph_fraction = fraction;
      }
    }
    const auto block_rect = layout->blockBoundingRect(block);
    for (int i = 0; i < text_layout->lineCount(); ++i) {
      const auto line = text_layout->lineAt(i);
      if (!line.isValid()) {
        continue;
      }
      // Photoshop's box hangs an em centred on the cap height above each first baseline:
      // top = baseline - (em + cap) / 2; box text puts that baseline cap height below the
      // frame top. The bottom is the last line's baseline plus the font's head yMin.
      double cap_top = 0.0;
      double descent = 0.0;
      for_each_line_format(block, line, [&](const QTextCharFormat& format) {
        const auto size = photoshop_char_exact_size(format);
        const auto fractions = warp_box_font_fractions(format.font());
        cap_top = std::max(cap_top, (1.0 + fractions.cap_height) / 2.0 * size);
        descent = std::max(descent, fractions.bbox_descent * size);
        if (first_line && boxed) {
          baseline = std::max(baseline, fractions.cap_height * size);
        }
      });
      if (first_line) {
        if (!boxed) {
          baseline = block_rect.top() + line.y() + line.ascent();
        }
        first_top = baseline - cap_top;
        first_line = false;
      } else {
        const auto space_before = i == 0 ? std::max(0.0, block_format.topMargin()) : 0.0;
        baseline += std::max(0.01, photoshop_line_metrics(block, line, paragraph_fraction).leading) + space_before +
                    previous_space_after;
      }
      previous_space_after =
          i == text_layout->lineCount() - 1 ? std::max(0.0, block_format.bottomMargin()) : 0.0;
      last_descent = descent;
      if (const auto marker = list_marker_on_line(block, line); marker.has_value()) {
        left = std::min(left, block_rect.left() + marker->left);
        right = std::max(right, block_rect.left() + marker->left + marker->advance);
      }
      if (line.textLength() <= 0 || block.text().mid(line.textStart(), line.textLength()).trimmed().isEmpty()) {
        continue;
      }
      auto width = line.naturalTextWidth();
      if (const auto last = line_last_char_format(block, line); last.has_value()) {
        const auto font = last->font();
        if (font.letterSpacingType() == QFont::AbsoluteSpacing) {
          width -= font.letterSpacing() - text_picture_advance_correction(*last);
        }
      }
      const auto line_left = block_rect.left() + line.naturalTextRect().left();
      left = std::min(left, line_left);
      right = std::max(right, line_left + width);
    }
  }
  if (first_line) {
    return std::nullopt;
  }
  if (boxed) {
    frame = frame.normalized();
    if (frame.width() <= 0.0 || frame.height() <= 0.0) {
      return std::nullopt;
    }
    return QRectF(QPointF(frame.left(), frame.top() + first_top), frame.bottomRight());
  }
  const auto bottom = baseline + last_descent;
  if (!std::isfinite(left) || !std::isfinite(right) || right <= left || bottom <= first_top) {
    return std::nullopt;
  }
  return QRectF(QPointF(left, first_top), QPointF(right, bottom));
}

namespace {

// Per-line inflation the drawn glyphs need beyond their design boxes: the largest stretch of
// any char format on the line (applied about each glyph origin), half the widest faux-bold
// stroke, and the faux-italic lean of the deepest descender.
struct GlyphInkInflation {
  double stretch{1.0};
  double stroke{0.0};
  double italic_lean{0.0};
  double rise{0.0};
  double drop{0.0};
};

// How much wider than its design box a stretched glyph can be: the stretch itself, and on a face with
// another width class than normal the advances it really delivers (font_width_class_stretch).
double glyph_ink_stretch(const QFont& font) {
  if (font.stretch() == QFont::AnyStretch) {
    return 1.0;
  }
  const auto stretch = std::max(1.0, font.stretch() / 100.0);
  return font_width_class_stretch(font) != 1.0 ? std::max(stretch, font_advance_stretch(font)) : stretch;
}

GlyphInkInflation glyph_ink_inflation(const QTextBlock& block, const QTextLine& line) {
  GlyphInkInflation inflation;
  const auto line_start = block.position() + line.textStart();
  const auto line_end = line_start + std::max(1, line.textLength());
  const auto fold = [&inflation](const QTextCharFormat& format) {
    const auto font = format.font();
    const auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
    inflation.rise = std::max(inflation.rise, shift);
    inflation.drop = std::max(inflation.drop, -shift);
    inflation.stretch = std::max(inflation.stretch, glyph_ink_stretch(font));
    const auto outline = format.textOutline();
    if (outline.style() != Qt::NoPen && outline.widthF() > 0.0) {
      inflation.stroke = std::max(inflation.stroke, outline.widthF() / 2.0);
    }
    if (format.property(kTextFauxItalicFormatProperty).toBool()) {
      inflation.italic_lean =
          std::max(inflation.italic_lean, kFauxItalicSlant * QFontMetricsF(font).descent());
    }
  };
  bool found = false;
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (!fragment.isValid() || fragment.length() <= 0 || fragment.position() + fragment.length() <= line_start ||
        fragment.position() >= line_end) {
      continue;
    }
    fold(fragment.charFormat());
    found = true;
  }
  if (!found) {
    fold(block.charFormat());
  }
  return inflation;
}

// CoreText's glyph boxes come back a pixel tighter than its rasterization (the Balmoral LET
// accent of issue 20 reported as fitting the ascent, then painted its antialiased top row
// on the buffer edge), so on macOS the measured ink carries one pixel of slack. FreeType and
// DirectWrite boxes cover their pixels, and their pinned rasters stay byte-identical.
#ifdef Q_OS_MACOS
constexpr double kEngineBoxSlack = 1.0;
#else
constexpr double kEngineBoxSlack = 0.0;
#endif

// Union of the glyph boxes of `runs`, each widened about its glyph origin by `stretch`; null when
// none of them has one (spaces, colour glyphs).
QRectF glyph_runs_box(const QList<QGlyphRun>& runs, double stretch) {
  QRectF ink;
  for (const auto& run : runs) {
    const auto raw_font = run.rawFont();
    const auto indexes = run.glyphIndexes();
    const auto positions = run.positions();
    for (int index = 0; index < indexes.size() && index < positions.size(); ++index) {
      auto box = drawn_glyph_box(raw_font, indexes[index]);
      if (!box.isValid() || box.isEmpty()) {
        continue;
      }
      if (stretch > 1.0) {
        // Widen about the glyph origin (x 0 of the design box) by the stretch; the engine that
        // already stretched its boxes gets a harmless extra bleed.
        box.setLeft(std::min(box.left(), box.left() * stretch));
        box.setRight(std::max(box.right(), box.right() * stretch));
      }
      box.translate(positions[index]);
      ink = ink.isNull() ? box : ink.united(box);
    }
  }
  return ink;
}

// Glyphs of one format with their baseline shift and faux-bold stroke: the ones line_shifted_glyph_ink_rect
// makes room for. Null without a shift, or with one further than that.
QRectF shifted_runs_ink(const QList<QGlyphRun>& runs, const QTextCharFormat& format, const QRectF& without_outline) {
  // Letters further off their line than this keep the plain band: the raster stops at 16384 px, and
  // making room for them would push the rest of the text out of it.
  constexpr double kFurthestShift = 8192.0;
  const auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
  if (shift == 0.0 || !(std::abs(shift) <= kFurthestShift)) {
    return QRectF();
  }
  auto box = glyph_runs_box(runs, glyph_ink_stretch(format.font()));
  if (box.isNull()) {
    box = without_outline;
  }
  if (box.isNull()) {
    return QRectF();
  }
  const auto outline = format.textOutline();
  const auto stroke = (outline.style() != Qt::NoPen ? std::max(0.0, outline.widthF() / 2.0) : 0.0) + kEngineBoxSlack;
  return box.adjusted(-stroke, -stroke, stroke, stroke).translated(0.0, -shift);
}

}  // namespace

QList<QGlyphRun> fragment_glyph_runs(const QTextBlock& block, const QTextLine& line, int from, int to,
                                     const QTextCharFormat& format) {
  auto plain = line.glyphRuns(from - block.position(), to - from);
  if (!text_format_has_render_features(format) || plain.isEmpty() || plain.front().positions().isEmpty()) {
    return plain;
  }
  if (format.hasProperty(kTextRenderGlyphFormatProperty)) {
    const auto raw = text_own_raw_font(format.font());
    if (!raw.has_value()) {
      return plain;
    }
    const QList<quint32> glyph{format.property(kTextRenderGlyphFormatProperty).toUInt()};
    const auto advances = raw->advancesForGlyphIndexes(glyph);
    const auto step = (advances.isEmpty() ? 0.0 : advances.front().x()) +
                      format.property(kTextRenderBaseLetterSpacingFormatProperty).toDouble();
    QList<quint32> indexes;
    QList<QPointF> positions;
    for (int letter = 0; letter < to - from; ++letter) {
      indexes << glyph.front();
      positions << plain.front().positions().front() + QPointF(step * letter, 0.0);
    }
    QGlyphRun numbered;
    numbered.setRawFont(*raw);
    numbered.setGlyphIndexes(indexes);
    numbered.setPositions(positions);
    return {numbered};
  }
  QTextLayout layout(block.text().mid(from - block.position(), to - from), text_render_featured_font(format));
  QTextOption option;
  option.setWrapMode(QTextOption::NoWrap);
  option.setUseDesignMetrics(true);
  layout.setTextOption(option);
  layout.beginLayout();
  const auto featured_line = layout.createLine();
  layout.endLayout();
  if (!featured_line.isValid()) {
    return plain;
  }
  auto featured = featured_line.glyphRuns();
  if (featured.isEmpty() || featured.front().positions().isEmpty()) {
    return plain;
  }
  const auto offset = plain.front().positions().front() - featured.front().positions().front();
  for (auto& run : featured) {
    auto positions = run.positions();
    for (auto& position : positions) {
      position += offset;
    }
    run.setPositions(positions);
  }
  return featured;
}

QRectF line_glyph_ink_rect(const QTextBlock& block, const QTextLine& line, QPointF block_origin) {
  const auto marker = list_marker_on_line(block, line);
  if (!line.isValid() || (line.textLength() <= 0 && !marker.has_value())) {
    return QRectF();
  }
  const auto inflation = glyph_ink_inflation(block, line);
  auto ink = glyph_runs_box(line.glyphRuns(), inflation.stretch);
  // The glyphs features put in place of the line's own can reach further: a swash, a picked form.
  const int line_start = block.position() + line.textStart();
  const int line_end = line_start + line.textLength();
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    const int from = std::max(fragment.position(), line_start);
    const int to = std::min(fragment.position() + fragment.length(), line_end);
    if (!fragment.isValid() || to <= from || !text_format_has_render_features(fragment.charFormat())) {
      continue;
    }
    const auto featured = glyph_runs_box(fragment_glyph_runs(block, line, from, to, fragment.charFormat()), inflation.stretch);
    ink = ink.isNull() ? featured : featured.isNull() ? ink : ink.united(featured);
  }
  if (marker.has_value()) {
    // It has the format of the line's first letter, which the inflation covers.
    const auto marker_ink = glyph_runs_box(marker->runs, inflation.stretch);
    ink = ink.isNull() ? marker_ink : marker_ink.isNull() ? ink : ink.united(marker_ink);
  }
  if (ink.isNull()) {
    return QRectF();
  }
  ink.adjust(-inflation.stroke - inflation.italic_lean - kEngineBoxSlack, -inflation.stroke - kEngineBoxSlack - inflation.rise,
             inflation.stroke + kEngineBoxSlack, inflation.stroke + kEngineBoxSlack + inflation.drop);
  return ink.translated(block_origin);
}

QRectF line_shifted_glyph_ink_rect(const QTextBlock& block, const QTextLine& line, QPointF block_origin) {
  if (!line.isValid()) {
    return QRectF();
  }
  const auto line_start = block.position() + line.textStart();
  const auto line_end = line_start + line.textLength();
  QRectF ink;
  if (const auto marker = list_marker_on_line(block, line); marker.has_value()) {
    ink = shifted_runs_ink(marker->runs, marker->format, QRectF());
  }
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (!fragment.isValid()) {
      continue;
    }
    const auto from = std::max(fragment.position(), line_start);
    const auto to = std::min(fragment.position() + fragment.length(), line_end);
    if (to <= from) {
      continue;
    }
    const auto format = fragment.charFormat();
    if (format.property(kTextBaselineShiftFormatProperty).toDouble() == 0.0) {
      continue;
    }
    const auto from_in_block = from - block.position();
    QRectF line_box;
    if (!block.text().mid(from_in_block, to - from).trimmed().isEmpty()) {
      // For glyphs with no outline box (a colour font): the face's own line box.
      const QFontMetricsF metrics(format.font());
      const auto baseline = line.y() + line.ascent();
      line_box = QRectF(QPointF(line.cursorToX(from_in_block), baseline - metrics.ascent()),
                        QPointF(line.cursorToX(to - block.position()), baseline + metrics.descent()))
                     .normalized();
    }
    const auto box = shifted_runs_ink(fragment_glyph_runs(block, line, from, to, format), format, line_box);
    if (!box.isNull()) {
      ink = ink.isNull() ? box : ink.united(box);
    }
  }
  return ink.isNull() ? ink : ink.translated(block_origin);
}

QRectF line_items_glyph_ink_rect(const QTextDocument& document, const std::vector<BoxTextLineRenderItem>& lines) {
  QRectF ink;
  for (const auto& item : lines) {
    const auto rect = line_glyph_ink_rect(document.findBlock(item.block_position), item.line, item.block_origin);
    if (rect.isNull()) {
      continue;
    }
    ink = ink.isNull() ? rect : ink.united(rect);
  }
  return ink;
}

QRectF document_glyph_ink_rect(const QTextDocument& document) {
  const auto* layout = document.documentLayout();
  if (layout == nullptr) {
    return QRectF();
  }
  QRectF ink;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto origin = layout->blockBoundingRect(block).topLeft();
    for (int i = 0; i < text_layout->lineCount(); ++i) {
      const auto rect = line_glyph_ink_rect(block, text_layout->lineAt(i), origin);
      if (rect.isNull()) {
        continue;
      }
      ink = ink.isNull() ? rect : ink.united(rect);
    }
  }
  return ink;
}

void VerticalTextColumn::move_down(double distance) {
  top += distance;
  for (auto* list : {&cells, &marker_cells}) {
    for (auto& cell : *list) {
      cell.top += distance;
      cell.baseline += distance;
    }
  }
}

std::pair<double, double> VerticalTextColumn::extent() const {
  auto first = top;
  auto last = cells.empty() ? top + em : cells.back().top + cells.back().advance;
  if (!marker_cells.empty()) {
    first = std::min(first, marker_cells.front().top);
    last = std::max(last, marker_cells.back().top + marker_cells.back().advance);
  }
  return {first, std::max(first + 1.0, last)};
}

void VerticalTextLayoutPlan::translate(double dx, double dy) {
  for (auto& column : columns) {
    column.axis += dx;
    column.move_down(dy);
  }
  cell_rect.translate(dx, dy);
  anchor += QPointF(dx, dy);
}

bool VerticalTextLayoutPlan::has_shifted_letters() const {
  const auto shifted = [](const VerticalTextCell& cell) { return cell.shift != 0.0; };
  return std::any_of(columns.begin(), columns.end(), [&shifted](const VerticalTextColumn& column) {
    return std::any_of(column.cells.begin(), column.cells.end(), shifted) ||
           std::any_of(column.marker_cells.begin(), column.marker_cells.end(), shifted);
  });
}

QRectF VerticalTextLayoutPlan::letters_rect() const {
  auto rect = cell_rect;
  for (const auto& column : columns) {
    for (const auto* cells : {&column.cells, &column.marker_cells}) {
      for (const auto& cell : *cells) {
        if (cell.shift != 0.0) {
          rect = rect.united(QRectF(column.axis + cell.shift - cell.em / 2.0, cell.top, cell.em, cell.advance));
        }
      }
    }
  }
  return rect;
}

namespace {

struct BlockFormatRange {
  int start{0};  // block-relative
  int end{0};
  QTextCharFormat format;
};

// Char formats of a block by block-relative range; a blank block yields none and callers fall
// back to the block's own char format.
std::vector<BlockFormatRange> block_format_ranges(const QTextBlock& block) {
  std::vector<BlockFormatRange> ranges;
  for (auto fragment_it = block.begin(); !fragment_it.atEnd(); ++fragment_it) {
    const auto fragment = fragment_it.fragment();
    if (!fragment.isValid() || fragment.length() <= 0) {
      continue;
    }
    ranges.push_back(BlockFormatRange{fragment.position() - block.position(),
                                      fragment.position() - block.position() + fragment.length(),
                                      fragment.charFormat()});
  }
  return ranges;
}

const QTextCharFormat& block_format_at(const std::vector<BlockFormatRange>& ranges, int relative,
                                       const QTextCharFormat& fallback) {
  for (const auto& range : ranges) {
    if (relative >= range.start && relative < range.end) {
      return range.format;
    }
  }
  return ranges.empty() ? fallback : ranges.back().format;
}

double vertical_alignment_fraction(Qt::Alignment alignment) {
  if ((alignment & Qt::AlignHCenter) != 0) {
    return 0.5;
  }
  if ((alignment & Qt::AlignRight) != 0) {
    return 1.0;
  }
  return 0.0;
}

bool cluster_is_whitespace(const QString& text, int start, int end) {
  for (int index = start; index < end && index < text.size(); ++index) {
    if (!text.at(index).isSpace()) {
      return false;
    }
  }
  return true;
}

double glyph_scale_property(const QTextCharFormat& format, int property) {
  if (!format.hasProperty(property)) {
    return 1.0;
  }
  const auto scale = format.property(property).toDouble();
  return std::isfinite(scale) ? std::clamp(scale, 0.01, 100.0) : 1.0;
}

VerticalColumnMeasure vertical_measure_of(const QTextCharFormat& format, double paragraph_fraction) {
  const auto size = std::max(1.0, photoshop_char_exact_size(format));
  const auto font = format.font();
  return VerticalColumnMeasure{size, std::max(0.01, photoshop_char_leading(format, paragraph_fraction)),
                               photoshop_ascender_fraction(font) * size, photoshop_cap_height_fraction(font) * size};
}

constexpr double kVerticalFitTolerance = 0.01;

// The marker of a list item as cells from y = 0 on, each letter upright in its em.
void add_vertical_list_marker(VerticalTextParagraph& paragraph, const QTextBlock& block, double paragraph_fraction) {
  const auto text = list_marker_text(block);
  if (text.isEmpty()) {
    return;
  }
  const auto format = list_marker_format(block);
  const auto layout = std::make_shared<QTextLayout>(text, format.font());
  lay_out_list_marker(*layout, false);
  if (layout->lineCount() == 0) {
    return;
  }
  const auto line = layout->lineAt(0);
  const auto along = vertical_marker_cell_advance(format);
  const QFontMetricsF metrics(format.font());
  const auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
  for (int index = 0; index < text.size(); ++index) {
    VerticalTextCell cell;
    cell.position = index;
    cell.top = index * along;
    cell.advance = along;
    cell.baseline = cell.top + (along - (metrics.ascent() + metrics.descent())) / 2.0 + metrics.ascent();
    cell.glyph_start = line.cursorToX(index);
    cell.glyph_end = std::max(cell.glyph_start, line.cursorToX(index + 1) - format.font().letterSpacing());
    cell.shift = std::isfinite(shift) ? shift : 0.0;
    cell.em = std::max(1.0, photoshop_char_exact_size(format) *
                                glyph_scale_property(format, kTextHorizontalScaleFormatProperty));
    cell.measure = vertical_measure_of(format, paragraph_fraction);
    cell.format = format;
    paragraph.marker_cells.push_back(std::move(cell));
  }
  paragraph.marker_distance = list_marker_distance(block);
  paragraph.marker_layout = layout;
}

}  // namespace

double vertical_marker_cell_advance(const QTextCharFormat& format) {
  return std::max(1.0, photoshop_char_exact_size(format) *
                           glyph_scale_property(format, kTextVerticalScaleFormatProperty));
}

bool vertical_cluster_stands(const QString& text, int start, int end) {
  for (int index = start; index < end && index < text.size(); ++index) {
    char32_t letter = text.at(index).unicode();
    if (text.at(index).isHighSurrogate() && index + 1 < text.size()) {
      letter = QChar::surrogateToUcs4(text.at(index), text.at(index + 1));
      ++index;
    }
    if (psd::vertical_text_letter_stands(letter)) {
      return true;
    }
  }
  return false;
}

void VerticalColumnMeasure::include(const VerticalColumnMeasure& other) {
  em = std::max(em, other.em);
  leading = std::max(leading, other.leading);
  ascent = std::max(ascent, other.ascent);
  cap = std::max(cap, other.cap);
}

bool VerticalColumnMeasure::holds(const VerticalColumnMeasure& other) const {
  constexpr double kSame = 1e-6;
  return other.em <= em + kSame && other.leading <= leading + kSame && other.ascent <= ascent + kSame &&
         other.cap <= cap + kSame;
}

std::vector<VerticalTextParagraph> vertical_text_paragraphs(const QTextDocument& document) {
  std::vector<VerticalTextParagraph> paragraphs;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto block_format = block.blockFormat();
    const auto paragraph_fraction = [&block_format] {
      if (block_format.hasProperty(kTextBlockAutoLeadFractionProperty)) {
        const auto fraction = block_format.property(kTextBlockAutoLeadFractionProperty).toDouble();
        if (std::isfinite(fraction) && fraction > 0.01 && fraction < 10.0) {
          return fraction;
        }
      }
      return 1.2;
    }();
    const auto text = block.text();
    const auto ranges = block_format_ranges(block);
    const auto fallback_format = block.charFormat();
    bool first_of_block = true;
    const auto line_count = text_layout->lineCount();
    for (int line_index = 0; line_index < line_count; ++line_index) {
      const auto line = text_layout->lineAt(line_index);
      if (!line.isValid()) {
        continue;
      }
      const auto line_start = line.textStart();
      const auto line_end = std::min(static_cast<int>(text.size()), line_start + line.textLength());

      VerticalTextParagraph paragraph;
      paragraph.line = line;
      paragraph.block_position = block.position();
      paragraph.start = block.position() + line_start;
      paragraph.blank = vertical_measure_of(fallback_format, paragraph_fraction);
      paragraph.blank_across =
          paragraph.blank.em * glyph_scale_property(fallback_format, kTextHorizontalScaleFormatProperty);
      paragraph.alignment = vertical_alignment_fraction(block_format.alignment());
      paragraph.space_before = first_of_block ? std::max(0.0, block_format.topMargin()) : 0.0;
      paragraph.last_of_block = line_index + 1 == line_count;
      paragraph.space_after = paragraph.last_of_block ? std::max(0.0, block_format.bottomMargin()) : 0.0;
      paragraph.inset = list_text_offset(block);
      if (first_of_block) {
        add_vertical_list_marker(paragraph, block, paragraph_fraction);
      }
      first_of_block = false;

      // Grapheme clusters of the line: one cell each.
      QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
      finder.setPosition(line_start);
      bool previous_is_space = false;
      bool previous_stands = false;
      for (int cluster_start = line_start; cluster_start < line_end;) {
        int cluster_end = finder.toNextBoundary();
        if (cluster_end < 0 || cluster_end > line_end) {
          cluster_end = line_end;
        }
        if (cluster_end <= cluster_start) {
          cluster_end = cluster_start + 1;
          finder.setPosition(cluster_end);
        }
        const auto& format = block_format_at(ranges, cluster_start, fallback_format);
        const auto exact_size = photoshop_char_exact_size(format);
        const auto horizontal_scale = glyph_scale_property(format, kTextHorizontalScaleFormatProperty);
        const auto vertical_scale = glyph_scale_property(format, kTextVerticalScaleFormatProperty);
        // apply_text_character_styles_to_document gave a script its smaller font and its shift.
        const auto script = format.property(kTextFontBaselineFormatProperty).toInt();
        const bool is_script = script == 1 || script == 2;
        const auto drawn_size = is_script ? psd::kTextScriptSizeFraction : 1.0;
        const auto along = std::max(1.0, exact_size * vertical_scale * drawn_size);
        const auto tracking = format.hasProperty(kTextTrackingFormatProperty)
                                  ? format.property(kTextTrackingFormatProperty).toDouble()
                                  : 0.0;
        const auto font = format.font();
        // The width of an emoji's own advance and of a picked glyph ride in the letter spacing and belong to
        // the letter.
        const auto letter_spacing = format.hasProperty(kTextRenderBaseLetterSpacingFormatProperty)
                                        ? format.property(kTextRenderBaseLetterSpacingFormatProperty).toDouble()
                                    : font.letterSpacingType() == QFont::AbsoluteSpacing
                                        ? font.letterSpacing() - text_picture_advance_correction(format)
                                        : 0.0;
        const auto x0 = line.cursorToX(cluster_start);
        const auto x1 = line.cursorToX(cluster_end);
        const bool whitespace = cluster_is_whitespace(text, cluster_start, cluster_end);
        const bool stands = vertical_cluster_stands(text, cluster_start, cluster_end);

        VerticalTextCell cell;
        cell.position = block.position() + cluster_start;
        cell.length = cluster_end - cluster_start;
        cell.gap = std::isfinite(tracking) ? tracking / 1000.0 * exact_size * drawn_size : 0.0;
        // Kerning runs along the column, so it takes the vertical scale (Photoshop 2027 captures).
        if (const auto styles = text_character_styles_from_format(format);
            styles.kerning_mode == psd::kTextKerningManual && std::isfinite(styles.kerning)) {
          cell.kerning = styles.kerning / 1000.0 * along;
        }
        cell.glyph_start = std::min(x0, x1);
        cell.glyph_end = std::max(cell.glyph_start, std::max(x0, x1) - letter_spacing);
        cell.rotated = !whitespace && !stands && format.property(kTextRotatedRomanFormatProperty).toBool();
        cell.advance = whitespace || cell.rotated ? std::max(0.0, cell.glyph_end - cell.glyph_start) : along;
        cell.em = std::max(1.0, exact_size * horizontal_scale * drawn_size);
        // The spaces between such letters too.
        if (font.pixelSize() > 0 && format.property(kTextScaledWhenDrawnFormatProperty).toBool()) {
          cell.scale_along = along / font.pixelSize();
          cell.scale_across = cell.em / font.pixelSize();
          cell.advance *= cell.scale_along;
        }
        if (cell.rotated) {
          cell.gap += format.property(kTextRenderPairKerningFormatProperty).toDouble() * cell.scale_along;
        }
        cell.gap += cell.kerning;
        const QFontMetricsF metrics(font);
        cell.baseline = (along - (metrics.ascent() + metrics.descent())) / 2.0 + metrics.ascent();
        auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
        if (is_script && !cell.rotated) {
          shift -= psd::kTextScriptPositionFraction / 2.0 * exact_size * horizontal_scale;
        }
        cell.shift = std::isfinite(shift) ? shift : 0.0;
        cell.measure = vertical_measure_of(format, paragraph_fraction);
        // Neither a no-break space nor punctuation lets a new column start; a space does only after it.
        const auto first = text.at(cluster_start);
        cell.space = whitespace && first != QChar(0x00A0) && first != QChar(0x202F);
        cell.starts_word = !cell.space && (previous_is_space || (!whitespace && (stands || previous_stands)));
        previous_is_space = cell.space;
        previous_stands = stands && !whitespace;
        cell.format = format;
        paragraph.cells.push_back(std::move(cell));
        cluster_start = cluster_end;
      }
      paragraphs.push_back(std::move(paragraph));
    }
  }
  return paragraphs;
}

double VerticalTextParagraph::room_below_marker(double room) const {
  return std::max(0.0, room - inset);
}

std::optional<VerticalTextParagraph::Word> VerticalTextParagraph::word_at(std::size_t index, double room) const {
  Word word;
  double y = 0.0;
  for (; index < cells.size(); ++index) {
    const auto& cell = cells[index];
    if (word.end > 0 && cell.starts_word) {
      break;
    }
    if (!cell.space) {
      word.height = y + cell.advance;
      if (word.height > room + kVerticalFitTolerance) {
        return std::nullopt;
      }
    }
    word.measure.include(cell.measure);
    y += cell.advance + cell.gap;
    word.pitch = y;
    word.end = index + 1;
  }
  return word;
}

std::size_t VerticalTextParagraph::column_end(std::size_t index, double room, bool split) const {
  auto end = index;
  double y = 0.0;
  while (end < cells.size()) {
    const auto word = word_at(end, room - y);
    if (!word.has_value()) {
      break;
    }
    end = word->end;
    y += word->pitch;
  }
  if (end == index && split) {
    while (end < cells.size() && y + cells[end].advance <= room + kVerticalFitTolerance) {
      y += cells[end].advance + cells[end].gap;
      ++end;
    }
  }
  return end;
}

VerticalTextColumn VerticalTextParagraph::column(std::size_t first, std::size_t end, std::optional<double> room) const {
  VerticalTextColumn column;
  column.line = line;
  column.block_position = block_position;
  column.start = first < cells.size() ? cells[first].position : start;
  column.end = column.start;
  column.last_in_block = last_of_block && end >= cells.size();
  column.cells.assign(cells.begin() + static_cast<std::ptrdiff_t>(first), cells.begin() + static_cast<std::ptrdiff_t>(end));
  // Spaces the text wraps at hang: they take no room at the end of the column.
  auto letters_end = column.cells.size();
  if (room.has_value() && end < cells.size()) {
    while (letters_end > 0 && column.cells[letters_end - 1U].space) {
      --letters_end;
    }
  }
  double y = 0.0;
  double run_height = 0.0;
  for (std::size_t index = 0; index < column.cells.size(); ++index) {
    auto& cell = column.cells[index];
    if (room.has_value() && cell.space) {
      const auto left = std::max(0.0, *room - y);
      cell.advance = std::min(cell.advance, left);
      cell.gap = std::min(cell.gap, left - cell.advance);
    }
    if (index + 1U == column.cells.size()) {
      // The last letter's tracking is left out, its kerning counts.
      cell.gap = cell.space ? 0.0 : cell.kerning;
    }
    cell.top = y;
    cell.baseline += y;
    if (index < letters_end) {
      run_height = y + cell.advance + (index + 1U == column.cells.size() ? cell.gap : 0.0);
    }
    y += cell.advance + cell.gap;
    column.end = cell.position + cell.length;
    column.across = std::max(column.across, cell.measure.em * glyph_scale_property(cell.format,
                                                                                    kTextHorizontalScaleFormatProperty));
    column.measure.include(cell.measure);
  }
  if (column.cells.empty()) {
    column.measure = blank;
    column.across = blank_across;
  }
  column.em = column.measure.em;
  column.leading = column.measure.leading;
  // The run's top, middle or bottom sits at the anchor (point text) or in its room.
  column.top = room.has_value() ? alignment * std::max(0.0, *room - run_height) : -alignment * run_height;
  for (auto& cell : column.cells) {
    cell.top += column.top;
    cell.baseline += column.top;
    if (room.has_value() && cell.space && cell.top + cell.advance > *room) {  // hanging, aligned to the end
      cell.top = std::min(cell.top, *room);
      cell.advance = *room - cell.top;
    }
  }
  if (first == 0 && !marker_cells.empty()) {
    column.marker_cells = marker_cells;
    column.marker_layout = marker_layout;
    for (auto& cell : column.marker_cells) {
      cell.top += column.top - marker_distance;
      cell.baseline += column.top - marker_distance;
    }
  }
  if (inset != 0.0) {
    column.move_down(inset);
  }
  return column;
}

double VerticalColumnFlow::next_axis(const VerticalColumnMeasure& measure) const {
  return started ? axis + previous.em / 2.0 - previous.leading - measure.em / 2.0 : side - measure.box_inset();
}

bool VerticalColumnFlow::hidden(double at, const VerticalColumnMeasure& measure, double left) {
  return at - measure.em / 2.0 < left - kVerticalFitTolerance;
}

void VerticalColumnFlow::advance(double at, const VerticalColumnMeasure& measure) {
  axis = at;
  previous = measure;
  started = true;
}

VerticalTextLayoutPlan vertical_text_layout_plan(const QTextDocument& document, bool boxed, double box_width,
                                                 double box_height) {
  VerticalTextLayoutPlan plan;
  if (document.documentLayout() == nullptr) {
    return plan;
  }
  // Point text puts the first axis at x = 0 and every column's cells from y = 0; the normalisation to a
  // (0, 0) top-left corner is applied after.
  VerticalColumnFlow flow;
  flow.side = box_width;
  double previous_space_after = 0.0;
  const auto paragraphs = vertical_text_paragraphs(document);
  if (!paragraphs.empty()) {
    plan.alignment = paragraphs.front().alignment;
  }
  for (const auto& paragraph : paragraphs) {
    const auto room = boxed ? std::optional<double>(paragraph.room_below_marker(box_height)) : std::nullopt;
    std::size_t index = 0;
    do {
      auto end = paragraph.cells.size();
      if (room.has_value() && index < end) {
        // A box shorter than a letter still takes one per column.
        end = std::max(paragraph.column_end(index, *room, true), index + 1U);
      }
      auto column = paragraph.column(index, end, room);
      if (!flow.started) {
        column.axis = boxed ? flow.next_axis(column.measure) : 0.0;
      } else {
        column.axis = flow.next_axis(column.measure) - previous_space_after - (index == 0 ? paragraph.space_before : 0.0);
      }
      // Photoshop hides a column that is not whole inside the box, and every one after it. The first
      // one always shows, as the first line of a horizontal box does.
      if (boxed && flow.started && VerticalColumnFlow::hidden(column.axis, column.measure, 0.0)) {
        plan.hidden_columns = true;
        break;
      }
      previous_space_after = 0.0;
      flow.advance(column.axis, column.measure);
      plan.columns.push_back(std::move(column));
      index = end;
    } while (index < paragraph.cells.size());
    if (plan.hidden_columns) {
      break;
    }
    previous_space_after = paragraph.space_after;
  }
  if (plan.columns.empty()) {
    return plan;
  }
  plan.columns.back().last_in_block = true;
  QRectF cells;
  for (const auto& column : plan.columns) {
    const auto [top, bottom] = column.extent();
    const auto width = std::max(column.em, column.across);
    const QRectF rect(column.axis - width / 2.0, top, width, bottom - top);
    cells = cells.isNull() ? rect : cells.united(rect);
  }
  if (boxed) {
    plan.cell_rect = QRectF(0.0, 0.0, std::max(1.0, box_width), std::max(1.0, box_height)).united(cells);
    plan.anchor = QPointF(0.0, 0.0);
  } else {
    plan.cell_rect = cells;
    plan.anchor = QPointF(0.0, 0.0);
    plan.translate(-cells.left(), -cells.top());
  }
  plan.valid = true;
  return plan;
}

TextLineGeometry TextLineGeometry::from_vertical_plan(const QTextDocument& document,
                                                      const VerticalTextLayoutPlan& plan) {
  TextLineGeometry geometry;
  geometry.vertical_ = true;
  geometry.maximum_position_ = std::max(0, document.characterCount() - 1);
  geometry.columns_ = plan.columns;
  geometry.vertical_rect_ = plan.cell_rect;
  geometry.column_letters_.resize(plan.columns.size());
  for (std::size_t index = 0; index < plan.columns.size(); ++index) {
    const auto& column = plan.columns[index];
    auto& entry = geometry.column_letters_[index];
    const auto collect = [&entry](int start, int end, double shift, double em) {
      if (shift == 0.0 || !std::isfinite(shift)) {
        return;
      }
      if (!entry.shifted.empty() && entry.shifted.back().end == start && entry.shifted.back().shift == shift) {
        auto& last = entry.shifted.back();
        last.end = end;
        last.ascent = last.descent = std::max(last.ascent, em / 2.0);
        return;
      }
      entry.shifted.push_back(ShiftedLetters{start, end, shift, em / 2.0, em / 2.0, 0.0});
    };
    const auto block = document.findBlock(column.block_position);
    const auto last = column.end - column.block_position - 1;
    entry.wraps = index + 1U < plan.columns.size() && plan.columns[index + 1U].block_position == column.block_position &&
                  column.end > column.start && block.text().at(last) != QChar::LineSeparator;
    if (column.cells.empty()) {  // a blank paragraph: its caret
      collect(column.start, column.start + 1,
              block.charFormat().property(kTextBaselineShiftFormatProperty).toDouble(), column.across);
    }
    for (const auto& cell : column.cells) {
      collect(cell.position, cell.position + cell.length, cell.shift, cell.em);
    }
    if (!entry.shifted.empty()) {
      geometry.has_shifted_letters_ = true;
      entry.highlight = highlight_runs(column.start, std::max(column.start + 1, column.end), entry.shifted,
                                       column.block_position, block.text());
    }
  }
  return geometry;
}

std::size_t TextLineGeometry::column_index_at(int position, bool line_end) const {
  for (std::size_t index = 0; index < columns_.size(); ++index) {
    const auto& column = columns_[index];
    if (position >= column.start &&
        (position < column.end ||
         (position == column.end && (column.last_in_block || (line_end && column_letters_[index].wraps))))) {
      return index;
    }
  }
  return columns_.size() - 1U;
}

std::optional<double> TextLineGeometry::column_axis_at(int position, bool line_end) const {
  if (columns_.empty()) {
    return std::nullopt;
  }
  return columns_[column_index_at(std::clamp(position, 0, maximum_position_), line_end)].axis;
}

std::pair<double, double> TextLineGeometry::strip_of(const VerticalTextColumn& column, const ShiftedLetters* letters) {
  if (letters == nullptr) {
    const auto width = std::max(1.0, column.across > 0.0 ? column.across : column.em);
    return {column.axis - width / 2.0, width};
  }
  const auto em = std::max(1.0, letters->ascent + letters->descent);
  return {column.axis + letters->shift - em / 2.0, em};
}

QRectF TextLineGeometry::vertical_caret_rect(int position, bool line_end) const {
  if (columns_.empty()) {
    return {};
  }
  position = std::clamp(position, 0, maximum_position_);
  const auto index = column_index_at(position, line_end);
  const auto& column = columns_[index];
  double y = column.top;
  for (const auto& cell : column.cells) {
    if (position < cell.position + cell.length) {
      y = cell.top;
      break;
    }
    y = cell.top + cell.advance;
  }
  const auto [left, width] = strip_of(
      column, shifted_letters_at(column_letters_[index].shifted, position > column.start ? position - 1 : position));
  return QRectF(left, y, width, 1.0);
}

void TextLineGeometry::append_strip_rect(const VerticalTextColumn& column, int start, int end, bool goes_on,
                                         const ShiftedLetters* letters, std::vector<QRectF>& rects) {
  std::optional<double> top;
  double bottom = 0.0;
  for (const auto& cell : column.cells) {
    if (cell.position + cell.length <= start || cell.position >= end) {
      continue;
    }
    if (!top.has_value()) {
      top = cell.top;
    }
    bottom = cell.top + cell.advance + (goes_on ? std::max(0.0, cell.gap) : 0.0);
  }
  if (top.has_value()) {
    const auto [left, width] = strip_of(column, letters);
    rects.push_back(QRectF(left, *top, width, std::max(1.0, bottom - *top)));
  }
}

std::vector<QRectF> TextLineGeometry::vertical_selection_rects(int start, int end) const {
  std::vector<QRectF> rects;
  for (std::size_t index = 0; index < columns_.size(); ++index) {
    const auto& column = columns_[index];
    const auto& letters = column_letters_[index];
    if (letters.highlight.empty()) {
      append_strip_rect(column, start, end, false, nullptr, rects);
      continue;
    }
    for (const auto& run : letters.highlight) {
      const auto from = std::max(run.start, start);
      const auto to = std::min(run.end, end);
      if (from < to) {
        append_strip_rect(column, from, to, run.end < end,
                          run.letters < 0 ? nullptr : &letters.shifted[static_cast<std::size_t>(run.letters)], rects);
      }
    }
  }
  return rects;
}

TextPlace TextLineGeometry::vertical_place_at(QPointF local_point) const {
  if (columns_.empty()) {
    return {};
  }
  const auto index = has_shifted_letters_ ? column_under(local_point) : unshifted_column_under(local_point);
  const auto& best = columns_[index];
  for (const auto& cell : best.cells) {
    if (local_point.y() < cell.top + cell.advance / 2.0) {
      return {std::clamp(cell.position, 0, maximum_position_), false};
    }
  }
  // Like a line, a column ends in front of the space or the line break the next one comes after.
  if (!best.last_in_block && !best.cells.empty() && best.cells.back().space) {
    return {std::clamp(best.cells.back().position, 0, maximum_position_), false};
  }
  return {std::clamp(best.end, 0, maximum_position_), column_letters_[index].wraps};
}

std::size_t TextLineGeometry::unshifted_column_under(QPointF local_point) const {
  std::size_t best = 0;
  qreal best_distance = std::numeric_limits<qreal>::max();
  qreal best_along = std::numeric_limits<qreal>::max();
  for (std::size_t index = 0; index < columns_.size(); ++index) {
    const auto& column = columns_[index];
    const auto half = std::max(column.em, column.leading) / 2.0;
    const auto left = column.axis - half;
    const auto right = column.axis + half;
    const qreal distance = local_point.x() < left ? left - local_point.x()
                           : local_point.x() > right ? local_point.x() - right
                                                     : 0.0;
    // Area spans share an axis: y tells the spans of one column apart (unshifted_line_under).
    const auto bottom = column.cells.empty() ? column.top : column.cells.back().top + column.cells.back().advance;
    const qreal along = std::max({column.top - local_point.y(), local_point.y() - bottom, 0.0});
    const bool same_axis = std::abs(column.axis - columns_[best].axis) < 0.01;
    if (distance < best_distance || (distance == best_distance && same_axis && along < best_along)) {
      best_distance = distance;
      best_along = along;
      best = index;
      if (distance == 0.0 && along == 0.0) {
        break;
      }
    }
  }
  return best;
}

// line_under's rules for letters beside their column's axis: on shifted letters the nearest middle
// across the column wins and the earlier column on a tie, on other letters the column the strips
// name keeps the point, and on no letters it is the nearest strip's.
std::size_t TextLineGeometry::column_under(QPointF local_point) const {
  const auto home = unshifted_column_under(local_point);
  struct Reach {
    qreal across{0.0};
    bool past_the_end{false};  // further than half an em
    qreal middle{0.0};
    qreal along{0.0};
    [[nodiscard]] bool nearer_than(const Reach& other) const {
      return std::tie(across, past_the_end, middle, along) <
             std::tie(other.across, other.past_the_end, other.middle, other.along);
    }
  };
  const auto reach_of = [&](double left, double width, double em, qreal along) {
    return Reach{std::max({left - local_point.x(), local_point.x() - left - width, 0.0}), along > em / 2.0,
                 std::abs(local_point.x() - (left + width / 2.0)), along};
  };
  const auto along_of = [&](const VerticalTextColumn& column) {
    const auto top = column.cells.empty() ? column.top : column.cells.front().top;
    const auto bottom = column.cells.empty() ? column.top + column.em
                                             : column.cells.back().top + column.cells.back().advance;
    return std::max({top - local_point.y(), local_point.y() - bottom, 0.0});
  };
  // Past the end of one span of a column but nearer another on the same axis (area text).
  const auto axis_goes_on = [&](std::size_t index, qreal along) {
    for (const auto other : {index - 1, index + 1}) {  // index - 1 wraps past the end at 0
      if (other < columns_.size() && std::abs(columns_[other].axis - columns_[index].axis) < 0.01 &&
          along_of(columns_[other]) < along) {
        return true;
      }
    }
    return false;
  };

  std::optional<std::size_t> on_letters;
  qreal on_letters_middle = 0.0;
  bool on_shifted = false;
  bool on_home_letters = false;
  bool home_place_is_empty = false;
  std::optional<Reach> nearest_reach;
  std::vector<std::pair<std::size_t, Reach>> past_the_letters;
  for (std::size_t index = 0; index < columns_.size(); ++index) {
    const auto& column = columns_[index];
    const auto& letters = column_letters_[index];
    const auto along = along_of(column);
    auto position = column.start;
    for (const auto& cell : column.cells) {
      if (cell.top > local_point.y()) {
        break;
      }
      position = cell.position;
    }
    const auto* here = shifted_letters_at(letters.shifted, position);
    if (index == home) {
      home_place_is_empty = here != nullptr;
      const auto width = std::max(column.em, column.leading);
      nearest_reach = reach_of(column.axis - width / 2.0, width, column.em, along);
    }
    if (here != nullptr && !(along > 0.0 && axis_goes_on(index, along))) {
      const auto [left, width] = strip_of(column, here);
      past_the_letters.emplace_back(index, reach_of(left, width, width, along));
    }
    // A caret is a few pixels thick and stands where two letters meet: near a letter's edge the
    // point is on both neighbours.
    const auto slack = std::max(2.0, 0.06 * column.em);
    if (along > slack) {
      continue;
    }
    const auto consider = [&](const ShiftedLetters* candidate) {
      const auto [left, width] = strip_of(column, candidate);
      const auto reach = reach_of(left, width, width, 0.0);
      if (reach.across > 0.0) {
        return;
      }
      on_shifted = on_shifted || candidate != nullptr;
      on_home_letters = on_home_letters || (candidate == nullptr && index == home);
      if (!on_letters.has_value() || reach.middle < on_letters_middle) {
        on_letters = index;
        on_letters_middle = reach.middle;
      }
    };
    consider(here);
    if (const auto* shown = highlight_letters_at(letters.shifted, letters.highlight, position); shown != here) {
      consider(shown);  // a space, on the highlight it gets with the letters beside it
    }
    if (letters.shifted.empty()) {
      continue;
    }
    for (std::size_t cell = 1; cell < column.cells.size(); ++cell) {
      if (std::abs(column.cells[cell].top - local_point.y()) <= slack) {
        consider(shifted_letters_at(letters.shifted, column.cells[cell - 1U].position));
        consider(shifted_letters_at(letters.shifted, column.cells[cell].position));
      }
    }
  }
  if (on_letters.has_value()) {
    return !on_shifted && (on_home_letters || !home_place_is_empty) ? home : *on_letters;
  }
  auto nearest = home;
  for (const auto& [index, reach] : past_the_letters) {
    if (nearest_reach.has_value() && reach.nearer_than(*nearest_reach)) {
      nearest = index;
      nearest_reach = reach;
    }
  }
  return nearest;
}

TextLineGeometry TextLineGeometry::build(const QTextDocument& document, bool boxed, bool photoshop_layout) {
  if (photoshop_layout) {
    if (auto plan = photoshop_text_layout_plan(document, boxed); plan.valid) {
      return from_lines(document, plan.lines);
    }
  }

  // Qt-natural layout: the renderer draws through QTextDocument::drawContents, which places
  // every line at its block's own bounding-rect origin. Mirror that exactly.
  std::vector<BoxTextLineRenderItem> natural;
  const auto* layout = document.documentLayout();
  if (layout == nullptr) {
    return {};
  }
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto* text_layout = block.layout();
    if (text_layout == nullptr) {
      continue;
    }
    const auto block_origin = layout->blockBoundingRect(block).topLeft();
    for (int i = 0; i < text_layout->lineCount(); ++i) {
      const auto line = text_layout->lineAt(i);
      if (!line.isValid()) {
        continue;
      }
      // Box text draws through the boxed plan, which moves such a line itself.
      const auto shift = boxed ? box_line_alignment_shift(block, line) : 0.0;
      natural.push_back(BoxTextLineRenderItem{line, block_origin + QPointF(shift, 0.0), QRectF(), block.position()});
    }
  }
  return from_lines(document, natural);
}

TextLineGeometry TextLineGeometry::from_lines(const QTextDocument& document,
                                              const std::vector<BoxTextLineRenderItem>& lines) {
  TextLineGeometry geometry;
  geometry.maximum_position_ = std::max(0, document.characterCount() - 1);
  geometry.magnification_ = text_layout_magnification_of(document);
  geometry.fitted_lines_ = document.property(kTextLayoutMagnificationProperty).isValid();
  geometry.lines_.reserve(lines.size());
  // The shifted letters of the block the previous line came from: one walk of its fragments
  // serves all its lines.
  std::vector<ShiftedLetters> block_shifted;
  int block_shifted_position = -1;
  for (const auto& item : lines) {
    if (!item.line.isValid()) {
      continue;
    }
    const auto block = document.findBlock(item.block_position);
    auto& entry = geometry.lines_.emplace_back(Line{item.line, item.block_origin, item.block_position,
                                                    block.isValid() ? std::max(1, block.length()) : 1,
                                                    false, false, false,
                                                    block.isValid() ? block.layout() : nullptr, {}, {}});
    if (geometry.lines_.size() > 1U) {
      auto& before = geometry.lines_[geometry.lines_.size() - 2U];
      before.wraps = before.block_position == entry.block_position && !before.breaks;
    }
    if (!block.isValid()) {
      continue;
    }
    const auto line_last = item.line.textStart() + item.line.textLength() - 1;
    entry.breaks = item.line.textLength() > 0 && block.text().at(line_last) == QChar::LineSeparator;
    entry.ends_in_space = item.line.textLength() > 0 && block.text().at(line_last).isSpace();
    if (block_shifted_position != item.block_position) {
      block_shifted_position = item.block_position;
      block_shifted.clear();
      const auto collect = [&block_shifted](int start, int length, const QTextCharFormat& format) {
        const auto shift = format.property(kTextBaselineShiftFormatProperty).toDouble();
        if (shift == 0.0 || !std::isfinite(shift)) {
          return;
        }
        const QFontMetricsF metrics(format.font());
        const ShiftedLetters letters{start, start + length, shift, std::max(1.0, metrics.ascent()),
                                     std::max(0.0, metrics.descent()), std::max(0.0, metrics.leading())};
        if (!block_shifted.empty() && block_shifted.back().end == start && block_shifted.back().shift == shift) {
          auto& last = block_shifted.back();
          last.end = letters.end;
          last.ascent = std::max(last.ascent, letters.ascent);
          last.descent = std::max(last.descent, letters.descent);
          last.leading = std::max(last.leading, letters.leading);
          return;
        }
        block_shifted.push_back(letters);
      };
      if (block.length() <= 1) {
        collect(block.position(), 1, block.charFormat());  // a blank paragraph: its caret
      } else {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
          if (const auto fragment = it.fragment(); fragment.isValid() && fragment.length() > 0) {
            collect(fragment.position(), fragment.length(), fragment.charFormat());
          }
        }
      }
    }
    const auto line_start = item.block_position + item.line.textStart();
    const auto line_end = line_start + std::max(1, item.line.textLength());
    for (auto letters : block_shifted) {
      letters.start = std::max(letters.start, line_start);
      letters.end = std::min(letters.end, line_end);
      if (letters.start < letters.end) {
        entry.shifted.push_back(letters);
        geometry.has_shifted_letters_ = true;
      }
    }
    if (!entry.shifted.empty()) {
      entry.highlight = highlight_runs(line_start, line_end, entry.shifted, entry.block_position, block.text());
    }
  }
  return geometry;
}

const TextLineGeometry::ShiftedLetters* TextLineGeometry::shifted_letters_at(
    const std::vector<ShiftedLetters>& shifted, int position) {
  for (const auto& letters : shifted) {
    if (position >= letters.start && position < letters.end) {
      return &letters;
    }
  }
  return nullptr;
}

TextLineGeometry::Band TextLineGeometry::band_of(const Line& line, const ShiftedLetters* letters) {
  const auto line_top = line.block_origin.y() + line.line.y();
  if (letters == nullptr) {
    return {line_top, line.line.height(),
            std::max<qreal>(1.0, line.line.ascent()) + std::max<qreal>(0.0, line.line.descent())};
  }
  const auto glyph_height = letters->ascent + letters->descent;
  return {line_top + line.line.ascent() - letters->shift - letters->ascent, glyph_height + letters->leading,
          glyph_height};
}

QRectF TextLineGeometry::in_document_pixels(QRectF rect) const {
  return magnification_ == 1.0 ? rect
                               : QRectF(rect.left() / magnification_, rect.top() / magnification_,
                                        rect.width() / magnification_, rect.height() / magnification_);
}

std::vector<QRectF> TextLineGeometry::in_document_pixels(std::vector<QRectF> rects) const {
  for (auto& rect : rects) {
    rect = in_document_pixels(rect);
  }
  return rects;
}

QRectF TextLineGeometry::bounding_rect() const {
  if (vertical_) {
    return vertical_rect_;
  }
  QRectF bounds;
  for (const auto& entry : lines_) {
    const auto rect = entry.line.rect().translated(entry.block_origin);
    bounds = bounds.isNull() ? rect : bounds.united(rect);
  }
  return in_document_pixels(bounds);
}

std::optional<double> TextLineGeometry::first_baseline() const {
  if (vertical_ || lines_.empty()) {
    return std::nullopt;
  }
  const auto& first = lines_.front();
  return (first.block_origin.y() + first.line.y() + first.line.ascent()) / magnification_;
}

const TextLineGeometry::Line* TextLineGeometry::line_holding(int position, bool line_end) const {
  if (lines_.empty()) {
    return nullptr;
  }
  // Resolve the owning block FIRST, the way QTextDocument::findBlock does. A block's last
  // line ends before the paragraph separator, so a document-wide scan would answer the
  // previous block's last line for a position sitting at the start of the next block.
  int target_block = lines_.back().block_position;
  for (const auto& entry : lines_) {
    if (position >= entry.block_position && position < entry.block_position + entry.block_length) {
      target_block = entry.block_position;
      break;
    }
  }
  for (std::size_t index = 0; index < lines_.size(); ++index) {
    const auto& entry = lines_[index];
    if (entry.block_position != target_block) {
      continue;
    }
    const auto first = entry.block_position + entry.line.textStart();
    const auto past = first + entry.line.textLength();
    const bool last_line_of_block =
        index + 1 >= lines_.size() || lines_[index + 1].block_position != entry.block_position;
    const bool on_it = position < past || (position == past && entry.wraps && line_end);
    if (position >= first && (on_it || last_line_of_block)) {
      return &entry;
    }
  }
  return nullptr;
}

QRectF TextLineGeometry::caret_rect(int position, bool line_end) const {
  if (vertical_) {
    return vertical_caret_rect(position, line_end);
  }
  position = std::clamp(position, 0, maximum_position_);
  const auto* found = line_holding(position, line_end);
  if (found == nullptr) {
    return {};
  }
  const auto& entry = *found;
  const auto line_start = entry.line.textStart();
  const auto relative =
      std::clamp(position - entry.block_position, line_start, line_start + entry.line.textLength());
  const auto x = entry.line.cursorToX(relative);
  const auto caret = [this, left = entry.block_origin.x() + x](qreal top, qreal glyph_height) {
    return QRectF(left / magnification_, top / magnification_, 1.0, std::ceil(glyph_height / magnification_));
  };
  if (!entry.shifted.empty()) {
    const auto here = entry.block_position + relative;
    if (const auto* letters = shifted_letters_at(entry.shifted, relative > line_start ? here - 1 : here);
        letters != nullptr) {
      const auto band = band_of(entry, letters);
      return caret(band.top, band.glyph_height);
    }
  }
  // The glyphs draw with their baseline at the line top + ascent; the font's line gap, which
  // QTextLine::height() counts once leading is included, lies below the descent. Centering
  // the caret in that height dropped it by half the gap (GitHub issue 384: about 7 px on
  // Myriad Pro at 67 px, whose gap is 0.2 em).
  return caret(entry.block_origin.y() + entry.line.y(),
               std::max<qreal>(1.0, entry.line.ascent()) + std::max<qreal>(0.0, entry.line.descent()));
}

std::vector<TextLineGeometry::LinePlace> TextLineGeometry::line_places() const {
  std::vector<LinePlace> places;
  places.reserve(lines_.size());
  for (const auto& entry : lines_) {
    LinePlace place;
    place.start = entry.block_position + entry.line.textStart();
    const bool before_last = entry.breaks || (entry.wraps && entry.ends_in_space);
    place.end = {place.start + entry.line.textLength() - (before_last ? 1 : 0), entry.wraps && !before_last};
    const auto top = entry.block_origin.y() + entry.line.y();
    place.middle = (top + (entry.line.ascent() + entry.line.descent()) / 2.0) / magnification_;
    place.baseline = (top + entry.line.ascent()) / magnification_;
    places.push_back(place);
  }
  return places;
}

std::optional<std::size_t> TextLineGeometry::line_index_at(TextPlace place) const {
  const auto* line = line_holding(std::clamp(place.position, 0, maximum_position_), place.line_end);
  return line == nullptr ? std::nullopt : std::optional(static_cast<std::size_t>(line - lines_.data()));
}

std::optional<std::pair<int, int>> TextLineGeometry::line_range_at(int position, bool line_end) const {
  position = std::clamp(position, 0, maximum_position_);
  if (vertical_) {
    if (columns_.empty()) {
      return std::nullopt;
    }
    const auto& column = columns_[column_index_at(position, line_end)];
    return std::make_pair(column.start, std::max(column.start, column.end));
  }
  const auto* entry = line_holding(position, line_end);
  if (entry == nullptr) {
    return std::nullopt;
  }
  const auto line_start = entry->block_position + entry->line.textStart();
  return std::make_pair(line_start, line_start + std::max(0, entry->line.textLength()));
}

std::vector<QRectF> TextLineGeometry::selection_rects(int start, int end) const {
  start = std::clamp(start, 0, maximum_position_);
  end = std::clamp(end, 0, maximum_position_);
  if (start > end) {
    std::swap(start, end);
  }
  std::vector<QRectF> rects;
  if (start == end) {
    return rects;
  }
  if (vertical_) {
    return vertical_selection_rects(start, end);
  }
  for (const auto& entry : lines_) {
    const auto line_start = entry.block_position + entry.line.textStart();
    const auto line_end = line_start + entry.line.textLength();
    const auto selected_start = std::max(start, line_start);
    const auto selected_end = std::min(end, line_end);
    if (selected_start >= selected_end) {
      continue;
    }
    if (entry.highlight.empty()) {
      append_band_rect(entry, selected_start, selected_end, nullptr, rects);
      continue;
    }
    for (const auto& run : entry.highlight) {
      append_band_rect(entry, std::max(run.start, selected_start), std::min(run.end, selected_end),
                       run.letters < 0 ? nullptr : &entry.shifted[static_cast<std::size_t>(run.letters)], rects);
    }
  }
  return in_document_pixels(std::move(rects));
}

std::vector<TextLineGeometry::HighlightRun> TextLineGeometry::highlight_runs(
    int line_start, int line_end, const std::vector<ShiftedLetters>& shifted, int block_position,
    const QString& text) {
  std::vector<HighlightRun> runs;
  auto next = line_start;
  for (std::size_t index = 0; index < shifted.size(); ++index) {
    const auto& letters = shifted[index];
    if (next < letters.start) {
      runs.push_back({next, letters.start, -1});
    }
    runs.push_back({letters.start, letters.end, static_cast<int>(index)});
    next = letters.end;
  }
  if (next < line_end) {
    runs.push_back({next, line_end, -1});
  }
  // Spaces draw nothing, and off their neighbours' band they would mark an empty place: shifted ones
  // go with the letters before them, or a line's first with those after. So do unshifted ones on a
  // line without unshifted letters; on any other line they are in place, beside a superscript too.
  const auto is_blank = [&](const HighlightRun& run) {
    for (auto position = run.start; position < run.end; ++position) {
      const auto offset = position - block_position;
      if (offset < text.size() && !text.at(offset).isSpace()) {
        return false;
      }
    }
    return true;
  };
  std::vector<HighlightRun> lettered;
  std::copy_if(runs.begin(), runs.end(), std::back_inserter(lettered),
               [&](const HighlightRun& run) { return !is_blank(run); });
  if (lettered.empty() || lettered.size() == runs.size()) {
    return runs;
  }
  const bool unshifted_letters =
      std::any_of(lettered.begin(), lettered.end(), [](const HighlightRun& run) { return run.letters < 0; });
  std::vector<HighlightRun> merged;
  for (auto run : runs) {
    if (is_blank(run) && !(run.letters < 0 && unshifted_letters)) {
      run.letters = merged.empty() ? lettered.front().letters : merged.back().letters;
    }
    if (!merged.empty() && merged.back().letters == run.letters) {
      merged.back().end = run.end;
    } else {
      merged.push_back(run);
    }
  }
  return merged;
}

const TextLineGeometry::ShiftedLetters* TextLineGeometry::highlight_letters_at(
    const std::vector<ShiftedLetters>& shifted, const std::vector<HighlightRun>& highlight, int position) {
  for (const auto& run : highlight) {
    if (position >= run.start && position < run.end) {
      return run.letters < 0 ? nullptr : &shifted[static_cast<std::size_t>(run.letters)];
    }
  }
  return nullptr;
}

void TextLineGeometry::append_band_rect(const Line& line, int start, int end, const ShiftedLetters* letters,
                                        std::vector<QRectF>& rects) {
  if (start >= end) {
    return;
  }
  const auto start_x = line.line.cursorToX(start - line.block_position);
  const auto end_x = line.line.cursorToX(end - line.block_position);
  const auto band = band_of(line, letters);
  rects.push_back(QRectF(line.block_origin.x() + std::min(start_x, end_x), band.top,
                         std::max<qreal>(1.0, std::abs(end_x - start_x)), band.height));
}

std::vector<QRectF> TextLineGeometry::shifted_letter_rects() const {
  std::vector<QRectF> rects;
  if (!has_shifted_letters_) {
    return rects;
  }
  const auto append_all = [](const std::vector<ShiftedLetters>& shifted, const std::vector<HighlightRun>& highlight,
                             const auto& append) {
    std::vector<bool> shown(shifted.size(), false);
    for (const auto& run : highlight) {
      if (run.letters >= 0) {
        const auto index = static_cast<std::size_t>(run.letters);
        shown[index] = true;
        append(run.start, run.end, shifted[index]);
      }
    }
    for (std::size_t index = 0; index < shown.size(); ++index) {
      if (!shown[index]) {  // spaces highlighted elsewhere: a caret still stands here
        append(shifted[index].start, shifted[index].end, shifted[index]);
      }
    }
  };
  for (const auto& entry : lines_) {
    append_all(entry.shifted, entry.highlight, [&](int start, int end, const ShiftedLetters& letters) {
      append_band_rect(entry, start, end, &letters, rects);
    });
  }
  for (std::size_t index = 0; index < columns_.size(); ++index) {
    const auto& column = columns_[index];
    append_all(column_letters_[index].shifted, column_letters_[index].highlight,
               [&](int start, int end, const ShiftedLetters& letters) {
                 if (column.cells.empty()) {
                   const auto [left, width] = strip_of(column, &letters);
                   rects.push_back(QRectF(left, column.top, width, 1.0));
                 } else {
                   append_strip_rect(column, start, end, false, &letters, rects);
                 }
               });
  }
  return in_document_pixels(std::move(rects));
}

TextPlace TextLineGeometry::place_at(QPointF local_point) const {
  if (vertical_) {
    return vertical_place_at(local_point);
  }
  if (lines_.empty()) {
    return {};
  }
  local_point *= magnification_;
  const auto& best = has_shifted_letters_ ? line_under(local_point) : unshifted_line_under(local_point);
  const auto x = local_point.x() - best.block_origin.x();
  const auto first = best.line.textStart();
  const auto past = first + best.line.textLength();
  auto relative = std::clamp(best.line.xToCursor(x), first, past);
  // In right-to-left letters that answer, and the letter Qt finds under the point, can be one or two too
  // far. cursorToX is right, so step to the nearest place while the letters run that way.
  while (best.text != nullptr) {
    const auto here = best.line.cursorToX(relative);
    const auto before = std::max(best.text->previousCursorPosition(relative), first);
    const auto after = std::min(best.text->nextCursorPosition(relative), past);
    const auto before_x = best.line.cursorToX(before);
    const auto after_x = best.line.cursorToX(after);
    if (before_x > here && std::abs(x - before_x) < std::abs(x - here)) {
      relative = before;
    } else if (after_x < here && std::abs(x - after_x) < std::abs(x - here)) {
      relative = after;
    } else {
      break;
    }
  }
  // Past the right end of every line but a paragraph's last, Qt goes back one letter for the space it
  // expects there. In right-to-left text that is on the line above, and on a line without a space it is
  // in front of the last letter.
  if (best.wraps && best.ends_in_space) {
    relative = std::min(relative, past - 1);
  } else if (best.wraps && std::abs(x - best.line.cursorToX(past)) < std::abs(x - best.line.cursorToX(relative))) {
    relative = past;
  }
  return {std::clamp(best.block_position + relative, 0, maximum_position_), best.wraps && relative == past};
}

const TextLineGeometry::Line& TextLineGeometry::unshifted_line_under(QPointF local_point) const {
  const auto* best = &lines_.front();
  qreal best_distance = std::numeric_limits<qreal>::max();
  qreal best_horizontal_distance = std::numeric_limits<qreal>::max();
  const auto glyph_height = [](const Line& entry) {
    return std::max<qreal>(1.0, entry.line.ascent()) + std::max<qreal>(0.0, entry.line.descent());
  };
  // How far the point is from the middle of the line's letters, in heights of those letters.
  const auto from_middle = [&](const Line& entry) {
    const auto height = glyph_height(entry);
    return std::abs(local_point.y() - (entry.block_origin.y() + entry.line.y() + height / 2.0)) / height;
  };
  for (const auto& entry : lines_) {
    const auto top = entry.block_origin.y() + entry.line.y();
    const auto bottom = top + std::max<qreal>(1.0, entry.line.height());
    const qreal distance = local_point.y() < top    ? top - local_point.y()
                           : local_point.y() > bottom ? local_point.y() - bottom
                                                      : 0.0;
    const auto left = entry.block_origin.x() + entry.line.x();
    const auto right = left + entry.line.width();
    const qreal horizontal = std::max({left - local_point.x(), local_point.x() - right, 0.0});
    const auto baseline = top + entry.line.ascent();
    const auto best_baseline = best->block_origin.y() + best->line.y() + best->line.ascent();
    // Area spans share a baseline: x tells the spans of one row apart. Of other overlapping lines the
    // first one has the point, but not where every line has its own size ("Fit lines to width"): under
    // much larger letters a line stands almost whole in their band, so there the nearer middle decides.
    const bool same_row = std::abs(baseline - best_baseline) < 0.01;
    const bool nearer = distance != best_distance ? distance < best_distance
                        : same_row                ? horizontal < best_horizontal_distance
                                                  : fitted_lines_ && distance == 0.0 &&
                                                        from_middle(entry) < from_middle(*best);
    if (nearer) {
      best_distance = distance;
      best_horizontal_distance = horizontal;
      best = &entry;
      if (!fitted_lines_ && distance == 0.0 && horizontal == 0.0) {
        break;
      }
    }
  }
  return *best;
}

// Letters off their line can stand in another line's band, over its letters or in the room their
// neighbours left, so the lines' own bands no longer say whose letters a point is on:
//  1. On shifted letters: they, or any other letters under the point, whichever stand with their
//     middle nearest in height; the earlier line on a tie. The middle of a drawn caret is the
//     middle of its letters, so a click there comes back to it.
//  2. On letters of an unshifted run: the line the bands name, unless that line has only an empty
//     place there.
//  3. On no letters: the band the point is in or nearest to, a line's end letters reaching on past
//     its end; of several, one whose text ends right beside the point, then the nearest middle.
const TextLineGeometry::Line& TextLineGeometry::line_under(QPointF local_point) const {
  const auto& home = unshifted_line_under(local_point);
  const auto character_at_x = [](const Line& entry, qreal x) {
    const auto first = entry.line.textStart();
    return entry.block_position + std::clamp(entry.line.xToCursor(x, QTextLine::CursorOnCharacter), first,
                                             first + std::max(0, entry.line.textLength() - 1));
  };
  struct Reach {
    qreal vertical{0.0};
    bool past_the_end{false};  // further than half the letters' height
    qreal middle{0.0};
    qreal sideways{0.0};
    [[nodiscard]] bool nearer_than(const Reach& other) const {
      return std::tie(vertical, past_the_end, middle, sideways) <
             std::tie(other.vertical, other.past_the_end, other.middle, other.sideways);
    }
  };
  const auto reach_of = [&](const Band& band, qreal sideways) {
    const auto bottom = band.top + std::max<qreal>(1.0, band.height);
    return Reach{std::max({band.top - local_point.y(), local_point.y() - bottom, 0.0}),
                 sideways > band.glyph_height / 2.0,
                 std::abs(local_point.y() - (band.top + band.glyph_height / 2.0)), sideways};
  };

  const Line* on_letters = nullptr;
  qreal on_letters_middle = 0.0;
  bool on_shifted = false;
  bool on_home_letters = false;
  const Line* nearest = &home;
  std::optional<Reach> nearest_reach;
  bool home_place_is_empty = false;
  // Past the end of one span of a row but nearer another of the same row (area text, whose spans
  // follow each other in lines_).
  const auto row_goes_on = [&](std::size_t index, qreal sideways) {
    const auto& entry = lines_[index];
    const auto baseline = entry.block_origin.y() + entry.line.y() + entry.line.ascent();
    for (const auto other : {index - 1, index + 1}) {  // index - 1 wraps past the end at 0
      if (other >= lines_.size()) {
        continue;
      }
      const auto& span = lines_[other];
      const auto left = span.block_origin.x() + span.line.x();
      if (std::abs(span.block_origin.y() + span.line.y() + span.line.ascent() - baseline) < 0.01 &&
          std::max({left - local_point.x(), local_point.x() - left - span.line.width(), 0.0}) < sideways) {
        return true;
      }
    }
    return false;
  };
  std::vector<std::pair<const Line*, Reach>> past_the_letters;
  for (std::size_t index = 0; index < lines_.size(); ++index) {
    const auto& entry = lines_[index];
    const auto x = local_point.x() - entry.block_origin.x();
    const auto first = entry.line.textStart();
    const auto natural = entry.line.naturalTextRect();
    const auto start_x = entry.line.cursorToX(first);
    const auto end_x = entry.line.cursorToX(first + entry.line.textLength());
    const auto sideways = std::max({std::min({natural.left(), start_x, end_x}) - x,
                                    x - std::max({natural.right(), start_x, end_x}), 0.0});
    const auto character = character_at_x(entry, x);
    const auto* here = shifted_letters_at(entry.shifted, character);
    if (&entry == &home) {
      home_place_is_empty = here != nullptr;
      nearest_reach = reach_of(band_of(entry, nullptr), sideways);
    }
    if (here != nullptr && !(sideways > 0.0 && row_goes_on(index, sideways))) {
      past_the_letters.emplace_back(&entry, reach_of(band_of(entry, here), sideways));
    }
    // A caret is a few pixels wide and stands where two letters meet: near a letter's edge the
    // point is on both neighbours.
    const auto slack = std::max<qreal>(2.0, 0.06 * entry.line.height());
    if (sideways > slack) {
      continue;
    }
    const auto consider = [&](const ShiftedLetters* letters) {
      const auto reach = reach_of(band_of(entry, letters), 0.0);
      if (reach.vertical > 0.0) {
        return;
      }
      on_shifted = on_shifted || letters != nullptr;
      on_home_letters = on_home_letters || (letters == nullptr && &entry == &home);
      if (on_letters == nullptr || reach.middle < on_letters_middle) {
        on_letters = &entry;
        on_letters_middle = reach.middle;
      }
    };
    consider(here);
    if (const auto* shown = highlight_letters_at(entry.shifted, entry.highlight, character); shown != here) {
      consider(shown);  // a space, on the highlight it gets with the letters beside it
    }
    const auto edge = entry.line.xToCursor(x);
    if (!entry.shifted.empty() && std::abs(entry.line.cursorToX(edge) - x) <= slack) {
      if (edge > first) {
        consider(shifted_letters_at(entry.shifted, entry.block_position + edge - 1));
      }
      if (edge < first + entry.line.textLength()) {
        consider(shifted_letters_at(entry.shifted, entry.block_position + edge));
      }
    }
  }
  if (on_letters != nullptr) {
    return !on_shifted && (on_home_letters || !home_place_is_empty) ? home : *on_letters;
  }
  for (const auto& [entry, reach] : past_the_letters) {
    if (nearest_reach.has_value() && reach.nearer_than(*nearest_reach)) {
      nearest = entry;
      nearest_reach = reach;
    }
  }
  return *nearest;
}

}  // namespace patchy::ui
