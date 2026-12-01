// Krita .kra reader (docs/kra.md): LZF, the tile format, the layer tree and its mapping,
// the Unicode path, hostile input, and the files Krita itself writes (local fixtures and a
// local corpus of openly licensed files, skipped when absent).

#include "color/color_management.hpp"
#include "color/rgb_profiles.hpp"
#include "core/adjustment_layer.hpp"
#include "core/blend_math.hpp"
#include "core/blend_math_deep.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/krita_blend_modes.hpp"
#include "core/document_channel.hpp"
#include "core/pixel_depth.hpp"
#include "formats/document_flatten.hpp"
#include "formats/format_registry.hpp"
#include "formats/image_open_diagnosis.hpp"
#include "formats/kra_document_io.hpp"
#include "formats/kra_internal.hpp"
#include "formats/miniz/miniz.h"
#include "formats/ora_document_io.hpp"
#include "formats/stb/stb_image.h"
#include "support/decode_budget.hpp"
#include "psd/asl_io.hpp"
#include "psd/psd_document_io.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace std::string_view_literals;
namespace kra = patchy::kra;
using patchy::BitDepth;
using patchy::BlendMode;
using patchy::Document;
using patchy::Layer;
using patchy::LayerKind;
using patchy::PixelBuffer;
using patchy::PixelFormat;
using patchy::Rect;

class DeepEditingScope {
public:
  explicit DeepEditingScope(bool enabled) { patchy::set_deep_editing_override(enabled); }
  ~DeepEditingScope() { patchy::set_deep_editing_override(std::nullopt); }
  DeepEditingScope(const DeepEditingScope&) = delete;
  DeepEditingScope& operator=(const DeepEditingScope&) = delete;
};

const Layer* find_named(const std::vector<Layer>& layers, std::string_view name) {
  for (const auto& layer : layers) {
    if (layer.name() == name) {
      return &layer;
    }
    if (const auto* child = find_named(layer.children(), name); child != nullptr) {
      return child;
    }
  }
  return nullptr;
}

Rect rect_of(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height) {
  return Rect{x, y, width, height};
}

bool notices_mention(const std::vector<std::string>& notices, std::string_view text) {
  return std::any_of(notices.begin(), notices.end(),
                     [text](const std::string& notice) { return notice.find(text) != std::string::npos; });
}

std::vector<std::uint8_t> bytes_of(std::string_view text) {
  return {text.begin(), text.end()};
}

// An LZF encoder for the tests: literal runs, and back references at distance 1 for runs of
// three or more equal bytes (the published stream format, nothing Krita-specific).
std::vector<std::uint8_t> lzf_compress_runs(const std::vector<std::uint8_t>& data) {
  std::vector<std::uint8_t> out;
  std::vector<std::uint8_t> literal;
  const auto flush = [&] {
    for (std::size_t at = 0; at < literal.size(); at += 32) {
      const auto count = std::min<std::size_t>(32, literal.size() - at);
      out.push_back(static_cast<std::uint8_t>(count - 1));
      out.insert(out.end(), literal.begin() + static_cast<std::ptrdiff_t>(at),
                 literal.begin() + static_cast<std::ptrdiff_t>(at + count));
    }
    literal.clear();
  };
  std::size_t i = 0;
  while (i < data.size()) {
    std::size_t run = 1;
    while (i + run < data.size() && data[i + run] == data[i]) {
      ++run;
    }
    if (run < 4) {
      literal.insert(literal.end(), data.begin() + static_cast<std::ptrdiff_t>(i),
                     data.begin() + static_cast<std::ptrdiff_t>(i + run));
      i += run;
      continue;
    }
    literal.push_back(data[i]);
    flush();
    auto remaining = run - 1;
    while (remaining >= 3) {
      const auto length = std::min<std::size_t>(remaining, 264);
      const auto code = length - 2;
      if (code < 7) {
        out.push_back(static_cast<std::uint8_t>(code << 5U));
      } else {
        out.push_back(0xE0);
        out.push_back(static_cast<std::uint8_t>(code - 7));
      }
      out.push_back(0);  // distance 1
      remaining -= length;
    }
    i += run - remaining;
  }
  flush();
  return out;
}

// One tile: interleaved pixels (Krita's channel order) of a 64 x 64 tile at (x, y).
struct Tile {
  std::int32_t x{0};
  std::int32_t y{0};
  std::vector<std::uint8_t> pixels;
  bool stored{false};  // written uncompressed (flag 0) instead of LZF
};

// A tile file as Krita writes it: the text header, then per tile its record line, the
// compression flag and the planar samples (LZF, or stored for a tile marked so).
std::vector<std::uint8_t> tile_file(int pixel_bytes, const std::vector<Tile>& tiles) {
  std::string header = "VERSION 2\nTILEWIDTH 64\nTILEHEIGHT 64\nPIXELSIZE " + std::to_string(pixel_bytes) +
                       "\nDATA " + std::to_string(tiles.size()) + "\n";
  std::vector<std::uint8_t> out(header.begin(), header.end());
  for (const auto& tile : tiles) {
    std::vector<std::uint8_t> planar(tile.pixels.size());
    const std::size_t count = 64U * 64U;
    for (std::size_t p = 0; p < count; ++p) {
      for (std::size_t b = 0; b < static_cast<std::size_t>(pixel_bytes); ++b) {
        planar[b * count + p] = tile.pixels[p * static_cast<std::size_t>(pixel_bytes) + b];
      }
    }
    std::vector<std::uint8_t> payload;
    if (!tile.stored) {
      payload.push_back(1);
      const auto packed = lzf_compress_runs(planar);
      payload.insert(payload.end(), packed.begin(), packed.end());
    } else {
      payload.push_back(0);
      payload.insert(payload.end(), planar.begin(), planar.end());
    }
    const auto line = std::to_string(tile.x) + "," + std::to_string(tile.y) + ",LZF," + std::to_string(payload.size()) + "\n";
    out.insert(out.end(), line.begin(), line.end());
    out.insert(out.end(), payload.begin(), payload.end());
  }
  return out;
}

// A 64 x 64 BGRA tile whose pixel (x, y) is (b, g, r, a) from `pixel`.
template <typename Fn>
std::vector<std::uint8_t> bgra_tile(Fn pixel) {
  std::vector<std::uint8_t> out(64U * 64U * 4U);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const auto px = pixel(x, y);
      std::copy(px.begin(), px.end(), out.begin() + (y * 64 + x) * 4);
    }
  }
  return out;
}

