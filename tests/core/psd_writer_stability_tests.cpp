#include <string_view>
#include "core/adjustment_layer.hpp"
#include "core/document.hpp"
#include "core/vector_compound.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "psd/psd_io_internal.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/ilbm_document_io.hpp"
#include "formats/pcx_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <exception>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>
#include "core_test_support.hpp"
#include "psd_test_support.hpp"
#include "test_groups.hpp"

namespace {

using patchy::test::PsdLayerChannelRecord;
using patchy::test::arrows_fixture_path;
using patchy::test::find_layer_named;
using patchy::test::psd_first_layer_extra_data;
using patchy::test::psd_layer_block_payload;
using patchy::test::psd_layer_channel_records;
using patchy::test::psd_layer_extra_data;
using patchy::test::solid_rgb;
using patchy::test::solid_rgba;

void psb_write_accepts_over_30k_dimension_psd_rejects() {
  patchy::Document document(30001, 1, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Wide", solid_rgb(30001, 1, 5, 6, 7));
  bool psd_threw = false;
  try {
    (void)patchy::psd::DocumentIo::write_layered_rgb8(document);
  } catch (const std::exception&) {
    psd_threw = true;
  }
  CHECK(psd_threw);  // over the 30k PSD cap: the writer must direct users to .psb

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, patchy::psd::WriteOptions{true});
  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.width() == 30001);
  CHECK(read.layers().size() == 1);
  const auto* px = read.layers().front().pixels().pixel(30000, 0);
  CHECK(px[0] == 5 && px[1] == 6 && px[2] == 7);
}

void psd_layered_writer_bytes_are_stable() {
  // PSB support threads a large_document flag through every PSD length/RLE write
  // site; this FNV-1a pin proves the default PSD path emits the exact same bytes.
  // Re-pin only for deliberate format changes (the failure output prints the hash).
  patchy::Document document(8, 6, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Base", solid_rgb(8, 6, 250, 240, 20));
  patchy::Layer top(document.allocate_layer_id(), "Top", solid_rgba(4, 3, 10, 20, 30, 200));
  top.set_bounds(patchy::Rect{2, 1, 4, 3});
  top.set_opacity(0.5F);
  top.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"fxrp", std::vector<std::uint8_t>(16, 3)});
  document.add_layer(std::move(top));
  document.metadata().unknown_psd_resources.push_back(
      patchy::UnknownPsdBlock{"lnk2", {9, 9, 9, 9, 9, 9, 9, 9}});
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::uint64_t hash = 1469598103934665603ULL;
  for (const auto byte : bytes) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  constexpr std::uint64_t kExpected = 0xe7ed1d1689e2c94dULL;
  if (hash != kExpected) {
    std::cout << "psd layered writer hash: 0x" << std::hex << hash << std::dec << " size " << bytes.size() << "\n";
  }
  CHECK(hash == kExpected);
}

void psd_layered_write_keeps_merged_transparency_in_composite() {
  // Regression for the July 2026 "smart object turns transparent parts black" bug: the
  // layered writer matted the merged composite onto black and dropped its alpha, so any
  // reader trusting the stored composite (the smart-object preview decode, external
  // thumbnailers) saw an opaque black canvas. A transparent flatten now writes
  // Photoshop's shape: four channels with resource 1006 naming the extra one
  // "Transparency".
  for (const bool large_document : {false, true}) {
    patchy::Document document(8, 6, patchy::PixelFormat::rgb8());
    auto pixels = solid_rgba(4, 3, 240, 120, 20, 255);
    auto* semi = pixels.pixel(3, 2);
    semi[0] = 20;
    semi[1] = 200;
    semi[2] = 60;
    semi[3] = 128;
    patchy::Layer layer(document.allocate_layer_id(), "Paint Layer", std::move(pixels));
    layer.set_bounds(patchy::Rect{2, 1, 4, 3});
    document.add_layer(std::move(layer));

    patchy::psd::WriteOptions options;
    options.large_document = large_document;
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, options);
    CHECK(bytes[12] == 0);
    CHECK(bytes[13] == 4);  // the merged composite carries the transparency channel

    // The layer count is NEGATIVE: the spec's "first alpha channel is the merged
    // transparency" flag, without which Photoshop shows a phantom saved channel.
    const auto read_u32_be = [&bytes](std::size_t offset) {
      return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
             (static_cast<std::uint32_t>(bytes[offset + 1]) << 16U) |
             (static_cast<std::uint32_t>(bytes[offset + 2]) << 8U) | static_cast<std::uint32_t>(bytes[offset + 3]);
    };
    std::size_t offset = 26;
    offset += 4U + read_u32_be(offset);                     // color mode data
    offset += 4U + read_u32_be(offset);                     // image resources
    offset += large_document ? 8U : 4U;                     // layer+mask section length
    offset += large_document ? 8U : 4U;                     // layer info length
    const auto layer_count =
        static_cast<std::int16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8U) | bytes[offset + 1]);
    CHECK(layer_count == -1);

    // The flat-composite read (the smart-object preview path) recovers the canvas
    // alpha as a document-alpha mask over the straight (unmatted) colors.
    patchy::psd::ReadOptions flat_options;
    flat_options.prefer_flat_composite = true;
    const auto flat = patchy::psd::DocumentIo::read(bytes, flat_options);
    CHECK(flat.layers().size() == 1);
    const auto& background = flat.layers().front();
    CHECK(background.mask().has_value());
    const auto& mask_pixels = background.mask()->pixels;
    CHECK(mask_pixels.pixel(0, 0)[0] == 0);    // transparent canvas corner
    CHECK(mask_pixels.pixel(2, 1)[0] == 255);  // opaque block
    CHECK(std::abs(static_cast<int>(mask_pixels.pixel(5, 3)[0]) - 128) <= 1);  // semi pixel coverage
    CHECK(background.pixels().pixel(2, 1)[0] == 240);
    CHECK(std::abs(static_cast<int>(background.pixels().pixel(5, 3)[1]) - 200) <= 1);  // straight color

    // A normal layered open never adopts the "Transparency" channel as a layer mask
    // (it is merged canvas alpha, not a saved channel; the layers own transparency).
    const auto layered = patchy::psd::DocumentIo::read(bytes);
    CHECK(layered.layers().size() == 1);
    CHECK(!layered.layers().front().mask().has_value());
    CHECK(layered.layers().front().pixels().pixel(0, 0)[3] == 255);
  }
}

void psd_legacy_black_composite_fixture_keeps_layer_transparency() {
  // Pins the committed pre-fix fixture (written by the July 2026 broken writer: a
  // 3-channel merged composite matted onto black while the layer keeps its real
  // alpha). ui_smart_object_legacy_black_composite_decodes_transparent consumes it to
  // prove the smart-object decode fallback heals such files.
  const auto path = patchy::test::committed_psd_fixture_path("patchy-legacy-black-composite.psb");
  CHECK(std::filesystem::exists(path));

  patchy::psd::ReadOptions flat_options;
  flat_options.prefer_flat_composite = true;
  const auto flat = patchy::psd::DocumentIo::read_file(path, flat_options);
  CHECK(flat.layers().size() == 1);
  CHECK(!flat.layers().front().mask().has_value());  // the legacy composite lost the alpha

  const auto layered = patchy::psd::DocumentIo::read_file(path);
  CHECK(layered.layers().size() == 1);
  const auto& layer = layered.layers().front();
  CHECK(layer.bounds().x == 2);
  CHECK(layer.bounds().y == 1);
  CHECK(layer.pixels().pixel(0, 0)[3] == 255);  // opaque block pixel
  CHECK(layer.pixels().pixel(3, 2)[3] == 128);  // semi-transparent pixel survived
}

void psd_photoshop_unlinked_mask_fixture_reads_unlinked() {
  const auto document =
      patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path("photoshop-unlinked-mask.psd"));
  const auto* layer = find_layer_named(document.layers(), "Layer 1");
  CHECK(layer != nullptr);
  CHECK(layer->mask().has_value());
  CHECK(!patchy::layer_mask_linked(*layer));
}

constexpr std::array<std::uint8_t, 12> kLfx2UglgItem{0, 0, 0, 0, 'u', 'g', 'l', 'g', 'b', 'o', 'o', 'l'};

void psd_generated_drop_shadow_marks_angle_as_local() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer("Styled", solid_rgba(4, 4, 10, 20, 30, 255));
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.angle_degrees = 30.0F;
  layer.layer_style().drop_shadows.push_back(shadow);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto payload = psd_layer_block_payload(psd_first_layer_extra_data(bytes), "lfx2");
  CHECK(payload.has_value());
  // 'uglg' must be false: Photoshop would otherwise ignore the stored angle and swing the
  // shadow to the document's global light direction.
  const auto found = std::search(payload->begin(), payload->end(), kLfx2UglgItem.begin(), kLfx2UglgItem.end());
  CHECK(found != payload->end());
  CHECK(*(found + kLfx2UglgItem.size()) == 0U);
}

