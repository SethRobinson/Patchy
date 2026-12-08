// GIMP .xcf import (docs/xcf.md). Committed tests build their bytes in code
// (tests/xcf_test_builder.hpp) or read the small GIMP-made files in test-fixtures/xcf;
// GIMP's fixture set and the public corpus are optional local fixtures
// (local-test-fixtures/xcf, local-test-fixtures/xcf-corpus).

#include "color/color_management.hpp"
#include "color/rgb_profiles.hpp"
#include "core/blend_math.hpp"
#include "core/blend_math_deep.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "core/style_contour.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_shape.hpp"
#include "formats/document_flatten.hpp"
#include "formats/format_registry.hpp"
#include "formats/image_open_diagnosis.hpp"
#include "formats/layered_blend_support.hpp"
#include "formats/metadata/exif_tags.hpp"
#include "formats/metadata/iptc_iim.hpp"
#include "formats/metadata/metadata_edit.hpp"
#include "formats/metadata/metadata_view.hpp"
#include "formats/metadata/tiff_ifd.hpp"
#include "formats/metadata/xmp.hpp"
#include "formats/ora_document_io.hpp"
#include "formats/stb/stb_image.h"
#include "formats/xcf_document_io.hpp"
#include "formats/xcf_internal.hpp"
#include "support/decode_budget.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"
#include "xcf_test_builder.hpp"

#include <algorithm>
#include <cctype>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

using patchy::BlendMode;
using patchy::Document;
using patchy::RgbColor;
namespace builder = patchy::test::xcf;

// --- helpers --------------------------------------------------------------------------------

[[nodiscard]] const patchy::Layer* find_named(const std::vector<patchy::Layer>& layers, const std::string& name) {
  for (const auto& layer : layers) {
    if (layer.name() == name) {
      return &layer;
    }
    if (const auto* child = find_named(layer.children(), name)) {
      return child;
    }
  }
  return nullptr;
}

[[nodiscard]] std::array<std::uint8_t, 4> rgba_at(const patchy::Layer& layer, std::int32_t x, std::int32_t y) {
  return patchy::display_rgba8_at(std::as_const(layer).pixels(), x, y);
}

[[nodiscard]] std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// The document's composite as 8-bit straight RGBA, whatever its depth, after the sRGB
// conversion the open path makes for an embedded profile (docs/rgb-profiles.md).
[[nodiscard]] patchy::PixelBuffer composite_rgba8(const Document& source) {
  Document document = source;
  const auto profile = std::as_const(document).color_state().embedded_icc_profile;
  if (!profile.empty() && patchy::rgb_profile_needs_conversion(profile)) {
    (void)patchy::convert_document_rgb_profile(document, {}, patchy::RenderingIntent::RelativeColorimetric, true);
  }
  if (document.color_state().bit_depth == patchy::BitDepth::UInt8) {
    return patchy::flatten_document_rgba8(document);
  }
  const auto deep = patchy::Compositor().flatten_rgba_deep(document);
  patchy::PixelBuffer out(deep.width(), deep.height(), patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < deep.height(); ++y) {
    for (std::int32_t x = 0; x < deep.width(); ++x) {
      const auto px = patchy::display_rgba8_at(deep, x, y);
      std::memcpy(out.pixel(x, y), px.data(), 4);
    }
  }
  return out;
}

// Writes `pixels` (8-bit RGBA) as test-artifacts/<folder>/<name>.png for a look beside
// GIMP's render.
void write_png_artifact(const std::string& folder, const std::string& name, const patchy::PixelBuffer& pixels) {
  const auto dir = std::filesystem::path("test-artifacts") / folder;
  std::filesystem::create_directories(dir);
  const auto png = patchy::ora::detail::encode_png(pixels);
  std::ofstream file(dir / (name + ".png"), std::ios::binary);
  file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

struct Difference {
  double mean{0.0};  // per channel, 8-bit units, on premultiplied RGBA
  int worst{0};
  double bad_fraction{0.0};  // pixels with any channel off by more than 8
};

// Compares a composite with a PNG (8 or 16-bit, any channel count) on premultiplied RGBA.
[[nodiscard]] std::optional<Difference> compare_with_png(const patchy::PixelBuffer& composite,
                                                         const std::filesystem::path& png) {
  const auto bytes = read_bytes(png);
  int width = 0;
  int height = 0;
  int components = 0;
  auto* decoded = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &components, 4);
  if (decoded == nullptr) {
    return std::nullopt;
  }
  if (width != composite.width() || height != composite.height()) {
    stbi_image_free(decoded);
    return std::nullopt;
  }
  Difference difference;
  double total = 0.0;
  std::size_t bad = 0;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const auto* a = decoded + (static_cast<std::size_t>(y) * width + x) * 4;
      const auto* b = composite.pixel(x, y);
      int pixel_worst = 0;
      for (int c = 0; c < 4; ++c) {
        const double pa = c == 3 ? a[3] : a[c] * a[3] / 255.0;
        const double pb = c == 3 ? b[3] : b[c] * b[3] / 255.0;
        const int delta = static_cast<int>(std::lround(std::abs(pa - pb)));
        total += std::abs(pa - pb);
        pixel_worst = std::max(pixel_worst, delta);
      }
      difference.worst = std::max(difference.worst, pixel_worst);
      bad += pixel_worst > 8 ? 1U : 0U;
    }
  }
  stbi_image_free(decoded);
  difference.mean = total / (static_cast<double>(width) * height * 4.0);
  difference.bad_fraction = static_cast<double>(bad) / (static_cast<double>(width) * height);
  return difference;
}

// A gradient RGBA drawable (8-bit), so tiles and channels differ from pixel to pixel.
[[nodiscard]] builder::Drawable gradient(std::uint32_t width, std::uint32_t height, bool alpha = true) {
  builder::Drawable d;
  d.width = width;
  d.height = height;
  d.bpp = alpha ? 4 : 3;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      d.pixels.push_back(static_cast<std::uint8_t>(x * 3));
      d.pixels.push_back(static_cast<std::uint8_t>(y * 5));
      d.pixels.push_back(static_cast<std::uint8_t>((x + y) * 2));
      if (alpha) {
        d.pixels.push_back(static_cast<std::uint8_t>(255 - ((x * 7 + y) % 200)));
      }
    }
  }
  return d;
}

[[nodiscard]] builder::Layer pixel_layer(const std::string& name, builder::Drawable drawable, std::int32_t x = 0,
                                         std::int32_t y = 0) {
  builder::Layer layer;
  layer.name = name;
  layer.type = drawable.bpp == 4 ? 1U : 0U;
  layer.drawable = std::move(drawable);
  layer.properties.push_back(builder::prop_offsets(x, y));
  return layer;
}

[[nodiscard]] builder::Image structure_image(int version, builder::Compression compression) {
  builder::Image image;
  image.version = version;
  image.width = 100;
  image.height = 80;
  image.compression = compression;
  image.properties.push_back([] {
    builder::Bytes b;
    b.f32(150.0F);
    b.f32(150.0F);
    return builder::Property{builder::kResolution, b.data, std::nullopt};
  }());
  // Top first: a text layer, a group with two children (one masked), a background.
  auto top = pixel_layer("Top", gradient(70, 66), 5, 7);
  top.properties.push_back(builder::prop_u32(builder::kMode, 30));  // Multiply
  top.properties.push_back(builder::prop_u32(builder::kOpacity, 128));
  top.properties.push_back(builder::prop_f32(builder::kFloatOpacity, 0.5F));
  top.properties.push_back(builder::prop_u32(builder::kColorTag, 6));
  top.properties.push_back(builder::prop_u32(builder::kLockAlpha, 1));
  top.properties.push_back(builder::prop_empty(builder::kActiveLayer));
  image.layers.push_back(top);
  builder::Layer group;
  group.name = "Group";
  group.drawable = builder::solid(30, 20, {0, 0, 0, 0});
  group.properties = {builder::prop_empty(builder::kGroupItem), builder::prop_offsets(10, 10),
                      builder::prop_u32(builder::kMode, 61), builder::prop_u32(builder::kGroupItemFlags, 0),
                      builder::prop_u32(builder::kVisible, 1)};
  image.layers.push_back(group);
  auto child = pixel_layer("Child", builder::solid(20, 10, {200, 100, 50, 255}), 10, 10);
  child.properties.push_back(builder::prop_item_path({1, 0}));
  child.properties.push_back(builder::prop_u32(builder::kMode, 46));  // Grain Extract
  builder::Channel mask;
  mask.name = "Child mask";
  mask.drawable = builder::solid(20, 10, {64});
  child.mask = mask;
  child.properties.push_back(builder::prop_u32(builder::kApplyMask, 0));
  image.layers.push_back(child);
  auto hidden = pixel_layer("Hidden", builder::solid(5, 5, {1, 2, 3, 255}), 20, 15);
  hidden.properties.push_back(builder::prop_item_path({1, 1}));
  hidden.properties.push_back(builder::prop_u32(builder::kVisible, 0));
  hidden.properties.push_back(builder::prop_u32(builder::kLockContent, 1));
  image.layers.push_back(hidden);
  auto background = pixel_layer("Background", gradient(100, 80, false));
  background.type = 0;
  image.layers.push_back(background);
  return image;
}

void check_structure_document(const Document& document) {
  CHECK(document.width() == 100 && document.height() == 80);
  CHECK(std::abs(document.print_settings().horizontal_ppi - 150.0) < 1e-6);
  const auto& layers = document.layers();
  CHECK(layers.size() == 3);
  // GIMP's alpha-less bottom layer is an ordinary layer with only GIMP's locks (#547).
  CHECK(layers[0].name() == "Background");
  CHECK(layers[0].lock_flags() == patchy::kLayerLockNone);
  CHECK(patchy::background_layer(layers, document.width(), document.height()) == nullptr);
  CHECK(rgba_at(layers[0], 10, 4) == (std::array<std::uint8_t, 4>{30, 20, 28, 255}));
  CHECK(layers[1].name() == "Group" && layers[1].kind() == patchy::LayerKind::Group);
  CHECK(layers[1].blend_mode() == BlendMode::PassThrough);
  CHECK(!patchy::layer_group_expanded(layers[1]));
  CHECK(layers[1].children().size() == 2);
  CHECK(layers[1].children()[0].name() == "Hidden");  // bottom first
  CHECK(!layers[1].children()[0].visible());
  CHECK(patchy::layer_locks_image_pixels(layers[1].children()[0]));
  const auto& child = layers[1].children()[1];
  CHECK(child.name() == "Child" && child.blend_mode() == BlendMode::GrainExtract);
  CHECK(child.mask().has_value() && child.mask()->disabled);
  CHECK(child.mask()->bounds == (patchy::Rect{10, 10, 20, 10}));
  CHECK(std::as_const(child).mask()->pixels.pixel(3, 3)[0] == 64);
  const auto& top = layers[2];
  CHECK(top.name() == "Top" && top.blend_mode() == BlendMode::LinearMultiply);  // GIMP 2.10+ Multiply
  CHECK(std::abs(top.opacity() - 0.5F) < 1e-6F);
  CHECK(top.bounds() == (patchy::Rect{5, 7, 70, 66}));
  CHECK(top.color_label() == patchy::kLayerColorRed);
  CHECK(patchy::layer_locks_transparent_pixels(top));
  CHECK(document.active_layer_id() == top.id());
  // A pixel in each of the tiles of the 70 x 66 layer (it spans four).
  for (const auto& [x, y] : {std::pair{0, 0}, std::pair{65, 3}, std::pair{2, 65}, std::pair{69, 65}}) {
    const auto px = rgba_at(top, x, y);
    if (px[0] != static_cast<std::uint8_t>(x * 3) || px[1] != static_cast<std::uint8_t>(y * 5)) {
      std::cout << "  Top at " << x << "," << y << ": " << int(px[0]) << " " << int(px[1]) << " " << int(px[2]) << " "
                << int(px[3]) << "\n";
    }
    CHECK(px[0] == static_cast<std::uint8_t>(x * 3) && px[1] == static_cast<std::uint8_t>(y * 5));
    CHECK(px[2] == static_cast<std::uint8_t>((x + y) * 2) && px[3] == static_cast<std::uint8_t>(255 - ((x * 7 + y) % 200)));
  }
}

// --- tests --------------------------------------------------------------------------------

// GIMP has no Background layer (#547): an alpha-less bottom layer that covers the canvas
// opens as an ordinary opaque layer with only the locks GIMP saved.
void xcf_alpha_less_bottom_layer_keeps_only_gimps_locks() {
  for (const bool locked : {false, true}) {
    builder::Image image;
    image.width = 16;
    image.height = 12;
    image.layers.push_back(pixel_layer("Top", builder::solid(4, 4, {255, 0, 0, 255}), 2, 2));
    auto bottom = pixel_layer("Visible", gradient(16, 12, false));
    if (locked) {
      bottom.properties.push_back(builder::prop_u32(builder::kLockPosition, 1));
      bottom.properties.push_back(builder::prop_u32(builder::kLockContent, 1));
    }
    image.layers.push_back(bottom);
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    const auto& layers = document.layers();
    CHECK(layers.size() == 2 && layers[0].name() == "Visible");
    CHECK(layers[0].lock_flags() ==
          (locked ? patchy::kLayerLockPosition | patchy::kLayerLockImagePixels : patchy::kLayerLockNone));
    CHECK(patchy::background_layer(layers, document.width(), document.height()) == nullptr);
    CHECK(layers[0].bounds() == (patchy::Rect{0, 0, 16, 12}));
    for (const auto& [x, y] : {std::pair{0, 0}, std::pair{15, 11}, std::pair{7, 5}}) {
      CHECK(rgba_at(layers[0], x, y) == (std::array<std::uint8_t, 4>{static_cast<std::uint8_t>(x * 3),
                                                                     static_cast<std::uint8_t>(y * 5),
                                                                     static_cast<std::uint8_t>((x + y) * 2), 255}));
    }
  }
}

// philipzae's file from #547 (local-test-fixtures/xcf-issue-547, README.txt there): the bottom
// layer has no lock in GIMP and none in Patchy; the locks GIMP set on the others come through.
void xcf_issue_547_bottom_layer_has_no_locks_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-547";
  patchy::test::skip_unless_exists(dir / "README.txt");
  const auto document = patchy::xcf::DocumentIo::read_file(dir / "layer-switches.xcf");
  const auto& layers = document.layers();
  CHECK(!layers.empty() && layers.front().name() == "Visible");
  CHECK(layers.front().lock_flags() == patchy::kLayerLockNone);
  CHECK(patchy::background_layer(layers, document.width(), document.height()) == nullptr);
  const auto locks = [&](const char* name) {
    const auto* layer = find_named(layers, name);
    CHECK(layer != nullptr);
    return layer != nullptr ? layer->lock_flags() : patchy::kLayerLockNone;
  };
  CHECK(locks("Lock alpha") == patchy::kLayerLockTransparentPixels);
  CHECK(locks("Lock pixels") == patchy::kLayerLockImagePixels);
  CHECK(locks("Lock position and size") == patchy::kLayerLockPosition);
  CHECK(locks("Lock visibility") == patchy::kLayerLockNone);
  CHECK(locks("Lock all") ==
        (patchy::kLayerLockTransparentPixels | patchy::kLayerLockImagePixels | patchy::kLayerLockPosition));
}

// --- GIMP 3.2 vector layers (docs/xcf.md, "Vector layers") ----------------------------------

struct VectorSpec {
  bool modified{false};
  std::uint32_t tattoo{5};
  bool filled{true};
  bool stroked{true};
  std::uint32_t fill_style{0};
  std::array<float, 4> fill{1.0F, 0.0F, 0.0F, 1.0F};
  std::array<float, 4> stroke{0.0F, 0.0F, 1.0F, 1.0F};
  float width{2.0F};
  std::uint32_t cap{1};
  std::uint32_t join{2};
  float miter{4.0F};
  std::vector<float> dashes{};
};

// PROP_VECTOR_LAYER as GIMP 3.2 writes it: colors as R'G'B'A float, a pattern resource.
[[nodiscard]] builder::Property vector_layer_property(const VectorSpec& spec) {
  builder::Bytes b;
  const auto color = [&b](const std::array<float, 4>& rgba) {
    b.string("R'G'B'A float");
    b.u32(16);
    for (const float value : rgba) {
      std::uint32_t bits = 0;
      std::memcpy(&bits, &value, sizeof(bits));
      for (int i = 0; i < 4; ++i) b.u8(static_cast<std::uint8_t>(bits >> (8 * i)));  // little-endian samples
    }
    b.u32(0);  // no profile
  };
  b.u32(spec.modified ? 1 : 0);
  b.u32(spec.tattoo);
  b.u32(spec.filled ? 1 : 0);
  b.u32(spec.stroked ? 1 : 0);
  b.u32(spec.fill_style);
  b.u32(1);
  color(spec.fill);
  b.string("Pine");
  b.string("${gimp_data_dir}/patterns/Wood/pine.pat");
  b.u32(0);
  b.u32(0);  // stroke style: solid
  b.u32(1);
  color(spec.stroke);
  b.u32(0);  // a NULL pattern
  b.f32(spec.width);
  b.u32(spec.cap);
  b.u32(spec.join);
  b.f32(spec.miter);
  b.u32(static_cast<std::uint32_t>(spec.dashes.size()));
  for (const float dash : spec.dashes) b.f32(dash);
  return builder::Property{47, b.data, std::nullopt};
}

// A version 18+ path record: one polygon (anchors only) per stroke, closed unless `closed` is false.
[[nodiscard]] std::vector<std::uint8_t> path_structure(const std::string& name, std::uint32_t tattoo,
                                                       const std::vector<std::vector<std::pair<double, double>>>& strokes,
                                                       bool closed = true) {
  builder::Bytes body;
  body.u32(20);  // PROP_TATTOO
  body.u32(4);
  body.u32(tattoo);
  body.u32(0);
  body.u32(0);
  body.u32(1);  // version
  body.u32(static_cast<std::uint32_t>(strokes.size()));
  for (const auto& points : strokes) {
    body.u32(1);  // Bezier
    body.u32(closed ? 1 : 0);
    body.u32(2);  // floats per point
    body.u32(static_cast<std::uint32_t>(points.size()));
    for (const auto& [x, y] : points) {
      body.u32(0);  // anchor
      body.f32(static_cast<float>(x));
      body.f32(static_cast<float>(y));
    }
  }
  builder::Bytes b;
  b.string(name);
  b.u32(static_cast<std::uint32_t>(body.data.size()));
  b.append(body.data);
  return b.data;
}

void xcf_vector_layers_open_as_shape_layers() {
  builder::Image image;
  image.version = 24;
  image.width = 40;
  image.height = 30;
  // A square with a square hole: GIMP fills a path's strokes by the even-odd rule.
  image.path_structures.push_back(
      path_structure("Ring", 5, {{{4, 4}, {28, 4}, {28, 26}, {4, 26}}, {{12, 12}, {20, 12}, {20, 18}, {12, 18}}}));
  image.path_structures.push_back(path_structure("Box", 9, {{{30, 2}, {38, 2}, {38, 10}, {30, 10}}}));
  const auto vector_layer = [](const std::string& name, const VectorSpec& spec) {
    auto layer = pixel_layer(name, builder::solid(40, 30, {0, 255, 0, 255}));
    layer.properties.push_back(vector_layer_property(spec));
    return layer;
  };
  image.layers.push_back(vector_layer("Lost path", VectorSpec{.tattoo = 77}));
  image.layers.push_back(vector_layer("Painted on", VectorSpec{.modified = true, .tattoo = 9}));
  image.layers.push_back(vector_layer("Pattern fill", VectorSpec{.tattoo = 9, .fill_style = 1}));
  image.layers.push_back(vector_layer("Dashed outline",
                                      VectorSpec{.tattoo = 9, .filled = false, .stroke = {1.0F, 1.0F, 0.0F, 0.5F},
                                                 .width = 1.5F, .cap = 2, .join = 0, .miter = 0.0F,
                                                 .dashes = {3.0F, 1.0F}}));
  image.layers.push_back(vector_layer("Ring", VectorSpec{}));
  const auto bytes = builder::write(image);
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(bytes, &notices);

  // Damaged vector records open or refuse, never crash.
  std::uint64_t state = 0x2545F4914F6CDD1DULL;
  for (int round = 0; round < 400; ++round) {
    auto damaged = bytes;
    state ^= state << 13U;
    state ^= state >> 7U;
    state ^= state << 17U;
    damaged[static_cast<std::size_t>(state % damaged.size())] ^= static_cast<std::uint8_t>(1U << (state >> 61U));
    if (round % 4 == 0) {
      damaged.resize(static_cast<std::size_t>((state >> 8U) % damaged.size()));
    }
    try {
      (void)patchy::xcf::DocumentIo::read(damaged);
    } catch (const std::runtime_error&) {
    }
  }

  const auto* ring = find_named(document.layers(), "Ring");
  CHECK(ring != nullptr && patchy::layer_is_vector_shape(*ring));
  if (ring != nullptr && ring->vector_shape() != nullptr) {
    const auto& shape = *ring->vector_shape();
    CHECK(shape.path.subpaths.size() == 2);
    CHECK(shape.path.subpaths[0].shape_group == 0 && shape.path.subpaths[1].shape_group == 0);
    CHECK(shape.path.subpaths[0].closed && shape.path.subpaths[0].anchors.size() == 4);
    CHECK(shape.path.subpaths[0].anchors[1].anchor_x == 28.0 && shape.path.subpaths[0].anchors[1].anchor_y == 4.0);
    CHECK(shape.fill.kind == patchy::VectorFillKind::Solid && shape.fill.color == (RgbColor{255, 0, 0}));
    CHECK(shape.stroke.enabled && shape.stroke.width == 2.0);
    CHECK(shape.stroke.alignment == patchy::VectorStrokeAlignment::Center);
    CHECK(shape.stroke.cap == patchy::VectorStrokeCap::Round && shape.stroke.join == patchy::VectorStrokeJoin::Bevel);
    CHECK(shape.stroke.miter_limit == 4.0 && shape.stroke.dashes.empty());
    CHECK(shape.stroke.content.kind == patchy::VectorFillKind::Solid &&
          shape.stroke.content.color == (RgbColor{0, 0, 255}));
    // Patchy drew it: red inside, nothing in the hole, the stroke on the edge; GIMP's green
    // raster is gone.
    const auto at = [&](std::int32_t x, std::int32_t y) {
      return rgba_at(*ring, x - ring->bounds().x, y - ring->bounds().y);
    };
    CHECK(at(8, 20) == (std::array<std::uint8_t, 4>{255, 0, 0, 255}));
    CHECK(at(16, 15)[3] == 0);
    CHECK(at(28, 15)[2] > 200 && at(28, 15)[0] < 60);
  }

  const auto* dashed = find_named(document.layers(), "Dashed outline");
  CHECK(dashed != nullptr && patchy::layer_is_vector_shape(*dashed));
  if (dashed != nullptr && dashed->vector_shape() != nullptr) {
    const auto& shape = *dashed->vector_shape();
    CHECK(shape.fill.kind == patchy::VectorFillKind::None);
    CHECK(shape.stroke.enabled && shape.stroke.width == 1.5 && shape.stroke.cap == patchy::VectorStrokeCap::Square);
    CHECK(shape.stroke.join == patchy::VectorStrokeJoin::Miter && shape.stroke.miter_limit == 1.0);
    CHECK(shape.stroke.dashes == (std::vector<double>{3.0, 1.0}));
    CHECK(std::abs(shape.stroke.opacity - 0.5) < 1e-6 && shape.stroke.content.color == (RgbColor{255, 255, 0}));
  }

  // What a shape cannot hold keeps GIMP's pixels, with one notice naming the Paths panel.
  for (const char* name : {"Lost path", "Painted on", "Pattern fill"}) {
    const auto* layer = find_named(document.layers(), name);
    CHECK(layer != nullptr && !patchy::layer_is_vector_shape(*layer));
    if (layer != nullptr) {
      CHECK(rgba_at(*layer, 3, 3) == (std::array<std::uint8_t, 4>{0, 255, 0, 255}));
    }
  }
  CHECK(std::count_if(notices.begin(), notices.end(), [](const std::string& notice) {
          return notice.find("Paths panel") != std::string::npos;
        }) == 1);
  CHECK(document.paths().size() == 2);
}

