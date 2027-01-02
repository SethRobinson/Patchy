// Characters outside the basic plane (emoji, rare ideographs) in PSD type layers: the file stores each as
// two UTF-16 units and counts its text runs in units (desk local-104).
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_dynamic_text.hpp"
#include "psd/psd_io_internal.hpp"
#include "psd/psd_text_engine_block.hpp"
#include "psd/psd_text_runs.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::Document;
using patchy::Layer;
using patchy::psd::DocumentIo;
using patchy::test::single_text_layer_psd;
using patchy::test::solid_rgba;
using patchy::test::utf8_string;

// A font name ending in U+2000B, a rare ideograph.
constexpr std::u16string_view kRareFontName = u"Rare\U0002000B";

// An engine string as Photoshop writes one: a byte order mark, then units whose bytes ( ) \ are escaped.
std::string engine_literal(std::u16string_view units, bool big_endian = true) {
  std::string literal = "(";
  const auto append = [&literal](unsigned byte) {
    if (byte == '(' || byte == ')' || byte == '\\') {
      literal.push_back('\\');
    }
    literal.push_back(static_cast<char>(byte));
  };
  const auto append_unit = [&](char16_t unit) {
    const auto high = static_cast<unsigned>(unit) >> 8U;
    const auto low = static_cast<unsigned>(unit) & 0xFFU;
    append(big_endian ? high : low);
    append(big_endian ? low : high);
  };
  append_unit(0xFEFF);
  for (const auto unit : units) {
    append_unit(unit);
  }
  literal.push_back(')');
  return literal;
}

std::vector<std::uint8_t> bytes_of(std::string_view text) { return {text.begin(), text.end()}; }

struct RunSpec {
  int length{0};
  int size{20};
  const char* rest{""};
  const char* color{"0.0 0.0 0.0"};
};

// One type layer with these runs; the paragraphs are left, then right aligned. Font 1 is kRareFontName.
Document engine_text_document(std::u16string_view text, const std::vector<RunSpec>& runs,
                              const std::vector<int>& paragraphs, bool big_endian) {
  std::string styles;
  std::string lengths;
  for (const auto& run : runs) {
    styles += "<< /StyleSheet << /StyleSheetData << /FontSize " + std::to_string(run.size) +
              " /FillColor << /Type 1 /Values [ 1.0 " + run.color + " ] >> " + run.rest + " >> >> >> ";
    lengths += std::to_string(run.length) + " ";
  }
  std::string sheets;
  std::string paragraph_lengths;
  for (std::size_t index = 0; index < paragraphs.size(); ++index) {
    sheets += "<< /ParagraphSheet << /Properties << /Justification " + std::to_string(index == 0 ? 0 : 1) + " >> >> >> ";
    paragraph_lengths += std::to_string(paragraphs[index]) + " ";
  }
  const auto engine = "<< /EngineDict << /Editor << /Text " + engine_literal(text, big_endian) +
                      " >> /ParagraphRun << /RunArray [ " + sheets + "] /RunLengthArray [ " + paragraph_lengths +
                      "] >> /StyleRun << /RunArray [ " + styles + "] /RunLengthArray [ " + lengths +
                      "] >> >> /ResourceDict << /FontSet [ << /Name " + engine_literal(u"ArialMT", big_endian) +
                      " /Script 0 >> << /Name " + engine_literal(kRareFontName, big_endian) + " /Script 0 >> ] >> >>";
  return DocumentIo::read(single_text_layer_psd(bytes_of(engine)));
}

const std::string& text_of(const Layer& layer) { return layer.metadata().at(patchy::kLayerMetadataText); }

// The characters of a layer's text from unit `start`.
std::string units_of(const Layer& layer, int start, int length) {
  const auto units = patchy::psd::utf8_to_utf16(text_of(layer));
  CHECK(start >= 0 && length >= 0 && static_cast<std::size_t>(start) + static_cast<std::size_t>(length) <= units.size());
  return patchy::psd::utf16_units_to_utf8({units.begin() + start, units.begin() + start + length});
}

