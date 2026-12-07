// Photoshop layers in a PDF (docs/pdf-photoshop-layers.md): the private data of Photoshop's
// "Preserve Photoshop Editing Capabilities", read through the PSD reader. Synthetic files
// come from tests/photoshop_pdf_fixture.hpp.

#include "core/document.hpp"
#include "formats/ora_document_io.hpp"
#include "formats/pdf_filters.hpp"
#include "formats/pdf_photoshop_layers.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_tiff.hpp"
#include "render/compositor.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "photoshop_pdf_fixture.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::BlendMode;
using patchy::Document;
using patchy::Layer;
using patchy::LayerKind;

using namespace patchy::test::layered_tiff;
using namespace patchy::test::photoshop_pdf;

patchy::psd::ReadOptions eight_bit_options() {
  patchy::psd::ReadOptions options;
  options.keep_bit_depth = false;
  return options;
}

const Layer* find_layer(const std::vector<Layer>& layers, std::string_view name) {
  for (const auto& layer : layers) {
    if (layer.name() == name) {
      return &layer;
    }
    if (const auto* child = find_layer(layer.children(), name)) {
      return child;
    }
  }
  return nullptr;
}

bool has_notice(const std::vector<std::string>& notices, std::string_view text) {
  return std::any_of(notices.begin(), notices.end(),
                     [text](const std::string& notice) { return notice.find(text) != std::string::npos; });
}

// The layered TIFF fixture's sample document, as the PDF reader must give it.
void check_sample_document(const Document& document) {
  CHECK(document.width() == 8);
  CHECK(document.height() == 6);
  CHECK(document.metadata().values.at("pdf.layers") == "photoshop");
  CHECK(std::abs(document.print_settings().horizontal_ppi - 72.0) < 0.01);
  CHECK(document.layers().size() == 3U);
  const auto* background = find_layer(document.layers(), "Background");
  const auto* group = find_layer(document.layers(), "Group");
  const auto* inner = find_layer(document.layers(), "Inside");
  CHECK(background != nullptr && group != nullptr && inner != nullptr);
  if (background == nullptr || group == nullptr || inner == nullptr) {
    return;
  }
  CHECK(group->kind() == LayerKind::Group);
  CHECK(group->children().size() == 1U);
  CHECK(!inner->visible());
  CHECK(!inner->layer_style().color_overlays.empty());
  const Layer* masked = nullptr;
  for (const auto& layer : document.layers()) {
    if (layer.mask().has_value()) {
      masked = &layer;
    }
  }
  CHECK(masked != nullptr);
  if (masked == nullptr) {
    return;
  }
  CHECK(masked->blend_mode() == BlendMode::Multiply);
  CHECK(std::abs(masked->opacity() - 200.0F / 255.0F) < 0.01F);
  CHECK(masked->mask()->bounds.x == 2 && masked->mask()->bounds.y == 1);
  CHECK(masked->mask()->bounds.width == 5 && masked->mask()->bounds.height == 4);
  LayerSpec masked_spec;
  masked_spec.seed = 40;
  const auto& pixels = masked->pixels();
  CHECK(pixels.width() == 5 && pixels.height() == 4);
  bool pixels_match = pixels.width() == 5 && pixels.height() == 4;
  for (int y = 0; pixels_match && y < pixels.height(); ++y) {
    for (int x = 0; x < pixels.width(); ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        pixels_match = pixels_match && pixels.pixel(x, y)[channel] == sample(masked_spec, x, y, channel);
      }
    }
  }
  CHECK(pixels_match);
}

void pdf_photoshop_layers_open_with_groups_masks_effects_and_names() {
  const auto pdf = sample_pdf();
  CHECK(patchy::pdf::has_photoshop_layers(pdf));
  std::vector<std::string> notices;
  auto options = eight_bit_options();
  options.notices = &notices;
  const auto document = patchy::pdf::read_photoshop_layers(pdf, options);
  check_sample_document(document);
  CHECK(notices.empty());
  CHECK(document.channels().empty());
}

// One code path for both containers: the same blocks and resources give the same PSD stream
// from a PDF as from a big-endian TIFF.
void pdf_photoshop_layers_stream_matches_the_layered_tiff() {
  for (const int depth : {8, 16}) {
    const auto from_pdf = patchy::pdf::photoshop_document_from_pdf(sample_pdf(depth));
    const auto from_tiff = patchy::psd::photoshop_document_from_tiff(sample_tiff(false, depth));
    CHECK(!from_pdf.empty());
    CHECK(from_pdf == from_tiff);
  }
}

void pdf_photoshop_layers_sixteen_bit_keeps_its_depth() {
  patchy::psd::ReadOptions options;
  options.keep_bit_depth = true;
  const auto document = patchy::pdf::read_photoshop_layers(sample_pdf(16), options);
  CHECK(document.color_state().bit_depth == patchy::BitDepth::UInt16);
  CHECK(find_layer(document.layers(), "Inside") != nullptr);
  check_sample_document(patchy::pdf::read_photoshop_layers(sample_pdf(16), eight_bit_options()));
}

