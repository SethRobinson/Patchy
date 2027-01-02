#pragma once
// "Fit lines to width" (docs/text-fit-lines.md): every paragraph of a text box is one line, sized so that
// its letters are as wide as the box. The sizes are ordinary run sizes in the document, so everything that
// draws, measures or saves text goes on without knowing about the setting.
//
// docs/legal-constraints-interface.md ("Lines sized to one width") is binding. A line's size comes from its
// own width and the box's width alone: never from another line, from how much of the box the text covers, or
// from a picture. The user makes every line break.
#include "core/text_fit_lines.hpp"
#include "ui/text_document.hpp"

#include <QColor>
#include <QRectF>
#include <QString>
#include <QTextDocument>

#include <cstdint>
#include <optional>

namespace patchy::ui {

// What a document is laid out with. `settings` holds the box and the face of text without one; its text is
// not read.
struct TextFitContext {
  TextToolSettings settings;
  QColor color;
  double zoom{1.0};          // the document's sizes over those of its runs (a session's canvas zoom)
  double layout_scale{1.0};  // document pixels over the sizes of the runs (a Photoshop frame's own scale)
  double metric_scale{1.0};
};

// A change of the setting; what it leaves out stays.
struct TextFitLinesChange {
  std::optional<bool> on{std::nullopt};
  std::optional<double> word_gap{std::nullopt};
  std::optional<double> line_gap{std::nullopt};
  std::optional<int> width{std::nullopt};  // document pixels
};

struct TextFitOutcome {
  bool changed{false};
  int box_height{0};  // document pixels the lines need; 0 when there is no line to fit
};

// Sizes the lines of a document whose setting is on (text_document_fit_lines), in one step of its undo list.
// A second call changes nothing. Forced line breaks become paragraphs and tabs spaces.
TextFitOutcome fit_text_document_lines(QTextDocument& document, const TextFitContext& context);

// A space keeps the letters' own horizontal scale beside the one the word gap gives it. Marks the spaces of a
// document that was just built from stored runs.
void mark_text_document_word_gaps(QTextDocument& document);
// A letter typed after such a space starts with the space's format: it gets the letters' scale back.
void restore_letters_typed_after_word_gaps(QTextDocument& document);

// The same for a layer's stored text. `box_width` is in the units of the runs.
struct FittedText {
  QString text;
  QString rich_text_runs;
  QString paragraph_runs;
  int box_height{0};
};
[[nodiscard]] std::optional<FittedText> fit_text_runs(const TextToolSettings& settings, QColor color,
                                                      const QString& rich_text_runs, const QString& paragraph_runs,
                                                      const TextFitLines& fit);

// How wide the letters of the widest line are, and where the letters start: document pixels from the text's
// origin. Point text takes its width and place from it when the setting goes on. Null without a letter.
[[nodiscard]] QRectF text_runs_letters_rect(const TextToolSettings& settings, QColor color, std::int32_t max_width,
                                            const QString& rich_text_runs, const QString& paragraph_runs);

}  // namespace patchy::ui