// GitHub #788: GIMP keeps no shape settings with a vector layer, so a path that is exactly one
// of Patchy's live shapes opens as that shape: a solid butt-capped line as a filled Line, an
// axis-aligned rectangle (from any corner unless dashed), a regular polygon. A dashed or
// round-capped line and a near-miss quadrilateral stay plain paths.
void xcf_vector_layers_open_as_live_shapes() {
  builder::Image image;
  image.version = 24;
  image.width = 40;
  image.height = 30;
  image.path_structures.push_back(path_structure("Segment", 11, {{{4, 5}, {30, 20}}}, false));
  image.path_structures.push_back(path_structure("Box", 12, {{{30, 2}, {38, 2}, {38, 10}, {30, 10}}}));
  image.path_structures.push_back(path_structure("Box from a corner", 13, {{{38, 10}, {38, 2}, {30, 2}, {30, 10}}}));
  image.path_structures.push_back(path_structure("Near box", 14, {{{30, 2}, {38, 2}, {38, 10.5}, {30, 10}}}));
  image.path_structures.push_back(
      path_structure("Triangle", 15, {{{28, 15}, {16, 15 + 6.928203230275509}, {16, 15 - 6.928203230275509}}}));
  const auto vector_layer = [](const std::string& name, const VectorSpec& spec) {
    auto layer = pixel_layer(name, builder::solid(40, 30, {0, 255, 0, 255}));
    layer.properties.push_back(vector_layer_property(spec));
    return layer;
  };
  const VectorSpec line{.tattoo = 11, .filled = false, .stroke = {1.0F, 0.0F, 0.0F, 1.0F}, .width = 3.0F, .cap = 0};
  image.layers.push_back(vector_layer("Solid line", line));
  auto dashed = line;
  dashed.dashes = {2.0F, 1.0F};
  image.layers.push_back(vector_layer("Dashed line", dashed));
  auto rounded = line;
  rounded.cap = 1;
  image.layers.push_back(vector_layer("Round line", rounded));
  auto translucent = line;
  translucent.stroke[3] = 0.5F;
  image.layers.push_back(vector_layer("Translucent line", translucent));
  image.layers.push_back(vector_layer("Dashed box", VectorSpec{.tattoo = 12, .dashes = {1.0F, 2.0F}}));
  image.layers.push_back(vector_layer("Box from a corner", VectorSpec{.tattoo = 13}));
  image.layers.push_back(vector_layer("Dashed box from a corner", VectorSpec{.tattoo = 13, .dashes = {1.0F, 2.0F}}));
  image.layers.push_back(vector_layer("Near box", VectorSpec{.tattoo = 14}));
  image.layers.push_back(vector_layer("Triangle", VectorSpec{.tattoo = 15}));
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  CHECK(notices.empty());
  const auto shape_of = [&](const char* name) -> const patchy::VectorShapeContent* {
    const auto* layer = find_named(document.layers(), name);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer != nullptr ? layer->vector_shape() : nullptr;
  };
  const auto kind_of = [&](const char* name) {
    const auto* shape = shape_of(name);
    return shape == nullptr || shape->origination.empty() ? patchy::LiveShapeKind::None : shape->origination.front().kind;
  };

  if (const auto* solid = shape_of("Solid line")) {
    CHECK(solid->origination.size() == 1);
    if (!solid->origination.empty()) {
      const auto& params = solid->origination.front();
      CHECK(params.kind == patchy::LiveShapeKind::Line && params.line_weight == 3.0);
      CHECK(params.line_start_x == 4.0 && params.line_start_y == 5.0 && params.line_end_x == 30.0 &&
            params.line_end_y == 20.0);
      CHECK(!params.arrow_start && !params.arrow_end);
      CHECK(patchy::resolve_live_shape_group(solid->path, solid->origination, params.index).has_value());
    }
    // The weight-3 outline filled with the stroke's red; no stroke of its own.
    CHECK(solid->path.subpaths.size() == 1 && solid->path.subpaths.front().closed &&
          solid->path.subpaths.front().anchors.size() == 4);
    CHECK(solid->fill.kind == patchy::VectorFillKind::Solid && solid->fill.color == (RgbColor{255, 0, 0}));
    CHECK(!solid->stroke.enabled);
  }
  for (const char* name : {"Dashed line", "Round line", "Translucent line"}) {
    const auto* shape = shape_of(name);
    CHECK(shape != nullptr && shape->origination.empty() && shape->stroke.enabled);
    CHECK(shape != nullptr && !shape->path.subpaths.empty() && !shape->path.subpaths.front().closed);
  }

  CHECK(kind_of("Dashed box") == patchy::LiveShapeKind::Rectangle);
  CHECK(kind_of("Box from a corner") == patchy::LiveShapeKind::Rectangle);
  if (const auto* box = shape_of("Box from a corner")) {
    // Regenerated in Patchy's own order, from the top-left corner.
    CHECK(!box->path.subpaths.empty() && box->path.subpaths.front().anchors.front().anchor_x == 30.0 &&
          box->path.subpaths.front().anchors.front().anchor_y == 2.0);
    CHECK(!box->origination.empty() && box->origination.front().left == 30.0 && box->origination.front().right == 38.0 &&
          box->origination.front().top == 2.0 && box->origination.front().bottom == 10.0);
    CHECK(box->stroke.enabled && box->fill.kind == patchy::VectorFillKind::Solid);
  }
  // Restarting a dashed outline would move its dashes: it stays a path.
  CHECK(kind_of("Dashed box from a corner") == patchy::LiveShapeKind::None);
  CHECK(kind_of("Near box") == patchy::LiveShapeKind::None);
  CHECK(kind_of("Triangle") == patchy::LiveShapeKind::Polygon);
  if (const auto* triangle = shape_of("Triangle"); triangle != nullptr && !triangle->origination.empty()) {
    CHECK(triangle->origination.front().polygon_sides == 3 && triangle->origination.front().polygon_star_inset == 0);
  }
}

// GitHub #788: philipzae's GIMP 3.3 shape tool file. Its solid line, rectangle, ellipse,
// polygons and stars open as Patchy's live shapes; the dashed line and the spirals stay paths,
// and the render still matches GIMP's.
void xcf_gimp_shape_layers_open_as_live_shapes() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-788";
  patchy::test::skip_unless_exists(dir / "shapes.xcf");
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read_file(dir / "shapes.xcf", &notices);
  CHECK(notices.empty());
  const auto shape_named = [&](const std::string& prefix) -> const patchy::VectorShapeContent* {
    for (const auto& layer : document.layers()) {
      if (layer.name().rfind(prefix, 0) == 0) {
        return layer.vector_shape();
      }
    }
    return nullptr;
  };
  struct Expected {
    const char* prefix;
    patchy::LiveShapeKind kind;
    std::int32_t sides;
    bool star;
  };
  using Kind = patchy::LiveShapeKind;
  const std::vector<Expected> expected{
      {"Line: Red 10px", Kind::Line, 0, false},       {"Line: #0b2442", Kind::None, 0, false},
      {"Rectangle:", Kind::Rectangle, 0, false},      {"Ellipse:", Kind::Ellipse, 0, false},
      {"Polygon: 3", Kind::Polygon, 3, false},        {"Polygon: 5", Kind::Polygon, 5, false},
      {"Star: 5", Kind::Polygon, 5, true},            {"Star: 7", Kind::Polygon, 7, true},
      {"Spiral: 3", Kind::None, 0, false},            {"Spiral: 5", Kind::None, 0, false},
  };
  for (const auto& want : expected) {
    const auto* shape = shape_named(want.prefix);
    CHECK(shape != nullptr);
    if (shape == nullptr) {
      continue;
    }
    const auto kind = shape->origination.empty() ? Kind::None : shape->origination.front().kind;
    if (kind != want.kind) {
      std::cout << "  " << want.prefix << ": kind " << static_cast<int>(kind) << "\n";
    }
    CHECK(kind == want.kind);
    if (want.kind == Kind::Polygon && !shape->origination.empty()) {
      CHECK(shape->origination.front().polygon_sides == want.sides);
      CHECK((shape->origination.front().polygon_star_inset > 0) == want.star);
    }
    if (want.kind != Kind::None && !shape->origination.empty()) {
      CHECK(patchy::resolve_live_shape_group(shape->path, shape->origination, shape->origination.front().index)
                .has_value());
    }
  }
  if (const auto* line = shape_named("Line: Red 10px"); line != nullptr && !line->origination.empty()) {
    CHECK(line->origination.front().line_weight == 10.0 && !line->stroke.enabled);
    CHECK(line->fill.kind == patchy::VectorFillKind::Solid && line->fill.color == (RgbColor{255, 0, 0}));
  }
  const auto composite = composite_rgba8(document);
  write_png_artifact("xcf-renders", "issue-788-shapes", composite);
  const auto difference = compare_with_png(composite, dir / "shapes.png");
  CHECK(difference.has_value());
  if (difference.has_value()) {
    std::cout << "  shapes: mean " << std::setprecision(3) << difference->mean << ", worst " << difference->worst << "\n";
    CHECK(difference->mean <= 0.6);  // measured 0.366
  }
}

// The committed GIMP 3.2 file (scripts/dev/xcf/make_vector_layer_fixture.py) and philipzae's
// #548 file (local-test-fixtures/xcf-issue-548) against GIMP's merge of their visible layers.
void xcf_vector_layers_match_gimp_renders() {
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read_file(
      patchy::test::committed_format_fixture_path("xcf", "vector-layers.xcf"), &notices);
  for (const char* name : {"Fill and stroke", "Fill only", "Stroke only", "Miter stroke", "Dashed stroke"}) {
    const auto* layer = find_named(document.layers(), name);
    CHECK(layer != nullptr && patchy::layer_is_vector_shape(*layer));
  }
  // Painted on after GIMP drew it: GIMP's pixels, the notice, and its path in the Paths panel.
  const auto* painted = find_named(document.layers(), "Painted on");
  CHECK(painted != nullptr && !patchy::layer_is_vector_shape(*painted));
  CHECK(notices.size() == 1 && notices.front().find("Paths panel") != std::string::npos);
  CHECK(document.paths().size() == 6);
  // GIMP's Background has no alpha and no lock: an ordinary layer (#547).
  CHECK(document.layers().front().name() == "Background" &&
        document.layers().front().lock_flags() == patchy::kLayerLockNone);
  const auto composite = composite_rgba8(document);
  write_png_artifact("xcf-renders", "vector-layers", composite);
  const auto difference =
      compare_with_png(composite, patchy::test::committed_format_fixture_path("xcf", "vector-layers.png"));
  CHECK(difference.has_value());
  if (difference.has_value()) {
    std::cout << "  vector-layers: mean " << std::setprecision(3) << difference->mean << ", worst " << difference->worst << "\n";
    CHECK(difference->mean <= 1.7);  // measured 1.37: antialiased edges
  }
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-548";
  patchy::test::skip_unless_exists(dir / "README.txt");
  const auto paths = patchy::xcf::DocumentIo::read_file(dir / "paths.xcf");
  std::size_t shapes = 0;
  for (const auto& layer : paths.layers()) {
    shapes += patchy::layer_is_vector_shape(layer) ? 1U : 0U;
  }
  CHECK(shapes == 3);
  CHECK(paths.paths().size() == 3);
  const auto reporter_composite = composite_rgba8(paths);
  write_png_artifact("xcf-renders", "issue-548-paths", reporter_composite);
  const auto reporter = compare_with_png(reporter_composite, dir / "paths.png");
  CHECK(reporter.has_value());
  if (reporter.has_value()) {
    std::cout << "  paths: mean " << std::setprecision(3) << reporter->mean << ", worst " << reporter->worst << "\n";
    CHECK(reporter->mean <= 2.8);  // measured 2.21: also an aliased stroke Patchy draws smooth
  }
}

// GitHub #548 follow-up: philipzae's file of GIMP 3.2's line dash presets opens
// as shape layers with GIMP's arrays; Line and Dense dots show as Shape
// Appearance presets, the rest as Custom.
void xcf_gimp_dash_presets_map_to_shape_appearance_presets() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-548";
  patchy::test::skip_unless_exists(dir / "line-dash-presets.xcf");
  const auto document = patchy::xcf::DocumentIo::read_file(dir / "line-dash-presets.xcf");
  using patchy::StrokeDashPreset;
  const std::vector<std::pair<const char*, std::optional<StrokeDashPreset>>> expected{
      {"Line", StrokeDashPreset::Solid},
      {"Long dashes", std::nullopt},
      {"Medium dashes (round)", std::nullopt},
      {"Short dashes", std::nullopt},
      {"Sparse dots (round)", std::nullopt},
      {"Normal dots (square)", std::nullopt},
      {"Dense dots", StrokeDashPreset::Dotted},
      {"Stipples", std::nullopt},
      {"Dash, dot (square)", std::nullopt},
      {"Dash, dot, dot", std::nullopt},
  };
  for (const auto& [name, preset] : expected) {
    const auto* layer = find_named(document.layers(), name);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    const auto& stroke = layer->vector_shape()->stroke;
    CHECK(patchy::stroke_dash_preset_for(stroke.dashes, stroke.cap) == preset);
  }
}

// GIMP 3.2's renders of its legacy grain modes over 8-bit samples (modes-legacy.xcf in
// local-test-fixtures/xcf matched these kernels on every opaque pixel).
void blend_math_gimp_grain_modes_match_gimp_renders() {
  struct Sample {
    std::uint8_t s;
    std::uint8_t d;
    std::uint8_t extract;
    std::uint8_t merge;
  };
  constexpr std::array kSamples{
      Sample{0, 0, 128, 0},      Sample{255, 255, 128, 255}, Sample{200, 100, 28, 172},
      Sample{100, 200, 228, 172}, Sample{0, 255, 255, 127},   Sample{255, 0, 0, 127},
      Sample{128, 128, 128, 128}, Sample{10, 240, 255, 122},
  };
  for (const auto& sample : kSamples) {
    CHECK(patchy::blend_rgb({sample.s, sample.s, sample.s}, {sample.d, sample.d, sample.d},
                            BlendMode::GrainExtract)[0] == sample.extract);
    CHECK(patchy::blend_rgb({sample.s, sample.s, sample.s}, {sample.d, sample.d, sample.d},
                            BlendMode::GrainMerge)[0] == sample.merge);
  }
  // The 16/32-bit kernels agree with the byte kernels within a level.
  for (int a = 0; a < 256; a += 3) {
    for (int b = 0; b < 256; b += 5) {
      const auto s = static_cast<std::uint8_t>(a);
      const auto d = static_cast<std::uint8_t>(b);
      for (const auto mode : {BlendMode::GrainExtract, BlendMode::GrainMerge}) {
        const auto byte = patchy::blend_rgb({s, s, s}, {d, d, d}, mode)[0];
        const auto deep = patchy::blend_rgb_deep({static_cast<float>(a), static_cast<float>(a), static_cast<float>(a)},
                                                 {static_cast<float>(b), static_cast<float>(b), static_cast<float>(b)},
                                                 mode, patchy::DeepDomain::Encoded)[0];
        CHECK(std::abs(deep - static_cast<float>(byte)) <= 1.0F);
      }
    }
  }
  CHECK(patchy::blend_mode_is_gimp_only(BlendMode::GrainMerge));
  CHECK(!patchy::blend_mode_is_gimp_only(BlendMode::Xor));
  CHECK(patchy::blend_mode_is_non_photoshop(BlendMode::GrainExtract));
  CHECK(patchy::blend_mode_is_non_photoshop(BlendMode::Reflect));
  CHECK(!patchy::blend_mode_is_non_photoshop(BlendMode::LinearLight));
  CHECK(!patchy::blend_mode_supported_at_depth(BlendMode::GrainExtract, patchy::BitDepth::Float32));
  CHECK(patchy::blend_mode_supported_at_depth(BlendMode::GrainMerge, patchy::BitDepth::UInt16));
}

// GIMP's color-model and linear-light modes (core/gimp_blend_modes.hpp): sample points of
// the formulas that matched GIMP 3.2's renders of modes.xcf and modes-legacy.xcf within a
// level on every opaque pixel.
void blend_math_gimp_color_modes_match_gimp_renders() {
  struct Sample {
    BlendMode mode;
    std::array<std::uint8_t, 3> s;
    std::array<std::uint8_t, 3> d;
    std::array<std::uint8_t, 3> expected;
  };
  const std::vector<Sample> samples{
      {BlendMode::HsvHue, {200, 40, 90}, {30, 160, 220}, {220, 30, 89}},
      {BlendMode::HsvHue, {12, 250, 128}, {240, 200, 10}, {10, 240, 122}},
      {BlendMode::HsvHue, {128, 128, 128}, {90, 60, 200}, {90, 60, 200}},
      {BlendMode::HsvSaturation, {200, 40, 90}, {30, 160, 220}, {44, 164, 220}},
      {BlendMode::HsvSaturation, {12, 250, 128}, {240, 200, 10}, {240, 200, 12}},
      {BlendMode::HsvSaturation, {128, 128, 128}, {90, 60, 200}, {200, 200, 200}},
      {BlendMode::HslColor, {200, 40, 90}, {30, 160, 220}, {208, 42, 94}},
      {BlendMode::HslColor, {12, 250, 128}, {240, 200, 10}, {5, 245, 122}},
      {BlendMode::HslColor, {128, 128, 128}, {90, 60, 200}, {130, 130, 130}},
      {BlendMode::HsvValue, {200, 40, 90}, {30, 160, 220}, {27, 145, 200}},
      {BlendMode::HsvValue, {12, 250, 128}, {240, 200, 10}, {250, 208, 10}},
      {BlendMode::HsvValue, {128, 128, 128}, {90, 60, 200}, {58, 38, 128}},
      {BlendMode::LchHue, {200, 40, 90}, {30, 160, 220}, {221, 115, 135}},
      {BlendMode::LchHue, {12, 250, 128}, {240, 200, 10}, {0, 236, 117}},
      {BlendMode::LchHue, {128, 128, 128}, {90, 60, 200}, {90, 60, 200}},
      {BlendMode::LchChroma, {200, 40, 90}, {30, 160, 220}, {0, 165, 253}},
      {BlendMode::LchChroma, {12, 250, 128}, {240, 200, 10}, {240, 200, 0}},
      {BlendMode::LchChroma, {128, 128, 128}, {90, 60, 200}, {85, 85, 85}},
      {BlendMode::LchColor, {200, 40, 90}, {30, 160, 220}, {249, 91, 129}},
      {BlendMode::LchColor, {12, 250, 128}, {240, 200, 10}, {0, 236, 116}},
      {BlendMode::LchColor, {128, 128, 128}, {90, 60, 200}, {85, 85, 85}},
      {BlendMode::LchLightness, {200, 40, 90}, {30, 160, 220}, {0, 119, 176}},
      {BlendMode::LchLightness, {12, 250, 128}, {240, 200, 10}, {254, 213, 37}},
      {BlendMode::LchLightness, {128, 128, 128}, {90, 60, 200}, {141, 103, 251}},
      {BlendMode::Luminance, {200, 40, 90}, {30, 160, 220}, {19, 117, 162}},
      {BlendMode::Luminance, {12, 250, 128}, {240, 200, 10}, {255, 213, 11}},
      {BlendMode::Luminance, {128, 128, 128}, {90, 60, 200}, {136, 92, 255}},
      {BlendMode::LumaDarkenOnly, {200, 40, 90}, {30, 160, 220}, {200, 40, 90}},
      {BlendMode::LumaDarkenOnly, {12, 250, 128}, {240, 200, 10}, {240, 200, 10}},
      {BlendMode::LumaDarkenOnly, {128, 128, 128}, {90, 60, 200}, {90, 60, 200}},
      {BlendMode::LumaLightenOnly, {200, 40, 90}, {30, 160, 220}, {30, 160, 220}},
      {BlendMode::LumaLightenOnly, {12, 250, 128}, {240, 200, 10}, {12, 250, 128}},
      {BlendMode::LumaLightenOnly, {128, 128, 128}, {90, 60, 200}, {128, 128, 128}},
      {BlendMode::LinearMultiply, {200, 40, 90}, {30, 160, 220}, {21, 21, 76}},
      {BlendMode::LinearMultiply, {12, 250, 128}, {240, 200, 10}, {11, 196, 2}},
      {BlendMode::LinearMultiply, {128, 128, 128}, {90, 60, 200}, {41, 25, 99}},
      {BlendMode::LinearAddition, {200, 40, 90}, {30, 160, 220}, {202, 164, 233}},
      {BlendMode::LinearAddition, {12, 250, 128}, {240, 200, 10}, {240, 255, 129}},
      {BlendMode::LinearAddition, {128, 128, 128}, {90, 60, 200}, {153, 140, 230}},
      {BlendMode::LinearSubtract, {200, 40, 90}, {30, 160, 220}, {0, 156, 205}},
      {BlendMode::LinearSubtract, {12, 250, 128}, {240, 200, 10}, {240, 0, 0}},
      {BlendMode::LinearSubtract, {128, 128, 128}, {90, 60, 200}, {0, 0, 162}},
      {BlendMode::LinearDivide, {200, 40, 90}, {30, 160, 220}, {41, 255, 255}},
      {BlendMode::LinearDivide, {12, 250, 128}, {240, 200, 10}, {255, 204, 31}},
      {BlendMode::LinearDivide, {128, 128, 128}, {90, 60, 200}, {183, 126, 255}},
  };
  for (const auto& sample : samples) {
    const auto out = patchy::blend_rgb(sample.s, sample.d, sample.mode);
    for (int c = 0; c < 3; ++c) {
      const int delta = std::abs(static_cast<int>(out[static_cast<std::size_t>(c)]) -
                                 static_cast<int>(sample.expected[static_cast<std::size_t>(c)]));
      if (delta > 1) {
        std::cout << "  mode " << static_cast<int>(sample.mode) << " channel " << c << ": " << int(out[c]) << " vs "
                  << int(sample.expected[c]) << "\n";
      }
      CHECK(delta <= 1);
    }
    // The deep kernel agrees within a level.
    const auto deep = patchy::blend_rgb_deep(
        {static_cast<float>(sample.s[0]), static_cast<float>(sample.s[1]), static_cast<float>(sample.s[2])},
        {static_cast<float>(sample.d[0]), static_cast<float>(sample.d[1]), static_cast<float>(sample.d[2])},
        sample.mode, patchy::DeepDomain::Encoded);
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(deep[static_cast<std::size_t>(c)] - static_cast<float>(out[static_cast<std::size_t>(c)])) <= 1.0F);
    }
    CHECK(patchy::blend_mode_is_gimp_only(sample.mode) && patchy::blend_mode_is_non_photoshop(sample.mode));
    CHECK(!patchy::blend_mode_supported_at_depth(sample.mode, patchy::BitDepth::Float32));
  }
}

void psd_saves_gimp_blend_modes_as_normal() {
  Document document(4, 2, patchy::PixelFormat::rgba8());
  const std::array modes{BlendMode::GrainExtract, BlendMode::GrainMerge, BlendMode::Multiply};
  for (const auto mode : modes) {
    auto& layer = document.add_pixel_layer("layer", patchy::test::solid_rgba(4, 2, 100, 150, 200, 255));
    layer.set_blend_mode(mode);
  }
  CHECK(patchy::layers_use_gimp_blend_modes(document.layers()));
  const auto unsupported = patchy::find_unsupported_blend_modes(document, patchy::LayeredSaveFormat::Photoshop);
  CHECK((unsupported.modes == std::vector<BlendMode>{BlendMode::GrainExtract, BlendMode::GrainMerge}));
  CHECK(!patchy::layered_format_stores_blend_mode(patchy::LayeredSaveFormat::Aseprite, BlendMode::GrainMerge, false,
                                                  patchy::BitDepth::UInt8));
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(bytes);
  CHECK(reread.layers().size() == modes.size());
  CHECK(reread.layers()[0].blend_mode() == BlendMode::Normal);
  CHECK(reread.layers()[1].blend_mode() == BlendMode::Normal);
  CHECK(reread.layers()[2].blend_mode() == BlendMode::Multiply);
}

void xcf_reads_layers_groups_masks_and_properties() {
  std::vector<std::string> notices;
  const auto document =
      patchy::xcf::DocumentIo::read(builder::write(structure_image(11, builder::Compression::Rle)), &notices);
  check_structure_document(document);
  CHECK(notices.empty());
}