constexpr std::string_view kSyntheticMaindoc = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE DOC PUBLIC '-//KDE//DTD krita 2.0//EN' 'http://www.calligra.org/DTD/krita-2.0.dtd'>
<DOC xmlns="http://www.calligra.org/DTD/krita" syntaxVersion="2.0" editor="Krita" kritaVersion="5.3.2">
 <IMAGE colorspacename="RGBA" x-res="150" y-res="150" name="Doc" width="100" height="80" mime="application/x-kra">
  <layers>
   <layer name="Unknown op" nodetype="paintlayer" filename="layer6" compositeop="freeze" opacity="255" visible="1" x="0" y="0" colorspacename="RGBA">
    <masks>
     <mask name="Saved" nodetype="selectionmask" filename="mask8" x="0" y="0" visible="1"/>
    </masks>
   </layer>
   <layer name="Group" nodetype="grouplayer" passthrough="0" filename="layer2" compositeop="screen" opacity="200" visible="1" x="0" y="0" collapsed="1" colorlabel="2">
    <layers>
     <layer name="Clipped" nodetype="paintlayer" filename="layer4" compositeop="multiply" opacity="128" visible="0" channelflags="1110" x="5" y="-3" colorspacename="RGBA"/>
     <layer name="Base" nodetype="paintlayer" filename="layer3" compositeop="normal" opacity="255" visible="1" locked="1" channellockflags="1110" x="0" y="0" colorspacename="RGBA">
      <masks>
       <mask name="Mask" nodetype="transparencymask" filename="mask5" x="0" y="0" visible="1"/>
      </masks>
     </layer>
    </layers>
   </layer>
   <layer name="Through" nodetype="grouplayer" passthrough="1" filename="layer7" compositeop="multiply" opacity="255" visible="1" x="0" y="0">
    <layers/>
   </layer>
   <layer name="Escape" nodetype="paintlayer" filename="../evil" compositeop="normal" opacity="255" visible="1" x="0" y="0" colorspacename="RGBA"/>
   <layer name="Background" nodetype="paintlayer" filename="layer1" compositeop="normal" opacity="255" visible="1" x="0" y="0" colorspacename="RGBA"/>
  </layers>
  <guides>
   <horizontalGuides type="array"><item_0 value="12" type="value"/></horizontalGuides>
   <verticalGuides type="array"><item_0 value="24" type="value"/><item_1 value="-4.8" type="value"/></verticalGuides>
  </guides>
 </IMAGE>
</DOC>
)";

std::vector<patchy::ora::detail::ZipEntry> synthetic_entries() {
  std::vector<patchy::ora::detail::ZipEntry> entries;
  entries.push_back({"mimetype", bytes_of("application/x-krita"), false});
  entries.push_back({"maindoc.xml", bytes_of(kSyntheticMaindoc), true});
  // Background: no tiles, a white default pixel.
  entries.push_back({"Doc/layers/layer1", tile_file(4, {}), true});
  entries.push_back({"Doc/layers/layer1.defaultpixel", {255, 255, 255, 255}, false});
  // Base: one stored tile at (0, 0) and one LZF tile at (64, 0); blue-green-red-alpha bytes.
  entries.push_back({"Doc/layers/layer3",
                     tile_file(4, {{0, 0,
                                    bgra_tile([](int x, int y) {
                                      return std::array<std::uint8_t, 4>{static_cast<std::uint8_t>(x * 4), 10,
                                                                         static_cast<std::uint8_t>(y * 4), 255};
                                    }),
                                    true},
                                   {64, 0, bgra_tile([](int, int) {
                                      return std::array<std::uint8_t, 4>{200, 100, 50, 128};
                                    })}}),
                     true});
  entries.push_back({"Doc/layers/layer4",
                     tile_file(4, {{0, 0, bgra_tile([](int, int) { return std::array<std::uint8_t, 4>{0, 0, 255, 255}; })}}),
                     true});
  // The transparency mask: the left half selected.
  {
    std::vector<std::uint8_t> mask(64U * 64U);
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        mask[static_cast<std::size_t>(y * 64 + x)] = x < 32 ? 255 : 0;
      }
    }
    entries.push_back({"Doc/layers/mask5.pixelselection", tile_file(1, {{0, 0, mask}}), true});
    entries.push_back({"Doc/layers/mask5.pixelselection.defaultpixel", {0}, false});
  }
  entries.push_back({"Doc/layers/mask8.pixelselection",
                     tile_file(1, {{0, 0, std::vector<std::uint8_t>(64U * 64U, 255)}}), true});
  entries.push_back({"Doc/layers/layer6",
                     tile_file(4, {{0, 0, bgra_tile([](int, int) { return std::array<std::uint8_t, 4>{1, 2, 3, 4}; })}}),
                     true});
  return entries;
}

std::vector<std::uint8_t> synthetic_file() {
  return patchy::ora::detail::zip_archive(synthetic_entries());
}

void kra_reads_hex_and_default_gradient_fills_as_editable_paints() {
  auto entries = synthetic_entries();
  std::string xml(kSyntheticMaindoc);
  xml.insert(xml.find("<layer name=\"Unknown op\""),
             R"(<layer name="Hex fill" nodetype="generatorlayer" filename="fill" generatorname="color"
                 compositeop="normal" opacity="255" visible="1" x="0" y="0"/>
                <layer name="Ramp" nodetype="generatorlayer" filename="ramp" generatorname="gradient"
                 compositeop="normal" opacity="255" visible="1" x="0" y="0"/>)");
  entries[1].data = bytes_of(xml);
  entries.push_back({"Doc/layers/fill.filterconfig",
                     bytes_of(R"(<params version="1"><param type="internal" name="color">#Cc3e17</param></params>)"),
                     true});
  entries.push_back({"Doc/layers/ramp.filterconfig", bytes_of(R"(<params version="1"/>)"), true});
  const auto document = kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries));
  const auto check_fill = [](const Document& doc) {
    const auto* layer = find_named(doc.layers(), "Hex fill");
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    const auto& fill = layer->vector_shape()->fill;
    CHECK(fill.kind == patchy::VectorFillKind::Solid);
    CHECK((fill.color == patchy::RgbColor{204, 62, 23}));
    const auto* ramp = find_named(doc.layers(), "Ramp");
    CHECK(ramp != nullptr && ramp->vector_shape() != nullptr);
    const auto& paint = ramp->vector_shape()->fill;
    CHECK(paint.kind == patchy::VectorFillKind::Gradient && paint.gradient.color_stops.size() == 2);
    CHECK(paint.gradient.smoothness == 0 && !paint.gradient.align_with_layer && paint.gradient.angle_degrees == 0);
    CHECK((paint.gradient.color_stops.back().color == patchy::RgbColor{255, 255, 255}));
  };
  check_fill(document);
  check_fill(patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document)));
  CHECK(!kra::detail::fill_from_generator({"gradient", 1, {{"unknown", "3"}}}).has_value());
  CHECK(!kra::detail::fill_from_generator({"gradient", 0, {}}).has_value());
  CHECK(!kra::detail::fill_from_generator({"color", 1, {{"color", "#FFCC1?"}}}).has_value());
}

// A vector layer's lines bring their SVG markers along (GitHub #760), through the one-shape
// shortcut's group branch and the layer id renumbering.
void kra_vector_layer_lines_keep_their_markers() {
  auto entries = synthetic_entries();
  std::string xml(kSyntheticMaindoc);
  xml.insert(xml.find("<layer name=\"Unknown op\""),
             R"(<layer name="Arrows" nodetype="shapelayer" filename="arrows" compositeop="normal" opacity="255"
                 visible="1" x="0" y="0"/>)");
  entries[1].data = bytes_of(xml);
  entries.push_back({"Doc/layers/arrows.shapelayer/content.svg",
                     bytes_of(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="48pt" height="38.4pt"
 viewBox="0 0 48 38.4"><defs><marker id="tip" markerUnits="userSpaceOnUse" markerWidth="4.8" markerHeight="4.8"
 refY="2.4" orient="auto"><path d="M0 0L4.8 2.4L0 4.8Z" fill="#d92323"/></marker></defs>
 <path id="arrow" d="M4.8 19.2H24" fill="none" stroke="#000000" stroke-width="0.48" marker-end="url(#tip)"/></svg>)svg"),
                     true});
  const auto document = kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries));
  const auto* arrows = find_named(document.layers(), "Arrows");
  CHECK(arrows != nullptr && arrows->kind() == patchy::LayerKind::Group && arrows->children().size() == 1);
  const auto& arrow = arrows->children()[0];
  CHECK(arrow.kind() == patchy::LayerKind::Group && arrow.children().size() == 2);
  const auto& head = arrow.children()[1];
  CHECK(head.name() == "End Marker" && document.find_layer(head.id()) == &head);
  // 48 points are the canvas's 100 pixels: the tip is 10 pixels past the line's end.
  const auto box = head.vector_shape()->path.bounds();
  CHECK(box.has_value() && std::abs(box->left - 50.0) < 1e-6 && std::abs(box->right - 60.0) < 1e-6);
  CHECK(std::abs(box->top - 35.0) < 1e-6 && std::abs(box->bottom - 45.0) < 1e-6);
}