// "[letters|size|color|b|kern]" per run: what each letter is drawn with. Runs that say the same are joined.
std::string styles_of(const Layer& layer) {
  std::string result;
  std::string letters;
  std::string previous;
  const auto flush = [&] {
    if (!letters.empty()) {
      result += "[" + letters + previous + "]";
    }
    letters.clear();
  };
  for (const auto& run : patchy::psd::text_style_runs_from_layer(layer)) {
    auto style = "|" + std::to_string(std::lround(run.size)) + "|" + patchy::psd::rgb_hex_color(run.color);
    if (run.bold) {
      style += "|b";
    }
    if (run.kerning != 0.0) {
      style += "|" + std::to_string(std::lround(run.kerning));
    }
    if (style != previous) {
      flush();
      previous = style;
    }
    letters += units_of(layer, run.start, run.length);
  }
  flush();
  return result;
}

std::string paragraphs_of(const Layer& layer) {
  std::string result;
  for (const auto& run : patchy::psd::text_paragraph_runs_from_layer(layer)) {
    auto letters = units_of(layer, run.start, run.length);
    std::replace(letters.begin(), letters.end(), '\n', '/');
    result += "[" + letters + "|" + std::to_string(run.justification) + "]";
  }
  return result;
}

const Layer& layer_named(const Document& document, std::string_view name) {
  const auto found = std::find_if(document.layers().begin(), document.layers().end(),
                                  [name](const Layer& layer) { return layer.name() == name; });
  CHECK(found != document.layers().end());
  return *found;
}

std::vector<std::uint8_t> type_record(const Layer& layer) {
  const auto& blocks = layer.unknown_psd_blocks();
  const auto found = std::find_if(blocks.begin(), blocks.end(), [](const auto& block) { return block.key == "TySh"; });
  return found != blocks.end() ? found->payload : std::vector<std::uint8_t>{};
}

bool contains(const std::vector<std::uint8_t>& bytes, std::string_view part) {
  return std::search(bytes.begin(), bytes.end(), part.begin(), part.end(),
                     [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); }) != bytes.end();
}

// Every text object of the file says what its layer's own record says.
void check_text_objects(const Document& document, const std::vector<std::string>& texts) {
  const auto& blocks = document.metadata().unknown_psd_resources;
  const auto found = std::find_if(blocks.begin(), blocks.end(), [](const auto& block) { return block.key == "Txt2"; });
  CHECK(found != blocks.end());
  const auto engine = found != blocks.end() ? patchy::psd::TextEngineBlock::parse(found->payload) : std::nullopt;
  CHECK(engine.has_value());
  if (!engine) return;
  for (const auto& text : texts) {
    bool present = false;
    for (std::size_t index = 0; index < engine->object_count(); ++index) {
      present = present || engine->object_text(index).value_or(std::string{}) == text;
    }
    CHECK(present);
  }
}

void psd_text_surrogate_pairs_read_as_one_character() {
  // U+1F628 and U+1F65C: the second halves DE28 and DE5C hold the byte of a bracket and of a backslash.
  const std::u16string text = u"Hi \U0001F628\U0001F65C red AV\r\U00020BB7 end\r";
  const std::vector<RunSpec> runs{{3}, {4}, {1}, {3, 30, "/Font 1", "1.0 0.0 0.0"},
                                  {2}, {1, 20, "/AutoKerning false /Kerning 300"}, {1}, {2}, {4, 40}};
  for (const bool big_endian : {true, false}) {
    const auto document = engine_text_document(text, runs, {15, 7}, big_endian);
    const auto& layer = document.layers().front();
    CHECK(text_of(layer) == utf8_string(u8"Hi \U0001F628\U0001F65C red AV\n\U00020BB7 end"));
    std::printf("  %s\n", styles_of(layer).c_str());
    CHECK(styles_of(layer) == utf8_string(u8"[Hi \U0001F628\U0001F65C |20|#000000][red|30|#ff0000][ |20|#000000]"
                                          u8"[A|20|#000000|300][V\n\U00020BB7|20|#000000][ end|40|#000000]"));
    CHECK(paragraphs_of(layer) == utf8_string(u8"[Hi \U0001F628\U0001F65C red AV/|0][\U00020BB7 end|1]"));
    const auto red = patchy::psd::text_style_runs_from_layer(layer);
    CHECK(std::any_of(red.begin(), red.end(),
                      [](const auto& run) { return run.family == utf8_string(u8"Rare\U0002000B"); }));
  }
}

void psd_text_sequences_keep_every_character() {
  // A skin tone, a joined family, a flag and a keycap, each longer than one character.
  const std::u16string text =
      u"a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c\U0001F1EF\U0001F1F5d1\uFE0F\u20E3e\r";
  for (const bool big_endian : {true, false}) {
    const auto document = engine_text_document(text, {{23}, {2, 30}}, {25}, big_endian);
    const auto& layer = document.layers().front();
    CHECK(text_of(layer) == utf8_string(u8"a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c"
                                        u8"\U0001F1EF\U0001F1F5d1\uFE0F\u20E3e"));
    CHECK(styles_of(layer).ends_with("[e|30|#000000]"));
  }
}

