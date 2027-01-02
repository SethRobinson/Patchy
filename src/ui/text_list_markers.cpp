#include "ui/text_list_markers.hpp"

#include "psd/psd_text_runs.hpp"
#include "ui/text_layout.hpp"

#include <QFont>
#include <QPointF>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextLine>
#include <QTextOption>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace patchy::ui {
namespace {

// What a marker takes of the line, or of the column: one em a letter there, as it stands upright.
double marker_advance(const QString& marker, const QTextCharFormat& format, TextListFlow flow, bool right_to_left) {
  if (flow == TextListFlow::Vertical) {
    return vertical_marker_cell_advance(format) * static_cast<double>(marker.size());
  }
  QTextLayout layout(marker, format.font());
  lay_out_list_marker(layout, right_to_left);
  return layout.lineCount() > 0 ? layout.lineAt(0).horizontalAdvance() : 0.0;
}

}  // namespace

TextList text_list_of_block(const QTextBlockFormat& format) {
  const auto settings = format.property(kTextBlockPhotoshopSettingsProperty).toString();
  if (!settings.contains(QLatin1String("list:"))) {
    return {};
  }
  psd::PsdTextParagraphRun run;
  psd::parse_paragraph_run_settings(settings.toStdString(), run);
  return run.list;
}

void set_text_list_of_block(QTextBlockFormat& format, TextList list) {
  psd::PsdTextParagraphRun run;
  psd::parse_paragraph_run_settings(format.property(kTextBlockPhotoshopSettingsProperty).toString().toStdString(), run);
  run.list = normalized_text_list(list);
  const auto tokens = psd::serialize_paragraph_run_settings(run);
  if (tokens == "-") {
    format.clearProperty(kTextBlockPhotoshopSettingsProperty);
  } else {
    format.setProperty(kTextBlockPhotoshopSettingsProperty, QString::fromStdString(tokens));
  }
}

void keep_list_start_with_first_paragraph(QTextDocument& document, int start, int end) {
  for (auto block = document.findBlock(start).next(); block.isValid() && block.position() <= end; block = block.next()) {
    auto format = block.blockFormat();
    if (auto list = text_list_of_block(format); list.start > 0) {
      list.start = 0;
      set_text_list_of_block(format, list);
      QTextCursor(block).setBlockFormat(format);
    }
  }
}

ListStartReading list_start_reading(const QTextDocument& document, int start, int end) {
  ListStartReading reading;
  for (auto block = document.findBlock(start); block.isValid() && block.position() <= end; block = block.next()) {
    const auto list = text_list_of_block(block.blockFormat());
    if (text_list_style_is_numbered(list.style)) {
      reading.first = reading.numbered ? reading.first : list.start;
      reading.numbered = true;
      reading.any = reading.any || list.start > 0;
    }
  }
  return reading;
}

QString text_of_document(const QTextDocument& document) {
  auto text = document.toPlainText();
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    if (text_list_of_block(block.blockFormat()).none()) {
      continue;
    }
    const auto letters = block.text();
    for (auto at = letters.indexOf(QChar::LineSeparator); at >= 0; at = letters.indexOf(QChar::LineSeparator, at + 1)) {
      if (const auto position = block.position() + at; position < text.size()) {
        text[position] = QChar::LineSeparator;
      }
    }
  }
  return text;
}

bool text_document_has_list(const QTextDocument& document) {
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    if (!text_list_of_block(block.blockFormat()).none()) {
      return true;
    }
  }
  return false;
}

QTextBlockFormat own_paragraph_format(const QTextBlock& block) {
  auto format = block.blockFormat();
  if (format.hasProperty(kTextBlockListOwnMarginsProperty)) {
    const auto margins = format.property(kTextBlockListOwnMarginsProperty).toPointF();
    format.setLeftMargin(margins.x());
    format.setRightMargin(margins.y());
  }
  return format;
}

void apply_list_markers_to_document(QTextDocument& document, double scale, TextListFlow flow) {
  struct Item {
    int position{0};
    TextList list;
    QString marker;
    bool right_to_left{false};
    // Point text has no frame: Photoshop moves a centred or a right-aligned item as far as any other.
    // For the far margin to give way by as much (Qt takes none below zero), every paragraph's is first
    // made wider by the furthest such move.
    bool moves_whole{false};
    double distance{0.0};
    double offset{0.0};
  };
  std::vector<Item> items;
  TextListCounter counter;
  // The widest marker of each level of a style.
  std::array<std::array<double, kTextListLevelCount>, kTextListStyleCount> widest{};
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto list = text_list_of_block(block.blockFormat());
    const auto number = counter.next(list);
    if (list.none()) {
      continue;
    }
    auto marker = QString::fromStdString(text_list_marker(list, number));
    auto& width = widest[static_cast<std::size_t>(list.style)][static_cast<std::size_t>(list.level)];
    const bool right_to_left = block.textDirection() == Qt::RightToLeft;
    width = std::max(width, marker_advance(marker, list_marker_format(block), flow, right_to_left));
    const bool moves_whole =
        flow == TextListFlow::Point && (block.blockFormat().alignment() & (Qt::AlignHCenter | Qt::AlignRight)) != 0;
    items.push_back(Item{block.position(), list, std::move(marker), right_to_left, moves_whole});
  }
  if (items.empty()) {
    return;
  }
  const auto gap = kTextListMarkerGap * (std::isfinite(scale) && scale > 0.0 ? scale : 1.0);
  double furthest_left = 0.0;
  double furthest_right = 0.0;
  for (auto& item : items) {
    // A level starts where the text of the level above it does.
    const auto& widths = widest[static_cast<std::size_t>(item.list.style)];
    for (int level = 0; level < item.list.level; ++level) {
      item.offset += widths[static_cast<std::size_t>(level)] + gap;
    }
    item.distance = widths[static_cast<std::size_t>(item.list.level)] + gap;
    item.offset += item.distance;
    if (item.moves_whole) {
      auto& furthest = item.right_to_left ? furthest_left : furthest_right;
      furthest = std::max(furthest, item.offset);
    }
  }
  QTextCursor cursor(&document);
  cursor.beginEditBlock();  // one relayout for the lot
  const auto move_margins = [](QTextBlockFormat& format, double left, double right) {
    if (!format.hasProperty(kTextBlockListOwnMarginsProperty)) {
      format.setProperty(kTextBlockListOwnMarginsProperty, QPointF(format.leftMargin(), format.rightMargin()));
    }
    format.setLeftMargin(format.leftMargin() + left);
    format.setRightMargin(format.rightMargin() + right);
  };
  if (furthest_left > 0.0 || furthest_right > 0.0) {
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
      cursor.setPosition(block.position());
      auto format = cursor.blockFormat();
      move_margins(format, furthest_left, furthest_right);
      cursor.setBlockFormat(format);
    }
  }
  for (const auto& item : items) {
    cursor.setPosition(item.position);
    auto format = cursor.blockFormat();
    format.setProperty(kTextBlockListMarkerProperty, item.marker);
    format.setProperty(kTextBlockListMarkerDistanceProperty, item.distance);
    format.setProperty(kTextBlockListTextOffsetProperty, item.offset);
    if (flow != TextListFlow::Vertical) {
      const auto far_side = item.moves_whole ? -item.offset : 0.0;
      move_margins(format, item.right_to_left ? far_side : item.offset, item.right_to_left ? item.offset : far_side);
    }
    cursor.setBlockFormat(format);
  }
  cursor.endEditBlock();
}

