// The font tables behind the Glyphs panel (GitHub issue 900, docs/glyphs-panel.md): which characters a
// face has, and the other forms it lists for one glyph.
#include "core/opentype_tables.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <vector>

namespace {

using patchy::font_characters;
using patchy::font_glyph_forms;
using patchy::FontCharacter;
using patchy::GlyphForm;
using Bytes = std::vector<std::uint8_t>;

void put16(Bytes& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value >> 8U));
  out.push_back(static_cast<std::uint8_t>(value));
}
void put32(Bytes& out, std::uint32_t value) {
  put16(out, value >> 16U);
  put16(out, value & 0xFFFFU);
}
Bytes words(std::initializer_list<std::uint32_t> values) {
  Bytes out;
  for (const auto value : values) {
    put16(out, value);
  }
  return out;
}

struct Subtable {
  std::uint32_t platform;
  std::uint32_t encoding;
  Bytes bytes;
};
Bytes cmap_of(const std::vector<Subtable>& subtables) {
  Bytes out = words({0, static_cast<std::uint32_t>(subtables.size())});
  auto offset = static_cast<std::uint32_t>(4 + subtables.size() * 8);
  for (const auto& subtable : subtables) {
    put16(out, subtable.platform);
    put16(out, subtable.encoding);
    put32(out, offset);
    offset += static_cast<std::uint32_t>(subtable.bytes.size());
  }
  for (const auto& subtable : subtables) {
    out.insert(out.end(), subtable.bytes.begin(), subtable.bytes.end());
  }
  return out;
}

// A to C by the delta, a and b through the glyph array (b has none), and the closing segment.
Bytes segments() {
  return words({4, 0, 0, 6, 0, 0, 0,                      // format, length, language, 2 * 3 segments, search fields
                0x43, 0x62, 0xFFFF, 0, 0x41, 0x61, 0xFFFF,  // ends, pad, starts
                0x10000 - 0x41 + 5, 0, 1,                 // deltas: A is glyph 5
                0, 4, 0,                                  // ranges: the second reads past the third
                9, 0});
}
Bytes groups(std::uint32_t format, std::initializer_list<std::uint32_t> values) {
  Bytes out = words({format, 0});
  put32(out, 0);
  put32(out, 0);
  put32(out, static_cast<std::uint32_t>(values.size() / 3));
  for (const auto value : values) {
    put32(out, value);
  }
  return out;
}

void opentype_tables_read_every_kind_of_character_map() {
  CHECK(font_characters(cmap_of({{3, 1, segments()}})) ==
        (std::vector<FontCharacter>{{U'A', 5}, {U'B', 6}, {U'C', 7}, {U'a', 9}}));
  // Full Unicode is read before the basic plane, whichever comes first in the font.
  const auto full = groups(12, {0x41, 0x42, 20, 0x1F600, 0x1F601, 30});
  const std::vector<FontCharacter> whole{{U'A', 20}, {U'B', 21}, {0x1F600, 30}, {0x1F601, 31}};
  CHECK(font_characters(cmap_of({{3, 1, segments()}, {3, 10, full}})) == whole);
  CHECK(font_characters(cmap_of({{0, 4, full}, {3, 1, segments()}})) == whole);
  CHECK(font_characters(cmap_of({{3, 10, groups(13, {0x4E00, 0x4E02, 3})}})) ==
        (std::vector<FontCharacter>{{0x4E00, 3}, {0x4E01, 3}, {0x4E02, 3}}));
  // A run of glyph numbers, and the same with 32-bit codes.
  CHECK(font_characters(cmap_of({{0, 3, words({6, 0, 0, 0x30, 3, 4, 0, 6})}})) ==
        (std::vector<FontCharacter>{{U'0', 4}, {U'2', 6}}));
  CHECK(font_characters(cmap_of({{3, 10, words({10, 0, 0, 0, 0, 0, 1, 0xF600, 0, 2, 7, 8})}})) ==
        (std::vector<FontCharacter>{{0x1F600, 7}, {0x1F601, 8}}));
  // A symbol font's own codes, when it has nothing else.
  const auto symbols = words({6, 0, 0, 0xF041, 2, 11, 12});
  CHECK(font_characters(cmap_of({{3, 0, symbols}})) == (std::vector<FontCharacter>{{0xF041, 11}, {0xF042, 12}}));
  CHECK(font_characters(cmap_of({{3, 0, symbols}, {3, 10, full}})) == whole);
  Bytes bytes = words({0, 262, 0});
  bytes.resize(6 + 256, 0);
  bytes[6 + 'Z'] = 17;
  CHECK(font_characters(cmap_of({{0, 0, bytes}})) == (std::vector<FontCharacter>{{U'Z', 17}}));
  // Glyph numbers the face does not have are left out.
  CHECK(patchy::font_glyph_count(words({1, 0, 21})) == 21);
  CHECK(font_characters(cmap_of({{3, 10, full}}), 21) == (std::vector<FontCharacter>{{U'A', 20}}));
}

