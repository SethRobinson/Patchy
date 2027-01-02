// Bullets and numbering (docs/text-lists.md): what each level's marker looks like, how items are
// counted, and the way a paragraph's list goes through the layer metadata and the PSD's 'Txt2' block
// (docs/txt2-lists.md), the only place a PSD keeps it. An item's start number has an image resource.
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_lists.hpp"
#include "core_test_support.hpp"
#include "psd/engine_data.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"
#include "psd/psd_text_engine_block.hpp"
#include "psd/psd_text_runs.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::TextList;
using patchy::TextListStyle;

constexpr std::string_view kTxt2Marker = "8BIMTxt2";

patchy::Layer text_layer(patchy::Document& document, std::string_view name, std::string_view text,
                         std::string_view paragraph_runs = {}) {
  patchy::Layer layer(document.allocate_layer_id(), std::string(name), patchy::test::solid_rgba(200, 60, 0, 0, 0, 0));
  auto& metadata = layer.metadata();
  metadata[patchy::kLayerMetadataText] = std::string(text);
  metadata[patchy::kLayerMetadataTextFont] = "Arial";
  metadata[patchy::kLayerMetadataTextSize] = "24";
  metadata[patchy::kLayerMetadataTextColor] = "#202020";
  metadata[patchy::kLayerMetadataTextBold] = "false";
  metadata[patchy::kLayerMetadataTextItalic] = "false";
  metadata[patchy::kLayerMetadataTextAntiAlias] = "3";
  metadata[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  if (!paragraph_runs.empty()) {
    metadata[patchy::kLayerMetadataTextParagraphRuns] = std::string(paragraph_runs);
  }
  return layer;
}

// The engine block of a written PSD and where its bytes start.
struct EngineBytes {
  std::size_t start{0};
  std::vector<std::uint8_t> payload;
};

EngineBytes engine_bytes(const std::vector<std::uint8_t>& file) {
  EngineBytes found;
  const auto at = std::search(file.begin(), file.end(), kTxt2Marker.begin(), kTxt2Marker.end());
  CHECK(at != file.end() && std::distance(at, file.end()) > 12);
  if (at == file.end() || std::distance(at, file.end()) <= 12) {
    return found;
  }
  found.start = static_cast<std::size_t>(std::distance(file.begin(), at)) + 12U;
  std::size_t length = 0;
  for (std::size_t index = found.start - 4U; index < found.start; ++index) {
    length = length * 256U + file[index];
  }
  CHECK(found.start + length <= file.size());
  if (found.start + length <= file.size()) {
    found.payload.assign(file.begin() + static_cast<std::ptrdiff_t>(found.start),
                         file.begin() + static_cast<std::ptrdiff_t>(found.start + length));
  }
  return found;
}

// "name:level" of every paragraph of a text object, "-" for one without a list.
std::string engine_lists(const std::vector<std::uint8_t>& file, std::size_t object) {
  const auto block = patchy::psd::TextEngineBlock::parse(engine_bytes(file).payload);
  CHECK(block.has_value());
  if (!block.has_value()) {
    return "no block";
  }
  const auto* styles = block->root().at_path({"0", "9", "0"});
  const auto* runs = block->root().at_path({"1", "1", std::to_string(object), "0", "5", "0"});
  CHECK(runs != nullptr && runs->is_list());
  std::string lists;
  for (std::size_t index = 0; runs != nullptr && index < runs->list.size(); ++index) {
    const auto* sheet = runs->list[index].at_path({"0", "0", "5"});
    const auto* style = sheet != nullptr ? sheet->find("36") : nullptr;
    const auto* level = sheet != nullptr ? sheet->find("37") : nullptr;
    CHECK(style != nullptr && level != nullptr);
    if (style == nullptr || level == nullptr) {
      continue;
    }
    lists += lists.empty() ? "" : " ";
    const auto number = style->integer();
    if (!number.has_value()) {
      CHECK(level->integer() == 0);
      lists += "-";
      continue;
    }
    const auto* name = styles != nullptr && *number >= 0 && static_cast<std::size_t>(*number) < styles->list.size()
                           ? styles->list[static_cast<std::size_t>(*number)].at_path({"0", "0"})
                           : nullptr;
    CHECK(name != nullptr);
    lists += (name != nullptr ? name->string_utf8().value_or("?") : "?") + ":" +
             std::to_string(level->integer().value_or(-1));
  }
  return lists;
}

std::string layer_lists(const patchy::Layer& layer) {
  std::string lists;
  for (const auto& run : patchy::psd::text_paragraph_runs_from_layer(layer)) {
    lists += lists.empty() ? "" : " ";
    lists += std::string(patchy::text_list_style_name(run.list.style)) + ":" + std::to_string(run.list.level);
  }
  return lists;
}

const patchy::Layer* layer_named(const patchy::Document& document, std::string_view name) {
  return patchy::test::find_layer_named(document.layers(), name);
}

}  // namespace

