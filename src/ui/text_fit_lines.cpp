#include "ui/text_fit_lines.hpp"

#include "ui/text_layout.hpp"
#include "ui/text_list_markers.hpp"
#include "ui/text_render.hpp"

#include <QFont>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextFragment>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// Document pixels. Less than this is no change: a second pass over fitted text must leave it alone, or the
// undo list of a session would grow on its own.
constexpr double kSmallestChange = 0.05;

// No line gets letters larger than the box is wide, so a single letter does not fill the picture. A dash or a
// dot would still need far more than that to be as wide as the box.
constexpr double kLargestPunctuationShare = 0.25;

// The smallest size a run can store, in its own units.
constexpr double kSmallestRunSize = 1.0;

// Room the letters keep to the far side of the box in the file's layout, so that no other program breaks a
// line for the sake of a fraction of a pixel: a share of the box, and at least some pixels.
constexpr double kLineRoomShare = 0.05;
constexpr double kSmallestLineRoom = 4.0;

// One stretch of one format, the paragraph break included as the last one.
struct FormatStretch {
  int position{0};
  int length{0};
  QTextCharFormat format;
  QString text;  // empty for the break
};

std::vector<FormatStretch> paragraph_stretches(const QTextBlock& block) {
  std::vector<FormatStretch> stretches;
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (fragment.isValid() && fragment.length() > 0) {
      stretches.push_back({fragment.position(), fragment.length(), fragment.charFormat(), fragment.text()});
    }
  }
  if (const auto next = block.next(); next.isValid()) {
    stretches.push_back({block.position() + block.length() - 1, 1, next.charFormat(), QString()});
  }
  return stretches;
}

void set_format(QTextDocument& document, int position, int length, const QTextCharFormat& format) {
  QTextCursor cursor(&document);
  cursor.setPosition(position);
  cursor.setPosition(position + length, QTextCursor::KeepAnchor);
  cursor.setCharFormat(format);
}

bool is_gap(QChar ch) { return ch.isSpace(); }

double horizontal_scale(const QTextCharFormat& format) {
  return character_format_scale_property(format, kTextHorizontalScaleFormatProperty);
}

void set_horizontal_scale(QTextCharFormat& format, double scale) {
  if (std::abs(scale - 1.0) > 1e-6) {
    format.setProperty(kTextHorizontalScaleFormatProperty, scale);
  } else {
    format.clearProperty(kTextHorizontalScaleFormatProperty);
  }
  apply_character_format_glyph_scale(format);
}

// The stretches of a paragraph cut where letters and spaces meet.
std::vector<FormatStretch> letter_and_gap_stretches(const QTextBlock& block) {
  std::vector<FormatStretch> result;
  for (const auto& stretch : paragraph_stretches(block)) {
    if (stretch.text.isEmpty()) {
      continue;
    }
    int start = 0;
    for (int at = 1; at <= stretch.text.size(); ++at) {
      if (at == stretch.text.size() || is_gap(stretch.text[at]) != is_gap(stretch.text[start])) {
        result.push_back({stretch.position + start, at - start, stretch.format, stretch.text.mid(start, at - start)});
        start = at;
      }
    }
  }
  return result;
}

// The letters' own horizontal scale, for the spaces of `stretches[index]`: of the letters before them, or at
// the start of a line of those after them.
std::optional<double> letter_scale_beside(const std::vector<FormatStretch>& stretches, std::size_t index) {
  const auto scale_of = [](const FormatStretch& stretch) {
    const auto& format = stretch.format;
    return format.hasProperty(kTextFitLetterScaleFormatProperty)
               ? format.property(kTextFitLetterScaleFormatProperty).toDouble()
               : horizontal_scale(format);
  };
  for (std::size_t at = index; at-- > 0;) {
    if (!is_gap(stretches[at].text.front())) return scale_of(stretches[at]);
  }
  for (std::size_t at = index + 1; at < stretches.size(); ++at) {
    if (!is_gap(stretches[at].text.front())) return scale_of(stretches[at]);
  }
  return std::nullopt;
}

bool restore_letter_scales(QTextDocument& document) {
  bool changed = false;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    for (auto& stretch : letter_and_gap_stretches(block)) {
      if (!is_gap(stretch.text.front()) && stretch.format.hasProperty(kTextFitLetterScaleFormatProperty)) {
        const auto scale = stretch.format.property(kTextFitLetterScaleFormatProperty).toDouble();
        stretch.format.clearProperty(kTextFitLetterScaleFormatProperty);
        set_horizontal_scale(stretch.format, scale);
        set_format(document, stretch.position, stretch.length, stretch.format);
        changed = true;
      }
    }
  }
  return changed;
}