void put(Bytes& table, std::size_t at, const Bytes& value) {
  if (table.size() < at + value.size()) {
    table.resize(at + value.size(), 0);
  }
  std::copy(value.begin(), value.end(), table.begin() + static_cast<std::ptrdiff_t>(at));
}
Bytes tag(const char* name) { return {name, name + 4}; }

// Four features over glyph 10: "aalt" chooses among 20, 21 and 22; "ss01" gives 21; "sups" gives 30
// through an extension lookup; "locl", which shapes by itself, gives 40.
Bytes substitutions() {
  Bytes table = words({1, 0, 0, 10, 200});
  // The feature list at 10.
  Bytes features = words({4});
  for (std::uint32_t index = 0; index < 4; ++index) {
    const char* const names[] = {"aalt", "locl", "ss01", "sups"};
    const auto name = tag(names[index]);
    features.insert(features.end(), name.begin(), name.end());
    put16(features, 26 + index * 6);
  }
  for (std::uint32_t index = 0; index < 4; ++index) {
    for (const std::uint32_t value : {0U, 1U, index}) {
      put16(features, value);
    }
  }
  put(table, 10, features);
  // The lookup list at 200: alternates, single by list, single by delta, extension.
  put(table, 200, words({4, 20, 60, 100, 140}));
  put(table, 220, words({3, 0, 1, 8, 1, 16, 1, 8, 3, 20, 21, 22, 1, 1, 10}));
  put(table, 260, words({1, 0, 1, 8, 2, 8, 1, 40, 1, 1, 10}));
  put(table, 300, words({1, 0, 1, 8, 1, 6, 11, 2, 1, 10, 10, 0}));
  put(table, 340, words({7, 0, 1, 8, 1, 1, 0, 8, 2, 8, 1, 30, 1, 1, 10}));
  return table;
}

void opentype_tables_list_the_other_forms_of_a_glyph() {
  const auto forms = font_glyph_forms(substitutions(), 10);
  CHECK(forms == (std::vector<GlyphForm>{{20, {{"aalt", 1}}},
                                         {21, {{"aalt", 2}, {"ss01", 1}}},
                                         {22, {{"aalt", 3}}},
                                         {30, {{"sups", 1}}}}));
  CHECK(font_glyph_forms(substitutions(), 11).empty());
  for (const auto* name : {"aalt", "salt", "ss01", "ss20", "cv07", "swsh", "sups", "trad", "nalt", "smcp", "zero"}) {
    CHECK(patchy::font_feature_offers_forms(name));
  }
  // What the shaping engine does by itself, or a letter's neighbours decide.
  for (const auto* name : {"locl", "ccmp", "init", "medi", "fina", "isol", "rlig", "liga", "calt", "vert", "vrt2",
                           "ssab", "cv1", ""}) {
    CHECK(!patchy::font_feature_offers_forms(name));
  }
}