// Patchy's continuous (long) shadow travels in plug-in image resource 4212
// beside a standard DrSh (Photoshop shows a plain shadow at Distance).
void psd_continuous_drop_shadow_uses_plugin_resource() {
  using namespace patchy;
  const auto image_resources_of = [](const std::vector<std::uint8_t>& bytes) {
    psd::BigEndianReader reader(bytes);
    (void)psd::read_header(reader);
    reader.skip(reader.read_u32());
    return reader.read_bytes(reader.read_u32());
  };
  Document document(48, 32, PixelFormat::rgb8());
  document.add_pixel_layer("Base", solid_rgb(48, 32, 255, 255, 255));
  auto square = solid_rgba(48, 32, 10, 120, 220, 0);
  for (std::int32_t y = 6; y < 16; ++y) {
    for (std::int32_t x = 6; x < 16; ++x) {
      square.pixel(x, y)[3] = 255;
    }
  }
  auto& layer = document.add_layer(Layer(document.allocate_layer_id(), "Long", std::move(square)));
  LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.angle_degrees = 150.0F;
  shadow.distance = 30.0F;
  shadow.continuous = true;
  shadow.fade = 37.5F;  // exact in 16.16
  layer.layer_style().drop_shadows.push_back(shadow);
  LayerDropShadow plain;
  plain.enabled = true;
  plain.distance = 3.0F;
  layer.layer_style().drop_shadows.push_back(plain);

  const auto bytes = psd::DocumentIo::write_layered_rgb8(document);
  // Artifacts for the Photoshop COM check (docs/ps-compat.md) and a visual look.
  test::write_rgb8_bmp_artifact("continuous_drop_shadow_render", Compositor{}.flatten_rgb8(document));
  {
    std::ofstream file(std::filesystem::path("test-artifacts") / "continuous_drop_shadow.psd", std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  const auto resource = psd::find_image_resource_payload(image_resources_of(bytes), 4212);
  CHECK(resource.has_value());
  CHECK(resource->size() == 12U + 12U);  // header plus the one continuous entry
  const auto reread = psd::DocumentIo::read(bytes);
  CHECK(reread.layers().size() == 2);
  const auto& shadows = reread.layers()[1].layer_style().drop_shadows;
  CHECK(shadows.size() == 2);
  CHECK(shadows[0].continuous);
  CHECK(std::abs(shadows[0].fade - 37.5F) < 0.001F);
  CHECK(std::abs(shadows[0].distance - 30.0F) < 0.001F);  // DrSh keeps Distance for Photoshop
  CHECK(!shadows[1].continuous);
  CHECK(shadows[1].fade == 0.0F);
  // A resave keeps the resource and its bytes.
  const auto resaved = psd::DocumentIo::write_layered_rgb8(reread);
  CHECK(psd::find_image_resource_payload(image_resources_of(resaved), 4212) == resource);

  // Malformed records are ignored as a whole rather than partially applied.
  const auto reset = [](Document& target) {
    for (auto& entry : target.layers()[1].layer_style().drop_shadows) {
      entry.continuous = false;
      entry.fade = 0.0F;
    }
  };
  auto probe = psd::DocumentIo::read(bytes);
  reset(probe);
  psd::apply_long_shadow_resource(probe, *resource);
  CHECK(std::as_const(probe).layers()[1].layer_style().drop_shadows[0].continuous);
  for (const auto& [offset, value, why] : {std::tuple{5, 2, "future version"}, std::tuple{11, 9, "bad count"},
                                           std::tuple{19, 4, "unknown flag"}, std::tuple{20, 200, "fade above 100%"}}) {
    reset(probe);
    auto corrupt = *resource;
    corrupt[static_cast<std::size_t>(offset)] = static_cast<std::uint8_t>(value);
    psd::apply_long_shadow_resource(probe, corrupt);
    CHECK(!std::as_const(probe).layers()[1].layer_style().drop_shadows[0].continuous);
    (void)why;
  }

  // Without a continuous shadow no resource is written, so byte canaries and
  // Photoshop-authored files stay untouched.
  reset(document);
  const auto plain_bytes = psd::DocumentIo::write_layered_rgb8(document);
  CHECK(!psd::find_image_resource_payload(image_resources_of(plain_bytes), 4212).has_value());
}

// A Recognized Text group (docs/ocr.md) keeps its marker through a PSD in plug-in image
// resource 4214, keyed by the group's lyid. Nothing is written for a document without one.
void psd_recognized_text_group_marker_uses_plugin_resource() {
  using namespace patchy;
  const auto image_resources_of = [](const std::vector<std::uint8_t>& bytes) {
    psd::BigEndianReader reader(bytes);
    (void)psd::read_header(reader);
    reader.skip(reader.read_u32());
    return reader.read_bytes(reader.read_u32());
  };
  const auto marker = [](const Layer& layer) {
    const auto found = layer.metadata().find(kLayerMetadataOcrGroup);
    return found == layer.metadata().end() ? std::string() : found->second;
  };
  Document document(48, 32, PixelFormat::rgb8());
  document.add_pixel_layer("Scan", solid_rgb(48, 32, 255, 255, 255));
  Layer group(document.allocate_layer_id(), "Recognized Text", LayerKind::Group);
  group.metadata()[kLayerMetadataOcrGroup] = "windows en-US";
  group.children().push_back(Layer(document.allocate_layer_id(), "Line", solid_rgba(48, 32, 0, 0, 0, 255)));
  document.add_layer(std::move(group));
  Layer plain_group(document.allocate_layer_id(), "Plain", LayerKind::Group);
  plain_group.children().push_back(Layer(document.allocate_layer_id(), "Other", solid_rgba(48, 32, 9, 9, 9, 255)));
  document.add_layer(std::move(plain_group));

  const auto bytes = psd::DocumentIo::write_layered_rgb8(document);
  // The artifact for the Photoshop open check (docs/ps-compat.md).
  {
    std::ofstream file(std::filesystem::path("test-artifacts") / "recognized_text_group.psd", std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  const auto resource = psd::find_image_resource_payload(image_resources_of(bytes), 4214);
  CHECK(resource.has_value());
  if (!resource.has_value()) {
    return;
  }
  // Header, then one entry: lyid, length, "windows en-US".
  CHECK(resource->size() == 12U + 4U + 2U + 13U);
  const auto reread = psd::DocumentIo::read(bytes);
  CHECK(reread.layers().size() == 3);
  if (reread.layers().size() != 3) {
    return;
  }
  CHECK(marker(reread.layers()[1]) == "windows en-US");
  CHECK(layer_is_recognized_text_group(reread.layers()[1]));
  CHECK(reread.layers()[1].name() == "Recognized Text");
  CHECK(!layer_is_recognized_text_group(reread.layers()[2]));
  CHECK(marker(reread.layers()[0]).empty());
  // A resave keeps the resource and its bytes; a renamed group keeps its marker.
  auto renamed = reread;
  renamed.layers()[1].set_name("My text");
  const auto resaved = psd::DocumentIo::write_layered_rgb8(renamed);
  CHECK(psd::find_image_resource_payload(image_resources_of(resaved), 4214) == resource);
  CHECK(layer_is_recognized_text_group(psd::DocumentIo::read(resaved).layers()[1]));

  // Malformed records are ignored as a whole.
  const auto clear = [](Document& target) { target.layers()[1].metadata().erase(kLayerMetadataOcrGroup); };
  auto probe = psd::DocumentIo::read(bytes);
  clear(probe);
  psd::apply_recognized_text_resource(probe, *resource);
  CHECK(layer_is_recognized_text_group(std::as_const(probe).layers()[1]));
  for (const auto& [offset, value, why] :
       {std::tuple{5, 2, "future version"}, std::tuple{11, 2, "count past the data"},
        std::tuple{17, 200, "length past the data"}, std::tuple{17, 0, "empty value"},
        std::tuple{18, 0x07, "control character"}}) {
    clear(probe);
    auto corrupt = *resource;
    corrupt[static_cast<std::size_t>(offset)] = static_cast<std::uint8_t>(value);
    psd::apply_recognized_text_resource(probe, corrupt);
    CHECK(!layer_is_recognized_text_group(std::as_const(probe).layers()[1]));
    (void)why;
  }
  // Trailing bytes after the last entry reject it too.
  {
    clear(probe);
    auto longer = *resource;
    longer.push_back(0);
    psd::apply_recognized_text_resource(probe, longer);
    CHECK(!layer_is_recognized_text_group(std::as_const(probe).layers()[1]));
  }
  // An id that names a layer that is not a group marks nothing.
  {
    auto wrong = psd::DocumentIo::read(bytes);
    clear(wrong);
    const auto scan_id = photoshop_layer_id(std::as_const(wrong).layers()[0]);
    const auto group_id = photoshop_layer_id(std::as_const(wrong).layers()[1]);
    CHECK(group_id.has_value());
    if (scan_id.has_value()) {
      auto retargeted = *resource;
      retargeted[12] = static_cast<std::uint8_t>(*scan_id >> 24U);
      retargeted[13] = static_cast<std::uint8_t>(*scan_id >> 16U);
      retargeted[14] = static_cast<std::uint8_t>(*scan_id >> 8U);
      retargeted[15] = static_cast<std::uint8_t>(*scan_id);
      psd::apply_recognized_text_resource(wrong, retargeted);
      CHECK(marker(std::as_const(wrong).layers()[0]).empty());
      CHECK(!layer_is_recognized_text_group(std::as_const(wrong).layers()[1]));
    }
  }

  // A value the resource cannot hold stays a session marker, and without any marked
  // group no resource is written, so byte canaries stay untouched.
  auto odd = document;
  odd.layers()[1].metadata()[kLayerMetadataOcrGroup] = "tab\tseparated";
  CHECK(!psd::find_image_resource_payload(image_resources_of(psd::DocumentIo::write_layered_rgb8(odd)), 4214)
             .has_value());
  auto unmarked = document;
  unmarked.layers()[1].metadata().erase(kLayerMetadataOcrGroup);
  CHECK(!psd::find_image_resource_payload(image_resources_of(psd::DocumentIo::write_layered_rgb8(unmarked)), 4214)
             .has_value());
}

// GitHub #820: a star with an Inner radius or curved sides is written as its ordinary path
// plus Patchy's own image resource 4215 (its live parameters, keyed by the layer's lyid), so
// it reopens live. Stars without those values, and plain polygons that only keep them, write
// no resource and the bytes they always wrote. A malformed record is ignored as a whole, and
// an entry whose path is no longer the star it describes is skipped.
void psd_star_inner_radius_and_curves_use_plugin_resource() {
  using namespace patchy;
  const auto image_resources_of = [](const std::vector<std::uint8_t>& bytes) {
    psd::BigEndianReader reader(bytes);
    (void)psd::read_header(reader);
    reader.skip(reader.read_u32());
    return reader.read_bytes(reader.read_u32());
  };
  const auto polygon = [](double left, double top, double right, double bottom, int inset, double angle) {
    LiveShapeParams params;
    params.kind = LiveShapeKind::Polygon;
    params.left = left;
    params.top = top;
    params.right = right;
    params.bottom = bottom;
    params.polygon_sides = 6;
    params.polygon_star_inset = inset;
    params.polygon_angle = angle;
    populate_live_shape_box_corners(params);
    return params;
  };
  const auto make_document = [](const std::vector<LiveShapeParams>& shapes) {
    Document document(400, 300, PixelFormat::rgb8());
    document.add_pixel_layer("bg", solid_rgb(400, 300, 255, 255, 255));
    for (std::size_t i = 0; i < shapes.size(); ++i) {
      Layer shape(document.allocate_layer_id(), "Polygon " + std::to_string(i + 1), PixelBuffer());
      VectorShapeContent content;
      content.path.subpaths = generate_live_shape_subpaths(shapes[i]);
      content.origination = {shapes[i]};
      content.fill.kind = VectorFillKind::Solid;
      content.fill.color = RgbColor{130, 20, 240};
      shape.set_vector_shape(content);
      shape.metadata()[kLayerMetadataVectorShape] = "1";
      update_vector_shape_raster(shape, Rect::from_size(400, 300), nullptr);
      document.add_layer(std::move(shape));
    }
    return document;
  };
  const auto plain = polygon(20.0, 20.0, 120.0, 120.0, 45, -std::numbers::pi / 2.0);
  auto petals = polygon(140.5, 20.25, 260.5, 140.25, 45, 0.4);
  petals.polygon_corner_radius = 3.0;
  petals.polygon_inner_radius = 4.5;
  petals.polygon_left_curve = 55;
  petals.polygon_right_curve = 55;
  auto wheel = polygon(280.0, 30.0, 380.0, 110.0, 60, -std::numbers::pi / 2.0);  // a stretched box
  wheel.polygon_right_curve = -70;
  auto indents = polygon(30.0, 160.0, 150.0, 280.0, 50, -std::numbers::pi / 2.0);
  indents.polygon_inner_radius = 9.0;
  const std::vector<LiveShapeParams> shapes{plain, petals, wheel, indents};
  const auto document = make_document(shapes);

  const auto bytes = psd::DocumentIo::write_layered_rgb8(document);
  // The artifact for the Photoshop open check (docs/ps-compat.md).
  {
    std::ofstream file(std::filesystem::path("test-artifacts") / "star_inner_radius_curves.psd", std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  CHECK(std::string(bytes.begin(), bytes.end()).find("vogk") == std::string::npos);
  const auto resource = psd::find_image_resource_payload(image_resources_of(bytes), 4215);
  CHECK(resource.has_value());
  if (!resource.has_value()) {
    return;
  }
  // Header, then one 76-byte entry for each of the three shaped stars.
  CHECK(resource->size() == 12U + (3U * psd::kPatchyStarShapeEntryBytes));
  const auto reread = psd::DocumentIo::read(bytes);
  CHECK(reread.layers().size() == 5);
  if (reread.layers().size() != 5) {
    return;
  }
  for (std::size_t i = 0; i < shapes.size(); ++i) {
    const auto* content = reread.layers()[i + 1].vector_shape();
    CHECK(content != nullptr && content->origination.size() == 1);
    if (content == nullptr || content->origination.size() != 1) continue;
    const auto& found = content->origination.front();
    CHECK(found.kind == LiveShapeKind::Polygon);
    CHECK(found.polygon_sides == shapes[i].polygon_sides && found.polygon_star_inset == shapes[i].polygon_star_inset);
    CHECK(found.polygon_inner_radius == shapes[i].polygon_inner_radius);
    CHECK(found.polygon_left_curve == shapes[i].polygon_left_curve);
    CHECK(found.polygon_right_curve == shapes[i].polygon_right_curve);
    if (i > 0) {
      // From the resource: the exact numbers.
      CHECK(found.left == shapes[i].left && found.top == shapes[i].top && found.right == shapes[i].right &&
            found.bottom == shapes[i].bottom);
      CHECK(found.polygon_angle == shapes[i].polygon_angle);
      CHECK(found.polygon_corner_radius == shapes[i].polygon_corner_radius);
      CHECK(live_polygon_star_shaping_active(found));
    }
    CHECK(resolve_live_shape_group(content->path, content->origination, found.index).has_value());
  }
  // A resave keeps the resource and its bytes.
  const auto resaved = psd::DocumentIo::write_layered_rgb8(reread);
  CHECK(psd::find_image_resource_payload(image_resources_of(resaved), 4215) == resource);

  // No shaped star, no resource: a star at 0 and a plain polygon that only keeps the values
  // write exactly the bytes they write without them.
  auto pentagon = polygon(200.0, 160.0, 320.0, 280.0, 0, -std::numbers::pi / 2.0);
  const auto without = psd::DocumentIo::write_layered_rgb8(make_document({plain, pentagon}));
  pentagon.polygon_inner_radius = 9.0;
  pentagon.polygon_left_curve = 40;
  pentagon.polygon_right_curve = -40;
  const auto kept = psd::DocumentIo::write_layered_rgb8(make_document({plain, pentagon}));
  CHECK(!psd::find_image_resource_payload(image_resources_of(kept), 4215).has_value());
  CHECK(kept == without);

  // Malformed records are ignored as a whole.
  const auto live_count = [](const Document& target) {
    std::size_t count = 0;
    for (const std::size_t index : {std::size_t{2}, std::size_t{3}, std::size_t{4}}) {
      const auto* content = target.layers()[index].vector_shape();
      count += content != nullptr && content->origination.size() == 1 ? 1U : 0U;
    }
    return count;
  };
  const auto drop = [](Document& target) {
    for (const std::size_t index : {std::size_t{2}, std::size_t{3}, std::size_t{4}}) {
      auto content = *std::as_const(target).layers()[index].vector_shape();
      content.origination.clear();
      target.layers()[index].set_vector_shape(std::move(content));
    }
  };
  auto probe = psd::DocumentIo::read(bytes);
  drop(probe);
  CHECK(live_count(std::as_const(probe)) == 0);
  psd::apply_star_shape_resource(probe, *resource);
  CHECK(live_count(std::as_const(probe)) == 3);
  // Entry layout from offset 12: lyid 4, box 32, sides 4, inset 4, angle 8, radius 8, inner
  // radius 8, left curve 4, right curve 4.
  for (const auto& [offset, value, why] :
       {std::tuple{5, 2, "future version"}, std::tuple{11, 9, "count past the data"},
        std::tuple{12 + 4 + 32 + 3, 2, "two sides"}, std::tuple{12 + 4 + 32 + 4 + 3, 0, "no star inset"},
        std::tuple{12 + 4 + 32 + 8, 0x7F, "an angle that is not a number"},
        std::tuple{12 + 4 + 32 + 8 + 8 + 8 + 8, 0x7F, "a curve past its range"}}) {
    drop(probe);
    auto corrupt = *resource;
    corrupt[static_cast<std::size_t>(offset)] = static_cast<std::uint8_t>(value);
    if (offset == 12 + 4 + 32 + 8) {
      corrupt[static_cast<std::size_t>(offset) + 1] = 0xF8;  // 7FF8...: a quiet NaN
    }
    psd::apply_star_shape_resource(probe, corrupt);
    CHECK(live_count(std::as_const(probe)) == 0);
    (void)why;
  }
  {
    drop(probe);
    auto longer = *resource;
    longer.push_back(0);
    psd::apply_star_shape_resource(probe, longer);
    CHECK(live_count(std::as_const(probe)) == 0);
  }
  // A star whose path was edited elsewhere is a plain path: its entry is skipped, the
  // others still apply.
  {
    drop(probe);
    auto content = *std::as_const(probe).layers()[2].vector_shape();
    auto& knot = content.path.subpaths.front().anchors.front();
    knot.anchor_x += 1.0;
    knot.in_x += 1.0;
    knot.out_x += 1.0;
    probe.layers()[2].set_vector_shape(std::move(content));
    psd::apply_star_shape_resource(probe, *resource);
    CHECK(std::as_const(probe).layers()[2].vector_shape()->origination.empty());
    CHECK(live_count(std::as_const(probe)) == 2);
  }
}

std::vector<std::uint8_t> psd_with_stale_linked_shadow_angle() {
  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  document.set_global_light({-60, 45});

  auto& layer = document.add_pixel_layer("Styled", solid_rgba(4, 4, 10, 20, 30, 255));
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.angle_degrees = 120.0F;
  layer.layer_style().drop_shadows.push_back(shadow);

  auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  // Flip the written 'uglg' flag to true, simulating a Photoshop-authored
  // "use global light" shadow stored with a stale local angle.
  auto found = std::search(bytes.begin(), bytes.end(), kLfx2UglgItem.begin(), kLfx2UglgItem.end());
  CHECK(found != bytes.end());
  *(found + kLfx2UglgItem.size()) = 1U;
  return bytes;
}

void psd_drop_shadow_resolves_photoshop_global_light() {
  auto read = patchy::psd::DocumentIo::read(psd_with_stale_linked_shadow_angle());
  CHECK(read.layers().size() == 1);
  const auto& style = read.layers().front().layer_style();
  CHECK(style.drop_shadows.size() == 1);
  CHECK(std::lround(style.drop_shadows.front().angle_degrees) == -60);
  CHECK(style.drop_shadows.front().use_global_light);
  CHECK(read.metadata().global_light.altitude == 45);

  // An untouched layer re-saves the preserved Photoshop lfx2 block byte-for-byte, which still
  // means -60 degrees to Photoshop via the raw global light resource. Once the style is edited
  // the preserved block is dropped, and the regenerated descriptor must carry the resolved
  // angle alongside its live link.
  std::erase_if(read.layers().front().unknown_psd_blocks(),
                [](const patchy::UnknownPsdBlock& block) { return block.key == "lfx2" || block.key == "lrFX"; });
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(read);
  const auto payload = psd_layer_block_payload(psd_first_layer_extra_data(resaved), "lfx2");
  CHECK(payload.has_value());
  const auto resaved_uglg =
      std::search(payload->begin(), payload->end(), kLfx2UglgItem.begin(), kLfx2UglgItem.end());
  CHECK(resaved_uglg != payload->end());
  CHECK(*(resaved_uglg + kLfx2UglgItem.size()) == 1U);
  constexpr std::array<std::uint8_t, 16> lagl_item{0, 0, 0,   0,   'l', 'a', 'g', 'l',
                                                   'U', 'n', 't', 'F', '#', 'A', 'n', 'g'};
  const auto resaved_lagl = std::search(payload->begin(), payload->end(), lagl_item.begin(), lagl_item.end());
  CHECK(resaved_lagl != payload->end());
  // IEEE-754 big-endian -60.0
  constexpr std::array<std::uint8_t, 8> minus_sixty{0xC0, 0x4E, 0, 0, 0, 0, 0, 0};
  CHECK(std::equal(minus_sixty.begin(), minus_sixty.end(), resaved_lagl + lagl_item.size()));
}

void psd_global_light_updates_preserved_lagl_and_transferred_layers() {
  // A change to the document light alone keeps the native descriptor and
  // updates its fallback angle for readers that only look at lagl.
  auto linked = patchy::psd::DocumentIo::read(psd_with_stale_linked_shadow_angle());
  linked.set_global_light({42, 59});
  const auto relit = patchy::psd::DocumentIo::write_layered_rgb8(linked);
  const auto relit_payload = psd_layer_block_payload(psd_first_layer_extra_data(relit), "lfx2");
  CHECK(relit_payload.has_value());
  const auto relit_style = patchy::psd::parse_lfx2_layer_style(*relit_payload, patchy::psd::CmykColorConverter{});
  CHECK(relit_style.drop_shadows.size() == 1);
  CHECK(relit_style.drop_shadows.front().use_global_light);
  CHECK(relit_style.drop_shadows.front().angle_degrees == 42.0F);

  patchy::Document destination(4, 4, patchy::PixelFormat::rgb8());
  destination.set_global_light({95, 63});
  destination.add_layer(std::as_const(linked).layers().front());
  CHECK(std::as_const(destination).layers().front().layer_style().drop_shadows.front().angle_degrees == 95.0F);
  CHECK(std::as_const(linked).layers().front().layer_style().drop_shadows.front().angle_degrees == 42.0F);
}

void psd_photoshop_global_light_shadow_fixture_resolves_angle() {
  const auto document = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-global-light-shadow.psd"));
  const auto* layer = find_layer_named(document.layers(), "Layer 1");
  CHECK(layer != nullptr);
  CHECK(layer->layer_style().drop_shadows.size() == 1);
  // The file stores lagl=30 with uglg=true and a document global light of 90; Photoshop
  // renders 90, so the import must too.
  CHECK(std::lround(layer->layer_style().drop_shadows.front().angle_degrees) == 90);
}

void psd_arrows_load_save_stays_compressed_if_available() {
  const auto path = arrows_fixture_path();
  patchy::test::skip_unless_exists(path);

  const auto source_size = std::filesystem::file_size(path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto channels = psd_layer_channel_records(bytes);

  CHECK(std::any_of(channels.begin(), channels.end(),
                    [](const PsdLayerChannelRecord& channel) { return channel.compression == 1U; }));
  CHECK(bytes.size() < source_size * 5U);
}

void psd_gradient_outer_glow_survives_copy_and_unrelated_edits() {
  patchy::Document doc(24, 24, patchy::PixelFormat::rgb8());
  doc.add_pixel_layer("Base", solid_rgb(24, 24, 12, 20, 30));
  auto& layer = doc.add_layer(patchy::Layer(doc.allocate_layer_id(), "Glow", solid_rgba(12, 12, 100, 120, 140, 255)));
  layer.set_bounds({6, 6, 12, 12});
  patchy::LayerOuterGlow glow;
  glow.enabled = true;
  auto& gradient = glow.gradient.emplace();
  gradient.name = "Warm to cool";
  gradient.color_stops = {{0.0F, {255, 0, 0}}, {0.5F, {255, 255, 0}}, {1.0F, {0, 0, 255}}};
  gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 0.5F}};
  gradient.interpolation = patchy::GradientInterpolationMethod::Perceptual;
  layer.layer_style().outer_glows.push_back(glow);
  for (const bool large : {false, true}) {
    patchy::psd::WriteOptions options;
    options.large_document = large;
    auto loaded = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc, options));
    const auto& style = std::as_const(loaded).layers()[1].layer_style();
    CHECK(style.outer_glows.size() == 1 && style.outer_glows[0].gradient == glow.gradient);
    loaded.layers()[0].set_name("Renamed base");
    auto copied_style = style;
    auto& copy = loaded.add_layer(patchy::Layer(loaded.allocate_layer_id(), "Pasted style",
                                               solid_rgba(2, 2, 90, 30, 80, 255)));
    copy.layer_style() = std::move(copied_style);
    copy.layer_style().outer_glows[0].size = 3.0F;
    const auto written = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(loaded, options));
    CHECK(written.layers()[0].name() == "Renamed base");
    CHECK(written.layers()[1].layer_style().outer_glows[0].gradient == glow.gradient);
    CHECK(written.layers()[2].layer_style().outer_glows[0].gradient == glow.gradient);
    CHECK(written.layers()[2].layer_style().outer_glows[0].size == 3.0F);
  }
}

void psd_layer_styles_round_trip_patchy_effects() {
  patchy::Document document(14, 14, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_rgb(14, 14, 255, 255, 255));
  patchy::Layer styled_layer(document.allocate_layer_id(), "Styled", solid_rgba(5, 5, 180, 40, 70, 255));
  auto& layer = document.add_layer(std::move(styled_layer));
  layer.set_bounds(patchy::Rect{4, 4, 5, 5});

  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.blend_mode = patchy::BlendMode::Multiply;
  shadow.color = patchy::RgbColor{10, 20, 30};
  shadow.opacity = 0.6F;
  shadow.angle_degrees = 135.0F;
  shadow.distance = 4.0F;
  shadow.spread = 15.0F;
  shadow.size = 6.0F;
  shadow.layer_conceals = false;
  shadow.contour = patchy::StyleContour{"GIMP linear light", {{0.0F, 0.0F, false}, {128.0F, 90.5F, false},
                                                              {255.0F, 172.25F, false}}};
  shadow.anti_aliased = true;
  layer.layer_style().drop_shadows.push_back(shadow);

  patchy::LayerInnerShadow inner_shadow;
  inner_shadow.enabled = true;
  inner_shadow.blend_mode = patchy::BlendMode::Multiply;
  inner_shadow.color = patchy::RgbColor{8, 9, 10};
  inner_shadow.opacity = 0.7F;
  inner_shadow.angle_degrees = 120.0F;
  inner_shadow.distance = 2.0F;
  inner_shadow.choke = 20.0F;
  inner_shadow.size = 7.0F;
  layer.layer_style().inner_shadows.push_back(inner_shadow);
  auto second_inner_shadow = inner_shadow;
  second_inner_shadow.color = patchy::RgbColor{44, 45, 46};
  second_inner_shadow.distance = 0.0F;
  second_inner_shadow.size = 3.0F;
  layer.layer_style().inner_shadows.push_back(second_inner_shadow);

  patchy::LayerOuterGlow glow;
  glow.enabled = true;
  glow.blend_mode = patchy::BlendMode::Screen;
  glow.color = patchy::RgbColor{250, 230, 80};
  glow.opacity = 0.5F;
  glow.spread = 25.0F;
  glow.size = 3.0F;
  layer.layer_style().outer_glows.push_back(glow);

  patchy::LayerInnerGlow inner_glow;
  inner_glow.enabled = true;
  inner_glow.blend_mode = patchy::BlendMode::Screen;
  inner_glow.color = patchy::RgbColor{240, 245, 210};
  inner_glow.opacity = 0.4F;
  inner_glow.choke = 10.0F;
  inner_glow.size = 4.0F;
  inner_glow.source = patchy::LayerInnerGlowSource::Edge;
  inner_glow.technique = patchy::LayerGlowTechnique::Precise;
  inner_glow.range = 25.0F;
  layer.layer_style().inner_glows.push_back(inner_glow);

  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.blend_mode = patchy::BlendMode::Normal;
  overlay.color = patchy::RgbColor{180, 30, 210};
  overlay.opacity = 0.85F;
  layer.layer_style().color_overlays.push_back(overlay);

  patchy::LayerGradientFill fill;
  fill.enabled = true;
  fill.blend_mode = patchy::BlendMode::Overlay;
  fill.opacity = 0.75F;
  fill.gradient.type = patchy::LayerStyleGradientType::Radial;
  fill.gradient.angle_degrees = 45.0F;
  fill.gradient.scale = 0.8F;
  fill.gradient.reverse = true;
  fill.gradient.color_stops.push_back(patchy::GradientColorStop{0.0F, patchy::RgbColor{20, 60, 240}});
  fill.gradient.color_stops.push_back(patchy::GradientColorStop{1.0F, patchy::RgbColor{20, 220, 80}});
  fill.gradient.alpha_stops.push_back(patchy::GradientAlphaStop{0.0F, 0.25F});
  fill.gradient.alpha_stops.push_back(patchy::GradientAlphaStop{1.0F, 1.0F});
  layer.layer_style().gradient_fills.push_back(fill);

  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{255, 220, 0};
  stroke.opacity = 0.9F;
  stroke.size = 2.0F;
  stroke.position = patchy::LayerStrokePosition::Inside;
  stroke.overprint = true;
  stroke.uses_gradient = true;
  stroke.gradient = fill.gradient;
  layer.layer_style().strokes.push_back(stroke);

  patchy::LayerBevelEmboss bevel;
  bevel.enabled = true;
  bevel.highlight_blend_mode = patchy::BlendMode::Screen;
  bevel.highlight_color = patchy::RgbColor{255, 250, 220};
  bevel.highlight_opacity = 0.7F;
  bevel.shadow_blend_mode = patchy::BlendMode::Multiply;
  bevel.shadow_color = patchy::RgbColor{20, 15, 10};
  bevel.shadow_opacity = 0.65F;
  bevel.angle_degrees = 100.0F;
  bevel.altitude_degrees = 35.0F;
  bevel.depth = 1.5F;
  bevel.size = 4.0F;
  bevel.direction_up = false;
  layer.layer_style().bevels.push_back(bevel);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto extra_data = psd_layer_extra_data(bytes, 1);
  const auto lfx2_payload = psd_layer_block_payload(extra_data, "lfx2");
  CHECK(lfx2_payload.has_value());
  CHECK(!psd_layer_block_payload(extra_data, "plFX").has_value());
  // Photoshop 2026 only resolves 'BlnM' enum values written as full stringIDs
  // ("overlay"); the 4-char codes ('Ovrl') are silently read as Normal.
  const std::string lfx2_text(lfx2_payload->begin(), lfx2_payload->end());
  CHECK(lfx2_text.find("overlay") != std::string::npos);
  CHECK(lfx2_text.find("Ovrl") == std::string::npos);
  // Photoshop also resets a GrFl blend mode unless the descriptor carries its
  // own present/showInDialog shape, so the writer mirrors it exactly.
  CHECK(lfx2_text.find("showInDialog") != std::string::npos);
  const auto read = patchy::psd::DocumentIo::read(bytes);
  CHECK(read.layers().size() == 2);
  const auto& style = read.layers()[1].layer_style();
  CHECK(!style.empty());
  CHECK(style.drop_shadows.size() == 1);
  CHECK(style.drop_shadows.front().blend_mode == patchy::BlendMode::Multiply);
  CHECK(style.drop_shadows.front().color.red == 10);
  CHECK(style.drop_shadows.front().opacity == 0.6F);
  CHECK(!style.drop_shadows.front().layer_conceals);
  CHECK(style.drop_shadows.front().contour == shadow.contour);
  CHECK(style.drop_shadows.front().anti_aliased);
  CHECK(style.inner_shadows.size() == 2);
  CHECK(style.inner_shadows.front().color.blue == 10);
  CHECK(style.inner_shadows.front().choke == 20.0F);
  CHECK(style.inner_shadows[1].color.red == 44);
  CHECK(style.inner_shadows[1].distance == 0.0F);
  CHECK(style.outer_glows.size() == 1);
  CHECK(style.outer_glows.front().color.green == 230);
  CHECK(style.inner_glows.size() == 1);
  CHECK(style.inner_glows.front().color.red == 240);
  CHECK(style.inner_glows.front().source == patchy::LayerInnerGlowSource::Edge);
  CHECK(style.inner_glows.front().technique == patchy::LayerGlowTechnique::Precise);
  CHECK(style.inner_glows.front().range == 25.0F);
  CHECK(style.color_overlays.size() == 1);
  CHECK(style.color_overlays.front().color.blue == 210);
  CHECK(style.color_overlays.front().opacity == 0.85F);
  CHECK(style.gradient_fills.size() == 1);
  CHECK(style.gradient_fills.front().blend_mode == patchy::BlendMode::Overlay);
  CHECK(style.gradient_fills.front().gradient.type == patchy::LayerStyleGradientType::Radial);
  CHECK(style.gradient_fills.front().gradient.reverse);
  CHECK(style.gradient_fills.front().gradient.alpha_stops.size() == 2);
  CHECK(style.strokes.size() == 1);
  CHECK(style.strokes.front().position == patchy::LayerStrokePosition::Inside);
  CHECK(style.strokes.front().overprint);
  CHECK(style.strokes.front().uses_gradient);
  CHECK(style.bevels.size() == 1);
  CHECK(style.bevels.front().shadow_color.blue == 10);
  CHECK(!style.bevels.front().direction_up);
}

void psd_generated_stroke_descriptors_match_photoshop_shape() {
  using DescriptorType = patchy::psd::DescriptorValue::Type;

  const auto generated_stroke_descriptor = [](const patchy::LayerStroke& stroke) {
    patchy::Document document(3, 3, patchy::PixelFormat::rgb8());
    auto& layer = document.add_pixel_layer("Stroke", solid_rgba(3, 3, 40, 80, 120, 255));
    layer.layer_style().strokes.push_back(stroke);
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    if (stroke.uses_gradient) {
      std::filesystem::create_directories("test-artifacts");
      patchy::psd::DocumentIo::write_layered_rgb8_file(
          document, std::filesystem::path("test-artifacts") / "patchy-gradient-stroke-com.psd");
    }
    const auto payload = psd_layer_block_payload(psd_first_layer_extra_data(bytes), "lfx2");
    CHECK(payload.has_value());
    patchy::psd::BigEndianReader reader(*payload);
    CHECK(reader.read_u32() == 0U);
    CHECK(reader.read_u32() == 16U);
    const auto root = patchy::psd::read_descriptor(reader);
    const auto* frame = patchy::psd::descriptor_object(root, "FrFX");
    CHECK(frame != nullptr);
    return *frame;
  };

  const auto check_key_order = [](const patchy::psd::DescriptorObject& object,
                                  const std::vector<std::pair<std::string, bool>>& expected) {
    CHECK(object.key_order.size() == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
      CHECK(object.key_order[index].key == expected[index].first);
      CHECK(object.key_order[index].long_form == expected[index].second);
    }
  };
  const auto require_value = [](const patchy::psd::DescriptorObject& object,
                                std::string_view key) -> const patchy::psd::DescriptorValue& {
    const auto* value = patchy::psd::descriptor_value(object, key);
    CHECK(value != nullptr);
    return *value;
  };
  const auto check_native_rgb = [&](const patchy::psd::DescriptorObject& object, patchy::RgbColor expected) {
    CHECK(object.name.empty());
    CHECK(object.class_id == "RGBC");
    CHECK(!object.class_id_long_form);
    check_key_order(object, {{"Rd  ", false}, {"Grn ", false}, {"Bl  ", false}});
    const auto& red = require_value(object, "Rd  ");
    const auto& green = require_value(object, "Grn ");
    const auto& blue = require_value(object, "Bl  ");
    CHECK(red.type == DescriptorType::Double);
    CHECK(green.type == DescriptorType::Double);
    CHECK(blue.type == DescriptorType::Double);
    CHECK(red.double_value == expected.red);
    CHECK(green.double_value == expected.green);
    CHECK(blue.double_value == expected.blue);
  };

  patchy::LayerStroke solid;
  solid.enabled = true;
  solid.position = patchy::LayerStrokePosition::Inside;
  solid.blend_mode = patchy::BlendMode::Multiply;
  solid.opacity = 0.62F;
  solid.size = 7.0F;
  solid.color = patchy::RgbColor{12, 34, 56};
  const auto solid_frame = generated_stroke_descriptor(solid);
  CHECK(solid_frame.class_id == "FrFX");
  check_key_order(solid_frame, {{"enab", false},
                                {"present", true},
                                {"showInDialog", true},
                                {"Styl", false},
                                {"PntT", false},
                                {"Md  ", false},
                                {"Opct", false},
                                {"Sz  ", false},
                                {"Clr ", false},
                                {"overprint", true}});
  const auto& solid_fill_type = require_value(solid_frame, "PntT");
  CHECK(solid_fill_type.type == DescriptorType::Enum);
  CHECK(solid_fill_type.enum_type == "FrFl");
  CHECK(solid_fill_type.enum_value == "SClr");
  const auto* solid_color = patchy::psd::descriptor_object(solid_frame, "Clr ");
  CHECK(solid_color != nullptr);
  check_native_rgb(*solid_color, solid.color);
  const auto& solid_overprint = require_value(solid_frame, "overprint");
  CHECK(solid_overprint.type == DescriptorType::Bool);
  CHECK(!solid_overprint.bool_value);

  // The Overprint checkbox writes its stored value through the same slot.
  patchy::LayerStroke overprinted = solid;
  overprinted.overprint = true;
  const auto overprinted_frame = generated_stroke_descriptor(overprinted);
  const auto& overprinted_value = require_value(overprinted_frame, "overprint");
  CHECK(overprinted_value.type == DescriptorType::Bool);
  CHECK(overprinted_value.bool_value);

  patchy::LayerStroke gradient = solid;
  gradient.uses_gradient = true;
  gradient.gradient.type = patchy::LayerStyleGradientType::Radial;
  gradient.gradient.angle_degrees = 37.0F;
  gradient.gradient.scale = 0.73F;
  gradient.gradient.reverse = true;
  gradient.gradient.color_stops = {{0.0F, patchy::RgbColor{250, 20, 30}},
                                   {1.0F, patchy::RgbColor{15, 40, 240}}};
  gradient.gradient.alpha_stops = {{0.0F, 1.0F}, {0.5F, 0.42F}, {1.0F, 1.0F}};
  const auto gradient_frame = generated_stroke_descriptor(gradient);
  check_key_order(gradient_frame, {{"enab", false},
                                   {"present", true},
                                   {"showInDialog", true},
                                   {"Styl", false},
                                   {"PntT", false},
                                   {"Md  ", false},
                                   {"Opct", false},
                                   {"Sz  ", false},
                                   {"Clr ", false},
                                   {"Grad", false},
                                   {"gradientsInterpolationMethod", true},
                                   {"Angl", false},
                                   {"Type", false},
                                   {"Rvrs", false},
                                   {"Dthr", false},
                                   {"Scl ", false},
                                   {"Algn", false},
                                   {"Ofst", false},
                                   {"overprint", true}});
  const auto* placeholder = patchy::psd::descriptor_object(gradient_frame, "Clr ");
  CHECK(placeholder != nullptr);
  check_native_rgb(*placeholder, patchy::RgbColor{0, 0, 0});

  const auto& interpolation = require_value(gradient_frame, "gradientsInterpolationMethod");
  CHECK(interpolation.type == DescriptorType::Enum);
  CHECK(interpolation.enum_type == "gradientInterpolationMethodType");
  CHECK(interpolation.enum_type_long_form);
  CHECK(interpolation.enum_value == "Gcls");
  CHECK(!interpolation.enum_value_long_form);
  const auto& angle = require_value(gradient_frame, "Angl");
  CHECK(angle.type == DescriptorType::UnitFloat);
  CHECK(angle.unit == "#Ang");
  CHECK(angle.double_value == 37.0);
  const auto& gradient_type = require_value(gradient_frame, "Type");
  CHECK(gradient_type.type == DescriptorType::Enum);
  CHECK(gradient_type.enum_type == "GrdT");
  CHECK(gradient_type.enum_value == "Rdl ");
  CHECK(require_value(gradient_frame, "Rvrs").bool_value);
  const auto& scale = require_value(gradient_frame, "Scl ");
  CHECK(scale.type == DescriptorType::UnitFloat);
  CHECK(scale.unit == "#Prc");
  CHECK(std::abs(scale.double_value - 73.0) < 0.001);

  const auto* gradient_object = patchy::psd::descriptor_object(gradient_frame, "Grad");
  CHECK(gradient_object != nullptr);
  CHECK(gradient_object->name == "Gradient");
  CHECK(gradient_object->class_id == "Grdn");
  check_key_order(*gradient_object,
                  {{"Nm  ", false}, {"GrdF", false}, {"Intr", false}, {"Clrs", false}, {"Trns", false}});
  const auto& color_list = require_value(*gradient_object, "Clrs");
  CHECK(color_list.type == DescriptorType::List);
  CHECK(color_list.list_value.size() == 2);
  CHECK(color_list.list_value.front().type == DescriptorType::Object);
  CHECK(color_list.list_value.front().object_value != nullptr);
  const auto& first_color_stop = *color_list.list_value.front().object_value;
  CHECK(first_color_stop.class_id == "Clrt");
  check_key_order(first_color_stop,
                  {{"Clr ", false}, {"Type", false}, {"Lctn", false}, {"Mdpn", false}});
  const auto* first_stop_color = patchy::psd::descriptor_object(first_color_stop, "Clr ");
  CHECK(first_stop_color != nullptr);
  check_native_rgb(*first_stop_color, gradient.gradient.color_stops.front().color);

  const auto& transparency_list = require_value(*gradient_object, "Trns");
  CHECK(transparency_list.type == DescriptorType::List);
  CHECK(transparency_list.list_value.size() == 3);
  CHECK(transparency_list.list_value[1].object_value != nullptr);
  const auto& middle_transparency_stop = *transparency_list.list_value[1].object_value;
  CHECK(middle_transparency_stop.class_id == "TrnS");
  check_key_order(middle_transparency_stop, {{"Opct", false}, {"Lctn", false}, {"Mdpn", false}});
  const auto& stop_opacity = require_value(middle_transparency_stop, "Opct");
  CHECK(stop_opacity.type == DescriptorType::UnitFloat);
  CHECK(stop_opacity.unit == "#Prc");
  CHECK(std::abs(stop_opacity.double_value - 42.0) < 0.001);

  const auto* offset = patchy::psd::descriptor_object(gradient_frame, "Ofst");
  CHECK(offset != nullptr);
  CHECK(offset->class_id == "Pnt ");
  check_key_order(*offset, {{"Hrzn", false}, {"Vrtc", false}});
  CHECK(require_value(*offset, "Hrzn").unit == "#Prc");
  CHECK(require_value(*offset, "Vrtc").unit == "#Prc");

  // Shape Burst is Stroke-only and its enum value is the stringID
  // "shapeburst" (Photoshop 2026's own spelling, pinned via COM readback —
  // an earlier calibration note wrongly claimed PS normalizes it to Linear).
  patchy::LayerStroke shape_burst = gradient;
  shape_burst.gradient.type = patchy::LayerStyleGradientType::ShapeBurst;
  const auto shape_burst_frame = generated_stroke_descriptor(shape_burst);
  const auto& shape_burst_type = require_value(shape_burst_frame, "Type");
  CHECK(shape_burst_type.type == DescriptorType::Enum);
  CHECK(shape_burst_type.enum_type == "GrdT");
  CHECK(shape_burst_type.enum_value == "shapeburst");

  patchy::Document shape_burst_document(3, 3, patchy::PixelFormat::rgb8());
  shape_burst_document.add_pixel_layer("Stroke", solid_rgba(3, 3, 40, 80, 120, 255))
      .layer_style()
      .strokes.push_back(shape_burst);
  const auto round_tripped =
      patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(shape_burst_document));
  CHECK(round_tripped.layers().size() == 1);
  CHECK(round_tripped.layers().front().layer_style().strokes.size() == 1);
  CHECK(round_tripped.layers().front().layer_style().strokes.front().gradient.type ==
        patchy::LayerStyleGradientType::ShapeBurst);
}

void psd_gradient_midpoints_write_mdpn_and_round_trip() {
  using DescriptorType = patchy::psd::DescriptorValue::Type;

  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer("Midpoint gradients", solid_rgba(4, 4, 40, 80, 120, 255));

  patchy::LayerSatin satin;
  satin.enabled = true;
  satin.blend_mode = patchy::BlendMode::Screen;
  satin.color = patchy::RgbColor{17, 83, 211};
  satin.opacity = 0.37F;
  satin.angle_degrees = -23.0F;
  satin.distance = 9.0F;
  satin.size = 6.0F;
  satin.invert = false;
  layer.layer_style().satins.push_back(satin);

  patchy::LayerGradientFill fill;
  fill.enabled = true;
  fill.gradient.color_stops = {{0.0F, patchy::RgbColor{12, 34, 56}, 0.17F},
                               {1.0F, patchy::RgbColor{210, 220, 230}, 0.23F}};
  fill.gradient.alpha_stops = {{0.0F, 1.0F, 0.83F}, {1.0F, 0.4F, 0.77F}};
  layer.layer_style().gradient_fills.push_back(fill);

  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.size = 2.0F;
  stroke.uses_gradient = true;
  stroke.gradient = fill.gradient;
  layer.layer_style().strokes.push_back(stroke);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::filesystem::create_directories("test-artifacts");
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts") / "patchy-layer-style-4a-com.psd");
  const auto payload = psd_layer_block_payload(psd_first_layer_extra_data(bytes), "lfx2");
  CHECK(payload.has_value());
  patchy::psd::BigEndianReader reader(*payload);
  CHECK(reader.read_u32() == 0U);
  CHECK(reader.read_u32() == 16U);
  const auto root = patchy::psd::read_descriptor(reader);

  const auto check_gradient_midpoints = [&](std::string_view effect_key) {
    const auto* effect = patchy::psd::descriptor_object(root, effect_key);
    CHECK(effect != nullptr);
    const auto* gradient = patchy::psd::descriptor_object(*effect, "Grad");
    CHECK(gradient != nullptr);

    const auto* colors = patchy::psd::descriptor_value(*gradient, "Clrs");
    CHECK(colors != nullptr);
    CHECK(colors->type == DescriptorType::List);
    CHECK(colors->list_value.size() == 2);
    CHECK(colors->list_value[0].object_value != nullptr);
    CHECK(colors->list_value[1].object_value != nullptr);
    const auto* first_color_midpoint =
        patchy::psd::descriptor_value(*colors->list_value[0].object_value, "Mdpn");
    const auto* second_color_midpoint =
        patchy::psd::descriptor_value(*colors->list_value[1].object_value, "Mdpn");
    CHECK(first_color_midpoint != nullptr);
    CHECK(second_color_midpoint != nullptr);
    CHECK(first_color_midpoint->type == DescriptorType::Integer);
    CHECK(second_color_midpoint->type == DescriptorType::Integer);
    CHECK(first_color_midpoint->integer_value == 17);
    CHECK(second_color_midpoint->integer_value == 23);

    const auto* transparency = patchy::psd::descriptor_value(*gradient, "Trns");
    CHECK(transparency != nullptr);
    CHECK(transparency->type == DescriptorType::List);
    CHECK(transparency->list_value.size() == 2);
    CHECK(transparency->list_value[0].object_value != nullptr);
    CHECK(transparency->list_value[1].object_value != nullptr);
    const auto* first_alpha_midpoint =
        patchy::psd::descriptor_value(*transparency->list_value[0].object_value, "Mdpn");
    const auto* second_alpha_midpoint =
        patchy::psd::descriptor_value(*transparency->list_value[1].object_value, "Mdpn");
    CHECK(first_alpha_midpoint != nullptr);
    CHECK(second_alpha_midpoint != nullptr);
    CHECK(first_alpha_midpoint->type == DescriptorType::Integer);
    CHECK(second_alpha_midpoint->type == DescriptorType::Integer);
    CHECK(first_alpha_midpoint->integer_value == 83);
    CHECK(second_alpha_midpoint->integer_value == 77);
  };
  check_gradient_midpoints("GrFl");
  check_gradient_midpoints("FrFX");

  const auto round_tripped = patchy::psd::DocumentIo::read(bytes);
  CHECK(round_tripped.layers().size() == 1);
  const auto& style = round_tripped.layers().front().layer_style();
  CHECK(style.gradient_fills.size() == 1);
  CHECK(style.strokes.size() == 1);
  for (const auto* gradient :
       {&style.gradient_fills.front().gradient, &style.strokes.front().gradient}) {
    CHECK(gradient->color_stops.size() == 2);
    CHECK(gradient->alpha_stops.size() == 2);
    CHECK(std::abs(gradient->color_stops[0].midpoint - 0.17F) < 1.0e-6F);
    CHECK(std::abs(gradient->color_stops[1].midpoint - 0.23F) < 1.0e-6F);
    CHECK(std::abs(gradient->alpha_stops[0].midpoint - 0.83F) < 1.0e-6F);
    CHECK(std::abs(gradient->alpha_stops[1].midpoint - 0.77F) < 1.0e-6F);
  }

  patchy::Document hard_stop_document(4, 4, patchy::PixelFormat::rgb8());
  auto& hard_stop_layer =
      hard_stop_document.add_pixel_layer("Hard stop", solid_rgba(4, 4, 40, 80, 120, 255));
  patchy::LayerGradientFill hard_stop_fill;
  hard_stop_fill.enabled = true;
  hard_stop_fill.gradient.color_stops = {
      {0.0F, patchy::RgbColor{0, 0, 0}, 0.5F},
      {0.5F, patchy::RgbColor{255, 0, 0}, 0.31F},
      {0.5F, patchy::RgbColor{0, 255, 0}, 0.73F},
      {1.0F, patchy::RgbColor{255, 255, 255}, 0.62F}};
  hard_stop_fill.gradient.alpha_stops = {
      {0.0F, 1.0F, 0.5F}, {0.5F, 0.8F, 0.22F},
      {0.5F, 0.2F, 0.88F}, {1.0F, 1.0F, 0.44F}};
  hard_stop_layer.layer_style().gradient_fills.push_back(hard_stop_fill);
  const auto hard_stop_round_trip = patchy::psd::DocumentIo::read(
      patchy::psd::DocumentIo::write_layered_rgb8(hard_stop_document));
  const auto& hard_gradient =
      hard_stop_round_trip.layers().front().layer_style().gradient_fills.front().gradient;
  CHECK(hard_gradient.color_stops.size() == 4);
  CHECK(hard_gradient.color_stops[1].color.red == 255U);
  CHECK(hard_gradient.color_stops[2].color.green == 255U);
  CHECK(std::abs(hard_gradient.color_stops[1].midpoint - 0.31F) < 1.0e-6F);
  CHECK(std::abs(hard_gradient.color_stops[2].midpoint - 0.73F) < 1.0e-6F);
  CHECK(hard_gradient.alpha_stops.size() == 4);
  CHECK(std::abs(hard_gradient.alpha_stops[1].opacity - 0.8F) < 1.0e-6F);
  CHECK(std::abs(hard_gradient.alpha_stops[2].opacity - 0.2F) < 1.0e-6F);
  CHECK(std::abs(hard_gradient.alpha_stops[1].midpoint - 0.22F) < 1.0e-6F);
  CHECK(std::abs(hard_gradient.alpha_stops[2].midpoint - 0.88F) < 1.0e-6F);
}

void psd_generated_satin_descriptor_matches_photoshop_shape() {
  using DescriptorType = patchy::psd::DescriptorValue::Type;

  patchy::Document document(4, 4, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer("Native Satin", solid_rgba(4, 4, 80, 120, 160, 255));
  patchy::LayerSatin satin;
  satin.enabled = true;
  satin.blend_mode = patchy::BlendMode::Screen;
  satin.color = patchy::RgbColor{17, 83, 211};
  satin.opacity = 0.37F;
  satin.angle_degrees = -23.0F;
  satin.distance = 9.0F;
  satin.size = 6.0F;
  satin.invert = false;
  layer.layer_style().satins.push_back(satin);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto payload = psd_layer_block_payload(psd_first_layer_extra_data(bytes), "lfx2");
  CHECK(payload.has_value());
  patchy::psd::BigEndianReader reader(*payload);
  CHECK(reader.read_u32() == 0U);
  CHECK(reader.read_u32() == 16U);
  const auto root = patchy::psd::read_descriptor(reader);
  const auto* descriptor = patchy::psd::descriptor_object(root, "ChFX");
  CHECK(descriptor != nullptr);
  CHECK(descriptor->name.empty());
  CHECK(descriptor->class_id == "ChFX");
  CHECK(!descriptor->class_id_long_form);

  const auto check_key_order = [](const patchy::psd::DescriptorObject& object,
                                  const std::vector<std::pair<std::string, bool>>& expected) {
    CHECK(object.key_order.size() == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
      CHECK(object.key_order[index].key == expected[index].first);
      CHECK(object.key_order[index].long_form == expected[index].second);
    }
  };
  const auto require_value = [](const patchy::psd::DescriptorObject& object,
                                std::string_view key) -> const patchy::psd::DescriptorValue& {
    const auto* value = patchy::psd::descriptor_value(object, key);
    CHECK(value != nullptr);
    return *value;
  };

  check_key_order(*descriptor, {{"enab", false},
                                {"present", true},
                                {"showInDialog", true},
                                {"Md  ", false},
                                {"Clr ", false},
                                {"AntA", false},
                                {"Invr", false},
                                {"Opct", false},
                                {"lagl", false},
                                {"Dstn", false},
                                {"blur", false},
                                {"MpgS", false}});
  CHECK(require_value(*descriptor, "enab").type == DescriptorType::Bool);
  CHECK(require_value(*descriptor, "enab").bool_value);
  CHECK(require_value(*descriptor, "present").bool_value);
  CHECK(require_value(*descriptor, "showInDialog").bool_value);

  const auto& mode = require_value(*descriptor, "Md  ");
  CHECK(mode.type == DescriptorType::Enum);
  CHECK(mode.enum_type == "BlnM");
  CHECK(!mode.enum_type_long_form);
  CHECK(mode.enum_value == "screen");
  CHECK(mode.enum_value_long_form);

  const auto* color = patchy::psd::descriptor_object(*descriptor, "Clr ");
  CHECK(color != nullptr);
  CHECK(color->name.empty());
  CHECK(color->class_id == "RGBC");
  CHECK(!color->class_id_long_form);
  check_key_order(*color, {{"Rd  ", false}, {"Grn ", false}, {"Bl  ", false}});
  for (const auto& [key, expected] :
       std::array<std::pair<std::string_view, double>, 3>{{{"Rd  ", 17.0}, {"Grn ", 83.0}, {"Bl  ", 211.0}}}) {
    const auto& channel = require_value(*color, key);
    CHECK(channel.type == DescriptorType::Double);
    CHECK(channel.double_value == expected);
  }

  CHECK(require_value(*descriptor, "AntA").type == DescriptorType::Bool);
  CHECK(!require_value(*descriptor, "AntA").bool_value);
  CHECK(require_value(*descriptor, "Invr").type == DescriptorType::Bool);
  CHECK(!require_value(*descriptor, "Invr").bool_value);
  const auto check_unit = [&](std::string_view key, std::string_view unit, double expected) {
    const auto& value = require_value(*descriptor, key);
    CHECK(value.type == DescriptorType::UnitFloat);
    CHECK(value.unit == unit);
    CHECK(std::abs(value.double_value - expected) < 1.0e-6);
  };
  check_unit("Opct", "#Prc", 37.0);
  check_unit("lagl", "#Ang", -23.0);
  check_unit("Dstn", "#Pxl", 9.0);
  check_unit("blur", "#Pxl", 6.0);

  const auto* contour = patchy::psd::descriptor_object(*descriptor, "MpgS");
  CHECK(contour != nullptr);
  CHECK(contour->name.empty());
  CHECK(contour->class_id == "ShpC");
  CHECK(!contour->class_id_long_form);
  check_key_order(*contour, {{"Nm  ", false}, {"Crv ", false}});
  const auto& contour_name = require_value(*contour, "Nm  ");
  CHECK(contour_name.type == DescriptorType::String);
  CHECK(contour_name.string_value == "$$$/Contours/Defaults/Linear=Linear");
  const auto& points = require_value(*contour, "Crv ");
  CHECK(points.type == DescriptorType::List);
  CHECK(points.list_value.size() == 2);
  for (std::size_t index = 0; index < points.list_value.size(); ++index) {
    CHECK(points.list_value[index].type == DescriptorType::Object);
    CHECK(points.list_value[index].object_value != nullptr);
    const auto& point = *points.list_value[index].object_value;
    CHECK(point.name.empty());
    CHECK(point.class_id == "CrPt");
    CHECK(!point.class_id_long_form);
    check_key_order(point, {{"Hrzn", false}, {"Vrtc", false}});
    const auto expected = index == 0U ? 0.0 : 255.0;
    CHECK(require_value(point, "Hrzn").type == DescriptorType::Double);
    CHECK(require_value(point, "Vrtc").type == DescriptorType::Double);
    CHECK(require_value(point, "Hrzn").double_value == expected);
    CHECK(require_value(point, "Vrtc").double_value == expected);
  }
  CHECK(patchy::psd::descriptor_value(*descriptor, "Nose") == nullptr);

  const auto round_tripped = patchy::psd::DocumentIo::read(bytes);
  CHECK(round_tripped.layers().size() == 1);
  CHECK(round_tripped.layers().front().layer_style().satins.size() == 1);
  const auto& imported = round_tripped.layers().front().layer_style().satins.front();
  CHECK(imported.enabled);
  CHECK(imported.blend_mode == satin.blend_mode);
  CHECK(imported.color.red == satin.color.red);
  CHECK(imported.color.green == satin.color.green);
  CHECK(imported.color.blue == satin.color.blue);
  CHECK(std::abs(imported.opacity - satin.opacity) < 1.0e-6F);
  CHECK(std::abs(imported.angle_degrees - satin.angle_degrees) < 1.0e-6F);
  CHECK(std::abs(imported.distance - satin.distance) < 1.0e-6F);
  CHECK(std::abs(imported.size - satin.size) < 1.0e-6F);
  CHECK(imported.invert == satin.invert);
  CHECK(!imported.anti_aliased);

  auto anti_aliased_bytes = bytes;
  constexpr std::array<std::uint8_t, 12> kAntialiasItem{
      0, 0, 0, 0, 'A', 'n', 't', 'A', 'b', 'o', 'o', 'l'};
  const auto antialias_item = std::search(anti_aliased_bytes.begin(), anti_aliased_bytes.end(),
                                          kAntialiasItem.begin(), kAntialiasItem.end());
  CHECK(antialias_item != anti_aliased_bytes.end());
  *(antialias_item + kAntialiasItem.size()) = 1U;
  const auto anti_aliased_import = patchy::psd::DocumentIo::read(anti_aliased_bytes);
  CHECK(anti_aliased_import.layers().front().layer_style().satins.size() == 1);
  CHECK(anti_aliased_import.layers().front().layer_style().satins.front().anti_aliased);

  patchy::Document disabled_document(4, 4, patchy::PixelFormat::rgb8());
  auto& disabled_layer =
      disabled_document.add_pixel_layer("Disabled Satin", solid_rgba(4, 4, 80, 120, 160, 255));
  satin.enabled = false;
  disabled_layer.layer_style().satins.push_back(satin);
  const auto disabled_bytes = patchy::psd::DocumentIo::write_layered_rgb8(disabled_document);
  CHECK(psd_layer_block_payload(psd_first_layer_extra_data(disabled_bytes), "lfx2").has_value());
  const auto disabled_round_trip = patchy::psd::DocumentIo::read(disabled_bytes);
  CHECK(disabled_round_trip.layers().front().layer_style().satins.size() == 1);
  const auto& disabled_imported = disabled_round_trip.layers().front().layer_style().satins.front();
  CHECK(!disabled_imported.enabled);
  CHECK(disabled_imported.blend_mode == satin.blend_mode);
  CHECK(disabled_imported.color.red == satin.color.red);
  CHECK(disabled_imported.color.green == satin.color.green);
  CHECK(disabled_imported.color.blue == satin.color.blue);
  CHECK(std::abs(disabled_imported.opacity - satin.opacity) < 1.0e-6F);
  CHECK(disabled_imported.angle_degrees == satin.angle_degrees);
  CHECK(disabled_imported.distance == satin.distance);
  CHECK(disabled_imported.size == satin.size);
  CHECK(disabled_imported.invert == satin.invert);
}

void psd_photoshop_satin_fixture_preserves_native_lfx2() {
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-satin-default.psd");
  CHECK(std::filesystem::exists(path));
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto* layer = find_layer_named(document.layers(), "Satin default");
  CHECK(layer != nullptr);
  CHECK(layer->layer_style().satins.size() == 1);
  const auto& satin = layer->layer_style().satins.front();
  CHECK(satin.enabled);
  CHECK(satin.blend_mode == patchy::BlendMode::Multiply);
  CHECK(satin.color.red == 0U);
  CHECK(satin.color.green == 0U);
  CHECK(satin.color.blue == 0U);
  CHECK(std::abs(satin.opacity - 0.5F) < 1.0e-6F);
  CHECK(std::abs(satin.angle_degrees - 19.0F) < 1.0e-6F);
  CHECK(std::abs(satin.distance - 11.0F) < 1.0e-6F);
  CHECK(std::abs(satin.size - 14.0F) < 1.0e-6F);
  CHECK(satin.invert);
  CHECK(!satin.anti_aliased);

  const auto preserved = std::find_if(layer->unknown_psd_blocks().begin(), layer->unknown_psd_blocks().end(),
                                      [](const patchy::UnknownPsdBlock& block) { return block.key == "lfx2"; });
  CHECK(preserved != layer->unknown_psd_blocks().end());
  CHECK(preserved->payload.size() == 5580U);

  // The untouched Photoshop payload wins over modeled regeneration and remains
  // byte-for-byte identical on save.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto resaved_payload = psd_layer_block_payload(psd_layer_extra_data(resaved, 1), "lfx2");
  CHECK(resaved_payload.has_value());
  CHECK(*resaved_payload == preserved->payload);

  const auto reread = patchy::psd::DocumentIo::read(resaved);
  const auto* reread_layer = find_layer_named(reread.layers(), "Satin default");
  CHECK(reread_layer != nullptr);
  CHECK(reread_layer->layer_style().satins.size() == 1);
  CHECK(reread_layer->layer_style().satins.front().invert);
  CHECK(std::abs(reread_layer->layer_style().satins.front().size - 14.0F) < 1.0e-6F);
}

// GitHub issue 256: the Layers panel's effect eyes write Photoshop's own hidden-effect shape
// (enab false; present true where the writer records presence) and read it back as a hidden
// instance, so a hidden style survives a save; the master switch is masterFXSwitch. A
// Photoshop file's unused classes (present false) still parse to nothing.
void psd_layer_style_hidden_effects_round_trip() {
  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  auto& layer = document.add_pixel_layer("Styled", solid_rgba(8, 8, 200, 40, 40, 255));
  patchy::LayerDropShadow shadow;
  shadow.enabled = false;  // hidden through the panel: no `present` key in Patchy's DrSh
  shadow.distance = 7.0F;
  shadow.size = 3.0F;
  layer.layer_style().drop_shadows.push_back(shadow);
  patchy::LayerStroke stroke;
  stroke.enabled = false;  // hidden: FrFX carries present=true
  stroke.size = 2.0F;
  stroke.color = patchy::RgbColor{10, 20, 30};
  layer.layer_style().strokes.push_back(stroke);
  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.color = patchy::RgbColor{0, 200, 0};
  layer.layer_style().color_overlays.push_back(overlay);
  layer.layer_style().effects_visible = false;
  CHECK(layer.layer_style().effect_count() == 3);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(bytes);
  const auto& style = reread.layers().front().layer_style();
  CHECK(!style.effects_visible);
  CHECK(style.effect_count() == 3);
  CHECK(style.drop_shadows.size() == 1 && !style.drop_shadows.front().enabled);
  CHECK(style.drop_shadows.size() == 1 && style.drop_shadows.front().distance == 7.0F);
  CHECK(style.strokes.size() == 1 && !style.strokes.front().enabled && style.strokes.front().size == 2.0F);
  CHECK(style.color_overlays.size() == 1 && style.color_overlays.front().enabled);

  // Photoshop's satin capture: one enabled Satin, every other class present=false and dropped.
  const auto fixture = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-satin-default.psd"));
  const auto* fixture_layer = find_layer_named(fixture.layers(), "Satin default");
  CHECK(fixture_layer != nullptr);
  CHECK(fixture_layer != nullptr && fixture_layer->layer_style().effect_count() == 1);
  CHECK(fixture_layer != nullptr && fixture_layer->layer_style().satins.size() == 1);
}

// The Layers panel rows under a layer (issue 361): Photoshop keeps their open/closed state in
// layer record flags bit 5 (0x20), one bit for the layer styles and Smart Filters lists.
void psd_layer_fx_expanded_flag_round_trips() {
  using patchy::test::committed_psd_fixture_path;
  using patchy::test::psd_raw_layer_record_flag_offsets;
  const auto flags_named = [](const std::vector<std::uint8_t>& bytes, const std::string& name) {
    for (const auto& [record_name, offset] : psd_raw_layer_record_flag_offsets(bytes)) {
      if (record_name == name) {
        return static_cast<int>(bytes[offset]);
      }
    }
    return -1;
  };
  const auto expanded_named = [](const patchy::Document& document, const std::string& name) {
    const auto* layer = find_layer_named(document.layers(), name);
    CHECK(layer != nullptr);
    return layer != nullptr ? patchy::layer_fx_expanded(*layer) : std::nullopt;
  };
  constexpr std::optional<bool> kOpen{true};
  constexpr std::optional<bool> kClosed{false};

  // Photoshop saves: layer styles open and closed.
  const auto bevel = patchy::psd::DocumentIo::read_file(committed_psd_fixture_path("photoshop-bevel-default.psd"));
  CHECK(expanded_named(bevel, "bevelled") == kOpen);
  const auto styled =
      patchy::psd::DocumentIo::read_file(committed_psd_fixture_path("photoshop-layer-style-4a-roundtrip.psd"));
  CHECK(expanded_named(styled, "Midpoint gradients") == kClosed);

  // Smart Filters: Photoshop saves them open. A cleared bit is a list closed in Photoshop: PS 2026
  // reopens and resaves such a file with the bit still clear (docs/ps-compat.md).
  std::vector<std::uint8_t> filters_bytes;
  {
    std::ifstream input(committed_psd_fixture_path("photoshop-smart-filter-adjustments.psd"), std::ios::binary);
    filters_bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }
  CHECK(flags_named(filters_bytes, "Levels master") == 0x28);
  CHECK(flags_named(filters_bytes, "Curves master") == 0x28);
  for (const auto& [record_name, offset] : psd_raw_layer_record_flag_offsets(filters_bytes)) {
    if (record_name == "Curves master") {
      filters_bytes[offset] = 0x08U;
    }
  }
  const auto filters = patchy::psd::DocumentIo::read(filters_bytes);
  const auto* open_filters = find_layer_named(filters.layers(), "Levels master");
  const auto* closed_filters = find_layer_named(filters.layers(), "Curves master");
  const auto* no_filters = find_layer_named(filters.layers(), "Source");
  CHECK(open_filters != nullptr && open_filters->smart_filter_stack() != nullptr);
  CHECK(closed_filters != nullptr && closed_filters->smart_filter_stack() != nullptr);
  CHECK(no_filters != nullptr && no_filters->smart_filter_stack() == nullptr);
  CHECK(expanded_named(filters, "Levels master") == kOpen);
  CHECK(expanded_named(filters, "Curves master") == kClosed);
  CHECK(!expanded_named(filters, "Source").has_value());  // nothing under it to show

  // The Layers panel seeds from it: layer styles closed unless open, Smart Filters open unless closed.
  std::set<patchy::LayerId> expanded_effects;
  std::set<patchy::LayerId> collapsed_filters;
  patchy::collect_initial_layer_fx_disclosure(filters.layers(), expanded_effects, collapsed_filters);
  CHECK(open_filters != nullptr && expanded_effects.contains(open_filters->id()) &&
        !collapsed_filters.contains(open_filters->id()));
  CHECK(closed_filters != nullptr && collapsed_filters.contains(closed_filters->id()) &&
        !expanded_effects.contains(closed_filters->id()));
  CHECK(no_filters != nullptr && !collapsed_filters.contains(no_filters->id()));

  // Patchy's rewrite keeps both Smart Filter states.
  const auto rewritten = patchy::psd::DocumentIo::write_layered_rgb8(filters);
  CHECK(flags_named(rewritten, "Levels master") == 0x28);
  CHECK(flags_named(rewritten, "Curves master") == 0x08);
  const auto reread_filters = patchy::psd::DocumentIo::read(rewritten);
  CHECK(expanded_named(reread_filters, "Levels master") == kOpen);
  CHECK(expanded_named(reread_filters, "Curves master") == kClosed);
  // Smart Filters with no recorded state write open, the Layers panel's default.
  auto stateless = filters;
  for (auto& layer : stateless.layers()) {
    layer.metadata_without_content_bump().erase(patchy::kLayerMetadataFxExpanded);
  }
  const auto stateless_bytes = patchy::psd::DocumentIo::write_layered_rgb8(stateless);
  CHECK(flags_named(stateless_bytes, "Curves master") == 0x28);
  CHECK(flags_named(stateless_bytes, "Source") == 0x08);

  // Patchy's own layers: the panel state goes onto the written copy, both states.
  patchy::Document document(8, 8, patchy::PixelFormat::rgb8());
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  auto& opened = document.add_pixel_layer("Opened", solid_rgba(8, 8, 200, 40, 40, 255));
  opened.layer_style().drop_shadows.push_back(shadow);
  auto& closed = document.add_pixel_layer("Closed", solid_rgba(8, 8, 40, 200, 40, 255));
  closed.layer_style().drop_shadows.push_back(shadow);
  (void)document.add_pixel_layer("Plain", solid_rgba(8, 8, 40, 40, 200, 255));
  // No state (every file before issue 361): every record keeps flags 0x08, the old bytes.
  const auto default_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  for (const auto& [name, offset] : psd_raw_layer_record_flag_offsets(default_bytes)) {
    CHECK(default_bytes[offset] == 0x08U);
  }
  const auto opened_id = find_layer_named(std::as_const(document).layers(), "Opened")->id();
  patchy::Document copy = document;
  patchy::apply_layer_fx_disclosure(copy.layers(), {opened_id}, {});
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(copy);
  CHECK(flags_named(bytes, "Opened") == 0x28);
  CHECK(flags_named(bytes, "Closed") == 0x08);
  CHECK(flags_named(bytes, "Plain") == 0x08);
  const auto reread = patchy::psd::DocumentIo::read(bytes);
  CHECK(expanded_named(reread, "Opened") == kOpen);
  CHECK(expanded_named(reread, "Closed") == kClosed);
  CHECK(!expanded_named(reread, "Plain").has_value());
}

void psd_photoshop_layer_style_4a_round_trip_fixture_imports() {
  const auto path =
      patchy::test::committed_psd_fixture_path("photoshop-layer-style-4a-roundtrip.psd");
  CHECK(std::filesystem::exists(path));
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto* layer = find_layer_named(document.layers(), "Midpoint gradients");
  CHECK(layer != nullptr);
  const auto& style = layer->layer_style();
  CHECK(style.satins.size() == 1);
  const auto& satin = style.satins.front();
  CHECK(satin.enabled);
  CHECK(satin.blend_mode == patchy::BlendMode::Screen);
  CHECK(satin.color.red == 17U && satin.color.green == 83U && satin.color.blue == 211U);
  CHECK(std::abs(satin.opacity - 0.37F) < 1.0e-6F);
  CHECK(satin.angle_degrees == -23.0F);
  CHECK(satin.distance == 9.0F);
  CHECK(satin.size == 6.0F);
  CHECK(!satin.invert);
  CHECK(!satin.anti_aliased);

  CHECK(style.gradient_fills.size() == 1);
  CHECK(style.strokes.size() == 1);
  for (const auto* gradient :
       {&style.gradient_fills.front().gradient, &style.strokes.front().gradient}) {
    CHECK(gradient->color_stops.size() == 2);
    CHECK(gradient->alpha_stops.size() == 2);
    CHECK(std::abs(gradient->color_stops[1].midpoint - 0.23F) < 1.0e-6F);
    CHECK(std::abs(gradient->alpha_stops[1].midpoint - 0.77F) < 1.0e-6F);
  }

  const auto preserved = std::find_if(layer->unknown_psd_blocks().begin(), layer->unknown_psd_blocks().end(),
                                      [](const patchy::UnknownPsdBlock& block) { return block.key == "lfx2"; });
  CHECK(preserved != layer->unknown_psd_blocks().end());
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto resaved_payload = psd_layer_block_payload(psd_first_layer_extra_data(resaved), "lfx2");
  CHECK(resaved_payload.has_value());
  CHECK(*resaved_payload == preserved->payload);
}

// Photoshop's per-layer tagged-block walk advances by the declared length
// rounded up to an even byte count, and one odd block makes it misparse every
// following block in that layer record as "unknown data" (the July 2026
// pinball Levels report). Walk every layer record of a written document,
// assert the even-length envelope invariant, and prove the rounding walk and
// Patchy's exact-advance walk both land exactly on each record's end. Returns
// every block key seen across the document.
std::unordered_set<std::string> collect_layer_block_keys_checking_even_envelopes(
    std::span<const std::uint8_t> bytes, bool large_document) {
  std::unordered_set<std::string> keys;
  patchy::psd::BigEndianReader reader(bytes);
  (void)patchy::psd::read_header(reader);
  reader.skip(reader.read_u32());  // color mode data
  reader.skip(reader.read_u32());  // image resources
  if (large_document) {
    (void)reader.read_u64();  // layer and mask section length
    (void)reader.read_u64();  // layer info length
  } else {
    (void)reader.read_u32();
    (void)reader.read_u32();
  }
  const auto layer_count_raw = static_cast<std::int16_t>(reader.read_u16());
  const auto layer_count = layer_count_raw < 0 ? -layer_count_raw : layer_count_raw;
  CHECK(layer_count > 0);
  for (std::int16_t index = 0; index < layer_count; ++index) {
    reader.skip(16);  // bounds
    const auto channel_count = reader.read_u16();
    for (std::uint16_t channel = 0; channel < channel_count; ++channel) {
      reader.skip(2U + (large_document ? 8U : 4U));  // channel id + byte length
    }
    reader.skip(12);  // blend signature/key, opacity, clipping, flags, filler
    const auto extra_length = reader.read_u32();
    const auto extra = reader.read_bytes(extra_length);
    patchy::psd::BigEndianReader blocks(extra);
    blocks.skip(blocks.read_u32());  // layer mask data
    blocks.skip(blocks.read_u32());  // blending ranges
    (void)patchy::test::read_pascal_padded(blocks, 4);
    auto rounded_cursor = static_cast<std::uint64_t>(blocks.position());
    while (blocks.remaining() >= 12U) {
      const auto signature = blocks.read_bytes(4);
      const bool narrow_signature = std::equal(signature.begin(), signature.end(), "8BIM");
      const bool wide_signature = std::equal(signature.begin(), signature.end(), "8B64");
      CHECK(narrow_signature || wide_signature);
      if (!narrow_signature && !wide_signature) {
        break;
      }
      const auto key_bytes = blocks.read_bytes(4);
      const std::string key(key_bytes.begin(), key_bytes.end());
      keys.insert(key);
      // The documented 8-byte-length key set (see psd_io_common.cpp); the
      // per-layer blocks this suite generates never hit it, but the walker
      // stays faithful to Photoshop's by-key rule.
      static const std::unordered_set<std::string> kWideLengthKeys{
          "LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
          "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD", "cinf"};
      const bool wide_length = wide_signature || (large_document && kWideLengthKeys.count(key) > 0U);
      const auto declared =
          wide_length ? blocks.read_u64() : static_cast<std::uint64_t>(blocks.read_u32());
      CHECK(declared % 2U == 0U);  // the even-length envelope invariant
      blocks.skip(static_cast<std::size_t>(declared));  // exact advance
      rounded_cursor = static_cast<std::uint64_t>(blocks.position()) + (declared % 2U);
    }
    CHECK(blocks.remaining() == 0U);      // the exact walk exhausts the record
    CHECK(rounded_cursor == extra.size());  // the rounding walk lands on the same end
  }
  return keys;
}

void psd_layer_tagged_blocks_declare_even_lengths() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  auto& base = document.add_pixel_layer("Base", solid_rgb(64, 48, 200, 180, 40));
  // A preserved foreign block with an odd payload re-emits under the even
  // envelope (the declared length grows by one zero pad byte).
  base.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"zzzz", {1, 2, 3}});

  patchy::Layer text_layer(document.allocate_layer_id(), "Odd Text", solid_rgba(32, 16, 255, 255, 255, 255));
  text_layer.set_bounds(patchy::Rect{4, 4, 32, 16});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Odd";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "17";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#102030";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.blend_mode = patchy::BlendMode::Multiply;
  shadow.color = patchy::RgbColor{0, 0, 0};
  shadow.opacity = 0.5F;
  shadow.angle_degrees = 120.0F;
  shadow.distance = 3.0F;
  shadow.size = 5.0F;
  text_layer.layer_style().drop_shadows.push_back(shadow);
  document.add_layer(std::move(text_layer));

  patchy::AdjustmentSettings levels;
  levels.kind = patchy::AdjustmentKind::Levels;
  levels.levels.red.black_output = 40;
  patchy::Layer levels_layer(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  levels_layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(levels_layer, levels);
  document.add_layer(std::move(levels_layer));

  patchy::AdjustmentSettings hue;
  hue.kind = patchy::AdjustmentKind::HueSaturation;
  hue.hue_saturation.hue_shift = 30;
  patchy::Layer hue_layer(document.allocate_layer_id(), "Hue", patchy::LayerKind::Adjustment);
  hue_layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(hue_layer, hue);
  document.add_layer(std::move(hue_layer));

  patchy::AdjustmentSettings curves;
  curves.kind = patchy::AdjustmentKind::Curves;
  curves.curves.rgb = {{0, 10}, {128, 200}, {255, 250}};
  patchy::Layer curves_layer(document.allocate_layer_id(), "Curves", patchy::LayerKind::Adjustment);
  curves_layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(curves_layer, curves);
  document.add_layer(std::move(curves_layer));

  const auto psd_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto psd_keys = collect_layer_block_keys_checking_even_envelopes(psd_bytes, false);
  for (const auto* key : {"luni", "zzzz", "TySh", "lfx2", "levl", "hue2", "curv"}) {
    CHECK(psd_keys.count(key) == 1U);
  }
  CHECK(psd_keys.count("plAD") == 0U);

  patchy::psd::WriteOptions options;
  options.large_document = true;
  const auto psb_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, options);
  const auto psb_keys = collect_layer_block_keys_checking_even_envelopes(psb_bytes, true);
  CHECK(psb_keys.count("TySh") == 1U);
  CHECK(psb_keys.count("zzzz") == 1U);
  CHECK(psb_keys.count("plAD") == 0U);
}