bool apply_word_gap(QTextDocument& document, double word_gap) {
  bool changed = restore_letter_scales(document);
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto stretches = letter_and_gap_stretches(block);
    for (std::size_t index = 0; index < stretches.size(); ++index) {
      if (!is_gap(stretches[index].text.front())) {
        continue;
      }
      auto format = stretches[index].format;
      const auto beside = letter_scale_beside(stretches, index);
      if (!beside.has_value()) {
        continue;  // nothing but spaces
      }
      const auto letters = *beside;
      // What a run stores stays between a fiftieth and a hundred times the width.
      const auto wanted = std::clamp(letters * word_gap, 0.02, 99.0);
      const bool marked = format.hasProperty(kTextFitLetterScaleFormatProperty) &&
                          std::abs(format.property(kTextFitLetterScaleFormatProperty).toDouble() - letters) < 1e-6;
      if (std::abs(horizontal_scale(format) - wanted) < 1e-6 && marked == (std::abs(word_gap - 1.0) > 1e-6)) {
        continue;
      }
      if (std::abs(word_gap - 1.0) > 1e-6) {
        format.setProperty(kTextFitLetterScaleFormatProperty, letters);
      } else {
        format.clearProperty(kTextFitLetterScaleFormatProperty);
      }
      set_horizontal_scale(format, wanted);
      set_format(document, stretches[index].position, stretches[index].length, format);
      changed = true;
    }
  }
  return changed;
}

// The size a format really has. A size picked in the options bar is only in the font's whole pixels and
// leaves the exact one behind (rich_text_runs_from_document reads it the same way).
double current_size(const QTextCharFormat& format) {
  const auto vertical = character_format_scale_property(format, kTextVerticalScaleFormatProperty);
  const auto pixels = format.font().pixelSize();
  const auto exact = character_format_size_basis(format);
  return pixels > 0 && static_cast<int>(std::lround(exact * vertical)) != pixels ? pixels / vertical : exact;
}

// Gives the letters of each line the sizes they have beside each other (kTextFitShareFormatProperty), all on
// one scale: letters that came from another line have that line's.
bool settle_sizes_in_lines(QTextDocument& document) {
  constexpr double kSame = 1e-4;
  bool changed = false;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto stretches = paragraph_stretches(block);
    if (!stretches.empty() && stretches.back().text.isEmpty() && stretches.size() > 1) {
      stretches.pop_back();  // the break follows the letter before it
    }
    struct Size {
      double size{0.0};
      std::optional<double> scale;  // of its line: the size over the share
    };
    std::vector<Size> sizes;
    double largest = 0.0;
    for (const auto& stretch : stretches) {
      Size entry{current_size(stretch.format), std::nullopt};
      const auto share = stretch.format.property(kTextFitShareFormatProperty).toDouble();
      const auto given = stretch.format.property(kTextFitSizeFormatProperty).toDouble();
      if (share > 0.0 && std::abs(given / entry.size - 1.0) <= kSame) {
        entry.scale = entry.size / share;
      }
      largest = std::max(largest, entry.size);
      sizes.push_back(entry);
    }
    // A letter with a size of its own (picked, pasted) has it beside the letters around it.
    const auto scale_around = [&sizes](std::size_t index) -> std::optional<double> {
      for (std::size_t at = index; at-- > 0;) {
        if (sizes[at].scale.has_value()) return sizes[at].scale;
      }
      for (std::size_t at = index + 1; at < sizes.size(); ++at) {
        if (sizes[at].scale.has_value()) return sizes[at].scale;
      }
      return std::nullopt;
    };
    std::optional<double> line_scale;
    for (std::size_t index = 0; index < stretches.size(); ++index) {
      const auto scale = sizes[index].scale.value_or(scale_around(index).value_or(largest));
      line_scale = line_scale.value_or(scale);
      auto& format = stretches[index].format;
      const auto share = sizes[index].scale.has_value() ? format.property(kTextFitShareFormatProperty).toDouble()
                                                        : sizes[index].size / scale;
      const auto wanted = share * *line_scale;
      if (sizes[index].scale.has_value() && std::abs(wanted / sizes[index].size - 1.0) <= kSame) {
        continue;
      }
      format.setProperty(kTextExactSizeFormatProperty, sizes[index].size);
      format.setProperty(kTextFitShareFormatProperty, share);
      format.setProperty(kTextFitSizeFormatProperty, sizes[index].size);
      if (std::abs(wanted / sizes[index].size - 1.0) > kSame) {
        scale_text_char_format(format, wanted / sizes[index].size);
      }
      set_format(document, stretches[index].position, stretches[index].length, format);
      changed = true;
    }
  }
  return changed;
}