// Photoshop 28's markers: each style has its own row of kinds over the nine levels.
void text_list_markers_follow_their_level_rows() {
  const auto row = [](TextListStyle style) {
    std::string markers;
    for (int level = 0; level < patchy::kTextListLevelCount; ++level) {
      markers += (level == 0 ? "" : " ") + patchy::text_list_marker(TextList{style, level}, 1);
    }
    return markers;
  };
  CHECK(row(TextListStyle::Number) == "1. A. I. a. i. 1) A) I) a)");
  CHECK(row(TextListStyle::Number01) == "01. A. I. a. i. 1) A) I) a)");
  CHECK(row(TextListStyle::Number001) == "001. A. I. a. i. 1) A) I) a)");
  CHECK(row(TextListStyle::UpperAlpha) == "A. 1. a. (1) (a) i. A. 1. a.");
  CHECK(row(TextListStyle::LowerAlpha) == "a. 1. i. a) 1) i) (a) (1) (i)");
  CHECK(row(TextListStyle::UpperRoman) == "I. A. 1. a. (1) (a) i. I. A.");
  CHECK(row(TextListStyle::LowerRoman) == "i. a. i) a) (i) (a) i] a] [i]");
  const std::string bullet = "\xE2\x80\xA2";
  const std::string small_square = "\xE2\x96\xAA";
  const std::string circle = "\xE2\x97\xA6";
  const std::string open_square = "\xE2\x96\xAB";
  const auto bullets = [&](const std::string& first, const std::string& second, const std::string& third) {
    return first + " " + second + " " + third + " " + open_square + " " + first + " " + second + " " + third + " " +
           open_square + " " + first;
  };
  CHECK(row(TextListStyle::Bullet) == bullets(bullet, small_square, circle));
  CHECK(row(TextListStyle::Dash) == bullets("-", small_square, circle));
  CHECK(row(TextListStyle::Circle) == bullets(circle, small_square, bullet));
  CHECK(row(TextListStyle::Square) == bullets(small_square, bullet, circle));

  const auto marker = [](TextListStyle style, int number) { return patchy::text_list_marker(TextList{style, 0}, number); };
  CHECK(marker(TextListStyle::Number, 12) == "12.");
  CHECK(marker(TextListStyle::Number01, 9) == "09." && marker(TextListStyle::Number01, 100) == "100.");
  CHECK(marker(TextListStyle::Number001, 42) == "042.");
  // After z comes the letter again, as often as the alphabet went round.
  CHECK(marker(TextListStyle::LowerAlpha, 26) == "z." && marker(TextListStyle::LowerAlpha, 27) == "aa.");
  CHECK(marker(TextListStyle::UpperAlpha, 55) == "CCC.");
  CHECK(marker(TextListStyle::UpperRoman, 1994) == "MCMXCIV." && marker(TextListStyle::LowerRoman, 48) == "xlviii.");
  CHECK(marker(TextListStyle::None, 1).empty());

  for (int index = 0; index < patchy::kTextListStyleCount; ++index) {
    const auto style = patchy::text_list_style_from_index(index);
    CHECK(patchy::text_list_style_from_name(patchy::text_list_style_name(style)) == style);
  }
  CHECK(patchy::text_list_style_from_name("none") == TextListStyle::None);
  CHECK(!patchy::text_list_style_from_name("Bullets").has_value());
  CHECK(patchy::text_list_style_from_index(11) == TextListStyle::None);
}