void kra_reads_linked_style_angles_and_preserves_psd_linkage() {
  const auto open = [](float first, float second, bool linked) {
    std::array<patchy::psd::AslStyle, 3> styles;
    for (std::size_t i = 0; i < styles.size(); ++i) {
      auto& style = styles[i];
      style.id = style.name = "style" + std::to_string(i);
      patchy::LayerDropShadow shadow;
      shadow.enabled = true;
      shadow.use_global_light = i != 1 || linked;
      shadow.angle_degrees = i == 0 ? first : i == 1 ? second : 15.0F;
      style.style.drop_shadows.push_back(shadow);
    }
    // The third style is in the library but no layer uses it.
    auto entries = synthetic_entries();
    std::string xml(kSyntheticMaindoc);
    xml.insert(xml.find("name=\"Base\""), "layerstyle=\"style0\" ");
    xml.insert(xml.find("name=\"Unknown op\""), "layerstyle=\"style1\" ");
    entries[1].data = bytes_of(xml);
    entries.push_back({"Doc/annotations/PSD Resource Block: 1037", {0, 0, 0, 90}, false});
    entries.push_back({"Doc/annotations/layerstyles.asl", patchy::psd::write_asl(styles, {}), false});
    return kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries));
  };
  auto document = open(-38, 322, true);  // same direction in two representations
  CHECK(document.metadata().global_light.angle == -38);
  const auto check_shadow = [](const Document& doc, int angle) {
    const auto* layer = find_named(doc.layers(), "Base");
    CHECK(layer != nullptr && layer->layer_style().drop_shadows.size() == 1);
    const auto& shadow = layer->layer_style().drop_shadows.front();
    CHECK(shadow.use_global_light && shadow.angle_degrees == static_cast<float>(angle));
  };
  check_shadow(document, -38);
  document.set_global_light({72, 30});
  const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(reopened.metadata().global_light.angle == 72);
  check_shadow(reopened, 72);
  CHECK(open(30, -38, true).metadata().global_light.angle == 90);  // conflicting linked angles
  CHECK(open(30, -38, false).metadata().global_light.angle == 30);  // unlinked local angle
}

void kra_pixelize_aligns_rectangular_cells_with_the_document() {
  const kra::detail::FilterConfig filter{"pixelize", 1, {{"pixelWidth", "3"}, {"pixelHeight", "2"}}};
  for (const auto depth : {BitDepth::UInt8, BitDepth::UInt16, BitDepth::Float32}) {
    PixelBuffer pixels(5, 3, patchy::with_bit_depth(PixelFormat::rgba8(), depth));
    const auto domain = patchy::deep_domain_for(depth);
    const float green = depth == BitDepth::Float32 ? -63.75F : 0.0F;
    const float blue = depth == BitDepth::Float32 ? 510.0F : 0.0F;
    for (int y = 0; y < 3; ++y) {
      for (int x = 0; x < 5; ++x) {
        const std::array<float, 4> rgba{x == 2 ? 255.0F : static_cast<float>(30 * x + 6 * y), green, blue,
                                        x == 2 ? 0.0F : 255.0F};
        patchy::store_rgba_row(pixels, y, x, 1, domain, rgba);
      }
    }
    CHECK(kra::detail::apply_krita_filter(filter, pixels, {-1, 1, 5, 3}));
    const auto check = [&](int x, int y, float red, float alpha) {
      std::array<float, 4> rgba{};
      patchy::load_rgba_row(pixels, y, x, 1, domain, rgba);
      CHECK(std::abs(rgba[0] - red) < 0.01F && std::abs(rgba[3] - alpha) < 0.01F);
      CHECK(std::abs(rgba[1] - green) < 0.01F && std::abs(rgba[2] - blue) < 0.01F);
    };
    // Source rect x=-1..3, y=1..3. The middle column is transparent and its
    // hidden RGB must not tint either block. The first row is a partial cell.
    check(0, 0, 0, 255);
    check(1, 0, 60, 170);
    check(3, 2, 69, 170);
    check(4, 1, 129, 255);
  }
}

void kra_lzf_decompresses_literals_and_back_references() {
  // "abc", then a back reference of 6 at distance 3, then a long run (an extra length byte).
  const std::vector<std::uint8_t> packed = {0x02, 'a', 'b', 'c', 0x80, 0x02, 0x00, 'z', 0xE0, 11, 0x00};
  std::vector<std::uint8_t> out(9 + 1 + 20);
  CHECK(kra::detail::lzf_decompress(packed, out));
  CHECK(std::string(out.begin(), out.begin() + 9) == "abcabcabc");
  CHECK(std::all_of(out.begin() + 9, out.end(), [](std::uint8_t ch) { return ch == 'z'; }));
  // Too short an output, a reference before the start, and a cut stream all fail.
  std::vector<std::uint8_t> short_out(8);
  CHECK(!kra::detail::lzf_decompress(packed, short_out));
  const std::vector<std::uint8_t> before_start = {0x00, 'a', 0x20, 0x05};
  std::vector<std::uint8_t> four(4);
  CHECK(!kra::detail::lzf_decompress(before_start, four));
  const std::vector<std::uint8_t> cut = {0x05, 'a', 'b'};
  CHECK(!kra::detail::lzf_decompress(cut, four));
  // The test encoder round-trips through the decoder.
  std::vector<std::uint8_t> data(5000);
  for (std::size_t i = 0; i < data.size(); ++i) {
    data[i] = static_cast<std::uint8_t>((i / 300) % 2 == 0 ? 7 : i * 13);
  }
  std::vector<std::uint8_t> back(data.size());
  CHECK(kra::detail::lzf_decompress(lzf_compress_runs(data), back));
  CHECK(back == data);
}