bool read_throws(const std::vector<std::uint8_t>& pdf) {
  try {
    (void)patchy::pdf::read_photoshop_layers(pdf, eight_bit_options());
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

// What keeps today's viewer and Import PDF: no private data, a flat document saved with the
// option on (Photoshop writes its blocks without a layer block), several pages, anything
// that is not a PDF, and layouts the reader refuses.
void pdf_photoshop_layers_absent_or_unsupported_layouts_are_refused() {
  Spec plain;
  plain.layer_data = layer_blocks(sample_layers(), 8);
  plain.private_data = false;
  CHECK(!patchy::pdf::has_photoshop_layers(pdf_file(plain)));
  CHECK(read_throws(pdf_file(plain)));

  Spec flat;  // CAI, GenI and the like, never 'Layr'
  append_block(flat.layer_data, "FMsk", std::vector<std::uint8_t>(12, 0));
  append_block(flat.layer_data, "cinf", std::vector<std::uint8_t>(8, 0));
  CHECK(!patchy::pdf::has_photoshop_layers(pdf_file(flat)));
  CHECK(read_throws(pdf_file(flat)));

  Spec zero_layers;
  zero_layers.layer_data = layer_blocks({}, 8);
  CHECK(!patchy::pdf::has_photoshop_layers(pdf_file(zero_layers)));
  CHECK(read_throws(pdf_file(zero_layers)));

  Spec no_stream;
  no_stream.layer_stream = false;
  CHECK(!patchy::pdf::has_photoshop_layers(pdf_file(no_stream)));
  CHECK(read_throws(pdf_file(no_stream)));

  Spec two_pages;
  two_pages.layer_data = layer_blocks(sample_layers(), 8);
  two_pages.pages = 2;
  CHECK(!patchy::pdf::has_photoshop_layers(pdf_file(two_pages)));
  CHECK(read_throws(pdf_file(two_pages)));

  const std::string_view text = "This text mentions /AdobePhotoshop and is no PDF.";
  const std::vector<std::uint8_t> not_pdf(text.begin(), text.end());
  CHECK(!patchy::pdf::has_photoshop_layers(not_pdf));
  CHECK(!patchy::pdf::has_photoshop_layers({}));
  CHECK(read_throws(not_pdf));

  Spec indexed;
  indexed.layer_data = layer_blocks(sample_layers(), 8);
  indexed.color_space = "[/Indexed/DeviceRGB 1(\\000\\000\\000\\377\\377\\377)]";
  CHECK(read_throws(pdf_file(indexed)));

  Spec one_bit;
  one_bit.layer_data = layer_blocks(sample_layers(), 8);
  one_bit.depth = 1;
  CHECK(read_throws(pdf_file(one_bit)));

  Spec cut;  // the stream is shorter than the size stated beside it
  cut.layer_data = layer_blocks(sample_layers(), 8);
  cut.declared_length = cut.layer_data.size() + 400U;
  CHECK(read_throws(pdf_file(cut)));
}

// Photoshop leaves some of its Flate streams without their closing checksum (the composite
// and the profile of a grayscale save). Every byte decodes, so the file opens.
void pdf_photoshop_layers_flate_streams_without_end_markers_open() {
  Spec spec;
  spec.layer_data = layer_blocks(sample_layers(), 8);
  spec.icc_profile = patchy::ora::detail::srgb_icc_profile();
  spec.end_markers = false;
  const auto pdf = pdf_file(spec);
  CHECK(patchy::pdf::has_photoshop_layers(pdf));
  const auto document = patchy::pdf::read_photoshop_layers(pdf, eight_bit_options());
  check_sample_document(document);
  CHECK(document.color_state().embedded_icc_profile == patchy::ora::detail::srgb_icc_profile());
}

void pdf_photoshop_layers_profile_and_resolution_come_from_the_pdf() {
  // The profile is the flattened picture's /ICCBased stream.
  Spec with_profile;
  with_profile.layer_data = layer_blocks(sample_layers(), 8);
  with_profile.icc_profile = patchy::ora::detail::srgb_icc_profile();
  const auto tagged = patchy::pdf::read_photoshop_layers(pdf_file(with_profile), eight_bit_options());
  CHECK(tagged.color_state().embedded_icc_profile == patchy::ora::detail::srgb_icc_profile());
  const auto untagged = patchy::pdf::read_photoshop_layers(sample_pdf(), eight_bit_options());
  CHECK(untagged.color_state().embedded_icc_profile.empty());

  // Bytes that are not a profile are left out rather than embedded.
  Spec bad_profile = with_profile;
  bad_profile.icc_profile.assign(300, 7);
  const auto without = patchy::pdf::read_photoshop_layers(pdf_file(bad_profile), eight_bit_options());
  CHECK(without.color_state().embedded_icc_profile.empty());

  // Data with no resolution record takes the page's: the page is the document at print size.
  Spec no_resolution;
  no_resolution.layer_data = layer_blocks(sample_layers(), 8);
  no_resolution.resources.clear();
  no_resolution.pixels_per_inch = 300.0;
  const auto printed = patchy::pdf::read_photoshop_layers(pdf_file(no_resolution), eight_bit_options());
  CHECK(std::abs(printed.print_settings().horizontal_ppi - 300.0) < 0.5);
  CHECK(std::abs(printed.print_settings().vertical_ppi - 300.0) < 0.5);
}

// The page and the private data carry the date of the save; a clearly later page date means
// another program changed the PDF. Photoshop opens the layers regardless, and so does Patchy,
// with a note. Photoshop's own save stamps the page a few seconds after the data (GitHub issue
// 776: 1 second in a CS6 file, 3 in a 2021 one), which is the same save and gets no note.
void pdf_photoshop_layers_note_a_page_changed_after_the_save() {
  const auto notes_for = [](const std::string& page_date, const std::string& data_date) {
    Spec spec;
    spec.layer_data = layer_blocks(sample_layers(), 8);
    spec.page_date = page_date;
    spec.data_date = data_date;
    std::vector<std::string> notices;
    auto options = eight_bit_options();
    options.notices = &notices;
    const auto document = patchy::pdf::read_photoshop_layers(pdf_file(spec), options);
    check_sample_document(document);
    return notices;
  };
  const std::string saved = "D:20261206120000+09'00'";
  // A day later: changed.
  const auto changed = notes_for("D:20261207120000+09'00'", saved);
  CHECK(changed.size() == 1U);
  CHECK(has_notice(changed, "changed after Photoshop saved it"));
  // The dates of the reporter's two files, and the same instant written in another time zone.
  CHECK(notes_for("D:20261207205908+03'00'", "D:20261207205907+03'00'").empty());
  CHECK(notes_for("D:20261207210826+03'00'", "D:20261207210823+03'00'").empty());
  CHECK(notes_for("D:20261206030000Z", saved).empty());
  // The edges of the gap, and a page date before the data's.
  CHECK(notes_for("D:20261206120100+09'00'", saved).empty());
  CHECK(has_notice(notes_for("D:20261206120101+09'00'", saved), "changed after Photoshop saved it"));
  CHECK(notes_for("D:20261206115900+09'00'", saved).empty());
  // Dates that are not PDF dates compare as text, as before.
  CHECK(notes_for("yesterday", "yesterday").empty());
  CHECK(has_notice(notes_for("yesterday", "today"), "changed after Photoshop saved it"));
  CHECK(has_notice(notes_for("D:20261206120001+09'00'", "sometime"), "changed after Photoshop saved it"));
}

// PDF dates: "D:YYYYMMDDHHmmSSOHH'mm'" with every part after the year optional.
void pdf_photoshop_layers_parse_pdf_dates() {
  using patchy::pdf::parse_pdf_date;
  CHECK(parse_pdf_date("D:19700101000000Z") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("19700101000000") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:1970") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:197001020000") == std::optional<std::int64_t>{86400});
  CHECK(parse_pdf_date("D:20000301000000Z") == std::optional<std::int64_t>{951868800});  // after a leap day
  // Local time is UTC plus the offset.
  CHECK(parse_pdf_date("D:19700101090000+09'00'") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:19700101090000+09'00") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:19700101090000+09") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:19691231183000-05'30'") == std::optional<std::int64_t>{0});
  CHECK(parse_pdf_date("D:20261207205908+03'00'") == std::optional<std::int64_t>{1796666348});
  CHECK(*parse_pdf_date("D:20261207205908+03'00'") - *parse_pdf_date("D:20261207205907+03'00'") == 1);
  // Not dates.
  for (const auto* text : {"", "D:", "D:20", "D:2026130100", "D:20261232", "D:202612072500", "D:2026120712",
                           "D:20261207120000?", "D:20261207120000+2", "D:20261207120000+99'00'", "yesterday"}) {
    const bool is_date = std::string_view(text) == "D:2026120712";
    CHECK(parse_pdf_date(text).has_value() == is_date);
  }
  using patchy::pdf::page_changed_after_photoshop_save;
  CHECK(patchy::pdf::kPhotoshopSaveDateSlackSeconds == 60);
  CHECK(!page_changed_after_photoshop_save("D:20261207120000Z", "D:20261207120000Z"));
  CHECK(!page_changed_after_photoshop_save("D:20261207120100Z", "D:20261207120000Z"));
  CHECK(page_changed_after_photoshop_save("D:20261207120101Z", "D:20261207120000Z"));
  CHECK(!page_changed_after_photoshop_save("D:20261207110000Z", "D:20261207120000Z"));
  CHECK(page_changed_after_photoshop_save("D:2027", "D:20261207120000Z"));
  CHECK(!page_changed_after_photoshop_save("same text", "same text"));
  CHECK(page_changed_after_photoshop_save("some text", "other text"));
}

// Saved channels ('Alph'): a rectangle of pixels and a fill for everything outside it.
void pdf_photoshop_layers_saved_channels_open() {
  for (const int depth : {8, 16}) {
    Spec spec;
    spec.depth = depth;
    spec.layer_data = layer_blocks(sample_layers(), depth);
    // What the layers alone make the reader say (the 16-bit sample converts to 8 bits):
    // the saved channels must add nothing to it.
    std::vector<std::string> layer_notices;
    auto layer_options = eight_bit_options();
    layer_options.notices = &layer_notices;
    (void)patchy::pdf::read_photoshop_layers(pdf_file(spec), layer_options);
    SavedChannelSpec masked;
    masked.name = u"Masked \u00FC";
    masked.id = 3;
    masked.top = 1;
    masked.left = 2;
    masked.bottom = 4;
    masked.right = 6;
    SavedChannelSpec selected;
    selected.name = u"Selected";
    selected.kind = "sele";
    selected.opacity = 77;
    selected.id = 4;
    selected.white_outside = true;
    selected.top = 0;
    selected.left = 0;
    selected.bottom = 2;
    selected.right = 3;
    selected.compression = 0;
    selected.value = 0;
    SavedChannelSpec spot;
    spot.name = u"Spot";
    spot.kind = "spot";
    spot.opacity = 255;
    spot.id = 5;
    spot.white_outside = true;
    SavedChannelSpec empty;
    empty.name = u"Empty";
    empty.id = 6;
    append_block(spec.layer_data, "Alph", saved_channels_block({masked, selected, spot, empty}, depth));
    // The spot channel's pixels are a picture of their own, not part of the block.
    const auto sample_bytes = static_cast<std::size_t>(depth / 8);
    std::vector<std::uint8_t> spot_plane(8U * 6U * sample_bytes, 200);
    for (std::size_t byte = 0; byte < sample_bytes; ++byte) {
      spot_plane[(3U * 8U + 4U) * sample_bytes + byte] = 10;
    }
    spec.spot_planes.push_back(spot_plane);

    std::vector<std::string> notices;
    auto options = eight_bit_options();
    options.notices = &notices;
    const auto document = patchy::pdf::read_photoshop_layers(pdf_file(spec), options);
    check_sample_document(document);
    if (notices != layer_notices) {
      for (const auto& notice : notices) {
        std::cerr << "notice at " << depth << " bits: " << notice << std::endl;
      }
    }
    CHECK(notices == layer_notices);
    const auto& channels = document.channels();
    CHECK(channels.size() == 4U);
    if (channels.size() != 4U) {
      continue;
    }
    CHECK(channels[0].name() == "Masked \xC3\xBC");
    CHECK(channels[0].kind() == patchy::DocumentChannelKind::Alpha);
    CHECK(channels[0].display_info().color_indicates == patchy::DocumentChannelColorIndicates::MaskedAreas);
    CHECK(std::abs(channels[0].display_info().opacity - 0.5F) < 0.01F);
    CHECK(channels[0].pixels().width() == 8 && channels[0].pixels().height() == 6);
    CHECK(channels[0].pixels().pixel(2, 1)[0] == 255);
    CHECK(channels[0].pixels().pixel(5, 3)[0] == 255);
    CHECK(channels[0].pixels().pixel(1, 1)[0] == 0);
    CHECK(channels[0].pixels().pixel(6, 3)[0] == 0);
    CHECK(channels[0].pixels().pixel(2, 4)[0] == 0);

    CHECK(channels[1].name() == "Selected");
    CHECK(channels[1].display_info().color_indicates == patchy::DocumentChannelColorIndicates::SelectedAreas);
    CHECK(std::abs(channels[1].display_info().opacity - 0.3F) < 0.01F);
    CHECK(channels[1].pixels().pixel(0, 0)[0] == 0);
    CHECK(channels[1].pixels().pixel(2, 1)[0] == 0);
    CHECK(channels[1].pixels().pixel(3, 1)[0] == 255);
    CHECK(channels[1].pixels().pixel(7, 5)[0] == 255);

    CHECK(channels[2].name() == "Spot");
    CHECK(channels[2].kind() == patchy::DocumentChannelKind::Spot);
    CHECK(channels[2].pixels().pixel(4, 3)[0] == 10);
    CHECK(channels[2].pixels().pixel(0, 0)[0] == 200);
    CHECK(channels[2].pixels().pixel(7, 5)[0] == 200);

    CHECK(channels[3].name() == "Empty");
    CHECK(channels[3].pixels().pixel(4, 3)[0] == 0);
  }
}

// Saved channels in a form the reader does not know are left out with one note; the layers
// still open.
void pdf_photoshop_layers_unreadable_saved_channels_are_left_out_with_a_note() {
  SavedChannelSpec zipped;
  zipped.top = 0;
  zipped.left = 0;
  zipped.bottom = 2;
  zipped.right = 2;
  zipped.compression = 0;
  auto block = saved_channels_block({zipped}, 8);
  // The compression code sits after the four rectangle fields of the 'data' sub-block.
  const std::string_view data_key = "8BIMdata";
  const auto at = std::search(block.begin(), block.end(), data_key.begin(), data_key.end());
  CHECK(at != block.end());
  if (at == block.end()) {
    return;
  }
  *(at + 12 + 16 + 1) = 3;  // ZIP with prediction
  for (const bool cut_short : {false, true}) {
    Spec spec;
    spec.layer_data = layer_blocks(sample_layers(), 8);
    auto damaged = block;
    if (cut_short) {
      damaged.resize(damaged.size() / 2U);
    }
    append_block(spec.layer_data, "Alph", damaged);
    std::vector<std::string> notices;
    auto options = eight_bit_options();
    options.notices = &notices;
    const auto document = patchy::pdf::read_photoshop_layers(pdf_file(spec), options);
    check_sample_document(document);
    CHECK(document.channels().empty());
    CHECK(notices.size() == 1U);
    CHECK(has_notice(notices, "saved channels"));
  }
  // A spot channel whose picture is missing, or of another size.
  SavedChannelSpec spot;
  spot.kind = "spot";
  for (const std::size_t plane_bytes : {std::size_t{0}, std::size_t{10}}) {
    Spec spec;
    spec.layer_data = layer_blocks(sample_layers(), 8);
    append_block(spec.layer_data, "Alph", saved_channels_block({spot}, 8));
    if (plane_bytes != 0U) {
      spec.spot_planes.push_back(std::vector<std::uint8_t>(plane_bytes, 1));
    }
    std::vector<std::string> notices;
    auto options = eight_bit_options();
    options.notices = &notices;
    const auto document = patchy::pdf::read_photoshop_layers(pdf_file(spec), options);
    check_sample_document(document);
    CHECK(document.channels().empty());
    CHECK(notices.size() == 1U);
    CHECK(has_notice(notices, "saved channels"));
  }
}

// Damaged and hostile files: truncations and a deterministic set of byte flips, in the file
// and inside the layer data before it is compressed, either open or throw; nothing crashes,
// hangs or allocates wildly.
void pdf_photoshop_layers_damaged_data_throws_or_opens() {
  std::uint64_t state = 0x70646670736CULL;
  const auto next = [&state] {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  const auto attempt = [](const std::vector<std::uint8_t>& pdf) {
    (void)patchy::pdf::has_photoshop_layers(pdf);
    try {
      (void)patchy::pdf::read_photoshop_layers(pdf, eight_bit_options());
    } catch (const std::exception&) {
    }
  };
  Spec spec;
  spec.layer_data = layer_blocks(sample_layers(), 8);
  SavedChannelSpec channel;
  channel.top = 1;
  channel.left = 1;
  channel.bottom = 5;
  channel.right = 7;
  append_block(spec.layer_data, "Alph", saved_channels_block({channel}, 8));
  const auto pdf = pdf_file(spec);
  std::size_t attempts = 0;
  for (std::size_t cut = 0; cut < pdf.size(); cut += 7) {
    attempt(std::vector<std::uint8_t>(pdf.begin(), pdf.begin() + static_cast<std::ptrdiff_t>(cut)));
    ++attempts;
  }
  for (int round = 0; round < 600; ++round) {
    auto mutated = pdf;
    const auto flips = 1 + static_cast<int>(next() % 4U);
    for (int flip = 0; flip < flips; ++flip) {
      mutated[static_cast<std::size_t>(next() % mutated.size())] = static_cast<std::uint8_t>(next() & 0xFFU);
    }
    attempt(mutated);
    ++attempts;
  }
  for (int round = 0; round < 1200; ++round) {
    auto inner = spec;
    const auto flips = 1 + static_cast<int>(next() % 4U);
    for (int flip = 0; flip < flips; ++flip) {
      inner.layer_data[static_cast<std::size_t>(next() % inner.layer_data.size())] =
          static_cast<std::uint8_t>(next() & 0xFFU);
    }
    if (round % 3 == 0) {
      inner.layer_data.resize(static_cast<std::size_t>(next() % inner.layer_data.size()));
      inner.declared_length = inner.layer_data.size();
    }
    attempt(pdf_file(inner));
    ++attempts;
  }
  CHECK(attempts > 1800U);
}

void pdf_photoshop_layers_unicode_path_opens() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"photoshop-pdf");
  for (const auto stem : patchy::test::kUnicodePathStems) {
    const auto path = dir / patchy::test::unicode_path_piece(std::u8string(stem) + u8".pdf");
    {
      std::ofstream file(path, std::ios::binary);
      const auto pdf = sample_pdf();
      file.write(reinterpret_cast<const char*>(pdf.data()), static_cast<std::streamsize>(pdf.size()));
    }
    const auto document = patchy::pdf::read_photoshop_layers_file(path, eight_bit_options());
    check_sample_document(document);
  }
}

// The decoder limits the reader relies on: the head of a stream, and a stated size.
void pdf_photoshop_layers_inflate_limits() {
  std::vector<std::uint8_t> data(200000);
  for (std::size_t index = 0; index < data.size(); ++index) {
    data[index] = static_cast<std::uint8_t>((index * 7U) ^ (index >> 9U));
  }
  const auto encoded = deflate(data);
  const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size());
  patchy::pdf::InflateLimits head;
  head.stop_after = 64;
  const auto first = patchy::pdf::inflate_bytes(bytes, head);
  CHECK(first.ok());
  CHECK(first.data.size() >= 64U && first.data.size() < data.size());
  CHECK(std::equal(first.data.begin(), first.data.end(), data.begin()));
  patchy::pdf::InflateLimits small;
  small.maximum_bytes = 1000;
  CHECK(!patchy::pdf::inflate_bytes(bytes, small).ok());
  patchy::pdf::InflateLimits exact;
  exact.maximum_bytes = data.size();
  const auto whole = patchy::pdf::inflate_bytes(bytes, exact);
  CHECK(whole.ok());
  CHECK(whole.data == data);
  CHECK(patchy::pdf::inflate_bytes(bytes).data == data);
}

