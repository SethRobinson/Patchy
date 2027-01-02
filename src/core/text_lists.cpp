#include "core/text_lists.hpp"

#include <algorithm>
#include <utility>

namespace patchy {
namespace {

constexpr std::array<std::string_view, kTextListStyleCount> kStyleNames{
    "number", "upperAlpha", "lowerAlpha", "upperRoman", "lowerRoman", "bullet",
    "dash",   "circle",     "square",     "number01",   "number001",
};

// The first item of each level; the letter or digit in it is the counter.
using LevelRow = std::array<std::string_view, kTextListLevelCount>;
constexpr LevelRow kNumberRow{"1.", "A.", "I.", "a.", "i.", "1)", "A)", "I)", "a)"};
constexpr LevelRow kUpperAlphaRow{"A.", "1.", "a.", "(1)", "(a)", "i.", "A.", "1.", "a."};
constexpr LevelRow kLowerAlphaRow{"a.", "1.", "i.", "a)", "1)", "i)", "(a)", "(1)", "(i)"};
constexpr LevelRow kUpperRomanRow{"I.", "A.", "1.", "a.", "(1)", "(a)", "i.", "I.", "A."};
constexpr LevelRow kLowerRomanRow{"i.", "a.", "i)", "a)", "(i)", "(a)", "i]", "a]", "[i]"};

// The first bullet is the style's own, the other three are shared; a style whose own bullet is among
// them leaves the standard one in its place.
using BulletRow = std::array<std::string_view, 4>;
constexpr std::string_view kBullet = "\xE2\x80\xA2";       // U+2022
constexpr std::string_view kSmallSquare = "\xE2\x96\xAA";  // U+25AA
constexpr std::string_view kCircle = "\xE2\x97\xA6";       // U+25E6
constexpr std::string_view kOpenSquare = "\xE2\x96\xAB";   // U+25AB
constexpr BulletRow kBulletRow{kBullet, kSmallSquare, kCircle, kOpenSquare};
constexpr BulletRow kDashRow{"-", kSmallSquare, kCircle, kOpenSquare};
constexpr BulletRow kCircleRow{kCircle, kSmallSquare, kBullet, kOpenSquare};
constexpr BulletRow kSquareRow{kSmallSquare, kBullet, kCircle, kOpenSquare};

struct TypedMark {
  std::string_view mark;
  TextListStyle style;
};
constexpr std::array<TypedMark, 15> kTypedMarks{{
    {"-", TextListStyle::Dash},
    {"*", TextListStyle::Bullet},
    {kBullet, TextListStyle::Bullet},
    {"1.", TextListStyle::Number},
    {"1)", TextListStyle::Number},
    {"01.", TextListStyle::Number01},
    {"01)", TextListStyle::Number01},
    {"001.", TextListStyle::Number001},
    {"001)", TextListStyle::Number001},
    {"a.", TextListStyle::LowerAlpha},
    {"a)", TextListStyle::LowerAlpha},
    {"A)", TextListStyle::UpperAlpha},
    {"i.", TextListStyle::LowerRoman},
    {"i)", TextListStyle::LowerRoman},
    {"I)", TextListStyle::UpperRoman},
}};

// a to z, then aa, bb, cc: the letter again for every round of the alphabet.
std::string alphabetic(int number, char first) {
  const auto index = number - 1;
  return std::string(static_cast<std::size_t>(std::min(index / 26 + 1, 64)), static_cast<char>(first + index % 26));
}

std::string roman(int number, bool upper) {
  if (number >= 4000) {
    return std::to_string(number);
  }
  constexpr std::array<std::pair<int, std::string_view>, 13> kParts{{{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"},
                                                                    {100, "C"}, {90, "XC"}, {50, "L"}, {40, "XL"},
                                                                    {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}}};
  std::string text;
  for (const auto& [value, letters] : kParts) {
    for (; number >= value; number -= value) {
      text += letters;
    }
  }
  if (!upper) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return static_cast<char>(c - 'A' + 'a'); });
  }
  return text;
}

std::string digits(int number, std::size_t width) {
  auto text = std::to_string(number);
  return text.size() < width ? std::string(width - text.size(), '0') + text : text;
}