// An item is one paragraph, and no number goes on past a paragraph without one
// (docs/legal-constraints-interface.md, "Bullets and numbering").
void text_list_counter_starts_again_after_a_plain_paragraph() {
  const auto count = [](const std::vector<TextList>& paragraphs) {
    patchy::TextListCounter counter;
    std::string numbers;
    for (const auto& list : paragraphs) {
      numbers += (numbers.empty() ? "" : " ") + std::to_string(counter.next(list));
    }
    return numbers;
  };
  const TextList plain;
  const TextList number{TextListStyle::Number, 0};
  const TextList deeper{TextListStyle::Number, 1};
  const TextList bullet{TextListStyle::Bullet, 0};
  const TextList deeper_bullet{TextListStyle::Bullet, 1};
  const TextList letter{TextListStyle::UpperAlpha, 0};
  CHECK(count({number, number, number}) == "1 2 3");
  CHECK(count({number, number, plain, number}) == "1 2 0 1");
  CHECK(count({number, bullet, number}) == "1 0 1");
  // Bullets under an item are not in its way; a count at their own level ends with them.
  CHECK(count({number, deeper_bullet, number}) == "1 0 2");
  CHECK(count({number, deeper, deeper_bullet, deeper, number}) == "1 1 0 1 2");
  // Deeper items start again under the next item above them.
  CHECK(count({number, deeper, deeper, number, deeper}) == "1 1 2 2 1");
  CHECK(count({number, letter, number, letter}) == "1 1 2 2");
  CHECK(count({number, deeper, plain, deeper}) == "1 1 0 1");
}

// A start number is the item's own: it takes the place of the count, whatever the items above came to, and
// the items after it go on from it.
void text_list_counter_takes_start_numbers() {
  const auto count = [](const std::vector<TextList>& paragraphs) {
    patchy::TextListCounter counter;
    std::string numbers;
    for (const auto& list : paragraphs) {
      numbers += (numbers.empty() ? "" : " ") + std::to_string(counter.next(list));
    }
    return numbers;
  };
  const TextList plain;
  const TextList bullet{TextListStyle::Bullet, 0};
  const TextList number{TextListStyle::Number, 0};
  const TextList deeper{TextListStyle::Number, 1};
  const auto from = [](TextList list, int start) {
    list.start = start;
    return list;
  };
  CHECK(count({number, number, plain, from(number, 3), number}) == "1 2 0 3 4");
  // The same when the paragraph between is an item, or the items above are more or fewer.
  CHECK(count({number, number, number, from(number, 3), number}) == "1 2 3 3 4");
  CHECK(count({number, plain, from(number, 3), number}) == "1 0 3 4");
  CHECK(count({from(number, 9), number, from(number, 1), number}) == "9 10 1 2");
  // A plain paragraph and a bullet end its count like any other.
  CHECK(count({from(number, 5), number, plain, number}) == "5 6 0 1");
  CHECK(count({from(number, 5), bullet, number}) == "5 0 1");
  CHECK(count({number, from(deeper, 4), deeper, number, deeper}) == "1 4 5 2 1");
  CHECK(count({number, deeper, deeper, from(number, 7), deeper}) == "1 1 2 7 1");
  CHECK(count({from(TextList{TextListStyle::UpperAlpha, 0}, 3), number}) == "3 1");

  CHECK(patchy::normalized_text_list(from(bullet, 3)) == bullet);
  CHECK(patchy::normalized_text_list(from(plain, 3)) == plain);
  CHECK(patchy::normalized_text_list(from(number, -4)) == number);
  CHECK(patchy::normalized_text_list(from(number, 100000)).start == patchy::kTextListLargestStart);
}