void kra_reader_maps_the_layer_tree() {
  std::vector<std::string> notices;
  const auto read = kra::DocumentIo::read(synthetic_file(), &notices);
  CHECK(read.width() == 100 && read.height() == 80);
  CHECK(read.color_state().bit_depth == BitDepth::UInt8);
  CHECK(std::abs(read.print_settings().horizontal_ppi - 150.0) < 1e-9);
  // Bottom first: Background, Escape, Through, Group [Base, Clipped], Unknown op.
  CHECK(read.layers().size() == 5U);
  const auto& background = read.layers()[0];
  CHECK(background.name() == "Background");
  // A white default pixel and no tiles: the layer covers the canvas.
  CHECK(background.bounds() == rect_of(0, 0, 100, 80));
  CHECK(background.pixels().pixel(99, 79)[0] == 255 && background.pixels().pixel(99, 79)[3] == 255);
  CHECK(read.layers()[1].name() == "Escape" && read.layers()[1].pixels().empty());
  CHECK(read.layers()[2].name() == "Through" && read.layers()[2].blend_mode() == BlendMode::PassThrough);
  const auto& group = read.layers()[3];
  CHECK(group.kind() == LayerKind::Group && group.blend_mode() == BlendMode::Screen);
  CHECK(std::abs(group.opacity() - 200.0F / 255.0F) < 1e-6F);
  CHECK(group.color_label() == patchy::kLayerColorGreen);
  CHECK(group.children().size() == 2U);
  const auto& base = group.children()[0];
  CHECK(base.name() == "Base" && base.bounds() == rect_of(0, 0, 128, 64));
  CHECK(base.lock_flags() == patchy::kLayerLockAll);
  // Krita's blue-green-red order becomes red-green-blue.
  const auto* px = base.pixels().pixel(5, 7);
  CHECK(px[0] == 28 && px[1] == 10 && px[2] == 20 && px[3] == 255);
  const auto* lzf = base.pixels().pixel(100, 3);
  CHECK(lzf[0] == 50 && lzf[1] == 100 && lzf[2] == 200 && lzf[3] == 128);
  CHECK(base.mask().has_value());
  if (base.mask().has_value()) {
    const auto& mask = *base.mask();
    CHECK(mask.bounds == rect_of(0, 0, 64, 64) && mask.default_color == 0);
    CHECK(mask.pixels.pixel(10, 10)[0] == 255 && mask.pixels.pixel(40, 10)[0] == 0);
  }
  const auto& clipped = group.children()[1];
  CHECK(clipped.name() == "Clipped" && clipped.clipped() && !clipped.visible());
  CHECK(clipped.blend_mode() == BlendMode::Multiply);
  CHECK(clipped.bounds() == rect_of(5, -3, 64, 64));
  CHECK(read.layers()[4].blend_mode() == BlendMode::Normal);
  CHECK(notices_mention(notices, "Unknown op (freeze)"));
  // The selection mask is a saved selection: an alpha channel, white where selected.
  CHECK(read.channels().size() == 1U);
  if (!read.channels().empty()) {
    const auto& channel = read.channels().front();
    CHECK(channel.name() == "Unknown op Saved" && channel.kind() == patchy::DocumentChannelKind::Alpha);
    CHECK(channel.pixels().pixel(5, 5)[0] == 255 && channel.pixels().pixel(90, 70)[0] == 0);
  }
  // Guides are stored in points: 12 pt at 150 ppi is 25 px.
  CHECK(read.guides().size() == 3U);
  CHECK(read.guides()[0].orientation == patchy::GuideOrientation::Horizontal && read.guides()[0].position_32 == 25 * 32);
  CHECK(read.guides()[1].orientation == patchy::GuideOrientation::Vertical && read.guides()[1].position_32 == 50 * 32);
  CHECK(read.guides()[2].position_32 == -10 * 32);
}

void kra_sniff_and_registry_recognize_krita_files() {
  const auto bytes = synthetic_file();
  CHECK(kra::sniff(bytes));
  CHECK(!patchy::ora::sniff(bytes));
  CHECK(!kra::sniff(bytes_of("PK\x03\x04 a zip header but no Krita mimetype at all, padding padding")));
  const auto* handler = patchy::builtin_format_registry().find_by_extension(".kra");
  CHECK(handler != nullptr && handler->identifier == "patchy.formats.kra" && !handler->can_write());
  CHECK(patchy::builtin_format_registry().find_by_extension(".krz") == handler);
  const auto sniffed = patchy::formats::sniff_openable_image_format(bytes);
  CHECK(sniffed.has_value() && sniffed->extension == "kra");
  CHECK(handler != nullptr && handler->read(bytes).document.layers().size() == 5U);
}

void kra_unicode_path_reads() {
  // Every new file-reading entry point gets a Unicode-path test (AGENTS.md).
  const auto dir = patchy::test::unicode_artifact_dir(u8"kra");
  std::filesystem::create_directories(dir);
  const auto path = dir / patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem).concat(".kra");
  const auto bytes = synthetic_file();
  {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  const auto read = kra::DocumentIo::read_file(path);
  CHECK(read.layers().size() == 5U && find_named(read.layers(), "Base") != nullptr);
  // A file layer beside the document, also under a Unicode name, loads from the file's folder.
  const auto entries = synthetic_entries();
  std::string maindoc(kSyntheticMaindoc);
  const std::string file_layer_name = std::string(reinterpret_cast<const char*>(patchy::test::kUnicodeCombinedStem.data()),
                                                  patchy::test::kUnicodeCombinedStem.size()) +
                                      "-ref.png";
  const auto at = maindoc.find("   <layer name=\"Background\"");
  maindoc.insert(at, "   <layer name=\"File\" nodetype=\"filelayer\" filename=\"layer9\" source=\"" + file_layer_name +
                         "\" compositeop=\"normal\" opacity=\"255\" visible=\"1\" x=\"7\" y=\"9\"/>\n");
  auto with_file = entries;
  with_file[1].data = bytes_of(maindoc);
  PixelBuffer reference(3, 2, PixelFormat::rgba8());
  reference.clear(0);
  reference.pixel(1, 1)[0] = 200;
  reference.pixel(1, 1)[3] = 255;
  const auto png = patchy::ora::detail::encode_png(reference);
  {
    std::ofstream out(dir / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(file_layer_name.data()), file_layer_name.size())), std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  }
  const auto container = patchy::ora::detail::zip_archive(with_file);
  const auto document_path = dir / "file-layer.kra";
  {
    std::ofstream out(document_path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(container.data()), static_cast<std::streamsize>(container.size()));
  }
  std::vector<std::string> notices;
  const auto with_layer = kra::DocumentIo::read_file(document_path, &notices);
  const auto* file_layer = find_named(with_layer.layers(), "File");
  CHECK(file_layer != nullptr && file_layer->bounds() == rect_of(7, 9, 3, 2));
  CHECK(file_layer != nullptr && file_layer->pixels().pixel(1, 1)[0] == 200);
  CHECK(notices_mention(notices, "File layers were loaded"));
  // Without the folder (bytes only) the layer opens empty with a notice.
  notices.clear();
  const auto bytes_only = kra::DocumentIo::read(container, &notices);
  const auto* empty_file = find_named(bytes_only.layers(), "File");
  CHECK(empty_file != nullptr && empty_file->pixels().empty());
  CHECK(notices_mention(notices, "File layers whose file was not found"));
}

