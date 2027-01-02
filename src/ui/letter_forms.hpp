#pragma once

// The forms of one letter in its font (docs/glyphs-panel.md, "Other forms"; GitHub issue 900): the glyph
// text is drawn with by itself, and the ones the font's features give for that letter alone.

#include "psd/psd_text_runs.hpp"
#include "ui/glyph_grid.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace patchy::ui {

// The one character selected in the text being edited, and what its font draws for it now.
struct SelectedLetter {
  char32_t letter{0};  // 0: nothing, or more than one character, is selected
  QString family;
  QString style;  // empty: Regular
  std::optional<psd::PsdPickedGlyph> picked;
  std::uint32_t stylistic_sets{0};
  friend bool operator==(const SelectedLetter&, const SelectedLetter&) = default;
};

struct LetterForms {
  quint32 ordinary{0};
  std::vector<psd::PsdPickedGlyph> others;  // by glyph number, each once
};
// Only forms that shaping the letter by itself gives with the feature named in them, so that a pick always
// draws what its cell shows.
[[nodiscard]] LetterForms letter_forms(const GlyphFace& face, char32_t letter);

// The glyph the letter is drawn with as it is selected; 0 when it is not one glyph.
[[nodiscard]] quint32 selected_letter_glyph(const GlyphFace& face, const SelectedLetter& letter);

}  // namespace patchy::ui
