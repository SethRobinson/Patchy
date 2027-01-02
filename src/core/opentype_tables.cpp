#include "core/opentype_tables.hpp"

#include "support/byte_order.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace patchy {

namespace {

using Bytes = std::span<const std::uint8_t>;

constexpr char32_t kLastCode = 0x10FFFF;
// A real face has a few dozen forms of a character at most (Yu Mincho has 36 for the digit 1).
constexpr std::size_t kMaximumForms = 4096;

[[nodiscard]] std::optional<std::uint16_t> u16(Bytes bytes, std::size_t offset) noexcept {
  if (offset > bytes.size() || bytes.size() - offset < 2) {
    return std::nullopt;
  }
  return read_u16_be(bytes, offset);
}

[[nodiscard]] std::optional<std::uint32_t> u32(Bytes bytes, std::size_t offset) noexcept {
  if (offset > bytes.size() || bytes.size() - offset < 4) {
    return std::nullopt;
  }
  return read_u32_be(bytes, offset);
}

[[nodiscard]] Bytes tail(Bytes bytes, std::size_t offset) noexcept {
  return offset <= bytes.size() ? bytes.subspan(offset) : Bytes{};
}

class CharacterCollector {
public:
  explicit CharacterCollector(std::uint32_t glyph_count) : glyph_count_(glyph_count) {}

  void add(char32_t code, std::uint32_t glyph) {
    if (glyph == 0 || code > kLastCode || (code >= 0xD800 && code <= 0xDFFF) ||
        (glyph_count_ != 0 && glyph >= glyph_count_)) {
      return;
    }
    found_.push_back({code, glyph});
  }

