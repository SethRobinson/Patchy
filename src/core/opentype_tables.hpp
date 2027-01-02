#pragma once

// Reads two tables of an OpenType font file, from the published specification: which characters a face
// has glyphs for (`cmap`), and the other glyphs it lists for one glyph (`GSUB`). A font file is anyone's
// data: every offset is checked, and a damaged table gives what could be read of it.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy {

struct FontCharacter {
  char32_t code{0};
  std::uint32_t glyph{0};
  friend bool operator==(const FontCharacter&, const FontCharacter&) = default;
};

// Every character the face has a glyph for, in code order, each once. `glyph_count` (the `maxp` table's;
// 0 when unknown) leaves out entries past the last glyph. Of the subtables in `cmap` the same one is read
// as by the shaping engine: full Unicode first, then the basic plane, then a symbol font's own codes
// (U+F000 and up).
[[nodiscard]] std::vector<FontCharacter> font_characters(std::span<const std::uint8_t> cmap,
                                                         std::uint32_t glyph_count = 0);

// The number of glyphs the `maxp` table names; 0 when it cannot be read.
[[nodiscard]] std::uint32_t font_glyph_count(std::span<const std::uint8_t> maxp) noexcept;

// One way from a glyph to another form of it: the feature, and which of its choices (1 is the first, the
// value an OpenType feature setting takes).
struct GlyphFormStep {
  std::string feature;
  std::uint32_t choice{1};
  friend bool operator==(const GlyphFormStep&, const GlyphFormStep&) = default;
};
struct GlyphForm {
  std::uint32_t glyph{0};
  std::vector<GlyphFormStep> steps;  // never empty; "aalt" first, then by name and choice
  friend bool operator==(const GlyphForm&, const GlyphForm&) = default;
};

// The other glyphs the font gives for `glyph` alone, by glyph number, each once: what its one-for-one
// substitutions (lookup types 1 and 3) lead to straight from `glyph`, in the features a person chooses
// (font_feature_offers_forms). Ligatures and forms that depend on the letters around are not in it.
[[nodiscard]] std::vector<GlyphForm> font_glyph_forms(std::span<const std::uint8_t> gsub, std::uint32_t glyph);

// Features whose substitutions are another form of the same character to choose (aalt, salt, ss01, sups,
// trad and the like), not ones the shaping engine uses by itself (init, locl, ccmp and the like).
[[nodiscard]] bool font_feature_offers_forms(std::string_view tag) noexcept;

}  // namespace patchy