QString list_marker_text(const QTextBlock& block) {
  return block.blockFormat().property(kTextBlockListMarkerProperty).toString();
}

double list_marker_distance(const QTextBlock& block) {
  return block.blockFormat().property(kTextBlockListMarkerDistanceProperty).toDouble();
}

double list_text_offset(const QTextBlock& block) {
  return block.blockFormat().property(kTextBlockListTextOffsetProperty).toDouble();
}

bool document_has_list_markers(const QTextDocument& document) {
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    if (!list_marker_text(block).isEmpty()) {
      return true;
    }
  }
  return false;
}

QTextCharFormat list_marker_format(const QTextBlock& block) {
  auto format = block.charFormat();
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    if (const auto fragment = it.fragment(); fragment.isValid() && fragment.length() > 0) {
      format = fragment.charFormat();
      break;
    }
  }
  auto font = format.font();
  const bool faux_bold = format.property(kTextFauxBoldFormatProperty).toBool();
  const auto size = font.pixelSize() > 0 ? static_cast<double>(font.pixelSize()) : std::max(1.0, font.pointSizeF());
  font.setLetterSpacing(QFont::AbsoluteSpacing, faux_bold ? kFauxBoldAdvanceEmFraction * size : 0.0);
  font.setWordSpacing(0.0);
  font.setCapitalization(QFont::MixedCase);
  font.setUnderline(false);
  font.setStrikeOut(false);
  format.setFont(font);
  for (const int property :
       {kTextTrackingFormatProperty, kTextUnderlineFormatProperty, kTextStrikethroughFormatProperty,
        kTextFontCapsFormatProperty, kTextRenderFeaturesFormatProperty, kTextRenderLanguageFamiliesFormatProperty}) {
    format.clearProperty(property);
  }
  return format;
}

void lay_out_list_marker(QTextLayout& layout, bool right_to_left) {
  QTextOption option;
  option.setWrapMode(QTextOption::NoWrap);
  option.setUseDesignMetrics(true);
  option.setTextDirection(right_to_left ? Qt::RightToLeft : Qt::LeftToRight);
  option.setAlignment(Qt::AlignLeft | Qt::AlignAbsolute);
  layout.setTextOption(option);
  layout.beginLayout();
  (void)layout.createLine();
  layout.endLayout();
}

std::optional<ListMarkerLine> list_marker_on_line(const QTextBlock& block, const QTextLine& line) {
  if (!line.isValid() || line.lineNumber() != 0) {
    return std::nullopt;
  }
  const auto text = list_marker_text(block);
  if (text.isEmpty()) {
    return std::nullopt;
  }
  const bool right_to_left = block.textDirection() == Qt::RightToLeft;
  ListMarkerLine marker;
  marker.format = list_marker_format(block);
  QTextLayout layout(text, marker.format.font());
  lay_out_list_marker(layout, right_to_left);
  if (layout.lineCount() == 0) {
    return std::nullopt;
  }
  const auto marker_line = layout.lineAt(0);
  marker.advance = marker_line.horizontalAdvance();
  const auto text_rect = line.naturalTextRect();
  const auto distance = list_marker_distance(block);
  if (right_to_left) {
    // Qt leaves the spaces at a right-to-left line's end out of the natural width of a stretched line.
    const bool fills_line = std::abs(text_rect.width() - line.width()) < 0.02;
    const auto text_right = text_rect.left() + (fills_line ? line.width() : line.horizontalAdvance());
    marker.left = text_right + distance - marker.advance;
  } else {
    marker.left = text_rect.left() - distance;
  }
  const QPointF offset(marker.left - marker_line.naturalTextRect().left(),
                       line.y() + line.ascent() - (marker_line.y() + marker_line.ascent()));
  marker.runs = marker_line.glyphRuns();
  for (auto& run : marker.runs) {
    auto positions = run.positions();
    for (auto& position : positions) {
      position += offset;
    }
    run.setPositions(positions);
  }
  return marker;
}

}  // namespace patchy::ui