  [[nodiscard]] std::vector<FontCharacter> take() {
    std::stable_sort(found_.begin(), found_.end(),
                     [](const FontCharacter& a, const FontCharacter& b) { return a.code < b.code; });
    found_.erase(std::unique(found_.begin(), found_.end(),
                             [](const FontCharacter& a, const FontCharacter& b) { return a.code == b.code; }),
                 found_.end());
    return std::move(found_);
  }

private:
  std::uint32_t glyph_count_;
  std::vector<FontCharacter> found_;
};

void read_segments(Bytes table, CharacterCollector& into) {  // format 4
  const auto doubled = u16(table, 6);
  if (!doubled.has_value()) {
    return;
  }
  const std::size_t segments = *doubled / 2U;
  const std::size_t ends = 14;
  const std::size_t starts = ends + segments * 2 + 2;
  const std::size_t deltas = starts + segments * 2;
  const std::size_t ranges = deltas + segments * 2;
  std::uint32_t next = 0;  // segments come in code order: one that goes back is damage, not more characters
  for (std::size_t segment = 0; segment < segments; ++segment) {
    const auto end = u16(table, ends + segment * 2);
    const auto start = u16(table, starts + segment * 2);
    const auto delta = u16(table, deltas + segment * 2);
    const auto range = u16(table, ranges + segment * 2);
    if (!end || !start || !delta || !range) {
      return;
    }
    for (std::uint32_t code = std::max<std::uint32_t>(*start, next); code <= *end; ++code) {
      std::uint32_t glyph = 0;
      if (*range == 0) {
        glyph = (code + *delta) & 0xFFFFU;
      } else {
        const auto place = ranges + segment * 2 + *range + (code - *start) * 2U;
        glyph = u16(table, place).value_or(0);
        glyph = glyph != 0 ? (glyph + *delta) & 0xFFFFU : 0;
      }
      if (code != 0xFFFF) {
        into.add(code, glyph);
      }
    }
    next = std::max<std::uint32_t>(next, *end + 1U);
  }
}

void read_groups(Bytes table, bool same_glyph, CharacterCollector& into) {  // formats 12 and 13
  const auto groups = u32(table, 12);
  if (!groups.has_value()) {
    return;
  }
  const auto count = std::min<std::size_t>(*groups, tail(table, 16).size() / 12);
  std::uint64_t next = 0;
  for (std::size_t group = 0; group < count; ++group) {
    const auto at = 16 + group * 12;
    const std::uint64_t start = read_u32_be(table, at);
    const std::uint64_t end = std::min<std::uint64_t>(read_u32_be(table, at + 4), kLastCode);
    const std::uint64_t glyph = read_u32_be(table, at + 8);
    for (auto code = std::max(start, next); code <= end; ++code) {
      const auto value = same_glyph ? glyph : glyph + (code - start);
      if (value <= 0xFFFFFFU) {
        into.add(static_cast<char32_t>(code), static_cast<std::uint32_t>(value));
      }
    }
    next = std::max(next, end + 1);
  }
}

void read_trimmed(Bytes table, bool wide, CharacterCollector& into) {  // formats 6 and 10
  const std::uint32_t first = wide ? u32(table, 12).value_or(0) : u16(table, 6).value_or(0);
  const std::uint32_t count = wide ? u32(table, 16).value_or(0) : u16(table, 8).value_or(0);
  const std::size_t glyphs = wide ? 20 : 10;
  const auto present = std::min<std::size_t>(count, tail(table, glyphs).size() / 2);
  for (std::size_t index = 0; index < present && first + index <= kLastCode; ++index) {
    into.add(static_cast<char32_t>(first + index), read_u16_be(table, glyphs + index * 2));
  }
}

// How well a subtable serves: the shaping engine's order. 0: none of its.
int subtable_rank(std::uint16_t platform, std::uint16_t encoding) noexcept {
  if (platform == 3 && encoding == 10) return 8;
  if (platform == 0 && encoding == 6) return 7;
  if (platform == 0 && encoding == 4) return 6;
  if (platform == 3 && encoding == 1) return 5;
  if (platform == 0 && encoding <= 3) return 1 + encoding;
  return 0;
}

// The position of `glyph` in a coverage table.
std::optional<std::uint32_t> coverage_index(Bytes coverage, std::uint32_t glyph) noexcept {
  const auto format = u16(coverage, 0);
  const auto count = u16(coverage, 2);
  if (!format || !count) {
    return std::nullopt;
  }
  if (*format == 1) {
    for (std::size_t index = 0; index < *count; ++index) {
      const auto covered = u16(coverage, 4 + index * 2);
      if (!covered.has_value()) {
        break;
      }
      if (*covered == glyph) {
        return static_cast<std::uint32_t>(index);
      }
    }
  } else if (*format == 2) {
    for (std::size_t index = 0; index < *count; ++index) {
      const auto at = 4 + index * 6;
      const auto first = u16(coverage, at);
      const auto last = u16(coverage, at + 2);
      const auto place = u16(coverage, at + 4);
      if (!first || !last || !place) {
        break;
      }
      if (glyph >= *first && glyph <= *last) {
        return *place + (glyph - *first);
      }
    }
  }
  return std::nullopt;
}

// What a one-for-one lookup gives for `glyph`, first choice first; empty when it does not cover it.
std::vector<std::uint32_t> lookup_results(Bytes lookup, std::uint32_t glyph) {
  const auto lookup_type = u16(lookup, 0);
  const auto subtables = u16(lookup, 4);
  if (!lookup_type || !subtables) {
    return {};
  }
  for (std::size_t index = 0; index < *subtables; ++index) {
    const auto offset = u16(lookup, 6 + index * 2);
    if (!offset.has_value()) {
      break;
    }
    auto table = tail(lookup, *offset);
    auto type = *lookup_type;
    if (type == 7) {  // an extension names the real type and a far offset
      const auto real = u16(table, 2);
      const auto far = u32(table, 4);
      if (!real || !far) {
        continue;
      }
      type = *real;
      table = tail(table, *far);
    }
    const auto format = u16(table, 0);
    const auto coverage = u16(table, 2);
    if ((type != 1 && type != 3) || !format || !coverage) {
      continue;
    }
    const auto covered = coverage_index(tail(table, *coverage), glyph);
    if (!covered.has_value()) {
      continue;
    }
    if (type == 1 && *format == 1) {
      if (const auto delta = u16(table, 4); delta.has_value()) {
        return {(glyph + *delta) & 0xFFFFU};
      }
    } else if (type == 1 && *format == 2) {
      const auto count = u16(table, 4);
      const auto result = u16(table, 6 + std::size_t{*covered} * 2);
      if (count && result && *covered < *count) {
        return {*result};
      }
    } else if (type == 3 && *format == 1) {
      const auto count = u16(table, 4);
      const auto set_offset = u16(table, 6 + std::size_t{*covered} * 2);
      if (!count || !set_offset || *covered >= *count) {
        return {};
      }
      const auto set = tail(table, *set_offset);
      std::vector<std::uint32_t> results;
      for (std::size_t choice = 0; choice < u16(set, 0).value_or(0) && choice < kMaximumForms; ++choice) {
        const auto result = u16(set, 2 + choice * 2);
        if (!result.has_value()) {
          break;
        }
        results.push_back(*result);
      }
      return results;
    }
    return {};
  }
  return {};
}

}  // namespace

std::uint32_t font_glyph_count(Bytes maxp) noexcept { return u16(maxp, 4).value_or(0); }

std::vector<FontCharacter> font_characters(Bytes cmap, std::uint32_t glyph_count) {
  CharacterCollector characters(glyph_count);
  const auto tables = u16(cmap, 2).value_or(0);
  Bytes best;
  Bytes symbol;
  int best_rank = 0;
  for (std::size_t index = 0; index < tables; ++index) {
    const auto at = 4 + index * 8;
    const auto platform = u16(cmap, at);
    const auto encoding = u16(cmap, at + 2);
    const auto offset = u32(cmap, at + 4);
    if (!platform || !encoding || !offset) {
      break;
    }
    const auto table = tail(cmap, *offset);
    if (const auto rank = subtable_rank(*platform, *encoding); rank > best_rank && table.size() >= 2) {
      best = table;
      best_rank = rank;
    } else if (*platform == 3 && *encoding == 0) {
      symbol = table;
    }
  }
  const auto table = best_rank > 0 ? best : symbol;
  switch (u16(table, 0).value_or(0xFFFF)) {
    case 0:
      for (std::size_t code = 0; code < 256 && 6 + code < table.size(); ++code) {
        characters.add(static_cast<char32_t>(code), table[6 + code]);
      }
      break;
    case 4: read_segments(table, characters); break;
    case 6: read_trimmed(table, false, characters); break;
    case 10: read_trimmed(table, true, characters); break;
    case 12: read_groups(table, false, characters); break;
    case 13: read_groups(table, true, characters); break;
    default: break;
  }
  return characters.take();
}