void psd_compound_vectors_use_plugin_resource_and_read_legacy_markers() {
  using namespace patchy;
  Document source(64, 48, PixelFormat::rgba8());
  for (int x : {4, 18}) {
    LiveShapeParams geometry;
    geometry.kind = LiveShapeKind::Rectangle;
    geometry.left = x; geometry.top = 5; geometry.right = x + 26; geometry.bottom = 36;
    VectorShapeContent shape;
    shape.path.subpaths = generate_live_shape_subpaths(geometry);
    shape.fill.color = x == 4 ? RgbColor{200, 40, 20} : RgbColor{20, 60, 210};
    Layer layer(source.allocate_layer_id(), "Paint", LayerKind::Pixel);
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    layer.set_vector_shape(std::move(shape));
    update_vector_shape_raster(layer, Rect::from_size(64, 48), nullptr);
    source.add_layer(std::move(layer));
  }
  const auto& originals = std::as_const(source).layers();
  const std::array<const Layer*, 2> paints{&originals[0], &originals[1]};
  const auto combined = combine_vector_appearances(paints);
  Document document(64, 48, PixelFormat::rgba8());
  Layer layer(document.allocate_layer_id(), "Merged", LayerKind::Pixel);
  layer.metadata()[kLayerMetadataVectorShape] = "1";
  layer.set_vector_shape(combined);
  layer.set_fill_opacity(0.4F);
  update_vector_shape_raster(layer, Rect::from_size(64, 48), nullptr);
  document.add_layer(std::move(layer));
  const auto revision = std::as_const(document).layers()[0].content_revision();
  for (const bool large : {false, true}) {
    const auto bytes = psd::DocumentIo::write_layered_rgb8(document, {large});
    const auto keys = collect_layer_block_keys_checking_even_envelopes(bytes, large);
    CHECK(!keys.contains("pvcl") && !keys.contains("pvfi"));
    CHECK(keys.contains("lyid") && keys.contains("SoCo") && keys.contains("vmsk"));
    psd::BigEndianReader reader(bytes);
    (void)psd::read_header(reader);
    reader.skip(reader.read_u32());
    const auto resources = reader.read_bytes(reader.read_u32());
    const auto resource = psd::find_image_resource_payload(resources, 4211);
    CHECK(resource && resource->size() == 28); // two group roles, 12-byte header
    const auto reread = psd::DocumentIo::read(bytes);
    CHECK(reread.layers().size() == 1 && layer_is_compound_vector(reread.layers()[0]));
    CHECK(reread.layers()[0].vector_shape()->parts.size() == 2);
    CHECK(std::abs(reread.layers()[0].fill_opacity() - 0.4F) < 0.001F);
    const auto before_pixels = Compositor{}.flatten_rgb8(document);
    const auto after_pixels = Compositor{}.flatten_rgb8(reread);
    CHECK(std::equal(before_pixels.data().begin(), before_pixels.data().end(), after_pixels.data().begin(), after_pixels.data().end()));
    auto prepared_native = psd::prepare_compound_vector_psd(document);
    CHECK(prepared_native.has_value());
    auto native = std::move(*prepared_native);
    const auto strip = [&](const auto& self, std::vector<Layer>& layers) -> void {
      for (auto& item : layers) {
        set_compound_vector_group_kind(item, CompoundVectorGroupKind::None);
        self(self, item.children());
      }
    };
    strip(strip, native.layers());
    // The malformed cases need real matching ids: without them even a valid
    // payload would be ignored, so those assertions would prove nothing.
    psd::apply_compound_vector_resource(native, *resource);
    CHECK(compound_vector_group_kind(std::as_const(native).layers()[0]) == CompoundVectorGroupKind::Content);
    CHECK(compound_vector_group_kind(std::as_const(native).layers()[0].children()[0]) == CompoundVectorGroupKind::FillOpacity);
    strip(strip, native.layers());
    auto corrupt = *resource;
    corrupt[5] = 2; // future version must not fold native groups
    psd::apply_compound_vector_resource(native, corrupt);
    CHECK(compound_vector_group_kind(std::as_const(native).layers()[0]) == CompoundVectorGroupKind::None);
    corrupt = *resource;
    corrupt[11] = 255; // inconsistent record count
    psd::apply_compound_vector_resource(native, corrupt);
    CHECK(compound_vector_group_kind(std::as_const(native).layers()[0]) == CompoundVectorGroupKind::None);
    corrupt = *resource;
    std::copy_n(corrupt.begin() + 12, 4, corrupt.begin() + 20); // duplicate native ids reject the whole record
    psd::apply_compound_vector_resource(native, corrupt);
    CHECK(compound_vector_group_kind(std::as_const(native).layers()[0]) == CompoundVectorGroupKind::None);
    CHECK(std::as_const(document).layers()[0].content_revision() == revision);
  }
  document.layers()[0].set_fill_opacity(1.0F);
  auto legacy = expand_compound_vectors(document, true);
  for (auto& block : legacy.layers()[0].unknown_psd_blocks()) {
    if (block.key == "pvcl") { block.key = "zzzz"; }
  }
  auto old_bytes = psd::DocumentIo::write_layered_rgb8(legacy);
  const std::string old_tag = "8BIMzzzz";
  auto pos = std::search(old_bytes.begin(), old_bytes.end(), old_tag.begin(), old_tag.end());
  CHECK(pos != old_bytes.end());
  std::copy_n("pvcl", 4, pos + 4);
  const auto old_read = psd::DocumentIo::read(old_bytes);
  CHECK(old_read.layers().size() == 1 && layer_is_compound_vector(old_read.layers()[0]));
  const auto healed = psd::DocumentIo::write_layered_rgb8(old_read);
  CHECK(!collect_layer_block_keys_checking_even_envelopes(healed, false).contains("pvcl"));
  const auto healed_read = psd::DocumentIo::read(healed);
  CHECK(layer_is_compound_vector(healed_read.layers()[0]));
}