// Any cut or changed byte gives a shorter answer, never a read past the table or an endless list.
void opentype_tables_survive_damage() {
  const auto cmap = cmap_of({{3, 1, segments()}, {3, 10, groups(12, {0x41, 0x42, 20, 0x1F600, 0x1F601, 30})}});
  const auto gsub = substitutions();
  const auto whole = std::span<const std::uint8_t>(cmap);
  for (std::size_t length = 0; length < cmap.size(); ++length) {
    CHECK(font_characters(whole.first(length)).size() <= 4);
  }
  for (std::size_t length = 0; length < gsub.size(); ++length) {
    CHECK(font_glyph_forms(std::span<const std::uint8_t>(gsub).first(length), 10).size() <= 4);
  }
  for (const std::uint8_t value : {std::uint8_t{0}, std::uint8_t{0x7F}, std::uint8_t{0xFF}}) {
    for (std::size_t at = 0; at < gsub.size(); ++at) {
      auto damaged = gsub;
      damaged[at] = value;
      (void)font_glyph_forms(damaged, 10);
    }
    for (std::size_t at = 0; at < 20; ++at) {
      auto damaged = cmap;
      damaged[at] = value;
      (void)font_characters(damaged);
    }
  }
  // Groups that run backward or over each other give each code once.
  const auto over = font_characters(cmap_of({{3, 10, groups(12, {0, 0xFFFFFFFF, 1, 0, 0x10FFFF, 1, 5, 2, 1})}}));
  CHECK(over.size() == 0x110000 - 0x800);
}

Bytes table_of(const std::string& relative, const char* name) {
  const auto path = std::filesystem::path(PATCHY_SOURCE_DIR) / "third_party" / relative;
  std::ifstream in(path, std::ios::binary);
  CHECK(in.good());
  const Bytes font{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  const auto u32 = [&font](std::size_t at) {
    return (std::uint32_t{font[at]} << 24U) | (std::uint32_t{font[at + 1]} << 16U) | (std::uint32_t{font[at + 2]} << 8U) | font[at + 3];
  };
  const std::size_t tables = (std::size_t{font[4]} << 8U) | font[5];
  for (std::size_t index = 0; index < tables; ++index) {
    const auto record = 12 + index * 16;
    if (std::equal(name, name + 4, font.begin() + static_cast<std::ptrdiff_t>(record))) {
      const auto start = font.begin() + u32(record + 8);
      return {start, start + u32(record + 12)};
    }
  }
  return {};
}

// The bundled fonts, against what the fontTools library reads from the same files.
void opentype_tables_match_an_independent_reader() {
  struct Expected {
    const char* file;
    std::size_t characters;
    std::uint64_t digest;
    std::size_t with_forms;
    std::size_t forms;
    std::size_t steps;
  };
  const Expected expected[] = {
      {"fonts-web/carlito/Carlito-Regular.ttf", 2117, 16602187399277043981ULL, 155, 275, 360},
      {"fonts-web/montserrat/Montserrat-Regular.ttf", 1312, 8782948915514592751ULL, 1260, 1751, 3466},
      {"fonts-web/noto_sans_jp/NotoSansJP-Regular.ttf", 16732, 11499882965069763572ULL, 0, 0, 0},
      {"fonts-web/noto_sans/NotoSans-Regular.ttf", 2965, 3379675752247949350ULL, 909, 1144, 2102},
      {"fonts/noto_naskh_arabic/NotoNaskhArabic-Regular.ttf", 1248, 4084504314714984991ULL, 96, 138, 156},
  };
  for (const auto& font : expected) {
    const auto glyphs = patchy::font_glyph_count(table_of(font.file, "maxp"));
    const auto characters = font_characters(table_of(font.file, "cmap"), glyphs);
    std::uint64_t digest = 0;
    for (const auto& character : characters) {
      digest = digest * 31U + std::uint64_t{character.code} * 65537U + character.glyph;
    }
    CHECK(characters.size() == font.characters);
    CHECK(digest == font.digest);
    const auto gsub = table_of(font.file, "GSUB");
    std::size_t with_forms = 0;
    std::size_t forms = 0;
    std::size_t steps = 0;
    for (std::uint32_t glyph = 0; glyph < glyphs; ++glyph) {
      const auto found = font_glyph_forms(gsub, glyph);
      with_forms += found.empty() ? 0 : 1;
      forms += found.size();
      for (const auto& form : found) {
        steps += form.steps.size();
      }
    }
    CHECK(with_forms == font.with_forms);
    CHECK(forms == font.forms);
    CHECK(steps == font.steps);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> opentype_tables_tests() {
  return {
      {"opentype_tables_read_every_kind_of_character_map", opentype_tables_read_every_kind_of_character_map},
      {"opentype_tables_list_the_other_forms_of_a_glyph", opentype_tables_list_the_other_forms_of_a_glyph},
      {"opentype_tables_survive_damage", opentype_tables_survive_damage},
      {"opentype_tables_match_an_independent_reader", opentype_tables_match_an_independent_reader},
  };
}