// The list is one token of the paragraph runs' settings column, beside the other kept settings.
void text_list_setting_is_a_paragraph_token() {
  patchy::psd::PsdTextParagraphRun run;
  patchy::psd::parse_paragraph_run_settings("hyphenate,list:upperRoman:3", run);
  CHECK(run.auto_hyphenate);
  CHECK((run.list == TextList{TextListStyle::UpperRoman, 3}));
  CHECK(patchy::psd::serialize_paragraph_run_settings(run) == "hyphenate,list:upperRoman:3");
  for (const auto* broken : {"list", "list:", "list:bullet:", "list:bullet:9", "list:bullet:-1",
                             "list:bullets:0", "list:none:0", "list:bullet:x"}) {
    patchy::psd::parse_paragraph_run_settings(broken, run);
    CHECK(run.list.none() && run.list.level == 0);
    CHECK(patchy::psd::serialize_paragraph_run_settings(run) == "-");
  }
}

// The start number has a token of its own: a program that knows none keeps the list.
void text_list_start_number_is_a_token_beside_the_list() {
  patchy::psd::PsdTextParagraphRun run;
  const auto again = [&run](std::string_view tokens) {
    patchy::psd::parse_paragraph_run_settings(tokens, run);
    return patchy::psd::serialize_paragraph_run_settings(run);
  };
  CHECK(again("everyline,list:number:2,liststart:3") == "everyline,list:number:2,liststart:3");
  CHECK((run.list == TextList{TextListStyle::Number, 2, 3}));
  CHECK(again("liststart:9999,list:lowerRoman:0") == "list:lowerRoman:0,liststart:9999");
  for (const auto* broken : {"liststart:0", "liststart:-1", "liststart:2.5", "liststart:10000", "liststart:x", "liststart:",
                             "liststart"}) {
    CHECK(again(std::string("list:number:0,") + broken) == "list:number:0");
  }
  CHECK(again("liststart:3") == "-");
  CHECK(again("list:bullet:1,liststart:3") == "list:bullet:1");
}

std::optional<std::vector<std::uint8_t>> start_resource(const std::vector<std::uint8_t>& file) {
  patchy::psd::BigEndianReader reader(file);
  (void)patchy::psd::read_header(reader);
  reader.skip(reader.read_u32());
  return patchy::psd::find_image_resource_payload(reader.read_bytes(reader.read_u32()), 4218);
}

std::string layer_starts(const patchy::Layer& layer) {
  std::string starts;
  for (const auto& run : patchy::psd::text_paragraph_runs_from_layer(layer)) {
    starts += (starts.empty() ? "" : " ") + std::to_string(run.list.start);
  }
  return starts;
}

