#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace patchy {

// Bullets and numbering (docs/text-lists.md). A paragraph carries a list style and a level; its marker
// is made from those two and never stands in the text. The values are the order of Photoshop's list
// styles, and their names (text_list_style_name) are in files and in the scripting API: append only,
// never rename.
enum class TextListStyle {
  None = -1,
  Number = 0,      // 1.
  UpperAlpha = 1,  // A.
  LowerAlpha = 2,  // a.
  UpperRoman = 3,  // I.
  LowerRoman = 4,  // i.
  Bullet = 5,
  Dash = 6,
  Circle = 7,
  Square = 8,
  Number01 = 9,    // 01.
  Number001 = 10,  // 001.
};

inline constexpr int kTextListStyleCount = 11;
// Levels 0 to 8; Photoshop keeps no deeper one.
inline constexpr int kTextListLevelCount = 9;
// The largest start number (TextList::start); 1 is the smallest.
inline constexpr int kTextListLargestStart = 9999;

// The gap Photoshop leaves between the widest marker of a level and its text, in the text's own pixels:
// the same at every font size and resolution (docs/txt2-lists.md).
inline constexpr double kTextListMarkerGap = 18.0;

// A line break inside a list item (Shift+Return): U+2028 in the text, where every other line break is
// '\n'. What follows it is the same item, so it gets no marker and no number.
inline constexpr std::string_view kTextListLineBreak = "\xE2\x80\xA8";

struct TextList {
  TextListStyle style{TextListStyle::None};
  int level{0};
  // The number the user typed for this item, 0 for none: the item has it whatever stands above, and the
  // items after it count on from it (docs/text-lists.md, "Start numbers"). Only the user's own entry sets
  // it. Never worked out from other items or from a file, nor changed when they change
  // (docs/legal-constraints-interface.md, "Bullets and numbering").
  int start{0};

  [[nodiscard]] bool none() const noexcept { return style == TextListStyle::None; }
  [[nodiscard]] bool operator==(const TextList&) const = default;
};

// "number", "upperAlpha", "lowerAlpha", "upperRoman", "lowerRoman", "bullet", "dash", "circle", "square",
// "number01", "number001", and "none".
[[nodiscard]] std::string_view text_list_style_name(TextListStyle style) noexcept;
[[nodiscard]] std::optional<TextListStyle> text_list_style_from_name(std::string_view name) noexcept;
// None for a number that names no style.
[[nodiscard]] TextListStyle text_list_style_from_index(long long index) noexcept;

[[nodiscard]] bool text_list_style_is_numbered(TextListStyle style) noexcept;

// With the level and the start number in their ranges, and neither where there is none to have: no
// start number on a bullet, nothing at all without a style.
[[nodiscard]] TextList normalized_text_list(TextList list) noexcept;

// The list a mark typed at the start of a paragraph begins: "-", "*", "1." and a few more, a fixed table
// of whole marks. Only a first value is one, and "A." and "I." are not: a name begins with them as often
// (docs/text-lists.md, "Lists from typed marks"). Never for text that was not just typed
// (docs/legal-constraints-interface.md, "Bullets and numbering").
[[nodiscard]] std::optional<TextListStyle> text_list_style_for_typed_mark(std::string_view mark) noexcept;

// The marker (UTF-8) of item `number` (1 is the first). Each style has its own row of kinds over the
// levels, as Photoshop draws them: a Number list goes 1. A. I. a. i. 1) A) I) a).
[[nodiscard]] std::string text_list_marker(TextList list, int number);

// Counts a text's paragraphs from the top (docs/legal-constraints-interface.md, "Bullets and
// numbering"): an item is one paragraph, and no number goes on past a paragraph without one. So a
// paragraph without a list ends every count, and a bullet the counts at its level and deeper. Items of
// another style or a deeper level in between leave a count alone, and a shallower item of the same
// style starts its deeper levels again. An item's own start number takes the place of its count.
class TextListCounter {
 public:
  // The number of the next paragraph: 1 and up, or 0 for a bullet or no list.
  int next(TextList list) noexcept;

 private:
  std::array<std::array<int, kTextListLevelCount>, kTextListStyleCount> counts_{};
};

}  // namespace patchy