// A line is a paragraph: forced breaks inside one become its end, the sides of a justified one have no
// meaning, and a tab stop has no place in a line that is scaled as a whole.
bool make_lines_paragraphs(QTextDocument& document) {
  bool changed = false;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto text = block.text();
    for (int at = 0; at < text.size(); ++at) {
      const bool line_break = text[at] == QChar::LineSeparator;
      if (!line_break && text[at] != QLatin1Char('\t')) {
        continue;
      }
      const auto position = block.position() + at;
      QTextCursor cursor(&document);
      cursor.setPosition(position);
      cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
      const auto format = cursor.charFormat();
      // In after the letter that goes, so that a caret on either side stays where it is.
      cursor.setPosition(position + 1);
      if (line_break) {
        cursor.insertBlock(block.blockFormat(), format);
      } else {
        cursor.insertText(QStringLiteral(" "), format);
      }
      cursor.setPosition(position);
      cursor.deleteChar();
      changed = true;
      if (line_break) {
        block = document.findBlock(position);
        break;  // the rest of the text is the next paragraph's
      }
    }
  }
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    auto format = block.blockFormat();
    const auto name = paragraph_alignment_name(format);
    const auto plain = plain_paragraph_alignment_name(name, TextAlignmentFlow::Point);
    const bool listed = !text_list_of_block(format).none();
    if (plain == name && format.textIndent() == 0.0 && !listed) {
      continue;
    }
    set_paragraph_alignment(format, plain);
    format.setTextIndent(0.0);
    if (listed) {
      set_text_list_of_block(format, TextList{});  // a marker would stand outside the width
    }
    QTextCursor(block).setBlockFormat(format);
    changed = true;
  }
  return changed;
}

enum class Side { Left, Center, Right };

// One line as it is laid out now, in document pixels. Across from the box's left side, up and down from
// the line's baseline, up negative.
struct MeasuredLine {
  bool lettered{false};
  bool punctuation{false};
  double largest{0.0};    // of the drawn sizes of its letters (of everything in a line without any)
  double smallest{0.0};
  double smallest_run{0.0};  // in the units of the runs, without the vertical scale
  double cap{0.0};        // the tallest capital its letters' faces would draw
  QRectF ink;
  double text_right{0.0};  // where the advances end
  double left_margin{0.0};
  double right_margin{0.0};
  double baseline{0.0};  // from the box's top
  double descent{0.0};
  Side side{Side::Left};
};

struct Measurement {
  std::vector<MeasuredLine> lines;  // one for each paragraph
  double magnification{1.0};
  double width_residual{1.0};
};

