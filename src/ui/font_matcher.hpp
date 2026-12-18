#pragma once

// Find Matching Font (GitHub issue 844, docs/font-matching.md): ranks the installed fonts by how
// closely their rendering of the user's typed text matches one selected line of raster text.
// The scoring is core/font_match.hpp; this file lists the candidate faces, renders each one on
// worker threads and ranks them.
//
// Binding rules (docs/legal-constraints-scanning.md, "Font matching"): the reference is only the
// selected pixels, the text is what the user typed, one whole line, no model of any kind, and it
// runs only when the user or a script asks.

#include "core/font_match.hpp"

#include <QImage>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <optional>
#include <vector>

namespace patchy::ui {

// One face to try: a family QFontDatabase lists and one of its styles.
struct FontMatchFace {
  QString family;
  QString style;
};

// Every installed, bundled and user-added family (private families and the ones that draw no
// letters left out: font_match_family_draws_no_letters) with each of its styles, in the
// database's family order.
[[nodiscard]] std::vector<FontMatchFace> font_match_faces();

struct FontMatchRequest {
  QImage selection;  // the selected pixels (any format; read as straight-alpha RGBA8)
  QString text;      // what the line says, as typed
  std::vector<FontMatchFace> faces;
  // Limits a search of the Google Fonts index (ui/open_font_index.hpp) to these families.
  std::optional<QStringList> open_families;
  // Lists each family of that index once, with its closest style.
  bool one_open_style_per_family = false;
  int max_results = 20;
  patchy::FontMatchSettings settings;
};

struct FontMatchCandidate {
  QString family;
  QString style;
  double cost = 0.0;
  // The pixel size of this face whose ink is as tall as the selection's ink: the whole-line fit.
  double pixel_size = 0.0;
  // The letter spacing (a fraction of the size) that matched best.
  double tracking = 0.0;
  // For a font of the Google Fonts index (ui/open_font_index.hpp), which is not installed: the
  // index block that holds it. -1 for an installed font.
  int open_font_block = -1;

  [[nodiscard]] bool is_open_font() const noexcept { return open_font_block >= 0; }
};

struct FontMatchOutcome {
  std::vector<FontMatchCandidate> candidates;  // best first, at most max_results
  int faces_tried = 0;                         // faces that could draw every typed character
  int faces_skipped = 0;                       // faces missing a typed character
  bool cancelled = false;
  QString error;  // why nothing ran (no ink in the selection, no text)
};

// The letter spacing values tried for each face, as fractions of the font size.
[[nodiscard]] const std::vector<double>& font_match_tracking_values();

// Draws `text` in `face` at `pixel_size` once for each letter spacing in `trackings` (fractions
// of the size, added after every glyph) and returns the coverage of each. Empty when the face
// cannot draw every character of the text. Call it on the GUI thread (font_matcher.cpp says
// why).
[[nodiscard]] std::optional<std::vector<patchy::FontMatchInk>> render_font_match_texts(
    const FontMatchFace& face, const QString& text, int pixel_size, const std::vector<double>& trackings);
// The same for one letter spacing.
[[nodiscard]] std::optional<patchy::FontMatchInk> render_font_match_text(const FontMatchFace& face,
                                                                         const QString& text, int pixel_size,
                                                                         double tracking);

// The part of `text` a result row draws when the whole line is too long to read there: all of
// it when `fits` says so, else its longest run of whole words from the start that fits, and at
// least the first word. For display only: the comparison always uses the whole text.
[[nodiscard]] QString font_match_row_text(const QString& text, const std::function<bool(const QString&)>& fits);

// The selection as the scorer compares it. Empty with a translated `error` when it holds no text.
[[nodiscard]] std::optional<patchy::FontMatchTarget> prepare_font_match_target(const FontMatchRequest& request,
                                                                               QString& error);

// Runs the whole match and returns when every face is scored or `cancel` is set. Call it on the
// GUI thread: the faces draw there, one after another, while worker threads score them.
// `pump` is called every 15 ms or so (the caller turns its event loop there and may set
// `cancel`); `progress(done, total)` may be called from any of the threads.
[[nodiscard]] FontMatchOutcome run_font_match(const FontMatchRequest& request, const std::atomic<bool>& cancel,
                                              const std::function<void(int, int)>& progress = {},
                                              const std::function<void()>& pump = {});

}  // namespace patchy::ui