void psd_text_lone_surrogate_half_reads_as_the_replacement_character() {
  struct Case {
    std::u16string text;
    std::string expected;
  };
  const std::vector<Case> cases{
      {{u'x', 0xD83D, u'y', u'\r'}, utf8_string(u8"x\uFFFDy")},
      {{u'x', 0xDE28, u'y', u'\r'}, utf8_string(u8"x\uFFFDy")},
      {{u'x', 0xDE28, 0xD83D, u'y', u'\r'}, utf8_string(u8"x\uFFFD\uFFFDy")},
      {{u'x', 0xD83D, 0xD83D, 0xDE28, u'y', u'\r'}, utf8_string(u8"x\uFFFD\U0001F628y")},
      {{u'x', u'y', 0xD83D}, utf8_string(u8"xy\uFFFD")},
  };
  for (const auto& item : cases) {
    for (const bool big_endian : {true, false}) {
      const auto y = item.text.find(u'y');
      const auto document = engine_text_document(
          item.text, {{static_cast<int>(y)}, {1, 30}, {static_cast<int>(item.text.size() - y - 1U)}},
          {static_cast<int>(item.text.size())}, big_endian);
      const auto& layer = document.layers().front();
      CHECK(text_of(layer) == item.expected);
      // One unit in the file, one in the text: the letter after it keeps its own size.
      CHECK(styles_of(layer).find("[y|30|#000000]") != std::string::npos);
    }
  }
}