// Lays `units` out the way it is drawn. `units` has the sizes of the runs.
Measurement measure_lines(const QTextDocument& units, const TextFitContext& context, const TextFitLines& fit) {
  Measurement result;
  auto settings = context.settings;
  settings.text = text_of_document(units);
  settings.html.clear();
  settings.boxed = true;
  settings.photoshop_layout = true;
  settings.vertical = false;
  settings.area.reset();
  settings.path.reset();
  settings.fit_lines = fit;
  const auto runs = rich_text_runs_from_document(units, settings, context.color);
  const auto paragraphs = paragraph_runs_from_document(units);
  const auto magnification = text_layout_magnification(settings, runs, context.layout_scale);
  const auto built = build_text_render_document(settings, context.color, settings.box_width, paragraphs, runs,
                                                context.metric_scale, context.layout_scale * magnification,
                                                magnification, magnification);
  const auto plan = photoshop_text_layout_plan(*built.document, true);
  result.magnification = magnification;
  result.width_residual = dominant_run_width_residual(*built.document, context.metric_scale);
  auto source = units.begin();
  auto laid_out = built.document->begin();
  std::size_t item = 0;
  for (; source.isValid() && laid_out.isValid(); source = source.next(), laid_out = laid_out.next()) {
    while (item < plan.lines.size() && plan.lines[item].block_position < laid_out.position()) {
      ++item;
    }
    if (item >= plan.lines.size() || plan.lines[item].block_position != laid_out.position()) {
      break;
    }
    const auto& place = plan.lines[item];
    MeasuredLine line;
    const auto text = source.text();
    line.punctuation = std::all_of(text.begin(), text.end(), [](QChar ch) { return is_gap(ch) || ch.isPunct(); });
    const bool visible = std::any_of(text.begin(), text.end(), [](QChar ch) { return !is_gap(ch); });
    for (const auto& stretch : paragraph_stretches(source)) {
      const bool letters = std::any_of(stretch.text.begin(), stretch.text.end(), [](QChar ch) { return !is_gap(ch); });
      if (visible && !letters) {
        continue;
      }
      const auto exact = character_format_size_basis(stretch.format);
      const auto drawn =
          exact * character_format_scale_property(stretch.format, kTextVerticalScaleFormatProperty) * context.layout_scale;
      line.largest = std::max(line.largest, drawn);
      line.smallest = line.smallest > 0.0 ? std::min(line.smallest, drawn) : drawn;
      line.smallest_run = line.smallest_run > 0.0 ? std::min(line.smallest_run, exact) : exact;
      line.cap = std::max(line.cap, photoshop_cap_height_fraction(stretch.format.font()) * drawn);
    }
    const double baseline = place.block_origin.y() + place.line.y() + place.line.ascent();
    const auto ink = visible ? text_line_outline_rect(*built.document, place) : QRectF();
    if (!ink.isNull() && ink.width() > 0.0) {
      line.lettered = true;
      line.ink = QRectF(ink.left() / magnification, (ink.top() - baseline) / magnification,
                        ink.width() / magnification, ink.height() / magnification);
    }
    line.text_right = (place.block_origin.x() + place.line.naturalTextRect().right()) / magnification;
    line.baseline = baseline / magnification;
    line.descent = place.line.descent() / magnification;
    line.left_margin = source.blockFormat().leftMargin() * context.layout_scale;
    line.right_margin = source.blockFormat().rightMargin() * context.layout_scale;
    const auto alignment = source.blockFormat().alignment();
    if (alignment.testFlag(Qt::AlignHCenter)) {
      line.side = Side::Center;
    } else {
      const bool end = alignment.testFlag(Qt::AlignRight);
      const bool mirrored = laid_out.textDirection() == Qt::RightToLeft && !alignment.testFlag(Qt::AlignAbsolute);
      line.side = end != mirrored ? Side::Right : Side::Left;
    }
    result.lines.push_back(line);
  }
  return result;
}

// What one line should become.
struct LineChange {
  double factor{1.0};
  double leading{0.0};
  double left_margin{0.0};
  double right_margin{0.0};
};