// Raw, RLE and zlib tiles, and 32-bit pointers (versions up to 10) against 64-bit ones.
void xcf_reads_every_tile_compression_and_pointer_size() {
  for (const int version : {3, 7, 10, 11, 14}) {
    for (const auto compression :
         {builder::Compression::None, builder::Compression::Rle, builder::Compression::Zlib}) {
      if (version < 8 && compression == builder::Compression::Zlib) {
        continue;
      }
      check_structure_document(patchy::xcf::DocumentIo::read(builder::write(structure_image(version, compression))));
    }
  }
  // Version 0 ("gimp xcf file"): no precision field.
  auto image = structure_image(0, builder::Compression::Rle);
  check_structure_document(patchy::xcf::DocumentIo::read(builder::write(image)));
}

// Big-endian samples of one layer at a precision, for xcf_reads_every_precision.
[[nodiscard]] builder::Drawable precision_drawable(std::uint32_t component_bytes,
                                                   const std::function<void(builder::Bytes&, double)>& put,
                                                   const std::array<double, 4>& rgba) {
  builder::Drawable d;
  d.width = 3;
  d.height = 2;
  d.bpp = component_bytes * 4;
  builder::Bytes bytes;
  for (int i = 0; i < 6; ++i) {
    for (const auto value : rgba) {
      put(bytes, value);
    }
  }
  d.pixels = bytes.data;
  return d;
}

void xcf_reads_every_precision() {
  patchy::set_deep_editing_override(true);
  struct Case {
    std::uint32_t precision;
    std::uint32_t bytes;
    patchy::BitDepth depth;
    bool linear;
  };
  const auto put_u8 = [](builder::Bytes& b, double v) { b.u8(static_cast<std::uint8_t>(std::lround(v * 255.0))); };
  const auto put_u16 = [](builder::Bytes& b, double v) {
    const auto value = static_cast<std::uint16_t>(std::lround(v * 65535.0));
    b.u8(static_cast<std::uint8_t>(value >> 8U));
    b.u8(static_cast<std::uint8_t>(value));
  };
  const auto put_u32 = [](builder::Bytes& b, double v) {
    b.u32(static_cast<std::uint32_t>(std::llround(v * 4294967295.0)));
  };
  const auto put_half = [](builder::Bytes& b, double v) {
    // Exact halves for the test values (0, 0.25, 0.5, 1).
    std::uint16_t half = 0;
    if (v == 1.0) half = 0x3C00;
    else if (v == 0.5) half = 0x3800;
    else if (v == 0.25) half = 0x3400;
    b.u8(static_cast<std::uint8_t>(half >> 8U));
    b.u8(static_cast<std::uint8_t>(half));
  };
  const auto put_float = [](builder::Bytes& b, double v) { b.f32(static_cast<float>(v)); };
  const auto put_double = [](builder::Bytes& b, double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    b.u64(bits);
  };
  const std::array<double, 4> rgba{0.25, 0.5, 1.0, 0.5};
  const std::vector<std::tuple<Case, std::function<void(builder::Bytes&, double)>>> cases{
      {{150, 1, patchy::BitDepth::UInt8, false}, put_u8},     {{175, 1, patchy::BitDepth::UInt8, false}, put_u8},
      {{100, 1, patchy::BitDepth::UInt16, true}, put_u8},     {{250, 2, patchy::BitDepth::UInt16, false}, put_u16},
      {{200, 2, patchy::BitDepth::UInt16, true}, put_u16},    {{350, 4, patchy::BitDepth::UInt16, false}, put_u32},
      {{300, 4, patchy::BitDepth::UInt16, true}, put_u32},    {{550, 2, patchy::BitDepth::Float32, false}, put_half},
      {{500, 2, patchy::BitDepth::Float32, true}, put_half},  {{650, 4, patchy::BitDepth::Float32, false}, put_float},
      {{600, 4, patchy::BitDepth::Float32, true}, put_float}, {{700, 8, patchy::BitDepth::Float32, true}, put_double},
  };
  for (const auto& [spec, put] : cases) {
    builder::Image image;
    image.version = 12;
    image.width = 3;
    image.height = 2;
    image.precision = spec.precision;
    builder::Layer layer;
    layer.name = "Samples";
    layer.drawable = precision_drawable(spec.bytes, put, rgba);
    image.layers.push_back(layer);
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    // The web build opens 32-bit files at 16 bits (depth_supported_on_platform).
    const auto opened =
        patchy::depth_supported_on_platform(spec.depth) ? spec.depth : patchy::BitDepth::UInt16;
    CHECK(document.color_state().bit_depth == opened);
    const auto& layer_pixels = std::as_const(document.layers()[0]).pixels();
    CHECK(layer_pixels.format().bit_depth == opened);
    const auto loaded = patchy::load_pixel(layer_pixels.format(), layer_pixels.pixel(1, 1));
    // Expected on the deep scale: encoded for 8/16 bits, linear for 32.
    for (int c = 0; c < 3; ++c) {
      double expected = rgba[static_cast<std::size_t>(c)];
      if (opened == patchy::BitDepth::Float32) {
        expected = spec.linear ? expected : patchy::srgb_decode(expected);
      } else {
        expected = spec.linear ? patchy::srgb_encode(expected) : expected;
      }
      const double tolerance = spec.precision == 100 ? 2.0 : 0.6;  // 8-bit linear is coarse
      CHECK(std::abs(loaded[static_cast<std::size_t>(c)] - expected * 255.0) <= tolerance);
    }
    CHECK(std::abs(loaded[3] - 127.5F) <= 0.6F);
  }
  if (patchy::depth_supported_on_platform(patchy::BitDepth::Float32)) {
    builder::Image hdr;
    hdr.version = 12;
    hdr.width = 3;
    hdr.height = 2;
    hdr.precision = 650;
    builder::Layer hdr_layer;
    hdr_layer.drawable = precision_drawable(4, put_float, {-0.25, 0.5, 2.0, 1.0});
    hdr.layers.push_back(hdr_layer);
    const auto opened = patchy::xcf::DocumentIo::read(builder::write(hdr));
    const auto& pixels = opened.layers().at(0).pixels();
    const auto sample = patchy::load_pixel(pixels.format(), pixels.pixel(1, 1));
    CHECK(std::abs(sample[0] / 255.0F + 0.25F / 12.92F) < 1.0e-6F);
    CHECK(std::abs(sample[2] / 255.0F - 4.9538469F) < 1.0e-5F);
  }
  // With deep editing off, every precision opens at 8 bits and says so.
  patchy::set_deep_editing_override(false);
  builder::Image image;
  image.version = 12;
  image.width = 3;
  image.height = 2;
  image.precision = 250;
  builder::Layer layer;
  layer.drawable = precision_drawable(2, put_u16, rgba);
  image.layers.push_back(layer);
  std::vector<std::string> notices;
  const auto narrowed = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  CHECK(narrowed.color_state().bit_depth == patchy::BitDepth::UInt8);
  CHECK(notices.size() == 1 && notices[0].find("8 bits") != std::string::npos);
  patchy::set_deep_editing_override(std::nullopt);
}

void xcf_historical_deep_tiles_keep_color_and_mask_samples() {
  patchy::set_deep_editing_override(true);
  for (const auto& [version, compression] :
       {std::pair{7, builder::Compression::None}, std::pair{9, builder::Compression::Rle},
        std::pair{10, builder::Compression::Zlib}, std::pair{11, builder::Compression::Rle}}) {
    builder::Image image;
    image.version = version;
    image.width = image.height = 1;
    image.precision = 250;  // nonlinear UInt16
    image.compression = compression;
    builder::Layer layer;
    // Asymmetric little-endian samples from a GIMP 2.9.x x86 producer.
    layer.drawable = builder::solid(1, 1, {0x34, 0x12, 0x56, 0x34, 0x9a, 0x78, 0x00, 0x40});
    layer.mask = builder::Channel{"Mask", {}, builder::solid(1, 1, {0x23, 0x81})};
    image.layers.push_back(layer);
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    CHECK(document.color_state().bit_depth == patchy::BitDepth::UInt16);
    const auto& pixels = document.layers().front().pixels();
    const auto rgba = patchy::load_pixel(pixels.format(), pixels.pixel(0, 0));
    const std::array expected{0x1234, 0x3456, 0x789a, 0x4000};
    for (std::size_t c = 0; c < rgba.size(); ++c) {
      CHECK(std::lround(rgba[c] * 257.0F) == expected[c]);
    }
    const auto& mask = document.layers().front().mask();
    CHECK(mask.has_value());
    CHECK(std::lround(patchy::coverage_at(mask->pixels, 0, 0) * 65535.0F) == 0x8123);
  }
  patchy::set_deep_editing_override(std::nullopt);
}

void xcf_float_blends_keep_precision_when_the_mode_allows_it() {
  patchy::set_deep_editing_override(true);
  builder::Image image;
  image.version = 9;
  image.width = image.height = 1;
  image.precision = 600;  // linear float, little-endian GIMP 2.9.x samples
  builder::Layer overlay;
  overlay.name = "Overlay";
  overlay.properties = {builder::prop_u32(builder::kMode, 23)};
  overlay.drawable = builder::solid(1, 1, {0, 0, 0, 0x40, 0, 0, 0x80, 0x3e, 0, 0, 0, 0x3f, 0, 0, 0x80, 0x3f});
  auto multiply = overlay;
  multiply.name = "Multiply";
  multiply.properties = {builder::prop_u32(builder::kMode, 30)};
  image.layers = {multiply, overlay};  // GIMP blends the bottom Overlay as Normal.
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  if (patchy::depth_supported_on_platform(patchy::BitDepth::Float32)) {
    // Two opaque linear float layers (2, 1/4, 1/2). Multiplication retains the HDR result.
    const auto check_product = [](const Document& result) {
      CHECK(result.color_state().bit_depth == patchy::BitDepth::Float32);
      CHECK(result.layers().size() == 2);
      CHECK(result.layers()[0].blend_mode() == BlendMode::Normal);
      CHECK(result.layers()[1].blend_mode() == BlendMode::Multiply);
      const auto flattened = patchy::Compositor().flatten_rgba_deep(result);
      const auto pixel = patchy::load_pixel(flattened.format(), flattened.pixel(0, 0));
      const std::array expected{4.0F, 0.0625F, 0.25F, 1.0F};
      for (std::size_t c = 0; c < pixel.size(); ++c) {
        CHECK(std::abs(pixel[c] / 255.0F - expected[c]) < 1e-5F);
      }
    };
    check_product(document);
    check_product(patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document)));
  }

  // An upper Overlay needs its editable 16-bit mode, including when its backdrop is hidden.
  multiply.properties.push_back(builder::prop_u32(builder::kVisible, 0));
  image.layers = {overlay, multiply};
  const auto narrowed = patchy::xcf::DocumentIo::read(builder::write(image));
  CHECK(narrowed.color_state().bit_depth == patchy::BitDepth::UInt16);
  CHECK(narrowed.layers()[1].blend_mode() == BlendMode::Overlay);

  builder::Layer group;
  group.drawable = overlay.drawable;
  group.properties = {builder::prop_empty(builder::kGroupItem)};
  overlay.properties.push_back(builder::prop_item_path({0, 0}));
  image.layers = {group, overlay, multiply};
  const auto isolated = patchy::xcf::DocumentIo::read(builder::write(image));
  if (patchy::depth_supported_on_platform(patchy::BitDepth::Float32)) {
    CHECK(isolated.color_state().bit_depth == patchy::BitDepth::Float32);
    CHECK(isolated.layers()[1].children()[0].blend_mode() == BlendMode::Normal);
  }
  image.layers[0].properties.push_back(builder::prop_u32(builder::kMode, 61));
  const auto pass_through = patchy::xcf::DocumentIo::read(builder::write(image));
  CHECK(pass_through.color_state().bit_depth == patchy::BitDepth::UInt16);
  CHECK(pass_through.layers()[1].children()[0].blend_mode() == BlendMode::Overlay);
  patchy::set_deep_editing_override(std::nullopt);
}

void xcf_link_layers_use_cached_pixels_with_either_property_length() {
  builder::Image image;
  image.version = 25;
  builder::Bytes payload;
  payload.u32(1);
  payload.string("missing/image.png");
  payload.u32(2);
  payload.u32(2);
  const auto size = static_cast<std::uint32_t>(payload.data.size());
  for (const auto length : {size, size - 4}) {
    auto link = pixel_layer("Placed", builder::solid(2, 2, {23, 45, 67, 200}), -1, 3);
    link.properties.push_back({48, payload.data, length});
    link.properties.push_back(builder::prop_u32(builder::kColorTag, 6));
    image.layers = {link, pixel_layer("Sibling", builder::solid(1, 1, {4, 8, 12, 255}))};
    std::vector<std::string> notices;
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
    CHECK(document.layers().size() == 2 && document.layers()[0].name() == "Sibling");
    const auto& cached = document.layers()[1];
    CHECK(cached.name() == "Placed" && cached.color_label() == patchy::kLayerColorRed);
    CHECK(cached.bounds() == (patchy::Rect{-1, 3, 2, 2}));
    CHECK(rgba_at(cached, 1, 1) == (std::array<std::uint8_t, 4>{23, 45, 67, 200}));
    CHECK(notices.size() == 1 && notices[0].find("link layers opened as pixel layers") != std::string::npos);
  }
}

void xcf_reads_gray_and_indexed_images() {
  {
    builder::Image image;
    image.base_type = 1;
    image.width = 4;
    image.height = 4;
    builder::Layer layer;
    layer.type = 3;
    layer.drawable = builder::solid(4, 4, {90, 200});
    image.layers.push_back(layer);
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    const auto px = rgba_at(document.layers()[0], 1, 1);
    CHECK(px[0] == 90 && px[1] == 90 && px[2] == 90 && px[3] == 200);
  }
  {
    builder::Image image;
    image.base_type = 2;
    image.width = 4;
    image.height = 4;
    builder::Bytes colormap;
    colormap.u32(3);
    for (const std::uint8_t v : std::array<std::uint8_t, 9>{10, 20, 30, 200, 100, 50, 0, 255, 0}) {
      colormap.u8(v);
    }
    // Old GIMP releases wrote n + 4 as the length: the reader measures the payload.
    image.properties.push_back(builder::Property{builder::kColormap, colormap.data, 3U + 4U});
    builder::Layer layer;
    layer.type = 5;
    layer.drawable = builder::solid(4, 4, {1, 200});
    layer.drawable.pixels[2] = 2;  // the second pixel: index 2, alpha 100 (under half: off)
    layer.drawable.pixels[3] = 100;
    image.layers.push_back(layer);
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    const auto first = rgba_at(document.layers()[0], 0, 0);
    CHECK(first[0] == 200 && first[1] == 100 && first[2] == 50 && first[3] == 255);
    const auto second = rgba_at(document.layers()[0], 1, 0);
    CHECK(second[3] == 0);
    // The colormap rides along in file order for the open path's Palette mode offer (#452).
    const auto& palette = document.indexed_palette();
    CHECK(palette.has_value() && palette->colors.size() == 3 && palette->source_bit_depth == 2);
    CHECK(palette.has_value() && palette->colors[0] == (RgbColor{10, 20, 30}) &&
          palette->colors[2] == (RgbColor{0, 255, 0}));
  }
}

// philipzae's indexed GIMP 3.2 samples from issue 452 (local-test-fixtures/xcf-indexed,
// README.txt there): the colormap attaches whole and in order, every pixel is one of its
// colors, and the composite matches GIMP's render.
void xcf_indexed_samples_attach_their_colormap() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-indexed";
  patchy::test::skip_unless_exists(dir / "README.txt");
  struct Sample {
    const char* name;
    std::size_t count;
    std::uint16_t bits;
    RgbColor first;
    RgbColor last;
    std::uint64_t checksum;  // sum of (7r + 13g + 17b) * (index + 1) over the colormap
  };
  for (const auto& sample : {Sample{"palette-8bit", 228, 8, {0, 0, 0}, {255, 255, 255}, 161554654},
                             Sample{"palette-4bit", 7, 4, {24, 20, 12}, {196, 68, 72}, 114824},
                             Sample{"palette-1bit", 2, 2, {0, 0, 0}, {255, 255, 255}, 18870}}) {
    const auto document = patchy::xcf::DocumentIo::read_file(dir / (std::string(sample.name) + ".xcf"));
    const auto& palette = document.indexed_palette();
    CHECK(palette.has_value());
    if (!palette.has_value()) {
      continue;
    }
    const auto& colors = palette->colors;
    CHECK(colors.size() == sample.count && palette->source_bit_depth == sample.bits);
    CHECK(!colors.empty() && colors.front() == sample.first && colors.back() == sample.last);
    std::uint64_t checksum = 0;
    for (std::size_t i = 0; i < colors.size(); ++i) {
      checksum += (7ULL * colors[i].red + 13ULL * colors[i].green + 17ULL * colors[i].blue) * (i + 1);
    }
    CHECK(checksum == sample.checksum);
    CHECK(!document.palette_editing().has_value());
    CHECK(document.color_state().bit_depth == patchy::BitDepth::UInt8);
    const auto composite = composite_rgba8(document);
    std::size_t off_palette = 0;
    for (std::int32_t y = 0; y < composite.height(); ++y) {
      for (std::int32_t x = 0; x < composite.width(); ++x) {
        const auto* px = composite.pixel(x, y);
        const RgbColor color{px[0], px[1], px[2]};
        if (std::find(colors.begin(), colors.end(), color) == colors.end()) {
          ++off_palette;
        }
      }
    }
    CHECK(off_palette == 0);
    const auto reference = dir / "gimp-renders" / (std::string(sample.name) + ".xcf.png");
    if (std::filesystem::exists(reference)) {
      const auto difference = compare_with_png(composite, reference);
      CHECK(difference.has_value() && difference->worst == 0);
    }
  }
}

// PROP_MODE to Patchy's mode on a pixel layer (docs/xcf.md, "Blend modes").
[[nodiscard]] const std::map<std::uint32_t, BlendMode>& gimp_mode_map() {
  static const std::map<std::uint32_t, BlendMode> map{
      {0, BlendMode::Normal},        {1, BlendMode::Dissolve},     {3, BlendMode::Multiply},
      {4, BlendMode::Screen},        {6, BlendMode::Difference},   {7, BlendMode::LinearDodge},
      {8, BlendMode::Subtract},      {9, BlendMode::Darken},       {10, BlendMode::Lighten},
      {11, BlendMode::HsvHue},       {12, BlendMode::HsvSaturation}, {13, BlendMode::HslColor},
      {14, BlendMode::HsvValue},   {15, BlendMode::Divide},      {16, BlendMode::ColorDodge},
      {17, BlendMode::ColorBurn},    {18, BlendMode::HardLight},   {19, BlendMode::SoftLight},
      {20, BlendMode::GrainExtract}, {21, BlendMode::GrainMerge},  {22, BlendMode::Normal},
      {23, BlendMode::Overlay},      {24, BlendMode::LchHue},      {25, BlendMode::LchChroma},
      {26, BlendMode::LchColor},     {27, BlendMode::LchLightness}, {28, BlendMode::Normal},
      {29, BlendMode::Normal},       {30, BlendMode::LinearMultiply}, {31, BlendMode::Screen},
      {32, BlendMode::Difference},   {33, BlendMode::LinearAddition}, {34, BlendMode::LinearSubtract},
      {35, BlendMode::Darken},       {36, BlendMode::Lighten},     {37, BlendMode::HsvHue},
      {38, BlendMode::HsvSaturation}, {39, BlendMode::HslColor},   {40, BlendMode::HsvValue},
      {41, BlendMode::LinearDivide},       {42, BlendMode::ColorDodge},  {43, BlendMode::ColorBurn},
      {44, BlendMode::HardLight},    {45, BlendMode::SoftLight},   {46, BlendMode::GrainExtract},
      {47, BlendMode::GrainMerge},   {48, BlendMode::VividLight},  {49, BlendMode::PinLight},
      {50, BlendMode::LinearLight},  {51, BlendMode::HardMix},     {52, BlendMode::Exclusion},
      {53, BlendMode::LinearBurn},   {54, BlendMode::LumaDarkenOnly}, {55, BlendMode::LumaLightenOnly},
      {56, BlendMode::Luminance},   {57, BlendMode::Normal},      {59, BlendMode::Normal},
      {60, BlendMode::Normal},       {61, BlendMode::Normal},      {999, BlendMode::Normal},
  };
  return map;
}

// Every PROP_MODE value maps (docs/xcf.md, "Blend modes"), with notices for the
// approximated and missing ones.
void xcf_maps_every_gimp_layer_mode() {
  const auto& expected = gimp_mode_map();
  builder::Image image;
  image.width = 2;
  image.height = 2;
  for (const auto& [mode, blend] : expected) {
    auto layer = pixel_layer("mode " + std::to_string(mode), builder::solid(2, 2, {10, 20, 30, 255}));
    layer.properties.push_back(builder::prop_u32(builder::kMode, mode));
    image.layers.push_back(layer);
  }
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  for (const auto& [mode, blend] : expected) {
    const auto* layer = find_named(document.layers(), "mode " + std::to_string(mode));
    CHECK(layer != nullptr);
    if (layer->blend_mode() != blend) {
      std::cout << "  mode " << mode << " opened as " << static_cast<int>(layer->blend_mode()) << "\n";
    }
    CHECK(layer->blend_mode() == blend);
  }
  const auto has = [&](std::string_view text) {
    return std::any_of(notices.begin(), notices.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
  };
  CHECK(has("does not have"));
  CHECK(!has("another color space"));
}

void xcf_text_parasites_parse_gimp_2_and_3_forms() {
  const auto gimp3 = patchy::xcf::detail::parse_text_parasite(R"((text "Hello \"GIMP\"\nsecond")
(font "GimpFont"
    (fonthash "f5f5")
    (fullname "Noto Sans Bold")
    (family "Sans-serif")
    (style "Bold")
    (psname "NotoSans-Bold")
    (index 0))
(font-size 24)
(font-size-unit pixels)
(antialias yes)
(justify center)
(letter-spacing 2.5)
(line-spacing -1)
(box-mode fixed)
(box-width 150)
(box-height 90.5)
(color
    (color "R'G'B'A float" 16 "\0\0\200\77\0\0\0\0\0\0\0\77\0\0\200\77" 0))
)");
  CHECK(gimp3.text == "Hello \"GIMP\"\nsecond");
  CHECK(gimp3.font == "Noto Sans Bold" && gimp3.font_family == "Sans-serif" && gimp3.font_style == "Bold");
  CHECK(gimp3.font_size == 24.0 && gimp3.font_size_unit == "pixels" && gimp3.antialias);
  CHECK(gimp3.justify == "center" && gimp3.letter_spacing == 2.5 && gimp3.line_spacing == -1.0);
  CHECK(gimp3.box_mode == "fixed" && gimp3.box_width == 150.0 && gimp3.box_height == 90.5);
  CHECK(gimp3.have_color && gimp3.color[0] == 1.0 && gimp3.color[1] == 0.0 && std::abs(gimp3.color[2] - 0.5) < 1e-6);
  const auto gimp2 = patchy::xcf::detail::parse_text_parasite(
      "(text \"Old\")\n(font \"Serif Bold Italic\")\n(font-size 18.000000)\n(font-size-unit points)\n"
      "(color (color-rgb 0.000000 0.501961 1.000000))\n(justify left)\n(box-mode dynamic)\n");
  CHECK(gimp2.text == "Old" && gimp2.font == "Serif Bold Italic" && gimp2.font_size_unit == "points");
  CHECK(gimp2.have_color && std::abs(gimp2.color[1] - 0.501961) < 1e-6);
  // Hostile input throws, never crashes.
  for (const std::string bad : {"(text \"unterminated", "((((((((((((((((((((((((((((((((((((((((x", "(text \\", ")"}) {
    try {
      (void)patchy::xcf::detail::parse_text_parasite(bad);
    } catch (const std::exception&) {
    }
  }
}

[[nodiscard]] std::string metadata_of(const patchy::Layer& layer, const char* key) {
  const auto found = layer.metadata().find(key);
  return found == layer.metadata().end() ? std::string() : found->second;
}