// Photoshop's records have no start number: it stands in resource 4218 and comes back while the paragraphs
// are in the lists and levels they were saved in.
void psd_list_start_numbers_return_with_their_paragraphs() {
  const auto paragraph = [](int start, int length, std::string_view list) {
    return "\n" + std::to_string(start) + "\t" + std::to_string(length) +
           "\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t" + std::string(list);
  };
  const auto runs = [&paragraph](std::string_view first, std::string_view last) {
    return "v6" + paragraph(0, 4, first) + paragraph(4, 6, "-") + paragraph(10, 9, last) +
           paragraph(19, 3, "list:upperAlpha:1,liststart:27");
  };
  const std::string text = "One\nPlain\nA\xE2\x80\xA8\xC3\xA9 more\nEnd";
  patchy::Document document(600, 400, patchy::PixelFormat::rgb8());
  document.add_layer(text_layer(document, "Other", "One\nTwo", "v6" + paragraph(0, 4, "list:number:0") +
                                                                   paragraph(4, 3, "list:number:0")));
  const auto without = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(!start_resource(without).has_value());
  document.add_layer(text_layer(document, "Items", text, runs("list:number:0", "list:number:0,liststart:3")));
  const auto file = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto resource = start_resource(file);
  CHECK(resource.has_value());
  if (!resource.has_value()) {
    return;
  }
  CHECK(resource->size() == 12U + 8U + 4U * 4U);

  auto reread = patchy::psd::DocumentIo::read(file);
  CHECK(layer_lists(reread.layers().back()) == "number:0 none:0 number:0 upperAlpha:1");
  CHECK(layer_starts(reread.layers().back()) == "0 0 3 27");
  CHECK(layer_starts(*layer_named(reread, "Other")) == "0 0");
  // An untouched layer keeps them through the next save, and so does one drawn again. Photoshop's own
  // records are what they are without the numbers.
  CHECK(start_resource(patchy::psd::DocumentIo::write_layered_rgb8(reread)) == resource);
  for (auto& layer : reread.layers()) {
    layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  }
  CHECK(start_resource(patchy::psd::DocumentIo::write_layered_rgb8(reread)) == resource);
  auto counted = document;
  counted.layers().back().metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v6" + paragraph(0, 4, "list:number:0") + paragraph(4, 6, "-") + paragraph(10, 9, "list:number:0") +
      paragraph(19, 3, "list:upperAlpha:1");
  const auto counted_file = patchy::psd::DocumentIo::write_layered_rgb8(counted);
  CHECK(!start_resource(counted_file).has_value());
  CHECK(engine_bytes(counted_file).payload == engine_bytes(file).payload);

  // Empty items at the end have their numbers too.
  patchy::Document ends(600, 400, patchy::PixelFormat::rgb8());
  ends.add_layer(text_layer(ends, "Ends", "One\n\n",
                            "v6" + paragraph(0, 4, "list:number:0") + paragraph(4, 1, "list:number:0,liststart:5") +
                                paragraph(5, 0, "list:number:0,liststart:8")));
  const auto ends_again = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(ends));
  CHECK(layer_starts(ends_again.layers().back()) == "0 5 8");

  // Other words are still those items; other paragraphs, lists or levels are not.
  const auto after = [&](const auto& change) {
    auto other = patchy::psd::DocumentIo::read(file);
    auto& metadata = other.layers().back().metadata();
    metadata[patchy::kLayerMetadataTextParagraphRuns] =
        "v6" + paragraph(0, 4, "list:number:0") + paragraph(4, 6, "-") + paragraph(10, 9, "list:number:0") +
        paragraph(19, 3, "list:upperAlpha:1");
    change(metadata);
    patchy::psd::apply_list_starts_resource(other, *resource);
    return layer_starts(std::as_const(other).layers().back());
  };
  CHECK(after([](auto&) {}) == "0 0 3 27");
  CHECK(after([&](auto& metadata) { metadata[patchy::kLayerMetadataText] = "Uno\nPlain\nA\xE2\x80\xA8\xC3\xA9 mare\nFin"; }) ==
        "0 0 3 27");
  CHECK(after([&](auto& metadata) {
          metadata[patchy::kLayerMetadataText] = "One\nPlain\nA\xE2\x80\xA8\xC3\xA9 mo\n\nEnd";
        }).find('3') == std::string::npos);
  for (const auto* changed : {"list:number:1", "list:lowerAlpha:0", "list:bullet:0", "-"}) {
    CHECK(after([&](auto& metadata) {
            metadata[patchy::kLayerMetadataTextParagraphRuns] =
                "v6" + paragraph(0, 4, changed) + paragraph(4, 6, "-") + paragraph(10, 9, "list:number:0") +
                paragraph(19, 3, "list:upperAlpha:1");
          }) == "0 0 0 0");
  }

  // A malformed record is ignored as a whole.
  const auto read_with = [&](const std::vector<std::uint8_t>& payload) {
    auto other = patchy::psd::DocumentIo::read(file);
    other.layers().back().metadata()[patchy::kLayerMetadataTextParagraphRuns] =
        counted.layers().back().metadata().at(patchy::kLayerMetadataTextParagraphRuns);
    patchy::psd::apply_list_starts_resource(other, payload);
    return layer_starts(std::as_const(other).layers().back());
  };
  CHECK(read_with(*resource) == "0 0 3 27");
  // The magic, the version, the reserved word, the counts, a style that is none, a level, a level and a start
  // number without a list, and a start number past the largest.
  for (const auto& [offset, value] :
       {std::pair{0U, 0U}, std::pair{5U, 2U}, std::pair{7U, 1U}, std::pair{11U, 2U}, std::pair{19U, 5U},
        std::pair{19U, 3U}, std::pair{20U, 11U}, std::pair{21U, 9U}, std::pair{25U, 1U}, std::pair{27U, 1U},
        std::pair{30U, 0x7FU}}) {
    auto corrupt = *resource;
    corrupt[offset] = static_cast<std::uint8_t>(value);
    CHECK(read_with(corrupt) == "0 0 0 0");
  }
  for (const auto size : {0U, 11U, 12U, 19U, static_cast<unsigned>(resource->size() - 1U)}) {
    CHECK(read_with({resource->begin(), resource->begin() + size}) == "0 0 0 0");
  }
  auto longer = *resource;
  longer.push_back(0);
  CHECK(read_with(longer) == "0 0 0 0");
}

