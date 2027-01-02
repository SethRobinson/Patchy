// "Fit lines to width" (docs/text-fit-lines.md) outside the window: the setting's text form, and the PSD image
// resource that brings it back only for text nobody changed.
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_fit_lines.hpp"
#include "core_test_support.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::TextFitLines;

patchy::Layer fitted_layer(patchy::Document& document, std::string_view name, const TextFitLines& fit) {
  patchy::Layer layer(document.allocate_layer_id(), std::string(name), patchy::test::solid_rgba(200, 60, 0, 0, 0, 0));
  auto& metadata = layer.metadata();
  metadata[patchy::kLayerMetadataText] = "WIDE\nA WHOLE LINE";
  metadata[patchy::kLayerMetadataTextFont] = "Arial";
  metadata[patchy::kLayerMetadataTextSize] = "68";
  metadata[patchy::kLayerMetadataTextColor] = "#202020";
  metadata[patchy::kLayerMetadataTextBold] = "false";
  metadata[patchy::kLayerMetadataTextItalic] = "false";
  metadata[patchy::kLayerMetadataTextAntiAlias] = "3";
  metadata[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  metadata[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
  metadata[patchy::kLayerMetadataTextFlow] = "box";
  metadata[patchy::kLayerMetadataTextBoxWidth] = "200";
  metadata[patchy::kLayerMetadataTextBoxHeight] = "120";
  metadata[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t5\t68.253\t0\t0\t#202020\tArial\n5\t12\t24.517\t0\t0\t#202020\tArial";
  metadata[patchy::kLayerMetadataTextFitLines] = patchy::serialize_text_fit_lines(fit);
  return layer;
}

std::optional<std::vector<std::uint8_t>> fit_resource(const std::vector<std::uint8_t>& file) {
  patchy::psd::BigEndianReader reader(file);
  (void)patchy::psd::read_header(reader);
  reader.skip(reader.read_u32());
  return patchy::psd::find_image_resource_payload(reader.read_bytes(reader.read_u32()), 4217);
}

std::string setting_of(const patchy::Layer& layer) {
  const auto fit = patchy::text_fit_lines_for_layer(layer);
  return fit.has_value() ? patchy::serialize_text_fit_lines(*fit) : "-";
}

void text_fit_lines_setting_round_trips() {
  for (const auto& fit : {TextFitLines{}, TextFitLines{true, 1.0, 0.25}, TextFitLines{true, 0.1, 1.0 / 3.0},
                          TextFitLines{false, 3.0, 0.0}}) {
    CHECK(patchy::parse_text_fit_lines(patchy::serialize_text_fit_lines(fit)) == fit);
  }
  CHECK(patchy::serialize_text_fit_lines(TextFitLines{true, 1.0, 0.25}) == "v1 on 1 0.25");
  CHECK(patchy::parse_text_fit_lines("v1 on 9 -1") == (TextFitLines{true, 3.0, 0.0}));
  for (const auto* wrong : {"", "on", "v2 on 1 0.25", "v1 on", "v1 on 1", "v1 on one 0.25", "v1 on nan 0.25"}) {
    CHECK(!patchy::parse_text_fit_lines(wrong).has_value());
  }
  const auto standard = patchy::normalized_text_fit_lines(
      {true, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()});
  CHECK(standard == (TextFitLines{true, 1.0, 0.25}));

  // It belongs to horizontal text in a rectangular box; anywhere else it is not there.
  patchy::Document document(240, 160, patchy::PixelFormat::rgb8());
  auto layer = fitted_layer(document, "Fitted", {true, 1.5, 0.5});
  CHECK(setting_of(layer) == "v1 on 1.5 0.5");
  auto vertical = layer;
  vertical.metadata()[patchy::kLayerMetadataTextOrientation] = patchy::kTextOrientationVertical;
  CHECK(setting_of(vertical) == "-");
  auto point = layer;
  point.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  CHECK(setting_of(point) == "-");
}

// The file holds ordinary text with the size of every line, and the setting beside it in resource 4217.
void psd_fit_lines_setting_returns_with_its_text() {
  const TextFitLines fit{true, 0.8, 1.0 / 3.0};
  patchy::Document document(240, 160, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Paper", patchy::test::solid_rgb(240, 160, 255, 255, 255));
  document.add_layer(fitted_layer(document, "Fitted", fit));
  const auto file = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto resource = fit_resource(file);
  CHECK(resource.has_value());
  if (!resource.has_value()) {
    return;
  }
  CHECK(resource->size() == 12U + 36U + 2U * 8U);

  const auto reread = patchy::psd::DocumentIo::read(file);
  const auto& layer = reread.layers().back();
  CHECK(setting_of(layer) == patchy::serialize_text_fit_lines(fit));
  CHECK(!patchy::layer_is_photoshop_dynamic_text(layer));
  CHECK(layer.metadata().at(patchy::kLayerMetadataText) == "WIDE\nA WHOLE LINE");
  // An untouched layer keeps it through the next save, and a large document has it too.
  CHECK(fit_resource(patchy::psd::DocumentIo::write_layered_rgb8(reread)) == resource);

  // Text that is not what Patchy saved is taken as the file has it.
  const auto after = [&](const auto& change) {
    auto other = patchy::psd::DocumentIo::read(file);
    auto& text = other.layers().back();
    text.metadata().erase(patchy::kLayerMetadataTextFitLines);
    change(text.metadata());
    patchy::psd::apply_fit_lines_resource(other, *resource);
    return setting_of(std::as_const(other).layers().back());
  };
  const auto same = patchy::serialize_text_fit_lines(fit);
  const auto runs = [](const char* first, const char* second) {
    return std::string("v1\n0\t5\t") + first + "\t0\t0\t#202020\tArial\n5\t12\t" + second + "\t0\t0\t#202020\tArial";
  };
  CHECK(after([](auto&) {}) == same);
  CHECK(after([&](auto& metadata) { metadata[patchy::kLayerMetadataTextRuns] = runs("68.25", "24.52"); }) == same);
  CHECK(after([&](auto& metadata) { metadata[patchy::kLayerMetadataTextRuns] = runs("68.25", "26"); }) == "-");
  CHECK(after([&](auto& metadata) { metadata[patchy::kLayerMetadataTextRuns] = runs("40", "24.52"); }) == "-");
  CHECK(after([](auto& metadata) { metadata[patchy::kLayerMetadataText] = "WIDE\nA WHOLE LANE"; }) == "-");
  CHECK(after([](auto& metadata) { metadata[patchy::kLayerMetadataText] = "WIDE\nA WHOLE LINE\n"; }) == "-");
  CHECK(after([](auto& metadata) { metadata[patchy::kLayerMetadataTextBoxWidth] = "260"; }) == "-");
  CHECK(after([](auto& metadata) { metadata[patchy::kLayerMetadataTextFlow] = "point"; }) == "-");

  // A malformed record is ignored as a whole.
  const auto read_with = [&](const std::vector<std::uint8_t>& payload) {
    auto other = patchy::psd::DocumentIo::read(file);
    other.layers().back().metadata().erase(patchy::kLayerMetadataTextFitLines);
    patchy::psd::apply_fit_lines_resource(other, payload);
    return setting_of(std::as_const(other).layers().back());
  };
  for (const auto& [offset, value] : {std::pair{0U, 0U}, std::pair{5U, 2U}, std::pair{7U, 1U}, std::pair{11U, 2U},
                                      std::pair{16U, 0x7FU}, std::pair{47U, 200U}, std::pair{44U, 0xFFU}}) {
    auto corrupt = *resource;
    corrupt[offset] = static_cast<std::uint8_t>(value);
    CHECK(read_with(corrupt) == "-");
  }
  for (const auto size : {0U, 11U, 12U, 40U, static_cast<unsigned>(resource->size() - 1U)}) {
    CHECK(read_with({resource->begin(), resource->begin() + size}) == "-");
  }
  auto longer = *resource;
  longer.push_back(0);
  CHECK(read_with(longer) == "-");

  // Nothing is written for text without the setting, or with it off.
  auto& metadata = document.layers().back().metadata();
  metadata[patchy::kLayerMetadataTextFitLines] = patchy::serialize_text_fit_lines({false, 2.0, 0.5});
  CHECK(!fit_resource(patchy::psd::DocumentIo::write_layered_rgb8(document)).has_value());
  auto turned_off = reread;
  turned_off.layers().back().metadata().erase(patchy::kLayerMetadataTextFitLines);
  CHECK(!fit_resource(patchy::psd::DocumentIo::write_layered_rgb8(turned_off)).has_value());
}

}  // namespace

std::vector<patchy::test::TestCase> text_fit_lines_tests() {
  return {
      {"text_fit_lines_setting_round_trips", text_fit_lines_setting_round_trips},
      {"psd_fit_lines_setting_returns_with_its_text", psd_fit_lines_setting_returns_with_its_text},
  };
}
