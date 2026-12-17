#pragma once

// The Google Fonts letter index Find Matching Font can search (GitHub issue 844,
// docs/open-fonts.md, "The index"): its container, its styles, and a line of text composed from a
// style's letter pictures onto the selection's comparison grid. Qt-free; the decompression of the
// blocks and the file belong to src/ui/open_font_index.cpp.
//
// Binding rules (docs/legal-constraints-scanning.md, "Font matching" and "Missing fonts and font
// downloads"): the letters are always composed into the whole typed line first, and only whole
// lines are compared. The index is static: nothing is ever added to it on the user's computer.

#include "core/font_match.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy {

inline constexpr int kFontIndexVersion = 1;
inline constexpr int kFontIndexCharacters = 95;  // printable ASCII, from the space

struct FontIndexBlock {
  std::size_t offset = 0;  // of its packed bytes in the file
  std::size_t packed_size = 0;
  std::size_t raw_size = 0;
};

struct FontIndexHeader {
  int pixels_per_em = 0;
  int families = 0;
  int styles = 0;
  std::string commit;  // of the Google Fonts repository
  std::vector<FontIndexBlock> blocks;
};

// Empty for anything but a whole, sane file of this version.
[[nodiscard]] std::optional<FontIndexHeader> read_font_index_header(std::span<const std::uint8_t> file);

// One style. Its names and pictures point into the raw block, which must outlive it.
struct FontIndexStyle {
  std::string_view family;
  std::string_view name;
  int weight = 400;
  bool italic = false;
  // By character - 32. A missing character's advance is kMissing.
  static constexpr std::int16_t kMissing = -32768;
  std::array<std::int16_t, kFontIndexCharacters> advance{};  // 1/1000 em
  std::array<std::array<std::int16_t, 4>, kFontIndexCharacters> ink{};  // left, top, right, bottom in 1/96 em
  std::array<std::int8_t, kFontIndexCharacters> left{};
  std::array<std::int8_t, kFontIndexCharacters> top{};
  std::array<std::uint8_t, kFontIndexCharacters> width{};
  std::array<std::uint8_t, kFontIndexCharacters> height{};
  std::array<std::uint32_t, kFontIndexCharacters> picture{};  // offset into `pictures`
  std::span<const std::uint8_t> pictures;
  std::span<const std::uint8_t> kern_first;
  std::span<const std::uint8_t> kern_second;
  std::span<const std::uint8_t> kern_value;  // little-endian i16 each
};

// Every style of a raw block; empty when anything in it is out of bounds.
[[nodiscard]] std::vector<FontIndexStyle> read_font_index_block(std::span<const std::uint8_t> raw);

// True when every character of `text` is printable ASCII: only such a line can be composed.
[[nodiscard]] bool font_index_can_compose(std::string_view text);

struct FontIndexMatch {
  double cost = 0.0;
  double tracking = 0.0;       // of the values tried, the best one
  double em_pixels = 0.0;      // the size at which the line's ink is as tall as the selection's
};

// The style's best cost over `trackings` (fractions of the size after every character). Empty when
// the style lacks a character of the text or the line has no ink.
[[nodiscard]] std::optional<FontIndexMatch> score_font_index_style(const FontIndexStyle& style, int pixels_per_em,
                                                                   std::string_view text, const FontMatchTarget& target,
                                                                   const FontMatchSettings& settings,
                                                                   std::span<const double> trackings);

// The line as a picture `height` pixels high, cropped to its ink, for the result list.
[[nodiscard]] std::optional<FontMatchInk> draw_font_index_line(const FontIndexStyle& style, int pixels_per_em,
                                                               std::string_view text, double tracking, int height);

}  // namespace patchy
