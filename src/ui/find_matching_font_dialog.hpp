#pragma once

// Type > Find Matching Font... (GitHub issue 844, docs/font-matching.md): the user types what one
// selected line of raster text says, Patchy ranks the installed fonts by how closely each one's
// rendering of that text matches the selection, and a pick sets the Type tool's font and size.
// Create Text Layer also starts a text layer over the line in the picked font: with the text the
// user typed, or empty and open for typing when Read Text filled the field (FindMatchingFontLayer).
// The text field can be filled by text recognition, only when the user presses Read Text. With the
// optional Google Fonts index (ui/open_font_index.hpp) it also ranks fonts that are not installed.

#include "ui/font_matcher.hpp"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QString>

#include <functional>
#include <optional>

class QWidget;

namespace patchy::ui {

struct FindMatchingFontContext {
  QImage all_layers;    // the selection's pixels as composited
  QImage active_layer;  // the same area of the active layer alone (null without one)
  // Reads the text in an image with the user's recognition engine and language, as they are
  // stored when Read Text is pressed. Returns the text one row to a line (a row an engine
  // reported in pieces already joined: ocr::texts_by_row), or empty with `error` set. Unset:
  // the caller has no text recognition, and Read Text stays off.
  std::function<QString(const QImage&, QString* error)> read_text;
  // Why Read Text cannot run right now, for its tooltip; empty when it can. Asked when the
  // dialog opens and again after the settings below were shown.
  std::function<QString()> read_text_problem;
  // Shows the engine and language choice every text recognition dialog shares, with its
  // download of the PP-OCR models, and stores what the user picks. Returns a line that says
  // what Read Text now uses, or empty when nothing was chosen. Its button stays on when no
  // engine can run: it is how the user gets one. Unset: no button.
  std::function<QString(QWidget* parent)> read_text_settings;
  // Pixel size to points in the document's resolution.
  std::function<double(int)> points_for_pixels;
  // Offers the download of one Google Fonts family and returns the name Patchy lists it under, or
  // an empty one when it was not added.
  // Unset: the dialog has no Google Fonts search.
  std::function<QString(QWidget* parent, const QString& family)> add_open_font;
  // The Type tool's anti-aliasing: Create Text Layer measures a line as the layer will draw it.
  int text_anti_alias = 3;
};

// Data roles of a row of the result list (`findMatchingFontResultList`): the part of the typed
// line the row draws, and whether that is only its first words (the line was too long to read at
// the row's height). The fonts are always compared on the whole line.
inline constexpr int kFindMatchingFontShownTextRole = Qt::UserRole + 2;
inline constexpr int kFindMatchingFontCutRole = Qt::UserRole + 3;

// What Create Text Layer asks for (docs/font-matching.md, "Create Text Layer"). The binding rule
// (docs/legal-constraints-scanning.md, "Font matching"): text that Read Text filled in never
// leaves the dialog. `text` is only ever what the user typed into the field; when the field was
// filled by Read Text, edited or not, it is empty and the caller opens an empty text layer for
// the user to type in.
struct FindMatchingFontLayer {
  QString text;                // the user's own typing; empty: start an empty layer in edit mode
  bool text_was_read = false;  // the field held text from Read Text
  // In the selection's pixels: where the text origin of a line in the picked face goes (the point
  // a Type tool click gives new point text) so its ink starts where the selected line's ink starts.
  QPoint origin;
  QString style;          // the picked style as the family lists it; empty for Regular
  QColor color;           // the lettering's colour, a plain average of the selected line's ink
  double tracking = 0.0;  // the row's letter spacing, as a fraction of the size
};

struct FindMatchingFontChoice {
  QString family;
  QString style;
  int pixel_size = 0;
  bool open_font = false;  // from Google Fonts: `style` is named as the index names it
  // Set by Create Text Layer; unset for Use Font.
  std::optional<FindMatchingFontLayer> layer;
};

// The one-time download of the Google Fonts list (ui/open_font_index.hpp) with its progress window.
// False with a translated `error`, empty when cancelled.
bool download_open_font_index(QWidget* parent, QString& error);

// Shows the dialog. Unset when closed without picking a font.
[[nodiscard]] std::optional<FindMatchingFontChoice> request_find_matching_font(QWidget* parent,
                                                                               const FindMatchingFontContext& context);

}  // namespace patchy::ui