std::vector<LineChange> line_changes(const Measurement& measured, double box_width, const TextFitLines& fit) {
  std::vector<LineChange> changes(measured.lines.size());
  // The whole layout is drawn this much wider, its margins included.
  const double width = box_width / measured.width_residual;
  // Each line from its own letters.
  for (std::size_t index = 0; index < changes.size(); ++index) {
    const auto& line = measured.lines[index];
    if (!line.lettered) {
      continue;
    }
    const double largest_size = line.punctuation ? box_width * kLargestPunctuationShare : box_width;
    auto factor = std::min(width / line.ink.width(), largest_size / line.largest);
    factor = std::max(factor, kSmallestRunSize / line.smallest_run);
    // Sizes are laid out in whole pixels of the magnified layout: a smaller step cannot be seen in it.
    const bool settled = std::abs(factor - 1.0) * line.smallest * measured.magnification <= 0.6 ||
                         std::abs(factor - 1.0) * width <= kSmallestChange;
    changes[index].factor = settled ? 1.0 : factor;
  }
  // A line without letters stands as high as the smaller of the lines around it.
  for (std::size_t index = 0; index < changes.size(); ++index) {
    const auto& line = measured.lines[index];
    if (line.lettered || !(line.largest > 0.0)) {
      continue;
    }
    std::optional<double> size;
    const auto take = [&](std::size_t at) {
      const auto neighbour = measured.lines[at].largest * changes[at].factor;
      size = std::min(size.value_or(neighbour), neighbour);
    };
    for (std::size_t at = index; at-- > 0;) {
      if (measured.lines[at].lettered) {
        take(at);
        break;
      }
    }
    for (std::size_t at = index + 1; at < changes.size(); ++at) {
      if (measured.lines[at].lettered) {
        take(at);
        break;
      }
    }
    const auto factor = std::max(size.value_or(line.largest) / line.largest, kSmallestRunSize / line.smallest_run);
    changes[index].factor = std::abs(factor - 1.0) * line.largest <= kSmallestChange ? 1.0 : factor;
  }
  // The gap is the same between all lines: a share of their average height, the capitals'.
  double heights = 0.0;
  int lettered = 0;
  for (std::size_t index = 0; index < changes.size(); ++index) {
    if (measured.lines[index].lettered) {
      heights += measured.lines[index].cap * changes[index].factor;
      ++lettered;
    }
  }
  const double gap = lettered > 0 ? fit.line_gap * heights / lettered : 0.0;
  double below = 0.0;  // what the line before reaches under its baseline
  for (std::size_t index = 0; index < changes.size(); ++index) {
    const auto& line = measured.lines[index];
    auto& change = changes[index];
    const double above = std::max(line.cap, line.lettered ? -line.ink.top() : 0.0) * change.factor;
    change.leading = std::max(1.0, below + above + gap);
    below = line.lettered ? std::max(0.0, line.ink.bottom()) * change.factor : 0.0;

    if (!line.lettered) {
      continue;
    }
    // Where the letters stand. The margins put their ink there, whatever bearings the first and last letter
    // have; the other side has room to spare.
    const double ink_width = line.ink.width() * change.factor;
    const double room = std::max(kSmallestLineRoom, kLineRoomShare * width) +
                        std::max(0.0, line.text_right - line.ink.right()) * change.factor;
    switch (line.side) {
      case Side::Left:
        change.left_margin = -change.factor * (line.ink.left() - line.left_margin);
        change.right_margin = -room;
        break;
      case Side::Right:
        change.right_margin = -change.factor * ((width - line.right_margin) - line.ink.right());
        change.left_margin = -room - std::max(0.0, ink_width - width);
        break;
      case Side::Center: {
        const double center = (line.left_margin + width - line.right_margin) / 2.0;
        const double shift = -change.factor * (line.ink.center().x() - center);
        const double both = -room - std::max(0.0, ink_width - width) / 2.0;
        change.left_margin = both + shift;
        change.right_margin = both - shift;
        break;
      }
    }
  }
  return changes;
}

bool apply_line_changes(QTextDocument& document, const Measurement& measured, const std::vector<LineChange>& changes,
                        double pixel) {
  bool changed = false;
  std::size_t index = 0;
  for (auto block = document.begin(); block.isValid() && index < changes.size(); block = block.next(), ++index) {
    const auto& change = changes[index];
    const auto& line = measured.lines[index];
    auto stretches = paragraph_stretches(block);
    for (std::size_t at = 0; at < stretches.size(); ++at) {
      auto& stretch = stretches[at];
      bool stretch_changed = false;
      if (stretch.text.isEmpty() && at > 0) {
        // The break of a line with letters goes with the last of them.
        const auto& last = stretches[at - 1].format;
        if (std::abs(character_format_size_basis(stretch.format) - character_format_size_basis(last)) <= 1e-9 &&
            stretch.format.property(kTextLeadingFormatProperty) == last.property(kTextLeadingFormatProperty)) {
          continue;
        }
        stretch.format = last;
        stretch_changed = true;
      } else {
        if (change.factor != 1.0) {
          stretch_changed = scale_text_char_format(stretch.format, change.factor);
        }
        const auto leading = change.leading * pixel;
        if (stretch.format.property(kTextAutoLeadingFormatProperty).toBool() ||
            std::abs(stretch.format.property(kTextLeadingFormatProperty).toDouble() - leading) > kSmallestChange * pixel) {
          stretch.format.clearProperty(kTextAutoLeadingFormatProperty);
          stretch.format.setProperty(kTextLeadingFormatProperty, leading);
          stretch_changed = true;
        }
      }
      if (stretch_changed) {
        set_format(document, stretch.position, stretch.length, stretch.format);
        changed = true;
      }
    }
    auto format = block.blockFormat();
    const auto left = line.lettered ? change.left_margin * pixel : 0.0;
    const auto right = line.lettered ? change.right_margin * pixel : 0.0;
    if (std::abs(format.leftMargin() - left) > kSmallestChange * pixel ||
        std::abs(format.rightMargin() - right) > kSmallestChange * pixel) {
      format.setLeftMargin(left);
      format.setRightMargin(right);
      QTextCursor(block).setBlockFormat(format);
      changed = true;
    }
  }
  return changed;
}

}  // namespace