void xcf_text_layers_open_as_editable_text_over_gimps_raster() {
  builder::Image image;
  image.width = 60;
  image.height = 40;
  image.properties.push_back([] {
    builder::Bytes b;
    b.f32(144.0F);
    b.f32(144.0F);
    return builder::Property{builder::kResolution, b.data, std::nullopt};
  }());
  auto text = pixel_layer("Hello", builder::solid(30, 12, {255, 0, 0, 255}), 3, 4);
  text.properties.push_back(builder::prop_parasites({builder::text_parasite(
      "(text \"Hello\")\n(font \"Serif Bold\")\n(font-size 10)\n(font-size-unit points)\n"
      "(color (color-rgb 1 0 0))\n(justify right)\n(box-mode dynamic)\n")}));
  image.layers.push_back(text);
  auto rich = pixel_layer("Rich", builder::solid(30, 12, {0, 0, 0, 255}), 3, 20);
  rich.properties.push_back(builder::prop_parasites({builder::text_parasite(
      "(markup \"<markup>A <b>bold</b> <span foreground=\\\"#00ff00\\\">green</span></markup>\")\n"
      "(font \"Sans-serif\")\n(font-size 16)\n(font-size-unit pixels)\n(color (color-rgb 0 0 0))\n")}));
  image.layers.push_back(rich);
  auto painted = pixel_layer("Painted", builder::solid(10, 10, {1, 1, 1, 255}), 40, 20);
  painted.properties.push_back(builder::prop_parasites({builder::text_parasite("(text \"Painted\")\n(font-size 10)\n")}));
  painted.properties.push_back(builder::prop_u32(builder::kTextLayerFlags, 3));
  image.layers.push_back(painted);
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  const auto* hello = find_named(document.layers(), "Hello");
  CHECK(hello != nullptr && patchy::layer_is_text(*hello));
  CHECK(metadata_of(*hello, patchy::kLayerMetadataText) == "Hello");
  CHECK(metadata_of(*hello, patchy::kLayerMetadataTextFont) == "Serif");
  CHECK(metadata_of(*hello, patchy::kLayerMetadataTextBold) == "true");
  CHECK(metadata_of(*hello, patchy::kLayerMetadataTextSize) == "20");  // 10 pt at 144 ppi
  CHECK(metadata_of(*hello, patchy::kLayerMetadataTextColor) == "#ff0000");
  CHECK(metadata_of(*hello, patchy::kLayerMetadataTextParagraphRuns).find("right") != std::string::npos);
  CHECK(rgba_at(*hello, 0, 0)[0] == 255);  // GIMP's raster stays until the text is edited
  const auto* rich_layer = find_named(document.layers(), "Rich");
  CHECK(rich_layer != nullptr && metadata_of(*rich_layer, patchy::kLayerMetadataText) == "A bold green");
  const auto runs = metadata_of(*rich_layer, patchy::kLayerMetadataTextRuns);
  CHECK(!runs.empty() && runs.find("00ff00") != std::string::npos);
  CHECK(metadata_of(*rich_layer, patchy::kLayerMetadataTextFont) == "Sans Serif");
  const auto* painted_layer = find_named(document.layers(), "Painted");
  CHECK(painted_layer != nullptr && !patchy::layer_is_text(*painted_layer));
  CHECK(std::any_of(notices.begin(), notices.end(),
                    [](const std::string& n) { return n.find("painted on") != std::string::npos; }));
}

// GitHub issue 551: a text layer GIMP marks as painted on opens as GIMP's pixels and keeps the
// text it would have opened with, outline included, for the open-time choice
// (docs/xcf-text-layers.md); a move carries the stored text box along, taking the text puts the
// editable keys back, and clearing it drops the stored copy.
void xcf_painted_text_layers_keep_gimps_text() {
  builder::Image image;
  image.width = 80;
  image.height = 60;
  auto painted = pixel_layer("Painted", builder::solid(30, 12, {1, 2, 3, 255}), 40, 20);
  painted.properties.push_back(builder::prop_parasites({builder::text_parasite(
      "(text \"Painted\")\n(font \"Serif Bold\")\n(font-size 10)\n(font-size-unit pixels)\n"
      "(color (color-rgb 0 0 1))\n(box-mode dynamic)\n")}));
  painted.properties.push_back(builder::prop_u32(builder::kTextLayerFlags, 3));
  image.layers.push_back(painted);
  auto outlined = pixel_layer("Outlined", builder::solid(30, 12, {1, 2, 3, 255}), 5, 30);
  outlined.properties.push_back(builder::prop_parasites({builder::text_parasite(
      "(text \"Edge\")\n(font-size 12)\n(font-size-unit pixels)\n(outline stroke-only)\n"
      "(outline-direction outer)\n(outline-width 2)\n(outline-unit pixels)\n"
      "(outline-foreground (color-rgb 1 0 0))\n")}));
  outlined.properties.push_back(builder::prop_u32(builder::kTextLayerFlags, 2));
  image.layers.push_back(outlined);
  auto unreadable = pixel_layer("Blank", builder::solid(10, 10, {1, 2, 3, 255}), 0, 0);
  unreadable.properties.push_back(builder::prop_parasites({builder::text_parasite("(text \" \")\n(font-size 10)\n")}));
  unreadable.properties.push_back(builder::prop_u32(builder::kTextLayerFlags, 2));
  image.layers.push_back(unreadable);
  std::vector<std::string> notices;
  auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  CHECK(std::count(notices.begin(), notices.end(), std::string(patchy::xcf::painted_text_layers_notice())) == 1);
  const auto stored = [](const patchy::Layer& layer, const char* key) {
    return metadata_of(layer, (std::string(patchy::kLayerMetadataXcfStoredTextPrefix) + key).c_str());
  };
  const auto* painted_layer = find_named(document.layers(), "Painted");
  CHECK(painted_layer != nullptr);
  if (painted_layer == nullptr) {
    return;
  }
  CHECK(!patchy::layer_is_text(*painted_layer) && patchy::layer_has_stored_xcf_text(*painted_layer));
  CHECK(rgba_at(*painted_layer, 0, 0) == (std::array<std::uint8_t, 4>{1, 2, 3, 255}));  // GIMP's pixels
  CHECK(metadata_of(*painted_layer, patchy::kLayerMetadataXcfStoredTextBox) == "40 20 30 12");
  CHECK(stored(*painted_layer, patchy::kLayerMetadataText) == "Painted");
  CHECK(stored(*painted_layer, patchy::kLayerMetadataTextFont) == "Serif");
  CHECK(stored(*painted_layer, patchy::kLayerMetadataTextBold) == "true");
  CHECK(stored(*painted_layer, patchy::kLayerMetadataTextColor) == "#0000ff");
  const auto* outlined_layer = find_named(document.layers(), "Outlined");
  CHECK(outlined_layer != nullptr && !patchy::layer_is_text(*outlined_layer));
  if (outlined_layer != nullptr) {
    CHECK(stored(*outlined_layer, patchy::kLayerMetadataText) == "Edge");
    CHECK(stored(*outlined_layer, patchy::kLayerMetadataXcfPendingOutline) == "outside 2 #ff0000 1 nofill");
    CHECK(!outlined_layer->metadata().contains(patchy::kLayerMetadataXcfPendingOutline));
  }
  const auto* blank = find_named(document.layers(), "Blank");
  CHECK(blank != nullptr && !patchy::layer_has_stored_xcf_text(*blank));

  auto moved = *painted_layer;
  patchy::translate_moved_layer_metadata(moved, -5, 7, document.width(), document.height());
  CHECK(metadata_of(moved, patchy::kLayerMetadataXcfStoredTextBox) == "35 27 30 12");
  const auto box = patchy::take_stored_xcf_text(moved);
  CHECK(box.has_value() && (*box == patchy::Rect{35, 27, 30, 12}));
  CHECK(patchy::layer_is_text(moved) && !patchy::layer_has_stored_xcf_text(moved));
  CHECK(metadata_of(moved, patchy::kLayerMetadataText) == "Painted");
  CHECK(metadata_of(moved, patchy::kLayerMetadataTextColor) == "#0000ff");
  CHECK(std::none_of(moved.metadata().begin(), moved.metadata().end(), [](const auto& entry) {
    return entry.first.starts_with(patchy::kLayerMetadataXcfStoredTextPrefix);
  }));
  CHECK(!patchy::take_stored_xcf_text(moved).has_value());

  auto cleared = *painted_layer;
  patchy::clear_stored_xcf_text(cleared);
  CHECK(!patchy::layer_has_stored_xcf_text(cleared) && !patchy::layer_is_text(cleared));
  CHECK(std::none_of(cleared.metadata().begin(), cleared.metadata().end(), [](const auto& entry) {
    return entry.first.starts_with(patchy::kLayerMetadataXcfStoredTextPrefix);
  }));
}

// philipzae's #551 file (local-test-fixtures/xcf-issue-547, the same file as #547's): its "Lock
// all" text layer was painted on in GIMP, keeps GIMP's text, and taking it makes a text layer.
void xcf_issue_551_painted_text_layer_keeps_its_text_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-547";
  patchy::test::skip_unless_exists(dir / "layer-switches.xcf");
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read_file(dir / "layer-switches.xcf", &notices);
  const auto* layer = find_named(document.layers(), "Lock all");
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  CHECK(!patchy::layer_is_text(*layer) && patchy::layer_has_stored_xcf_text(*layer));
  CHECK(!metadata_of(*layer, (std::string(patchy::kLayerMetadataXcfStoredTextPrefix) + patchy::kLayerMetadataText).c_str())
             .empty());
  CHECK(std::count(notices.begin(), notices.end(), std::string(patchy::xcf::painted_text_layers_notice())) == 1);
  auto converted = *layer;
  const auto box = patchy::take_stored_xcf_text(converted);
  CHECK(box.has_value() && (*box == layer->bounds()));
  CHECK(patchy::layer_is_text(converted));
  auto text = metadata_of(converted, patchy::kLayerMetadataText);
  std::transform(text.begin(), text.end(), text.begin(),
                 [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  CHECK(text.find("lock") != std::string::npos);
}

// The text parasites of philipzae's GIMP 3.2 samples (GitHub issues 508 and 509; fonthash,
// psname and the outline defaults trimmed). Each layer's name lists what was set in GIMP.
constexpr const char* kCalibriParasite = R"((markup "<markup><u>Calibri Italics</u></markup>")
(font "GimpFont" (fullname "Calibri Italic") (family "Calibri") (style "Italic") (weight 80) (slant 100))
(font-size 62)
(font-size-unit pixels)
(antialias yes)
(color (color "HSVA float" 16 "\253\73\215\75\23\265r\77\364\315\41\77\0\0\200\77" 0))
(justify left)
(box-mode dynamic)
(outline-direction outer)
(outline-custom-style solid-color)
(outline-foreground (color "R'G'B'A float" 16 "s\200\0\77s\200\0\77s\200\0\77\0\0\200\77" 0))
(outline-width 2)
(outline-unit pixels)
(outline-dash-info 0)
)";

constexpr const char* kVerdanaParasite =
    R"((markup "<markup><s><span foreground=\"#0809a1\"><span size=\"12288\">This is a test of Verdana</span></span></s></markup>")
(font "GimpFont" (fullname "Verdana Bold Italic") (family "Verdana") (style "Bold Italic") (weight 200) (slant 100))
(font-size 62)
(font-size-unit pixels)
(antialias yes)
(color (color "HSVA float" 16 "\215\213\52\77\23\265r\77\364\315\41\77\0\0\200\77" 0))
(outline stroke-fill)
(justify right)
(line-spacing 20)
(letter-spacing -3)
(box-mode fixed)
(box-width 426)
(box-height 159.578125)
(outline-direction outer)
(box-unit pixels)
(outline-custom-style solid-color)
(outline-foreground (color "HSVA float" 16 "\0\0\0\0\323\263t\77A\275o\77\0\0\200\77" 0))
(outline-width 10)
(outline-unit pixels)
(outline-dash-info 0)
)";

constexpr const char* kTimesParasite =
    R"((markup "<markup><span font=\"font1136\"><i><span foreground=\"#253a02\"><span size=\"7372\"><span rise=\"17408\">Times New Roman (Fake Italics)\n</span></span></span></i></span><span font=\"font1136\"><b><span foreground=\"#253a02\"><span size=\"7372\"><span rise=\"17408\">Times New Roman (Fake Bold)</span></span></span></b></span></markup>"
    (markupfont "font1136"
        (font (fullname "Times New Roman") (family "Times New Roman") (style "Regular") (weight 80) (slant 0))))
(font "GimpFont" (fullname "Calibri Italic") (family "Calibri") (style "Italic") (weight 80) (slant 100))
(font-size 62)
(font-size-unit pixels)
(color (color "HSVA float" 16 "\253\73\215\75\23\265r\77\364\315\41\77\0\0\200\77" 0))
(outline stroke-only)
(justify center)
(box-mode fixed)
(box-width 445)
(box-height 88.73828125)
(outline-direction outer)
(outline-custom-style solid-color)
(outline-foreground (color "R'G'B'A float" 16 "w\200\0\77w\200\0\77w\200\0\77\0\0\200\77" 0))
(outline-width 2)
(outline-unit pixels)
(outline-dash-info 0)
)";

[[nodiscard]] builder::Image issue_508_text_image() {
  builder::Image image;
  image.width = 500;
  image.height = 300;
  image.properties.push_back([] {
    builder::Bytes b;
    b.f32(300.0F);
    b.f32(300.0F);
    return builder::Property{builder::kResolution, b.data, std::nullopt};
  }());
  const auto text_layer = [](const std::string& name, const char* parasite, std::int32_t y) {
    auto layer = pixel_layer(name, builder::solid(40, 20, {10, 20, 30, 255}), 30, y);
    layer.properties.push_back(builder::prop_u32(builder::kTextLayerFlags, 1));
    layer.properties.push_back(builder::prop_parasites({builder::text_parasite(parasite)}));
    return layer;
  };
  image.layers.push_back(text_layer("Calibri", kCalibriParasite, 20));
  image.layers.push_back(text_layer("Verdana", kVerdanaParasite, 100));
  image.layers.push_back(text_layer("Times", kTimesParasite, 200));
  image.layers.push_back(text_layer("Rise",
                                    "(markup \"<markup>E = mc<span rise=\\\"5120\\\">2</span></markup>\")\n"
                                    "(font \"Sans-serif\")\n(font-size 20)\n(font-size-unit pixels)\n",
                                    260));
  return image;
}

// GitHub issue 508: GIMP 3 keeps a text color in the model it was picked in (HSV here), names a
// span's font through its markupfont table, and writes outlines; all of it is read.
void xcf_text_parasite_reads_hsv_colors_span_fonts_and_outlines() {
  const auto calibri = patchy::xcf::detail::parse_text_parasite(kCalibriParasite);
  const auto to_byte = [](double v) { return static_cast<int>(std::lround(v * 255.0)); };
  CHECK(calibri.have_color);
  CHECK(to_byte(calibri.color[0]) == 0xa1 && to_byte(calibri.color[1]) == 0x48 && to_byte(calibri.color[2]) == 0x08);
  CHECK(calibri.outline == "none");
  const auto verdana = patchy::xcf::detail::parse_text_parasite(kVerdanaParasite);
  CHECK(to_byte(verdana.color[0]) == 0x08 && to_byte(verdana.color[1]) == 0x09 && to_byte(verdana.color[2]) == 0xa1);
  CHECK(verdana.outline == "stroke-fill" && verdana.outline_direction == "outer" && verdana.outline_width == 10.0);
  CHECK(verdana.have_outline_color && to_byte(verdana.outline_color[0]) == 0xef &&
        to_byte(verdana.outline_color[1]) == 0x0b && to_byte(verdana.outline_color[2]) == 0x0b);
  const auto times = patchy::xcf::detail::parse_text_parasite(kTimesParasite);
  CHECK(times.outline == "stroke-only" && !times.outline_dashed);
  CHECK(times.markup_fonts.size() == 1 && times.markup_fonts[0].id == "font1136" &&
        times.markup_fonts[0].family == "Times New Roman" && times.markup_fonts[0].style == "Regular");
  CHECK(times.have_outline_color && to_byte(times.outline_color[0]) == 0x80);
  // The other GIMP 3 color models: HSL, CIE Lab and LCh (D50 white, encoded sRGB out).
  const auto color_of_parasite = [](const std::string& format, std::array<float, 4> values) {
    std::string bytes;
    for (const float value : values) {
      std::uint32_t bits = 0;
      std::memcpy(&bits, &value, sizeof(bits));
      for (int i = 0; i < 4; ++i) {
        char octal[5];
        std::snprintf(octal, sizeof(octal), "\\%03o", static_cast<unsigned>((bits >> (8 * i)) & 0xFFU));
        bytes += octal;
      }
    }
    const auto parsed = patchy::xcf::detail::parse_text_parasite("(text \"x\")\n(color (color \"" + format +
                                                                 "\" 16 \"" + bytes + "\" 0))\n");
    return std::array<int, 3>{static_cast<int>(std::lround(parsed.color[0] * 255.0)),
                              static_cast<int>(std::lround(parsed.color[1] * 255.0)),
                              static_cast<int>(std::lround(parsed.color[2] * 255.0))};
  };
  CHECK((color_of_parasite("HSLA float", {0.0F, 1.0F, 0.25F, 1.0F}) == std::array<int, 3>{128, 0, 0}));
  CHECK((color_of_parasite("HSVA float", {1.0F / 3.0F, 1.0F, 1.0F, 1.0F}) == std::array<int, 3>{0, 255, 0}));
  const auto white = color_of_parasite("CIE Lab alpha float", {100.0F, 0.0F, 0.0F, 1.0F});
  CHECK(white[0] >= 254 && white[1] >= 254 && white[2] >= 254);
  // sRGB red is about Lab D50 (54.3, 80.8, 69.9), LCh (54.3, 106.8, 40.9).
  const auto red = color_of_parasite("CIE LCH(ab) alpha float", {54.29F, 106.84F, 40.85F, 1.0F});
  CHECK(red[0] >= 250 && red[1] <= 6 && red[2] <= 6);
}

// GitHub issues 508 and 509: what GIMP's text info carries reaches the editable text, so an
// edited layer keeps it, and outlined layers stay text with the outline handed to MainWindow
// (kLayerMetadataXcfPendingOutline) instead of opening as pixels.
void xcf_text_layers_keep_gimp_styling_and_outlines() {
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(issue_508_text_image()), &notices);
  const auto* calibri = find_named(document.layers(), "Calibri");
  CHECK(calibri != nullptr && patchy::layer_is_text(*calibri));
  if (calibri != nullptr) {
    CHECK(metadata_of(*calibri, patchy::kLayerMetadataTextColor) == "#a14808");
    CHECK(metadata_of(*calibri, patchy::kLayerMetadataTextFont) == "Calibri");
    CHECK(metadata_of(*calibri, patchy::kLayerMetadataTextItalic) == "true");
    CHECK(metadata_of(*calibri, patchy::kLayerMetadataTextRuns).find("underline") != std::string::npos);
    CHECK(!calibri->metadata().contains(patchy::kLayerMetadataXcfPendingOutline));
  }
  const auto* verdana = find_named(document.layers(), "Verdana");
  CHECK(verdana != nullptr && patchy::layer_is_text(*verdana));
  if (verdana != nullptr) {
    // size="12288" is 12 pt: 50 px at the image's 300 ppi, as GIMP draws it.
    CHECK(metadata_of(*verdana, patchy::kLayerMetadataTextSize) == "50");
    CHECK(metadata_of(*verdana, patchy::kLayerMetadataTextColor) == "#0809a1");
    CHECK(metadata_of(*verdana, patchy::kLayerMetadataTextBold) == "true");
    CHECK(metadata_of(*verdana, patchy::kLayerMetadataTextRuns).find("strikethrough") != std::string::npos);
    CHECK(metadata_of(*verdana, patchy::kLayerMetadataXcfPendingOutline) == "outside 10 #ef0b0b 1 fill");
  }
  const auto* times = find_named(document.layers(), "Times");
  CHECK(times != nullptr && patchy::layer_is_text(*times));
  if (times != nullptr) {
    CHECK(metadata_of(*times, patchy::kLayerMetadataText) ==
          "Times New Roman (Fake Italics)\nTimes New Roman (Fake Bold)");
    CHECK(metadata_of(*times, patchy::kLayerMetadataTextFont) == "Times New Roman");
    CHECK(metadata_of(*times, patchy::kLayerMetadataTextSize) == "30");
    CHECK(metadata_of(*times, patchy::kLayerMetadataTextItalic) == "true");
    CHECK(metadata_of(*times, patchy::kLayerMetadataTextBold) == "false");
    const auto runs = metadata_of(*times, patchy::kLayerMetadataTextRuns);
    CHECK(runs.find("Times%20New%20Roman") != std::string::npos || runs.find("Times New Roman") != std::string::npos);
    CHECK(runs.find("Calibri") == std::string::npos);
    // rise="17408" (17 px) on all of the text: GIMP grows each line by it, the glyphs stay put.
    CHECK(runs.find("\t17") == std::string::npos);
    CHECK(metadata_of(*times, patchy::kLayerMetadataXcfPendingOutline) == "outside 2 #808080 1 nofill");
  }
  // A rise on part of a line is a baseline shift (5120 is 5 px).
  const auto* rise = find_named(document.layers(), "Rise");
  CHECK(rise != nullptr && metadata_of(*rise, patchy::kLayerMetadataTextRuns).find("\t5") != std::string::npos);
  const auto has = [&](std::string_view text) {
    return std::any_of(notices.begin(), notices.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
  };
  CHECK(has("Stroke effect"));
  CHECK(!has("could not be read as text"));
  // Pattern and dashed outlines have no Stroke form: those layers stay pixels, with their reason.
  auto image = issue_508_text_image();
  for (auto& layer : image.layers) {
    if (layer.name == "Verdana") {
      layer.properties.back() = builder::prop_parasites({builder::text_parasite(
          std::string(kVerdanaParasite) + "(outline-custom-style pattern)\n")});
    }
  }
  notices.clear();
  const auto patterned = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  const auto* pattern_layer = find_named(patterned.layers(), "Verdana");
  CHECK(pattern_layer != nullptr && !patchy::layer_is_text(*pattern_layer));
  CHECK(has("pattern or dashes"));
}

// philipzae's files (local-test-fixtures/xcf-issue-508, README.txt there): every text layer
// opens as text.
void xcf_issue_508_509_samples_open_as_text_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-508";
  patchy::test::skip_unless_exists(dir / "README.txt");
  for (const std::string stem : {"text-editable", "text-turned-pixels"}) {
    std::vector<std::string> notices;
    const auto document = patchy::xcf::DocumentIo::read_file(dir / (stem + ".xcf"), &notices);
    int text_layers = 0;
    for (const auto& layer : document.layers()) {
      text_layers += patchy::layer_is_text(layer) ? 1 : 0;
    }
    std::cout << "  " << stem << ": " << text_layers << " text layers\n";
    CHECK(text_layers == 2);
  }
}

void xcf_floating_selection_opens_above_its_layer() {
  builder::Image image;
  image.width = 20;
  image.height = 20;
  auto floating = pixel_layer("Pasted", builder::solid(4, 4, {0, 255, 0, 255}), 2, 2);
  floating.floating_target = 1;
  image.layers.push_back(floating);
  image.layers.push_back(pixel_layer("Target", builder::solid(10, 10, {255, 0, 0, 255})));
  image.layers.push_back(pixel_layer("Below", builder::solid(20, 20, {0, 0, 255, 255})));
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  CHECK(document.layers().size() == 3);
  CHECK(document.layers()[1].name() == "Target" && document.layers()[2].name() == "Pasted");
  CHECK(notices.size() == 1 && notices[0].find("floating selection") != std::string::npos);
}