void psd_compound_vectors_repair_little_everywhere_if_available() {
  using namespace patchy;
  const auto path = test::local_format_fixture_path("merge-visible", "Little-Everywhere_merged.psd");
  patchy::test::skip_unless_exists(path);
  const auto document = psd::DocumentIo::read_file(path);
  CHECK(layer_tree_count(document.layers()) == 305);
  const auto repaired = psd::DocumentIo::write_layered_rgb8(document);
  const auto keys = collect_layer_block_keys_checking_even_envelopes(repaired, false);
  CHECK(!keys.contains("pvcl") && !keys.contains("pvfi"));
  const auto reopened = psd::DocumentIo::read(repaired);
  CHECK(layer_tree_count(reopened.layers()) == 305);
  const auto before_pixels = Compositor{}.flatten_rgb8(document);
  const auto after_pixels = Compositor{}.flatten_rgb8(reopened);
  CHECK(std::equal(before_pixels.data().begin(), before_pixels.data().end(), after_pixels.data().begin(), after_pixels.data().end()));
  // The artifact is the repaired save above (the writer is deterministic, so a second
  // write_layered_rgb8_file of the same document only repeated that work).
  std::filesystem::create_directories("test-artifacts");
  std::ofstream file(std::filesystem::path("test-artifacts") / "Little-Everywhere_merged_fixed.psd", std::ios::binary);
  file.write(reinterpret_cast<const char*>(repaired.data()), static_cast<std::streamsize>(repaired.size()));
}