// A file layer naming a network server is not read unless the caller allows that server
// (docs/kra.md, "File layers"): the layer opens empty and the server is reported once, or
// named in a notice when the caller takes no list. A device path is never read or reported.
void kra_file_layer_on_a_network_server_needs_permission() {
  std::string maindoc(kSyntheticMaindoc);
  const auto at = maindoc.find("   <layer name=\"Background\"");
  maindoc.insert(at,
                 "   <layer name=\"Net\" nodetype=\"filelayer\" filename=\"layer9\" "
                 "source=\"//Patchy-Blocked-Host/share/ref.png\" compositeop=\"normal\" opacity=\"255\" "
                 "visible=\"1\" x=\"0\" y=\"0\"/>\n"
                 "   <layer name=\"Net2\" nodetype=\"filelayer\" filename=\"layer10\" "
                 "source=\"\\\\patchy-blocked-host\\share\\other.png\" compositeop=\"normal\" opacity=\"255\" "
                 "visible=\"1\" x=\"0\" y=\"0\"/>\n"
                 "   <layer name=\"Device\" nodetype=\"filelayer\" filename=\"layer11\" "
                 "source=\"\\\\.\\pipe\\patchy-test\" compositeop=\"normal\" opacity=\"255\" visible=\"1\" "
                 "x=\"0\" y=\"0\"/>\n");
  auto entries = synthetic_entries();
  entries[1].data = bytes_of(maindoc);
  const auto container = patchy::ora::detail::zip_archive(entries);
  // Relative: under Node (the wasm suite) current_path() throws because getcwd fails.
  const auto folder = std::filesystem::path("test-artifacts");

  std::vector<std::string> asked;
  std::vector<std::string> blocked;
  std::vector<std::string> notices;
  const auto refuse = [&asked](const std::string& server) {
    asked.push_back(server);
    return false;
  };
  const auto document = kra::DocumentIo::read(container, &notices, folder, refuse, &blocked);
  for (const auto* name : {"Net", "Net2", "Device"}) {
    const auto* layer = find_named(document.layers(), name);
    CHECK(layer != nullptr && layer->pixels().empty());
  }
  CHECK(blocked == std::vector<std::string>{"patchy-blocked-host"});
  CHECK(!asked.empty() && std::all_of(asked.begin(), asked.end(),
                                      [](const std::string& server) { return server == "patchy-blocked-host"; }));
  CHECK(!notices_mention(notices, "network server"));

  notices.clear();
  (void)kra::DocumentIo::read(container, &notices, folder);
  CHECK(notices_mention(notices, "File layers on a network server"));
  CHECK(notices_mention(notices, "Net (//Patchy-Blocked-Host/share/ref.png)"));
}

void kra_reader_refuses_hostile_and_broken_files() {
  const auto good = synthetic_file();
  const auto expect_throw = [](const std::vector<std::uint8_t>& bytes) {
    bool threw = false;
    try {
      (void)kra::DocumentIo::read(bytes);
    } catch (const std::exception&) {
      threw = true;
    }
    CHECK(threw);
  };
  expect_throw(bytes_of("not a zip"));
  expect_throw(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(good.size() / 2)));
  {
    auto entries = synthetic_entries();
    entries[0].data = bytes_of("image/openraster");
    expect_throw(patchy::ora::detail::zip_archive(entries));
  }
  {
    auto entries = synthetic_entries();
    entries[1].data = bytes_of("<DOC><IMAGE width=\"0\" height=\"5\"/></DOC>");
    expect_throw(patchy::ora::detail::zip_archive(entries));
  }
  {
    // Damaged tile data opens the layer empty with a notice; huge claims are refused.
    auto entries = synthetic_entries();
    for (auto& entry : entries) {
      if (entry.name == "Doc/layers/layer3") {
        entry.data.resize(entry.data.size() - 40);
      }
      if (entry.name == "Doc/layers/layer4") {
        entry.data = bytes_of("VERSION 2\nTILEWIDTH 64\nTILEHEIGHT 64\nPIXELSIZE 4\nDATA 3\n0,0,LZF,4\n\x01\x00\x00\x00"sv);
      }
      if (entry.name == "Doc/layers/layer6") {
        entry.data = bytes_of("VERSION 2\nTILEWIDTH 64\nTILEHEIGHT 64\nPIXELSIZE 4\nDATA 1\n9999999,0,LZF,2\n\x01\x00"sv);
      }
    }
    std::vector<std::string> notices;
    const auto read = kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries), &notices);
    CHECK(find_named(read.layers(), "Base")->pixels().empty());
    CHECK(find_named(read.layers(), "Clipped")->pixels().empty());
    CHECK(find_named(read.layers(), "Unknown op")->pixels().empty());
    CHECK(notices_mention(notices, "could not be read"));
  }
  {
    // A tile count past the pixel budget refuses the file before anything is allocated.
    auto entries = synthetic_entries();
    entries[4].data = bytes_of("VERSION 2\nTILEWIDTH 64\nTILEHEIGHT 64\nPIXELSIZE 4\nDATA 999999999\n");
    expect_throw(patchy::ora::detail::zip_archive(entries));
  }
  // Truncations and byte flips never crash: they open or throw.
  for (std::size_t cut = 0; cut < good.size(); cut += std::max<std::size_t>(1, good.size() / 97)) {
    try {
      (void)kra::DocumentIo::read(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
    } catch (const std::exception&) {
    }
  }
  for (std::size_t at = 0; at < good.size(); at += 7) {
    auto bytes = good;
    bytes[at] = static_cast<std::uint8_t>(bytes[at] ^ 0x5A);
    try {
      (void)kra::DocumentIo::read(bytes);
    } catch (const std::exception&) {
    }
  }
  // The same mutations on the stored tile file itself (no zip checksum in the way).
  auto entries = synthetic_entries();
  const auto tile_index = 4U;  // layer3 (two tiles, one stored, one LZF)
  const auto original = entries[tile_index].data;
  for (std::size_t at = 0; at < original.size(); at += 3) {
    entries[tile_index].data = original;
    entries[tile_index].data[at] = static_cast<std::uint8_t>(entries[tile_index].data[at] ^ 0xA5);
    try {
      (void)kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries));
    } catch (const std::exception&) {
    }
  }
}

// ---------------------------------------------------------------------------------------
// Krita's own files.

struct Difference {
  double mean{0.0};
  int worst{0};
  bool compared{false};
};

std::optional<PixelBuffer> decode_png(const std::vector<std::uint8_t>& png) {
  int width = 0;
  int height = 0;
  int components = 0;
  stbi_uc* data = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &width, &height, &components, 4);
  if (data == nullptr) {
    return std::nullopt;
  }
  PixelBuffer out(width, height, PixelFormat::rgba8());
  std::memcpy(out.data().data(), data, static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
  stbi_image_free(data);
  return out;
}

// The open path's profile step (docs/rgb-profiles.md), so a file in another RGB profile
// compares in sRGB like Krita's merged image.
void convert_like_open(Document& document) {
  if (patchy::rgb_profile_needs_conversion(document.color_state().embedded_icc_profile)) {
    (void)patchy::convert_document_rgb_profile(document, {}, patchy::RenderingIntent::RelativeColorimetric, true);
  }
}

// Mean and worst difference in 8-bit units on premultiplied RGBA, so the color of fully
// transparent pixels does not count.
Difference compare_with(const PixelBuffer& ours, const PixelBuffer& theirs) {
  Difference result;
  if (ours.width() != theirs.width() || ours.height() != theirs.height()) {
    return result;
  }
  const auto a = ours.data();
  const auto b = theirs.data();
  double total = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto pixel = i / 4U * 4U;
    const int pa = a[i] * (i % 4 == 3 ? 255 : a[pixel + 3]) / 255;
    const int pb = b[i] * (i % 4 == 3 ? 255 : b[pixel + 3]) / 255;
    total += std::abs(pa - pb);
    result.worst = std::max(result.worst, std::abs(pa - pb));
  }
  result.mean = total / static_cast<double>(a.size());
  result.compared = true;
  return result;
}