void xcf_reads_channels_selection_paths_guides_and_metadata() {
  builder::Image image;
  image.version = 15;
  image.width = 32;
  image.height = 24;
  builder::Bytes guides;
  guides.i32(10);
  guides.u8(1);
  guides.i32(-5);  // off the canvas: kept from version 15
  guides.u8(2);
  image.properties.push_back(builder::Property{builder::kGuides, guides.data, std::nullopt});
  image.properties.push_back(builder::prop_u32(builder::kUnit, 2));
  // PROP_PATHS (format 3) with GIMP 3's anchor 1 / control 2 numbering: an open curve.
  builder::Bytes paths;
  paths.u32(0);
  paths.u32(1);
  paths.string("Curve");
  paths.u32(0);
  paths.u8(2);
  paths.u32(0);   // open
  paths.u32(5);   // points
  paths.u32(3);   // version
  paths.u32(1);
  paths.u32(7);   // tattoo
  for (const auto& [type, x, y] : {std::tuple{1, 1.0F, 20.0F}, std::tuple{2, 6.0F, 10.0F}, std::tuple{2, 12.0F, 16.0F},
                                  std::tuple{1, 19.0F, 12.0F}, std::tuple{2, 19.0F, 12.0F}}) {
    paths.i32(type);
    paths.f32(x);
    paths.f32(y);
  }
  image.properties.push_back(builder::Property{builder::kPaths, paths.data, std::nullopt});
  builder::Bytes comment;
  for (const char c : std::string("A GIMP comment")) comment.u8(static_cast<std::uint8_t>(c));
  comment.u8(0);
  image.properties.push_back(builder::prop_parasites({{"gimp-comment", comment.data}}));
  image.layers.push_back(pixel_layer("Layer", builder::solid(32, 24, {9, 9, 9, 255})));
  builder::Channel saved;
  saved.name = "Saved ellipse";
  saved.drawable = builder::solid(32, 24, {200});
  saved.properties.push_back(builder::prop_u32(builder::kOpacity, 127));
  image.channels.push_back(saved);
  builder::Channel selection;
  selection.name = "Selection Mask";
  selection.drawable = builder::solid(32, 24, {255});
  selection.properties.push_back(builder::prop_empty(builder::kSelection));
  image.channels.push_back(selection);
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  CHECK(document.guides().size() == 2);
  CHECK(document.guides()[0].orientation == patchy::GuideOrientation::Horizontal);
  CHECK(document.guides()[0].position_32 == 320);
  CHECK(document.guides()[1].position_32 == -160);
  CHECK(document.print_settings().width_display_unit == 2);
  CHECK(document.channels().size() == 2);
  CHECK(document.channels()[0].name() == "Saved ellipse");
  CHECK(std::as_const(document.channels()[0]).pixels().pixel(4, 4)[0] == 200);
  CHECK(document.channels()[1].name() == "Selection Mask");
  CHECK(document.paths().size() == 1);
  const auto& path = document.paths()[0];
  CHECK(path.name() == "Curve" && path.path().subpaths.size() == 1);
  const auto& subpath = path.path().subpaths[0];
  CHECK(!subpath.closed && subpath.anchors.size() == 2);
  CHECK(subpath.anchors[0].anchor_x == 1.0 && subpath.anchors[0].out_x == 6.0 && subpath.anchors[0].out_y == 10.0);
  CHECK(subpath.anchors[1].in_x == 12.0 && subpath.anchors[1].in_y == 16.0 && subpath.anchors[1].anchor_x == 19.0);
  CHECK(document.file_info().source_format == "XCF");
  CHECK(document.file_info().text.size() == 1 && document.file_info().text[0].value == "A GIMP comment");
}

[[nodiscard]] builder::Property filter_argument(const std::string& name, std::uint32_t type,
                                               const std::vector<std::uint8_t>& data) {
  builder::Bytes b;
  b.string(name);
  b.u32(type);
  b.append(data);
  return builder::Property{builder::kFilterArgument, b.data, std::nullopt};
}

[[nodiscard]] std::vector<std::uint8_t> u32_bytes(std::uint32_t value) {
  builder::Bytes b;
  b.u32(value);
  return b.data;
}

[[nodiscard]] std::vector<std::uint8_t> f32_bytes(float value) {
  builder::Bytes b;
  b.f32(value);
  return b.data;
}

[[nodiscard]] std::vector<std::uint8_t> config_bytes(const std::string& text) {
  builder::Bytes b;
  b.u32(static_cast<std::uint32_t>(text.size()));
  b.append(std::vector<std::uint8_t>(text.begin(), text.end()));
  return b.data;
}

void xcf_normal_and_replace_effects_use_image_selection_and_distinct_alpha() {
  builder::Image image;
  image.version = 22;
  image.width = 4;
  image.height = 1;
  for (const auto mode : {28U, 62U}) {
    auto owner = pixel_layer(std::to_string(mode), builder::solid(2, 1, {0, 0, 0, 128}), 1, 0);
    builder::Effect effect{"Invert", "gegl:invert-gamma",
                           {builder::prop_u32(builder::kMode, mode), builder::prop_u32(builder::kFilterRegion, 0)}};
    effect.mask = builder::Channel{"Selection", {}, builder::Drawable{4, 1, 1, {0, 255, 0, 0}}};
    owner.effects.push_back(std::move(effect));
    image.layers.push_back(std::move(owner));
  }
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  const auto* normal = find_named(document.layers(), "28");
  const auto* replace = find_named(document.layers(), "62");
  CHECK(normal != nullptr && replace != nullptr);
  // A half-transparent white filter result over the half-transparent black input.
  const auto over = rgba_at(*normal, 0, 0);
  CHECK(std::abs(static_cast<int>(over[0]) - 213) <= 1 && over[3] == 192);
  CHECK(rgba_at(*replace, 0, 0)[0] == 255 && rgba_at(*replace, 0, 0)[3] == 128);
  for (const auto* layer : {normal, replace}) {
    CHECK(rgba_at(*layer, 1, 0)[0] == 0 && rgba_at(*layer, 1, 0)[3] == 128);
  }
}

void xcf_effect_selection_larger_than_canvas_keeps_its_pixel_coordinates() {
  builder::Image image;
  image.version = 22;
  image.width = 4;
  image.height = 2;
  auto owner = pixel_layer("Offset layer", builder::solid(2, 1, {10, 10, 10, 255}), 1, 1);
  auto mask = builder::solid(6, 3, {0});
  mask.pixels[1 * 6 + 2] = 255;
  builder::Effect effect{"Invert", "gegl:invert-gamma", {builder::prop_u32(builder::kFilterRegion, 0)}};
  effect.mask = builder::Channel{"Old canvas selection", {}, std::move(mask)};
  owner.effects.push_back(std::move(effect));
  image.layers.push_back(std::move(owner));
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  const auto& layer = document.layers().front();
  CHECK(rgba_at(layer, 0, 0)[0] == 10);
  CHECK(rgba_at(layer, 1, 0)[0] == 245);
}

void xcf_curves_use_saved_samples_in_channel_order_and_keep_alpha_separate() {
  builder::Image image;
  image.version = 22;
  image.width = image.height = 1;
  auto owner = pixel_layer("Curves", builder::solid(1, 1, {128, 0, 255, 128}));
  const std::string config = "(trc perceptual)(channel red)(curve (samples 2 0.25 0.25))"
                             "(channel value)(curve (samples 3 0 0.25 1))"
                             "(channel alpha)(curve (samples 2 0 0.5))";
  owner.effects.push_back(builder::Effect{"Curves", "gimp:curves",
      {builder::prop_u32(builder::kMode, 62), filter_argument("config", 6, config_bytes(config))}});
  image.layers.push_back(std::move(owner));
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  const auto pixel = rgba_at(document.layers().front(), 0, 0);
  CHECK(pixel[0] == 32 && pixel[1] == 0 && pixel[2] == 255 && pixel[3] == 64);
  for (const auto bad : {"(channel red)(curve (samples 3 0 1))", "(channel alpha)(curve (samples 2 0 bad))",
                         "(channel unknown)(curve (samples 2 0 1))", "(trc Lab)(channel value)(curve (samples 2 0 1))"}) {
    CHECK(!patchy::xcf::detail::parse_curves_config(bad).has_value());
  }
}

void xcf_pixel_graphs_mix_referenced_branches_and_reject_unhandled_nodes() {
  const auto mixed = patchy::xcf::detail::parse_point_graph(
      "id=input invert-linear svg:src-over aux=[ ref=input gegl:invert-gamma invert-gamma ]");
  CHECK(mixed.has_value());
  float pixel[4]{0.0F, 0.0F, 0.0F, 0.5F};
  (*mixed)(pixel);
  // Half-transparent original black over its half-transparent inverse white.
  CHECK(std::abs(pixel[0] - static_cast<float>(patchy::srgb_encode(1.0 / 3.0))) < 0.00001F);
  CHECK(std::abs(pixel[3] - 0.75F) < 0.00001F);
  for (const auto graph : {"invert-linear opaque-unknown", "load path=picture.png", "ref=missing",
                           "id=a over aux=[ ref=a invert-linear", "invert-gamma ]", "   "}) {
    CHECK(!patchy::xcf::detail::parse_point_graph(graph).has_value());
  }
}

// GIMP 3 layer effects: color filters bake into the pixels with GIMP's formulas, a drop
// shadow becomes a layer style, the rest is left out with a notice.
void xcf_layer_effects_bake_or_become_styles() {
  builder::Image image;
  image.version = 22;
  image.width = 4;
  image.height = 2;
  const auto layer_with = [&](const std::string& name, builder::Effect effect) {
    auto layer = pixel_layer(name, builder::solid(4, 2, {200, 100, 50, 255}));
    layer.effects.push_back(std::move(effect));
    return layer;
  };
  builder::Effect desaturate{"Average", "gimp:desaturate", {filter_argument("mode", 5, u32_bytes(2))}};
  builder::Effect invert{"Invert", "gegl:invert-gamma", {}};
  builder::Effect half_invert{"Half invert", "gegl:invert-gamma", {builder::prop_f32(builder::kFloatOpacity, 0.5F)}};
  builder::Effect levels{"Levels", "gimp:levels",
                         {filter_argument("config", 6,
                                          config_bytes("(trc perceptual)\n(channel value)\n(low-input 0.2)\n"
                                                       "(high-input 0.8)\n(gamma 1)\n(low-output 0)\n(high-output 1)\n"))}};
  builder::Effect posterize{"Posterize", "gimp:posterize", {filter_argument("levels", 1, u32_bytes(2))}};
  builder::Effect shadow{"Shadow", "gegl:dropshadow",
                         {filter_argument("x", 3, f32_bytes(3.0F)), filter_argument("y", 3, f32_bytes(4.0F)),
                          filter_argument("radius", 3, f32_bytes(2.0F))}};
  builder::Effect bloom{"Bloom", "gegl:bloom", {}};
  image.layers = {layer_with("desaturate", desaturate), layer_with("invert", invert),
                  layer_with("half invert", half_invert), layer_with("levels", levels),
                  layer_with("posterize", posterize), layer_with("shadow", shadow), layer_with("bloom", bloom)};
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  const auto px = [&](const char* name) { return rgba_at(*find_named(document.layers(), name), 1, 1); };
  const auto near = [](std::uint8_t value, int expected) { return std::abs(static_cast<int>(value) - expected) <= 1; };
  CHECK(near(px("desaturate")[0], 117) && near(px("desaturate")[1], 117) && near(px("desaturate")[2], 117));
  CHECK(near(px("invert")[0], 55) && near(px("invert")[1], 155) && near(px("invert")[2], 205));
  // Half opacity mixes in linear light: brighter than the display-value midpoint.
  const auto half = px("half invert");
  CHECK(half[0] > 140 && half[0] < 160);
  CHECK(near(px("levels")[0], 248) && px("levels")[2] == 0);
  CHECK(px("posterize")[0] == 255 && px("posterize")[1] == 0 && px("posterize")[2] == 0);
  const auto* shadowed = find_named(document.layers(), "shadow");
  CHECK(shadowed->layer_style().drop_shadows.size() == 1);
  CHECK(std::abs(shadowed->layer_style().drop_shadows[0].distance - 5.0F) < 1e-4F);
  CHECK(std::abs(shadowed->layer_style().drop_shadows[0].size - 6.0F) < 1e-4F);
  CHECK(px("bloom")[0] == 200);
  const auto has = [&](std::string_view text) {
    return std::any_of(notices.begin(), notices.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
  };
  CHECK(has("were applied"));
  // No effect runner in the core tests: Bloom is left out, by name.
  CHECK(!patchy::xcf::has_effect_runner());
  CHECK(has(std::string(patchy::xcf::skipped_effects_notice_prefix()) + "Bloom" +
            patchy::xcf::skipped_effects_notice_suffix()));
}

// Effects with no code of their own go to the effect runner (Patchy's GEGL in the app) when
// it is set: every stored argument by name and kind, the result mixed by the effect's
// opacity in linear light; operations outside the table, and runs that fail, are left out
// with the notice naming them (docs/xcf-layer-effects.md, "Layer effects (GIMP 3 filters)").
void xcf_effect_runner_gets_gegl_arguments_and_mixes_by_opacity() {
  builder::Image image;
  image.version = 22;
  image.width = 4;
  image.height = 2;
  const auto layer_with = [&](const std::string& name, builder::Effect effect) {
    auto layer = pixel_layer(name, builder::solid(4, 2, {200, 100, 50, 255}));
    layer.effects.push_back(std::move(effect));
    return layer;
  };
  builder::Bytes white;
  white.string("R'G'B'A float");
  white.u32(16);
  for (const float value : {1.0F, 0.5F, 0.0F, 1.0F}) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
      white.data.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
    }
  }
  white.u32(0);
  builder::Effect pixelize{"Pixelize", "gegl:pixelize",
                           {filter_argument("size-x", 1, u32_bytes(6)), filter_argument("norm", 5, u32_bytes(2)),
                            filter_argument("ratio-x", 3, f32_bytes(0.5F)), filter_argument("background", 8, white.data),
                            filter_argument("config", 6, config_bytes("(x 1)"))}};
  builder::Effect noise{"RGB Noise",
                        "gegl:noise-rgb",
                        {filter_argument("seed", 7, u32_bytes(4000000000U)), filter_argument("linear", 2, u32_bytes(1)),
                         builder::prop_f32(builder::kFloatOpacity, 0.5F)}};
  builder::Effect failing{"Bloom", "gegl:bloom", {}};
  builder::Effect shift{"Shift", "gegl:shift",
                        {filter_argument("shift", 1, u32_bytes(2)), filter_argument("direction", 5, u32_bytes(1)),
                         filter_argument("seed", 7, u32_bytes(12))}};
  builder::Effect canvas{"Apply Canvas", "gegl:texturize-canvas",
                         {filter_argument("depth", 1, u32_bytes(4)), filter_argument("direction", 5, u32_bytes(3))}};
  auto stacked = layer_with("stacked", shift);
  stacked.effects.push_back(canvas);
  builder::Effect unknown{"Curves", "gimp:curves", {}};
  // Clipping Adjust (FILTER_CLIP 0): the layer gets a margin of the blur length plus one, and
  // keeps what the result covers there.
  builder::Effect spread{"Motion Blur", "gegl:motion-blur-linear",
                         {builder::prop_u32(46, 0), filter_argument("length", 3, f32_bytes(1.5F))}};
  auto spread_layer = pixel_layer("spread", builder::solid(4, 2, {200, 100, 50, 255}), 2, 1);
  spread_layer.effects.push_back(spread);
  image.layers = {layer_with("pixelize", pixelize), layer_with("noise", noise), layer_with("failing", failing),
                  layer_with("unknown", unknown), spread_layer, stacked};
  std::vector<patchy::xcf::EffectRun> runs;
  patchy::xcf::set_effect_runner([&runs](const patchy::xcf::EffectRun& run, patchy::PixelBuffer& pixels) {
    runs.push_back(run);
    if (run.operation == "gegl:bloom") {
      return false;
    }
    if (run.operation == "gegl:motion-blur-linear") {
      // 4 x 2 with a 3-pixel margin all round; the result covers one pixel left of the layer.
      CHECK(pixels.width() == 10 && pixels.height() == 8);
      auto* outside = pixels.pixel(2, 4);
      outside[0] = 255;
      outside[3] = 255;
      return true;
    }
    CHECK(pixels.format().channels == 4 && pixels.width() == 4 && pixels.height() == 2);
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      for (std::int32_t x = 0; x < pixels.width(); ++x) {
        auto* px = pixels.pixel(x, y);
        px[0] = 0;
        px[1] = 0;
        px[2] = 255;
      }
    }
    return true;
  });
  std::vector<std::string> notices;
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image), &notices);
  patchy::xcf::set_effect_runner({});
  CHECK(!patchy::xcf::has_effect_runner());
  CHECK(runs.size() == 6);
  CHECK(std::adjacent_find(runs.begin(), runs.end(), [](const auto& lower, const auto& upper) {
    return lower.operation == "gegl:texturize-canvas" && upper.operation == "gegl:shift";
  }) != runs.end());
  const auto* spread_result = find_named(document.layers(), "spread");
  CHECK(spread_result->bounds().x == 1 && spread_result->bounds().y == 1 && spread_result->bounds().width == 5 &&
        spread_result->bounds().height == 2);
  CHECK(rgba_at(*spread_result, 0, 1)[0] == 255 && rgba_at(*spread_result, 1, 1)[0] == 200);
  const auto setting = [&](const std::string& operation, const std::string& name) -> const patchy::xcf::EffectSetting* {
    for (const auto& run : runs) {
      if (run.operation != operation) continue;
      for (const auto& item : run.settings) {
        if (item.name == name) return &item;
      }
    }
    return nullptr;
  };
  CHECK(setting("gegl:pixelize", "size-x") != nullptr && setting("gegl:pixelize", "size-x")->kind == 'i' &&
        setting("gegl:pixelize", "size-x")->value == "6");
  CHECK(setting("gegl:pixelize", "norm")->kind == 'e' && setting("gegl:pixelize", "norm")->value == "2");
  CHECK(setting("gegl:pixelize", "ratio-x")->kind == 'd' && setting("gegl:pixelize", "ratio-x")->value == "0.5");
  CHECK(setting("gegl:pixelize", "background")->kind == 'c' && setting("gegl:pixelize", "background")->value == "1 0.5 0 1");
  CHECK(setting("gegl:pixelize", "config") == nullptr);  // strings stay at GEGL's default
  CHECK(setting("gegl:texturize-canvas", "depth")->value == "4" && setting("gegl:texturize-canvas", "direction")->value == "3");
  CHECK(setting("gegl:shift", "shift")->value == "2" && setting("gegl:shift", "direction")->value == "1" &&
        setting("gegl:shift", "seed")->value == "12");
  CHECK(setting("gegl:noise-rgb", "seed")->kind == 'u' && setting("gegl:noise-rgb", "seed")->value == "4000000000");
  CHECK(setting("gegl:noise-rgb", "linear")->kind == 'b' && setting("gegl:noise-rgb", "linear")->value == "1");
  const auto px = [&](const char* name) { return rgba_at(*find_named(document.layers(), name), 1, 1); };
  CHECK(px("pixelize")[0] == 0 && px("pixelize")[1] == 0 && px("pixelize")[2] == 255 && px("pixelize")[3] == 255);
  // Half opacity mixes in linear light: red 200 halfway to 0 is 146, not 100.
  CHECK(std::abs(static_cast<int>(px("noise")[0]) - 146) <= 1 && std::abs(static_cast<int>(px("noise")[2]) - 190) <= 1);
  CHECK(px("failing")[0] == 200 && px("unknown")[0] == 200);
  const auto has = [&](std::string_view text) {
    return std::any_of(notices.begin(), notices.end(), [&](const std::string& n) { return n.find(text) != std::string::npos; });
  };
  CHECK(has("were applied"));
  CHECK(has(std::string(patchy::xcf::skipped_effects_notice_prefix()) + "Bloom, Curves" +
            patchy::xcf::skipped_effects_notice_suffix()));
  const auto operations = patchy::xcf::effect_runner_operations();
  CHECK(std::find(operations.begin(), operations.end(), "gegl:bloom") != operations.end());
  CHECK(std::find(operations.begin(), operations.end(), "gegl:median-blur") == operations.end());
}

// A gegl:dropshadow color argument: a GeglColor (babl format, sample bytes in the file's
// little-endian order, no profile).
[[nodiscard]] builder::Property shadow_color(const std::string& format, const std::vector<std::uint8_t>& samples) {
  builder::Bytes b;
  b.string(format);
  b.u32(static_cast<std::uint32_t>(samples.size()));
  b.append(samples);
  b.u32(0);
  return filter_argument("color", 8, b.data);
}

[[nodiscard]] std::vector<std::uint8_t> little_floats(std::initializer_list<float> values) {
  std::vector<std::uint8_t> bytes;
  for (const float value : values) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
      bytes.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
    }
  }
  return bytes;
}

// #507: a drop shadow keeps GIMP's color (in any of its color models), opacity and mode.
// GIMP's filter mode mixes the layer-over-shadow result with the layer: Normal, Replace,
// Behind and Merge show the shadow, Dissolve dissolves it, other modes draw none. The
// linear-light falloff rides the contour in 8 and 16-bit documents, never in 32-bit ones.
void xcf_drop_shadow_keeps_color_mode_and_opacity() {
  const auto shadow_effect = [](std::uint32_t mode, builder::Property color, float opacity) {
    return builder::Effect{"Drop Shadow", "gegl:dropshadow",
                           {builder::prop_u32(builder::kMode, mode), filter_argument("x", 3, f32_bytes(2.0F)),
                            filter_argument("y", 3, f32_bytes(2.0F)), filter_argument("radius", 3, f32_bytes(1.0F)),
                            std::move(color), filter_argument("opacity", 3, f32_bytes(opacity))}};
  };
  const auto black = [] { return shadow_color("R'G'B'A float", little_floats({0.0F, 0.0F, 0.0F, 1.0F})); };
  builder::Image image;
  image.version = 22;
  image.width = 4;
  image.height = 2;
  const auto layer_with = [&](const std::string& name, builder::Effect effect) {
    auto layer = pixel_layer(name, builder::solid(4, 2, {200, 100, 50, 255}));
    layer.effects.push_back(std::move(effect));
    return layer;
  };
  image.layers = {
      // The reporter's green, GIMP's HSV float.
      layer_with("hsv dissolve", shadow_effect(1, shadow_color("HSV float", little_floats({0.33155F, 0.88454F, 0.73944F})),
                                               0.85F)),
      layer_with("normal", shadow_effect(28, black(), 0.85F)),
      layer_with("replace", shadow_effect(62, black(), 0.9F)),
      layer_with("multiply", shadow_effect(3, black(), 0.5F)),
      layer_with("grain merge", shadow_effect(47, black(), 0.5F)),
      layer_with("lch", shadow_effect(28, shadow_color("CIE LCH(ab) float", little_floats({50.0F, 0.0F, 0.0F})), 0.5F)),
      layer_with("u8 alpha", shadow_effect(28, shadow_color("R'G'B'A u8", {10, 20, 30, 51}), 0.5F)),
      layer_with("linear", shadow_effect(28, shadow_color("RGB float", little_floats({0.21404F, 0.5F, 1.0F})), 0.5F)),
  };
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  const auto shadow_of = [&](const char* name) {
    const auto& shadows = find_named(document.layers(), name)->layer_style().drop_shadows;
    CHECK(shadows.size() == 1);
    return shadows.front();
  };
  const auto color_is = [](const patchy::RgbColor& color, int r, int g, int b) {
    return std::abs(color.red - r) <= 1 && std::abs(color.green - g) <= 1 && std::abs(color.blue - b) <= 1;
  };

  const auto dissolve = shadow_of("hsv dissolve");
  CHECK(dissolve.enabled && dissolve.blend_mode == patchy::BlendMode::Dissolve);
  CHECK(color_is(dissolve.color, 0x18, 0xbd, 0x16));
  CHECK(std::abs(dissolve.opacity - 0.85F) < 1e-4F);
  CHECK(patchy::style_contour_is_linear(dissolve.contour));  // dissolved pixels are opaque
  CHECK(!dissolve.layer_conceals);

  const auto normal = shadow_of("normal");
  CHECK(normal.enabled && normal.blend_mode == patchy::BlendMode::Normal);
  CHECK(std::abs(normal.opacity - 0.85F) < 1e-4F);
  // GEGL's 85% black over white is 108: the contour's top makes Patchy's display mix match.
  CHECK(!patchy::style_contour_is_linear(normal.contour));
  const auto lut = patchy::build_style_contour_lut(normal.contour);
  const double top = lut[255] / 255.0 * normal.opacity;
  CHECK(std::abs(255.0 * (1.0 - top) - 108.0) <= 3.0);
  CHECK(lut[0] == 0);
  for (std::size_t i = 1; i < lut.size(); ++i) {
    CHECK(lut[i] >= lut[i - 1]);
  }

  const auto replace = shadow_of("replace");
  CHECK(replace.enabled && replace.blend_mode == patchy::BlendMode::Normal);
  CHECK(std::abs(replace.opacity - 0.9F) < 1e-4F);

  const auto multiply = shadow_of("multiply");
  CHECK(!multiply.enabled && multiply.blend_mode == patchy::BlendMode::Multiply);
  CHECK(std::abs(multiply.opacity - 0.5F) < 1e-4F);
  const auto grain = shadow_of("grain merge");
  CHECK(!grain.enabled && grain.blend_mode == patchy::BlendMode::LinearLight);

  CHECK(color_is(shadow_of("lch").color, 119, 119, 119));
  const auto u8 = shadow_of("u8 alpha");
  CHECK(color_is(u8.color, 10, 20, 30));
  CHECK(std::abs(u8.opacity - 0.1F) < 1e-3F);
  CHECK(color_is(shadow_of("linear").color, 128, 188, 255));

  // A 32-bit document mixes in linear light already: no contour.
  patchy::set_deep_editing_override(true);
  builder::Image deep;
  deep.version = 22;
  deep.width = 3;
  deep.height = 2;
  deep.precision = 650;
  builder::Layer layer;
  layer.name = "deep";
  layer.drawable = precision_drawable(4, [](builder::Bytes& b, double v) { b.f32(static_cast<float>(v)); },
                                      {0.25, 0.5, 1.0, 1.0});
  layer.effects.push_back(shadow_effect(28, black(), 0.85F));
  deep.layers.push_back(layer);
  const auto deep_document = patchy::xcf::DocumentIo::read(builder::write(deep));
  patchy::set_deep_editing_override(std::nullopt);
  if (deep_document.color_state().bit_depth == patchy::BitDepth::Float32) {
    const auto& deep_shadows = deep_document.layers()[0].layer_style().drop_shadows;
    CHECK(deep_shadows.size() == 1 && patchy::style_contour_is_linear(deep_shadows.front().contour));
    CHECK(std::abs(deep_shadows.front().opacity - 0.85F) < 1e-4F);
  }
}