void psd_pinball_resave_writes_even_blocks_and_no_plad_if_available() {
  // The July 2026 user report: Photoshop showed "This document contains
  // unknown data which will be discarded" on every Patchy resave because the
  // Levels layer carried the private plAD key at an odd 143-byte length.
  const auto original =
      patchy::test::local_psd_fixture_path("pinball_retronight_poster_a3_from_photoshop.psd");
  patchy::test::skip_unless_exists(original);
  const auto document = patchy::psd::DocumentIo::read_file(original);
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto keys = collect_layer_block_keys_checking_even_envelopes(resaved, false);
  CHECK(keys.count("plAD") == 0U);
  CHECK(keys.count("levl") == 1U);

  // The Levels layer stays an editable adjustment through the resave.
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&)> find_levels =
      [&find_levels](const std::vector<patchy::Layer>& layers) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      if (layer.name() == "Levels 1") {
        return &layer;
      }
      if (const auto* nested = find_levels(layer.children()); nested != nullptr) {
        return nested;
      }
    }
    return nullptr;
  };
  const auto* levels_layer = find_levels(reread.layers());
  CHECK(levels_layer != nullptr);
  if (levels_layer != nullptr) {
    const auto settings = patchy::adjustment_settings_from_layer(*levels_layer);
    CHECK(settings.has_value());
    CHECK(settings->kind == patchy::AdjustmentKind::Levels);
  }

  // The legacy Patchy save (odd 143-byte plAD in the wild) heals on resave.
  const auto legacy =
      patchy::test::local_psd_fixture_path("pinball_retronight_poster_a3_from_patchy.psd");
  if (std::filesystem::exists(legacy)) {
    const auto legacy_resave =
        patchy::psd::DocumentIo::write_layered_rgb8(patchy::psd::DocumentIo::read_file(legacy));
    const auto legacy_keys = collect_layer_block_keys_checking_even_envelopes(legacy_resave, false);
    CHECK(legacy_keys.count("plAD") == 0U);
  }
}