TextFitOutcome fit_text_document_lines(QTextDocument& document, const TextFitContext& context) {
  TextFitOutcome outcome;
  const auto fit = text_document_fit_lines(document);
  if (!fit.has_value() || !fit->on) {
    return outcome;
  }
  const auto zoom = context.zoom > 0.0 ? context.zoom : 1.0;
  const auto layout_scale = context.layout_scale > 0.01 ? context.layout_scale : 1.0;
  QTextCursor step(&document);
  step.beginEditBlock();
  outcome.changed = make_lines_paragraphs(document);
  outcome.changed = settle_sizes_in_lines(document) || outcome.changed;
  outcome.changed = apply_word_gap(document, fit->word_gap) || outcome.changed;
  // One pass sizes every line, as its parts all grow alike. Faux bold's stroke does not (its pen stops growing
  // at a pixel), nor do sizes that end up rounded, so what came out is measured again.
  constexpr int kPasses = 6;
  for (int pass = 0; pass < kPasses; ++pass) {
    const auto units = copy_text_document_formats(document);
    scale_document_font_sizes(*units, 1.0 / zoom);
    state_font_kerning_before_manual_letters(*units, false);
    const auto measured = measure_lines(*units, context, *fit);
    if (std::none_of(measured.lines.begin(), measured.lines.end(), [](const auto& line) { return line.lettered; })) {
      break;
    }
    const auto& last = measured.lines.back();
    outcome.box_height = std::max(
        kMinimumTextBoxDocumentSize,
        static_cast<int>(std::ceil(last.baseline + std::max(last.descent, last.lettered ? last.ink.bottom() : 0.0))));
    if (pass + 1 == kPasses ||
        !apply_line_changes(document, measured, line_changes(measured, context.settings.box_width, *fit),
                            zoom / layout_scale)) {
      break;
    }
    outcome.changed = true;
  }
  step.endEditBlock();
  return outcome;
}

void mark_text_document_word_gaps(QTextDocument& document) {
  const auto fit = text_document_fit_lines(document);
  if (!fit.has_value() || std::abs(fit->word_gap - 1.0) <= 1e-6) {
    return;
  }
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto stretches = letter_and_gap_stretches(block);
    for (std::size_t index = 0; index < stretches.size(); ++index) {
      auto format = stretches[index].format;
      const auto letters = is_gap(stretches[index].text.front()) ? letter_scale_beside(stretches, index) : std::nullopt;
      if (letters.has_value() && std::abs(*letters - horizontal_scale(format)) > 1e-6) {
        format.setProperty(kTextFitLetterScaleFormatProperty, *letters);
        set_format(document, stretches[index].position, stretches[index].length, format);
      }
    }
  }
}

void restore_letters_typed_after_word_gaps(QTextDocument& document) {
  QTextCursor step(&document);
  step.beginEditBlock();
  restore_letter_scales(document);
  step.endEditBlock();
}

std::optional<FittedText> fit_text_runs(const TextToolSettings& settings, QColor color, const QString& rich_text_runs,
                                        const QString& paragraph_runs, const TextFitLines& fit) {
  QTextDocument document;
  document.setUndoRedoEnabled(false);
  document.setDocumentMargin(0);
  const auto font =
      render_text_font_for_display_family(settings.family, settings.size, settings.bold, settings.italic, settings.anti_alias);
  document.setDefaultFont(font);
  document.setPlainText(settings.text);
  apply_patchy_text_runs_to_document(document, rich_text_runs, font, color, 1.0, settings.anti_alias);
  apply_paragraph_runs_to_document(document, paragraph_runs);
  set_text_document_fit_lines(document, fit);
  const auto outcome = fit_text_document_lines(document, TextFitContext{settings, color});
  if (outcome.box_height <= 0) {
    return std::nullopt;
  }
  FittedText result;
  result.text = text_of_document(document);
  auto fallback = settings;
  fallback.text = result.text;
  result.rich_text_runs = rich_text_runs_from_document(document, fallback, color);
  result.paragraph_runs = paragraph_runs_from_document(document);
  result.box_height = outcome.box_height;
  return result;
}

QRectF text_runs_letters_rect(const TextToolSettings& settings, QColor color, std::int32_t max_width,
                              const QString& rich_text_runs, const QString& paragraph_runs) {
  return text_plan_outline_rect(build_text_render_plan(settings, color, max_width, paragraph_runs, rich_text_runs,
                                                       std::nullopt, 1.0, QTransform(), 1.0));
}

}  // namespace patchy::ui