bool font_feature_offers_forms(std::string_view tag) noexcept {
  if (tag.size() != 4) {
    return false;
  }
  const auto digit = [](char letter) { return letter >= '0' && letter <= '9'; };
  if ((tag.starts_with("ss") || tag.starts_with("cv")) && digit(tag[2]) && digit(tag[3])) {
    return true;
  }
  static constexpr std::array kFeatures{
      std::string_view("aalt"), std::string_view("c2pc"), std::string_view("c2sc"), std::string_view("case"),
      std::string_view("dnom"), std::string_view("expt"), std::string_view("fwid"), std::string_view("halt"),
      std::string_view("hist"), std::string_view("hkna"), std::string_view("hojo"), std::string_view("hwid"),
      std::string_view("ital"), std::string_view("jp04"), std::string_view("jp78"), std::string_view("jp83"),
      std::string_view("jp90"), std::string_view("lnum"), std::string_view("mgrk"), std::string_view("nalt"),
      std::string_view("nlck"), std::string_view("numr"), std::string_view("onum"), std::string_view("ordn"),
      std::string_view("ornm"), std::string_view("pcap"), std::string_view("pnum"), std::string_view("pwid"),
      std::string_view("qwid"), std::string_view("ruby"), std::string_view("salt"), std::string_view("sinf"),
      std::string_view("smcp"), std::string_view("smpl"), std::string_view("subs"), std::string_view("sups"),
      std::string_view("swsh"), std::string_view("titl"), std::string_view("tnam"), std::string_view("tnum"),
      std::string_view("trad"), std::string_view("twid"), std::string_view("unic"), std::string_view("vkna"),
      std::string_view("zero")};
  return std::find(kFeatures.begin(), kFeatures.end(), tag) != kFeatures.end();
}

std::vector<GlyphForm> font_glyph_forms(Bytes gsub, std::uint32_t glyph) {
  const auto feature_offset = u16(gsub, 6);
  const auto lookup_offset = u16(gsub, 8);
  if (!feature_offset || !lookup_offset) {
    return {};
  }
  const auto features = tail(gsub, *feature_offset);
  const auto lookups = tail(gsub, *lookup_offset);
  const auto lookup_count = u16(lookups, 0).value_or(0);
  std::map<std::uint32_t, std::vector<GlyphFormStep>> found;
  std::size_t steps = 0;
  for (std::size_t index = 0; index < u16(features, 0).value_or(0); ++index) {
    const auto at = 2 + index * 6;
    const auto offset = u16(features, at + 4);
    if (!offset.has_value()) {
      break;
    }
    const std::string tag(reinterpret_cast<const char*>(features.data() + at), 4);
    if (!font_feature_offers_forms(tag)) {
      continue;
    }
    const auto feature = tail(features, *offset);
    for (std::size_t lookup = 0; lookup < u16(feature, 2).value_or(0); ++lookup) {
      const auto number = u16(feature, 4 + lookup * 2);
      if (!number.has_value()) {
        break;
      }
      const auto place = *number < lookup_count ? u16(lookups, 2 + std::size_t{*number} * 2) : std::nullopt;
      if (!place.has_value()) {
        continue;
      }
      const auto results = lookup_results(tail(lookups, *place), glyph);
      for (std::size_t choice = 0; choice < results.size() && steps < kMaximumForms; ++choice) {
        if (results[choice] == glyph || results[choice] == 0) {
          continue;
        }
        GlyphFormStep step{tag, static_cast<std::uint32_t>(choice + 1)};
        auto& known = found[results[choice]];
        if (std::find(known.begin(), known.end(), step) == known.end()) {
          known.push_back(std::move(step));
          ++steps;
        }
      }
    }
  }
  std::vector<GlyphForm> forms;
  forms.reserve(found.size());
  for (auto& [number, known] : found) {
    std::sort(known.begin(), known.end(), [](const GlyphFormStep& a, const GlyphFormStep& b) {
      const bool a_all = a.feature == "aalt";
      const bool b_all = b.feature == "aalt";
      return a_all != b_all ? a_all : std::tie(a.feature, a.choice) < std::tie(b.feature, b.choice);
    });
    forms.push_back({number, std::move(known)});
  }
  return forms;
}

}  // namespace patchy