void psd_xmp_dates_repair_basic_timezones_without_discarding_metadata() {
  using namespace patchy;
  const std::string prefix = "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'><rdf:Description xmlns:d='http://ns.adobe.com/xap/1.0/' ";
  const std::string suffix = "</rdf:Description></rdf:RDF></x:xmpmeta>";
  const std::string original = prefix +
      "d:CreateDate='2024-04-09T00:59:12-0700' d:ModifyDate='2024-04-09T00:59:33-07:00' title='2024-04-09T00:59:12-0700'>"
      "<d:MetadataDate>2024-04-09T00:59:12.123+0930</d:MetadataDate>"
      "<foreign xmlns:d='urn:unrelated' d:CreateDate='2024-04-09T00:59:12-0700'/>"
      "<!-- d:CreateDate='2024-04-09T00:59:12-0700' -->"
      "<![CDATA[2024-04-09T00:59:12-0700]]>" + suffix;
  const std::string expected = prefix +
      "d:CreateDate='2024-04-09T00:59:12-07:00' d:ModifyDate='2024-04-09T00:59:33-07:00' title='2024-04-09T00:59:12-0700'>"
      "<d:MetadataDate>2024-04-09T00:59:12.123+09:30</d:MetadataDate>"
      "<foreign xmlns:d='urn:unrelated' d:CreateDate='2024-04-09T00:59:12-0700'/>"
      "<!-- d:CreateDate='2024-04-09T00:59:12-0700' -->"
      "<![CDATA[2024-04-09T00:59:12-0700]]>" + suffix;
  const std::vector<std::uint8_t> iptc{0x1c, 2, 5, 0, 7, 'm', 'i', 'n', 'i', 'm', 'a', 'l'};
  Document document(2, 2, PixelFormat::rgb8());
  document.add_pixel_layer("Pixels", solid_rgb(2, 2, 10, 20, 30));
  psd::BigEndianWriter resources;
  const auto append_resource = [&](std::uint16_t id, std::span<const std::uint8_t> bytes) {
    resources.write_bytes(std::array<std::uint8_t, 4>{'8', 'B', 'I', 'M'});
    resources.write_u16(id);
    resources.write_u16(0);
    resources.write_u32(static_cast<std::uint32_t>(bytes.size()));
    resources.write_bytes(bytes);
    if (bytes.size() % 2U) resources.write_u8(0);
  };
  append_resource(1060, std::vector<std::uint8_t>(original.begin(), original.end()));
  append_resource(1028, iptc);
  document.metadata().raw_psd_image_resources = resources.bytes();
  for (const bool large : {false, true}) {
    psd::WriteOptions options;
    options.large_document = large;
    for (const bool flat : {false, true}) {
      const auto bytes = flat ? psd::DocumentIo::write_flat_rgb8(document, options)
                              : psd::DocumentIo::write_layered_rgb8(document, options);
      // The writer repaired the dates; the reader lifts XMP and IPTC into File Info
      // (docs/file-info.md), and a second save writes the same bytes back.
      const auto read = psd::DocumentIo::read(bytes);
      const auto& xmp = read.file_info().xmp;
      CHECK(xmp != nullptr);
      CHECK(std::string(xmp->begin(), xmp->end()) == expected);
      CHECK(read.file_info().iptc != nullptr && *read.file_info().iptc == iptc);
      const auto resaved = psd::image_resources_for_document(read, {});
      CHECK(psd::find_image_resource_payload(resaved, 1060).value() == *xmp);
      CHECK(psd::find_image_resource_payload(resaved, 1028).value() == iptc);
      const auto read_again = psd::DocumentIo::read(flat ? psd::DocumentIo::write_flat_rgb8(read, options)
                                                         : psd::DocumentIo::write_layered_rgb8(read, options));
      CHECK(*read_again.file_info().xmp == *xmp);
      CHECK(read_again.metadata().raw_psd_image_resources == read.metadata().raw_psd_image_resources);
    }
  }
  CHECK(document.metadata().raw_psd_image_resources == resources.bytes());
}