// Photoshop writes its 16-bit pictures (a 16-bit document's spot channels among them) with
// TIFF horizontal differencing over whole big-endian samples, carries included.
void pdf_photoshop_layers_tiff_predictor_adds_sixteen_bit_samples() {
  std::vector<std::uint8_t> gray{0x00, 0xFF, 0x00, 0x01, 0xFF, 0xFF,   // 0x00FF, +1, -1
                                 0x12, 0x34, 0x00, 0x00, 0x00, 0x01};  // 0x1234, +0, +1
  const auto undone = patchy::pdf::undo_predictor(std::move(gray), 2, 1, 16, 3);
  CHECK(undone.ok());
  const std::vector<std::uint8_t> expected{0x00, 0xFF, 0x01, 0x00, 0x00, 0xFF,  //
                                           0x12, 0x34, 0x12, 0x34, 0x12, 0x35};
  CHECK(undone.data == expected);
  // Two components: each adds the same component of the pixel before.
  std::vector<std::uint8_t> pairs{0x10, 0x00, 0x20, 0x00, 0x00, 0x01, 0xFF, 0xFF, 0x00, 0x02, 0x00, 0x02};
  const auto two = patchy::pdf::undo_predictor(std::move(pairs), 2, 2, 16, 3);
  CHECK(two.ok());
  const std::vector<std::uint8_t> two_expected{0x10, 0x00, 0x20, 0x00, 0x10, 0x01, 0x1F, 0xFF, 0x10, 0x03, 0x20, 0x01};
  CHECK(two.data == two_expected);
  // Eight-bit samples keep adding byte by byte.
  const auto bytes = patchy::pdf::undo_predictor({10, 1, 255}, 2, 1, 8, 3);
  CHECK(bytes.data == (std::vector<std::uint8_t>{10, 11, 10}));
}