// #507: the reporter's file (each layer labelled with its GIMP drop shadow settings) and
// one file per layer, against GIMP 3.2's merge of each (local-test-fixtures/xcf-issue-507,
// README.txt there).
void xcf_drop_shadow_issue_507_matches_gimp_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-507";
  patchy::test::skip_unless_exists(dir / "drop-shadow.xcf");
  struct Entry {
    const char* name;
    double max_mean;  // a little over the measured mean: 8.2, 7.6 (the dissolve pattern), 0.02, 0.07, 3.5,
                      // 10.2, 9.9 (the pattern again: GIMP and Patchy draw 520 and 502 dots), 0.01
  };
  // Before #507 (half opacity, no color or mode): 14.2, 11.3, 0.32, 0.95 and 5.7. The blend-*
  // files (the reporter's follow-up) set the filter's own opacity below 100% on the top two
  // layers, which multiplies into the shadow's opacity.
  for (const auto& entry : {Entry{"drop-shadow", 9.0}, Entry{"dissolve-green", 8.5}, Entry{"normal-black", 0.1},
                            Entry{"replace-black", 0.2}, Entry{"replace-magenta", 4.0}, Entry{"blend-opacity", 11.0},
                            Entry{"blend-dissolve", 10.5}, Entry{"blend-normal-clip", 0.05}}) {
    const auto document = patchy::xcf::DocumentIo::read_file(dir / (std::string(entry.name) + ".xcf"));
    const auto composite = composite_rgba8(document);
    write_png_artifact("xcf-renders", std::string(entry.name) + "-507", composite);
    if (std::string_view(entry.name) == "drop-shadow") {
      // The PSD a save writes, for the Photoshop open and flatten checks of its contours.
      const auto psd = patchy::psd::DocumentIo::write_layered_rgb8(document);
      std::ofstream file(std::filesystem::path("test-artifacts") / "xcf-renders" / "drop-shadow-507.psd",
                         std::ios::binary);
      file.write(reinterpret_cast<const char*>(psd.data()), static_cast<std::streamsize>(psd.size()));
    }
    const auto difference = compare_with_png(composite, dir / (std::string(entry.name) + ".png"));
    CHECK(difference.has_value());
    std::cout << "  " << entry.name << ": mean " << difference->mean << ", worst " << difference->worst << "\n";
    CHECK(difference->mean <= entry.max_mean);
  }

  // The filter's blending opacity (FLOAT_OPACITY on the effect record) times the shadow's own:
  // Dissolve 85% at 50%, Normal 85% at 75% (both Clip and Adjust keep the style).
  const auto document = patchy::xcf::DocumentIo::read_file(dir / "blend-opacity.xcf");
  const auto shadow_named = [&](std::string_view prefix) -> const patchy::LayerDropShadow* {
    for (const auto& layer : document.layers()) {
      if (layer.name().starts_with(prefix) && layer.layer_style().drop_shadows.size() == 1) {
        return &layer.layer_style().drop_shadows.front();
      }
    }
    return nullptr;
  };
  const auto* dissolve = shadow_named("X/Y: 0px");
  const auto* normal = shadow_named("X/Y: -2px");
  CHECK(dissolve != nullptr && normal != nullptr);
  CHECK(dissolve->enabled && dissolve->blend_mode == patchy::BlendMode::Dissolve);
  CHECK(std::abs(dissolve->opacity - 0.85F * 0.5F) < 1e-3F);
  CHECK(normal->enabled && normal->blend_mode == patchy::BlendMode::Normal);
  CHECK(std::abs(normal->opacity - 0.85F * 0.75F) < 1e-3F);
}

// GIMP's renders of each color filter on the 4096-color sweep
// (scripts/dev/xcf/make_effect_fixtures.py) against Patchy's baked result.
void xcf_effect_fixtures_match_gimp_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf" / "effects";
  patchy::test::skip_unless_exists(dir / "posterize.xcf");
  std::vector<std::string> failures;
  for (const auto& item : std::filesystem::directory_iterator(dir)) {
    if (item.path().extension() != ".xcf") {
      continue;
    }
    const auto stem = item.path().stem().string();
    std::vector<std::string> notices;
    const auto document = patchy::xcf::DocumentIo::read_file(item.path(), &notices);
    const auto difference = compare_with_png(composite_rgba8(document), dir / (stem + ".png"));
    CHECK(difference.has_value());
    const bool applied = std::any_of(notices.begin(), notices.end(),
                                     [](const std::string& n) { return n.find("were applied") != std::string::npos; });
    std::cout << "  " << std::left << std::setw(26) << stem << " mean " << std::fixed << std::setprecision(3)
              << difference->mean << "  worst " << difference->worst << (applied ? "" : "  (not applied)") << "\n";
    // Colorize with lightness and Color Balance are left out or uncalibrated.
    if (applied && stem != "colorize-2" && (difference->mean > 0.6 || difference->worst > 4)) {
      failures.push_back(stem);
    }
  }
  for (const auto& failure : failures) {
    std::cout << "  FAIL " << failure << "\n";
  }
  CHECK(failures.empty());
}

// GIMP's own .xcf.gz, .xcf.bz2 and .xcf.xz of one small image (test-fixtures/xcf).
void xcf_unwraps_gzip_bzip2_and_xz() {
  const auto plain = read_bytes(patchy::test::committed_format_fixture_path("xcf", "compressed.xcf"));
  CHECK(!plain.empty());
  const auto reference = patchy::flatten_document_rgba8(patchy::xcf::DocumentIo::read(plain));
  for (const char* name : {"compressed.xcf.gz", "compressed.xcf.bz2", "compressed.xcf.xz"}) {
    const auto bytes = read_bytes(patchy::test::committed_format_fixture_path("xcf", name));
    CHECK(patchy::xcf::sniff(bytes));
    // GIMP saved each file on its own, so only the gzip one holds exactly the plain bytes
    // (the others differ in a tattoo); all of them render the same.
    const auto unwrapped = patchy::xcf::unwrap(bytes);
    CHECK(unwrapped.size() == plain.size() && std::memcmp(unwrapped.data(), "gimp xcf ", 9) == 0);
    if (std::string(name).ends_with(".gz")) {
      CHECK(unwrapped == plain);
    }
    const auto composite = patchy::flatten_document_rgba8(patchy::xcf::DocumentIo::read(bytes));
    CHECK(composite.width() == reference.width());
    CHECK(std::equal(composite.data().begin(), composite.data().end(), reference.data().begin()));
    // A cut-off wrapper is damaged, not a crash.
    try {
      (void)patchy::xcf::DocumentIo::read(std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + bytes.size() / 2));
      CHECK(false);
    } catch (const std::runtime_error&) {
    }
  }
  CHECK(patchy::xcf::is_compressed_xcf_file_name("Picture.XCF.gz"));
  CHECK(patchy::xcf::is_compressed_xcf_file_name("a.xcf.bz2") && patchy::xcf::is_compressed_xcf_file_name("a.xcf.xz"));
  CHECK(!patchy::xcf::is_compressed_xcf_file_name("a.gz") && !patchy::xcf::is_compressed_xcf_file_name("xcf.gz"));
}

void xcf_hostile_input_never_crashes() {
  const auto valid = builder::write(structure_image(11, builder::Compression::Rle));
  std::size_t opened = 0;
  std::size_t refused = 0;
  const auto attempt = [&](const std::vector<std::uint8_t>& bytes) {
    try {
      const auto document = patchy::xcf::DocumentIo::read(bytes);
      CHECK(document.width() > 0 && document.height() > 0 && !document.layers().empty());
      ++opened;
    } catch (const std::runtime_error&) {
      ++refused;
    }
  };
  for (std::size_t length = 0; length < valid.size(); length += 11) {
    attempt(std::vector<std::uint8_t>(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(length)));
  }
  std::uint64_t state = 0x9E3779B97F4A7C15ULL;
  const auto next = [&] {
    state ^= state << 13U;
    state ^= state >> 7U;
    state ^= state << 17U;
    return state;
  };
  for (int round = 0; round < 800; ++round) {
    auto bytes = valid;
    const auto flips = 1 + next() % 4;
    for (std::uint64_t i = 0; i < flips; ++i) {
      const auto at = static_cast<std::size_t>(next() % bytes.size());
      if (round % 5 == 0 && at + 4 <= bytes.size()) {
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), 4, std::uint8_t{0xFF});
      } else {
        bytes[at] ^= static_cast<std::uint8_t>(1U << (next() % 8));
      }
    }
    attempt(bytes);
  }
  std::cout << "  mutation sweep: " << opened << " opened, " << refused << " refused\n";
  // A canvas past the limits is "too large", not "damaged".
  builder::Image huge;
  huge.width = 400000;
  huge.height = 10;
  try {
    (void)patchy::xcf::DocumentIo::read(builder::write(huge));
    CHECK(false);
  } catch (const std::runtime_error& error) {
    CHECK(std::string(error.what()).find("too large") != std::string::npos);
  }
  // A layer claiming 2^31 pixels with no data behind it.
  builder::Image bomb;
  bomb.width = 16;
  bomb.height = 16;
  auto layer = pixel_layer("Bomb", builder::solid(1, 1, {0, 0, 0, 0}));
  layer.drawable.width = 65536;
  layer.drawable.height = 32768;
  layer.drawable.no_tiles = true;
  bomb.layers.push_back(layer);
  try {
    (void)patchy::xcf::DocumentIo::read(builder::write(bomb));
  } catch (const std::runtime_error&) {
  }
  // Not XCF at all, and CinePaint's XCF.
  for (const std::string& text : {std::string("hello world, not an image"), std::string("gimp xcf v100\0", 14)}) {
    try {
      (void)patchy::xcf::DocumentIo::read(std::vector<std::uint8_t>(text.begin(), text.end()));
      CHECK(false);
    } catch (const std::runtime_error&) {
    }
  }
  // Deep nesting: 200 groups, each in the previous one.
  builder::Image nested;
  nested.width = 4;
  nested.height = 4;
  std::vector<std::uint32_t> path;
  for (int i = 0; i < 200; ++i) {
    builder::Layer group;
    group.name = "G" + std::to_string(i);
    group.drawable = builder::solid(1, 1, {0, 0, 0, 0});
    group.properties.push_back(builder::prop_empty(builder::kGroupItem));
    path.push_back(0);
    if (i > 0) group.properties.push_back(builder::prop_item_path(path));
    nested.layers.push_back(group);
  }
  (void)patchy::xcf::DocumentIo::read(builder::write(nested));
}

// Float working planes sized from file data wrapped a 32-bit size_t (wasm32): the blur
// bake's RGBA copy of a padded layer (a 258144 x 96 layer blurred by std-dev 667 is
// 262144 x 4096, 2^32 floats) and the clip-to-backdrop alpha plane over the whole canvas
// (65536 x 65537). Both are refused as too large; kMaxBufferBytes32 and kMaxDecodePixels32
// model wasm32 on a 64-bit host.
void xcf_float_planes_refuse_32_bit_wraps() {
  namespace detail = patchy::xcf::detail;
  const auto refused = [](std::int64_t width, std::int64_t height, std::uint64_t channels, std::uint64_t max_bytes,
                          std::uint64_t max_pixels) {
    try {
      (void)detail::checked_float_plane(width, height, channels, max_bytes, max_pixels);
    } catch (const detail::SizeLimitError&) {
      return true;
    }
    return false;
  };
  CHECK(refused(262144, 4096, 4, patchy::kMaxBufferBytes32, patchy::kMaxDecodePixels32));
  CHECK(refused(65536, 65537, 1, patchy::kMaxBufferBytes32, patchy::kMaxDecodePixels32));
  CHECK(refused(300000, 300000, 1, patchy::kMaxBufferBytes, patchy::kMaxDecodePixels64));
  if constexpr (sizeof(std::size_t) >= 8) {
    CHECK(detail::checked_float_plane(65536, 65537, 1) == std::size_t{65536} * 65537U);
  } else {
    CHECK(refused(65536, 65537, 1, patchy::kMaxBufferBytes, patchy::kMaxDecodePixels));
    CHECK(refused(262144, 4096, 4, patchy::kMaxBufferBytes, patchy::kMaxDecodePixels));
  }
  CHECK(detail::checked_float_plane(1024, 768, 4, patchy::kMaxBufferBytes32, patchy::kMaxDecodePixels32) ==
        std::size_t{1024} * 768U * 4U);

  const auto too_large = [](const builder::Image& image) {
    try {
      (void)patchy::xcf::DocumentIo::read(builder::write(image));
    } catch (const std::runtime_error& error) {
      return std::string(error.what()).find("too large") != std::string::npos;
    }
    return false;
  };
  // The largest canvas the reader takes, with a clip-to-backdrop layer: its alpha plane
  // (9 x 10^10 pixels) passes even the 64-bit cap, so every build refuses it.
  builder::Image canvas;
  canvas.width = 300000;
  canvas.height = 300000;
  auto clip = pixel_layer("Clip", builder::solid(1, 1, {10, 20, 30, 255}));
  clip.properties.push_back(builder::prop_u32(builder::kCompositeMode, 2));
  canvas.layers.push_back(clip);
  CHECK(too_large(canvas));
  // On wasm32 a blur pad of 4500 around a 120000 x 1 layer (129000 x 9001, 2^30 pixels of
  // RGBA floats) is refused too. A 64-bit build would bake it (18 GB), so only wasm32 runs it.
  if constexpr (sizeof(std::size_t) < 8) {
    builder::Image blurred;
    blurred.version = 22;
    auto wide = pixel_layer("Wide", builder::solid(120000, 1, {200, 100, 50, 255}));
    wide.effects.push_back(builder::Effect{
        "Blur", "gegl:gaussian-blur",
        {filter_argument("std-dev-x", 3, f32_bytes(1500.0F)), filter_argument("clip-extent", 5, u32_bytes(0))}});
    blurred.layers.push_back(wide);
    CHECK(too_large(blurred));
  }
}

void xcf_registry_sniff_and_open_by_content() {
  const auto bytes = builder::write(structure_image(11, builder::Compression::Rle));
  for (const char* extension : {".xcf", ".xcfgz", ".xcfbz2", ".xcfxz"}) {
    const auto* handler = patchy::builtin_format_registry().find_by_extension(extension);
    CHECK(handler != nullptr && handler->identifier == "patchy.formats.xcf" && !handler->can_write());
  }
  const auto* handler = patchy::builtin_format_registry().find_by_extension(".xcf");
  CHECK(handler->sniff && handler->sniff(bytes));
  check_structure_document(handler->read(bytes).document);
  const auto sniffed = patchy::formats::sniff_openable_image_format(bytes);
  CHECK(sniffed.has_value() && sniffed->extension == "xcf");
  CHECK(patchy::formats::extensions_share_format("xcf", "XCF"));
}

void xcf_unicode_path_opens() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"xcf");
  const auto bytes = builder::write(structure_image(11, builder::Compression::Zlib));
  for (const auto stem : patchy::test::kUnicodePathStems) {
    const auto path = dir / patchy::test::unicode_path_piece(std::u8string(stem) + u8".xcf");
    {
      std::ofstream file(path, std::ios::binary);
      file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    check_structure_document(patchy::xcf::DocumentIo::read_file(path));
  }
}

// The committed GIMP-made files against GIMP's own renders of them (test-fixtures/xcf).
void xcf_committed_gimp_files_match_gimp_renders() {
  struct Entry {
    const char* name;
    double max_mean;
    int max_worst;
  };
  // Ceilings a little over the measured differences (docs/xcf.md, "Rendering against GIMP"):
  // what remains is GIMP compositing partly covered pixels in linear light.
  for (const auto& entry : {Entry{"compressed", 0.01, 1}, Entry{"plain-rgba", 0.01, 1}, Entry{"structure", 1.3, 70},
                            Entry{"modes", 4.2, 255}, Entry{"modes-legacy", 0.6, 60}, Entry{"groups", 2.9, 50},
                            Entry{"text", 2.0, 80}, Entry{"indexed", 0.01, 1}}) {
    const auto xcf_path = patchy::test::committed_format_fixture_path("xcf", std::string(entry.name) + ".xcf");
    const auto png_path = patchy::test::committed_format_fixture_path("xcf", std::string(entry.name) + ".png");
    const auto document = patchy::xcf::DocumentIo::read_file(xcf_path);
    const auto difference = compare_with_png(composite_rgba8(document), png_path);
    CHECK(difference.has_value());
    std::cout << "  " << entry.name << ": mean " << difference->mean << ", worst " << difference->worst << "\n";
    CHECK(difference->mean <= entry.max_mean && difference->worst <= entry.max_worst);
  }
}

// GIMP's fixture set (scripts/dev/xcf/make_xcf_fixtures.py): every file opens, and its
// composite is compared with GIMP's merge of the visible layers. The tolerances are the
// known differences in docs/xcf.md ("Rendering against GIMP").
void xcf_gimp_fixtures_match_gimp_renders_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf";
  patchy::test::skip_unless_exists(dir / "manifest.txt");
  patchy::set_deep_editing_override(true);
  std::size_t checked = 0;
  std::vector<std::string> failures;
  for (const auto& item : std::filesystem::directory_iterator(dir)) {
    const auto name = item.path().filename().string();
    if (name.find(".xcf") == std::string::npos) {
      continue;
    }
    const auto stem = name.substr(0, name.find(".xcf"));
    const auto png = dir / (stem + ".png");
    std::vector<std::string> notices;
    Document document;
    try {
      document = patchy::xcf::DocumentIo::read_file(item.path(), &notices);
    } catch (const std::exception& error) {
      failures.push_back(name + ": " + error.what());
      continue;
    }
    ++checked;
    if (!std::filesystem::exists(png)) {
      continue;
    }
    const auto composite = composite_rgba8(document);
    write_png_artifact("xcf-renders", stem, composite);
    const auto difference = compare_with_png(composite, png);
    if (!difference.has_value()) {
      failures.push_back(name + ": the render could not be compared");
      continue;
    }
    std::cout << "  " << std::left << std::setw(34) << name << " mean " << std::fixed << std::setprecision(2)
              << difference->mean << "  worst " << std::setw(3) << difference->worst << "  bad "
              << std::setprecision(4) << difference->bad_fraction << "  notices " << notices.size() << "\n";
    // The per-file ceilings: linear-light compositing and GIMP's own color models move
    // edges and the HSV/LCh tiles; anything past these is a real regression.
    // The "-alpha" mode files blend over a half-transparent backdrop, where GIMP's clip to
    // backdrop keeps the backdrop's coverage and Patchy's masks only approach it.
    const double max_mean = name.find("-alpha") != std::string::npos ? 16.0
                            : name.rfind("modes", 0) == 0          ? 5.0
                                                                   : 3.0;
    if (difference->mean > max_mean) {
      failures.push_back(name + ": mean difference " + std::to_string(difference->mean));
    }
  }
  patchy::set_deep_editing_override(std::nullopt);
  for (const auto& failure : failures) {
    std::cout << "  FAIL " << failure << "\n";
  }
  CHECK(checked > 0);
  CHECK(failures.empty());
}

// The public corpus (local-test-fixtures/xcf-corpus, sources in its README.txt): every file
// opens or is refused with a plain message, quickly; a PNG beside a file is its reference.
void xcf_corpus_opens_if_available() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-corpus";
  patchy::test::skip_unless_exists(dir / "README.txt");
  patchy::set_deep_editing_override(true);
  patchy::xcf::detail::set_trace_override(1);
  std::size_t opened = 0;
  std::size_t refused = 0;
  std::size_t compared_count = 0;
  std::size_t far_count = 0;
  for (const auto& item : std::filesystem::recursive_directory_iterator(dir)) {
    if (!item.is_regular_file()) {
      continue;
    }
    const auto name = item.path().filename().string();
    std::string lower;
    for (const char c : name) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    const bool xcf_name = lower.ends_with(".xcf") || lower.ends_with(".xcf.gz") || lower.ends_with(".xcf.bz2") ||
                          lower.ends_with(".xcf.xz") || lower.ends_with(".xcfgz") || lower.ends_with(".xcfbz2") ||
                          lower.ends_with(".xcfxz");
    if (!xcf_name) {
      continue;
    }
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::string> notices;
    std::string outcome;
    // lexically_relative: relative() goes through weakly_canonical, which fails under wasm NODERAWFS.
    auto relative = item.path().lexically_relative(dir).generic_string();
    std::string render_name;
    for (std::size_t i = 0; i < relative.size(); ++i) {
      render_name += relative[i] == '/' ? std::string("__") : std::string(1, relative[i]);
    }
    double read_ms = 0.0;
    try {
      const auto document = patchy::xcf::DocumentIo::read_file(item.path(), &notices);
      read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      ++opened;
      const auto reference = dir / "gimp-renders" / (render_name + ".png");
      std::string compared;
      if (std::filesystem::exists(reference)) {
        const auto composite = composite_rgba8(document);
        // The render goes to test-artifacts only when it is worth a look beside GIMP's:
        // a mean over one level, or no comparison at all. Encoding a PNG of every close
        // match (most of the corpus, the 3840 x 2606 splash screens among them) was a
        // large share of the walk.
        const auto difference = compare_with_png(composite, reference);
        if (!difference.has_value() || difference->mean > 1.0) {
          write_png_artifact("xcf-corpus-renders", render_name, composite);
        }
        if (difference.has_value()) {
          std::ostringstream text;
          text << std::fixed << std::setprecision(2) << " | vs GIMP mean " << difference->mean << " worst "
               << difference->worst << " bad " << std::setprecision(4) << difference->bad_fraction;
          compared = text.str();
          ++compared_count;
          if (difference->mean > 6.0) {
            ++far_count;
          }
        } else {
          compared = " | GIMP render size differs";
        }
      }
      std::size_t count = 0;
      std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          ++count;
          walk(layer.children());
        }
      };
      walk(document.layers());
      std::ostringstream text;
      text << document.width() << "x" << document.height() << " " << static_cast<int>(document.color_state().bit_depth)
           << "-bit, " << count << " layers, " << notices.size() << " notices";
      outcome = text.str() + compared;
    } catch (const std::exception& error) {
      ++refused;
      outcome = std::string("refused: ") + error.what();
    }
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "  " << std::left << std::setw(48) << name << " " << outcome << " (read " << std::fixed
              << std::setprecision(0) << read_ms << " ms, all " << ms << " ms)\n";
    for (const auto& notice : notices) {
      std::cout << "      - " << notice << "\n";
    }
  }
  patchy::set_deep_editing_override(std::nullopt);
  patchy::xcf::detail::set_trace_override(-1);
  std::cout << "  corpus: " << opened << " opened, " << refused << " refused, " << compared_count
            << " compared with GIMP, " << far_count << " with a mean difference over 6\n";
  CHECK(opened > 0);
}

// --- issue 487: Erase and Split layers --------------------------------------------------------

[[nodiscard]] std::vector<std::string> top_level_names(const Document& document) {
  std::vector<std::string> names;
  for (auto it = document.layers().rbegin(); it != document.layers().rend(); ++it) {
    names.push_back(it->name());
  }
  return names;
}