const LevelRow& numbered_row(TextListStyle style) {
  switch (style) {
    case TextListStyle::UpperAlpha: return kUpperAlphaRow;
    case TextListStyle::LowerAlpha: return kLowerAlphaRow;
    case TextListStyle::UpperRoman: return kUpperRomanRow;
    case TextListStyle::LowerRoman: return kLowerRomanRow;
    default: return kNumberRow;
  }
}

const BulletRow& bullet_row(TextListStyle style) {
  switch (style) {
    case TextListStyle::Dash: return kDashRow;
    case TextListStyle::Circle: return kCircleRow;
    case TextListStyle::Square: return kSquareRow;
    default: return kBulletRow;
  }
}

std::size_t level_index(int level) noexcept {
  return static_cast<std::size_t>(std::clamp(level, 0, kTextListLevelCount - 1));
}

}  // namespace

std::string_view text_list_style_name(TextListStyle style) noexcept {
  const auto index = static_cast<int>(style);
  return index >= 0 && index < kTextListStyleCount ? kStyleNames[static_cast<std::size_t>(index)] : "none";
}

std::optional<TextListStyle> text_list_style_from_name(std::string_view name) noexcept {
  if (name == "none") {
    return TextListStyle::None;
  }
  const auto found = std::find(kStyleNames.begin(), kStyleNames.end(), name);
  return found != kStyleNames.end() ? std::optional(static_cast<TextListStyle>(found - kStyleNames.begin())) : std::nullopt;
}

TextListStyle text_list_style_from_index(long long index) noexcept {
  return index >= 0 && index < kTextListStyleCount ? static_cast<TextListStyle>(index) : TextListStyle::None;
}

bool text_list_style_is_numbered(TextListStyle style) noexcept {
  return style != TextListStyle::None && style != TextListStyle::Bullet && style != TextListStyle::Dash &&
         style != TextListStyle::Circle && style != TextListStyle::Square;
}

TextList normalized_text_list(TextList list) noexcept {
  if (list.none()) {
    return {};
  }
  list.level = std::clamp(list.level, 0, kTextListLevelCount - 1);
  list.start = text_list_style_is_numbered(list.style) ? std::clamp(list.start, 0, kTextListLargestStart) : 0;
  return list;
}

std::optional<TextListStyle> text_list_style_for_typed_mark(std::string_view mark) noexcept {
  const auto found =
      std::find_if(kTypedMarks.begin(), kTypedMarks.end(), [mark](const TypedMark& entry) { return entry.mark == mark; });
  return found != kTypedMarks.end() ? std::optional(found->style) : std::nullopt;
}

std::string text_list_marker(TextList list, int number) {
  if (list.none()) {
    return {};
  }
  const auto level = level_index(list.level);
  if (!text_list_style_is_numbered(list.style)) {
    return std::string(bullet_row(list.style)[level % 4U]);
  }
  number = std::max(1, number);
  if (level == 0U && list.style == TextListStyle::Number01) {
    return digits(number, 2) + '.';
  }
  if (level == 0U && list.style == TextListStyle::Number001) {
    return digits(number, 3) + '.';
  }
  std::string marker;
  for (const char c : numbered_row(list.style)[level]) {
    switch (c) {
      case '1': marker += std::to_string(number); break;
      case 'A': marker += alphabetic(number, 'A'); break;
      case 'a': marker += alphabetic(number, 'a'); break;
      case 'I': marker += roman(number, true); break;
      case 'i': marker += roman(number, false); break;
      default: marker += c; break;
    }
  }
  return marker;
}

int TextListCounter::next(TextList list) noexcept {
  if (list.none()) {
    counts_ = {};
    return 0;
  }
  const auto level = level_index(list.level);
  if (!text_list_style_is_numbered(list.style)) {
    for (auto& levels : counts_) {
      std::fill(levels.begin() + static_cast<std::ptrdiff_t>(level), levels.end(), 0);
    }
    return 0;
  }
  auto& levels = counts_[static_cast<std::size_t>(list.style)];
  std::fill(levels.begin() + static_cast<std::ptrdiff_t>(level) + 1, levels.end(), 0);
  levels[level] = list.start > 0 ? list.start : levels[level] + 1;
  return levels[level];
}

}  // namespace patchy
