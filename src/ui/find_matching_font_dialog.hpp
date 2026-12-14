#pragma once

// Type > Find Matching Font... (GitHub issue 844, docs/font-matching.md): the user types what one
// selected line of raster text says, Patchy ranks the installed fonts by how closely each one's
// rendering of that text matches the selection, and a pick sets the Type tool's font and size.
// The text field can be filled by text recognition, only when the user presses Read Text.

#include "ui/font_matcher.hpp"

#include <QImage>
#include <QString>

#include <functional>
#include <optional>

class QWidget;

namespace patchy::ui {

struct FindMatchingFontContext {
  QImage all_layers;    // the selection's pixels as composited
  QImage active_layer;  // the same area of the active layer alone (null without one)
  // Reads the text in an image with the user's recognition engine; unset when no engine can
  // run. Returns the text, or empty with `error` set.
  std::function<QString(const QImage&, QString* error)> read_text;
  QString read_text_unavailable;  // why Read Text is off, for its tooltip
  // Pixel size to points in the document's resolution.
  std::function<double(int)> points_for_pixels;
};

struct FindMatchingFontChoice {
  QString family;
  QString style;
  int pixel_size = 0;
};

// Shows the dialog. Unset when closed without picking a font.
[[nodiscard]] std::optional<FindMatchingFontChoice> request_find_matching_font(QWidget* parent,
                                                                               const FindMatchingFontContext& context);

}  // namespace patchy::ui