// Photoshop's own file (scripts/dev/txt2/ps-capture-surrogates.ps1).
void psd_text_surrogates_match_photoshop_file() {
  const auto document = DocumentIo::read_file(patchy::test::committed_psd_fixture_path("photoshop-text-surrogates.psd"));
  struct Case {
    const char* name;
    std::string text;
    std::string styles;
    std::string paragraphs;
  };
  const std::vector<Case> cases{
      {"runs", utf8_string(u8"Hi \U0001F628 red AV"),
       utf8_string(u8"[Hi \U0001F628 |32|#000000][red|44|#c81e28|b][ |32|#000000][A|32|#000000|300][V|32|#000000]"),
       utf8_string(u8"[Hi \U0001F628 red AV|0]")},
      {"joined",
       utf8_string(u8"a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c\U0001F1EF\U0001F1F5 end"),
       utf8_string(u8"[a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c\U0001F1EF\U0001F1F5 "
                   u8"|32|#000000][end|44|#c81e28|b]"),
       utf8_string(u8"[a\U0001F44D\U0001F3FDb\U0001F469\u200D\U0001F469\u200D\U0001F467c\U0001F1EF\U0001F1F5 end|0]")},
      {"rare", utf8_string(u8"\U00020BB7\u91CE\u5BB6 end"),
       utf8_string(u8"[\U00020BB7\u91CE\u5BB6 |32|#000000][end|44|#c81e28|b]"),
       utf8_string(u8"[\U00020BB7\u91CE\u5BB6 end|0]")},
      {"lines", utf8_string(u8"\U0001F629 one\ntwo"), utf8_string(u8"[\U0001F629 one\ntwo|32|#000000]"),
       utf8_string(u8"[\U0001F629 one/|0][two|1]")},
  };
  std::vector<std::string> engine_texts;
  for (const auto& item : cases) {
    const auto& layer = layer_named(document, item.name);
    std::printf("  %s: %s %s\n", item.name, styles_of(layer).c_str(), paragraphs_of(layer).c_str());
    CHECK(text_of(layer) == item.text);
    CHECK(styles_of(layer) == item.styles);
    CHECK(paragraphs_of(layer) == item.paragraphs);
    auto engine_text = item.text + "\r";
    std::replace(engine_text.begin(), engine_text.end(), '\n', '\r');
    // The two records of a layer name the same text, which Dynamic Text needs to keep its layout.
    CHECK(patchy::psd::dynamic_text_object_is_of_layer(layer, engine_text));
    engine_texts.push_back(std::move(engine_text));
  }
  check_text_objects(document, engine_texts);

  // Left alone, every type record is saved as Photoshop wrote it.
  const auto untouched = DocumentIo::read(DocumentIo::write_layered_rgb8(document));
  for (const auto& item : cases) {
    CHECK(type_record(layer_named(untouched, item.name)) == type_record(layer_named(document, item.name)));
  }

  // Edited, the records are Patchy's own and say the same.
  auto edited = document;
  for (auto& layer : edited.layers()) {
    if (!layer.metadata().contains(patchy::kLayerMetadataText)) {
      continue;
    }
    auto runs = patchy::psd::text_style_runs_from_layer(layer);
    auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(layer);
    CHECK(!runs.empty() && !paragraphs.empty());
    ++runs.back().length;
    ++paragraphs.back().length;
    auto& metadata = layer.metadata();
    metadata[patchy::kLayerMetadataText] += "!";
    metadata[patchy::kLayerMetadataTextRuns] = patchy::psd::serialize_patchy_text_runs(runs);
    metadata[patchy::kLayerMetadataTextParagraphRuns] = patchy::psd::serialize_patchy_paragraph_runs(paragraphs);
    metadata[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
    metadata.erase(patchy::kLayerMetadataTextSourceBlock);
    metadata.erase(patchy::kLayerMetadataPsdTextTransform);
    std::erase_if(layer.unknown_psd_blocks(), [](const auto& block) { return block.key == "TySh"; });
  }
  const auto saved = DocumentIo::write_layered_rgb8(edited);
  CHECK(contains(saved, std::string_view("\xFE\xFF\0H\0i\0 \xD8\x3D\xDE\\(\0 \0r\0e\0d", 21)));
  const auto reread = DocumentIo::read(saved);
  for (auto& text : engine_texts) {
    text.insert(text.size() - 1U, "!");
  }
  check_text_objects(reread, engine_texts);
  for (const auto& item : cases) {
    const auto& before = layer_named(edited, item.name);
    const auto& after = layer_named(reread, item.name);
    CHECK(text_of(after) == item.text + "!");
    CHECK(styles_of(after) == styles_of(before));
    CHECK(paragraphs_of(after) == paragraphs_of(before));
  }
}

// Photoshop lets a script put half a pair in a text and saves it. Patchy shows U+FFFD there, but a layer
// nobody edited keeps its record.
void psd_text_lone_surrogate_half_is_kept_when_untouched() {
  Document document(200, 100, patchy::PixelFormat::rgba8());
  Layer text(document.allocate_layer_id(), "half", solid_rgba(60, 30, 0, 0, 0, 255));
  text.set_bounds(patchy::Rect{20, 20, 60, 30});
  text.metadata()[patchy::kLayerMetadataText] = "xQy";
  text.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  document.add_layer(std::move(text));
  auto bytes = DocumentIo::write_layered_rgb8(document);
  // The Q of all three records: the descriptor's, the engine's and the text object's.
  const std::string_view written("\0x\0Q\0y", 6);
  int halved = 0;
  for (auto at = bytes.begin();;) {
    at = std::search(at, bytes.end(), written.begin(), written.end(),
                     [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); });
    if (at == bytes.end()) break;
    at[2] = 0xD8;
    at[3] = 0x3D;
    ++halved;
    at += 6;
  }
  CHECK(halved == 3);
  auto opened = DocumentIo::read(bytes);
  CHECK(text_of(layer_named(opened, "half")) == utf8_string(u8"x\uFFFDy"));
  // As a file of Photoshop's own: with a raster Patchy did not draw.
  opened.layers().back().metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  const auto saved = DocumentIo::read(DocumentIo::write_layered_rgb8(opened));
  const auto record = type_record(layer_named(saved, "half"));
  CHECK(!record.empty());
  CHECK(record == type_record(layer_named(opened, "half")));
  CHECK(contains(record, std::string_view("\0x\xD8\x3D\0y", 6)));
}

}  // namespace

std::vector<patchy::test::TestCase> psd_text_surrogates_tests() {
  return {
      {"psd_text_surrogate_pairs_read_as_one_character", psd_text_surrogate_pairs_read_as_one_character},
      {"psd_text_surrogate_sequences_keep_every_character", psd_text_sequences_keep_every_character},
      {"psd_text_surrogate_lone_half_reads_as_the_replacement_character",
       psd_text_lone_surrogate_half_reads_as_the_replacement_character},
      {"psd_text_surrogates_match_photoshop_file", psd_text_surrogates_match_photoshop_file},
      {"psd_text_surrogate_lone_half_is_kept_when_untouched", psd_text_lone_surrogate_half_is_kept_when_untouched},
  };
}