// Krita's own render, mergedimage.png inside the file.
std::optional<PixelBuffer> merged_image(const std::vector<std::uint8_t>& kra_bytes) {
  mz_zip_archive zip{};
  if (mz_zip_reader_init_mem(&zip, kra_bytes.data(), kra_bytes.size(), 0) == MZ_FALSE) {
    return std::nullopt;
  }
  std::size_t size = 0;
  void* data = mz_zip_reader_extract_file_to_heap(&zip, "mergedimage.png", &size, 0);
  mz_zip_reader_end(&zip);
  if (data == nullptr) {
    return std::nullopt;
  }
  std::vector<std::uint8_t> png(static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + size);
  mz_free(data);
  return decode_png(png);
}

// Every `factor` x `factor` block averaged (straight RGBA, alpha-weighted): a smaller
// artifact for the corpus's large paintings.
PixelBuffer box_downscale(const PixelBuffer& pixels, int factor) {
  if (factor <= 1) {
    return pixels;
  }
  const auto width = std::max(1, pixels.width() / factor);
  const auto height = std::max(1, pixels.height() / factor);
  PixelBuffer out(width, height, PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      std::uint64_t sum[4] = {0, 0, 0, 0};
      for (int dy = 0; dy < factor; ++dy) {
        for (int dx = 0; dx < factor; ++dx) {
          const auto* px = pixels.pixel(std::min(pixels.width() - 1, x * factor + dx),
                                        std::min(pixels.height() - 1, y * factor + dy));
          for (int c = 0; c < 3; ++c) {
            sum[c] += static_cast<std::uint64_t>(px[c]) * px[3];
          }
          sum[3] += px[3];
        }
      }
      auto* target = out.pixel(x, y);
      for (int c = 0; c < 3; ++c) {
        target[c] = sum[3] == 0 ? 0 : static_cast<std::uint8_t>(sum[c] / sum[3]);
      }
      target[3] = static_cast<std::uint8_t>(sum[3] / static_cast<std::uint64_t>(factor * factor));
    }
  }
  return out;
}

void write_artifact_png(const std::string& name, const PixelBuffer& pixels, const char* folder = "kra") {
  const auto dir = std::filesystem::path("test-artifacts") / folder;
  std::filesystem::create_directories(dir);
  const auto png = patchy::ora::detail::encode_png(pixels);
  std::ofstream out(dir / (name + "-patchy.png"), std::ios::binary);
  out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

// Per fixture: mean and worst allowed (8-bit units, premultiplied RGBA), against Krita's
// merged image or, for the fixtures Krita made from Patchy's PSDs, against Patchy's render of
// that PSD (Krita draws layer styles with its own engine). The measured values and why each
// limit is what it is: docs/kra.md "Measured differences". Fixtures not listed are reported
// only (Krita features Patchy approximates or leaves out: blend modes, fills, some filters).
struct FixtureLimit {
  const char* name;
  double mean;
  int worst;
  bool against_psd;
};

constexpr FixtureLimit kFixtureLimits[] = {
    {"structure-u8", 0.05, 1, false},   {"structure-u16", 0.01, 1, false}, {"structure-f16", 0.01, 1, false},
    {"structure-f32", 0.01, 1, false},  {"gray-u8", 0.1, 1, false},        {"gray-u16", 0.01, 1, false},
    {"masks", 0.0, 0, false},           {"channels", 0.0, 0, false},       {"clone-file", 0.0, 0, false},
    {"document", 0.0, 0, false},        {"profile-clay", 0.0, 0, false},   {"large", 0.01, 1, false},
    {"cmyk-u8", 4.5, 100, false},
    {"psd-emboss-styles", 0.01, 1, true},             {"psd-global-light-shadow", 0.5, 14, false},
    {"psd-inner-glow", 0.01, 1, true},                {"psd-inner-shadow", 0.01, 1, true},
    {"psd-outer-glow", 0.01, 1, true},                {"psd-outer-glow-range", 0.01, 1, true},
    {"psd-pattern-overlay", 0.01, 1, true},           {"psd-pillow-emboss", 0.01, 1, true},
    {"psd-satin-default", 0.01, 1, true},             {"psd-shape-solid", 0.01, 1, true},
    {"psd-stroke-positions", 0.01, 1, true},          {"psd-gradient-overlay-geometry", 1.0, 64, true},
    {"psd-inner-glow-range", 0.5, 64, true},          {"psd-interior-exterior-blending", 1.0, 160, true},
};

// Buffer sizes formed from tile positions and the canvas wrapped a 32-bit size_t (wasm32):
// 2^28 RGBA F32 pixels are 2^32 bytes, a white default pixel over a 32768 x 32768 canvas
// too. Both are now refused before anything is allocated (kMaxBufferBytes32 models wasm32
// on a 64-bit host), and honest sizes still decode.
void kra_buffer_sizes_refuse_32_bit_wraps() {
  constexpr int kF32Pixel = 16;  // RGBAF32
  const std::vector<std::uint8_t> tile_pixels(64U * 64U * kF32Pixel, 7);
  const kra::detail::TileReadLimits wasm_limits{300000, 1ULL << 28U, patchy::kMaxBufferBytes32};
  // Two tiles 16320 apart: bounds 16384 x 16384, within the pixel cap.
  const auto spread = tile_file(kF32Pixel, {{0, 0, tile_pixels}, {16320, 16320, tile_pixels}});
  std::uint64_t budget = 1ULL << 31U;
  std::string reason;
  CHECK(!kra::detail::read_tiles(spread, kF32Pixel, {}, 0, 0, wasm_limits, budget, reason).has_value());
  CHECK(reason == "too large");
  CHECK(budget == 1ULL << 31U);  // nothing taken from the file's budget
  if constexpr (sizeof(std::size_t) < 8) {
    reason.clear();
    CHECK(!kra::detail::read_tiles(spread, kF32Pixel, {}, 0, 0, kra::detail::TileReadLimits{}, budget, reason)
               .has_value());
    CHECK(reason == "too large");
  }
  // Tiles 960 apart: a 1024 x 1024 image (16 MiB) passes even under the wasm32 cap.
  const auto near = tile_file(kF32Pixel, {{0, 0, tile_pixels}, {960, 960, tile_pixels}});
  const auto read = kra::detail::read_tiles(near, kF32Pixel, {}, 0, 0, wasm_limits, budget, reason);
  CHECK(read.has_value());
  if (read.has_value()) {
    CHECK(read->bounds == rect_of(0, 0, 1024, 1024));
    CHECK(read->data.size() == std::size_t{1024} * 1024U * kF32Pixel);
    CHECK(read->data[0] == 7 && read->data.back() == 7);
  }

  // The canvas fill for a white default pixel.
  kra::detail::RawImage white;
  white.pixel_bytes = 4;
  white.default_pixel = {255, 255, 255, 255};
  white.default_is_transparent = false;
  CHECK(!kra::detail::grow_to_canvas(white, 32768, 32768, patchy::kMaxBufferBytes32).has_value());
  if constexpr (sizeof(std::size_t) < 8) {
    CHECK(!kra::detail::grow_to_canvas(white, 32768, 32768).has_value());
  }
  // Stored pixels keep their place in the grown buffer; the rest holds the default pixel.
  white.bounds = rect_of(-2, 1, 4, 2);
  white.data.assign(4U * 2U * 4U, 9);
  const auto grown = kra::detail::grow_to_canvas(white, 8, 4, patchy::kMaxBufferBytes32);
  CHECK(grown.has_value());
  if (grown.has_value()) {
    CHECK(grown->bounds == rect_of(-2, 0, 10, 4));
    CHECK(grown->data.size() == 10U * 4U * 4U);
    const auto at = [&](int x, int y) { return grown->data[(static_cast<std::size_t>(y) * 10U + x) * 4U]; };
    CHECK(at(0, 0) == 255 && at(0, 1) == 9 && at(3, 2) == 9 && at(4, 1) == 255 && at(9, 3) == 255);
  }

  // A whole file on wasm32: the white Background over a 32768 x 32768 canvas is refused
  // cleanly (an open that fails, or the layer named as unreadable), never a short buffer.
  if constexpr (sizeof(std::size_t) < 8) {
    std::vector<patchy::ora::detail::ZipEntry> entries;
    entries.push_back({"mimetype", bytes_of("application/x-krita"), false});
    entries.push_back({"maindoc.xml",
                       bytes_of(R"(<?xml version="1.0" encoding="UTF-8"?>
<DOC xmlns="http://www.calligra.org/DTD/krita" syntaxVersion="2.0" editor="Krita" kritaVersion="5.3.2">
 <IMAGE colorspacename="RGBA" name="Doc" width="32768" height="32768" mime="application/x-kra">
  <layers>
   <layer name="Background" nodetype="paintlayer" filename="layer1" compositeop="normal" opacity="255" visible="1" x="0" y="0" colorspacename="RGBA"/>
  </layers>
 </IMAGE>
</DOC>
)"),
                       true});
    entries.push_back({"Doc/layers/layer1", tile_file(4, {}), true});
    entries.push_back({"Doc/layers/layer1.defaultpixel", {255, 255, 255, 255}, false});
    std::vector<std::string> notices;
    try {
      (void)kra::DocumentIo::read(patchy::ora::detail::zip_archive(entries), &notices);
      CHECK(notices_mention(notices, "Background (too large)"));
    } catch (const std::runtime_error& error) {
      std::cout << "  refused: " << error.what() << '\n';
    }
  }
}

void kra_reads_krita_fixtures_if_available() {
  DeepEditingScope deep(true);
  const auto dir = patchy::test::local_format_fixture_path("kra", "");
  patchy::test::skip_unless_exists(patchy::test::local_format_fixture_path("kra", "structure-u8.kra"));
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path().extension() == ".kra") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  std::map<std::string, FixtureLimit> limits;
  for (const auto& limit : kFixtureLimits) {
    limits[limit.name] = limit;
  }
  for (const auto& path : files) {
    const auto stem = path.stem().string();
    std::vector<std::string> notices;
    auto read = kra::DocumentIo::read_file(path, &notices);
    convert_like_open(read);
    const auto ours = patchy::flatten_document_rgba8(read);
    write_artifact_png(stem, ours);
    auto png_path = path;
    png_path.replace_extension(".png");
    Difference difference;
    Difference against_psd;
    if (std::filesystem::exists(png_path)) {
      if (const auto theirs = decode_png(patchy::test::read_binary_file(png_path)); theirs.has_value()) {
        difference = compare_with(ours, *theirs);
      }
    }
    std::cout << "  " << std::left << std::setw(36) << stem << " depth " << static_cast<int>(read.color_state().bit_depth)
              << "  mean " << std::fixed << std::setprecision(3) << difference.mean << "  worst " << difference.worst
              << (difference.compared ? "" : "  (not compared)");
    // A fixture Krita made from one of Patchy's PSDs: Patchy's render of that PSD is the
    // second reference, the one layer styles are calibrated to (Photoshop's look).
    if (stem.rfind("psd-", 0) == 0) {
      const auto source = patchy::test::committed_psd_fixture_path("photoshop-" + stem.substr(4) + ".psd");
      if (std::filesystem::exists(source)) {
        const auto psd = patchy::psd::DocumentIo::read_file(source);
        const auto psd_render = patchy::flatten_document_rgba8(psd);
        write_artifact_png(stem + "-psd", psd_render);
        against_psd = compare_with(ours, psd_render);
        std::cout << "  | against the PSD: mean " << against_psd.mean << "  worst " << against_psd.worst;
      }
    }
    std::cout << "\n";
    for (const auto& notice : notices) {
      std::cout << "      " << notice << "\n";
    }
    // The web build opens linear-light files at 16 bits (depth_supported_on_platform), where
    // overlapping layers blend in gamma space rather than Krita's linear light: the native
    // limits do not apply to them there (docs/kra.md "Measured differences").
    const bool capped_to_sixteen = !patchy::depth_supported_on_platform(patchy::BitDepth::Float32) &&
                                   read.color_state().bit_depth == patchy::BitDepth::UInt16;
    if (const auto found = limits.find(stem); found != limits.end() && !capped_to_sixteen) {
      const auto& measured = found->second.against_psd ? against_psd : difference;
      CHECK(measured.compared);
      CHECK(measured.mean <= found->second.mean);
      CHECK(measured.worst <= found->second.worst);
    }
  }
}