// The active layer GIMP saved can be one the import replaces (an Erase or Split layer):
// the file still opens, with a layer that exists active (issue 487, "test 4").
void xcf_active_erase_layer_still_opens() {
  for (const std::uint32_t mode : {58U, 60U}) {
    builder::Image image;
    image.width = 4;
    image.height = 4;
    auto eraser = pixel_layer("Eraser", builder::solid(4, 4, {0, 0, 0, 255}));
    eraser.properties.push_back(builder::prop_u32(builder::kMode, mode));
    eraser.properties.push_back(builder::prop_empty(builder::kActiveLayer));
    image.layers.push_back(eraser);
    image.layers.push_back(pixel_layer("Middle", builder::solid(4, 4, {10, 200, 30, 255})));
    image.layers.push_back(pixel_layer("Bottom", builder::solid(4, 4, {200, 10, 30, 255})));
    const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
    const auto active = document.active_layer_id();
    CHECK(active.has_value() && document.find_layer(*active) != nullptr);
  }
}

// GIMP draws the bottom visible layer of a stack as Normal whatever its mode, Erase and
// Split included (measured on GIMP 3.2): such a layer stays, as Normal.
void xcf_bottom_erase_layer_draws_as_normal() {
  builder::Image image;
  image.width = 4;
  image.height = 4;
  auto eraser = pixel_layer("Eraser", builder::solid(4, 4, {20, 220, 120, 128}));
  eraser.properties.push_back(builder::prop_u32(builder::kMode, 58));
  image.layers.push_back(eraser);
  auto hidden = pixel_layer("Hidden", builder::solid(4, 4, {200, 10, 30, 255}));
  hidden.properties.push_back(builder::prop_u32(builder::kVisible, 0));
  image.layers.push_back(hidden);
  const auto document = patchy::xcf::DocumentIo::read(builder::write(image));
  CHECK((top_level_names(document) == std::vector<std::string>{"Eraser", "Hidden"}));
  const auto* layer = find_named(document.layers(), "Eraser");
  CHECK(layer != nullptr && layer->blend_mode() == BlendMode::Normal && layer->visible());
  const auto composite = patchy::flatten_document_rgba8(document);
  const auto* px = composite.pixel(1, 1);
  CHECK(px[0] == 20 && px[1] == 220 && px[2] == 120 && std::abs(px[3] - 128) <= 1);
}

// philipzae's files from issue 487 (local-test-fixtures/xcf-issue-487, README.txt there):
// both open, the active layer exists, and the composite matches GIMP's render.
void xcf_issue_487_samples_open_like_gimp() {
  const auto dir = patchy::test::local_fixtures_root() / "xcf-issue-487";
  patchy::test::skip_unless_exists(dir / "README.txt");
  for (const std::string stem : {"0203 - layer blend modes - test 3", "0203 - layer blend modes - test 4"}) {
    std::vector<std::string> notices;
    Document document;
    try {
      document = patchy::xcf::DocumentIo::read_file(dir / (stem + ".xcf"), &notices);
    } catch (const std::exception& error) {
      std::cout << "  " << stem << ": " << error.what() << "\n";
      CHECK(false);
      continue;
    }
    const auto active = document.active_layer_id();
    CHECK(active.has_value() && document.find_layer(*active) != nullptr);
    const auto composite = composite_rgba8(document);
    write_png_artifact("xcf-issue-487", stem, composite);
    const auto difference = compare_with_png(composite, dir / "gimp-renders" / (stem + ".xcf.png"));
    CHECK(difference.has_value());
    if (difference.has_value()) {
      std::cout << "  " << stem << ": mean " << difference->mean << " worst " << difference->worst << "\n";
      // Dissolve's noise is Patchy's own, and Color Erase and Merge open as Normal.
      CHECK(difference->mean < 12.0);
    }
  }
}

// --- layer trees against GIMP ---------------------------------------------------------------

struct TreeItem {
  int depth{0};
  std::string kind;  // group, text or layer
  std::uint32_t mode{0};
  bool visible{true};
  int opacity{100};
  patchy::Rect bounds;
  bool mask{false};
  std::string name;
};

struct GimpTree {
  std::int32_t width{0};
  std::int32_t height{0};
  std::vector<TreeItem> items;
};

// A gimp-trees/*.tree.txt file (scripts/dev/xcf/dump_gimp_trees.py).
[[nodiscard]] std::optional<GimpTree> read_gimp_tree(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  std::string line;
  if (!std::getline(file, line) || !line.starts_with("image ")) {
    return std::nullopt;
  }
  GimpTree tree;
  std::istringstream header(line.substr(6));
  header >> tree.width >> tree.height;
  while (std::getline(file, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    std::vector<std::string> fields;
    std::size_t start = 0;
    for (int i = 0; i < 10; ++i) {
      const auto tab = line.find('\t', start);
      if (tab == std::string::npos) {
        return std::nullopt;
      }
      fields.push_back(line.substr(start, tab - start));
      start = tab + 1;
    }
    TreeItem item;
    item.depth = std::stoi(fields[0]);
    item.kind = fields[1];
    item.mode = static_cast<std::uint32_t>(std::stoul(fields[2]));
    item.visible = fields[3] == "1";
    item.opacity = std::stoi(fields[4]);
    item.bounds = patchy::Rect{std::stoi(fields[5]), std::stoi(fields[6]), std::stoi(fields[7]), std::stoi(fields[8])};
    item.mask = fields[9] == "1";
    item.name = line.substr(start);
    tree.items.push_back(item);
  }
  return tree;
}

// Patchy's tree in GIMP's order: top first, depth first.
void flatten_patchy_tree(const std::vector<patchy::Layer>& layers, int depth,
                         std::vector<std::pair<int, const patchy::Layer*>>& out) {
  for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
    out.emplace_back(depth, &*it);
    if (it->kind() == patchy::LayerKind::Group) {
      flatten_patchy_tree(it->children(), depth + 1, out);
    }
  }
}

// Whether Patchy's mode is what PROP_MODE `mode` maps to: the linear-light modes open in
// their plain form when the layer blends in another space (docs/xcf.md).
[[nodiscard]] bool mode_matches(std::uint32_t mode, bool group, BlendMode actual) {
  if (group && mode == 61) {
    return actual == BlendMode::PassThrough;
  }
  const auto& map = gimp_mode_map();
  const auto found = map.find(mode);
  const auto expected = found == map.end() ? BlendMode::Normal : found->second;
  if (actual == expected) {
    return true;
  }
  const std::map<BlendMode, BlendMode> plain{{BlendMode::LinearMultiply, BlendMode::Multiply},
                                             {BlendMode::LinearAddition, BlendMode::LinearDodge},
                                             {BlendMode::LinearSubtract, BlendMode::Subtract},
                                             {BlendMode::LinearDivide, BlendMode::Divide},
                                             {BlendMode::Multiply, BlendMode::LinearMultiply},
                                             {BlendMode::LinearDodge, BlendMode::LinearAddition},
                                             {BlendMode::Subtract, BlendMode::LinearSubtract},
                                             {BlendMode::Divide, BlendMode::LinearDivide}};
  const auto other = plain.find(expected);
  return other != plain.end() && other->second == actual;
}

// Compares one document with GIMP's tree; returns the differences (empty when they match).
[[nodiscard]] std::vector<std::string> compare_tree(const Document& document, const GimpTree& tree,
                                                    const std::vector<std::string>& notices) {
  std::vector<std::string> problems;
  if (document.width() != tree.width || document.height() != tree.height) {
    problems.push_back("canvas " + std::to_string(document.width()) + "x" + std::to_string(document.height()));
  }
  std::vector<std::pair<int, const patchy::Layer*>> mine;
  flatten_patchy_tree(document.layers(), 0, mine);
  const bool floating = std::any_of(notices.begin(), notices.end(), [](const std::string& notice) {
    return notice.find("floating selection opened") != std::string::npos;
  });
  const bool effects_applied = std::any_of(notices.begin(), notices.end(), [](const std::string& notice) {
    return notice.find("layer effects Patchy can reproduce") != std::string::npos;
  });
  std::size_t at = 0;
  bool skipped_floating = false;
  for (const auto& item : tree.items) {
    if (at < mine.size() && floating && !skipped_floating && mine[at].second->name() != item.name) {
      ++at;  // the floating selection, which GIMP's list leaves out
      skipped_floating = true;
    }
    if (at >= mine.size()) {
      problems.push_back("missing '" + item.name + "'");
      break;
    }
    const auto [depth, layer] = mine[at++];
    const std::string where = "'" + item.name + "'";
    if (layer->name() != item.name) {
      problems.push_back(where + " opened as '" + layer->name() + "'");
      break;  // the rest would only repeat the shift
    }
    const bool group = item.kind == "group";
    if (depth != item.depth || group != (layer->kind() == patchy::LayerKind::Group)) {
      problems.push_back(where + " depth or group differs");
      break;
    }
    if (layer->visible() != item.visible) {
      problems.push_back(where + " visibility");
    }
    if (std::abs(static_cast<int>(std::lround(layer->opacity() * 100.0F)) - item.opacity) > 1) {
      problems.push_back(where + " opacity " + std::to_string(layer->opacity()));
    }
    if (item.mode != 58 && item.mode != 60 && !mode_matches(item.mode, group, layer->blend_mode())) {
      problems.push_back(where + " mode " + std::to_string(item.mode) + " opened as " +
                         std::to_string(static_cast<int>(layer->blend_mode())));
    }
    if (item.mask && !layer->mask().has_value()) {
      problems.push_back(where + " lost its mask");
    }
    // A GIMP effect that grows the layer (Gaussian Blur with clip-extent off) grows Patchy's
    // pixels too (docs/xcf-layer-effects.md, "Layer effects").
    const auto& lb = layer->bounds();
    const bool grown = effects_applied && lb.x <= item.bounds.x && lb.y <= item.bounds.y &&
                       lb.x + lb.width >= item.bounds.x + item.bounds.width &&
                       lb.y + lb.height >= item.bounds.y + item.bounds.height;
    if (!group && layer->bounds() != item.bounds && !grown) {
      const auto& b = layer->bounds();
      problems.push_back(where + " bounds " + std::to_string(b.x) + "," + std::to_string(b.y) + " " +
                         std::to_string(b.width) + "x" + std::to_string(b.height));
    }
  }
  const std::size_t expected_count = at + (floating && !skipped_floating ? 1U : 0U);
  if (problems.empty() && expected_count != mine.size()) {
    problems.push_back(std::to_string(mine.size() - at) + " extra layers");
  }
  return problems;
}

// Every local .xcf with a GIMP tree beside it (gimp-trees/, from dump_gimp_trees.py) opens with
// GIMP's layer tree: the same layers, names, nesting, order, visibility, opacity, modes, masks
// and bounds. Files with a visible Erase or Split layer are listed and skipped: the import
// emulates those modes with groups (docs/xcf.md, "Blend modes").
void xcf_layer_trees_match_gimp_if_available() {
  const auto root = patchy::test::local_fixtures_root();
  std::vector<std::filesystem::path> dirs;
  for (const char* name : {"xcf", "xcf-corpus", "xcf-indexed", "xcf-metadata", "xcf-issue-487"}) {
    if (std::filesystem::exists(root / name / "gimp-trees")) {
      dirs.push_back(root / name);
    }
  }
  patchy::test::skip_unless_exists(dirs.empty() ? root / "xcf" / "gimp-trees" : dirs.front() / "gimp-trees");
  patchy::set_deep_editing_override(true);
  std::size_t compared = 0;
  std::size_t skipped = 0;
  std::vector<std::string> failures;
  for (const auto& dir : dirs) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
      if (!entry.is_regular_file()) {
        continue;
      }
      std::string lower = entry.path().filename().string();
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (!lower.ends_with(".xcf") && !lower.ends_with(".xcf.gz") && !lower.ends_with(".xcf.bz2") &&
          !lower.ends_with(".xcf.xz") && !lower.ends_with(".xcfgz") && !lower.ends_with(".xcfbz2") &&
          !lower.ends_with(".xcfxz")) {
        continue;
      }
      // The tree's name is the path under `dir` with "/" as "__" (dump_gimp_trees.py).
      const auto relative = entry.path().lexically_relative(dir).generic_string();
      std::string tree_name;
      for (const char c : relative) {
        tree_name += c == '/' ? std::string("__") : std::string(1, c);
      }
      const auto tree_path = dir / "gimp-trees" / (tree_name + ".tree.txt");
      if (!std::filesystem::exists(tree_path)) {
        continue;  // GIMP refuses it, or it was added after the dump
      }
      const auto& source = entry.path();
      const auto tree = read_gimp_tree(tree_path);
      const auto label = dir.filename().string() + "/" + relative;
      if (!tree.has_value()) {
        failures.push_back(label + ": unreadable tree");
        continue;
      }
      if (std::any_of(tree->items.begin(), tree->items.end(), [](const TreeItem& item) {
            return item.visible && (item.mode == 58 || item.mode == 60);
          })) {
        ++skipped;
        std::cout << "  skipped (Erase or Split groups): " << label << "\n";
        continue;
      }
      std::vector<std::string> notices;
      try {
        const auto document = patchy::xcf::DocumentIo::read_file(source, &notices);
        ++compared;
        for (const auto& problem : compare_tree(document, *tree, notices)) {
          failures.push_back(label + ": " + problem);
        }
      } catch (const std::exception& error) {
        failures.push_back(label + ": " + error.what());
      }
    }
  }
  patchy::set_deep_editing_override(std::nullopt);
  for (const auto& failure : failures) {
    std::cout << "  FAIL " << failure << "\n";
  }
  std::cout << "  trees: " << compared << " compared, " << skipped << " skipped, " << failures.size()
            << " differences\n";
  CHECK(compared > 0);
  CHECK(failures.empty());
}

// --- GIMP's metadata tag list (gimp-image-metadata, issue 450) ------------------------------

namespace md = patchy::metadata;

[[nodiscard]] std::vector<std::uint8_t> text_bytes(const std::string& text) {
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

[[nodiscard]] Document read_with_parasites(const std::vector<builder::Parasite>& parasites) {
  builder::Image image;
  image.version = 11;
  image.width = 8;
  image.height = 8;
  image.properties.push_back(builder::prop_parasites(parasites));
  image.layers.push_back(pixel_layer("Layer", builder::solid(8, 8, {9, 9, 9, 255})));
  return patchy::xcf::DocumentIo::read(builder::write(image));
}

[[nodiscard]] md::XmpPacket document_xmp(const Document& document) {
  const auto& xmp = document.file_info().xmp;
  if (!xmp) {
    return {};
  }
  return md::parse_xmp(*xmp).value_or(md::XmpPacket{});
}

[[nodiscard]] const md::XmpValue* xmp_field(const md::XmpValue& value, std::string_view ns, std::string_view name) {
  for (const auto& field : value.fields) {
    if (field.ns == ns && field.name == name) {
      return &field.value;
    }
  }
  return nullptr;
}

[[nodiscard]] std::string alt_text(const md::XmpValue* value) {
  return value != nullptr && value->kind == md::XmpValue::Kind::Alt && !value->items.empty() ? value->items[0].text
                                                                                              : std::string("?");
}

// GIMP's exiv2 text forms: lang-alt, repeated tags as array items, type="Bag" containers
// (empty ones dropped), struct and struct-array paths, base64 values, the stray top-level
// CreatorContactInfo fields, Exif rationals and GPS, IIM dates and times.
void xcf_gimp_image_metadata_tag_list_fills_file_info() {
  const std::string tags = R"(<?xml version='1.0' encoding='UTF-8'?>
<metadata>
  <tag name="Exif.Image.Artist">Ann</tag>
  <tag name="Exif.Image.ImageWidth">50</tag>
  <tag name="Exif.Image.XResolution">300/1</tag>
  <tag name="Exif.Photo.ExifVersion">48 50 51 48</tag>
  <tag name="Exif.Photo.UserComment">charset=Ascii hello</tag>
  <tag name="Exif.GPSInfo.GPSLatitudeRef">S</tag>
  <tag name="Exif.GPSInfo.GPSLatitude">79/1 23/1 11322/1000</tag>
  <tag name="Exif.Thumbnail.Compression">6</tag>
  <namespace prefix="dc" url="http://purl.org/dc/elements/1.1/"></namespace>
  <tag name="Xmp.dc.title">lang=&quot;x-default&quot; Title</tag>
  <tag name="Xmp.dc.subject">one</tag>
  <tag name="Xmp.dc.subject">two</tag>
  <tag name="Xmp.dc.creator">Ann</tag>
  <tag name="Xmp.photoshop.Headline" encoding="base64">SGVhZA==</tag>
  <tag name="Xmp.iptc.CiAdrCity">Stray</tag>
  <tag name="Xmp.iptc.CreatorContactInfo/Iptc4xmpCore:CiAdrCity">Brampton</tag>
  <tag name="Xmp.iptcExt.LocationShown">type=&quot;Bag&quot;</tag>
  <tag name="Xmp.iptcExt.ArtworkOrObject">type=&quot;Bag&quot;</tag>
  <tag name="Xmp.iptcExt.ArtworkOrObject[1]/iptcExt:AOTitle">lang=&quot;x-default&quot; Art</tag>
  <tag name="Xmp.xmpMM.History">type=&quot;Seq&quot;</tag>
  <tag name="Xmp.xmpMM.History[1]/stEvt:action">saved</tag>
  <tag name="Xmp.DICOM.PatientName">patient</tag>
  <tag name="Xmp.nowhere.Foo">dropped</tag>
  <tag name="Xmp.dc.rights[99999]">dropped</tag>
  <namespace prefix="DICOM" url="http://ns.adobe.com/DICOM/"/>
  <tag name="Iptc.Application2.City">city</tag>
  <tag name="Iptc.Application2.Keywords">k1</tag>
  <tag name="Iptc.Application2.Keywords">k2</tag>
  <tag name="Iptc.Application2.DateCreated">2026-10-26</tag>
  <tag name="Iptc.Application2.TimeCreated">12:56:05+03:00</tag>
</metadata>
)";
  auto with_nul = text_bytes(tags);
  with_nul.push_back(0);
  const auto document = read_with_parasites({{"gimp-image-metadata", with_nul}});
  const auto& info = document.file_info();
  CHECK(info.xmp && info.exif && info.iptc);

  const auto xmp = document_xmp(document);
  CHECK(xmp.text(md::xmp_ns::kDc, "title") == "Title");
  CHECK(xmp.items(md::xmp_ns::kDc, "subject") == std::vector<std::string>({"one", "two"}));
  const auto* creator = xmp.find(md::xmp_ns::kDc, "creator");
  CHECK(creator != nullptr && creator->value.kind == md::XmpValue::Kind::Seq && creator->value.items.size() == 1);
  CHECK(xmp.text(md::xmp_ns::kPhotoshop, "Headline") == "Head");
  CHECK(xmp.find(md::xmp_ns::kIptcCore, "CiAdrCity") == nullptr);
  CHECK(xmp.struct_field(md::xmp_ns::kIptcCore, "CreatorContactInfo", md::xmp_ns::kIptcCore, "CiAdrCity") ==
        "Brampton");
  CHECK(xmp.find(md::xmp_ns::kIptcExt, "LocationShown") == nullptr);
  const auto* artwork = xmp.find(md::xmp_ns::kIptcExt, "ArtworkOrObject");
  CHECK(artwork != nullptr && artwork->value.kind == md::XmpValue::Kind::Bag && artwork->value.items.size() == 1);
  if (artwork != nullptr && artwork->value.items.size() == 1) {
    CHECK(alt_text(xmp_field(artwork->value.items[0], md::xmp_ns::kIptcExt, "AOTitle")) == "Art");
  }
  const auto* history = xmp.find(md::xmp_ns::kXmpMM, "History");
  CHECK(history != nullptr && history->value.kind == md::XmpValue::Kind::Seq && history->value.items.size() == 1);
  CHECK(xmp.text("http://ns.adobe.com/DICOM/", "PatientName") == "patient");
  CHECK(xmp.find(md::xmp_ns::kDc, "rights") == nullptr);
  const std::string packet(info.xmp->begin(), info.xmp->end());
  CHECK(packet.find("DICOM:PatientName") != std::string::npos);
  CHECK(packet.find("dropped") == std::string::npos);

  const auto fields = md::read_fields(info);
  CHECK(fields.title == "Title" && fields.authors == std::vector<std::string>({"Ann"}));
  CHECK(fields.keywords == std::vector<std::string>({"one", "two"}));
  CHECK(fields.contact_city == "Brampton");
  CHECK(fields.city == "city");  // from the IIM: the XMP has no photoshop:City

  const auto exif = md::parse_tiff(*info.exif);
  CHECK(exif.has_value());
  if (exif) {
    CHECK(exif->big_endian);
    const auto* ifd0 = exif->find(md::IfdKind::Ifd0);
    CHECK(ifd0 != nullptr && ifd0->find(256) == nullptr);
    if (ifd0 != nullptr) {
      const auto* artist = ifd0->find(md::exif_tag::kArtist);
      CHECK(artist != nullptr && exif->string_value(*artist) == "Ann");
      const auto* resolution = ifd0->find(md::exif_tag::kXResolution);
      const std::pair<std::int64_t, std::int64_t> per_inch{300, 1};
      CHECK(resolution != nullptr && exif->rational_value(*resolution) == per_inch);
    }
    const auto* photo = exif->find(md::IfdKind::Exif);
    CHECK(photo != nullptr);
    if (photo != nullptr) {
      const auto* version = photo->find(md::exif_tag::kExifVersion);
      CHECK(version != nullptr && version->data == text_bytes("0230"));
      const auto* comment = photo->find(md::exif_tag::kUserComment);
      CHECK(comment != nullptr && comment->data == text_bytes(std::string("ASCII\0\0\0hello", 13)));
    }
    const auto latitude = md::gps_latitude(*exif);
    CHECK(latitude.has_value() && std::abs(*latitude + (79.0 + 23.0 / 60.0 + 11.322 / 3600.0)) < 1e-9);
    CHECK(exif->find(md::IfdKind::Ifd1) == nullptr);
  }

  const auto iim = md::parse_iim(*info.iptc);
  CHECK(iim.has_value());
  if (iim) {
    CHECK(iim->value(2, md::iim::kCity) == "city");
    CHECK(iim->values(2, md::iim::kKeywords) == std::vector<std::string>({"k1", "k2"}));
    CHECK(iim->value(2, md::iim::kDateCreated) == "20261026");
    CHECK(iim->value(2, md::iim::kTimeCreated) == "125605+0300");
  }
}

// The Created date keeps the Exif offset GIMP 3 writes beside DateTimeOriginal (issue 450).
void xcf_gimp_image_metadata_created_date_keeps_time_offset() {
  const std::string tags = R"(<metadata>
  <tag name="Exif.Image.DateTime">2026:10:26 13:12:12</tag>
  <tag name="Exif.Photo.DateTimeOriginal">2026:10:26 13:12:12</tag>
  <tag name="Exif.Photo.OffsetTime">+03:00</tag>
  <tag name="Exif.Photo.OffsetTimeOriginal">+03:00</tag>
  <tag name="Xmp.xmp.CreateDate">2026-10-26T13:12:12+03:00</tag>
  <tag name="Xmp.xmp.ModifyDate">2026-10-26T13:12:12+03:00</tag>
</metadata>)";
  const auto document = read_with_parasites({{"gimp-image-metadata", text_bytes(tags)}});
  const auto fields = md::read_fields(document.file_info());
  CHECK(fields.created == "2026-10-26T13:12:12+03:00");
  CHECK(fields.modified == "2026-10-26T13:12:12+03:00");
}