std::vector<std::uint8_t> file_bytes(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

void collect_layers(const std::vector<Layer>& layers, std::vector<const Layer*>& out) {
  for (const auto& layer : layers) {
    out.push_back(&layer);
    collect_layers(layer.children(), out);
  }
}

// Every layer of `from_pdf` against the PSD Photoshop saved from the same document, then
// the two renders. 16-bit masks are stored over other rectangles in the two files, so the
// mask is compared through the render.
void check_same_document(const Document& from_pdf, const Document& reference, std::string_view label) {
  CHECK(from_pdf.width() == reference.width() && from_pdf.height() == reference.height());
  CHECK(from_pdf.color_state().bit_depth == reference.color_state().bit_depth);
  CHECK(from_pdf.color_state().embedded_icc_profile == reference.color_state().embedded_icc_profile);
  CHECK(std::abs(from_pdf.print_settings().horizontal_ppi - reference.print_settings().horizontal_ppi) < 0.01);
  std::vector<const Layer*> ours;
  std::vector<const Layer*> theirs;
  collect_layers(from_pdf.layers(), ours);
  collect_layers(reference.layers(), theirs);
  CHECK(!ours.empty());
  CHECK(ours.size() == theirs.size());
  for (std::size_t index = 0; index < std::min(ours.size(), theirs.size()); ++index) {
    CHECK(ours[index]->name() == theirs[index]->name());
    CHECK(ours[index]->kind() == theirs[index]->kind());
    CHECK(ours[index]->blend_mode() == theirs[index]->blend_mode());
    CHECK(ours[index]->opacity() == theirs[index]->opacity());
    CHECK(ours[index]->visible() == theirs[index]->visible());
    CHECK(ours[index]->mask().has_value() == theirs[index]->mask().has_value());
    CHECK(ours[index]->layer_style().drop_shadows.size() == theirs[index]->layer_style().drop_shadows.size());
    const auto& a = ours[index]->pixels();
    const auto& b = theirs[index]->pixels();
    CHECK(a.width() == b.width() && a.height() == b.height());
    CHECK(std::equal(a.data().begin(), a.data().end(), b.data().begin(), b.data().end()));
  }
  const patchy::Compositor compositor;
  std::vector<std::uint8_t> our_alpha;
  std::vector<std::uint8_t> their_alpha;
  const auto our_render = compositor.flatten_rgb8(from_pdf, &our_alpha);
  const auto their_render = compositor.flatten_rgb8(reference, &their_alpha);
  CHECK(std::equal(our_render.data().begin(), our_render.data().end(), their_render.data().begin(),
                   their_render.data().end()));
  CHECK(our_alpha == their_alpha);

  const auto& our_channels = from_pdf.channels();
  const auto& their_channels = reference.channels();
  CHECK(our_channels.size() == their_channels.size());
  for (std::size_t index = 0; index < std::min(our_channels.size(), their_channels.size()); ++index) {
    CHECK(our_channels[index].name() == their_channels[index].name());
    CHECK(our_channels[index].kind() == their_channels[index].kind());
    CHECK(our_channels[index].photoshop_identifier() == their_channels[index].photoshop_identifier());
    CHECK(our_channels[index].display_info().color_indicates == their_channels[index].display_info().color_indicates);
    CHECK(our_channels[index].display_info().opacity == their_channels[index].display_info().opacity);
    CHECK(our_channels[index].display_info().color.red == their_channels[index].display_info().color.red);
    CHECK(our_channels[index].display_info().color.green == their_channels[index].display_info().color.green);
    const auto& a = our_channels[index].pixels();
    const auto& b = their_channels[index].pixels();
    CHECK(a.width() == b.width() && a.height() == b.height());
    const auto difference = std::mismatch(a.data().begin(), a.data().end(), b.data().begin(), b.data().end());
    if (difference.first != a.data().end() || difference.second != b.data().end()) {
      std::cerr << label << ": channel " << index << " '" << our_channels[index].name()
                << "' differs from the PSD's at byte "
                << (difference.first - a.data().begin()) << " of " << a.data().size() << " (PSD " << b.data().size()
                << ")" << std::endl;
    }
    CHECK(std::equal(a.data().begin(), a.data().end(), b.data().begin(), b.data().end()));
  }
}

std::filesystem::path photoshop_fixture_dir() {
  return patchy::test::local_fixtures_root() / "pdf" / "photoshop-editable";
}

// Photoshop 2027's own files (scripts in the fixture folder): each PDF saved with "Preserve
// Photoshop Editing Capabilities" opens as the PSD saved from the same document does.
void pdf_photoshop_layers_photoshop_files_match_their_psds_if_available() {
  const auto dir = photoshop_fixture_dir();
  patchy::test::skip_unless_exists(dir / "rgb8-editable.pdf");
  for (const auto* stem : {"rgb8", "rgb16", "cmyk8", "gray8", "lab8", "rgb8-transparent", "rgb8-alpha", "rgb8-jpeg"}) {
    const auto pdf = file_bytes(dir / (std::string(stem) + "-editable.pdf"));
    CHECK(patchy::pdf::has_photoshop_layers(pdf));
    for (const bool keep_depth : {false, true}) {
      std::vector<std::string> notices;
      patchy::psd::ReadOptions options;
      options.keep_bit_depth = keep_depth;
      options.notices = &notices;
      const auto from_pdf = patchy::pdf::read_photoshop_layers(pdf, options);
      patchy::psd::ReadOptions reference_options;
      reference_options.keep_bit_depth = keep_depth;
      const auto reference =
          patchy::psd::DocumentIo::read(file_bytes(dir / (std::string(stem) + ".psd")), reference_options);
      check_same_document(from_pdf, reference, stem);
      CHECK(!has_notice(notices, "changed after Photoshop saved it"));
      CHECK(!has_notice(notices, "saved channels"));
    }
  }
  // The option off: no private data. A flat document with the option on: no layer block.
  for (const auto* name : {"rgb8-plain.pdf", "rgb16-plain.pdf", "cmyk8-plain.pdf"}) {
    CHECK(!patchy::pdf::has_photoshop_layers(file_bytes(dir / name)));
  }
  // Edited after the save: the layers open as Photoshop opens them, with a note only when
  // the page's date moved.
  std::vector<std::string> notices;
  auto options = eight_bit_options();
  options.notices = &notices;
  const auto changed = patchy::pdf::read_photoshop_layers(file_bytes(dir / "rgb8-editable-page-changed.pdf"), options);
  CHECK(changed.layers().size() == 7U);
  CHECK(!has_notice(notices, "changed after Photoshop saved it"));
  const auto later = patchy::pdf::read_photoshop_layers(file_bytes(dir / "rgb8-editable-pagedate-later.pdf"), options);
  CHECK(later.layers().size() == 7U);
  CHECK(has_notice(notices, "changed after Photoshop saved it"));
}

// The reporter's files from GitHub issue 776 (Photoshop CS6 and 2021, unchanged since their
// save): the layers open with no "changed" note.
void pdf_photoshop_layers_issue_776_photoshop_saves_get_no_changed_note_if_available() {
  const auto dir = photoshop_fixture_dir();
  patchy::test::skip_unless_exists(dir / "issue-776-fish-cs6-editable.pdf");
  patchy::test::skip_unless_exists(dir / "issue-776-psd-large-ps2021-editable.pdf");
  for (const auto* name : {"issue-776-fish-cs6-editable.pdf", "issue-776-psd-large-ps2021-editable.pdf"}) {
    const auto pdf = file_bytes(dir / name);
    CHECK(patchy::pdf::has_photoshop_layers(pdf));
    std::vector<std::string> notices;
    patchy::psd::ReadOptions options;
    options.notices = &notices;
    const auto document = patchy::pdf::read_photoshop_layers(pdf, options);
    CHECK(!document.layers().empty());
    CHECK(!has_notice(notices, "changed after Photoshop saved it"));
  }
}

// Saved channels (alpha and spot, flat and painted, white or black outside their stored
// rectangle) and a flat document, from Photoshop 2027.
void pdf_photoshop_layers_photoshop_saved_channels_match_their_psds_if_available() {
  const auto dir = photoshop_fixture_dir();
  patchy::test::skip_unless_exists(dir / "channels-rgb8-editable.pdf");
  for (const auto* stem :
       {"channels-rgb8", "channel-rgb16", "channel-transparent", "channel-cmyk8", "spots-rgb8", "spots-rgb16"}) {
    const auto pdf = file_bytes(dir / (std::string(stem) + "-editable.pdf"));
    CHECK(patchy::pdf::has_photoshop_layers(pdf));
    for (const bool keep_depth : {false, true}) {
      std::vector<std::string> notices;
      patchy::psd::ReadOptions options;
      options.keep_bit_depth = keep_depth;
      options.notices = &notices;
      const auto from_pdf = patchy::pdf::read_photoshop_layers(pdf, options);
      patchy::psd::ReadOptions reference_options;
      reference_options.keep_bit_depth = keep_depth;
      const auto reference =
          patchy::psd::DocumentIo::read(file_bytes(dir / (std::string(stem) + ".psd")), reference_options);
      CHECK(!from_pdf.channels().empty());
      check_same_document(from_pdf, reference, stem);
      CHECK(!has_notice(notices, "saved channels"));
    }
  }
  CHECK(!patchy::pdf::has_photoshop_layers(file_bytes(dir / "flat-rgb8-editable.pdf")));
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_photoshop_layers_tests() {
  return {
      {"pdf_photoshop_layers_open_with_groups_masks_effects_and_names",
       pdf_photoshop_layers_open_with_groups_masks_effects_and_names},
      {"pdf_photoshop_layers_stream_matches_the_layered_tiff", pdf_photoshop_layers_stream_matches_the_layered_tiff},
      {"pdf_photoshop_layers_sixteen_bit_keeps_its_depth", pdf_photoshop_layers_sixteen_bit_keeps_its_depth},
      {"pdf_photoshop_layers_absent_or_unsupported_layouts_are_refused",
       pdf_photoshop_layers_absent_or_unsupported_layouts_are_refused},
      {"pdf_photoshop_layers_flate_streams_without_end_markers_open",
       pdf_photoshop_layers_flate_streams_without_end_markers_open},
      {"pdf_photoshop_layers_profile_and_resolution_come_from_the_pdf",
       pdf_photoshop_layers_profile_and_resolution_come_from_the_pdf},
      {"pdf_photoshop_layers_note_a_page_changed_after_the_save",
       pdf_photoshop_layers_note_a_page_changed_after_the_save},
      {"pdf_photoshop_layers_parse_pdf_dates", pdf_photoshop_layers_parse_pdf_dates},
      {"pdf_photoshop_layers_issue_776_photoshop_saves_get_no_changed_note_if_available",
       pdf_photoshop_layers_issue_776_photoshop_saves_get_no_changed_note_if_available},
      {"pdf_photoshop_layers_saved_channels_open", pdf_photoshop_layers_saved_channels_open},
      {"pdf_photoshop_layers_unreadable_saved_channels_are_left_out_with_a_note",
       pdf_photoshop_layers_unreadable_saved_channels_are_left_out_with_a_note},
      {"pdf_photoshop_layers_damaged_data_throws_or_opens", pdf_photoshop_layers_damaged_data_throws_or_opens},
      {"pdf_photoshop_layers_unicode_path_opens", pdf_photoshop_layers_unicode_path_opens},
      {"pdf_photoshop_layers_inflate_limits", pdf_photoshop_layers_inflate_limits},
      {"pdf_photoshop_layers_tiff_predictor_adds_sixteen_bit_samples",
       pdf_photoshop_layers_tiff_predictor_adds_sixteen_bit_samples},
      {"pdf_photoshop_layers_photoshop_files_match_their_psds_if_available",
       pdf_photoshop_layers_photoshop_files_match_their_psds_if_available},
      {"pdf_photoshop_layers_photoshop_saved_channels_match_their_psds_if_available",
       pdf_photoshop_layers_photoshop_saved_channels_match_their_psds_if_available},
  };
}