// Photoshop also rejects the EXIF date form in an XMP date ("This file contains file info
// data which cannot be read and has been ignored"; some GIMP versions write it). The writer
// saves the date with hyphens and a T, a basic zone with its colon, and leaves alone every
// value that does not read as a whole date and every property that is not a date.
void psd_xmp_dates_repair_exif_style_dates() {
  using namespace patchy;
  const std::string prefix =
      "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>"
      "<rdf:Description xmlns:d='http://ns.adobe.com/xap/1.0/' xmlns:p='http://ns.adobe.com/photoshop/1.0/' "
      "xmlns:e='http://ns.adobe.com/exif/1.0/' xmlns:t='http://ns.adobe.com/tiff/1.0/' ";
  const std::string suffix = "</rdf:Description></rdf:RDF></x:xmpmeta>";
  const std::string unchanged =
      "<e:DateTimeDigitized>2025:13:05T22:24:52</e:DateTimeDigitized>"
      "<e:GPSTimeStamp>2025:10:05T22:24:52 extra</e:GPSTimeStamp>"
      "<d:Label>2025:10:05T22:24:52+01:00</d:Label>"
      "<t:Make>2025:10:05 22:24:52</t:Make>"
      "<!-- <d:CreateDate>2025:10:05T22:24:52+01:00</d:CreateDate> -->";
  const std::string original = prefix +
      "d:CreateDate='2025:10:05T22:24:52+01:00' title='2025:10:05T22:24:52+01:00'>"
      "<p:DateCreated> 2025:10:05T22:24:52.5-0400 </p:DateCreated>"
      "<d:ModifyDate>2025:10:05 22:24:52</d:ModifyDate>"
      "<d:MetadataDate>2025:10:05</d:MetadataDate>"
      "<e:DateTimeOriginal>2025:10:05T22:24Z</e:DateTimeOriginal>" + unchanged + suffix;
  const std::string expected = prefix +
      "d:CreateDate='2025-10-05T22:24:52+01:00' title='2025:10:05T22:24:52+01:00'>"
      "<p:DateCreated> 2025-10-05T22:24:52.5-04:00 </p:DateCreated>"
      "<d:ModifyDate>2025-10-05T22:24:52</d:ModifyDate>"
      "<d:MetadataDate>2025-10-05</d:MetadataDate>"
      "<e:DateTimeOriginal>2025-10-05T22:24Z</e:DateTimeOriginal>" + unchanged + suffix;
  Document document(2, 2, PixelFormat::rgb8());
  document.add_pixel_layer("Pixels", solid_rgb(2, 2, 10, 20, 30));
  document.file_info().xmp = make_metadata_bytes(std::vector<std::uint8_t>(original.begin(), original.end()));
  for (const bool flat : {false, true}) {
    const auto read = psd::DocumentIo::read(flat ? psd::DocumentIo::write_flat_rgb8(document)
                                                 : psd::DocumentIo::write_layered_rgb8(document));
    const auto& xmp = read.file_info().xmp;
    CHECK(xmp != nullptr);
    CHECK(xmp != nullptr && std::string(xmp->begin(), xmp->end()) == expected);
    // Already repaired: a second save writes the same packet.
    const auto resaved = psd::image_resources_for_document(read, {});
    CHECK(xmp != nullptr && psd::find_image_resource_payload(resaved, 1060).value() == *xmp);
  }
  // The document keeps what its source said.
  CHECK(std::string(document.file_info().xmp->begin(), document.file_info().xmp->end()) == original);
}