// Every style and level, a paragraph without a list among them: written to the PSD, read back, and
// written again from an edit.
void text_list_styles_and_levels_round_trip_through_a_psd() {
  patchy::Document document(600, 400, patchy::PixelFormat::rgb8());
  document.add_layer(text_layer(document, "Plain", "No list"));
  std::string text;
  std::string runs = "v6";
  std::string expected;
  for (int index = 0; index < patchy::kTextListStyleCount; ++index) {
    const auto name = std::string(patchy::text_list_style_name(patchy::text_list_style_from_index(index)));
    const auto level = index % patchy::kTextListLevelCount;
    text += "Item\n";
    runs += "\n" + std::to_string(index * 5) + "\t5\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\tlist:" + name + ":" +
            std::to_string(level);
    expected += name + ":" + std::to_string(level) + " ";
  }
  text += "End";
  runs += "\n" + std::to_string(patchy::kTextListStyleCount * 5) + "\t3\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t-";
  expected += "none:0";
  document.add_layer(text_layer(document, "Lists", text, runs));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(engine_lists(bytes, 0) == "-");
  const std::string engine_expected =
      "kPredefinedNumericListStyleTag:0 kPredefinedUppercaseAlphaListStyleTag:1 "
      "kPredefinedLowercaseAlphaListStyleTag:2 kPredefinedUppercaseRomanNumListStyleTag:3 "
      "kPredefinedLowercaseRomanNumListStyleTag:4 kPredefinedBulletListStyleTag:5 "
      "kPredefinedDashBulletListStyleTag:6 kPredefinedEmptyCircleBulletListStyleTag:7 "
      "kPredefinedFilledSquareBulletListStyleTag:8 kPredefinedSingleZeroPrefixNumericListStyleTag:0 "
      "kPredefinedDoubleZeroPrefixNumericListStyleTag:1 -";
  CHECK(engine_lists(bytes, 1) == engine_expected);

  auto reopened = patchy::psd::DocumentIo::read(bytes);
  const auto* lists = layer_named(reopened, "Lists");
  const auto* plain = layer_named(reopened, "Plain");
  CHECK(lists != nullptr && plain != nullptr);
  if (lists == nullptr || plain == nullptr) {
    return;
  }
  CHECK(layer_lists(*lists) == expected);
  // The markers are not in the text, and a layer without a list keeps its short paragraph runs.
  CHECK(lists->metadata().at(patchy::kLayerMetadataText) == text);
  CHECK(plain->metadata().at(patchy::kLayerMetadataTextParagraphRuns).rfind("v6", 0) != 0);

  for (auto& layer : reopened.layers()) {
    if (layer.metadata().contains(patchy::kLayerMetadataText)) {
      layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
    }
  }
  CHECK(engine_lists(patchy::psd::DocumentIo::write_layered_rgb8(reopened), 1) == engine_expected);
}