// The corpus sweep takes several minutes (65 paintings up to 2800 x 12658), past the
// harness's per-test limit, so it runs only on request: PATCHY_KRA_CORPUS=1 and
// PATCHY_TEST_TIMEOUT_SECONDS=0 (docs/kra.md "Tests").
void kra_reads_corpus_if_available() {
  if (patchy::test::environment_value("PATCHY_KRA_CORPUS") != "1") {
    patchy::test::skip("the corpus sweep runs with PATCHY_KRA_CORPUS=1");
  }
  DeepEditingScope deep(true);
  const auto dir = patchy::test::local_format_fixture_path("kra-corpus", "");
  patchy::test::skip_unless_exists(patchy::test::local_format_fixture_path("kra-corpus", "README.txt"));
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path().extension() == ".kra") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  int failures = 0;
  for (const auto& path : files) {
    const auto stem = path.stem().string();
    try {
      std::vector<std::string> notices;
      auto read = kra::DocumentIo::read_file(path, &notices);
      convert_like_open(read);
      const auto ours = patchy::flatten_document_rgba8(read);
      const int factor = std::max(1, (std::max(ours.width(), ours.height()) + 1199) / 1200);
      write_artifact_png(stem, box_downscale(ours, factor), "kra-corpus");
      Difference difference;
      // Krita's own render inside the file.
      const auto bytes = patchy::test::read_binary_file(path);
      std::cout << "  " << std::left << std::setw(46) << stem << " " << read.width() << "x" << read.height()
                << " depth " << static_cast<int>(read.color_state().bit_depth);
      if (const auto merged = merged_image(bytes); merged.has_value()) {
        difference = compare_with(ours, *merged);
      }
      std::cout << "  mean " << std::fixed << std::setprecision(3) << difference.mean << "  worst " << difference.worst
                << (difference.compared ? "" : "  (no merged image)") << "\n";
      for (const auto& notice : notices) {
        std::cout << "      " << notice << "\n";
      }
    } catch (const std::exception& error) {
      ++failures;
      std::cout << "  " << stem << " FAILED: " << error.what() << "\n";
    }
  }
  CHECK(failures == 0);
}