// Some GIMP 3 files keep XMP dates in the EXIF form, colons in the date
// (xcf-corpus gimpformats/layer_comp_modes.xcf, opengameart/radar.xcf, xcfpy/kirby.xcf).
// Photoshop opened a PSD saved with them with "This file contains file info data which
// cannot be read and has been ignored": the PSD writer saves them as ISO dates
// (docs/ps-compat.md). File Info keeps what the file said; the other blocks are untouched.
void xcf_gimp_image_metadata_exif_style_xmp_dates_save_as_iso_in_psd() {
  const std::string tags = R"(<metadata>
  <tag name="Exif.Image.DateTime">2025:10:05 22:24:52</tag>
  <tag name="Exif.Photo.DateTimeOriginal">2025:10:05 22:24:52</tag>
  <tag name="Exif.Photo.OffsetTimeOriginal">+01:00</tag>
  <tag name="Xmp.photoshop.DateCreated">2025:10:05T22:24:52+01:00</tag>
  <tag name="Xmp.xmp.CreateDate">2025:10:05T22:24:52+01:00</tag>
  <tag name="Xmp.xmp.MetadataDate">2025:10:05T22:24:52+01:00</tag>
  <tag name="Xmp.xmp.ModifyDate">2025:10:05T22:24:52+01:00</tag>
  <tag name="Xmp.dc.source">2025:10:05T22:24:52+01:00</tag>
  <tag name="Iptc.Application2.DateCreated">2025-10-05</tag>
  <tag name="Iptc.Application2.TimeCreated">22:24:52+01:00</tag>
</metadata>)";
  const auto document = read_with_parasites({{"gimp-image-metadata", text_bytes(tags)}});
  const auto& info = document.file_info();
  CHECK(info.xmp && info.exif && info.iptc);
  CHECK(document_xmp(document).text(md::xmp_ns::kXmp, "CreateDate") == "2025:10:05T22:24:52+01:00");

  for (const bool flat : {false, true}) {
    const auto reread = patchy::psd::DocumentIo::read(flat ? patchy::psd::DocumentIo::write_flat_rgb8(document)
                                                           : patchy::psd::DocumentIo::write_layered_rgb8(document));
    const auto xmp = document_xmp(reread);
    CHECK(xmp.text(md::xmp_ns::kPhotoshop, "DateCreated") == "2025-10-05T22:24:52+01:00");
    CHECK(xmp.text(md::xmp_ns::kXmp, "CreateDate") == "2025-10-05T22:24:52+01:00");
    CHECK(xmp.text(md::xmp_ns::kXmp, "MetadataDate") == "2025-10-05T22:24:52+01:00");
    CHECK(xmp.text(md::xmp_ns::kXmp, "ModifyDate") == "2025-10-05T22:24:52+01:00");
    CHECK(xmp.text(md::xmp_ns::kDc, "source") == "2025:10:05T22:24:52+01:00");  // not a date property
    CHECK(reread.file_info().xmp && reread.file_info().xmp->size() == info.xmp->size());
    CHECK(reread.file_info().exif && *reread.file_info().exif == *info.exif);
    CHECK(reread.file_info().iptc && *reread.file_info().iptc == *info.iptc);
  }
}

// gimp-metadata (XMP) and exif-data keep precedence; the tag list only fills what they
// lack. A damaged tag list is ignored and the comment still arrives.
void xcf_gimp_image_metadata_fills_only_gaps_and_survives_damage() {
  md::XmpPacket packet;
  packet.set_lang_alt(md::xmp_ns::kDc, "title", "From packet");
  auto xmp_parasite = text_bytes("GIMP_XMP_1" + md::serialize_xmp(packet, 0));
  md::TiffStream stream;
  stream.set_ascii(md::IfdKind::Ifd0, md::exif_tag::kArtist, "Exif block");
  auto exif_parasite = text_bytes(std::string("Exif\0\0", 6));
  const auto tiff = md::write_tiff(stream);
  exif_parasite.insert(exif_parasite.end(), tiff.begin(), tiff.end());
  const std::string tags = R"(<metadata>
  <tag name="Exif.Image.Artist">Tag list</tag>
  <tag name="Xmp.dc.title">lang=&quot;x-default&quot; Tag list</tag>
  <tag name="Xmp.photoshop.City">Filled</tag>
</metadata>)";
  const auto document = read_with_parasites(
      {{"gimp-metadata", xmp_parasite}, {"exif-data", exif_parasite}, {"gimp-image-metadata", text_bytes(tags)}});
  const auto fields = md::read_fields(document.file_info());
  CHECK(fields.title == "From packet");
  CHECK(fields.city == "Filled");
  CHECK(fields.authors == std::vector<std::string>({"Exif block"}));

  for (const auto& damaged :
       {std::string("<metadata><tag name=\"Xmp.dc.title\">lang="), std::string("not xml at all"), std::string(),
        std::string("<other><tag name=\"Xmp.dc.title\">x</tag></other>"),
        std::string("<metadata><tag name=\"Xmp.dc.title[1]/dc:x[2]\">y</tag><tag>no name</tag>"
                    "<tag name=\"Exif.Photo.ExposureTime\">1/0 x</tag><tag name=\"Exif.GPSInfo.GPSVersionID\">2 999"
                    "</tag><tag name=\"Iptc.Envelope.CharacterSet\">x</tag></metadata>")}) {
    const auto opened = read_with_parasites(
        {{"gimp-comment", text_bytes(std::string("A comment\0", 10))}, {"gimp-image-metadata", text_bytes(damaged)}});
    const auto& info = opened.file_info();
    CHECK(info.text.size() == 1 && info.text[0].value == "A comment");
    CHECK(!info.exif && !info.iptc);
  }
}

// File Info's Application (#450): a file that names no creator gets the first XMP history
// softwareAgent, else "GIMP"; an xmp:CreatorTool or EXIF Software the file has is kept, and
// the value survives a PSD save as xmp:CreatorTool.
void xcf_metadata_application_names_gimp() {
  const std::string history = R"(<metadata>
  <tag name="Xmp.xmpMM.History">type=&quot;Seq&quot;</tag>
  <tag name="Xmp.xmpMM.History[1]/stEvt:action">saved</tag>
  <tag name="Xmp.xmpMM.History[1]/stEvt:softwareAgent">GIMP 3.2.6 (Linux)</tag>
  <tag name="Xmp.xmpMM.History[2]/stEvt:action">saved</tag>
  <tag name="Xmp.xmpMM.History[2]/stEvt:softwareAgent">GIMP 3.4.0 (Windows)</tag>
</metadata>)";
  const auto from_history = read_with_parasites({{"gimp-image-metadata", text_bytes(history)}});
  CHECK(document_xmp(from_history).text(md::xmp_ns::kXmp, "CreatorTool") == "GIMP 3.2.6 (Linux)");
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(from_history));
  CHECK(document_xmp(reread).text(md::xmp_ns::kXmp, "CreatorTool") == "GIMP 3.2.6 (Linux)");

  const auto bare = read_with_parasites({{"gimp-comment", text_bytes(std::string("Created with GIMP\0", 17))}});
  CHECK(md::read_fields(bare.file_info()).creator_tool == "GIMP");
  CHECK(md::read_fields(read_with_parasites({}).file_info()).creator_tool == "GIMP");

  md::XmpPacket packet;
  packet.set_simple(md::xmp_ns::kXmp, "CreatorTool", "Other Editor 2.0");
  const auto own = read_with_parasites({{"gimp-metadata", text_bytes("GIMP_XMP_1" + md::serialize_xmp(packet, 0))},
                                        {"gimp-image-metadata", text_bytes(history)}});
  CHECK(document_xmp(own).text(md::xmp_ns::kXmp, "CreatorTool") == "Other Editor 2.0");

  md::TiffStream stream;
  stream.set_ascii(md::IfdKind::Ifd0, md::exif_tag::kSoftware, "GIMP 2.10.38");
  auto exif_parasite = text_bytes(std::string("Exif\0\0", 6));
  const auto tiff = md::write_tiff(stream);
  exif_parasite.insert(exif_parasite.end(), tiff.begin(), tiff.end());
  const auto exif = read_with_parasites({{"exif-data", exif_parasite}});
  CHECK(md::read_fields(exif.file_info()).creator_tool == "GIMP 2.10.38");
  CHECK(!exif.file_info().xmp);
}

// philipzae's GIMP 3.2 samples from issue 450 (local-test-fixtures/xcf-metadata, README.txt
// there). Each also goes through a PSD save and read: File Info must show the same fields,
// and the PSD lands in test-artifacts/xcf-metadata for scripts/dev/photoshop-open-check.ps1.
[[nodiscard]] Document open_metadata_sample(const std::string& name) {
  const auto path = patchy::test::local_fixtures_root() / "xcf-metadata" / (name + ".xcf");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::xcf::DocumentIo::read_file(path);
  CHECK(document.file_info().source_format == "XCF");
  const auto psd = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto out = std::filesystem::path("test-artifacts") / "xcf-metadata";
  std::filesystem::create_directories(out);
  std::ofstream(out / (name + ".psd"), std::ios::binary)
      .write(reinterpret_cast<const char*>(psd.data()), static_cast<std::streamsize>(psd.size()));
  const auto reread = patchy::psd::DocumentIo::read(psd);
  CHECK(md::read_fields(reread.file_info()) == md::read_fields(document.file_info()));
  CHECK(static_cast<bool>(reread.file_info().exif) == static_cast<bool>(document.file_info().exif));
  CHECK(static_cast<bool>(reread.file_info().iptc) == static_cast<bool>(document.file_info().iptc));
  CHECK(reread.file_info().text.size() == document.file_info().text.size());
  return document;
}

void xcf_metadata_sample_comment() {
  const auto document = open_metadata_sample("comment");
  const auto& info = document.file_info();
  CHECK(info.text.size() == 1 && info.text[0].kind == patchy::FileInfoTextKind::Comment &&
        info.text[0].value == "Created by Yousuf");
  const auto fields = md::read_fields(info);
  CHECK(fields.created.starts_with("2026-10-26T13:12:12"));  // EXIF DateTimeOriginal wins (MWG)
  CHECK(fields.date_created == "2026-10-26T13:12:12+03:00");
  CHECK(fields.creator_tool == "GIMP");  // no XMP, no EXIF Software
  CHECK(info.exif && info.iptc);
}

void xcf_metadata_sample_description() {
  const auto document = open_metadata_sample("description");
  const auto fields = md::read_fields(document.file_info());
  CHECK(fields.title == "Meta data test");
  CHECK(fields.description == "Description of what this document is");
  CHECK(fields.creator_tool == "GIMP 3.2.6 (Linux)");  // the XMP history's softwareAgent
  CHECK(fields.authors.size() == 1 && fields.authors[0].starts_with("Author's name"));
  CHECK(fields.author_title == "Author's title");
  CHECK(fields.description_writer == "Description writer, Yousuf");
  CHECK(fields.keywords == std::vector<std::string>({"keywords, 1, 2, 3, 4 5"}));
  CHECK(fields.rating == 3);
  CHECK(fields.copyright_status == md::CopyrightStatus::Copyrighted);
  CHECK(fields.copyright_notice == "(c) 2025");
  CHECK(fields.copyright_url == "https://www.github.com/");
  const auto exif = md::parse_tiff(*document.file_info().exif);
  const auto* ifd0 = exif ? exif->find(md::IfdKind::Ifd0) : nullptr;
  const auto* description = ifd0 != nullptr ? ifd0->find(md::exif_tag::kImageDescription) : nullptr;
  CHECK(description != nullptr && exif->string_value(*description) == "Description of what this document is");
  const auto iim = md::parse_iim(*document.file_info().iptc);
  CHECK(iim && iim->value(2, md::iim::kCaption) == "Description of what this document is" &&
        iim->value(2, md::iim::kObjectName) == "Meta data test");
}

void xcf_metadata_sample_iptc() {
  const auto document = open_metadata_sample("iptc");
  const auto fields = md::read_fields(document.file_info());
  CHECK(fields.headline == "headline");
  CHECK(fields.city == "city" && fields.state == "state/province" && fields.country == "country");
  CHECK(fields.country_code == "country iso-code" && fields.sublocation == "sublocation");
  CHECK(fields.credit == "credit line" && fields.source == "source" && fields.instructions == "instructions");
  CHECK(fields.transmission_reference == "job identifier" && fields.usage_terms == "usage terms");
  CHECK(fields.intellectual_genre == "intellectual genre");
  CHECK(fields.scene == std::vector<std::string>({"iptc scene code"}));
  CHECK(fields.subject_code == std::vector<std::string>({"iptc subject code"}));
  CHECK(fields.contact_address == "5 Don Mills Road" && fields.contact_city == "Brampton");
  CHECK(fields.contact_region == "Ontario" && fields.contact_postal_code == "M2J 2D5");
  CHECK(fields.contact_country == "Canada" && fields.contact_phone == "+1(416)521-4521");
  CHECK(fields.contact_email == "microsoft@github.com" && fields.contact_url == "www.github.com");
  const auto xmp = document_xmp(document);
  CHECK(xmp.text(md::xmp_ns::kPhotoshop, "Urgency") == "5");
  CHECK(xmp.find(md::xmp_ns::kIptcCore, "CiAdrCity") == nullptr);
}

void xcf_metadata_sample_iptc_extension() {
  const auto document = open_metadata_sample("iptc-extension");
  const auto xmp = document_xmp(document);
  CHECK(xmp.items(md::xmp_ns::kIptcExt, "PersonInImage") == std::vector<std::string>({"person shown"}));
  CHECK(xmp.text(md::xmp_ns::kIptcExt, "Event") == "event");
  CHECK(xmp.text(md::xmp_ns::kIptcExt, "DigitalSourceType") ==
        "http://cv.iptc.org/newscodes/digitalsourcetype/digitalCapture");
  // #500 follow-up: digitalCapture opens no AI Generation page; GIMP's GPS placeholder (an
  // altitude of 0 without a position) and its "+03" history zone display cleanly.
  CHECK(!md::summarize_ai_generation(document.file_info()).present());
  const auto rows = md::describe_file_info(document.file_info(), {});
  CHECK(std::none_of(rows.begin(), rows.end(), [](const auto& row) { return row.group == "EXIF GPS"; }));
  const auto history = md::summarize_edit_history(document.file_info());
  CHECK(!history.events.empty() && history.events.back().when.size() > 6 &&
        history.events.back().when.substr(history.events.back().when.size() - 6) == "+03:00");
  const auto* shown = xmp.find(md::xmp_ns::kIptcExt, "LocationShown");
  CHECK(shown != nullptr && shown->value.kind == md::XmpValue::Kind::Bag && shown->value.items.size() == 2);
  if (shown != nullptr && shown->value.items.size() == 2) {
    const auto* city = xmp_field(shown->value.items[1], md::xmp_ns::kIptcExt, "City");
    CHECK(city != nullptr && city->text == "city 2");
  }
  const auto* artwork = xmp.find(md::xmp_ns::kIptcExt, "ArtworkOrObject");
  CHECK(artwork != nullptr && artwork->value.items.size() == 1);
  if (artwork != nullptr && artwork->value.items.size() == 1) {
    CHECK(alt_text(xmp_field(artwork->value.items[0], md::xmp_ns::kIptcExt, "AOTitle")) == "title 1");
  }
  const auto* licensor = xmp.find(md::xmp_ns::kPlus, "Licensor");
  CHECK(licensor != nullptr && licensor->value.items.size() == 1);
  if (licensor != nullptr && licensor->value.items.size() == 1) {
    const auto* name = xmp_field(licensor->value.items[0], md::xmp_ns::kPlus, "LicensorName");
    CHECK(name != nullptr && name->text == "licensor name");
  }
  const auto iim = md::parse_iim(*document.file_info().iptc);
  CHECK(iim && iim->value(2, md::iim::kSublocation) == "sublocation");
}

void xcf_metadata_sample_categories() {
  const auto document = open_metadata_sample("categories");
  const auto xmp = document_xmp(document);
  CHECK(xmp.text(md::xmp_ns::kPhotoshop, "Category") == "category: animal");
  CHECK(xmp.items(md::xmp_ns::kPhotoshop, "SupplementalCategories") ==
        std::vector<std::string>({"supplemental category: dog"}));
  const auto iim = md::parse_iim(*document.file_info().iptc);
  CHECK(iim && iim->value(2, md::iim::kCategory) == "category: animal" &&
        iim->value(2, 20) == "supplemental category: dog");
}

void xcf_metadata_sample_gps() {
  const auto document = open_metadata_sample("gps");
  const auto exif = md::parse_tiff(*document.file_info().exif);
  CHECK(exif.has_value());
  if (exif) {
    const auto latitude = md::gps_latitude(*exif);
    const auto longitude = md::gps_longitude(*exif);
    const auto altitude = md::gps_altitude(*exif);
    CHECK(latitude && std::abs(*latitude - (79.0 + 23.0 / 60.0 + 11.322 / 3600.0)) < 1e-9);
    CHECK(longitude && std::abs(*longitude - (43.0 + 44.0 / 60.0 + 25.091 / 3600.0)) < 1e-9);
    CHECK(altitude && std::abs(*altitude - 100.0) < 1e-9);
  }
}

void xcf_metadata_sample_dicom() {
  const auto document = open_metadata_sample("dicom");
  const auto xmp = document_xmp(document);
  constexpr std::string_view kDicom = "http://ns.adobe.com/DICOM/";
  CHECK(xmp.text(kDicom, "PatientName") == "patient");
  CHECK(xmp.text(kDicom, "StudyDescription") == "study description");
  CHECK(xmp.text(kDicom, "EquipmentManufacturer") == "equipment manufacturer");
  const std::string packet(document.file_info().xmp->begin(), document.file_info().xmp->end());
  CHECK(packet.find("DICOM:PatientName") != std::string::npos);
}

}  // namespace

std::vector<patchy::test::TestCase> xcf_tests() {
  return {
      {"blend_math_gimp_grain_modes_match_gimp_renders", blend_math_gimp_grain_modes_match_gimp_renders},
      {"blend_math_gimp_color_modes_match_gimp_renders", blend_math_gimp_color_modes_match_gimp_renders},
      {"psd_saves_gimp_blend_modes_as_normal", psd_saves_gimp_blend_modes_as_normal},
      {"xcf_reads_layers_groups_masks_and_properties", xcf_reads_layers_groups_masks_and_properties},
      {"xcf_reads_every_tile_compression_and_pointer_size", xcf_reads_every_tile_compression_and_pointer_size},
      {"xcf_reads_every_precision", xcf_reads_every_precision},
      {"xcf_historical_deep_tiles_keep_color_and_mask_samples", xcf_historical_deep_tiles_keep_color_and_mask_samples},
      {"xcf_float_blends_keep_precision_when_the_mode_allows_it", xcf_float_blends_keep_precision_when_the_mode_allows_it},
      {"xcf_link_layers_use_cached_pixels_with_either_property_length", xcf_link_layers_use_cached_pixels_with_either_property_length},
      {"xcf_reads_gray_and_indexed_images", xcf_reads_gray_and_indexed_images},
      {"xcf_indexed_samples_attach_their_colormap", xcf_indexed_samples_attach_their_colormap},
      {"xcf_maps_every_gimp_layer_mode", xcf_maps_every_gimp_layer_mode},
      {"xcf_text_parasites_parse_gimp_2_and_3_forms", xcf_text_parasites_parse_gimp_2_and_3_forms},
      {"xcf_text_layers_open_as_editable_text_over_gimps_raster", xcf_text_layers_open_as_editable_text_over_gimps_raster},
      {"xcf_painted_text_layers_keep_gimps_text", xcf_painted_text_layers_keep_gimps_text},
      {"xcf_issue_551_painted_text_layer_keeps_its_text_if_available",
       xcf_issue_551_painted_text_layer_keeps_its_text_if_available},
      {"xcf_text_parasite_reads_hsv_colors_span_fonts_and_outlines", xcf_text_parasite_reads_hsv_colors_span_fonts_and_outlines},
      {"xcf_text_layers_keep_gimp_styling_and_outlines", xcf_text_layers_keep_gimp_styling_and_outlines},
      {"xcf_issue_508_509_samples_open_as_text_if_available", xcf_issue_508_509_samples_open_as_text_if_available},
      {"xcf_floating_selection_opens_above_its_layer", xcf_floating_selection_opens_above_its_layer},
      {"xcf_reads_channels_selection_paths_guides_and_metadata", xcf_reads_channels_selection_paths_guides_and_metadata},
      {"xcf_gimp_image_metadata_tag_list_fills_file_info", xcf_gimp_image_metadata_tag_list_fills_file_info},
      {"xcf_gimp_image_metadata_created_date_keeps_time_offset", xcf_gimp_image_metadata_created_date_keeps_time_offset},
      {"xcf_gimp_image_metadata_exif_style_xmp_dates_save_as_iso_in_psd",
       xcf_gimp_image_metadata_exif_style_xmp_dates_save_as_iso_in_psd},
      {"xcf_gimp_image_metadata_fills_only_gaps_and_survives_damage", xcf_gimp_image_metadata_fills_only_gaps_and_survives_damage},
      {"xcf_metadata_application_names_gimp", xcf_metadata_application_names_gimp},
      {"xcf_metadata_sample_comment", xcf_metadata_sample_comment},
      {"xcf_metadata_sample_description", xcf_metadata_sample_description},
      {"xcf_metadata_sample_iptc", xcf_metadata_sample_iptc},
      {"xcf_metadata_sample_iptc_extension", xcf_metadata_sample_iptc_extension},
      {"xcf_metadata_sample_categories", xcf_metadata_sample_categories},
      {"xcf_metadata_sample_gps", xcf_metadata_sample_gps},
      {"xcf_metadata_sample_dicom", xcf_metadata_sample_dicom},
      {"xcf_layer_effects_bake_or_become_styles", xcf_layer_effects_bake_or_become_styles},
      {"xcf_normal_and_replace_effects_use_image_selection_and_distinct_alpha",
       xcf_normal_and_replace_effects_use_image_selection_and_distinct_alpha},
      {"xcf_effect_selection_larger_than_canvas_keeps_its_pixel_coordinates",
       xcf_effect_selection_larger_than_canvas_keeps_its_pixel_coordinates},
      {"xcf_curves_use_saved_samples_in_channel_order_and_keep_alpha_separate",
       xcf_curves_use_saved_samples_in_channel_order_and_keep_alpha_separate},
      {"xcf_pixel_graphs_mix_referenced_branches_and_reject_unhandled_nodes",
       xcf_pixel_graphs_mix_referenced_branches_and_reject_unhandled_nodes},
      {"xcf_effect_runner_gets_gegl_arguments_and_mixes_by_opacity",
       xcf_effect_runner_gets_gegl_arguments_and_mixes_by_opacity},
      {"xcf_drop_shadow_keeps_color_mode_and_opacity", xcf_drop_shadow_keeps_color_mode_and_opacity},
      {"xcf_drop_shadow_issue_507_matches_gimp_if_available", xcf_drop_shadow_issue_507_matches_gimp_if_available},
      {"xcf_effect_fixtures_match_gimp_if_available", xcf_effect_fixtures_match_gimp_if_available},
      {"xcf_unwraps_gzip_bzip2_and_xz", xcf_unwraps_gzip_bzip2_and_xz},
      {"xcf_hostile_input_never_crashes", xcf_hostile_input_never_crashes},
      {"xcf_float_planes_refuse_32_bit_wraps", xcf_float_planes_refuse_32_bit_wraps},
      {"xcf_registry_sniff_and_open_by_content", xcf_registry_sniff_and_open_by_content},
      {"xcf_unicode_path_opens", xcf_unicode_path_opens},
      {"xcf_committed_gimp_files_match_gimp_renders", xcf_committed_gimp_files_match_gimp_renders},
      {"xcf_gimp_fixtures_match_gimp_renders_if_available", xcf_gimp_fixtures_match_gimp_renders_if_available},
      {"xcf_corpus_opens_if_available", xcf_corpus_opens_if_available},
      {"xcf_active_erase_layer_still_opens", xcf_active_erase_layer_still_opens},
      {"xcf_bottom_erase_layer_draws_as_normal", xcf_bottom_erase_layer_draws_as_normal},
      {"xcf_issue_487_samples_open_like_gimp", xcf_issue_487_samples_open_like_gimp},
      {"xcf_layer_trees_match_gimp_if_available", xcf_layer_trees_match_gimp_if_available},
      {"xcf_alpha_less_bottom_layer_keeps_only_gimps_locks", xcf_alpha_less_bottom_layer_keeps_only_gimps_locks},
      {"xcf_issue_547_bottom_layer_has_no_locks_if_available", xcf_issue_547_bottom_layer_has_no_locks_if_available},
      {"xcf_vector_layers_open_as_shape_layers", xcf_vector_layers_open_as_shape_layers},
      {"xcf_vector_layers_match_gimp_renders", xcf_vector_layers_match_gimp_renders},
      {"xcf_vector_layers_open_as_live_shapes", xcf_vector_layers_open_as_live_shapes},
      {"xcf_gimp_shape_layers_open_as_live_shapes", xcf_gimp_shape_layers_open_as_live_shapes},
      {"xcf_gimp_dash_presets_map_to_shape_appearance_presets", xcf_gimp_dash_presets_map_to_shape_appearance_presets},
  };
}