// A line break inside an item stays one, as Photoshop's own, and empty items at the end of a text stay.
// Other text has neither: its line breaks start paragraphs, and it ends with its last letter.
void text_list_items_keep_their_line_breaks_and_empty_ends() {
  const auto paragraph = [](int start, int length, std::string_view list) {
    return "\n" + std::to_string(start) + "\t" + std::to_string(length) +
           "\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t" + std::string(list);
  };
  patchy::Document document(600, 400, patchy::PixelFormat::rgb8());
  const std::string text = "One\xE2\x80\xA8more\n\xC3\xA9 two\n\n";
  document.add_layer(text_layer(document, "Items", text,
                                "v6" + paragraph(0, 9, "list:number:0") + paragraph(9, 6, "list:number:0") +
                                    paragraph(15, 1, "list:number:1") + paragraph(16, 0, "list:number:1")));
  document.add_layer(text_layer(document, "Ends plain", "One\n\n",
                                "v6" + paragraph(0, 4, "list:bullet:0") + paragraph(4, 1, "list:bullet:0") +
                                    paragraph(5, 0, "-")));
  auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  for (const bool again : {false, true}) {
    if (again) {
      for (auto& layer : reopened.layers()) {
        if (layer.metadata().contains(patchy::kLayerMetadataText)) {
          layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
        }
      }
      const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(reopened);
      const auto block = patchy::psd::TextEngineBlock::parse(engine_bytes(bytes).payload);
      CHECK(block.has_value() && block->object_text(0) == "One\x03more\r\xC3\xA9 two\r\r\r");
      // A run for each line of the broken item: with one over both Photoshop draws them as one line.
      const std::string number = "kPredefinedNumericListStyleTag:0 ";
      CHECK(engine_lists(bytes, 0) ==
            number + number + number + "kPredefinedNumericListStyleTag:1 kPredefinedNumericListStyleTag:1");
      reopened = patchy::psd::DocumentIo::read(bytes);
    }
    const auto* items = layer_named(reopened, "Items");
    const auto* plain_end = layer_named(reopened, "Ends plain");
    CHECK(items != nullptr && plain_end != nullptr);
    if (items == nullptr || plain_end == nullptr) {
      return;
    }
    CHECK(items->metadata().at(patchy::kLayerMetadataText) == text);
    CHECK(layer_lists(*items) == "number:0 number:0 number:1 number:1");
    CHECK(plain_end->metadata().at(patchy::kLayerMetadataText) == "One\n");
    CHECK(layer_lists(*plain_end) == "bullet:0 bullet:0");
  }
}

// A file from before Photoshop had lists names no list styles. An item added to it brings them.
void text_list_styles_are_added_to_a_block_without_them() {
  patchy::Document document(600, 400, patchy::PixelFormat::rgb8());
  document.add_layer(text_layer(document, "Items", "One\nTwo"));
  auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto engine = engine_bytes(bytes);
  auto block = patchy::psd::TextEngineBlock::parse(engine.payload);
  auto* resources = block.has_value() ? block->root().at_path({"0"}) : nullptr;
  CHECK(resources != nullptr && resources->erase("9"));
  if (resources == nullptr) {
    return;
  }
  // The block keeps its length: what is gone becomes white space.
  const auto shorter = block->serialize();
  CHECK(shorter.size() < engine.payload.size());
  resources->close_ws.append(engine.payload.size() - shorter.size(), ' ');
  const auto edited = block->serialize();
  CHECK(edited.size() == engine.payload.size());
  if (edited.size() != engine.payload.size()) {
    return;
  }
  std::copy(edited.begin(), edited.end(), bytes.begin() + static_cast<std::ptrdiff_t>(engine.start));

  auto reopened = patchy::psd::DocumentIo::read(bytes);
  auto& layer = reopened.layers().front();
  CHECK(layer.metadata().contains(patchy::kLayerMetadataText));
  layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v6\n0\t4\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\tlist:square:1\n4\t3\tleft\t0\t0\t0\t0\t0\t1.2\tauto\t1\t-";
  layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(reopened);
  CHECK(engine_lists(written, 0) == "kPredefinedFilledSquareBulletListStyleTag:1 -");
  const auto again = patchy::psd::DocumentIo::read(written);
  CHECK(layer_lists(again.layers().front()) == "square:1 none:0");
}