// Krita's own blend modes (docs/kra.md "Blend modes"): sampled pairs read off Krita 5.3's
// render tables (layer s, backdrop d, Krita's result), the byte kernel exact and the deep
// kernel within a level; every pair of each mode when the local tables are present.
void kra_krita_blend_modes_match_krita() {
  struct Sample {
    BlendMode mode;
    std::array<std::array<int, 3>, 7> pairs;
  };
  const Sample samples[] = {
      {BlendMode::SoftLightSvg, {{{0, 0, 0}, {255, 0, 0}, {200, 40, 74}, {30, 160, 114}, {128, 128, 128}, {255, 255, 255}, {90, 250, 249}}}},
      {BlendMode::AdditiveSubtractive, {{{0, 0, 0}, {255, 0, 255}, {200, 40, 125}, {30, 160, 115}, {128, 128, 0}, {255, 255, 0}, {90, 250, 101}}}},
      {BlendMode::ArcTangent, {{{0, 0, 0}, {255, 0, 255}, {200, 40, 223}, {30, 160, 30}, {128, 128, 128}, {255, 255, 128}, {90, 250, 56}}}},
      {BlendMode::GeometricMean, {{{0, 0, 0}, {255, 0, 0}, {200, 40, 89}, {30, 160, 69}, {128, 128, 128}, {255, 255, 255}, {90, 250, 150}}}},
      {BlendMode::Allanon, {{{0, 0, 0}, {255, 0, 127}, {200, 40, 119}, {30, 160, 94}, {128, 128, 127}, {255, 255, 254}, {90, 250, 169}}}},
      {BlendMode::Parallel, {{{0, 0, 0}, {255, 0, 0}, {200, 40, 66}, {30, 160, 50}, {128, 128, 128}, {255, 255, 255}, {90, 250, 132}}}},
      {BlendMode::HardOverlay, {{{0, 0, 0}, {255, 0, 0}, {200, 40, 92}, {30, 160, 37}, {128, 128, 128}, {255, 255, 255}, {90, 250, 176}}}},
      {BlendMode::Interpolation, {{{0, 0, 0}, {255, 0, 128}, {200, 40, 121}, {30, 160, 93}, {128, 128, 128}, {255, 255, 255}, {90, 250, 163}}}},
      {BlendMode::EasyDodge, {{{0, 0, 0}, {255, 0, 255}, {200, 40, 168}, {30, 160, 166}, {128, 128, 178}, {255, 255, 255}, {90, 250, 252}}}},
  };
  for (const auto& sample : samples) {
    CHECK(patchy::blend_mode_is_krita_only(sample.mode) && patchy::blend_mode_is_non_photoshop(sample.mode));
    CHECK(!patchy::blend_mode_supported_at_depth(sample.mode, BitDepth::Float32));
    CHECK(patchy::blend_mode_supported_at_depth(sample.mode, BitDepth::UInt16));
    for (const auto& [s, d, expected] : sample.pairs) {
      const auto byte = [](int v) { return static_cast<std::uint8_t>(v); };
      const auto out = patchy::blend_rgb({byte(s), byte(s), byte(s)}, {byte(d), byte(d), byte(d)}, sample.mode);
      if (out[0] != expected) {
        std::cout << "  mode " << static_cast<int>(sample.mode) << " s " << s << " d " << d << ": " << int(out[0])
                  << " vs Krita's " << expected << "\n";
      }
      CHECK(out[0] == expected);
      const auto deep = patchy::blend_rgb_deep({static_cast<float>(s), static_cast<float>(s), static_cast<float>(s)},
                                               {static_cast<float>(d), static_cast<float>(d), static_cast<float>(d)},
                                               sample.mode, patchy::DeepDomain::Encoded);
      CHECK(std::abs(deep[0] - static_cast<float>(expected)) <= 1.0F);
    }
  }
  // The whole function against Krita's own table: local-test-fixtures/kra-mode-tables/<id>.png,
  // Krita's merged image of make_kra_fixtures.py's table-<id> document (top half opaque).
  const std::pair<const char*, BlendMode> tables[] = {
      {"soft_light_svg", BlendMode::SoftLightSvg}, {"additive_subtractive", BlendMode::AdditiveSubtractive},
      {"arc_tangent", BlendMode::ArcTangent},       {"geometric_mean", BlendMode::GeometricMean},
      {"allanon", BlendMode::Allanon},              {"parallel", BlendMode::Parallel},
      {"hard_overlay", BlendMode::HardOverlay},     {"interpolation", BlendMode::Interpolation},
      {"easy_dodge", BlendMode::EasyDodge},
  };
  for (const auto& [id, mode] : tables) {
    const auto path = patchy::test::local_format_fixture_path("kra-mode-tables", std::string(id) + ".png");
    if (!std::filesystem::exists(path)) {
      continue;
    }
    const auto png = decode_png(patchy::test::read_binary_file(path));
    CHECK(png.has_value() && png->width() == 256 && png->height() >= 256);
    if (!png.has_value()) {
      continue;
    }
    int off = 0;
    int worst = 0;
    for (int d = 0; d < 256; ++d) {
      for (int s = 0; s < 256; ++s) {
        const auto out = patchy::blend_rgb({static_cast<std::uint8_t>(s), static_cast<std::uint8_t>(s),
                                            static_cast<std::uint8_t>(s)},
                                           {static_cast<std::uint8_t>(d), static_cast<std::uint8_t>(d),
                                            static_cast<std::uint8_t>(d)},
                                           mode);
        const int delta = std::abs(static_cast<int>(out[0]) - static_cast<int>(png->pixel(s, d)[0]));
        off += delta > 0 ? 1 : 0;
        worst = std::max(worst, delta);
      }
    }
    std::cout << "  " << id << ": " << off << " of 65536 pairs differ from Krita, worst " << worst << "\n";
    CHECK(worst <= 1 && off <= 100);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> kra_tests() {
  return {
      {"kra_reads_hex_and_default_gradient_fills_as_editable_paints", kra_reads_hex_and_default_gradient_fills_as_editable_paints},
      {"kra_vector_layer_lines_keep_their_markers", kra_vector_layer_lines_keep_their_markers},
      {"kra_reads_linked_style_angles_and_preserves_psd_linkage", kra_reads_linked_style_angles_and_preserves_psd_linkage},
      {"kra_pixelize_aligns_rectangular_cells_with_the_document", kra_pixelize_aligns_rectangular_cells_with_the_document},
      {"kra_lzf_decompresses_literals_and_back_references", kra_lzf_decompresses_literals_and_back_references},
      {"kra_reader_maps_the_layer_tree", kra_reader_maps_the_layer_tree},
      {"kra_sniff_and_registry_recognize_krita_files", kra_sniff_and_registry_recognize_krita_files},
      {"kra_unicode_path_reads", kra_unicode_path_reads},
      {"kra_reader_refuses_hostile_and_broken_files", kra_reader_refuses_hostile_and_broken_files},
      {"kra_file_layer_on_a_network_server_needs_permission", kra_file_layer_on_a_network_server_needs_permission},
      {"kra_buffer_sizes_refuse_32_bit_wraps", kra_buffer_sizes_refuse_32_bit_wraps},
      {"kra_reads_krita_fixtures_if_available", kra_reads_krita_fixtures_if_available},
      {"kra_reads_corpus_if_available", kra_reads_corpus_if_available},
      {"kra_krita_blend_modes_match_krita", kra_krita_blend_modes_match_krita},
  };
}
