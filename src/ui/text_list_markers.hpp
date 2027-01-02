#pragma once

// The markers of bullets and numbering (docs/text-lists.md) in a render document.
//
// A paragraph's list is a setting of its block (text_list_of_block, a token of
// kTextBlockPhotoshopSettingsProperty), in the editor's document and in a render document alike. Only
// apply_list_markers_to_document, a pass of build_text_render_document, turns it into something to
// draw: it counts the items, measures the markers, moves each item's text to the right of them through
// the block's margins and leaves the marker and its distance from the text in block properties. The
// text itself never holds a marker.
//
// Whoever draws or measures a line asks list_marker_on_line for the marker in front of it. Vertical
// text has its own cells for it (VerticalTextColumn::marker_cells).

#include "core/text_lists.hpp"

#include <QGlyphRun>
#include <QList>
#include <QString>
#include <QTextCharFormat>
#include <QTextFormat>  // QTextBlockFormat too

#include <optional>

class QTextBlock;
class QTextDocument;
class QTextLayout;
class QTextLine;

namespace patchy::ui {

// Render documents only, on the blocks of list items: the marker as drawn ("12."), how far before the
// first line's text it starts, and how far the list moves the paragraph's text.
inline constexpr int kTextBlockListMarkerProperty = QTextFormat::UserProperty + 68;
inline constexpr int kTextBlockListMarkerDistanceProperty = QTextFormat::UserProperty + 69;
inline constexpr int kTextBlockListTextOffsetProperty = QTextFormat::UserProperty + 70;
// The block's own left and right margins (QPointF), which the list moved.
inline constexpr int kTextBlockListOwnMarginsProperty = QTextFormat::UserProperty + 71;

[[nodiscard]] TextList text_list_of_block(const QTextBlockFormat& format);
// Changes the list alone: the other kept paragraph settings stay as they are.
void set_text_list_of_block(QTextBlockFormat& format, TextList list);

// After letters were put in at [start, end): each line break among them began a paragraph with the format
// of the one it stands in, and a start number belongs to one item. It stays with the first of them.
void keep_list_start_with_first_paragraph(QTextDocument& document, int start, int end);

// The start numbers of the paragraphs [start, end] touches, as the Paragraph panel shows them.
struct ListStartReading {
  bool numbered{false};  // one of them is a numbered item
  int first{0};          // the start number of the first such item, the one a typed number goes to
  bool any{false};       // one of them has a start number
};
[[nodiscard]] ListStartReading list_start_reading(const QTextDocument& document, int start, int end);

// toPlainText, except that a line break inside a list item (Shift+Return) stays one (kTextListLineBreak).
// In any other paragraph it starts the next paragraph. Every character keeps its position.
[[nodiscard]] QString text_of_document(const QTextDocument& document);

// Whether any paragraph is a list item, in either kind of document.
[[nodiscard]] bool text_document_has_list(const QTextDocument& document);

// The block's format with the margins the user set, in either kind of document: what the Paragraph
// panel shows.
[[nodiscard]] QTextBlockFormat own_paragraph_format(const QTextBlock& block);

enum class TextListFlow { Point, Frame, Vertical };

// `scale` is what the document's sizes are multiplied by (build_text_render_document's layout_scale).
// A document without list items is left alone.
void apply_list_markers_to_document(QTextDocument& document, double scale, TextListFlow flow);

// The marker of a list item's block, empty for any other.
[[nodiscard]] QString list_marker_text(const QTextBlock& block);
[[nodiscard]] double list_marker_distance(const QTextBlock& block);
[[nodiscard]] double list_text_offset(const QTextBlock& block);
[[nodiscard]] bool document_has_list_markers(const QTextDocument& document);

// How a block's marker is drawn: as its first letter, or as its paragraph mark when it has none, but
// with no underline, strikethrough, tracking, capitals or OpenType features (Photoshop 28 captures,
// docs/txt2-lists.md).
[[nodiscard]] QTextCharFormat list_marker_format(const QTextBlock& block);
// Lays the marker out as one line.
void lay_out_list_marker(QTextLayout& layout, bool right_to_left);

struct ListMarkerLine {
  QList<QGlyphRun> runs;  // in the block's coordinates, like QTextLine::glyphRuns of `line`
  QTextCharFormat format;
  double left{0.0};
  double advance{0.0};
};

// The marker in front of `line`: none unless it is the first line of a list item.
[[nodiscard]] std::optional<ListMarkerLine> list_marker_on_line(const QTextBlock& block, const QTextLine& line);

}  // namespace patchy::ui