// The whole table: a mark that is not in it is text, and only a first value is one.
void text_list_typed_marks_are_a_fixed_table_of_first_values() {
  const auto styles_of = [](std::initializer_list<std::string_view> marks) {
    std::string out;
    for (const auto mark : marks) {
      const auto style = patchy::text_list_style_for_typed_mark(mark);
      out += (out.empty() ? "" : " ") +
             (style.has_value() ? std::string(patchy::text_list_style_name(*style)) : std::string("-"));
    }
    return out;
  };
  CHECK(styles_of({"-", "*", "\xE2\x80\xA2"}) == "dash bullet bullet");
  CHECK(styles_of({"1.", "1)", "01.", "01)", "001.", "001)"}) == "number number number01 number01 number001 number001");
  CHECK(styles_of({"a.", "a)", "A)", "i.", "i)", "I)"}) ==
        "lowerAlpha lowerAlpha upperAlpha lowerRoman lowerRoman upperRoman");
  // A later value, a name's first letter, a mark Patchy has no list for, more or less than the mark.
  CHECK(styles_of({"2.", "4.", "0.", "10.", "02.", "b.", "B)", "ii.", "v."}) == "- - - - - - - - -");
  CHECK(styles_of({"A.", "I.", "+", ">", "o", "#"}) == "- - - - - -");
  CHECK(styles_of({"", "1", ".", "1:", "(1)", "1.1", " -", "- ", "--", "**", "a", "0001."}) == "- - - - - - - - - - - -");
  // En and em dashes, and the full-width forms of 1. - and the katakana middle dot.
  CHECK(styles_of({"\xE2\x80\x93", "\xE2\x80\x94", "\xEF\xBC\x91\xEF\xBC\x8E", "\xEF\xBC\x8D", "\xE3\x83\xBB"}) ==
        "- - - - -");
}

std::vector<patchy::test::TestCase> text_list_tests() {
  return {
      {"text_list_typed_marks_are_a_fixed_table_of_first_values", text_list_typed_marks_are_a_fixed_table_of_first_values},
      {"text_list_markers_follow_their_level_rows", text_list_markers_follow_their_level_rows},
      {"text_list_counter_starts_again_after_a_plain_paragraph", text_list_counter_starts_again_after_a_plain_paragraph},
      {"text_list_counter_takes_start_numbers", text_list_counter_takes_start_numbers},
      {"text_list_setting_is_a_paragraph_token", text_list_setting_is_a_paragraph_token},
      {"text_list_start_number_is_a_token_beside_the_list", text_list_start_number_is_a_token_beside_the_list},
      {"psd_list_start_numbers_return_with_their_paragraphs", psd_list_start_numbers_return_with_their_paragraphs},
      {"text_list_styles_and_levels_round_trip_through_a_psd", text_list_styles_and_levels_round_trip_through_a_psd},
      {"text_list_items_keep_their_line_breaks_and_empty_ends", text_list_items_keep_their_line_breaks_and_empty_ends},
      {"text_list_styles_are_added_to_a_block_without_them", text_list_styles_are_added_to_a_block_without_them},
  };
}