// The Saving dialog's progress (psd::WriteOptions::progress): the composite, then each
// top-level layer by name, then the assembly; reporting never changes the bytes.
void psd_write_progress_reports_layers_and_keeps_bytes() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer lower(64, 48, patchy::PixelFormat::rgba8());
  lower.clear(200);
  document.add_pixel_layer("Lower", std::move(lower));
  patchy::Layer folder(document.allocate_layer_id(), "Page 2", patchy::LayerKind::Group);
  patchy::PixelBuffer inner(64, 48, patchy::PixelFormat::rgba8());
  inner.clear(90);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Inner", std::move(inner)));
  document.add_layer(std::move(folder));

  const auto plain = patchy::psd::DocumentIo::write_layered_rgb8(document, patchy::psd::WriteOptions{});
  std::vector<std::tuple<int, int, std::string>> reports;
  patchy::psd::WriteOptions options;
  options.progress = [&reports](int done, int total, const std::string& label) {
    reports.emplace_back(done, total, label);
  };
  const auto reported = patchy::psd::DocumentIo::write_layered_rgb8(document, options);
  CHECK(reported == plain);
  const std::vector<std::tuple<int, int, std::string>> expected{
      {0, 3, ""}, {1, 3, "Lower"}, {2, 3, "Page 2"}, {3, 3, ""}};
  CHECK(reports == expected);
}

}  // namespace

std::vector<patchy::test::TestCase> psd_writer_stability_tests() {
  return {
      {"psd_write_progress_reports_layers_and_keeps_bytes", psd_write_progress_reports_layers_and_keeps_bytes},
      {"psd_xmp_dates_repair_basic_timezones_without_discarding_metadata",
       psd_xmp_dates_repair_basic_timezones_without_discarding_metadata},
      {"psd_xmp_dates_repair_exif_style_dates", psd_xmp_dates_repair_exif_style_dates},
      {"psb_write_accepts_over_30k_dimension_psd_rejects",
       psb_write_accepts_over_30k_dimension_psd_rejects},
      {"psd_layered_writer_bytes_are_stable", psd_layered_writer_bytes_are_stable},
      {"psd_compound_vectors_use_plugin_resource_and_read_legacy_markers", psd_compound_vectors_use_plugin_resource_and_read_legacy_markers},
      {"psd_compound_vectors_repair_little_everywhere_if_available", psd_compound_vectors_repair_little_everywhere_if_available},
      {"psd_layer_tagged_blocks_declare_even_lengths", psd_layer_tagged_blocks_declare_even_lengths},
      {"psd_pinball_resave_writes_even_blocks_and_no_plad_if_available",
       psd_pinball_resave_writes_even_blocks_and_no_plad_if_available},
      {"psd_layered_write_keeps_merged_transparency_in_composite",
       psd_layered_write_keeps_merged_transparency_in_composite},
      {"psd_legacy_black_composite_fixture_keeps_layer_transparency",
       psd_legacy_black_composite_fixture_keeps_layer_transparency},
      {"psd_photoshop_unlinked_mask_fixture_reads_unlinked",
       psd_photoshop_unlinked_mask_fixture_reads_unlinked},
      {"psd_generated_drop_shadow_marks_angle_as_local",
       psd_generated_drop_shadow_marks_angle_as_local},
      {"psd_continuous_drop_shadow_uses_plugin_resource", psd_continuous_drop_shadow_uses_plugin_resource},
      {"psd_recognized_text_group_marker_uses_plugin_resource",
       psd_recognized_text_group_marker_uses_plugin_resource},
      {"psd_star_inner_radius_and_curves_use_plugin_resource",
       psd_star_inner_radius_and_curves_use_plugin_resource},
      {"psd_drop_shadow_resolves_photoshop_global_light",
       psd_drop_shadow_resolves_photoshop_global_light},
      {"psd_global_light_updates_preserved_lagl_and_transferred_layers",
       psd_global_light_updates_preserved_lagl_and_transferred_layers},
      {"psd_photoshop_global_light_shadow_fixture_resolves_angle",
       psd_photoshop_global_light_shadow_fixture_resolves_angle},
      {"psd_arrows_load_save_stays_compressed_if_available",
       psd_arrows_load_save_stays_compressed_if_available},
      {"psd_layer_styles_round_trip_patchy_effects", psd_layer_styles_round_trip_patchy_effects},
      {"psd_gradient_outer_glow_survives_copy_and_unrelated_edits",
       psd_gradient_outer_glow_survives_copy_and_unrelated_edits},
      {"psd_generated_stroke_descriptors_match_photoshop_shape",
       psd_generated_stroke_descriptors_match_photoshop_shape},
      {"psd_gradient_midpoints_write_mdpn_and_round_trip",
       psd_gradient_midpoints_write_mdpn_and_round_trip},
      {"psd_generated_satin_descriptor_matches_photoshop_shape",
       psd_generated_satin_descriptor_matches_photoshop_shape},
      {"psd_layer_style_hidden_effects_round_trip", psd_layer_style_hidden_effects_round_trip},
      {"psd_layer_fx_expanded_flag_round_trips", psd_layer_fx_expanded_flag_round_trips},
      {"psd_photoshop_satin_fixture_preserves_native_lfx2",
       psd_photoshop_satin_fixture_preserves_native_lfx2},
      {"psd_photoshop_layer_style_4a_round_trip_fixture_imports",
       psd_photoshop_layer_style_4a_round_trip_fixture_imports},
  };
}
