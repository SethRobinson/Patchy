#pragma once

// Find and Replace Text (GitHub issue 804; docs/text-find-replace.md): finding a string in the
// text of a type layer and replacing matches inside a QTextDocument without touching the
// formatting around them. MainWindow drives sessions and undo; this file holds the text work.

#include "core/layer.hpp"

#include <QString>

#include <vector>

class QTextDocument;

namespace patchy {
class Document;
}

namespace patchy::ui {

struct TextFindOptions {
  bool match_case{false};
  bool whole_words{false};
};

// What the Find and Replace Text window shows, kept by MainWindow so it reopens as it was left.
struct FindReplaceTextState {
  QString find;
  QString replacement;
  TextFindOptions options;
  bool selected_layers_only{false};
};

// What a search of several text layers found. A locked layer is one whose text cannot be
// edited; its matches are counted apart and never changed.
struct TextFindCounts {
  int matches{0};
  int layers{0};
  int locked_matches{0};
  int locked_layers{0};
};

// What Replace All changed.
struct TextReplaceCounts {
  int replaced{0};
  int layers{0};
  int locked_layers{0};
  bool cancelled{false};  // the question about missing fonts was: nothing changed
};

// A match in UTF-16 code units, the unit of QString and of QTextCursor positions.
struct TextFindMatch {
  int start{0};
  int length{0};
};

// The matches of `needle` in `text`, in order and never overlapping (the search continues
// after each match). Paragraph and line separators of either side compare equal, whatever
// their spelling (\n, \r, \r\n in the needle, U+2028, U+2029). An empty needle matches
// nothing. With `whole_words`, an end of the match that is a letter, digit, mark or
// underscore must not touch another such character.
[[nodiscard]] std::vector<TextFindMatch> find_text_matches(const QString& text, const QString& needle,
                                                           const TextFindOptions& options);

// The document's text with one QChar per cursor position, so a match's start and length are
// cursor positions.
[[nodiscard]] QString text_document_search_text(const QTextDocument& document);

[[nodiscard]] std::vector<TextFindMatch> find_text_matches(const QTextDocument& document, const QString& needle,
                                                           const TextFindOptions& options);

// Replaces the characters [start, start + length) with `replacement`, typed in the character
// format of the first character replaced; everything outside the range keeps its format, and
// block (paragraph) formats are left alone. An empty replacement deletes the range. One edit
// block, so one step of the document's own undo.
void replace_text_range(QTextDocument& document, int start, int length, const QString& replacement);

// Replaces every match, last first so earlier positions stay valid, as one edit block.
// Returns how many were replaced.
int replace_text_matches(QTextDocument& document, const QString& needle, const QString& replacement,
                         const TextFindOptions& options);

// The text a type layer stores (patchy.text), empty for any other layer.
[[nodiscard]] QString stored_layer_text(const Layer& layer);

// The document's text layers in Layers panel order (top first). With `within`, only the text
// layers among those ids and inside the groups among them.
[[nodiscard]] std::vector<LayerId> text_layers_for_search(const Document& document,
                                                          const std::vector<LayerId>* within = nullptr);

// Whether the layer's text cannot be edited: a lock that covers its pixels (its own or a
// group's), or a preserved text boundary. Such a layer is searched and counted, never changed.
[[nodiscard]] bool text_layer_refuses_text_edits(const Document& document, LayerId id);

// Counts the matches in the stored text of `layers`; nothing is changed.
[[nodiscard]] TextFindCounts count_text_in_layers(const Document& document, const QString& find,
                                                  const TextFindOptions& options,
                                                  const std::vector<LayerId>& layers);

}  // namespace patchy::ui
