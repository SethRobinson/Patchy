#pragma once

// The names and blocks of the Unicode standard, for the Glyphs panel (docs/glyphs-panel.md): Patchy's own
// copy of the list, read on first use. Nothing here knows of a font.

#include <QString>
#include <QStringView>

#include <vector>

namespace patchy::ui {

struct UnicodeBlock {
  char32_t first{0};
  char32_t last{0};
  QString name;  // English, as the standard writes it
};

// The standard's name in capitals ("BLACK STAR"), the rule-made ones of ideographs and Hangul syllables
// too; empty for a code without one (private use, unassigned).
[[nodiscard]] QString unicode_character_name(char32_t code);

// The short name of a space or a format character ("NBSP", "ZWJ"); empty for a code without one.
[[nodiscard]] QString unicode_character_short_name(char32_t code);

// Every block, in code order.
[[nodiscard]] const std::vector<UnicodeBlock>& unicode_blocks();
[[nodiscard]] const UnicodeBlock* unicode_block_of(char32_t code);

// The characters whose name has, for every word of `words`, a word that starts with it ("arr left" finds
// LEFTWARDS ARROW), in code order. Upper and lower case are the same. Empty for no words.
[[nodiscard]] std::vector<char32_t> unicode_characters_named(const QString& words);

// The code a search text writes: "U+2605", "u+2605", "0x2605", "\u2605" and, as it can also be a word,
// four to six hexadecimal digits alone. `only_code` says that it cannot be a word.
struct TypedCharacterCode {
  char32_t code{0};
  bool only_code{false};
};
[[nodiscard]] bool parse_character_code(QStringView text, TypedCharacterCode& typed);

// "U+2605", at least four digits.
[[nodiscard]] QString character_code_text(char32_t code);

}  // namespace patchy::ui
