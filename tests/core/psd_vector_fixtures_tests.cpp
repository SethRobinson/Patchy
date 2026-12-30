#include "core/layer_tree.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/ilbm_document_io.hpp"
#include "formats/pcx_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include <bit>
#include <cctype>
#include <chrono>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include "core/document.hpp"
#include "core/adjustment_layer.hpp"
#include "core/environment.hpp"
#include "core/layer.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pattern_resource.hpp"
#include "core/vector_shape.hpp"
#include "core/vector_compound.hpp"
#include "formats/bmp_document_io.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_patterns.hpp"
#include "render/compositor.hpp"
#include "core/layer_metadata.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/gradient_fill_drag.hpp"
#include "core/pixel_tools.hpp"
#include "psd_test_support.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "photoshop_polygon_fixture.hpp"
#include "test_harness.hpp"
#include <cmath>
#include <numbers>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using patchy::Document;
using patchy::Layer;
using patchy::LiveShapeKind;
using patchy::PathCombineOp;
using patchy::VectorFillKind;
using patchy::test::committed_psd_fixture_path;
using patchy::test::rgb_diff_metrics;
using patchy::test::write_rgb8_bmp_artifact;

Document read_fixture(const char* name) {
  return patchy::psd::DocumentIo::read_file(committed_psd_fixture_path(name));
}

const Layer& layer_at(const Document& document, std::size_t index) {
  CHECK(index < document.layers().size());
  return document.layers()[index];
}

// Parity policy for Photoshop-rendered references: Patchy's rasterizer and
// Photoshop both compute near-exact area coverage, so interiors match exactly
// and differences concentrate in one-pixel AA bands. Never byte-pin PS pixels.
void check_flatten_matches_reference(const Document& document, const char* bmp_name,
                                     const char* artifact_stem, double max_mean = 1.0,
                                     int max_delta = 96, double max_differing_fraction = 0.12) {
  const auto reference_doc = patchy::bmp::DocumentIo::read_file(committed_psd_fixture_path(bmp_name));
  const auto& reference = std::as_const(reference_doc).layers().front().pixels();
  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  const auto metrics = rgb_diff_metrics(flattened, reference);
  if (metrics.mean_abs_channel_delta > max_mean || metrics.max_channel_delta > max_delta ||
      (metrics.pixels > 0 &&
       static_cast<double>(metrics.differing_pixels) / static_cast<double>(metrics.pixels) >
           max_differing_fraction)) {
    write_rgb8_bmp_artifact(std::string(artifact_stem) + "_patchy", flattened);
    write_rgb8_bmp_artifact(std::string(artifact_stem) + "_photoshop", reference);
    std::fprintf(stderr, "%s: mean %.3f max %d differing %llu/%llu\n", artifact_stem,
                 metrics.mean_abs_channel_delta, metrics.max_channel_delta,
                 static_cast<unsigned long long>(metrics.differing_pixels),
                 static_cast<unsigned long long>(metrics.pixels));
  }
  CHECK(metrics.mean_abs_channel_delta <= max_mean);
  CHECK(metrics.max_channel_delta <= max_delta);
  if (metrics.pixels > 0) {
    CHECK(static_cast<double>(metrics.differing_pixels) / static_cast<double>(metrics.pixels) <=
          max_differing_fraction);
  }
}

void psd_shape_solid_fixture_parses_and_renders() {
  const auto document = read_fixture("photoshop-shape-solid.psd");
  CHECK(document.layers().size() == 2);
  const auto& shape = layer_at(document, 1);
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  CHECK(patchy::layer_has_vector_shape_marker(shape));
  CHECK(content->fill.kind == VectorFillKind::Solid);
  CHECK(content->fill.color.red == 214 && content->fill.color.green == 40 && content->fill.color.blue == 40);
  CHECK(content->path.subpaths.size() == 1);
  const auto& anchors = content->path.subpaths[0].anchors;
  CHECK(anchors.size() == 5);
  CHECK(content->path.subpaths[0].closed);
  // Photoshop wrote empty channels: Patchy rasterized at import.
  CHECK(shape.metadata().at(patchy::kLayerMetadataVectorRasterStatus) ==
        patchy::kVectorRasterStatusPatchy);
  CHECK(!std::as_const(shape).pixels().empty());
  check_flatten_matches_reference(document, "photoshop-shape-solid.bmp", "psd_vector_solid");
}

void psd_aligned_double_stroke_rebuild_matches_photoshop_if_available() {
  const auto path = patchy::test::local_fixtures_root() / "psd-tools" /
                    "tests" / "psd_files" / "effects" / "double-stroke-effects.psd";
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);
  const auto before = patchy::Compositor{}.flatten_rgb8(document);
  for (auto& layer : document.layers()) {
    if (std::as_const(layer).vector_shape() != nullptr) {
      patchy::update_vector_shape_raster(layer, patchy::Rect::from_size(document.width(), document.height()),
                                         &document.metadata().patterns);
    }
  }
  const auto after = patchy::Compositor{}.flatten_rgb8(document);
  const auto metrics = rgb_diff_metrics(before, after);
  // The only residual is Photoshop's 150/255 vs our rounded 149/255 corner
  // coverage at the four outside-stroke corners.
  CHECK(metrics.max_channel_delta <= 1);
  CHECK(metrics.differing_pixels <= 4);
}

void psd_shape_gradient_fixture_parses_and_renders() {
  const auto document = read_fixture("photoshop-shape-gradient.psd");
  const auto& shape = layer_at(document, 1);
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  CHECK(content->fill.kind == VectorFillKind::Gradient);
  const auto& gradient = content->fill.gradient;
  CHECK(gradient.color_stops.size() == 3);
  CHECK(gradient.alpha_stops.size() == 3);
  CHECK(std::fabs(gradient.angle_degrees - 37.0F) < 0.01F);
  CHECK(gradient.type == patchy::LayerStyleGradientType::Linear);
  CHECK(std::fabs(gradient.color_stops[0].midpoint - 0.30F) < 0.005F);
  CHECK(std::fabs(gradient.alpha_stops[1].opacity - 0.42F) < 0.005F);
  // Calibrated geometry (docs/gradients.md, "Gradient fill layer geometry"):
  // center-chord span, corner sampling and whole-pixel ends, plus the
  // catmull-rom smoothness ease on color AND opacity: mean 0.29 against
  // Photoshop (it was 1.22 with center sampling).
  check_flatten_matches_reference(document, "photoshop-shape-gradient.bmp", "psd_vector_gradient", 0.4, 8,
                                  0.35);
}

void psd_shape_pattern_fixture_parses_and_renders() {
  const auto document = read_fixture("photoshop-shape-pattern.psd");
  const auto& shape = layer_at(document, 1);
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  CHECK(content->fill.kind == VectorFillKind::Pattern);
  CHECK(!content->fill.pattern_id.empty());
  CHECK(document.metadata().patterns.find(content->fill.pattern_id) != nullptr);
  check_flatten_matches_reference(document, "photoshop-shape-pattern.bmp", "psd_vector_pattern");
}

void psd_shape_strokes_fixture_parses_and_renders() {
  const auto document = read_fixture("photoshop-shape-strokes.psd");
  CHECK(document.layers().size() == 7);
  const auto stroke_of = [&](std::size_t index) {
    const auto* content = layer_at(document, index).vector_shape();
    CHECK(content != nullptr);
    return content->stroke;
  };
  const auto center = stroke_of(1);
  CHECK(center.enabled && center.fill_enabled);
  CHECK(std::fabs(center.width - 6.0) < 1e-9);
  CHECK(center.alignment == patchy::VectorStrokeAlignment::Center);
  CHECK(center.cap == patchy::VectorStrokeCap::Butt);
  CHECK(center.join == patchy::VectorStrokeJoin::Miter);
  CHECK(stroke_of(2).alignment == patchy::VectorStrokeAlignment::Inside);
  CHECK(stroke_of(3).alignment == patchy::VectorStrokeAlignment::Outside);
  const auto dashed = stroke_of(4);
  CHECK(!dashed.fill_enabled);
  CHECK(dashed.cap == patchy::VectorStrokeCap::Round);
  CHECK(dashed.join == patchy::VectorStrokeJoin::Round);
  CHECK(dashed.dashes.size() == 2);
  CHECK(std::fabs(dashed.dashes[0] - 2.0) < 1e-9 && std::fabs(dashed.dashes[1] - 1.0) < 1e-9);
  const auto beveled = stroke_of(5);
  CHECK(beveled.cap == patchy::VectorStrokeCap::Square);
  CHECK(beveled.join == patchy::VectorStrokeJoin::Bevel);
  const auto hollow = stroke_of(6);
  CHECK(hollow.enabled && !hollow.fill_enabled);
  // Dash boundaries land where arc-length integration says; Photoshop's and
  // Patchy's flattenings disagree by a fraction of a pixel, so a handful of
  // dash-edge pixels flip fully while everything else matches (mean 0.3).
  check_flatten_matches_reference(document, "photoshop-shape-strokes.bmp", "psd_vector_strokes", 0.6, 255,
                                  0.06);
}

void psd_shape_boolean_fixture_combines_and_renders() {
  const auto document = read_fixture("photoshop-shape-boolean.psd");
  const auto& shape = layer_at(document, 1);
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  CHECK(content->path.subpaths.size() == 4);
  CHECK(content->path.subpaths[0].op == PathCombineOp::Add);
  CHECK(content->path.subpaths[1].op == PathCombineOp::Subtract);
  CHECK(content->path.subpaths[2].op == PathCombineOp::Intersect);
  CHECK(content->path.subpaths[3].op == PathCombineOp::Xor);
  CHECK(content->path.subpaths[3].shape_group == 3);
  check_flatten_matches_reference(document, "photoshop-shape-boolean.bmp", "psd_vector_boolean");
}

void psd_shape_first_ops_fixture_renders() {
  const auto document = read_fixture("photoshop-shape-first-ops.psd");
  CHECK(document.layers().size() == 4);
  CHECK(layer_at(document, 1).vector_shape() != nullptr);
  CHECK(layer_at(document, 1).vector_shape()->path.subpaths[0].op == PathCombineOp::Subtract);
  check_flatten_matches_reference(document, "photoshop-shape-first-ops.bmp", "psd_vector_first_ops");
}

void psd_shape_live_fixture_parses_origination() {
  const auto document = read_fixture("photoshop-shape-live-rect.psd");
  CHECK(document.layers().size() == 4);
  const auto* rect = layer_at(document, 1).vector_shape();
  CHECK(rect != nullptr);
  CHECK(rect->origination.size() == 1);
  CHECK(rect->origination[0].kind == LiveShapeKind::RoundedRectangle);
  // Authored radii: topLeft 4, topRight 8, bottomLeft 12, bottomRight 16
  // (model order TL, TR, BR, BL).
  CHECK(std::fabs(rect->origination[0].corner_radii[0] - 4.0) < 1e-9);
  CHECK(std::fabs(rect->origination[0].corner_radii[1] - 8.0) < 1e-9);
  CHECK(std::fabs(rect->origination[0].corner_radii[2] - 16.0) < 1e-9);
  CHECK(std::fabs(rect->origination[0].corner_radii[3] - 12.0) < 1e-9);
  CHECK(std::fabs(rect->origination[0].left - 6.0) < 1e-9);
  CHECK(std::fabs(rect->origination[0].bottom - 40.0) < 1e-9);
  const auto* ellipse = layer_at(document, 2).vector_shape();
  CHECK(ellipse != nullptr);
  CHECK(ellipse->origination.size() == 1);
  CHECK(ellipse->origination[0].kind == LiveShapeKind::Ellipse);
  const auto* line = layer_at(document, 3).vector_shape();
  CHECK(line != nullptr);
  CHECK(line->origination.size() == 1);
  CHECK(line->origination[0].kind == LiveShapeKind::Line);
  CHECK(std::fabs(line->origination[0].line_weight - 4.0) < 1e-9);
  CHECK(!line->origination[0].arrow_start && !line->origination[0].arrow_end);
  check_flatten_matches_reference(document, "photoshop-shape-live-rect.bmp", "psd_vector_live");
}

void psd_vector_mask_fixture_masks_pixels() {
  const auto document = read_fixture("photoshop-vector-mask-on-pixel.psd");
  const auto& layer = layer_at(document, 1);
  CHECK(layer.vector_shape() == nullptr);
  const auto* mask = layer.vector_mask();
  CHECK(mask != nullptr);
  CHECK(!mask->disabled);
  CHECK(mask->path.subpaths.size() == 1);
  CHECK(mask->path.subpaths[0].anchors.size() == 4);
  CHECK(!mask->cache.empty());  // baked by finalize (no derived plane in the file)
  CHECK(!layer.mask().has_value());
  check_flatten_matches_reference(document, "photoshop-vector-mask-on-pixel.bmp", "psd_vector_vmask");
}

void psd_both_masks_fixture_parses_parameters() {
  const auto document = read_fixture("photoshop-both-masks.psd");
  CHECK(document.layers().size() == 3);
  const auto& both = layer_at(document, 1);
  CHECK(both.mask().has_value());
  CHECK(both.vector_mask() != nullptr);
  CHECK(both.vector_mask()->density == 255);
  const auto& parameterized = layer_at(document, 2);
  const auto* mask = parameterized.vector_mask();
  CHECK(mask != nullptr);
  CHECK(mask->density == 153);
  CHECK(std::fabs(mask->feather - 1.5) < 1e-9);
  // Photoshop's baked bit-3 plane holds unfeathered coverage and never
  // becomes a raster user mask; Patchy re-derives a feathered cache.
  CHECK(!parameterized.mask().has_value());
  CHECK(!mask->cache.empty());
  // The feather softens the boundary: a pixel just inside the triangle edge
  // reads partial coverage.
  const auto edge_alpha = patchy::vector_mask_alpha_at(parameterized, 88, 51);
  CHECK(edge_alpha > 0.45F && edge_alpha < 0.95F);
  check_flatten_matches_reference(document, "photoshop-both-masks.bmp", "psd_vector_both_masks", 0.3, 8, 0.2);
}

// Raster mask + vector mask WITH feather/density on one layer: Photoshop
// stores its combined render in channel -2 (section flags bit 3) and the mask
// the user painted in channel -3, described by the real-user-mask fields that
// sit BEFORE the parameter block in the 48-byte form. Patchy used to read the
// real-flags byte as "no parameters", drop -2 as derived, and skip -3, losing
// the raster mask, the feather, and the density in one go.
void psd_both_masks_with_vector_parameters_keeps_real_user_mask() {
  const auto check = [](const Document& document) {
    CHECK(document.layers().size() == 2);
    const auto& layer = layer_at(document, 1);
    const auto* vector_mask = layer.vector_mask();
    CHECK(vector_mask != nullptr);
    CHECK(vector_mask->density == 153);
    CHECK(std::fabs(vector_mask->feather - 2.0) < 1e-9);
    // The raster mask is the REAL user mask (the selection's top 36 rows),
    // not Photoshop's combined render (rect 5,7..43,36).
    CHECK(layer.mask().has_value());
    const auto& mask = *layer.mask();
    CHECK(mask.bounds.x == 0 && mask.bounds.y == 0);
    CHECK(mask.bounds.width == 96 && mask.bounds.height == 36);
    CHECK(mask.default_color == 0);
    CHECK(!mask.disabled);
    CHECK(patchy::layer_mask_linked(layer));
    CHECK(mask.pixels.pixel(48, 18)[0] == 255);
  };
  const auto document = read_fixture("photoshop-both-masks-params.psd");
  check(document);
  check_flatten_matches_reference(document, "photoshop-both-masks-params.bmp", "psd_vector_both_masks_params", 0.3,
                                  8, 0.15);

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check(patchy::psd::DocumentIo::read(written, {}));
}

// Vector mask feather at sizes where the blur width matters (4 and 8 px):
// Photoshop's feather is a gaussian of sigma = feather pixels, and unlike the
// raster mask's it does NOT clamp at the canvas: the first layer's path ends
// on the canvas top-left and fades to half coverage there.
void psd_vector_mask_feather_matches_photoshop_gaussian() {
  const auto check = [](const Document& document) {
    CHECK(document.layers().size() == 3);
    const auto& edge = layer_at(document, 1);
    CHECK(edge.vector_mask() != nullptr);
    CHECK(edge.vector_mask()->density == 255);
    CHECK(std::fabs(edge.vector_mask()->feather - 4.0) < 1e-9);
    CHECK(!edge.mask().has_value());
    const auto& interior = layer_at(document, 2);
    CHECK(interior.vector_mask() != nullptr);
    CHECK(std::fabs(interior.vector_mask()->feather - 8.0) < 1e-9);

    const auto at_canvas_edge = patchy::vector_mask_alpha_at(edge, 10, 0);
    CHECK(at_canvas_edge > 0.45F && at_canvas_edge < 0.65F);
    CHECK(patchy::vector_mask_alpha_at(edge, 12, 20) > 0.98F);
    // One sigma outside the path edge a gaussian still shows ~16%; the old
    // radius ~ feather/2 blur had already dropped to a few percent.
    const auto one_sigma_out = patchy::vector_mask_alpha_at(interior, 74, 8);
    CHECK(one_sigma_out > 0.10F && one_sigma_out < 0.24F);
  };
  const auto document = read_fixture("photoshop-vector-mask-feather.psd");
  check(document);
  // Broad ramps spread +-1 rounding deltas over most of this small canvas, so
  // the differing fraction is loose; mean and max are the gates.
  check_flatten_matches_reference(document, "photoshop-vector-mask-feather.bmp", "psd_vector_mask_feather", 0.8, 8,
                                  0.6);

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  check(reread);
  check_flatten_matches_reference(reread, "photoshop-vector-mask-feather.bmp", "psd_vector_mask_feather_rewritten",
                                  0.8, 8, 0.6);
}

// Shape layers carry the vector-mask Feather / Density on their own path
// (photoshop-shape-feather.psd, PS 27.9): the same mask-parameters form and
// derived bit-3 plane as a vector mask on a pixel layer. Photoshop blurs the
// whole rendered shape, stroke included, and a density below 100% shows the
// fill over the whole canvas. Patchy used to drop both on import and turn
// the derived plane into a raster mask.
void psd_shape_layer_feather_and_density_match_photoshop() {
  const auto check = [](const Document& document) {
    CHECK(document.layers().size() == 4);
    const auto& edge = layer_at(document, 1);
    CHECK(edge.vector_shape() != nullptr);
    CHECK(std::fabs(edge.vector_shape()->feather - 4.0) < 1e-9);
    CHECK(edge.vector_shape()->density == 255);
    CHECK(!edge.mask().has_value());
    CHECK(edge.vector_mask() == nullptr);
    const auto& stroked = layer_at(document, 2);
    CHECK(stroked.vector_shape() != nullptr);
    CHECK(std::fabs(stroked.vector_shape()->feather - 8.0) < 1e-9);
    CHECK(stroked.vector_shape()->stroke.enabled);
    CHECK(!stroked.mask().has_value());
    const auto& dense = layer_at(document, 3);
    CHECK(dense.vector_shape() != nullptr);
    CHECK(dense.vector_shape()->density == 153);
    CHECK(std::fabs(dense.vector_shape()->feather) < 1e-9);
    CHECK(!dense.mask().has_value());
    // Density: the fill covers the whole canvas at 40%.
    CHECK(dense.bounds().x == 0 && dense.bounds().width == 96);
    const auto far_alpha = static_cast<int>(dense.pixels().pixel(10, 10)[3]);
    CHECK(far_alpha >= 98 && far_alpha <= 106);
    // Feather at the canvas corner does not clamp: about half coverage there.
    const auto corner_alpha = static_cast<int>(edge.pixels().pixel(0 - edge.bounds().x, 20 - edge.bounds().y)[3]);
    CHECK(corner_alpha > 100 && corner_alpha < 170);
  };
  const auto document = read_fixture("photoshop-shape-feather.psd");
  check(document);
  check_flatten_matches_reference(document, "photoshop-shape-feather.bmp", "psd_shape_feather", 1.2, 14, 0.7);

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  // The rewritten file lands in test-artifacts for the Photoshop COM
  // acceptance pass (local-test-fixtures/vector-probe/accept_authored.jsx).
  std::filesystem::create_directories("test-artifacts");
  std::ofstream("test-artifacts/psd_shape_feather_rewritten.psd", std::ios::binary)
      .write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  check(reread);
  check_flatten_matches_reference(reread, "photoshop-shape-feather.bmp", "psd_shape_feather_rewritten", 1.2, 14,
                                  0.7);
}

// Once Photoshop has drawn a shape it saves the shape's crisp pixels in the layer record;
// Feather and Density stay mask parameters that it applies on screen
// (docs/vector-tools-appearance.md, "Feather and Density in files Photoshop saved"). Both
// fixtures were written by Patchy and saved again by Photoshop 27.11, so their shape records
// carry such pixels (unlike photoshop-shape-feather.psd, whose records are empty). Shown as
// stored, the shapes opened hard-edged and without their Density tint; the reader now draws
// them from their paths. The first also pins Density with a stroke against Photoshop's
// flatten: the stroke's gradient washes over the canvas and the fill.
void psd_photoshop_saved_shapes_keep_feather_and_density() {
  // The bake may reach past the 96 x 64 canvas (shape_bake_domain); it covers all of it.
  const auto covers_canvas = [](const Layer& layer) {
    const auto bounds = layer.bounds();
    return bounds.x <= 0 && bounds.y <= 0 && bounds.x + bounds.width >= 96 && bounds.y + bounds.height >= 64;
  };
  const auto canvas_pixel = [](const Layer& layer, int x, int y) {
    return layer.pixels().pixel(x - layer.bounds().x, y - layer.bounds().y);
  };
  const auto drawn_by_patchy = [](const Layer& layer) {
    return layer.metadata().at(patchy::kLayerMetadataVectorRasterStatus) == patchy::kVectorRasterStatusPatchy;
  };
  {
    const auto check = [&](const Document& document) {
      CHECK(document.layers().size() == 2);
      const auto& shape = layer_at(document, 1);
      CHECK(shape.vector_shape() != nullptr);
      CHECK(shape.vector_shape()->density == 128);
      CHECK(shape.vector_shape()->stroke.enabled);
      CHECK(shape.vector_shape()->stroke.content.kind == VectorFillKind::Gradient);
      CHECK(drawn_by_patchy(shape));
      // The stroke's paint covers the canvas at the Density floor: red at the left edge.
      CHECK(covers_canvas(shape));
      const auto* corner = canvas_pixel(shape, 1, 1);
      CHECK(corner[3] == 127 && corner[0] > 200 && corner[2] < 60);
    };
    const auto document = read_fixture("photoshop-shape-density-stroke.psd");
    check(document);
    // Measured: identical to Photoshop's flatten (before: mean 54.5, largest 107).
    check_flatten_matches_reference(document, "photoshop-shape-density-stroke.bmp", "psd_shape_density_stroke", 0.3, 8,
                                    0.15);
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const auto reread = patchy::psd::DocumentIo::read(written, {});
    check(reread);
    check_flatten_matches_reference(reread, "photoshop-shape-density-stroke.bmp", "psd_shape_density_stroke_rewritten",
                                    0.3, 8, 0.15);
  }
  {
    const auto document = read_fixture("photoshop-shape-edges-resaved.psd");
    CHECK(document.layers().size() == 3);
    const auto& soft = layer_at(document, 1);
    CHECK(soft.vector_shape() != nullptr);
    CHECK(std::fabs(soft.vector_shape()->feather - 3.0) < 1e-9);
    CHECK(drawn_by_patchy(soft));
    // The feathered shape reaches past its path (8..48): stored as saved it ended at 6.
    CHECK(soft.bounds().x < 5);
    const auto& dense = layer_at(document, 2);
    CHECK(dense.vector_shape() != nullptr);
    CHECK(dense.vector_shape()->density == 153);
    CHECK(drawn_by_patchy(dense));
    CHECK(covers_canvas(dense));
    const auto corner_alpha = static_cast<int>(canvas_pixel(dense, 1, 1)[3]);
    CHECK(corner_alpha >= 98 && corner_alpha <= 106);
    // Measured: mean 0.32, largest 4, in the feather's blur (before: mean 48.8, largest 156).
    check_flatten_matches_reference(document, "photoshop-shape-edges-resaved.bmp", "psd_shape_edges_resaved", 0.8, 12,
                                    0.6);
  }
}

// Raster mask Density/Feather (Properties panel): mask parameter bits 0/1.
// The stored -2 plane is the unmodified painted mask; both values apply at
// render time, the feather as a gaussian of sigma = feather pixels that
// edge-clamps at the canvas (the first layer's mask touches the top edge and
// must not fade there).
void psd_user_mask_density_and_feather_render_and_round_trip() {
  const auto check = [](const Document& document) {
    CHECK(document.layers().size() == 4);
    const auto& both = layer_at(document, 1);
    CHECK(both.mask().has_value());
    CHECK(both.mask()->density == 128);
    CHECK(std::fabs(both.mask()->feather - 3.0) < 1e-9);
    CHECK(both.mask()->bounds.width == 40 && both.mask()->bounds.height == 36);
    // The painted plane stays hard-edged; only the render is feathered.
    CHECK(both.mask()->pixels.pixel(20, 35)[0] == 255);
    const auto& feather_only = layer_at(document, 2);
    CHECK(feather_only.mask().has_value());
    CHECK(feather_only.mask()->density == 255);
    CHECK(std::fabs(feather_only.mask()->feather - 6.5) < 1e-9);
    const auto& density_only = layer_at(document, 3);
    CHECK(density_only.mask().has_value());
    CHECK(density_only.mask()->density == 64);
    CHECK(density_only.mask()->feather == 0.0);

    // Density lifts the hidden floor: fully hidden still shows 1 - density.
    CHECK(std::fabs(patchy::layer_mask_alpha_at(density_only, 80, 10) - (1.0F - 64.0F / 255.0F)) < 1e-5F);
    CHECK(std::fabs(patchy::layer_mask_alpha_at(density_only, 80, 40) - 1.0F) < 1e-5F);
    // Feather: half coverage on the painted edge, a ramp beyond the painted
    // rect, and no fade at the canvas edge.
    const auto edge = patchy::layer_mask_alpha_at(feather_only, 48, 10);
    CHECK(edge > 0.4F && edge < 0.6F);
    const auto outside = patchy::layer_mask_alpha_at(feather_only, 48, 4);
    CHECK(outside > 0.1F && outside < 0.35F);
    CHECK(std::fabs(patchy::layer_mask_alpha_at(both, 15, 0) - 1.0F) < 1e-5F);
  };
  const auto document = read_fixture("photoshop-user-mask-params.psd");
  check(document);
  // The gaussian ramps spread +-1 rounding deltas over much of this small
  // canvas, so the differing fraction is loose; mean and max are the gates.
  check_flatten_matches_reference(document, "photoshop-user-mask-params.bmp", "psd_user_mask_params", 0.5, 8, 0.35);

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  check(reread);
  check_flatten_matches_reference(reread, "photoshop-user-mask-params.bmp", "psd_user_mask_params_rewritten", 0.5, 8,
                                  0.35);

  // All four parameters on one layer: the user pair precedes the vector pair
  // (37 bytes padded to 40). The file lands in test-artifacts for the
  // Photoshop acceptance check.
  auto combined = read_fixture("photoshop-both-masks-params.psd");
  {
    auto& layer = combined.layers()[1];
    auto mask = *std::as_const(layer).mask();
    mask.density = 200;
    mask.feather = 1.25;
    layer.set_mask(std::move(mask));
  }
  const auto combined_bytes = patchy::psd::DocumentIo::write_layered_rgb8(combined);
  std::filesystem::create_directories("test-artifacts");
  std::ofstream("test-artifacts/psd_user_and_vector_mask_params.psd", std::ios::binary)
      .write(reinterpret_cast<const char*>(combined_bytes.data()),
             static_cast<std::streamsize>(combined_bytes.size()));
  const auto combined_reread = patchy::psd::DocumentIo::read(combined_bytes, {});
  const auto& combined_layer = layer_at(combined_reread, 1);
  CHECK(combined_layer.mask().has_value());
  CHECK(combined_layer.mask()->density == 200);
  CHECK(std::fabs(combined_layer.mask()->feather - 1.25) < 1e-9);
  CHECK(combined_layer.vector_mask() != nullptr);
  CHECK(combined_layer.vector_mask()->density == 153);
  CHECK(std::fabs(combined_layer.vector_mask()->feather - 2.0) < 1e-9);
}

void psd_saved_paths_fixture_populates_document_paths() {
  const auto document = read_fixture("photoshop-saved-paths.psd");
  CHECK(document.paths().size() == 3);
  const auto find_named = [&](const std::string& name) -> const patchy::DocumentPath* {
    for (const auto& path : document.paths()) {
      if (path.name() == name) {
        return &path;
      }
    }
    return nullptr;
  };
  const auto* alpha = find_named("Alpha Path");
  CHECK(alpha != nullptr);
  CHECK(alpha->kind() == patchy::DocumentPathKind::Saved);
  CHECK(alpha->is_clipping_path());
  CHECK(alpha->resource_id().has_value() && *alpha->resource_id() == 2000);
  CHECK(!alpha->dirty());
  CHECK(alpha->path().subpaths.size() == 1);
  const auto* beta = find_named("Beta Path");
  CHECK(beta != nullptr);
  CHECK(!beta->is_clipping_path());
  CHECK(beta->path().subpaths.size() == 2);
  CHECK(beta->path().subpaths[1].op == PathCombineOp::Subtract);
  const auto* work = find_named("Work Path");
  CHECK(work != nullptr);
  CHECK(work->kind() == patchy::DocumentPathKind::Work);
  CHECK(work->resource_id().has_value() && *work->resource_id() == 1025);
}

void psd_shape_psb_fixture_parses_and_renders() {
  const auto document = read_fixture("photoshop-shape.psb");
  CHECK(document.metadata().values.at("psd.version") == "PSB");
  const auto& shape = layer_at(document, 1);
  CHECK(shape.vector_shape() != nullptr);
  CHECK(shape.vector_shape()->fill.kind == VectorFillKind::Solid);
  check_flatten_matches_reference(document, "photoshop-shape-psb.bmp", "psd_vector_psb");
}

std::vector<std::uint8_t> read_fixture_bytes(const char* name) {
  const auto path = committed_psd_fixture_path(name);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)),
                                   std::istreambuf_iterator<char>());
}

// Scans a layer's extra-data bytes for an '8BIM'+key tagged block payload
// (test-local; keys are unique within one layer record).
std::optional<std::vector<std::uint8_t>> find_tagged_block(std::span<const std::uint8_t> extra,
                                                           std::string_view key) {
  std::string pattern = "8BIM";
  pattern += key;
  for (std::size_t i = 0; i + pattern.size() + 4 <= extra.size(); ++i) {
    if (std::memcmp(extra.data() + i, pattern.data(), pattern.size()) != 0) {
      continue;
    }
    const auto length = patchy::test::read_u32_be_at(extra, i + pattern.size());
    const auto start = i + pattern.size() + 4;
    if (start + length > extra.size()) {
      return std::nullopt;
    }
    return std::vector<std::uint8_t>(extra.begin() + static_cast<std::ptrdiff_t>(start),
                                     extra.begin() + static_cast<std::ptrdiff_t>(start + length));
  }
  return std::nullopt;
}

void check_vector_blocks_byte_equal(std::span<const std::uint8_t> original,
                                    std::span<const std::uint8_t> written, std::int16_t layer_index,
                                    std::initializer_list<const char*> keys) {
  const auto original_extra = patchy::test::psd_layer_extra_data(original, layer_index);
  const auto written_extra = patchy::test::psd_layer_extra_data(written, layer_index);
  for (const auto* key : keys) {
    const auto original_block = find_tagged_block(original_extra, key);
    const auto written_block = find_tagged_block(written_extra, key);
    CHECK(original_block.has_value());
    CHECK(written_block.has_value());
    if (*original_block != *written_block) {
      std::fprintf(stderr, "block %s differs: %zu vs %zu bytes\n", key, original_block->size(),
                   written_block->size());
    }
    CHECK(*original_block == *written_block);
  }
}

void psd_vector_untouched_blocks_round_trip_bytes() {
  const auto original = read_fixture_bytes("photoshop-shape-solid.psd");
  const auto document = patchy::psd::DocumentIo::read(original, {});
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check_vector_blocks_byte_equal(original, written, 1, {"vmsk", "SoCo"});
  // Shape layers keep Photoshop's empty-channel convention on write.
  const auto channels = patchy::test::psd_layer_channel_records(written);
  const auto empty_channels = std::count_if(channels.begin(), channels.end(),
                                            [](const auto& record) { return record.length == 2; });
  CHECK(empty_channels >= 4);  // the shape layer's -1/R/G/B markers

  const auto strokes_original = read_fixture_bytes("photoshop-shape-strokes.psd");
  const auto strokes_document = patchy::psd::DocumentIo::read(strokes_original, {});
  const auto strokes_written = patchy::psd::DocumentIo::write_layered_rgb8(strokes_document);
  for (std::int16_t index = 1; index <= 6; ++index) {
    check_vector_blocks_byte_equal(strokes_original, strokes_written, index, {"vmsk", "SoCo", "vstk"});
  }
  const auto live_original = read_fixture_bytes("photoshop-shape-live-rect.psd");
  const auto live_document = patchy::psd::DocumentIo::read(live_original, {});
  const auto live_written = patchy::psd::DocumentIo::write_layered_rgb8(live_document);
  check_vector_blocks_byte_equal(live_original, live_written, 1, {"vmsk", "SoCo", "vogk", "vowv"});
}

void psd_vector_dirty_regeneration_reproduces_unchanged_bytes() {
  // Marking dirty WITHOUT changing values must regenerate byte-identical
  // blocks: vmsk from exact fixed-point round-trips, SoCo via descriptor
  // patch-in-place. The strongest writer canary available.
  const auto original = read_fixture_bytes("photoshop-shape-solid.psd");
  auto document = patchy::psd::DocumentIo::read(original, {});
  auto* shape = document.find_layer(document.layers()[1].id());
  CHECK(shape != nullptr);
  patchy::mark_layer_vector_block_dirty(*shape);
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check_vector_blocks_byte_equal(original, written, 1, {"vmsk", "SoCo"});

  const auto live_original = read_fixture_bytes("photoshop-shape-live-rect.psd");
  auto live_document = patchy::psd::DocumentIo::read(live_original, {});
  auto* live = live_document.find_layer(live_document.layers()[1].id());
  patchy::mark_layer_vector_block_dirty(*live);
  const auto live_written = patchy::psd::DocumentIo::write_layered_rgb8(live_document);
  check_vector_blocks_byte_equal(live_original, live_written, 1, {"vmsk"});
}

void psd_vector_move_translates_model_and_round_trips() {
  auto document = read_fixture("photoshop-shape-solid.psd");
  auto* shape = document.find_layer(document.layers()[1].id());
  CHECK(shape != nullptr);
  const auto original_anchor = shape->vector_shape()->path.subpaths[0].anchors[0];
  auto bounds = shape->bounds();
  bounds.x += 5;
  bounds.y += 3;
  shape->set_bounds(bounds);
  patchy::translate_moved_layer_metadata(*shape, 5, 3, document.width(), document.height());
  CHECK(patchy::layer_vector_block_dirty(*shape));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* moved = reread.layers()[1].vector_shape();
  CHECK(moved != nullptr);
  const auto& anchor = moved->path.subpaths[0].anchors[0];
  CHECK(std::fabs(anchor.anchor_x - (original_anchor.anchor_x + 5.0)) < 1e-5);
  CHECK(std::fabs(anchor.anchor_y - (original_anchor.anchor_y + 3.0)) < 1e-5);
  CHECK(std::fabs(anchor.in_x - (original_anchor.in_x + 5.0)) < 1e-5);
}

void psd_vector_mask_and_params_write_round_trip() {
  const auto document = read_fixture("photoshop-both-masks.psd");
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto& both = reread.layers()[1];
  CHECK(both.mask().has_value());
  CHECK(both.vector_mask() != nullptr);
  const auto& parameterized = reread.layers()[2];
  const auto* mask = parameterized.vector_mask();
  CHECK(mask != nullptr);
  CHECK(mask->density == 153);
  CHECK(std::fabs(mask->feather - 1.5) < 1e-9);
  CHECK(!parameterized.mask().has_value());

  // A dirtied vector mask regenerates its vmsk with identical bytes when the
  // model is unchanged.
  const auto original_bytes = read_fixture_bytes("photoshop-vector-mask-on-pixel.psd");
  auto vmask_document = patchy::psd::DocumentIo::read(original_bytes, {});
  auto* layer = vmask_document.find_layer(vmask_document.layers()[1].id());
  patchy::mark_layer_vector_block_dirty(*layer);
  const auto vmask_written = patchy::psd::DocumentIo::write_layered_rgb8(vmask_document);
  check_vector_blocks_byte_equal(original_bytes, vmask_written, 1, {"vmsk"});
}

void psd_saved_paths_write_round_trips_and_edits() {
  auto document = read_fixture("photoshop-saved-paths.psd");
  // Untouched: resource payloads re-emit verbatim.
  const auto original_bytes = read_fixture_bytes("photoshop-saved-paths.psd");
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.paths().size() == 3);

  // Rename Beta: the resource regenerates under its id with the new name.
  for (auto& path : document.paths()) {
    if (path.name() == "Beta Path") {
      path.set_name("Renamed Path");
    }
  }
  const auto renamed_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto renamed = patchy::psd::DocumentIo::read(renamed_bytes, {});
  bool found_renamed = false;
  for (const auto& path : renamed.paths()) {
    if (path.name() == "Renamed Path") {
      found_renamed = true;
      CHECK(path.resource_id().has_value() && *path.resource_id() == 2001);
      CHECK(path.path().subpaths.size() == 2);
    }
    CHECK(path.name() != "Beta Path");
  }
  CHECK(found_renamed);

  // Delete the clipping path: its resource and the 2999 selector disappear.
  std::optional<patchy::DocumentPathId> alpha_id;
  for (const auto& path : document.paths()) {
    if (path.name() == "Alpha Path") {
      alpha_id = path.id();
    }
  }
  CHECK(alpha_id.has_value());
  CHECK(document.remove_path(*alpha_id));
  const auto deleted_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto deleted = patchy::psd::DocumentIo::read(deleted_bytes, {});
  CHECK(deleted.paths().size() == 2);
  for (const auto& path : deleted.paths()) {
    CHECK(path.name() != "Alpha Path");
    CHECK(!path.is_clipping_path());
  }
  (void)original_bytes;
}

void psd_authored_group_vector_mask_and_raster_parameters_round_trip() {
  for (const bool raster : {false, true}) {
    for (const bool disabled : {false, true}) {
      patchy::Document doc(32, 32, patchy::PixelFormat::rgba8());
      patchy::Layer group(doc.allocate_layer_id(), "Masked group", patchy::LayerKind::Group);
      patchy::PixelBuffer pixels(32, 32, patchy::PixelFormat::rgba8()); pixels.clear(200);
      group.add_child(patchy::Layer(doc.allocate_layer_id(), "Artwork", std::move(pixels)));
      patchy::LayerVectorMask mask;
      patchy::LiveShapeParams rectangle;
      rectangle.kind = patchy::LiveShapeKind::Rectangle;
      rectangle.left = 6; rectangle.top = 5; rectangle.right = 25; rectangle.bottom = 27;
      mask.path.subpaths = patchy::generate_live_shape_subpaths(rectangle);
      mask.density = 153; mask.feather = 1.5; mask.unlinked = true; mask.disabled = disabled;
      group.set_vector_mask(mask);
      patchy::update_vector_mask_raster(group, {0,0,32,32});
      if (raster) {
        patchy::PixelBuffer coverage(32, 32, patchy::PixelFormat::gray8()); coverage.clear(192);
        group.set_mask(patchy::LayerMask{{0,0,32,32}, std::move(coverage), 255, false});
      }
      doc.add_layer(std::move(group));
      patchy::Compositor compositor;
      const auto before = compositor.flatten_rgb8(doc);
      const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(doc);
      const auto copy = patchy::psd::DocumentIo::read(bytes, {});
      CHECK(copy.layers().size() == 1 && copy.layers()[0].kind() == patchy::LayerKind::Group);
      const auto& read_group = copy.layers()[0];
      CHECK(read_group.vector_mask());
      CHECK(read_group.vector_mask()->density == 153 && read_group.vector_mask()->feather == 1.5);
      CHECK(read_group.vector_mask()->unlinked && read_group.vector_mask()->disabled == disabled);
      CHECK(read_group.mask().has_value() == raster);
      const auto after = compositor.flatten_rgb8(copy);
      CHECK(before.data().size() == after.data().size());
      for (std::size_t i=0; i<before.data().size(); ++i) { CHECK(std::abs(int(before.data()[i])-int(after.data()[i])) <= 1); }
      patchy::Layer adjustment(doc.allocate_layer_id(), "Masked adjustment", patchy::LayerKind::Adjustment);
      patchy::configure_adjustment_layer(adjustment, patchy::AdjustmentSettings{});
      adjustment.set_vector_mask(mask);
      patchy::update_vector_mask_raster(adjustment, {0,0,32,32});
      if (raster) { adjustment.set_mask(*std::as_const(doc).layers()[0].mask()); }
      doc.add_layer(std::move(adjustment));
      const auto adjustment_copy = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(doc), {});
      const auto& read_adjustment = adjustment_copy.layers().back();
      CHECK(read_adjustment.kind() == patchy::LayerKind::Adjustment && read_adjustment.vector_mask());
      CHECK(read_adjustment.vector_mask()->density == 153 && read_adjustment.vector_mask()->feather == 1.5);
      CHECK(read_adjustment.vector_mask()->unlinked && read_adjustment.vector_mask()->disabled == disabled);
      CHECK(read_adjustment.mask().has_value() == raster);
    }
  }
}

void psd_saved_paths_reorder_round_trips() {
  // Panel drag-reorder swaps the document order of the saved paths; the
  // writer renumbers the moved paths onto the sorted id set (verbatim payload
  // bytes move with them) so the order survives write -> read.
  auto document = read_fixture("photoshop-saved-paths.psd");
  std::vector<std::string> saved_names;
  for (const auto& path : document.paths()) {
    if (path.kind() == patchy::DocumentPathKind::Saved) {
      saved_names.push_back(path.name());
    }
  }
  CHECK(saved_names == (std::vector<std::string>{"Alpha Path", "Beta Path"}));

  // Reorder exactly like MainWindow::reorder_paths_from_panel: saved paths in
  // the new order, the work path after the block.
  auto& paths = document.paths();
  std::vector<patchy::DocumentPath> reordered;
  for (auto& path : paths) {
    if (path.name() == "Beta Path") {
      reordered.push_back(std::move(path));
    }
  }
  for (auto& path : paths) {
    if (!path.name().empty() && path.name() == "Alpha Path") {
      reordered.push_back(std::move(path));
    }
  }
  for (auto& path : paths) {
    if (path.kind() == patchy::DocumentPathKind::Work) {
      reordered.push_back(std::move(path));
    }
  }
  CHECK(reordered.size() == paths.size());
  paths = std::move(reordered);

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  std::vector<std::string> reread_names;
  std::vector<std::uint16_t> reread_ids;
  for (const auto& path : reread.paths()) {
    if (path.kind() == patchy::DocumentPathKind::Saved) {
      reread_names.push_back(path.name());
      CHECK(path.resource_id().has_value());
      reread_ids.push_back(*path.resource_id());
    }
  }
  CHECK(reread_names == (std::vector<std::string>{"Beta Path", "Alpha Path"}));
  CHECK(reread_ids == (std::vector<std::uint16_t>{2000, 2001}));
  // The moved payloads stayed verbatim: Beta keeps its two subpaths (the
  // donut) and Alpha its clipping-path flag under the new ids.
  for (const auto& path : reread.paths()) {
    if (path.name() == "Beta Path") {
      CHECK(path.path().subpaths.size() == 2);
    }
    if (path.name() == "Alpha Path") {
      CHECK(path.is_clipping_path());
    }
  }
  bool has_work_path = false;
  for (const auto& path : reread.paths()) {
    has_work_path = has_work_path || path.kind() == patchy::DocumentPathKind::Work;
  }
  CHECK(has_work_path);
}

void psd_work_path_saved_as_named_round_trips() {
  // Save Path (Work -> Saved) must drop the stale 1025 resource source so the
  // writer allocates a saved-range id; the old 1025 entry disappears (no
  // phantom work path) and clean siblings keep their ids.
  auto document = read_fixture("photoshop-saved-paths.psd");
  auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->resource_id().has_value() && *work->resource_id() == patchy::kPsdWorkPathResourceId);
  const auto promoted_id = work->id();
  work->set_name("Promoted Path");
  work->set_kind(patchy::DocumentPathKind::Saved);
  CHECK(!work->resource_id().has_value());
  // The UI additionally moves the promoted path to the end (PS placement);
  // mirror that so sibling ids stay put.
  auto& paths = document.paths();
  const auto it = std::find_if(paths.begin(), paths.end(), [promoted_id](const patchy::DocumentPath& path) {
    return path.id() == promoted_id;
  });
  CHECK(it != paths.end());
  std::rotate(it, it + 1, paths.end());

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.paths().size() == 3);
  bool found_promoted = false;
  for (const auto& path : reread.paths()) {
    CHECK(path.kind() == patchy::DocumentPathKind::Saved);  // no phantom work path
    CHECK(path.resource_id().has_value());
    if (path.name() == "Promoted Path") {
      found_promoted = true;
      CHECK(*path.resource_id() >= patchy::kPsdSavedPathResourceFirst);
      CHECK(*path.resource_id() <= patchy::kPsdSavedPathResourceLast);
      CHECK(path.path().subpaths.size() >= 1);
    }
    if (path.name() == "Alpha Path") {
      CHECK(*path.resource_id() == 2000);  // clean siblings keep their ids
    }
    if (path.name() == "Beta Path") {
      CHECK(*path.resource_id() == 2001);
    }
  }
  CHECK(found_promoted);
}

void psd_authored_shape_layer_writes_native_blocks() {
  // A shape layer authored from scratch (no preserved originals) writes the
  // native block set and reopens with an identical model.
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::Layer shape(document.allocate_layer_id(), "Shape 1", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::RoundedRectangle;
  params.left = 8;
  params.top = 10;
  params.right = 40;
  params.bottom = 30;
  params.corner_radii = {2.0, 4.0, 6.0, 8.0};
  patchy::populate_live_shape_box_corners(params);
  content.path.subpaths = patchy::generate_live_shape_subpaths(params);
  content.origination = {params};
  content.fill.kind = patchy::VectorFillKind::Solid;
  content.fill.color = patchy::RgbColor{20, 120, 220};
  content.stroke.enabled = true;
  content.stroke.width = 3.0;
  content.stroke.content.kind = patchy::VectorFillKind::Solid;
  content.stroke.content.color = patchy::RgbColor{200, 40, 40};
  shape.set_vector_shape(content);
  shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(64, 64), nullptr);
  document.add_layer(std::move(shape));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  // Photoshop acceptance probe: dump the authored bytes for a manual COM check.
  if (const auto dump_path = patchy::environment_variable("PATCHY_DUMP_AUTHORED_PSD")) {
    std::ofstream dump(*dump_path, std::ios::binary);
    dump.write(reinterpret_cast<const char*>(written.data()),
               static_cast<std::streamsize>(written.size()));
  }
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* roundtrip = reread.layers()[1].vector_shape();
  CHECK(roundtrip != nullptr);
  CHECK(roundtrip->fill.kind == patchy::VectorFillKind::Solid);
  CHECK(roundtrip->fill.color.blue == 220);
  CHECK(roundtrip->stroke.enabled);
  CHECK(std::fabs(roundtrip->stroke.width - 3.0) < 1e-9);
  CHECK(roundtrip->origination.size() == 1);
  CHECK(roundtrip->origination[0].kind == patchy::LiveShapeKind::RoundedRectangle);
  CHECK(std::fabs(roundtrip->origination[0].corner_radii[3] - 8.0) < 1e-9);
  CHECK(roundtrip->path.subpaths.size() == content.path.subpaths.size());
  const auto flat_original = patchy::Compositor{}.flatten_rgb8(document);
  const auto flat_reread = patchy::Compositor{}.flatten_rgb8(reread);
  const auto metrics = rgb_diff_metrics(flat_original, flat_reread);
  CHECK(metrics.max_channel_delta == 0);
}

// GitHub #622 follow-up: a line's custom arrowhead width, length and concavity survive a
// save and reopen (pixels with the unit-pixels flags on), and a head size stored as a percent
// of the weight (flag off) opens as pixels.
void psd_line_arrowhead_size_round_trips() {
  patchy::Document document(200, 120, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(200, 120, 255, 255, 255, 255));
  patchy::Layer shape(document.allocate_layer_id(), "Line 1", patchy::PixelBuffer());
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::Line;
  params.line_start_x = 20; params.line_start_y = 60; params.line_end_x = 180; params.line_end_y = 60;
  params.line_weight = 6;
  params.arrow_start = true; params.arrow_end = true;
  params.arrow_width = 18; params.arrow_length = 48; params.arrow_concavity = 25;
  patchy::VectorShapeContent content;
  content.path.subpaths = patchy::generate_live_shape_subpaths(params);
  if (const auto bounds = content.path.bounds()) {
    params.left = bounds->left; params.top = bounds->top; params.right = bounds->right; params.bottom = bounds->bottom;
  }
  content.origination = {params};
  content.fill.kind = patchy::VectorFillKind::Solid;
  content.fill.color = patchy::RgbColor{0, 0, 0};
  shape.set_vector_shape(content);
  shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(200, 120), nullptr);
  document.add_layer(std::move(shape));

  auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* line = reread.layers()[1].vector_shape();
  CHECK(line != nullptr && line->origination.size() == 1);
  const auto& back = line->origination[0];
  CHECK(back.kind == patchy::LiveShapeKind::Line && back.arrow_start && back.arrow_end);
  CHECK(std::fabs(back.arrow_width - 18.0) < 1e-9 && std::fabs(back.arrow_length - 48.0) < 1e-9);
  CHECK(back.arrow_concavity == 25);
  CHECK(back.arrow_width_unit_pixels && back.arrow_length_unit_pixels);

  // The same bytes with the flags off and the sizes as percents of the weight (300% and 800%).
  const auto patch = [&written](std::string_view key, auto apply) {
    const std::vector<std::uint8_t> needle(key.begin(), key.end());
    const auto found = std::search(written.begin(), written.end(), needle.begin(), needle.end());
    CHECK(found != written.end());
    apply(static_cast<std::size_t>(std::distance(written.begin(), found)) + key.size());
  };
  const auto put_double = [&written](std::size_t at, double value) {
    CHECK(std::memcmp(written.data() + at, "doub", 4) == 0);
    const auto bits = std::bit_cast<std::uint64_t>(value);
    for (int byte = 0; byte < 8; ++byte)
      written[at + 4 + static_cast<std::size_t>(byte)] = static_cast<std::uint8_t>(bits >> (56 - 8 * byte));
  };
  const auto put_false = [&written](std::size_t at) {
    CHECK(std::memcmp(written.data() + at, "bool", 4) == 0);
    written[at + 4] = 0;
  };
  patch("keyOriginLineArrWdth", [&](std::size_t at) { put_double(at, 300.0); });
  patch("keyOriginLineArrLngth", [&](std::size_t at) { put_double(at, 800.0); });
  patch("keyOriginLineWidthArrowUnitPixels", put_false);
  patch("keyOriginLineLengthArrowUnitPixels", put_false);
  const auto percent = patchy::psd::DocumentIo::read(written, {});
  const auto& converted = percent.layers()[1].vector_shape()->origination[0];
  CHECK(std::fabs(converted.arrow_width - 18.0) < 1e-9 && std::fabs(converted.arrow_length - 48.0) < 1e-9);
  CHECK(converted.arrow_width_unit_pixels && converted.arrow_length_unit_pixels);
}

// GitHub #582: Shape Appearance switches a fill layer (no path) between Solid Color,
// Gradient and Pattern. Each save writes only the new type's content block, no vmsk,
// and the file reopens as a full-canvas fill layer of that type, like Photoshop's
// Change Layer Content.
void psd_fill_layer_type_switch_writes_new_fill_type() {
  patchy::Document document(32, 24, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(32, 24, 255, 255, 255, 255));
  patchy::PatternResource pattern;
  pattern.id = "6b31e700-5820-4f15-9d31-200000000582";
  pattern.name = "Checks";
  pattern.tile = patchy::test::solid_rgba(2, 2, 40, 90, 200, 255);
  document.metadata().patterns.patterns.push_back(pattern);
  patchy::Layer fill(document.allocate_layer_id(), "Gradient Fill 1", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  content.fill.kind = patchy::VectorFillKind::Gradient;
  content.fill.gradient.color_stops = {patchy::GradientColorStop{0.0F, {200, 30, 30}, 0.5F},
                                       patchy::GradientColorStop{1.0F, {30, 30, 200}, 0.5F}};
  content.fill.gradient.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F},
                                       patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  content.stroke.enabled = false;
  fill.set_vector_shape(content);
  fill.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(fill, patchy::Rect::from_size(32, 24), &document.metadata().patterns);
  document.add_layer(std::move(fill));

  auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  struct Step {
    patchy::VectorFillKind kind;
    const char* key;
  };
  for (const auto& step : {Step{patchy::VectorFillKind::Solid, "SoCo"},
                           Step{patchy::VectorFillKind::Pattern, "PtFl"},
                           Step{patchy::VectorFillKind::Gradient, "GdFl"}}) {
    auto reread = patchy::psd::DocumentIo::read(bytes, {});
    CHECK(reread.layers().size() == 2);
    if (reread.layers().size() != 2) return;
    auto& layer = reread.layers()[1];
    CHECK(std::as_const(layer).vector_shape() != nullptr);
    if (std::as_const(layer).vector_shape() == nullptr) return;
    // What Shape Appearance's accept does to the edited layer; a picked pattern joins the
    // document's store (ensure_vector_fill_patterns), as an unused one is not saved.
    reread.metadata().patterns.adopt(pattern);
    auto edited = *std::as_const(layer).vector_shape();
    edited.fill.kind = step.kind;
    edited.fill.color = patchy::RgbColor{10, 160, 90};
    edited.fill.pattern_id = pattern.id;
    edited.fill.pattern_name = pattern.name;
    // A switch to Gradient seeds a preset's stops (Shape Appearance's fill kind combo).
    edited.fill.gradient.color_stops = content.fill.gradient.color_stops;
    edited.fill.gradient.alpha_stops = content.fill.gradient.alpha_stops;
    layer.set_vector_shape(std::move(edited));
    patchy::mark_layer_vector_block_dirty(layer);
    patchy::update_vector_shape_raster(layer, patchy::Rect::from_size(32, 24), &reread.metadata().patterns);
    bytes = patchy::psd::DocumentIo::write_layered_rgb8(reread);
    const auto extra = patchy::test::psd_layer_extra_data(bytes, 1);
    CHECK(patchy::test::psd_layer_block_payload(extra, "SoCo").has_value() == (std::string_view(step.key) == "SoCo"));
    CHECK(patchy::test::psd_layer_block_payload(extra, "GdFl").has_value() == (std::string_view(step.key) == "GdFl"));
    CHECK(patchy::test::psd_layer_block_payload(extra, "PtFl").has_value() == (std::string_view(step.key) == "PtFl"));
    CHECK(!patchy::test::psd_layer_block_payload(extra, "vmsk").has_value());
    const auto reopened = patchy::psd::DocumentIo::read(bytes, {});
    const auto* shape = std::as_const(reopened).layers()[1].vector_shape();
    CHECK(shape != nullptr);
    if (shape == nullptr) return;
    CHECK(shape->fill.kind == step.kind);
    CHECK(shape->path.empty());
    // The fill covers the whole canvas over the white background.
    const auto flat = patchy::Compositor{}.flatten_rgb8(reopened);
    const auto* corner = flat.pixel(0, 0);
    CHECK(!(corner[0] == 255 && corner[1] == 255 && corner[2] == 255));
  }
}

// GitHub #548 follow-up: a custom dash pattern typed in Shape Appearance and the
// Butt-cap Dotted pattern write to vstk strokeStyleLineDashSet and reopen exactly.
void psd_authored_custom_and_dotted_dashes_round_trip() {
  patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(96, 64, 255, 255, 255, 255));
  const std::vector<std::pair<std::vector<double>, patchy::VectorStrokeCap>> strokes{
      {{6.0, 2.0, 1.0, 2.0}, patchy::VectorStrokeCap::Round},
      {patchy::dotted_dash_pattern(patchy::VectorStrokeCap::Butt), patchy::VectorStrokeCap::Butt},
      {{0.0, 2.5}, patchy::VectorStrokeCap::Square}};
  for (std::size_t i = 0; i < strokes.size(); ++i) {
    patchy::Layer shape(document.allocate_layer_id(), "Shape " + std::to_string(i + 1), patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 8;
    params.top = 8 + static_cast<double>(i) * 16;
    params.right = 88;
    params.bottom = params.top + 10;
    patchy::populate_live_shape_box_corners(params);
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.stroke.enabled = true;
    content.stroke.fill_enabled = false;
    content.stroke.width = 2.0;
    content.stroke.cap = strokes[i].second;
    content.stroke.dashes = strokes[i].first;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{200, 40, 40};
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(96, 64), nullptr);
    document.add_layer(std::move(shape));
  }
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  if (const auto dump_path = patchy::environment_variable("PATCHY_DUMP_AUTHORED_PSD")) {
    std::ofstream dump(*dump_path, std::ios::binary);
    dump.write(reinterpret_cast<const char*>(written.data()),
               static_cast<std::streamsize>(written.size()));
  }
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == strokes.size() + 1);
  for (std::size_t i = 0; i < strokes.size(); ++i) {
    const auto* roundtrip = reread.layers()[i + 1].vector_shape();
    CHECK(roundtrip != nullptr);
    CHECK(roundtrip->stroke.cap == strokes[i].second);
    CHECK(roundtrip->stroke.dashes.size() == strokes[i].first.size());
    for (std::size_t d = 0; d < strokes[i].first.size(); ++d) {
      CHECK(std::fabs(roundtrip->stroke.dashes[d] - strokes[i].first[d]) < 1e-9);
    }
  }
  const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                        patchy::Compositor{}.flatten_rgb8(reread));
  CHECK(metrics.max_channel_delta == 0);
}

// GitHub #557: Shape Appearance's Dash offset (stroke widths) writes to vstk
// strokeStyleLineDashOffset in points and reopens at the same value, at 72 and
// 300 ppi.
void psd_authored_dash_offset_round_trip() {
  for (const double resolution : {72.0, 300.0}) {
    patchy::Document document(96, 40, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("bg", patchy::test::solid_rgba(96, 40, 255, 255, 255, 255));
    patchy::Layer shape(document.allocate_layer_id(), "Shape", patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 8;
    params.top = 8;
    params.right = 88;
    params.bottom = 30;
    patchy::populate_live_shape_box_corners(params);
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::None;
    content.stroke.enabled = true;
    content.stroke.fill_enabled = false;
    content.stroke.width = 3.0;
    content.stroke.resolution = resolution;
    content.stroke.dashes = {4.0, 2.0};
    content.stroke.dash_offset = 1.5;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{30, 30, 30};
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(96, 40), nullptr);
    document.add_layer(std::move(shape));
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const auto reread = patchy::psd::DocumentIo::read(written, {});
    CHECK(reread.layers().size() == 2);
    const auto* roundtrip = reread.layers()[1].vector_shape();
    CHECK(roundtrip != nullptr);
    if (roundtrip == nullptr) continue;
    CHECK(std::fabs(roundtrip->stroke.dash_offset - 1.5) < 1e-6);
    CHECK((roundtrip->stroke.dashes == std::vector<double>{4.0, 2.0}));
    const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                          patchy::Compositor{}.flatten_rgb8(reread));
    CHECK(metrics.max_channel_delta == 0);
  }
}

// GitHub #548 follow-up: every Shape Appearance dash preset, on Butt and Round
// caps, writes to vstk strokeStyleLineDashSet and reopens as the same preset.
void psd_authored_dash_presets_round_trip() {
  using patchy::StrokeDashPreset;
  const std::array presets{StrokeDashPreset::Dashed,     StrokeDashPreset::Dotted,
                           StrokeDashPreset::LongDashes, StrokeDashPreset::ShortDashes,
                           StrokeDashPreset::SparseDots, StrokeDashPreset::DashDot,
                           StrokeDashPreset::DashDotDot};
  struct Entry {
    StrokeDashPreset preset;
    patchy::VectorStrokeCap cap;
  };
  std::vector<Entry> entries;
  for (const auto preset : presets) {
    for (const auto cap : {patchy::VectorStrokeCap::Butt, patchy::VectorStrokeCap::Round}) {
      entries.push_back({preset, cap});
    }
  }
  const int height = 16 * static_cast<int>(entries.size()) + 8;
  patchy::Document document(120, height, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(120, height, 255, 255, 255, 255));
  for (std::size_t i = 0; i < entries.size(); ++i) {
    patchy::Layer shape(document.allocate_layer_id(), "Shape " + std::to_string(i + 1), patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 8;
    params.top = 8 + static_cast<double>(i) * 16;
    params.right = 112;
    params.bottom = params.top + 8;
    patchy::populate_live_shape_box_corners(params);
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.stroke.enabled = true;
    content.stroke.fill_enabled = false;
    content.stroke.width = 2.0;
    content.stroke.cap = entries[i].cap;
    content.stroke.dashes = patchy::stroke_dash_preset_pattern(entries[i].preset, entries[i].cap);
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{40, 40, 200};
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(120, height), nullptr);
    document.add_layer(std::move(shape));
  }
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == entries.size() + 1);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const auto* roundtrip = reread.layers()[i + 1].vector_shape();
    CHECK(roundtrip != nullptr);
    CHECK(roundtrip->stroke.cap == entries[i].cap);
    const auto expected = patchy::stroke_dash_preset_pattern(entries[i].preset, entries[i].cap);
    CHECK(roundtrip->stroke.dashes.size() == expected.size());
    for (std::size_t d = 0; d < expected.size(); ++d) {
      CHECK(std::fabs(roundtrip->stroke.dashes[d] - expected[d]) < 1e-9);
    }
    CHECK(patchy::stroke_dash_preset_for(roundtrip->stroke.dashes, roundtrip->stroke.cap) == entries[i].preset);
  }
  const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                        patchy::Compositor{}.flatten_rgb8(reread));
  CHECK(metrics.max_channel_delta == 0);
}

// GitHub #521: a live polygon regenerates from its parameters, survives a move (resolved by
// translation) and an axis-aligned scale, ends at a point edit, and stays out of the PSD:
// Photoshop's polygon origination is only partly probed, so the file carries a plain path
// and no vogk. The reader recognizes the outline and gives the polygon back (GitHub #643).
void live_polygon_regenerates_resolves_and_writes_a_plain_path() {
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::Polygon;
  params.left = 10;
  params.top = 10;
  params.right = 50;
  params.bottom = 50;
  params.polygon_sides = 5;
  params.polygon_star_inset = 40;
  params.polygon_angle = -std::numbers::pi / 2.0;
  params.index = 2;
  auto subpaths = patchy::generate_live_shape_subpaths(params);
  CHECK(subpaths.size() == 1);
  CHECK(subpaths[0].anchors.size() == 10);
  CHECK(subpaths[0].shape_group == 2);
  CHECK(std::fabs(subpaths[0].anchors[0].anchor_x - 30.0) < 1e-9);  // first vertex straight up
  CHECK(std::fabs(subpaths[0].anchors[0].anchor_y - 10.0) < 1e-9);

  patchy::VectorPath path;
  path.subpaths = subpaths;
  const std::vector<patchy::LiveShapeParams> origination{params};
  CHECK(patchy::resolve_live_shape_group(path, origination, 2).has_value());
  for (auto& anchor : path.subpaths[0].anchors) {  // a Path Select move
    anchor.anchor_x += 7.0;
    anchor.in_x += 7.0;
    anchor.out_x += 7.0;
  }
  const auto moved = patchy::resolve_live_shape_group(path, origination, 2);
  CHECK(moved.has_value() && std::fabs(moved->left - 17.0) < 1e-9);
  auto six = *moved;
  six.polygon_sides = 6;
  CHECK(patchy::replace_live_shape_group(path, six));
  CHECK(path.subpaths[0].anchors.size() == 12);
  CHECK(std::fabs(path.subpaths[0].anchors[0].anchor_x - 37.0) < 1e-9);
  auto scaled = six;
  patchy::scale_live_shape_params(scaled, 2.0, 1.0, 0.0, 0.0);
  CHECK(std::fabs(scaled.right - 114.0) < 1e-9 && scaled.polygon_sides == 6);
  path.subpaths[0].anchors[3].anchor_y += 1.0;  // a point edit
  CHECK(!patchy::resolve_live_shape_group(path, {six}, 2).has_value());

  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::Layer shape(document.allocate_layer_id(), "Polygon 1", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  params.index = 0;
  content.path.subpaths = patchy::generate_live_shape_subpaths(params);
  content.origination = {params};
  content.fill.kind = patchy::VectorFillKind::Solid;
  shape.set_vector_shape(content);
  shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(64, 64), nullptr);
  document.add_layer(std::move(shape));
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const std::string bytes(written.begin(), written.end());
  CHECK(bytes.find("vogk") == std::string::npos);
  CHECK(bytes.find("keyOriginType") == std::string::npos);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* roundtrip = reread.layers()[1].vector_shape();
  CHECK(roundtrip != nullptr && roundtrip->origination.size() == 1);
  CHECK(roundtrip->path.subpaths.size() == 1 && roundtrip->path.subpaths[0].anchors.size() == 10);
  const auto& live = roundtrip->origination.front();
  CHECK(live.kind == patchy::LiveShapeKind::Polygon);
  CHECK(live.polygon_sides == 5 && live.polygon_star_inset == 40);
  CHECK(std::fabs(live.left - 10.0) < 0.01 && std::fabs(live.right - 50.0) < 0.01);
  CHECK(std::fabs(live.top - 10.0) < 0.01 && std::fabs(live.bottom - 50.0) < 0.01);
  CHECK(std::fabs(live.polygon_angle + std::numbers::pi / 2.0) < 1e-4);
  CHECK(!patchy::layer_vector_block_dirty(reread.layers()[1]));
}

using namespace patchy::test::photoshop_polygon;

// GitHub #798: one Corner radius rounds every outer corner into a circular arc after the box's
// stretch, which is Photoshop's own construction (its rounded pentagon to a thousandth of a
// pixel); a star's inner corners stay sharp; the radius stops where arcs would overlap; the
// outline recognizer gives Patchy's own rounded polygons back their parameters.
void live_polygon_corner_radius_rounds_outer_corners_like_photoshop() {
  patchy::LiveShapeParams params;
  params.kind = patchy::LiveShapeKind::Polygon;
  // The box Patchy's model takes for Photoshop's sharp outline 146,138 to 299,306.
  const double rx = 153.0 / (2.0 * std::sin(2.0 * std::numbers::pi / 5.0));
  const double ry = 168.0 / (1.0 + std::cos(std::numbers::pi / 5.0));
  params.left = 222.5 - rx;
  params.right = 222.5 + rx;
  params.top = 138.0;
  params.bottom = 138.0 + (2.0 * ry);
  params.polygon_sides = 5;
  params.polygon_angle = -std::numbers::pi / 2.0;
  params.polygon_corner_radius = 25.0;
  auto generated = patchy::generate_live_shape_subpaths(params);
  CHECK(generated.size() == 1);
  CHECK(subpath_matches_knots(generated.front(), kPhotoshopRoundedPentagon, 2e-3));
  CHECK(generated.front().anchors[0].smooth && generated.front().anchors[1].smooth);
  auto sharp = params;
  sharp.polygon_corner_radius = 0.0;
  const auto sharp_generated = patchy::generate_live_shape_subpaths(sharp);
  CHECK(sharp_generated.size() == 1 && sharp_generated.front().anchors.size() == 5);

  // Clamped: a huge radius rounds as far as the shortest budget, where two arcs meet.
  const double max_radius = patchy::live_polygon_max_corner_radius(params);
  CHECK(max_radius > 25.0 && max_radius < 80.0);
  auto huge = params;
  huge.polygon_corner_radius = 5000.0;
  auto at_max = params;
  at_max.polygon_corner_radius = max_radius;
  const auto huge_path = patchy::generate_live_shape_subpaths(huge);
  const auto max_path = patchy::generate_live_shape_subpaths(at_max);
  CHECK(huge_path.size() == 1 && max_path.size() == 1 && huge_path.front().anchors == max_path.front().anchors);
  bool some_arcs_meet = false;
  for (std::size_t corner = 0; corner < 5; ++corner) {
    const auto& arc_end = huge_path.front().anchors[(corner * 2) + 1];
    const auto& next_start = huge_path.front().anchors[((corner * 2) + 2) % 10];
    const double gap = std::hypot(next_start.anchor_x - arc_end.anchor_x, next_start.anchor_y - arc_end.anchor_y);
    CHECK(gap > -1e-9);
    some_arcs_meet = some_arcs_meet || gap < 1e-6;
    // Never past each other: the arc end comes before the next arc's start along the side.
    const auto& vertex = sharp_generated.front().anchors[corner];
    const auto& next_vertex = sharp_generated.front().anchors[(corner + 1) % 5];
    const double side = std::hypot(next_vertex.anchor_x - vertex.anchor_x, next_vertex.anchor_y - vertex.anchor_y);
    const double to_end = std::hypot(arc_end.anchor_x - vertex.anchor_x, arc_end.anchor_y - vertex.anchor_y);
    const double to_start = std::hypot(next_start.anchor_x - vertex.anchor_x, next_start.anchor_y - vertex.anchor_y);
    CHECK(to_end <= to_start + 1e-9 && to_start <= side + 1e-9);
  }
  CHECK(some_arcs_meet);

  // A star rounds its outer corners only: two knots each, its inner corners one sharp knot.
  auto star = params;
  star.polygon_star_inset = 50;
  star.polygon_corner_radius = 6.0;
  const auto star_path = patchy::generate_live_shape_subpaths(star);
  CHECK(star_path.size() == 1 && star_path.front().anchors.size() == 15);
  const auto& inner = star_path.front().anchors[2];
  CHECK(!inner.smooth && inner.in_x == inner.anchor_x && inner.out_y == inner.anchor_y);

  // The recognizer gives each back: plain, star, a turned regular one and the clamped one.
  auto turned = params;
  turned.left = 20.0;
  turned.top = 30.0;
  turned.right = 140.0;
  turned.bottom = 150.0;
  turned.polygon_sides = 7;
  turned.polygon_angle = 0.37;
  turned.polygon_corner_radius = 9.5;
  for (const auto& want : {params, star, turned, at_max}) {
    patchy::VectorPath path;
    path.subpaths = patchy::generate_live_shape_subpaths(want);
    const auto back = patchy::recognize_live_polygon(path);
    CHECK(back.has_value());
    if (!back.has_value()) {
      continue;
    }
    CHECK(back->polygon_sides == want.polygon_sides && back->polygon_star_inset == want.polygon_star_inset);
    CHECK(std::fabs(back->polygon_corner_radius - want.polygon_corner_radius) < 1e-6);
    CHECK(std::fabs(back->left - want.left) < 1e-6 && std::fabs(back->bottom - want.bottom) < 1e-6);
  }
  // Photoshop's own knots are recognized too, and a rounded rectangle never is.
  patchy::VectorPath photoshop;
  photoshop.subpaths.push_back(photoshop_polygon_subpath(kPhotoshopRoundedPentagon));
  const auto from_photoshop = patchy::recognize_live_polygon(photoshop);
  CHECK(from_photoshop.has_value() && from_photoshop->polygon_sides == 5 &&
        std::fabs(from_photoshop->polygon_corner_radius - 25.0) < 0.01);
  patchy::LiveShapeParams rounded_rectangle;
  rounded_rectangle.kind = patchy::LiveShapeKind::RoundedRectangle;
  rounded_rectangle.right = 80.0;
  rounded_rectangle.bottom = 50.0;
  rounded_rectangle.corner_radii = {8.0, 8.0, 8.0, 8.0};
  patchy::VectorPath rectangle_path;
  rectangle_path.subpaths = patchy::generate_live_shape_subpaths(rounded_rectangle);
  CHECK(!patchy::recognize_live_polygon(rectangle_path).has_value());

  // The radius scales with the shape, as a rectangle's does.
  auto scaled = params;
  patchy::scale_live_shape_params(scaled, 2.0, 2.0, 0.0, 0.0);
  CHECK(std::fabs(scaled.polygon_corner_radius - 50.0) < 1e-9);
}

// GitHub #797: Photoshop's own polygon record (keyOriginType 8) opens as a live polygon when
// the stored path is the polygon it describes, plain or rounded; the record goes back into the
// file while the polygon is unchanged, and an edited polygon is written as a plain path that
// the recognizer gives back, its Corner radius included. A record whose path differs stays Custom.
void psd_photoshop_polygon_record_opens_live_and_round_trips() {
  patchy::Document document(400, 400, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(400, 400, 255, 255, 255, 255));
  const auto add_shape = [&document](const char* name, patchy::PathSubpath subpath, std::vector<std::uint8_t> record) {
    patchy::Layer shape(document.allocate_layer_id(), name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths.push_back(std::move(subpath));
    patchy::LiveShapeParams custom;
    custom.kind = patchy::LiveShapeKind::Custom;
    custom.raw_descriptor = std::move(record);
    content.origination = {custom};
    content.fill.kind = patchy::VectorFillKind::Solid;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(400, 400), nullptr);
    document.add_layer(std::move(shape));
  };
  add_shape("Polygon - Radius 0px", photoshop_polygon_subpath(kPhotoshopPlainPentagon),
            photoshop_polygon_record(5, 43.0, 37.0, 172.0, 161.0, 0.0, 0));
  add_shape("Polygon - Radius 25px", photoshop_polygon_subpath(kPhotoshopRoundedPentagon),
            photoshop_polygon_record(5, 146.0, 138.0, 299.0, 306.0, 25.0, 0));
  // A record that says 6 sides over a 5-sided path: not what it describes.
  add_shape("Mismatch", photoshop_polygon_subpath(kPhotoshopPlainPentagon),
            photoshop_polygon_record(6, 43.0, 37.0, 172.0, 161.0, 0.0, 0));
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto opened = patchy::psd::DocumentIo::read(written, {});
  CHECK(opened.layers().size() == 4);
  const auto live_of = [](const patchy::Document& doc, std::size_t index) -> const patchy::LiveShapeParams* {
    const auto* content = doc.layers()[index].vector_shape();
    return content != nullptr && content->origination.size() == 1 ? &content->origination.front() : nullptr;
  };
  const auto* plain = live_of(opened, 1);
  const auto* rounded = live_of(opened, 2);
  const auto* mismatch = live_of(opened, 3);
  CHECK(plain != nullptr && plain->kind == patchy::LiveShapeKind::Polygon);
  CHECK(rounded != nullptr && rounded->kind == patchy::LiveShapeKind::Polygon);
  CHECK(mismatch != nullptr && mismatch->kind == patchy::LiveShapeKind::Custom);
  if (plain == nullptr || rounded == nullptr || plain->kind != patchy::LiveShapeKind::Polygon ||
      rounded->kind != patchy::LiveShapeKind::Polygon) {
    return;
  }
  CHECK(plain->polygon_sides == 5 && plain->polygon_corner_radius == 0.0);
  CHECK(rounded->polygon_sides == 5 && rounded->polygon_corner_radius == 25.0);
  CHECK(std::fabs(rounded->polygon_angle + std::numbers::pi / 2.0) < 1e-12);
  // Stretched to its box: 129 x 124 outline, so the model's box is not square.
  CHECK(!patchy::live_polygon_is_regular(*plain));
  CHECK(patchy::live_polygon_matches_group(opened.layers()[2].vector_shape()->path, *rounded));

  // Untouched: the resave carries Photoshop's records back.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(opened);
  const std::string resaved_bytes(resaved.begin(), resaved.end());
  CHECK(resaved_bytes.find("keyOriginPolyCornerRadius") != std::string::npos);
  CHECK(resaved_bytes.find("keyOriginPolySides") != std::string::npos);
  const auto reopened = patchy::psd::DocumentIo::read(resaved, {});
  const auto* rounded_again = live_of(reopened, 2);
  CHECK(rounded_again != nullptr && *rounded_again == *rounded);

  // Edited: six sides, a 12 px radius. No polygon record is written; the reader recognizes it.
  auto edited = patchy::psd::DocumentIo::read(resaved, {});
  auto& layer = edited.layers()[2];
  auto content = *layer.vector_shape();
  auto& params = content.origination.front();
  params.polygon_sides = 6;
  params.polygon_corner_radius = 12.0;
  CHECK(patchy::replace_live_shape_group(content.path, params));
  layer.set_vector_shape(content);
  patchy::mark_layer_vector_block_dirty(layer);
  const auto edited_bytes = patchy::psd::DocumentIo::write_layered_rgb8(edited);
  const auto edited_back = patchy::psd::DocumentIo::read(edited_bytes, {});
  const auto* six = live_of(edited_back, 2);
  CHECK(six != nullptr && six->kind == patchy::LiveShapeKind::Polygon);
  if (six != nullptr) {
    CHECK(six->polygon_sides == 6 && std::fabs(six->polygon_corner_radius - 12.0) < 0.01);
    CHECK(six->polygon_photoshop_record.empty());
    CHECK(std::fabs(six->left - params.left) < 0.01 && std::fabs(six->bottom - params.bottom) < 0.01);
  }
  // The plain one next to it kept its record.
  const auto* plain_back = live_of(edited_back, 1);
  CHECK(plain_back != nullptr && plain_back->kind == patchy::LiveShapeKind::Polygon &&
        !plain_back->polygon_photoshop_record.empty());
}

// GitHub #716: the shape tools' rotate. A live shape stays live through a turn its parameters
// can say (a line and a regular polygon at any angle, anything at a quarter turn), and the
// shape they then generate is the turned path; any other turn has no parameters.
void live_shape_rotation_keeps_what_its_parameters_can_say() {
  // The geometry the parameters generate equals the old geometry turned by the matrix.
  const auto same_points = [](const patchy::LiveShapeParams& before, const patchy::LiveShapeParams& after,
                              double pivot_x, double pivot_y, double degrees) {
    patchy::VectorPath turned;
    turned.subpaths = patchy::generate_live_shape_subpaths(before);
    patchy::transform_vector_path(turned, patchy::rotation_matrix_about(pivot_x, pivot_y, degrees));
    patchy::VectorPath generated;
    generated.subpaths = patchy::generate_live_shape_subpaths(after);
    const auto want = turned.bounds();
    const auto have = generated.bounds();
    if (!want.has_value() || !have.has_value()) {
      return false;
    }
    // Every turned anchor is an anchor of the regenerated shape (the knot order may differ).
    for (const auto& subpath : turned.subpaths) {
      for (const auto& anchor : subpath.anchors) {
        bool found = false;
        for (const auto& other_subpath : generated.subpaths) {
          for (const auto& other : other_subpath.anchors) {
            found = found || (std::fabs(other.anchor_x - anchor.anchor_x) < 1e-6 &&
                              std::fabs(other.anchor_y - anchor.anchor_y) < 1e-6);
          }
        }
        if (!found) {
          return false;
        }
      }
    }
    return std::fabs(want->left - have->left) < 1e-6 && std::fabs(want->top - have->top) < 1e-6 &&
           std::fabs(want->right - have->right) < 1e-6 && std::fabs(want->bottom - have->bottom) < 1e-6;
  };

  // The matrix is exact at the quarter turns: (10, 0) about the origin goes to (0, 10).
  const auto quarter = patchy::rotation_matrix_about(0.0, 0.0, 90.0);
  CHECK(quarter[0] == 0.0 && quarter[1] == 1.0 && quarter[2] == -1.0 && quarter[3] == 0.0);
  CHECK(patchy::rotation_cos_sin(-90.0).sin == -1.0 && patchy::rotation_cos_sin(180.0).cos == -1.0);
  CHECK(patchy::rotation_cos_sin(450.0).sin == 1.0 && patchy::rotation_cos_sin(360.0).cos == 1.0);

  patchy::LiveShapeParams rectangle;
  rectangle.kind = patchy::LiveShapeKind::RoundedRectangle;
  rectangle.left = 100;
  rectangle.top = 200;
  rectangle.right = 300;
  rectangle.bottom = 260;
  rectangle.corner_radii = {4.0, 8.0, 12.0, 16.0};  // TL, TR, BR, BL
  patchy::populate_live_shape_box_corners(rectangle);
  // A quarter turn clockwise about its center: the box turns and the radii go round.
  auto turned = patchy::rotate_live_shape_params(rectangle, 200.0, 230.0, 90.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(turned->left == 170.0 && turned->right == 230.0 && turned->top == 130.0 && turned->bottom == 330.0);
    CHECK(turned->corner_radii[1] == 4.0 && turned->corner_radii[2] == 8.0 && turned->corner_radii[3] == 12.0 &&
          turned->corner_radii[0] == 16.0);
    CHECK(turned->box_corners[0] == 170.0 && turned->box_corners[5] == 330.0);
    CHECK(same_points(rectangle, *turned, 200.0, 230.0, 90.0));
  }
  // About another pivot the box travels with the turn; a half turn keeps its size.
  turned = patchy::rotate_live_shape_params(rectangle, 0.0, 0.0, 180.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(turned->left == -300.0 && turned->right == -100.0 && turned->top == -260.0 && turned->bottom == -200.0);
    CHECK(turned->corner_radii[2] == 4.0 && turned->corner_radii[0] == 12.0);
    CHECK(same_points(rectangle, *turned, 0.0, 0.0, 180.0));
  }
  // No other angle is a rectangle its parameters can generate.
  CHECK(!patchy::rotate_live_shape_params(rectangle, 200.0, 230.0, 30.0).has_value());
  auto ellipse = rectangle;
  ellipse.kind = patchy::LiveShapeKind::Ellipse;
  CHECK(!patchy::rotate_live_shape_params(ellipse, 200.0, 230.0, 45.0).has_value());
  turned = patchy::rotate_live_shape_params(ellipse, 200.0, 230.0, -90.0);
  CHECK(turned.has_value() && turned->left == 170.0 && turned->bottom == 330.0);
  if (turned.has_value()) {
    CHECK(same_points(ellipse, *turned, 200.0, 230.0, -90.0));
  }

  // A regular polygon turns by any angle: its center goes round the pivot, its angle grows.
  patchy::LiveShapeParams polygon;
  polygon.kind = patchy::LiveShapeKind::Polygon;
  polygon.left = 40;
  polygon.top = 40;
  polygon.right = 160;
  polygon.bottom = 160;
  polygon.polygon_sides = 5;
  polygon.polygon_star_inset = 30;
  polygon.polygon_angle = -std::numbers::pi / 2.0;
  turned = patchy::rotate_live_shape_params(polygon, 130.0, 70.0, 30.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(patchy::live_polygon_is_regular(*turned));
    CHECK(std::fabs(turned->polygon_angle - (polygon.polygon_angle + std::numbers::pi / 6.0)) < 1e-12);
    CHECK(std::fabs((turned->right - turned->left) - 120.0) < 1e-9);
    CHECK(turned->polygon_sides == 5 && turned->polygon_star_inset == 30);
    CHECK(same_points(polygon, *turned, 130.0, 70.0, 30.0));
  }
  // A stretched polygon only at the quarter turns, where its box turns with it.
  auto stretched = polygon;
  stretched.right = 240;
  CHECK(!patchy::rotate_live_shape_params(stretched, 140.0, 100.0, 30.0).has_value());
  turned = patchy::rotate_live_shape_params(stretched, 140.0, 100.0, 90.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(turned->left == 80.0 && turned->right == 200.0 && turned->top == 0.0 && turned->bottom == 200.0);
    CHECK(same_points(stretched, *turned, 140.0, 100.0, 90.0));
  }

  // A line turns by any angle: both ends go round, the weight stays, the box is refitted.
  patchy::LiveShapeParams line;
  line.kind = patchy::LiveShapeKind::Line;
  line.line_start_x = 100;
  line.line_start_y = 100;
  line.line_end_x = 200;
  line.line_end_y = 100;
  line.line_weight = 10;
  turned = patchy::rotate_live_shape_params(line, 100.0, 100.0, 90.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(turned->line_start_x == 100.0 && turned->line_start_y == 100.0);
    CHECK(turned->line_end_x == 100.0 && turned->line_end_y == 200.0);
    CHECK(turned->line_weight == 10.0);
    CHECK(std::fabs(turned->left - 95.0) < 1e-9 && std::fabs(turned->right - 105.0) < 1e-9);
    CHECK(std::fabs(turned->top - 100.0) < 1e-9 && std::fabs(turned->bottom - 200.0) < 1e-9);
    CHECK(same_points(line, *turned, 100.0, 100.0, 90.0));
  }
  turned = patchy::rotate_live_shape_params(line, 150.0, 100.0, 37.0);
  CHECK(turned.has_value());
  if (turned.has_value()) {
    CHECK(same_points(line, *turned, 150.0, 100.0, 37.0));
  }

  // A resolved, turned shape is still the shape its parameters generate.
  patchy::VectorPath path;
  path.subpaths = patchy::generate_live_shape_subpaths(rectangle);
  const auto quarter_turned = patchy::rotate_live_shape_params(rectangle, 200.0, 230.0, 90.0);
  CHECK(quarter_turned.has_value());
  if (quarter_turned.has_value()) {
    CHECK(patchy::replace_live_shape_group(path, *quarter_turned));
    CHECK(patchy::resolve_live_shape_group(path, {*quarter_turned}, quarter_turned->index).has_value());
  }

  // Unmodeled origination (raw descriptor bytes) never turns.
  auto custom = rectangle;
  custom.raw_descriptor = {1, 2, 3};
  CHECK(!patchy::rotate_live_shape_params(custom, 0.0, 0.0, 90.0).has_value());
}

// GitHub #754: Shift on a polygon's drawing drag snaps the first vertex's direction to 15
// degree steps: the nearest step, a tie away from zero, and a polygon generated at a snapped
// angle of a quarter turn has its first vertex exactly above, below or beside its center.
void polygon_drag_angle_snaps_to_fifteen_degree_steps() {
  const double step = std::numbers::pi / 12.0;
  CHECK(patchy::kPolygonAngleSnapDegrees == 15.0);
  CHECK(patchy::snap_polygon_angle(0.0) == 0.0);
  for (int k = -24; k <= 24; ++k) {
    // A step stays, and so does anything under half a step from it.
    CHECK(std::fabs(patchy::snap_polygon_angle(k * step) - (k * step)) < 1e-12);
    CHECK(std::fabs(patchy::snap_polygon_angle((k * step) + (0.49 * step)) - (k * step)) < 1e-12);
    CHECK(std::fabs(patchy::snap_polygon_angle((k * step) - (0.49 * step)) - (k * step)) < 1e-12);
  }
  CHECK(std::fabs(patchy::snap_polygon_angle(std::atan2(-180.0, 18.0)) + (std::numbers::pi / 2.0)) < 1e-12);
  CHECK(std::fabs(patchy::snap_polygon_angle(std::atan2(-30.0, 80.0)) + step) < 1e-12);

  patchy::LiveShapeParams polygon;
  polygon.kind = patchy::LiveShapeKind::Polygon;
  polygon.left = 40;
  polygon.top = 40;
  polygon.right = 160;
  polygon.bottom = 160;
  polygon.polygon_sides = 3;
  // A drag from the center (100, 100) to (106, 20), a little right of straight up, snapped:
  // an upright triangle with its first vertex exactly above the center and a level base.
  polygon.polygon_angle = patchy::snap_polygon_angle(std::atan2(-80.0, 6.0));
  CHECK(std::fabs(polygon.polygon_angle + (std::numbers::pi / 2.0)) < 1e-12);
  const auto vertex = patchy::live_polygon_first_vertex(polygon);
  CHECK(std::fabs(vertex.x - 100.0) < 1e-9 && std::fabs(vertex.y - 40.0) < 1e-9);
  const auto anchors = patchy::generate_live_shape_subpaths(polygon).front().anchors;
  CHECK(anchors.size() == 3);
  CHECK(std::fabs(anchors[0].anchor_x - 100.0) < 1e-9 && std::fabs(anchors[0].anchor_y - 40.0) < 1e-9);
  CHECK(std::fabs(anchors[1].anchor_y - anchors[2].anchor_y) < 1e-9);  // a level base
}

// GitHub #815: Shift on the drawing drag also stops where the bottom side lies flat, which
// for some side counts (8 and 10 near upright, for example) is on no 15 degree step. The
// nearer of the two kinds of stop wins, every 15 degree step is still a stop, and a polygon
// or a star generated at a flat-bottom stop has its two lowest outer points level.
void polygon_drag_angle_shift_also_stops_at_a_flat_bottom() {
  const double pi = std::numbers::pi;
  const double degree = pi / 180.0;
  const auto lowest_two_level = [](int sides, int star_inset, double angle) {
    patchy::LiveShapeParams polygon;
    polygon.kind = patchy::LiveShapeKind::Polygon;
    polygon.left = 0.0;
    polygon.top = 0.0;
    polygon.right = 200.0;
    polygon.bottom = 200.0;
    polygon.polygon_sides = sides;
    polygon.polygon_star_inset = star_inset;
    polygon.polygon_angle = angle;
    const auto anchors = patchy::generate_live_shape_subpaths(polygon).front().anchors;
    // The outer points: every one of a polygon, every other one of a star.
    std::vector<double> ys;
    for (std::size_t i = 0; i < anchors.size(); i += star_inset > 0 ? 2 : 1) {
      ys.push_back(anchors[i].anchor_y);
    }
    std::sort(ys.begin(), ys.end());
    return ys.size() >= 2 && std::fabs(ys[ys.size() - 1] - ys[ys.size() - 2]) < 1e-9;
  };
  for (const int sides : {3, 4, 5, 6, 7, 8, 9, 10, 12, 17, 100}) {
    const double side_step = 2.0 * pi / sides;
    const double flat_base = (pi / 2.0) - (side_step / 2.0);
    for (int k = -sides; k <= sides; ++k) {
      const double flat = flat_base + (k * side_step);
      // A flat-bottom direction stays, and it is one: the bottom side is level.
      CHECK(std::fabs(patchy::snap_polygon_drag_angle(flat, sides) - flat) < 1e-12);
      CHECK(lowest_two_level(sides, 0, patchy::snap_polygon_drag_angle(flat + (0.2 * degree), sides)));
      CHECK(lowest_two_level(sides, 45, patchy::snap_polygon_drag_angle(flat - (0.2 * degree), sides)));
    }
    // Every 15 degree step is still a stop, and the result is never further than the step was.
    for (int k = -24; k <= 24; ++k) {
      const double step = k * 15.0 * degree;
      CHECK(std::fabs(patchy::snap_polygon_drag_angle(step, sides) - step) < 1e-12);
      const double near = step + (3.1 * degree);
      CHECK(std::fabs(patchy::snap_polygon_drag_angle(near, sides) - near) <= (3.1 * degree) + 1e-12);
    }
  }
  // An octagon dragged 70 degrees above the right: 15 degree steps alone gave -75 (a corner
  // at the bottom); the flat-bottom stop at -67.5 is nearer.
  CHECK(std::fabs(patchy::snap_polygon_angle(-70.0 * degree) + (75.0 * degree)) < 1e-12);
  CHECK(std::fabs(patchy::snap_polygon_drag_angle(-70.0 * degree, 8) + (67.5 * degree)) < 1e-12);
  CHECK(!lowest_two_level(8, 0, -75.0 * degree));
  CHECK(lowest_two_level(8, 0, -67.5 * degree));
  // Ten sides just off upright: -108 and -72 lay it flat, -90 stays a stop (a corner down).
  CHECK(std::fabs(patchy::snap_polygon_drag_angle(-107.0 * degree, 10) + (108.0 * degree)) < 1e-12);
  CHECK(std::fabs(patchy::snap_polygon_drag_angle(-73.0 * degree, 10) + (72.0 * degree)) < 1e-12);
  CHECK(std::fabs(patchy::snap_polygon_drag_angle(-91.0 * degree, 10) + (90.0 * degree)) < 1e-12);
  // A triangle's flat-bottom directions are 15 degree steps already: nothing changes for it.
  for (int tenth = -1800; tenth <= 1800; tenth += 7) {
    const double angle = tenth * 0.1 * degree;
    CHECK(std::fabs(patchy::snap_polygon_drag_angle(angle, 3) - patchy::snap_polygon_angle(angle)) < 1e-12);
  }
}

// GitHub #798 follow-up: a new Corner radius stops at three quarters of the generator's limit,
// so every side of a plain polygon keeps a quarter of its length straight, and a stored radius
// past that (an older document, a Photoshop polygon) still generates what it always did.
void live_polygon_edit_radius_limit_keeps_a_straight_part_of_every_side() {
  CHECK(patchy::kPolygonEditCornerRadiusShare == 0.75);
  for (const int sides : {3, 5, 6, 8, 12}) {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Polygon;
    params.left = 100.0;
    params.top = 100.0;
    params.right = 300.0;
    params.bottom = 300.0;
    params.polygon_sides = sides;
    params.polygon_angle = -std::numbers::pi / 2.0;
    const double generator_limit = patchy::live_polygon_max_corner_radius(params);
    const double edit_limit = patchy::live_polygon_edit_corner_radius_limit(params);
    CHECK(generator_limit > 0.0 && std::fabs(edit_limit - (0.75 * generator_limit)) < 1e-12);
    // A regular polygon's generator limit is its inscribed circle: every arc meets the next.
    CHECK(std::fabs(generator_limit - (100.0 * std::cos(std::numbers::pi / sides))) < 1e-9);

    auto sharp = params;
    const auto corners = patchy::generate_live_shape_subpaths(sharp).front().anchors;
    const double side =
        std::hypot(corners[1].anchor_x - corners[0].anchor_x, corners[1].anchor_y - corners[0].anchor_y);
    auto at_limit = params;
    at_limit.polygon_corner_radius = edit_limit;
    const auto rounded = patchy::generate_live_shape_subpaths(at_limit).front().anchors;
    CHECK(rounded.size() == static_cast<std::size_t>(sides) * 2);
    for (int corner = 0; corner < sides; ++corner) {
      // From one corner's arc end to the next corner's arc start: the straight part.
      const auto& arc_end = rounded[static_cast<std::size_t>((corner * 2) + 1)];
      const auto& next_start = rounded[static_cast<std::size_t>(((corner * 2) + 2) % (sides * 2))];
      const double straight =
          std::hypot(next_start.anchor_x - arc_end.anchor_x, next_start.anchor_y - arc_end.anchor_y);
      CHECK(std::fabs(straight - (0.25 * side)) < 1e-9);
      CHECK(arc_end.out_x == arc_end.anchor_x && next_start.in_y == next_start.anchor_y);  // a straight segment
    }

    // A stored radius past the edit limit is not touched by the generator: at the generator's
    // limit the arcs still meet (the circle of before), and anything larger draws the same.
    auto stored = params;
    stored.polygon_corner_radius = generator_limit;
    auto huge = params;
    huge.polygon_corner_radius = 5000.0;
    const auto stored_path = patchy::generate_live_shape_subpaths(stored);
    CHECK(stored_path == patchy::generate_live_shape_subpaths(huge));
    const auto& first_end = stored_path.front().anchors[1];
    const auto& second_start = stored_path.front().anchors[2];
    CHECK(std::hypot(second_start.anchor_x - first_end.anchor_x, second_start.anchor_y - first_end.anchor_y) < 1e-6);
    // And the reader's recognizer gives that stored radius back as it is.
    patchy::VectorPath path;
    path.subpaths = stored_path;
    const auto back = patchy::recognize_live_polygon(path);
    CHECK(back.has_value() && std::fabs(back->polygon_corner_radius - generator_limit) < 1e-6);
  }
  // A star's outer arcs: three quarters of the half side the generator allows.
  patchy::LiveShapeParams star;
  star.kind = patchy::LiveShapeKind::Polygon;
  star.right = 200.0;
  star.bottom = 200.0;
  star.polygon_sides = 5;
  star.polygon_star_inset = 50;
  CHECK(std::fabs(patchy::live_polygon_edit_corner_radius_limit(star) -
                  (0.75 * patchy::live_polygon_max_corner_radius(star))) < 1e-12);
  const auto star_outline = patchy::generate_polygon_subpath(100.0, 100.0, 100.0, 0.0, 5, 50);
  CHECK(std::fabs(patchy::polygon_edit_corner_radius_limit(star_outline, true) -
                  (0.75 * patchy::polygon_max_corner_radius(star_outline, true))) < 1e-12);
  // Other kinds have no polygon radius to limit.
  patchy::LiveShapeParams rectangle;
  rectangle.kind = patchy::LiveShapeKind::Rectangle;
  rectangle.right = 80.0;
  rectangle.bottom = 50.0;
  CHECK(patchy::live_polygon_edit_corner_radius_limit(rectangle) == 0.0);
}

// GitHub #690 follow-up: the two drag points of a live Polygon (center, first vertex) and of
// a live Line (its ends) edit the parameters the way the drawing drag sets them, the shape
// regenerates from them, and both reopen from a PSD as live shapes.
void live_shape_drag_points_edit_polygon_and_line_parameters() {
  patchy::LiveShapeParams polygon;
  polygon.kind = patchy::LiveShapeKind::Polygon;
  polygon.left = 40;
  polygon.top = 40;
  polygon.right = 160;
  polygon.bottom = 160;
  polygon.polygon_sides = 5;
  polygon.polygon_star_inset = 30;
  polygon.polygon_angle = -std::numbers::pi / 2.0;
  CHECK(patchy::live_polygon_is_regular(polygon));
  const auto center = patchy::live_polygon_center(polygon);
  CHECK(std::fabs(center.x - 100.0) < 1e-9 && std::fabs(center.y - 100.0) < 1e-9);
  auto vertex = patchy::live_polygon_first_vertex(polygon);
  CHECK(std::fabs(vertex.x - 100.0) < 1e-9 && std::fabs(vertex.y - 40.0) < 1e-9);
  const auto first_anchor = [](const patchy::LiveShapeParams& params) {
    return patchy::generate_live_shape_subpaths(params).front().anchors.front();
  };
  CHECK(std::fabs(first_anchor(polygon).anchor_x - vertex.x) < 1e-9 &&
        std::fabs(first_anchor(polygon).anchor_y - vertex.y) < 1e-9);

  // The vertex dragged to the right of the center: radius 80, angle 0, the same star.
  auto turned = polygon;
  CHECK(patchy::set_live_polygon_first_vertex(turned, 180.0, 100.0));
  CHECK(std::fabs(turned.left - 20.0) < 1e-9 && std::fabs(turned.right - 180.0) < 1e-9);
  CHECK(std::fabs(turned.top - 20.0) < 1e-9 && std::fabs(turned.bottom - 180.0) < 1e-9);
  CHECK(std::fabs(turned.polygon_angle) < 1e-12);
  CHECK(turned.polygon_sides == 5 && turned.polygon_star_inset == 30);
  CHECK(std::fabs(turned.box_corners[0] - 20.0) < 1e-9 && std::fabs(turned.box_corners[4] - 180.0) < 1e-9);
  CHECK(std::fabs(first_anchor(turned).anchor_x - 180.0) < 1e-9 &&
        std::fabs(first_anchor(turned).anchor_y - 100.0) < 1e-9);
  CHECK(patchy::generate_live_shape_subpaths(turned).front().anchors.size() == 10);
  CHECK(patchy::live_polygon_is_regular(turned));
  // With the angle snapped (Shift, GitHub #815) the vertex goes to the stops of the drawing drag
  // for the polygon's own sides, at the point's distance: 52.5 degrees below the right is a
  // flat bottom at 54 for five sides, and a 15 degree step at 60 for four.
  auto snapped = polygon;
  CHECK(patchy::set_live_polygon_first_vertex(snapped, 172.0, 194.0, true));
  CHECK(std::fabs(snapped.polygon_angle - (54.0 * std::numbers::pi / 180.0)) < 1e-12);
  CHECK(std::fabs((snapped.right - snapped.left) / 2.0 - std::hypot(72.0, 94.0)) < 1e-9);
  CHECK(snapped.polygon_sides == 5 && snapped.polygon_star_inset == 30 && patchy::live_polygon_is_regular(snapped));
  auto square = polygon;
  square.polygon_sides = 4;
  CHECK(patchy::set_live_polygon_first_vertex(square, 172.0, 194.0, true));
  CHECK(std::fabs(square.polygon_angle - patchy::snap_polygon_drag_angle(std::atan2(94.0, 72.0), 4)) < 1e-12);
  CHECK(std::fabs(square.polygon_angle - snapped.polygon_angle) > 0.05);
  auto snapped_near = polygon;
  CHECK(!patchy::set_live_polygon_first_vertex(snapped_near, 100.5, 100.0, true));
  CHECK(snapped_near == polygon);
  // A point under a pixel from the center leaves the polygon alone.
  auto untouched = polygon;
  CHECK(!patchy::set_live_polygon_first_vertex(untouched, 100.5, 100.0));
  CHECK(untouched == polygon);
  // A stretched box, or another kind, is not the drawing drag's polygon.
  auto stretched = polygon;
  stretched.right += 30.0;
  CHECK(!patchy::live_polygon_is_regular(stretched));
  auto rectangle = polygon;
  rectangle.kind = patchy::LiveShapeKind::Rectangle;
  CHECK(!patchy::live_polygon_is_regular(rectangle));

  patchy::LiveShapeParams line;
  line.kind = patchy::LiveShapeKind::Line;
  line.line_start_x = 20;
  line.line_start_y = 60;
  line.line_end_x = 180;
  line.line_end_y = 60;
  line.line_weight = 6;
  line.arrow_end = true;
  line.arrow_width = 30;
  line.arrow_length = 60;
  auto aimed = line;
  CHECK(patchy::set_live_line_point(aimed, true, 160.0, 150.0));
  CHECK(aimed.line_start_x == 20 && aimed.line_start_y == 60);
  CHECK(aimed.line_end_x == 160.0 && aimed.line_end_y == 150.0);
  CHECK(aimed.line_weight == 6 && aimed.arrow_end && !aimed.arrow_start);
  CHECK(aimed.arrow_width == 30 && aimed.arrow_length == 60);
  patchy::VectorPath aimed_path;
  aimed_path.subpaths = patchy::generate_live_shape_subpaths(aimed);
  const auto hull = aimed_path.bounds();
  CHECK(hull.has_value() && aimed.left == hull->left && aimed.top == hull->top && aimed.right == hull->right &&
        aimed.bottom == hull->bottom);
  CHECK(aimed.left <= 20.0 && aimed.right >= 160.0 && aimed.top <= 60.0 && aimed.bottom >= 150.0);
  CHECK(patchy::resolve_live_shape_group(aimed_path, {aimed}, 0).has_value());
  auto start_moved = aimed;
  CHECK(patchy::set_live_line_point(start_moved, false, 40.0, 30.0));
  CHECK(start_moved.line_start_x == 40.0 && start_moved.line_start_y == 30.0 && start_moved.line_end_x == 160.0);
  // An end within a pixel of the other end would leave no line.
  auto collapsed = aimed;
  CHECK(!patchy::set_live_line_point(collapsed, true, 20.5, 60.0));
  CHECK(collapsed == aimed);

  // Both reopen from a PSD as live shapes with the edited parameters.
  patchy::Document document(200, 200, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(200, 200, 255, 255, 255, 255));
  const auto add_shape = [&document](const std::string& name, const patchy::LiveShapeParams& params) {
    patchy::Layer shape(document.allocate_layer_id(), name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::Solid;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(200, 200), nullptr);
    document.add_layer(std::move(shape));
  };
  add_shape("Polygon 1", turned);
  add_shape("Line 1", aimed);
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document), {});
  CHECK(reread.layers().size() == 3);
  if (reread.layers().size() == 3) {
    const auto* polygon_back = reread.layers()[1].vector_shape();
    CHECK(polygon_back != nullptr && polygon_back->origination.size() == 1);
    if (polygon_back != nullptr && polygon_back->origination.size() == 1) {
      const auto& found = polygon_back->origination.front();
      CHECK(found.kind == patchy::LiveShapeKind::Polygon);
      CHECK(found.polygon_sides == 5 && found.polygon_star_inset == 30);
      CHECK(std::fabs(found.left - 20.0) < 0.01 && std::fabs(found.right - 180.0) < 0.01);
      CHECK(std::fabs(std::remainder(found.polygon_angle, 2.0 * std::numbers::pi)) < 1e-4);
      CHECK(patchy::live_polygon_is_regular(found));
    }
    const auto* line_back = reread.layers()[2].vector_shape();
    CHECK(line_back != nullptr && line_back->origination.size() == 1);
    if (line_back != nullptr && line_back->origination.size() == 1) {
      const auto found =
          patchy::resolve_live_shape_group(line_back->path, line_back->origination, line_back->origination[0].index);
      CHECK(found.has_value() && found->kind == patchy::LiveShapeKind::Line);
      CHECK(found.has_value() && std::fabs(found->line_end_x - 160.0) < 0.01 &&
            std::fabs(found->line_end_y - 150.0) < 0.01 && std::fabs(found->line_start_x - 20.0) < 0.01);
      CHECK(found.has_value() && found->arrow_end && std::fabs(found->line_weight - 6.0) < 1e-9);
    }
  }
}

// GitHub #643 follow-up: polygons drawn in Patchy (any angle, a stretched box, stars) reopen
// from a PSD as live polygons, recognized from their single outline; anything that is not
// exactly a generated polygon (a rectangle, a curve, an uneven outline, two outlines, a shape
// read with its own origination) stays as it was.
void psd_reopened_polygons_are_recognized_as_live() {
  const auto polygon = [](double left, double top, double right, double bottom, int sides, int inset,
                          double angle) {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Polygon;
    params.left = left;
    params.top = top;
    params.right = right;
    params.bottom = bottom;
    params.polygon_sides = sides;
    params.polygon_star_inset = inset;
    params.polygon_angle = angle;
    return params;
  };
  const std::vector<patchy::LiveShapeParams> live{
      polygon(20.25, 30.5, 120.25, 130.5, 6, 0, 0.7311),         // a drag at an angle
      polygon(150, 20, 390, 110, 7, 0, -std::numbers::pi / 2),   // the Create dialog's W x H box
      polygon(40, 150, 140, 250, 5, 50, -2.1),                   // a star
      polygon(200, 160, 260, 220, 4, 0, -std::numbers::pi / 2),  // a diamond
      polygon(300, 150, 380, 230, 3, 0, 1.0),                    // a triangle
      polygon(10, 300, 210, 380, 100, 12, 0.25),                 // the most sides, a star
  };
  patchy::Document document(400, 400, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(400, 400, 255, 255, 255, 255));
  const auto add_shape = [&document](const std::string& name, std::vector<patchy::PathSubpath> subpaths) {
    patchy::Layer shape(document.allocate_layer_id(), name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths = std::move(subpaths);
    content.fill.kind = patchy::VectorFillKind::Solid;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(400, 400), nullptr);
    document.add_layer(std::move(shape));
  };
  for (std::size_t i = 0; i < live.size(); ++i) {
    add_shape("Polygon " + std::to_string(i), patchy::generate_live_shape_subpaths(live[i]));
  }
  // Not polygons: an axis-aligned rectangle path, an ellipse (curves), a pentagon with one
  // vertex nudged by a pixel, and two polygons in one layer.
  patchy::LiveShapeParams rect;
  rect.kind = patchy::LiveShapeKind::Rectangle;
  rect.left = 10;
  rect.top = 10;
  rect.right = 60;
  rect.bottom = 40;
  add_shape("Rect path", patchy::generate_live_shape_subpaths(rect));
  auto ellipse = rect;
  ellipse.kind = patchy::LiveShapeKind::Ellipse;
  add_shape("Ellipse path", patchy::generate_live_shape_subpaths(ellipse));
  auto nudged = patchy::generate_live_shape_subpaths(polygon(10, 10, 90, 90, 5, 0, 0.2));
  auto& moved_anchor = nudged.front().anchors[2];
  moved_anchor.anchor_x += 1.0;
  moved_anchor.in_x = moved_anchor.anchor_x;
  moved_anchor.out_x = moved_anchor.anchor_x;
  add_shape("Uneven", std::move(nudged));
  auto two = patchy::generate_live_shape_subpaths(polygon(10, 10, 90, 90, 5, 0, 0.2));
  auto second = patchy::generate_live_shape_subpaths(polygon(100, 10, 180, 90, 5, 0, 0.2));
  second.front().shape_group = 1;
  two.push_back(second.front());
  add_shape("Two polygons", std::move(two));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const std::string bytes(written.begin(), written.end());
  CHECK(bytes.find("vogk") == std::string::npos);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == live.size() + 5);
  for (std::size_t i = 0; i < live.size(); ++i) {
    const auto* content = reread.layers()[i + 1].vector_shape();
    CHECK(content != nullptr && content->origination.size() == 1);
    if (content == nullptr || content->origination.size() != 1) continue;
    const auto& found = content->origination.front();
    CHECK(found.kind == patchy::LiveShapeKind::Polygon);
    CHECK(found.polygon_sides == live[i].polygon_sides);
    CHECK(found.polygon_star_inset == live[i].polygon_star_inset);
    CHECK(std::fabs(found.left - live[i].left) < 0.01 && std::fabs(found.right - live[i].right) < 0.01);
    CHECK(std::fabs(found.top - live[i].top) < 0.01 && std::fabs(found.bottom - live[i].bottom) < 0.01);
    const double turn = std::remainder(found.polygon_angle - live[i].polygon_angle, 2.0 * std::numbers::pi);
    CHECK(std::fabs(turn) < 1e-4);
    // Regenerating gives the same outline, so Sides and Star inset edits start from it.
    CHECK(patchy::resolve_live_shape_group(content->path, content->origination, found.index).has_value());
  }
  for (std::size_t i = live.size() + 1; i < reread.layers().size(); ++i) {
    const auto* content = reread.layers()[i].vector_shape();
    CHECK(content != nullptr && content->origination.empty());
  }
  // A live rectangle read with its own vogk keeps it (the recognizer never replaces one).
  patchy::Document live_rect(100, 100, patchy::PixelFormat::rgb8());
  patchy::Layer rect_layer(live_rect.allocate_layer_id(), "Rectangle 1", patchy::PixelBuffer());
  patchy::VectorShapeContent rect_content;
  patchy::populate_live_shape_box_corners(rect);
  rect_content.path.subpaths = patchy::generate_live_shape_subpaths(rect);
  rect_content.origination = {rect};
  rect_content.fill.kind = patchy::VectorFillKind::Solid;
  rect_layer.set_vector_shape(rect_content);
  rect_layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(rect_layer, patchy::Rect::from_size(100, 100), nullptr);
  live_rect.add_layer(std::move(rect_layer));
  const auto rect_reread =
      patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(live_rect), {});
  const auto* rect_back = rect_reread.layers().front().vector_shape();
  CHECK(rect_back != nullptr && rect_back->origination.size() == 1 &&
        rect_back->origination.front().kind == patchy::LiveShapeKind::Rectangle);
}

// GitHub #820: a star's Inner radius and Left / Right curve are generator values every point
// shares. At 0 the path is the one the generator always made, and a plain polygon keeps the
// values without using them. The Inner radius turns every indent into a circular arc of that
// radius. A curve bows one side of every point (the right side is the one that leaves the
// point clockwise): equal curves are mirror images about the point, one curve alone leaves
// the other side straight, and a bow stops before the sides of neighbouring points touch.
// GitHub #824: how far a star's Inner radius and its Left / Right curve go. The curves run to
// 200% (100 before). An edit's Inner radius reaches the whole indent on straight sides (three
// quarters before) and leaves a curved side a part of its leg, never less room than 1.52
// gave. At every limit the outline neither crosses itself nor turns back, for 3 to 40
// points, every inset and stretched boxes; a stretched star with inward curves used to
// cross itself at 100% already.
void live_star_inner_radius_ceiling_and_curve_range_keep_the_outline_clean() {
  using patchy::LiveShapeParams;
  using patchy::PathAnchor;
  CHECK(patchy::kPolygonCurveMin == -200 && patchy::kPolygonCurveMax == 200);
  const auto make_star = [](int sides, int inset, double width, double height, double angle) {
    LiveShapeParams star;
    star.kind = patchy::LiveShapeKind::Polygon;
    star.left = 100.0;
    star.top = 100.0;
    star.right = 100.0 + width;
    star.bottom = 100.0 + height;
    star.polygon_sides = sides;
    star.polygon_star_inset = inset;
    star.polygon_angle = angle;
    patchy::populate_live_shape_box_corners(star);
    return star;
  };
  const double up = -std::numbers::pi / 2.0;
  struct Point {
    double x{0.0};
    double y{0.0};
  };
  // The outline as a closed polyline: `steps` points on every curve, a straight run as its start.
  const auto flatten = [](const patchy::PathSubpath& outline, int steps) {
    std::vector<Point> points;
    const auto& knots = outline.anchors;
    for (std::size_t k = 0; k < knots.size(); ++k) {
      const auto& from = knots[k];
      const auto& to = knots[(k + 1) % knots.size()];
      const bool straight = from.out_x == from.anchor_x && from.out_y == from.anchor_y && to.in_x == to.anchor_x &&
                            to.in_y == to.anchor_y;
      for (int step = 0; step < (straight ? 1 : steps); ++step) {
        const double t = static_cast<double>(step) / steps;
        const double s = 1.0 - t;
        const double a = s * s * s, b = 3.0 * s * s * t, c = 3.0 * s * t * t, d = t * t * t;
        const Point point{(a * from.anchor_x) + (b * from.out_x) + (c * to.in_x) + (d * to.anchor_x),
                          (a * from.anchor_y) + (b * from.out_y) + (c * to.in_y) + (d * to.anchor_y)};
        if (points.empty() || std::hypot(point.x - points.back().x, point.y - points.back().y) > 1e-9) {
          points.push_back(point);
        }
      }
    }
    if (points.size() > 1 &&
        std::hypot(points.front().x - points.back().x, points.front().y - points.back().y) <= 1e-9) {
      points.pop_back();
    }
    return points;
  };
  // Proper crossings between edges of the polyline that are not neighbours.
  const auto crossings = [](const std::vector<Point>& points) {
    const auto count = points.size();
    struct Edge {
      Point a, b;
      double min_x, max_x, min_y, max_y;
      std::size_t index;
    };
    std::vector<Edge> edges;
    edges.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      const auto& a = points[i];
      const auto& b = points[(i + 1) % count];
      edges.push_back({a, b, std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.y, b.y), std::max(a.y, b.y), i});
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& left, const Edge& right) {
      return left.min_x != right.min_x ? left.min_x < right.min_x : left.index < right.index;
    });
    const auto orient = [](const Point& a, const Point& b, const Point& c) {
      return ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
    };
    constexpr double kEpsilon = 1e-7;
    int found = 0;
    for (std::size_t i = 0; i < edges.size(); ++i) {
      for (std::size_t j = i + 1; j < edges.size() && edges[j].min_x <= edges[i].max_x; ++j) {
        const auto& e = edges[i];
        const auto& f = edges[j];
        if (f.min_y > e.max_y || f.max_y < e.min_y) continue;
        const auto apart = e.index > f.index ? e.index - f.index : f.index - e.index;
        if (apart <= 1 || apart >= count - 1) continue;
        const double o1 = orient(e.a, e.b, f.a), o2 = orient(e.a, e.b, f.b);
        const double o3 = orient(f.a, f.b, e.a), o4 = orient(f.a, f.b, e.b);
        if (((o1 > kEpsilon && o2 < -kEpsilon) || (o1 < -kEpsilon && o2 > kEpsilon)) &&
            ((o3 > kEpsilon && o4 < -kEpsilon) || (o3 < -kEpsilon && o4 > kEpsilon))) {
          ++found;
        }
      }
    }
    return found;
  };
  const auto outline_of = [](const LiveShapeParams& params) {
    auto generated = patchy::generate_live_shape_subpaths(params);
    CHECK(generated.size() == 1);
    return generated.empty() ? patchy::PathSubpath{} : generated.front();
  };

  // Straight sides: an edit takes the whole indent, and each arc then ends at its side's middle.
  {
    auto star = make_star(5, 50, 200.0, 200.0, up);
    const auto sharp = outline_of(star);
    const double whole = patchy::live_polygon_max_inner_radius(star);
    CHECK(whole > 10.0);
    CHECK(std::fabs(patchy::live_polygon_edit_inner_radius_limit(star) - whole) < 1e-12);
    patchy::set_live_polygon_inner_radius(star, 6465.0);  // the reporter's field value
    CHECK(std::fabs(star.polygon_inner_radius - whole) < 1e-12);
    const auto rounded = outline_of(star);
    CHECK(sharp.anchors.size() == 10 && rounded.anchors.size() == 15);
    if (sharp.anchors.size() == 10 && rounded.anchors.size() == 15) {
      // Point 0, then indent 1's arc: its start is the middle of the side from point 0.
      const double middle_x = (sharp.anchors[0].anchor_x + sharp.anchors[1].anchor_x) / 2.0;
      const double middle_y = (sharp.anchors[0].anchor_y + sharp.anchors[1].anchor_y) / 2.0;
      CHECK(std::hypot(rounded.anchors[1].anchor_x - middle_x, rounded.anchors[1].anchor_y - middle_y) < 1e-9);
    }
    CHECK(crossings(flatten(rounded, 16)) == 0);
    // The fields show what is drawn: a stored value past the indents reads as the indents' whole.
    auto stored = star;
    stored.polygon_inner_radius = 10571.0;
    CHECK(std::fabs(patchy::live_polygon_used_inner_radius(stored) - whole) < 1e-12);
    stored.polygon_corner_radius = 9000.0;
    CHECK(std::fabs(patchy::live_polygon_used_corner_radius(stored) - patchy::live_polygon_max_corner_radius(stored)) <
          1e-12);
    // A plain polygon keeps its Inner radius, as typed, for the star it may become.
    stored.polygon_star_inset = 0;
    CHECK(patchy::live_polygon_used_inner_radius(stored) == 10571.0);
    CHECK(patchy::live_polygon_edit_inner_radius_limit(stored) == 0.0);
  }

  // Curved sides keep a part of the leg: three quarters of the indent at 100%, as 1.52 had
  // it, more with less curve, and never less than three quarters up to 100%.
  {
    auto star = make_star(5, 20, 200.0, 200.0, up);
    double previous_share = 1.0;
    for (const int curve : {0, 10, 25, 50, 75, 100}) {
      star.polygon_left_curve = curve;
      star.polygon_right_curve = curve;
      const double share =
          patchy::live_polygon_edit_inner_radius_limit(star) / patchy::live_polygon_max_inner_radius(star);
      CHECK(share <= previous_share + 1e-12 && share >= 0.75 - 1e-9);
      CHECK(curve != 0 || std::fabs(share - 1.0) < 1e-12);
      CHECK(curve != 100 || std::fabs(share - 0.75) < 1e-9);
      previous_share = share;
    }
    for (const int left : {-100, -60, -20, 0, 35, 80, 100}) {
      for (const int right : {-100, -45, 0, 15, 70, 100}) {
        for (const int inset : {5, 20, 50, 80}) {
          auto other = make_star(7, inset, 200.0, 200.0, up);
          other.polygon_left_curve = left;
          other.polygon_right_curve = right;
          CHECK(patchy::live_polygon_edit_inner_radius_limit(other) >=
                (0.75 * patchy::live_polygon_max_inner_radius(other)) - 1e-9);
        }
      }
    }
    // Past 100% the side keeps more: the limit is under three quarters, and above half.
    star.polygon_left_curve = 200;
    star.polygon_right_curve = 200;
    const double far_share =
        patchy::live_polygon_edit_inner_radius_limit(star) / patchy::live_polygon_max_inner_radius(star);
    CHECK(far_share < 0.75 && far_share > 0.5);
  }

  // 200% bows further than 100%, and the range ends there. A shallow star takes all of it:
  // the middle of a side stands off it by half the side's length. The report's star (18
  // points, Star inset 14%) takes what its indents leave, a quarter more than at 100%.
  {
    const auto area = [&](LiveShapeParams star, int curve) {
      star.polygon_left_curve = curve;
      star.polygon_right_curve = curve;
      const auto points = flatten(outline_of(star), 32);
      double twice = 0.0;
      for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& a = points[i];
        const auto& b = points[(i + 1) % points.size()];
        twice += (a.x * b.y) - (a.y * b.x);
      }
      return std::fabs(twice) / 2.0;
    };
    const auto shallow = make_star(5, 20, 300.0, 300.0, up);
    const double gain_100 = area(shallow, 100) - area(shallow, 0);
    const double gain_200 = area(shallow, 200) - area(shallow, 0);
    CHECK(gain_100 > 1000.0 && std::fabs((gain_200 / gain_100) - 2.0) < 0.01);  // a side's bulge is 2/3 chord x bow
    CHECK(area(shallow, 260) == area(shallow, 200));  // a value past the range draws as 200
    const auto reported = make_star(18, 14, 300.0, 300.0, up);
    const double reported_gain = (area(reported, 200) - area(reported, 0)) / (area(reported, 100) - area(reported, 0));
    CHECK(reported_gain > 1.2 && reported_gain < 1.3);
    {
      auto petals = shallow;
      petals.polygon_left_curve = 200;
      petals.polygon_right_curve = 200;
      const auto sharp = outline_of(shallow);
      const auto bowed = outline_of(petals);
      CHECK(sharp.anchors.size() == 10 && bowed.anchors.size() == 10);
      if (sharp.anchors.size() == 10 && bowed.anchors.size() == 10) {
        const double side = std::hypot(sharp.anchors[1].anchor_x - sharp.anchors[0].anchor_x,
                                       sharp.anchors[1].anchor_y - sharp.anchors[0].anchor_y);
        // The middle of the curve from point 0 to indent 1 (t = 0.5 of the cubic).
        const auto& from = bowed.anchors[0];
        const auto& to = bowed.anchors[1];
        const double middle_x = (from.anchor_x + (3.0 * from.out_x) + (3.0 * to.in_x) + to.anchor_x) / 8.0;
        const double middle_y = (from.anchor_y + (3.0 * from.out_y) + (3.0 * to.in_y) + to.anchor_y) / 8.0;
        const double chord_x = (sharp.anchors[0].anchor_x + sharp.anchors[1].anchor_x) / 2.0;
        const double chord_y = (sharp.anchors[0].anchor_y + sharp.anchors[1].anchor_y) / 2.0;
        CHECK(std::fabs(std::hypot(middle_x - chord_x, middle_y - chord_y) - (side / 2.0)) < 1e-9);
      }
    }
  }

  // A stretched star whose inward curves crossed each other in 1.52 (3 points, 100 x 400).
  {
    auto tall = make_star(3, 1, 100.0, 400.0, up);
    tall.polygon_left_curve = -100;
    tall.polygon_right_curve = -100;
    CHECK(crossings(flatten(outline_of(tall), 24)) == 0);
  }

  // The sweep: every limit at once never crosses and stays finite.
  int cases = 0;
  int crossed = 0;
  const std::pair<int, int> curve_pairs[] = {{200, 200}, {-200, -200}, {200, -200}, {-200, 200}, {200, 0},
                                             {0, -200},  {100, 200},   {-200, -90}, {0, 0}};
  struct Box {
    double width, height, angle;
  };
  const Box boxes[] = {{200.0, 200.0, up}, {600.0, 200.0, up}, {600.0, 200.0, 0.3}, {200.0, 800.0, up},
                       {200.0, 800.0, 0.3}};
  for (const int sides : {3, 4, 5, 6, 8, 12, 18, 30, 40}) {
    for (const int inset : {1, 5, 14, 30, 50, 70, 90, 99}) {
      for (const auto& [left, right] : curve_pairs) {
        for (const auto& box : boxes) {
          for (const bool round_points : {false, true}) {
            auto star = make_star(sides, inset, box.width, box.height, box.angle);
            star.polygon_left_curve = left;
            star.polygon_right_curve = right;
            if (round_points) {
              star.polygon_corner_radius = patchy::live_polygon_edit_corner_radius_limit(star);
            }
            patchy::set_live_polygon_inner_radius(star, 30000.0);
            CHECK(star.polygon_inner_radius <= patchy::live_polygon_max_inner_radius(star) + 1e-9);
            const auto outline = outline_of(star);
            bool finite = !outline.anchors.empty();
            for (const auto& knot : outline.anchors) {
              finite = finite && std::isfinite(knot.anchor_x) && std::isfinite(knot.anchor_y) &&
                       std::isfinite(knot.in_x) && std::isfinite(knot.in_y) && std::isfinite(knot.out_x) &&
                       std::isfinite(knot.out_y);
            }
            CHECK(finite);
            ++cases;
            if (crossings(flatten(outline, sides > 18 ? 8 : 12)) != 0) {
              ++crossed;
            }
          }
        }
      }
    }
  }
  CHECK(cases == 9 * 8 * 9 * 5 * 2);
  CHECK(crossed == 0);
}

// GitHub #834: a star's Radius limit against one curve. A point's arc sits between its two
// legs, so the limit is the shorter leg times the tangent of half the point's angle, and a
// curve turns one leg. The reporter saw 26.7 px at a curve of 20% and 13.3 px at -8%, on an
// 18-point star with Star inset 81%: on a star that sharp a bow reaches its stop (the place
// where neighbouring sides would touch) within a few percent, inward by about -3% and outward
// by about 20%, and between the two stops the point's angle doubles. The limit crosses that
// ramp without a step, at 0 as anywhere else, and is flat outside it. The Inner radius limit
// follows the same way, and its small ceiling at two outward curves is the slit they leave.
void live_star_radius_limit_follows_a_curve_without_a_step() {
  using patchy::LiveShapeParams;
  const auto make_star = [](int sides, int inset, double width, double height, double angle) {
    LiveShapeParams star;
    star.kind = patchy::LiveShapeKind::Polygon;
    star.left = 100.0;
    star.top = 100.0;
    star.right = 100.0 + width;
    star.bottom = 100.0 + height;
    star.polygon_sides = sides;
    star.polygon_star_inset = inset;
    star.polygon_angle = angle;
    patchy::populate_live_shape_box_corners(star);
    return star;
  };
  const double up = -std::numbers::pi / 2.0;
  // The shortest and the longest side of the star's sharp outline.
  const auto side_lengths = [](const LiveShapeParams& star) {
    const auto generated = patchy::generate_live_shape_subpaths(star);
    CHECK(generated.size() == 1);
    std::pair<double, double> lengths{std::numeric_limits<double>::infinity(), 0.0};
    if (generated.size() != 1) return lengths;
    const auto& knots = generated.front().anchors;
    for (std::size_t i = 0; i < knots.size(); ++i) {
      const auto& to = knots[(i + 1) % knots.size()];
      const double length = std::hypot(to.anchor_x - knots[i].anchor_x, to.anchor_y - knots[i].anchor_y);
      lengths.first = std::min(lengths.first, length);
      lengths.second = std::max(lengths.second, length);
    }
    return lengths;
  };
  const auto with_curves = [](LiveShapeParams star, int left, int right) {
    star.polygon_left_curve = left;
    star.polygon_right_curve = right;
    return star;
  };

  // The report's star, in its stretched box, the other curve at 200%.
  {
    const auto star = make_star(18, 81, 699.0, 488.0, up);
    const double longest = side_lengths(star).second;
    for (const bool sweep_left : {false, true}) {
      const auto limit = [&](int curve) {
        return patchy::live_polygon_max_corner_radius(sweep_left ? with_curves(star, curve, 200)
                                                                 : with_curves(star, 200, curve));
      };
      // Flat where the bow is at its stop: every value the recording set is on one of these.
      CHECK(std::fabs(limit(-200) - limit(-63)) < 1e-9 && std::fabs(limit(-63) - limit(-8)) < 1e-9);
      CHECK(std::fabs(limit(31) - limit(20)) < 1e-9 && std::fabs(limit(200) - limit(20)) < 1e-9);
      // The whole ramp between them is the halving the recording shows.
      CHECK(limit(200) > 1.9 * limit(-200) && limit(200) < 2.1 * limit(-200));
      CHECK(limit(-8) < limit(-2) && limit(-2) < limit(0) && limit(0) < limit(2) && limit(2) < limit(8) &&
            limit(8) < limit(20));
      // No step at 0: a percent below it costs what a percent above it gains.
      const double below = limit(0) - limit(-1);
      const double above = limit(1) - limit(0);
      CHECK(below > 0.0 && above > 0.0 && std::fabs(below - above) < 0.1 * above);
      CHECK(limit(0) - limit(-2) < 0.15 * limit(0) && limit(2) - limit(0) < 0.15 * limit(0));
      double previous = limit(-200);
      for (int curve = -199; curve <= 200; ++curve) {
        const double here = limit(curve);
        CHECK(here >= previous - 1e-9);  // never down as the curve goes up
        CHECK(here - previous < 0.004 * longest);  // about a pixel on this star
        previous = here;
      }
      // The fields show the drawn radius: a stored 32 px reads as the limit all the way, a
      // stored 5 px as itself.
      for (const int curve : {-63, -8, -2, 0, 2, 8, 20, 200}) {
        auto stored = sweep_left ? with_curves(star, curve, 200) : with_curves(star, 200, curve);
        stored.polygon_corner_radius = 32.0;
        CHECK(limit(curve) < 32.0 && std::fabs(patchy::live_polygon_used_corner_radius(stored) - limit(curve)) < 1e-12);
        stored.polygon_corner_radius = 5.0;
        CHECK(patchy::live_polygon_used_corner_radius(stored) == 5.0);
      }
    }
    // The Inner radius limit crosses 0 the same way, and two outward curves at their stops
    // leave each indent a slit: an arc there is small whatever the field asks for.
    const auto inner = [&](int curve) { return patchy::live_polygon_max_inner_radius(with_curves(star, 200, curve)); };
    const double inner_below = inner(-1) - inner(0);
    const double inner_above = inner(0) - inner(1);
    CHECK(inner_below > 0.0 && inner_above > 0.0 && std::fabs(inner_below - inner_above) < 0.1 * inner_above);
    CHECK(inner(200) > 0.5 && inner(200) < 0.25 * inner(0));
    CHECK(std::fabs(inner(200) - inner(20)) < 1e-9);
  }

  // Every pointed star: one percent of a curve never moves the Radius limit by more than a
  // hundredth of the star's longest side, and never brings it down by more than the little a
  // bowed leg shortens. (A point two outward curves have made nearly flat has no corner left
  // to round and its limit runs off, so the sweep looks at limits under half the shortest side.)
  struct Box {
    double width, height, angle;
  };
  const Box boxes[] = {{400.0, 400.0, up}, {699.0, 488.0, 0.3}, {200.0, 800.0, up}};
  int steps = 0;
  double largest_step = 0.0;
  double largest_drop = 0.0;
  for (const int sides : {3, 5, 8, 18, 40}) {
    for (const int inset : {1, 19, 50, 81, 99}) {
      for (const auto& box : boxes) {
        const auto star = make_star(sides, inset, box.width, box.height, box.angle);
        const auto [shortest, longest] = side_lengths(star);
        CHECK(shortest > 0.0 && std::isfinite(shortest));
        for (const int other : {-200, 0, 200}) {
          for (const bool sweep_left : {false, true}) {
            double previous = -1.0;
            for (int curve = -200; curve <= 200; ++curve) {
              const double here = patchy::live_polygon_max_corner_radius(
                  sweep_left ? with_curves(star, curve, other) : with_curves(star, other, curve));
              CHECK(std::isfinite(here) && here >= 0.0);
              if (previous >= 0.0 && std::max(previous, here) < shortest / 2.0) {
                largest_step = std::max(largest_step, std::fabs(here - previous) / longest);
                largest_drop = std::max(largest_drop, (previous - here) / longest);
                ++steps;
              }
              previous = here;
            }
          }
        }
      }
    }
  }
  CHECK(steps > 100000);
  CHECK(largest_step < 0.01);
  CHECK(largest_drop < 0.001);
}

void live_star_inner_radius_and_curves_shape_every_point_alike() {
  using patchy::LiveShapeParams;
  using patchy::PathAnchor;
  LiveShapeParams star;
  star.kind = patchy::LiveShapeKind::Polygon;
  star.left = 100.0;
  star.top = 100.0;
  star.right = 300.0;
  star.bottom = 300.0;
  star.polygon_sides = 5;
  star.polygon_star_inset = 50;
  star.polygon_angle = -std::numbers::pi / 2.0;  // the first point up
  const double cx = 200.0, cy = 200.0;
  const auto outline = [](const LiveShapeParams& params) {
    auto generated = patchy::generate_live_shape_subpaths(params);
    CHECK(generated.size() == 1);
    return generated.empty() ? patchy::PathSubpath{} : generated.front();
  };
  const auto distance = [](double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by); };
  const auto has_in = [](const PathAnchor& a) { return a.in_x != a.anchor_x || a.in_y != a.anchor_y; };
  const auto has_out = [](const PathAnchor& a) { return a.out_x != a.anchor_x || a.out_y != a.anchor_y; };
  // The point at `t` on the cubic from one knot to the next.
  const auto curve_point = [](const PathAnchor& from, const PathAnchor& to, double t) {
    const double s = 1.0 - t;
    const double a = s * s * s, b = 3.0 * s * s * t, c = 3.0 * s * t * t, d = t * t * t;
    return std::pair{(a * from.anchor_x) + (b * from.out_x) + (c * to.in_x) + (d * to.anchor_x),
                     (a * from.anchor_y) + (b * from.out_y) + (c * to.in_y) + (d * to.anchor_y)};
  };
  const auto cross = [](double ax, double ay, double bx, double by) { return (ax * by) - (ay * bx); };

  const auto sharp = outline(star);
  CHECK(sharp.anchors.size() == 10);
  CHECK(!patchy::live_polygon_star_shaping_active(star));
  if (sharp.anchors.size() != 10) return;

  // A plain polygon keeps the values and its path.
  auto pentagon = star;
  pentagon.polygon_star_inset = 0;
  const auto pentagon_outline = outline(pentagon);
  pentagon.polygon_inner_radius = 12.0;
  pentagon.polygon_left_curve = 40;
  pentagon.polygon_right_curve = -30;
  CHECK(!patchy::live_polygon_star_shaping_active(pentagon));
  CHECK(outline(pentagon) == pentagon_outline);
  CHECK(patchy::live_polygon_max_inner_radius(pentagon) == 0.0);

  // Inner radius: each indent is two knots of a circular arc, each point stays one sharp knot.
  auto inner = star;
  inner.polygon_inner_radius = 8.0;
  CHECK(patchy::live_polygon_star_shaping_active(inner));
  const auto indents = outline(inner);
  CHECK(indents.anchors.size() == 15);
  if (indents.anchors.size() != 15) return;
  double first_tangent = 0.0;
  for (std::size_t k = 0; k < 5; ++k) {
    const auto& point = indents.anchors[3 * k];
    const auto& arc_start = indents.anchors[(3 * k) + 1];
    const auto& arc_end = indents.anchors[(3 * k) + 2];
    const auto& sharp_point = sharp.anchors[2 * k];
    const auto& sharp_indent = sharp.anchors[(2 * k) + 1];
    CHECK(distance(point.anchor_x, point.anchor_y, sharp_point.anchor_x, sharp_point.anchor_y) < 1e-12);
    CHECK(!has_in(point) && !has_out(point));
    const double tangent_in =
        distance(arc_start.anchor_x, arc_start.anchor_y, sharp_indent.anchor_x, sharp_indent.anchor_y);
    const double tangent_out =
        distance(arc_end.anchor_x, arc_end.anchor_y, sharp_indent.anchor_x, sharp_indent.anchor_y);
    CHECK(tangent_in > 1.0 && std::fabs(tangent_in - tangent_out) < 1e-9);
    if (k == 0) first_tangent = tangent_in;
    CHECK(std::fabs(tangent_in - first_tangent) < 1e-9);  // every indent alike
    // The circle of radius 8 that touches both sides of the indent.
    const double ux = (arc_start.anchor_x - sharp_indent.anchor_x) / tangent_in;
    const double uy = (arc_start.anchor_y - sharp_indent.anchor_y) / tangent_in;
    const double vx = (arc_end.anchor_x - sharp_indent.anchor_x) / tangent_out;
    const double vy = (arc_end.anchor_y - sharp_indent.anchor_y) / tangent_out;
    const double half_sine = std::sqrt((1.0 - ((ux * vx) + (uy * vy))) / 2.0);
    const double bisector = std::hypot(ux + vx, uy + vy);
    const double center_x = sharp_indent.anchor_x + ((ux + vx) / bisector * (8.0 / half_sine));
    const double center_y = sharp_indent.anchor_y + ((uy + vy) / bisector * (8.0 / half_sine));
    CHECK(std::fabs(distance(center_x, center_y, arc_start.anchor_x, arc_start.anchor_y) - 8.0) < 1e-9);
    CHECK(std::fabs(distance(center_x, center_y, arc_end.anchor_x, arc_end.anchor_y) - 8.0) < 1e-9);
    const auto [mid_x, mid_y] = curve_point(arc_start, arc_end, 0.5);
    CHECK(std::fabs(distance(center_x, center_y, mid_x, mid_y) - 8.0) < 0.01);
    CHECK(!has_in(arc_start) && !has_out(arc_end));  // the sides stay straight
  }
  // The generator rounds at most as far as the indents allow. With straight sides an edit
  // stores all of it (GitHub #824; three quarters until then).
  const double inner_max = patchy::live_polygon_max_inner_radius(star);
  CHECK(inner_max > 8.0);
  auto huge = star;
  huge.polygon_inner_radius = 1.0e6;
  auto at_max = star;
  at_max.polygon_inner_radius = inner_max;
  const auto huge_outline = outline(huge), max_outline = outline(at_max);
  CHECK(huge_outline.anchors.size() == max_outline.anchors.size());
  for (std::size_t i = 0; i < std::min(huge_outline.anchors.size(), max_outline.anchors.size()); ++i) {
    CHECK(distance(huge_outline.anchors[i].anchor_x, huge_outline.anchors[i].anchor_y,
                   max_outline.anchors[i].anchor_x, max_outline.anchors[i].anchor_y) < 1e-9);
  }
  patchy::set_live_polygon_inner_radius(huge, 1.0e6);
  CHECK(std::fabs(huge.polygon_inner_radius - inner_max) < 1e-9);
  CHECK(std::fabs(patchy::live_polygon_edit_inner_radius_limit(star) - inner_max) < 1e-12);

  // Equal curves: petals. Every knot keeps its place, each side is one curve, and the two
  // sides of a point are mirror images about the point's axis.
  auto petals = star;
  petals.polygon_left_curve = 60;
  petals.polygon_right_curve = 60;
  const auto petal = outline(petals);
  CHECK(petal.anchors.size() == 10);
  if (petal.anchors.size() != 10) return;
  const auto& top = petal.anchors[0];
  CHECK(has_in(top) && has_out(top));
  CHECK(std::fabs((top.out_x - cx) + (top.in_x - cx)) < 1e-9 && std::fabs(top.out_y - top.in_y) < 1e-9);
  const double chord_mid_x = (sharp.anchors[0].anchor_x + sharp.anchors[1].anchor_x) / 2.0;
  const double chord_mid_y = (sharp.anchors[0].anchor_y + sharp.anchors[1].anchor_y) / 2.0;
  const auto [bowed_x, bowed_y] = curve_point(petal.anchors[0], petal.anchors[1], 0.5);
  CHECK(distance(bowed_x, bowed_y, cx, cy) > distance(chord_mid_x, chord_mid_y, cx, cy) + 2.0);  // outward
  for (std::size_t k = 0; k < 5; ++k) {
    const auto& point = petal.anchors[2 * k];
    const auto& indent = petal.anchors[(2 * k) + 1];
    CHECK(distance(point.anchor_x, point.anchor_y, sharp.anchors[2 * k].anchor_x, sharp.anchors[2 * k].anchor_y) <
          1e-12);
    CHECK(std::fabs(distance(point.out_x, point.out_y, point.anchor_x, point.anchor_y) -
                    distance(top.out_x, top.out_y, top.anchor_x, top.anchor_y)) < 1e-9);
    CHECK(std::fabs(distance(point.in_x, point.in_y, point.anchor_x, point.anchor_y) -
                    distance(top.in_x, top.in_y, top.anchor_x, top.anchor_y)) < 1e-9);
    CHECK(has_in(indent) && has_out(indent));
  }
  // Below 0 a side bows inward.
  auto thin = star;
  thin.polygon_left_curve = -60;
  thin.polygon_right_curve = -60;
  const auto thinned = outline(thin);
  CHECK(thinned.anchors.size() == 10);
  if (thinned.anchors.size() != 10) return;
  const auto [inward_x, inward_y] = curve_point(thinned.anchors[0], thinned.anchors[1], 0.5);
  CHECK(distance(inward_x, inward_y, cx, cy) < distance(chord_mid_x, chord_mid_y, cx, cy) - 2.0);

  // One curve alone: a pinwheel. Right curve bows the side that leaves each point (to the
  // right of a point that is up); the side that arrives stays a straight line. Left curve is
  // its mirror image.
  auto right_only = star;
  right_only.polygon_right_curve = 60;
  const auto wheel = outline(right_only);
  auto left_only = star;
  left_only.polygon_left_curve = 60;
  const auto mirrored = outline(left_only);
  CHECK(wheel.anchors.size() == 10 && mirrored.anchors.size() == 10);
  if (wheel.anchors.size() != 10 || mirrored.anchors.size() != 10) return;
  for (std::size_t k = 0; k < 5; ++k) {
    CHECK(has_out(wheel.anchors[2 * k]) && !has_in(wheel.anchors[2 * k]));
    CHECK(has_in(wheel.anchors[(2 * k) + 1]) && !has_out(wheel.anchors[(2 * k) + 1]));
    CHECK(has_in(mirrored.anchors[2 * k]) && !has_out(mirrored.anchors[2 * k]));
    CHECK(has_out(mirrored.anchors[(2 * k) + 1]) && !has_in(mirrored.anchors[(2 * k) + 1]));
  }
  CHECK(wheel.anchors[1].anchor_x > cx && wheel.anchors[0].out_x > cx);
  CHECK(std::fabs((mirrored.anchors[0].in_x - cx) + (wheel.anchors[0].out_x - cx)) < 1e-9);
  CHECK(std::fabs(mirrored.anchors[0].in_y - wheel.anchors[0].out_y) < 1e-9);

  // Both radii on curved sides: every corner is an arc between its sides' tangents, joined
  // smoothly to the curves.
  auto both = petals;
  both.polygon_corner_radius = 5.0;
  both.polygon_inner_radius = 5.0;
  const auto full = outline(both);
  CHECK(full.anchors.size() == 20);
  for (const auto& knot : full.anchors) {
    CHECK(has_in(knot) && has_out(knot));
    const double in_x = knot.in_x - knot.anchor_x, in_y = knot.in_y - knot.anchor_y;
    const double out_x = knot.out_x - knot.anchor_x, out_y = knot.out_y - knot.anchor_y;
    CHECK(std::fabs(cross(in_x, in_y, out_x, out_y)) < 1e-9 * std::hypot(in_x, in_y) * std::hypot(out_x, out_y) + 1e-9);
    CHECK((in_x * out_x) + (in_y * out_y) < 0.0);
  }
  CHECK(patchy::live_polygon_max_corner_radius(petals) > 5.0 && patchy::live_polygon_max_inner_radius(petals) > 5.0);
  auto oversized = both;
  oversized.polygon_corner_radius = 1.0e6;
  oversized.polygon_inner_radius = 1.0e6;
  const auto capped = outline(oversized);
  CHECK(capped.anchors.size() == 20);
  for (const auto& knot : capped.anchors) {
    CHECK(std::isfinite(knot.anchor_x) && std::isfinite(knot.anchor_y) && std::isfinite(knot.in_x) &&
          std::isfinite(knot.out_y));
    CHECK(distance(knot.anchor_x, knot.anchor_y, cx, cy) < 140.0);
  }

  // A deep star at full curve: the bows stop before neighbouring sides touch, so the two
  // sides at every indent (outward) and at every point (inward) keep their order.
  auto deep = star;
  deep.polygon_star_inset = 90;
  const auto deep_sharp = outline(deep);
  deep.polygon_left_curve = 100;
  deep.polygon_right_curve = 100;
  const auto deep_out = outline(deep);
  deep.polygon_left_curve = -100;
  deep.polygon_right_curve = -100;
  const auto deep_in = outline(deep);
  CHECK(deep_sharp.anchors.size() == 10 && deep_out.anchors.size() == 10 && deep_in.anchors.size() == 10);
  if (deep_sharp.anchors.size() != 10 || deep_out.anchors.size() != 10 || deep_in.anchors.size() != 10) return;
  for (std::size_t i = 0; i < 10; ++i) {
    const auto& here = deep_sharp.anchors[i];
    const auto& previous = deep_sharp.anchors[(i + 9) % 10];
    const auto& next = deep_sharp.anchors[(i + 1) % 10];
    const double straight = cross(previous.anchor_x - here.anchor_x, previous.anchor_y - here.anchor_y,
                                  next.anchor_x - here.anchor_x, next.anchor_y - here.anchor_y);
    const auto& bowed = (i % 2 == 0 ? deep_in : deep_out).anchors[i];
    const double curved = cross(bowed.in_x - bowed.anchor_x, bowed.in_y - bowed.anchor_y,
                                bowed.out_x - bowed.anchor_x, bowed.out_y - bowed.anchor_y);
    CHECK(straight * curved > 0.0);
  }

  // A scale keeps the curves and scales both radii; the group still resolves as live, and
  // the path recognizer leaves such a star alone (its parameters travel in resource 4215).
  auto scaled = both;
  patchy::scale_live_shape_params(scaled, 2.0, 2.0, 10.0, 20.0);
  CHECK(scaled.polygon_inner_radius == 10.0 && scaled.polygon_corner_radius == 10.0);
  CHECK(scaled.polygon_left_curve == 60 && scaled.polygon_right_curve == 60);
  patchy::VectorPath path;
  path.subpaths = patchy::generate_live_shape_subpaths(both);
  CHECK(patchy::resolve_live_shape_group(path, {both}, both.index).has_value());
  CHECK(patchy::live_polygon_matches_group(path, both));
  CHECK(!patchy::recognize_live_polygon(path).has_value());
  patchy::VectorPath inner_path;
  inner_path.subpaths = patchy::generate_live_shape_subpaths(inner);
  CHECK(!patchy::recognize_live_polygon(inner_path).has_value());
}

// Compound groups: several contours sharing one shape_group are ONE shape
// filled even-odd (a donut, Convert to Shape glyph outlines, custom-shape
// stamps). Photoshop's length-record encoding, pinned on 2026-09-26 by
// byte-patched probes of Patchy's donut file (PS 2026 via COM): the group's
// lead record carries the combine op with +6 field 1 (even-odd; PS's own
// Convert to Shape writes 2 = nonzero winding), and every continuation record
// carries op 0xFFFF with +6 field 0. Writing each contour with its own op and
// +6 field 1 (Patchy before this change) made PS unite the inner circle with
// the outer one: a solid disc, whatever the winding.
patchy::PathSubpath circle_subpath(double cx, double cy, double radius, bool reverse, std::int32_t group,
                                   PathCombineOp op = PathCombineOp::Add) {
  const double k = 0.5523 * radius;
  std::vector<patchy::PathAnchor> anchors(4);
  const auto set = [&](std::size_t i, double x, double y, double in_x, double in_y, double out_x, double out_y) {
    anchors[i].anchor_x = x;
    anchors[i].anchor_y = y;
    anchors[i].in_x = in_x;
    anchors[i].in_y = in_y;
    anchors[i].out_x = out_x;
    anchors[i].out_y = out_y;
    anchors[i].smooth = true;
  };
  set(0, cx + radius, cy, cx + radius, cy - k, cx + radius, cy + k);
  set(1, cx, cy + radius, cx + k, cy + radius, cx - k, cy + radius);
  set(2, cx - radius, cy, cx - radius, cy + k, cx - radius, cy - k);
  set(3, cx, cy - radius, cx - k, cy - radius, cx + k, cy - radius);
  if (reverse) {
    std::reverse(anchors.begin(), anchors.end());
    for (auto& anchor : anchors) {
      std::swap(anchor.in_x, anchor.out_x);
      std::swap(anchor.in_y, anchor.out_y);
    }
  }
  patchy::PathSubpath subpath;
  subpath.anchors = std::move(anchors);
  subpath.closed = true;
  subpath.op = op;
  subpath.shape_group = group;
  return subpath;
}

// 320x80 canvas, five 64 px cells, one shape layer per cell over a white
// background (the fixture patchy-compound-group.psd is this document as
// written by psd_compound_group_writes_continuation_records_and_round_trips):
//   1 A: outer + inner circle, same winding, one group (hole expected)
//   2 B: outer + inner circle, inner reversed, one group (hole)
//   3 C: inner circle first, then outer, same winding, one group (hole)
//   4 D: outer + hole + island, one group (ring and island filled)
//   5 E: donut group 0 plus a separate united disc (group 1) over its right
//        side (the disc fills part of the hole; groups still combine)
patchy::Document make_compound_group_document() {
  patchy::Document document(320, 80, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(320, 80, 255, 255, 255, 255));
  const auto add_shape = [&](const char* layer_name, std::vector<patchy::PathSubpath> subpaths,
                             patchy::RgbColor color) {
    patchy::Layer shape(document.allocate_layer_id(), layer_name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths = std::move(subpaths);
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = color;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(320, 80), nullptr);
    document.add_layer(std::move(shape));
  };
  const double cy = 40.0;
  add_shape("A same-winding donut", {circle_subpath(32, cy, 28, false, 0), circle_subpath(32, cy, 14, false, 0)},
            patchy::RgbColor{220, 40, 40});
  add_shape("B opposite-winding donut",
            {circle_subpath(96, cy, 28, false, 0), circle_subpath(96, cy, 14, true, 0)},
            patchy::RgbColor{40, 160, 60});
  add_shape("C inner-first donut", {circle_subpath(160, cy, 14, false, 0), circle_subpath(160, cy, 28, false, 0)},
            patchy::RgbColor{40, 80, 220});
  add_shape("D nested island",
            {circle_subpath(224, cy, 28, false, 0), circle_subpath(224, cy, 17, false, 0),
             circle_subpath(224, cy, 7, false, 0)},
            patchy::RgbColor{230, 140, 20});
  add_shape("E donut plus united disc",
            {circle_subpath(288, cy, 28, false, 0), circle_subpath(288, cy, 14, false, 0),
             circle_subpath(304, cy, 10, false, 1)},
            patchy::RgbColor{140, 40, 180});
  return document;
}

struct PathLengthRecord {
  std::uint16_t selector{0};
  std::uint16_t knots{0};
  std::uint16_t op{0};
  std::uint16_t rule{0};  // the u16 at +6: 1 even-odd lead, 2 nonzero lead, 0 continuation
  std::uint32_t group{0};
  friend bool operator==(const PathLengthRecord&, const PathLengthRecord&) = default;
};

std::vector<PathLengthRecord> path_length_records(std::span<const std::uint8_t> payload, std::size_t offset) {
  std::vector<PathLengthRecord> records;
  const auto u16 = [&](std::size_t at) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(payload[at]) << 8U) | payload[at + 1]);
  };
  for (; offset + 26 <= payload.size(); offset += 26) {
    const auto selector = u16(offset);
    if (selector == 0 || selector == 3) {
      records.push_back(PathLengthRecord{selector, u16(offset + 2), u16(offset + 4), u16(offset + 6),
                                         patchy::test::read_u32_be_at(payload, offset + 12)});
    }
  }
  return records;
}

void check_compound_group_render(const Document& document, const char* stage) {
  CHECK(document.layers().size() == 6);
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  const auto is_white = [&](std::int32_t x, std::int32_t y) {
    const auto* px = flat.pixel(x, y);
    return px[0] == 255 && px[1] == 255 && px[2] == 255;
  };
  const auto is_color = [&](std::int32_t x, std::int32_t y, patchy::RgbColor color) {
    const auto* px = flat.pixel(x, y);
    return px[0] == color.red && px[1] == color.green && px[2] == color.blue;
  };
  const auto report = [&](bool ok, const char* what) {
    if (!ok) {
      std::fprintf(stderr, "compound group render (%s): %s\n", stage, what);
      write_rgb8_bmp_artifact(std::string("psd_compound_group_") + stage, flat);
    }
    CHECK(ok);
  };
  // Holes: every same-group inner contour is a hole regardless of winding or order.
  report(is_white(32, 40), "A hole");
  report(is_white(96, 40), "B hole");
  report(is_white(160, 40), "C hole");
  report(is_color(32 + 21, 40, patchy::RgbColor{220, 40, 40}), "A ring");
  report(is_color(96 + 21, 40, patchy::RgbColor{40, 160, 60}), "B ring");
  report(is_color(160 + 21, 40, patchy::RgbColor{40, 80, 220}), "C ring");
  // Nested even-odd: ring filled, annulus hollow, island filled.
  report(is_color(224 + 22, 40, patchy::RgbColor{230, 140, 20}), "D ring");
  report(is_white(224 + 12, 40), "D annulus");
  report(is_color(224, 40, patchy::RgbColor{230, 140, 20}), "D island");
  // A second group still unites over the compound group: the disc fills the
  // hole's right side while the left side of the hole stays open.
  report(is_color(288 + 8, 40, patchy::RgbColor{140, 40, 180}), "E disc inside hole");
  report(is_white(288 - 8, 40), "E hole left");
}

void psd_compound_group_writes_continuation_records_and_round_trips() {
  const auto document = make_compound_group_document();
  check_compound_group_render(document, "authored");
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  // The authored bytes are the fixture source (test-fixtures/psd/patchy-compound-group.psd)
  // and the Photoshop COM acceptance input.
  std::filesystem::create_directories("test-artifacts");
  std::ofstream("test-artifacts/psd_compound_group_authored.psd", std::ios::binary)
      .write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));

  const auto records_of = [&](std::int16_t layer_index) {
    const auto extra = patchy::test::psd_layer_extra_data(written, layer_index);
    const auto vmsk = patchy::test::psd_layer_block_payload(extra, "vmsk");
    CHECK(vmsk.has_value());
    return path_length_records(*vmsk, 8);  // past u32 version + u32 flags
  };
  using R = PathLengthRecord;
  const std::vector<R> donut{R{0, 4, 1, 1, 0}, R{0, 4, 0xFFFF, 0, 0}};
  CHECK(records_of(1) == donut);
  CHECK(records_of(2) == donut);
  CHECK(records_of(3) == donut);
  const std::vector<R> nested{R{0, 4, 1, 1, 0}, R{0, 4, 0xFFFF, 0, 0}, R{0, 4, 0xFFFF, 0, 0}};
  CHECK(records_of(4) == nested);
  // A new group after a continuation is a lead again: its own op, +6 field 1.
  const std::vector<R> two_groups{R{0, 4, 1, 1, 0}, R{0, 4, 0xFFFF, 0, 0}, R{0, 4, 1, 1, 1}};
  CHECK(records_of(5) == two_groups);

  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == 6);
  for (std::size_t i = 1; i < 6; ++i) {
    const auto* original = document.layers()[i].vector_shape();
    const auto* restored = reread.layers()[i].vector_shape();
    CHECK(original != nullptr && restored != nullptr);
    CHECK(restored->path.subpaths.size() == original->path.subpaths.size());
    for (std::size_t j = 0; j < original->path.subpaths.size(); ++j) {
      const auto& a = original->path.subpaths[j];
      const auto& b = restored->path.subpaths[j];
      CHECK(b.op == a.op);  // continuations inherit the lead's op on read
      CHECK(b.shape_group == a.shape_group);
      CHECK(b.closed == a.closed);
      CHECK(b.anchors.size() == a.anchors.size());
      for (std::size_t k = 0; k < a.anchors.size(); ++k) {
        CHECK(std::fabs(b.anchors[k].anchor_x - a.anchors[k].anchor_x) < 1e-4);
        CHECK(std::fabs(b.anchors[k].anchor_y - a.anchors[k].anchor_y) < 1e-4);
        CHECK(std::fabs(b.anchors[k].out_x - a.anchors[k].out_x) < 1e-4);
        CHECK(std::fabs(b.anchors[k].in_y - a.anchors[k].in_y) < 1e-4);
        CHECK(b.anchors[k].smooth == a.anchors[k].smooth);
      }
    }
  }
  check_compound_group_render(reread, "reread");
  const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                        patchy::Compositor{}.flatten_rgb8(reread));
  CHECK(metrics.max_channel_delta <= 1);  // 8.24 fixed-point anchor rounding only

  // The same record stream serves the path image resources: a work path with
  // a compound group round-trips its ops and group too.
  patchy::Document with_work_path(320, 80, patchy::PixelFormat::rgb8());
  with_work_path.add_pixel_layer("bg", patchy::test::solid_rgba(320, 80, 255, 255, 255, 255));
  patchy::VectorPath work;
  work.subpaths = {circle_subpath(32, 40, 28, false, 0), circle_subpath(32, 40, 14, true, 0),
                   circle_subpath(96, 40, 20, false, 1, PathCombineOp::Subtract)};
  with_work_path.add_path(patchy::DocumentPath(with_work_path.allocate_path_id(), "", patchy::DocumentPathKind::Work,
                                               work));
  const auto work_written = patchy::psd::DocumentIo::write_layered_rgb8(with_work_path);
  const auto work_reread = patchy::psd::DocumentIo::read(work_written, {});
  CHECK(work_reread.paths().size() == 1);
  const auto& restored_work = work_reread.paths().front().path();
  CHECK(restored_work.subpaths.size() == 3);
  CHECK(restored_work.subpaths[0].op == PathCombineOp::Add && restored_work.subpaths[0].shape_group == 0);
  CHECK(restored_work.subpaths[1].op == PathCombineOp::Add && restored_work.subpaths[1].shape_group == 0);
  CHECK(restored_work.subpaths[2].op == PathCombineOp::Subtract && restored_work.subpaths[2].shape_group == 1);
}

// patchy-compound-group.psd is the document above as Patchy writes it;
// patchy-compound-group.bmp is Photoshop 2026's flatten of that file (COM,
// 2026-09-26): every same-group inner contour is a hole, so Patchy's even-odd
// group render matches Photoshop's reading of the continuation encoding.
void psd_compound_group_fixture_matches_photoshop_flatten() {
  const auto document = read_fixture("patchy-compound-group.psd");
  check_compound_group_render(document, "fixture");
  const auto* nested = layer_at(document, 4).vector_shape();
  CHECK(nested != nullptr && nested->path.subpaths.size() == 3);
  for (const auto& subpath : nested->path.subpaths) {
    CHECK(subpath.op == PathCombineOp::Add && subpath.shape_group == 0);
  }
  check_flatten_matches_reference(document, "patchy-compound-group.bmp", "psd_compound_group");
}

// photoshop-compound-text.psd/bmp: Photoshop's OWN compound encoding (a "B8"
// text work path made into a solid-color shape layer, PS 2026 via COM,
// 2026-09-26): one group per glyph, the lead record op 1 with +6 field 2
// (nonzero winding), the two counters of each glyph as continuation records
// (op 0xFFFF, +6 field 0). Continuations inherit the lead's op on read, and
// the glyph counters are holes in both renderers (font counters wind the
// opposite way, so nonzero and even-odd agree; Patchy fills groups even-odd).
void psd_photoshop_compound_text_fixture_reads_continuations() {
  const auto document = read_fixture("photoshop-compound-text.psd");
  CHECK(document.layers().size() == 2);
  const auto* shape = layer_at(document, 1).vector_shape();
  CHECK(shape != nullptr);
  CHECK(shape->path.subpaths.size() == 6);
  for (std::size_t i = 0; i < shape->path.subpaths.size(); ++i) {
    CHECK(shape->path.subpaths[i].op == PathCombineOp::Add);
    CHECK(shape->path.subpaths[i].shape_group == (i < 3 ? 0 : 1));
  }
  // An untouched layer re-emits PS's vmsk verbatim (the nonzero +6 field 2
  // leads survive); an edited one regenerates the same group structure in
  // Patchy's form (lead op with +6 field 1, counters as continuations).
  const auto records_of = [](const std::vector<std::uint8_t>& bytes) {
    const auto extra = patchy::test::psd_layer_extra_data(bytes, 1);
    const auto vmsk = patchy::test::psd_layer_block_payload(extra, "vmsk");
    CHECK(vmsk.has_value());
    return path_length_records(*vmsk, 8);
  };
  const auto check_records = [&](const std::vector<PathLengthRecord>& records, std::uint16_t lead_rule) {
    CHECK(records.size() == 6);
    for (std::size_t i = 0; i < records.size(); ++i) {
      const bool lead = i == 0 || i == 3;
      CHECK(records[i].op == (lead ? 1 : 0xFFFF));
      CHECK(records[i].rule == (lead ? lead_rule : 0));
      CHECK(records[i].group == (i < 3 ? 0U : 1U));
    }
  };
  check_records(records_of(patchy::psd::DocumentIo::write_layered_rgb8(document)), 2);
  auto edited = document;
  patchy::mark_layer_vector_block_dirty(*edited.find_layer(edited.layers()[1].id()));
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(edited);
  check_records(records_of(written), 1);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers()[1].vector_shape()->path.subpaths.size() == 6);
  check_flatten_matches_reference(document, "photoshop-compound-text.bmp", "psd_compound_text");
  check_flatten_matches_reference(reread, "photoshop-compound-text.bmp", "psd_compound_text_rewritten");
}

void psd_open_path_strokes_legacy_export_preserves_shape() {
  // Legacy Patchy file: one open L, a dashed L, a closed triangle, and two
  // open Ls sharing a layer. Photoshop closes only that last pair on open.
  const auto document = read_fixture("patchy-open-path-strokes.psd");
  CHECK(patchy::document_has_open_path_strokes(document));
  const auto expanded = patchy::expand_open_path_strokes(document);
  CHECK(!patchy::document_has_open_path_strokes(expanded));
  const auto* original = patchy::test::find_layer_named(document.layers(), "Two open subpaths");
  const auto* native = patchy::test::find_layer_named(expanded.layers(), "Two open subpaths");
  CHECK(original != nullptr && native != nullptr);
  CHECK(original->vector_shape()->path.subpaths.size() == 2);
  CHECK(native->kind() == patchy::LayerKind::Group);
  CHECK(native->children().size() == 2);
  for (std::size_t i = 0; i < native->children().size(); ++i) {
    const auto& child = native->children()[i];
    CHECK(child.vector_shape()->stroke.enabled);
    CHECK(child.vector_shape()->path.subpaths.size() == 1);
    CHECK(!child.vector_shape()->path.subpaths[0].closed);
  }
  for (const bool psb : {false, true}) {
    patchy::psd::WriteOptions options;
    options.large_document = psb;
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document, options);
    const auto restored = patchy::psd::DocumentIo::read(written, {});
    CHECK(restored.layers().size() == document.layers().size());
    const auto* shape = patchy::test::find_layer_named(restored.layers(), "Two open subpaths");
    CHECK(shape != nullptr && shape->vector_shape() != nullptr);
    CHECK(shape->vector_shape()->parts.empty());
    CHECK(shape->vector_shape()->path == original->vector_shape()->path);
    CHECK(shape->vector_shape()->stroke == original->vector_shape()->stroke);
    const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                          patchy::Compositor{}.flatten_rgb8(restored));
    CHECK(metrics.max_channel_delta == 0);
    CHECK(written == patchy::psd::DocumentIo::write_layered_rgb8(document, options));
  }
  CHECK(original->kind() == patchy::LayerKind::Pixel);
  CHECK(original->vector_shape()->parts.empty());
}

void psd_open_path_strokes_preserve_opacity_and_foreign_edits() {
  auto document = read_fixture("patchy-open-path-strokes.psd");
  const auto* source = patchy::test::find_layer_named(std::as_const(document).layers(), "Two open subpaths");
  CHECK(source != nullptr);
  const auto id = source->id();
  auto content = *source->vector_shape();
  content.fill.kind = VectorFillKind::Solid;
  content.fill.color = {200, 180, 120};
  content.stroke.fill_enabled = true;
  content.stroke.opacity = 128.0 / 255.0;
  auto* edited = document.find_layer(id);
  edited->set_vector_shape(content);
  edited->set_opacity(192.0F / 255.0F);
  edited->set_fill_opacity(128.0F / 255.0F);
  patchy::mark_layer_vector_block_dirty(*edited);
  patchy::update_vector_shape_raster(*edited, patchy::Rect::from_size(document.width(), document.height()), nullptr);
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto restored = patchy::psd::DocumentIo::read(written, {});
  const auto* roundtrip = patchy::test::find_layer_named(restored.layers(), "Two open subpaths");
  CHECK(roundtrip != nullptr && roundtrip->vector_shape() != nullptr);
  CHECK(roundtrip->vector_shape()->fill == content.fill);
  CHECK(roundtrip->vector_shape()->path == content.path);
  CHECK(std::abs(roundtrip->vector_shape()->stroke.opacity - content.stroke.opacity) < 1e-7);
  CHECK(roundtrip->fill_opacity() == std::as_const(*edited).fill_opacity());
  const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                        patchy::Compositor{}.flatten_rgb8(restored));
  CHECK(metrics.max_channel_delta <= 1);

  auto changed = patchy::expand_open_path_strokes(document);
  auto* group = changed.find_layer(id);
  CHECK(group != nullptr);
  auto& child = group->children()[0].children()[1].children()[0];
  auto changed_stroke = *std::as_const(child).vector_shape();
  changed_stroke.stroke.content.color = {255, 0, 0};
  child.set_vector_shape(std::move(changed_stroke));
  patchy::mark_layer_vector_block_dirty(child);
  const auto foreign = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(changed), {});
  const auto* retained = patchy::test::find_layer_named(foreign.layers(), "Two open subpaths");
  CHECK(retained != nullptr && retained->kind() == patchy::LayerKind::Group);
  CHECK(retained->children()[0].children()[1].children()[0].vector_shape()->stroke.content.color.red == 255);
}

void psd_open_path_strokes_group_opacity_without_fill() {
  for (const float fill_opacity : {1.0F, 128.0F / 255.0F}) {
    auto document = read_fixture("patchy-open-path-strokes.psd");
    const auto* source = patchy::test::find_layer_named(std::as_const(document).layers(), "Two open subpaths");
    CHECK(source != nullptr);
    const auto id = source->id();
    auto content = *source->vector_shape();
    content.stroke.opacity = 128.0 / 255.0;
    content.stroke.blend_mode = patchy::BlendMode::Multiply;
    document.find_layer(id)->set_vector_shape(content);
    document.find_layer(id)->set_fill_opacity(fill_opacity);
    const auto restored = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
    const auto* layer = patchy::test::find_layer_named(restored.layers(), "Two open subpaths");
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    CHECK(layer->vector_shape()->path == content.path);
    CHECK(layer->vector_shape()->fill == content.fill);
    CHECK(!layer->vector_shape()->stroke.fill_enabled);
    CHECK(std::abs(layer->vector_shape()->stroke.opacity - content.stroke.opacity) < 1e-7);
    CHECK(layer->vector_shape()->stroke.blend_mode == content.stroke.blend_mode);
    CHECK(layer->fill_opacity() == fill_opacity);
  }
}

// GitHub #828: a shape layer with a vector mask of its own, the clip a PDF or SVG import
// gives it. A PSD shape record has one path slot and the outline is in it, so a save
// dropped the clip. It now goes out on a Pass Through group around the shape, one group
// for neighbours under the same clip, and an open gives every shape its mask back. A shape
// that is itself clipped to the layer below cannot move into a group (a PSD group cannot
// be clipped): its clip is saved as a layer mask.
patchy::Document make_clipped_shapes_document() {
  patchy::Document document(160, 80, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(160, 80, 255, 255, 255, 255));
  const patchy::Rect canvas = patchy::Rect::from_size(160, 80);
  const auto clip = [](double left, double top, double right, double bottom) {
    patchy::LayerVectorMask mask;
    patchy::LiveShapeParams rectangle;
    rectangle.kind = patchy::LiveShapeKind::Rectangle;
    rectangle.left = left;
    rectangle.top = top;
    rectangle.right = right;
    rectangle.bottom = bottom;
    mask.path.subpaths = patchy::generate_live_shape_subpaths(rectangle);
    return mask;
  };
  const auto add_shape = [&](const char* layer_name, double cx, patchy::RgbColor color,
                             const patchy::LayerVectorMask* mask) -> patchy::Layer& {
    patchy::Layer shape(document.allocate_layer_id(), layer_name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths = {circle_subpath(cx, 40, 28, false, 0)};
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = color;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::mark_layer_vector_block_dirty(shape);
    patchy::update_vector_shape_raster(shape, canvas, nullptr);
    if (mask != nullptr) {
      shape.set_vector_mask(*mask);
      patchy::update_vector_mask_raster(shape, canvas);
    }
    return document.add_layer(std::move(shape));
  };
  const auto left = clip(10, 12, 70, 68);
  const auto right = clip(92, 20, 150, 60);
  add_shape("A1", 30, patchy::RgbColor{220, 40, 40}, &left);
  auto& second = add_shape("A2", 55, patchy::RgbColor{40, 160, 60}, &left);
  second.set_opacity(0.5F);
  second.set_blend_mode(patchy::BlendMode::Multiply);
  add_shape("B1", 100, patchy::RgbColor{40, 80, 220}, &right);
  add_shape("Plain", 80, patchy::RgbColor{230, 140, 20}, nullptr);
  // A clipping run on a clipped shape: a pixel layer, and a shape with a clip of its own.
  add_shape("Base", 120, patchy::RgbColor{140, 40, 180}, &right);
  patchy::Layer member(document.allocate_layer_id(), "Member", patchy::test::solid_rgba(160, 40, 0, 0, 0, 120));
  member.set_clipped(true);
  document.add_layer(std::move(member));
  add_shape("Member shape", 130, patchy::RgbColor{250, 250, 60}, &left).set_clipped(true);
  return document;
}

// The same outline after a save: PSD stores path points as fixed-point fractions of the
// canvas, so they come back within a small fraction of a pixel.
bool same_outline(const patchy::VectorPath& a, const patchy::VectorPath& b) {
  if (a.subpaths.size() != b.subpaths.size()) {
    return false;
  }
  for (std::size_t index = 0; index < a.subpaths.size(); ++index) {
    const auto& left = a.subpaths[index];
    const auto& right = b.subpaths[index];
    if (left.closed != right.closed || left.op != right.op || left.anchors.size() != right.anchors.size()) {
      return false;
    }
    for (std::size_t point = 0; point < left.anchors.size(); ++point) {
      const auto& p = left.anchors[point];
      const auto& q = right.anchors[point];
      const double apart = std::max({std::abs(p.anchor_x - q.anchor_x), std::abs(p.anchor_y - q.anchor_y),
                                     std::abs(p.in_x - q.in_x), std::abs(p.in_y - q.in_y),
                                     std::abs(p.out_x - q.out_x), std::abs(p.out_y - q.out_y)});
      if (apart > 1e-3) {
        return false;
      }
    }
  }
  return true;
}

void psd_shape_vector_masks_round_trip_as_clip_groups() {
  const auto document = make_clipped_shapes_document();
  const auto& layers = document.layers();
  CHECK(layers.size() == 8);
  CHECK(patchy::document_has_clipped_shapes(document));

  // What other editors get: bg, a group for A1 and A2, one for B1, Plain, and one for
  // the clipping run, whose clipped shape has its clip as a layer mask.
  const auto native = patchy::expand_clipped_shapes(document);
  CHECK(!patchy::document_has_clipped_shapes(native));
  const auto& top = native.layers();
  CHECK(top.size() == 5);
  if (top.size() == 5) {
    const auto is_clip_group = [](const Layer& layer, std::size_t children) {
      return layer.kind() == patchy::LayerKind::Group && layer.blend_mode() == patchy::BlendMode::PassThrough &&
             layer.opacity() == 1.0F && layer.vector_mask() != nullptr && layer.children().size() == children &&
             patchy::compound_vector_group_kind(layer) == patchy::CompoundVectorGroupKind::ClippedShapes;
    };
    CHECK(is_clip_group(top[1], 2));
    CHECK(top[1].children()[0].name() == "A1" && top[1].children()[1].name() == "A2");
    CHECK(top[1].children()[0].vector_mask() == nullptr && top[1].children()[1].vector_mask() == nullptr);
    CHECK(top[1].children()[1].blend_mode() == patchy::BlendMode::Multiply);
    CHECK(top[1].vector_mask()->path == layers[1].vector_mask()->path);
    CHECK(is_clip_group(top[2], 1));
    CHECK(top[2].vector_mask()->path == layers[3].vector_mask()->path);
    CHECK(top[3].name() == "Plain" && top[3].kind() == patchy::LayerKind::Pixel);
    CHECK(is_clip_group(top[4], 3) && !top[4].clipped());
    if (top[4].children().size() == 3) {
      const auto& run = top[4].children();
      CHECK(run[0].name() == "Base" && !run[0].clipped() && run[0].vector_mask() == nullptr);
      CHECK(run[1].name() == "Member" && run[1].clipped());
      CHECK(run[2].name() == "Member shape" && run[2].clipped() && run[2].vector_shape() != nullptr);
      CHECK(run[2].vector_mask() == nullptr && run[2].mask().has_value());
    }
  }
  // The groups draw what the masked shapes drew, apart from the antialiased edge of a
  // clip two shapes share (one mask over both instead of one mask each).
  const patchy::Compositor compositor;
  const auto picture = compositor.flatten_rgb8(document);
  {
    const auto grouped = compositor.flatten_rgb8(native);
    CHECK(grouped.data().size() == picture.data().size());
    std::size_t different = 0;
    for (std::size_t index = 0; index < picture.data().size(); ++index) {
      different += std::abs(int(picture.data()[index]) - int(grouped.data()[index])) > 2 ? 1U : 0U;
    }
    CHECK(different * 100U < picture.data().size());
  }
  // The source document is untouched.
  CHECK(layers[1].vector_mask() != nullptr && layers[7].clipped());

  for (const bool psb : {false, true}) {
    patchy::psd::WriteOptions options;
    options.large_document = psb;
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document, options);
    CHECK(written == patchy::psd::DocumentIo::write_layered_rgb8(document, options));
    const auto restored = patchy::psd::DocumentIo::read(written, {});
    const auto& again = restored.layers();
    CHECK(again.size() == layers.size());
    if (again.size() != layers.size()) {
      continue;
    }
    for (std::size_t index = 0; index < layers.size(); ++index) {
      const auto& before = layers[index];
      const auto& after = again[index];
      CHECK(after.name() == before.name());
      CHECK(after.kind() == before.kind());
      CHECK(after.clipped() == before.clipped());
      CHECK(after.blend_mode() == before.blend_mode());
      CHECK(std::abs(after.opacity() - before.opacity()) < 0.003F);
      CHECK((after.vector_shape() != nullptr) == (before.vector_shape() != nullptr));
      // The clipped shape's clip came back as a layer mask; every other clip as it was.
      const bool baked = before.clipped() && before.vector_mask() != nullptr;
      CHECK((after.vector_mask() != nullptr) == (before.vector_mask() != nullptr && !baked));
      CHECK(after.mask().has_value() == baked);
      if (after.vector_mask() != nullptr && before.vector_mask() != nullptr) {
        CHECK(same_outline(after.vector_mask()->path, before.vector_mask()->path));
      }
      if (after.vector_shape() != nullptr && before.vector_shape() != nullptr) {
        CHECK(same_outline(after.vector_shape()->path, before.vector_shape()->path));
        CHECK(after.vector_shape()->fill.color == before.vector_shape()->fill.color);
      }
    }
    const auto metrics = rgb_diff_metrics(picture, compositor.flatten_rgb8(restored));
    CHECK(metrics.max_channel_delta <= 1);
    // A second save of what was opened says the same again.
    const auto twice = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(restored, options), {});
    CHECK(twice.layers().size() == layers.size());
    CHECK(rgb_diff_metrics(picture, compositor.flatten_rgb8(twice)).max_channel_delta <= 1);
  }

  // Photoshop drops the resource that says what the groups are when it saves: they stay
  // ordinary groups with a vector mask, drawn the same.
  {
    auto plain = native;
    const auto unmark = [](const auto& self, std::vector<Layer>& items) -> void {
      for (auto& item : items) {
        patchy::set_compound_vector_group_kind(item, patchy::CompoundVectorGroupKind::None);
        self(self, item.children());
      }
    };
    unmark(unmark, plain.layers());
    const auto foreign = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(plain), {});
    CHECK(foreign.layers().size() == 5);
    if (foreign.layers().size() == 5) {
      CHECK(foreign.layers()[1].kind() == patchy::LayerKind::Group && foreign.layers()[1].vector_mask() != nullptr);
      CHECK(foreign.layers()[1].children().size() == 2);
    }
  }
  // A group another editor changed is not folded: here one got an opacity, which the
  // shapes inside could not carry.
  {
    auto changed = native;
    changed.layers()[1].set_opacity(0.5F);
    const auto foreign = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(changed), {});
    CHECK(foreign.layers().size() == 7);
    if (foreign.layers().size() == 7) {
      const auto& kept = foreign.layers()[1];
      CHECK(kept.kind() == patchy::LayerKind::Group && kept.vector_mask() != nullptr);
      CHECK(kept.children().size() == 2 && kept.children()[0].vector_mask() == nullptr);
      // The others folded as usual.
      CHECK(foreign.layers()[2].name() == "B1" && foreign.layers()[2].vector_mask() != nullptr);
    }
  }
}

void psd_authored_none_paints_preserve_rendering() {
  for (int mode = 0; mode < 4; ++mode) {
    patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
    patchy::Layer shape(document.allocate_layer_id(), "None paint", patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 8; params.top = 8; params.right = 48; params.bottom = 48;
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.fill.kind = mode < 2 ? VectorFillKind::None : VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{220, 120, 30};
    content.stroke.fill_enabled = mode != 2;
    content.stroke.enabled = mode == 0 || mode == 3;
    content.stroke.width = 4;
    content.stroke.content.kind = mode == 3 ? VectorFillKind::None : VectorFillKind::Solid;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(64, 64), nullptr);
    document.add_layer(std::move(shape));
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
    const auto reread = patchy::psd::DocumentIo::read(written, {});
    const auto* roundtrip = reread.layers()[1].vector_shape();
    CHECK(roundtrip != nullptr);
    CHECK(roundtrip->stroke.fill_enabled == (mode == 3));
    CHECK(roundtrip->stroke.enabled == (mode == 0));
    const auto metrics = rgb_diff_metrics(patchy::Compositor{}.flatten_rgb8(document),
                                         patchy::Compositor{}.flatten_rgb8(reread));
    CHECK(metrics.max_channel_delta == 0);
  }
}

patchy::PixelBuffer checker_tile(std::int32_t size, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  patchy::PixelBuffer tile(size, size, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < size; ++y) {
    for (std::int32_t x = 0; x < size; ++x) {
      auto* px = tile.pixel(x, y);
      const bool on = ((x / 2) + (y / 2)) % 2 == 0;
      px[0] = on ? r : 255;
      px[1] = on ? g : 255;
      px[2] = on ? b : 255;
      px[3] = 255;
    }
  }
  return tile;
}

patchy::Layer make_pattern_shape_layer(patchy::Document& document, const char* fill_pattern_id,
                                       const char* stroke_pattern_id) {
  patchy::Layer shape(document.allocate_layer_id(), "Pattern Shape", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  patchy::PathSubpath rect;
  for (const auto& [x, y] : {std::pair{8.0, 8.0}, {56.0, 8.0}, {56.0, 56.0}, {8.0, 56.0}}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    rect.anchors.push_back(anchor);
  }
  content.path.subpaths.push_back(rect);
  content.fill.kind = patchy::VectorFillKind::Pattern;
  content.fill.pattern_id = fill_pattern_id;
  content.fill.pattern_name = "patchy fill pattern";
  // Non-default placement params ride PtFl's Algn/phase/Scl/Angl keys (PS
  // 27.8 order pinned by probe-pattern-params) and must round-trip.
  content.fill.pattern_scale = 1.5;
  content.fill.pattern_angle_degrees = 30.0;
  content.fill.pattern_linked = false;
  content.fill.pattern_phase_x = 10.0;
  content.fill.pattern_phase_y = 20.0;
  if (stroke_pattern_id != nullptr) {
    content.stroke.enabled = true;
    content.stroke.width = 3.0;
    content.stroke.content.kind = patchy::VectorFillKind::Pattern;
    content.stroke.content.pattern_id = stroke_pattern_id;
    content.stroke.content.pattern_name = "patchy stroke pattern";
    content.stroke.content.pattern_scale = 0.5;
    content.stroke.content.pattern_angle_degrees = -45.0;
    content.stroke.content.pattern_linked = false;
    content.stroke.content.pattern_phase_x = -3.0;
    content.stroke.content.pattern_phase_y = 7.0;
  }
  shape.set_vector_shape(content);
  shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(document.width(), document.height()),
                                     &document.metadata().patterns);
  return shape;
}

// GitHub issue 271: a Photoshop preset pattern is named with its localization key. Patchy
// shows the default text but must save the key itself, in the Patt record and in the shape
// fill's Ptrn name, so Photoshop still localizes it. The written file is the issue's hand
// test document (test-artifacts/issue271-tie-dye-pattern.psd).
void psd_pattern_preset_key_name_survives_a_save() {
  constexpr const char* kTieDyeId = "eeeeeeee-0000-0000-0000-000000000271";
  const std::string key = "$$$/Presets/Patterns/Patterns_pat/TieDye=Tie Dye";
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::PatternResource tie_dye;
  tie_dye.id = kTieDyeId;
  tie_dye.name = key;
  tie_dye.tile = checker_tile(8, 210, 60, 170);
  document.metadata().patterns.adopt(tie_dye);
  auto shape = make_pattern_shape_layer(document, kTieDyeId, nullptr);
  auto content = *shape.vector_shape();
  content.fill.pattern_name = key;
  shape.set_vector_shape(content);
  document.add_layer(std::move(shape));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::filesystem::create_directories("test-artifacts");
  {
    std::ofstream out("test-artifacts/issue271-tie-dye-pattern.psd", std::ios::binary);
    out.write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
    CHECK(out.good());
  }
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* resource = reread.metadata().patterns.find(kTieDyeId);
  CHECK(resource != nullptr);
  CHECK(resource->name == key);
  const auto* roundtrip = reread.layers()[1].vector_shape();
  CHECK(roundtrip != nullptr);
  CHECK(roundtrip->fill.pattern_id == kTieDyeId);
  CHECK(roundtrip->fill.pattern_name == key);
}

void psd_pattern_fill_shape_embeds_patt_block() {
  // The bug behind "Could not open ... because of a program error" (July
  // 2026): a shape layer's PtFl (and a vstk pattern stroke paint) referenced
  // a pattern id, but the referenced-pattern collection only looked at layer
  // STYLES, so no global Patt block was written. Photoshop hard-refuses any
  // file whose pattern reference resolves neither in the file nor in its own
  // presets.
  constexpr const char* kFillId = "aaaaaaaa-1111-2222-3333-444444444444";
  constexpr const char* kStrokeId = "bbbbbbbb-5555-6666-7777-888888888888";
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::PatternResource fill_pattern;
  fill_pattern.id = kFillId;
  fill_pattern.name = "patchy fill pattern";
  fill_pattern.tile = checker_tile(8, 200, 30, 30);
  document.metadata().patterns.adopt(fill_pattern);
  patchy::PatternResource stroke_pattern;
  stroke_pattern.id = kStrokeId;
  stroke_pattern.name = "patchy stroke pattern";
  stroke_pattern.tile = checker_tile(4, 30, 30, 200);
  document.metadata().patterns.adopt(stroke_pattern);
  document.add_layer(make_pattern_shape_layer(document, kFillId, kStrokeId));
  // A GRADIENT stroke paint (now UI-authorable) rides the same
  // strokeStyleContent writer; round-trip it beside the pattern layers.
  {
    patchy::Layer gradient_stroke(document.allocate_layer_id(), "Gradient Stroke",
                                  patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    patchy::PathSubpath rect;
    for (const auto& [x, y] : {std::pair{20.0, 20.0}, {44.0, 20.0}, {44.0, 44.0}, {20.0, 44.0}}) {
      patchy::PathAnchor anchor;
      anchor.anchor_x = anchor.in_x = anchor.out_x = x;
      anchor.anchor_y = anchor.in_y = anchor.out_y = y;
      rect.anchors.push_back(anchor);
    }
    content.path.subpaths.push_back(rect);
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{200, 60, 40};
    content.stroke.enabled = true;
    content.stroke.width = 4.0;
    content.stroke.content.kind = patchy::VectorFillKind::Gradient;
    content.stroke.content.gradient.type = patchy::LayerStyleGradientType::Linear;
    content.stroke.content.gradient.angle_degrees = 45.0F;
    content.stroke.content.gradient.color_stops = {
        patchy::GradientColorStop{0.0F, patchy::RgbColor{20, 40, 220}, 0.5F},
        patchy::GradientColorStop{1.0F, patchy::RgbColor{240, 240, 40}, 0.5F}};
    content.stroke.content.gradient.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F},
                                                   patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
    gradient_stroke.set_vector_shape(content);
    gradient_stroke.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(
        gradient_stroke, patchy::Rect::from_size(document.width(), document.height()),
        &document.metadata().patterns);
    document.add_layer(std::move(gradient_stroke));
  }

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  // Photoshop acceptance probe: dump the authored bytes for a manual COM check.
  if (const auto dump_path = patchy::environment_variable("PATCHY_DUMP_PATTERN_PSD")) {
    std::ofstream dump(*dump_path, std::ios::binary);
    dump.write(reinterpret_cast<const char*>(written.data()),
               static_cast<std::streamsize>(written.size()));
  }
  const auto patt = find_tagged_block(written, "Patt");
  CHECK(patt.has_value());
  const auto ids = patchy::psd::pattern_ids_in_block(*patt);
  CHECK(std::find(ids.begin(), ids.end(), kFillId) != ids.end());
  CHECK(std::find(ids.begin(), ids.end(), kStrokeId) != ids.end());

  const auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* fill_resource = reread.metadata().patterns.find(kFillId);
  CHECK(fill_resource != nullptr);
  CHECK(fill_resource->tile.width() == 8);
  const auto* stroke_resource = reread.metadata().patterns.find(kStrokeId);
  CHECK(stroke_resource != nullptr);
  CHECK(stroke_resource->tile.width() == 4);
  const auto* roundtrip = reread.layers()[1].vector_shape();
  CHECK(roundtrip != nullptr);
  CHECK(roundtrip->fill.kind == patchy::VectorFillKind::Pattern);
  CHECK(roundtrip->fill.pattern_id == kFillId);
  CHECK(roundtrip->stroke.content.kind == patchy::VectorFillKind::Pattern);
  CHECK(roundtrip->stroke.content.pattern_id == kStrokeId);
  // Placement params survive on both the fill and the stroke paint.
  CHECK(std::fabs(roundtrip->fill.pattern_scale - 1.5) < 1e-9);
  CHECK(std::fabs(roundtrip->fill.pattern_angle_degrees - 30.0) < 1e-9);
  CHECK(!roundtrip->fill.pattern_linked);
  CHECK(std::fabs(roundtrip->fill.pattern_phase_x - 10.0) < 1e-9);
  CHECK(std::fabs(roundtrip->fill.pattern_phase_y - 20.0) < 1e-9);
  CHECK(std::fabs(roundtrip->stroke.content.pattern_scale - 0.5) < 1e-9);
  CHECK(std::fabs(roundtrip->stroke.content.pattern_angle_degrees + 45.0) < 1e-9);
  CHECK(!roundtrip->stroke.content.pattern_linked);
  CHECK(std::fabs(roundtrip->stroke.content.pattern_phase_x + 3.0) < 1e-9);
  CHECK(std::fabs(roundtrip->stroke.content.pattern_phase_y - 7.0) < 1e-9);
  const auto* gradient_roundtrip = reread.layers()[2].vector_shape();
  CHECK(gradient_roundtrip != nullptr);
  CHECK(gradient_roundtrip->stroke.enabled);
  CHECK(gradient_roundtrip->stroke.content.kind == patchy::VectorFillKind::Gradient);
  CHECK(std::fabs(gradient_roundtrip->stroke.content.gradient.angle_degrees - 45.0F) < 0.01F);
  CHECK(gradient_roundtrip->stroke.content.gradient.color_stops.size() == 2);
  // The rendered pattern pixels survive the round trip exactly.
  const auto flat_original = patchy::Compositor{}.flatten_rgb8(document);
  const auto flat_reread = patchy::Compositor{}.flatten_rgb8(reread);
  CHECK(rgb_diff_metrics(flat_original, flat_reread).max_channel_delta == 0);
}

// A gradient fill authored without transparency stops (the scripting API's gradient paints)
// used to write an empty Trns list. Photoshop 2026 treats that as unknown data: the "discard
// unknown data to keep layers editable" prompt on open, and the gradient layer comes back
// empty (the September 2026 AI-built poster, whose background glow and header bar vanished).
// Photoshop's own gradients always carry at least two stops, so the writer supplies the two
// fully opaque end stops an absent list meant; authored stops are written as they are.
void psd_vector_gradient_fill_without_alpha_stops_writes_opaque_stops() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::Layer gradient_fill(document.allocate_layer_id(), "Glow", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  patchy::PathSubpath rect;
  for (const auto& [x, y] : {std::pair{8.0, 8.0}, {56.0, 8.0}, {56.0, 56.0}, {8.0, 56.0}}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    rect.anchors.push_back(anchor);
  }
  content.path.subpaths.push_back(rect);
  content.fill.kind = patchy::VectorFillKind::Gradient;
  content.fill.gradient.type = patchy::LayerStyleGradientType::Radial;
  content.fill.gradient.angle_degrees = 90.0F;
  content.fill.gradient.color_stops = {patchy::GradientColorStop{0.0F, patchy::RgbColor{27, 39, 102}, 0.5F},
                                       patchy::GradientColorStop{1.0F, patchy::RgbColor{11, 16, 38}, 0.5F}};
  content.fill.gradient.alpha_stops.clear();
  gradient_fill.set_vector_shape(content);
  gradient_fill.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(gradient_fill, patchy::Rect::from_size(document.width(), document.height()),
                                     &document.metadata().patterns);
  document.add_layer(std::move(gradient_fill));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == 2);
  if (reread.layers().size() != 2) {
    return;
  }
  const auto* roundtrip = reread.layers()[1].vector_shape();
  CHECK(roundtrip != nullptr);
  if (roundtrip == nullptr) {
    return;
  }
  CHECK(roundtrip->fill.kind == patchy::VectorFillKind::Gradient);
  const auto& alpha_stops = roundtrip->fill.gradient.alpha_stops;
  CHECK(alpha_stops.size() == 2);
  if (alpha_stops.size() == 2) {
    CHECK(std::fabs(alpha_stops[0].location - 0.0F) < 0.001F);
    CHECK(std::fabs(alpha_stops[0].opacity - 1.0F) < 0.001F);
    CHECK(std::fabs(alpha_stops[1].location - 1.0F) < 0.001F);
    CHECK(std::fabs(alpha_stops[1].opacity - 1.0F) < 0.001F);
  }
  CHECK(roundtrip->fill.gradient.color_stops.size() == 2);
}

// The Gradient tool's handles (GitHub issue 663) edit the same GdFl descriptor: a moved end, an
// added color and opacity stop, a moved midpoint and a deleted stop all survive a PSD round
// trip. The written file is left in test-artifacts for a Photoshop open check.
void gradient_fill_handle_edits_round_trip_through_psd() {
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  const auto canvas = patchy::Rect::from_size(kWidth, kHeight);
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(kWidth, kHeight, 255, 255, 255, 255));
  const std::vector<patchy::GradientStop> stops{patchy::GradientStop{0.0F, patchy::EditColor{20, 30, 200, 255}},
                                                patchy::GradientStop{1.0F, patchy::EditColor{250, 200, 0, 255}}};
  patchy::Layer layer(document.allocate_layer_id(), "Edited fill", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  content.fill.kind = patchy::VectorFillKind::Gradient;
  auto& gradient = content.fill.gradient;
  gradient = patchy::gradient_fill_from_drag(stops, patchy::GradientMethod::Linear, false, canvas, 10, 30, 80, 30);
  auto line = patchy::gradient_fill_line(gradient, canvas);
  line.end_x = 70.0;
  line.end_y = 55.0;
  patchy::place_gradient_fill_line(gradient, canvas, line);
  const auto added = patchy::add_gradient_color_stop(gradient, 0.4F);
  gradient.color_stops[added].color = patchy::RgbColor{230, 20, 90};
  patchy::set_gradient_color_midpoint(gradient, added, 0.3F);
  const auto faded = patchy::add_gradient_alpha_stop(gradient, 0.7F);
  gradient.alpha_stops[faded].opacity = 0.25F;
  patchy::set_gradient_alpha_midpoint(gradient, faded, 0.8F);
  (void)patchy::add_gradient_color_stop(gradient, 0.9F);
  CHECK(patchy::remove_gradient_color_stop(gradient, gradient.color_stops.size() - 2U));
  content.stroke.enabled = false;
  layer.set_vector_shape(content);
  layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(layer, canvas, &document.metadata().patterns);
  document.add_layer(std::move(layer));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::filesystem::create_directories("test-artifacts");
  {
    std::ofstream file(std::filesystem::path("test-artifacts") / "gradient_fill_handle_edits.psd", std::ios::binary);
    file.write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
  }
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == 2);
  if (reread.layers().size() != 2) {
    return;
  }
  const auto& expected = std::as_const(document).layers()[1].vector_shape()->fill.gradient;
  const auto* shape = reread.layers()[1].vector_shape();
  CHECK(shape != nullptr && shape->fill.kind == patchy::VectorFillKind::Gradient);
  if (shape == nullptr) {
    return;
  }
  const auto& actual = shape->fill.gradient;
  CHECK(std::abs(actual.angle_degrees - expected.angle_degrees) < 1e-3F);
  CHECK(std::abs(actual.scale - expected.scale) < 1e-4F);
  CHECK(std::abs(actual.offset_x_percent - expected.offset_x_percent) < 1e-3F);
  CHECK(std::abs(actual.offset_y_percent - expected.offset_y_percent) < 1e-3F);
  CHECK(actual.color_stops.size() == 3U && expected.color_stops.size() == 3U);
  CHECK(actual.alpha_stops.size() == 3U && expected.alpha_stops.size() == 3U);
  if (actual.color_stops.size() != expected.color_stops.size() ||
      actual.alpha_stops.size() != expected.alpha_stops.size()) {
    return;
  }
  for (std::size_t i = 0; i < expected.color_stops.size(); ++i) {
    CHECK(std::abs(actual.color_stops[i].location - expected.color_stops[i].location) < 0.001F);
    CHECK(actual.color_stops[i].color == expected.color_stops[i].color);
    if (i > 0) {
      CHECK(std::abs(actual.color_stops[i].midpoint - expected.color_stops[i].midpoint) < 0.01F);
    }
  }
  for (std::size_t i = 0; i < expected.alpha_stops.size(); ++i) {
    CHECK(std::abs(actual.alpha_stops[i].location - expected.alpha_stops[i].location) < 0.001F);
    CHECK(std::abs(actual.alpha_stops[i].opacity - expected.alpha_stops[i].opacity) < 0.01F);
    if (i > 0) {
      CHECK(std::abs(actual.alpha_stops[i].midpoint - expected.alpha_stops[i].midpoint) < 0.01F);
    }
  }
  const auto reread_line = patchy::gradient_fill_line(actual, canvas);
  CHECK(std::abs(reread_line.end_x - 70.0) < 0.05 && std::abs(reread_line.end_y - 55.0) < 0.05);
}

// The Gradient tool's Fill Layer mode (GitHub issue 580) writes ordinary GdFl fill layers: the
// drag's angle, scale, offsets, Reverse, Align with Layer off and the stops survive a PSD round
// trip, and the reread layers render the same pixels. The written file is left in
// test-artifacts for the Photoshop open check (docs/gradients.md).
void gradient_fill_from_drag_layers_round_trip_through_psd() {
  constexpr int kWidth = 96;
  constexpr int kHeight = 64;
  const auto canvas = patchy::Rect::from_size(kWidth, kHeight);
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(kWidth, kHeight, 255, 255, 255, 255));
  const std::vector<patchy::GradientStop> faded{patchy::GradientStop{0.0F, patchy::EditColor{20, 30, 200, 255}},
                                                patchy::GradientStop{0.35F, patchy::EditColor{250, 200, 0, 160}},
                                                patchy::GradientStop{1.0F, patchy::EditColor{200, 0, 60, 0}}};
  const auto add_fill = [&](const char* name, patchy::GradientMethod method, bool reverse, int x0, int y0, int x1,
                            int y1) -> patchy::Layer& {
    patchy::Layer layer(document.allocate_layer_id(), name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.fill.kind = patchy::VectorFillKind::Gradient;
    content.fill.gradient = patchy::gradient_fill_from_drag(faded, method, reverse, canvas, x0, y0, x1, y1);
    content.stroke.enabled = false;
    layer.set_vector_shape(content);
    layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    document.add_layer(std::move(layer));
    return document.layers().back();
  };
  auto& linear = add_fill("Linear drag", patchy::GradientMethod::Linear, true, 10, 50, 80, 12);
  linear.set_opacity(0.6F);
  auto& radial = add_fill("Radial drag", patchy::GradientMethod::Radial, false, -12, 70, 40, 20);
  radial.set_blend_mode(patchy::BlendMode::Multiply);
  patchy::PixelBuffer mask(40, 30, patchy::PixelFormat::gray8());
  mask.clear(255);
  radial.set_mask(patchy::LayerMask{patchy::Rect{30, 20, 40, 30}, mask, 0, false});
  // A drag from far off the canvas: offsets past 200% and a Scale near the 1000% limit.
  auto& far = add_fill("Far radial", patchy::GradientMethod::Radial, false, -150, -100, 200, 200);
  far.set_opacity(0.5F);
  CHECK(std::abs(far.vector_shape()->fill.gradient.offset_x_percent) > 200.0F);
  CHECK(far.vector_shape()->fill.gradient.scale > 9.0F);
  for (auto& layer : document.layers()) {
    if (layer.vector_shape() != nullptr) {
      patchy::update_vector_shape_raster(layer, canvas, &document.metadata().patterns);
    }
  }

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  std::filesystem::create_directories("test-artifacts");
  {
    std::ofstream file(std::filesystem::path("test-artifacts") / "gradient_fill_from_drag.psd", std::ios::binary);
    file.write(reinterpret_cast<const char*>(written.data()), static_cast<std::streamsize>(written.size()));
  }
  auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == 4);
  if (reread.layers().size() != 4) {
    return;
  }
  for (std::size_t index = 1; index < 4; ++index) {
    const auto& before = std::as_const(document).layers()[index];
    auto& after = reread.layers()[index];
    const auto* original = before.vector_shape();
    const auto* roundtrip = std::as_const(after).vector_shape();
    CHECK(roundtrip != nullptr);
    if (roundtrip == nullptr) {
      continue;
    }
    CHECK(roundtrip->fill.kind == patchy::VectorFillKind::Gradient);
    const auto& expected = original->fill.gradient;
    const auto& actual = roundtrip->fill.gradient;
    CHECK(actual.type == expected.type);
    CHECK(actual.reverse == expected.reverse);
    CHECK(!actual.align_with_layer);
    CHECK(actual.smoothness == 0);
    CHECK(std::abs(actual.angle_degrees - expected.angle_degrees) < 1e-3F);
    CHECK(std::abs(actual.scale - expected.scale) < 1e-4F);
    CHECK(std::abs(actual.offset_x_percent - expected.offset_x_percent) < 1e-3F);
    CHECK(std::abs(actual.offset_y_percent - expected.offset_y_percent) < 1e-3F);
    CHECK(actual.color_stops.size() == expected.color_stops.size());
    CHECK(actual.alpha_stops.size() == expected.alpha_stops.size());
    CHECK(std::abs(after.opacity() - before.opacity()) < 0.01F);
    CHECK(after.blend_mode() == before.blend_mode());
    CHECK(after.mask().has_value() == before.mask().has_value());
    patchy::update_vector_shape_raster(after, canvas, &reread.metadata().patterns);
    const auto& expected_pixels = before.pixels();
    const auto& actual_pixels = std::as_const(after).pixels();
    CHECK(after.bounds() == before.bounds());
    int worst = 0;
    for (int y = 0; y < before.bounds().height; ++y) {
      for (int x = 0; x < before.bounds().width; ++x) {
        for (int channel = 0; channel < 4; ++channel) {
          worst = std::max(worst, std::abs(static_cast<int>(expected_pixels.pixel(x, y)[channel]) -
                                           static_cast<int>(actual_pixels.pixel(x, y)[channel])));
        }
      }
    }
    CHECK(worst <= 1);
  }
}

// A Patchy-authored gradient from before the Trns fix (the committed 48x32 fixture: one gradient
// fill layer with an empty Trns list) heals on save. The reader marks the layer's blocks dirty,
// the fill payload builder refuses the byte-exact shortcut for a stop-less gradient, and the
// written block carries the two opaque stops, so Photoshop opens the re-saved file without the
// discard prompt (verified over COM, September 2026).
void psd_vector_gradient_without_transparency_stops_heals_on_save() {
  const auto document =
      patchy::psd::DocumentIo::read_file(committed_psd_fixture_path("patchy-gradient-empty-transparency.psd"));
  CHECK(document.layers().size() == 2);
  if (document.layers().size() != 2) {
    return;
  }
  const auto& glow = document.layers()[1];
  const auto* shape = glow.vector_shape();
  CHECK(shape != nullptr);
  if (shape == nullptr) {
    return;
  }
  CHECK(shape->fill.kind == patchy::VectorFillKind::Gradient);
  CHECK(shape->fill.gradient.alpha_stops.empty());
  CHECK(patchy::layer_vector_block_dirty(glow));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read(written, {});
  CHECK(reread.layers().size() == 2);
  if (reread.layers().size() != 2) {
    return;
  }
  const auto* healed = reread.layers()[1].vector_shape();
  CHECK(healed != nullptr);
  if (healed == nullptr) {
    return;
  }
  CHECK(healed->fill.kind == patchy::VectorFillKind::Gradient);
  CHECK(healed->fill.gradient.alpha_stops.size() == 2);
  if (healed->fill.gradient.alpha_stops.size() == 2) {
    CHECK(std::fabs(healed->fill.gradient.alpha_stops[0].opacity - 1.0F) < 0.001F);
    CHECK(std::fabs(healed->fill.gradient.alpha_stops[1].opacity - 1.0F) < 0.001F);
    CHECK(std::fabs(healed->fill.gradient.alpha_stops[1].location - 1.0F) < 0.001F);
  }
  CHECK(healed->fill.gradient.color_stops.size() == 2);
  // Healed once, the layer is an ordinary untouched import again.
  CHECK(!patchy::layer_vector_block_dirty(reread.layers()[1]));
}

void psd_pattern_params_probe_render_parity_if_available() {
  // PS 27.8's own render of non-default pattern placement on a full-canvas
  // pattern fill layer (angle 30 + scale 150% + phase (10,20), single-op Mk
  // authoring; local-test-fixtures/vector-probe/probe-pattern-params2.jsx).
  // Pins the reader's param parsing against a real PS file and keeps the
  // PatternTileSampler's calibrated rotation/scale/phase mapping
  // (R(angle) @ (p - anchor) / scale) honest.
  const auto path =
      patchy::test::local_format_fixture_path("vector-probe", "probe-pat-full-combo.psd");
  const auto reference_path =
      patchy::test::local_format_fixture_path("vector-probe", "probe-pat-full-combo.bmp");
  patchy::test::skip_unless_exists(path);
  patchy::test::skip_unless_exists(reference_path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  CHECK(document.layers().size() == 2);
  const auto* fill_content = layer_at(document, 1).vector_shape();
  CHECK(fill_content != nullptr);
  CHECK(fill_content->fill.kind == VectorFillKind::Pattern);
  CHECK(std::fabs(fill_content->fill.pattern_scale - 1.5) < 1e-6);
  CHECK(std::fabs(fill_content->fill.pattern_angle_degrees - 30.0) < 1e-6);
  CHECK(fill_content->fill.pattern_linked);  // Algn omitted = linked default
  CHECK(std::fabs(fill_content->fill.pattern_phase_x - 10.0) < 1e-6);
  CHECK(std::fabs(fill_content->fill.pattern_phase_y - 20.0) < 1e-6);
  // Photoshop resamples ROTATED patterns with its own soft per-cell filter
  // (shrunken cells with light gutters), so pixel-mean parity is the wrong
  // gauge here. Instead pin the placement STRUCTURE: at every reference pixel
  // that is confidently dark or light (4-neighborhood agrees), Patchy's
  // render must classify the same way. A transposed rotation or a wrong
  // anchor scores ~50% on this metric; the calibrated mapping scores ~100%.
  const auto reference_doc = patchy::bmp::DocumentIo::read_file(reference_path);
  const auto& reference = std::as_const(reference_doc).layers().front().pixels();
  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(flattened.width() == reference.width());
  CHECK(flattened.height() == reference.height());
  const auto classify = [](const std::uint8_t* px) {
    if (px[0] < 70 && px[1] < 70 && px[2] < 70) {
      return 1;  // dark cell
    }
    if (px[0] > 210 && px[1] > 210 && px[2] > 210) {
      return 0;  // light cell
    }
    return -1;  // edge/filtered
  };
  std::int64_t agreed = 0;
  std::int64_t confident = 0;
  for (std::int32_t y = 1; y < reference.height() - 1; ++y) {
    for (std::int32_t x = 1; x < reference.width() - 1; ++x) {
      const auto want = classify(reference.pixel(x, y));
      if (want < 0 || classify(reference.pixel(x - 1, y)) != want ||
          classify(reference.pixel(x + 1, y)) != want ||
          classify(reference.pixel(x, y - 1)) != want ||
          classify(reference.pixel(x, y + 1)) != want) {
        continue;
      }
      const auto* got = flattened.pixel(x, y);
      const auto luminance = (static_cast<int>(got[0]) + got[1] + got[2]) / 3;
      ++confident;
      agreed += (luminance < 128) == (want == 1) ? 1 : 0;
    }
  }
  const auto agreement = confident > 0 ? static_cast<double>(agreed) / static_cast<double>(confident) : 0.0;
  if (agreement < 0.97) {
    write_rgb8_bmp_artifact("psd_pattern_params_probe_patchy", flattened);
    write_rgb8_bmp_artifact("psd_pattern_params_probe_photoshop", reference);
    std::fprintf(stderr, "pattern-params probe: agreement %.4f (%lld/%lld)\n", agreement,
                 static_cast<long long>(agreed), static_cast<long long>(confident));
  }
  CHECK(confident > 1000);
  CHECK(agreement >= 0.97);
}

void psd_interior_overlay_vs_stroke_probe_if_available() {
  // PS 2026 render of a red Color Overlay on a blue-filled shape with a
  // centered 10 px checker pattern stroke (probe-effects-vs-stroke.jsx):
  // the overlay covers the FILL only and the vector stroke stays above it.
  const auto path =
      patchy::test::local_format_fixture_path("vector-probe", "probe-fx-sofi-center.psd");
  const auto reference_path =
      patchy::test::local_format_fixture_path("vector-probe", "probe-fx-sofi-center.bmp");
  patchy::test::skip_unless_exists(path);
  patchy::test::skip_unless_exists(reference_path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto reference_doc = patchy::bmp::DocumentIo::read_file(reference_path);
  const auto& reference = std::as_const(reference_doc).layers().front().pixels();
  const auto flattened = patchy::Compositor{}.flatten_rgb8(document);
  const auto close_to = [](const std::uint8_t* a, const std::uint8_t* b, int tolerance) {
    return std::abs(int(a[0]) - int(b[0])) <= tolerance &&
           std::abs(int(a[1]) - int(b[1])) <= tolerance &&
           std::abs(int(a[2]) - int(b[2])) <= tolerance;
  };
  // Fill center: pure overlay red in both renders.
  CHECK(flattened.pixel(48, 48)[0] > 240);
  CHECK(flattened.pixel(48, 48)[1] < 12);
  CHECK(close_to(flattened.pixel(48, 48), reference.pixel(48, 48), 8));
  // Stroke band (fill edge 24, centered width 10 spans 19..29): checker cell
  // interiors match PS byte-close and are NOT red. (48,21) is a white cell,
  // (52,21) a dark cell of the 8 px checker anchored at the origin.
  CHECK(close_to(flattened.pixel(48, 21), reference.pixel(48, 21), 12));
  CHECK(close_to(flattened.pixel(52, 21), reference.pixel(52, 21), 12));
  CHECK(flattened.pixel(52, 21)[0] < 90);   // dark cell, not overlay red
  CHECK(flattened.pixel(48, 21)[1] > 200);  // white cell, not overlay red
}

void psd_pattern_fill_missing_tile_writes_placeholder() {
  // A referenced pattern with no usable tile anywhere (poisoned store entry,
  // or no entry at all) must never leave a dangling reference: the writer
  // embeds a 1x1 fully transparent placeholder instead, which renders as no
  // paint — matching Patchy's missing-pattern render — and adopt() later
  // replaces with the real pattern (pattern_tile_is_unrenderable).
  constexpr const char* kPoisonedId = "cccccccc-1111-2222-3333-444444444444";
  constexpr const char* kAbsentId = "dddddddd-5555-6666-7777-888888888888";
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::PatternResource poisoned;
  poisoned.id = kPoisonedId;
  poisoned.name = "poisoned pattern";
  document.metadata().patterns.adopt(poisoned);  // empty tile
  document.add_layer(make_pattern_shape_layer(document, kPoisonedId, kAbsentId));

  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto patt = find_tagged_block(written, "Patt");
  CHECK(patt.has_value());
  const auto ids = patchy::psd::pattern_ids_in_block(*patt);
  CHECK(std::find(ids.begin(), ids.end(), kPoisonedId) != ids.end());
  CHECK(std::find(ids.begin(), ids.end(), kAbsentId) != ids.end());
  const auto decoded = patchy::psd::parse_patterns_block(*patt, nullptr);
  CHECK(decoded.size() == 2);
  for (const auto& resource : decoded) {
    CHECK(resource.tile.width() == 1 && resource.tile.height() == 1);
    CHECK(patchy::pattern_tile_is_unrenderable(resource.tile));
  }

  // Reopening and re-applying the real pattern heals the placeholder entry.
  auto reread = patchy::psd::DocumentIo::read(written, {});
  const auto* placeholder = reread.metadata().patterns.find(kPoisonedId);
  CHECK(placeholder != nullptr);
  CHECK(patchy::pattern_tile_is_unrenderable(placeholder->tile));
  patchy::PatternResource healed;
  healed.id = kPoisonedId;
  healed.name = "healed pattern";
  healed.tile = checker_tile(8, 10, 200, 10);
  reread.metadata().patterns.adopt(healed);
  const auto* after = reread.metadata().patterns.find(kPoisonedId);
  CHECK(after != nullptr);
  CHECK(after->tile.width() == 8);
}

void psd_partial_vogk_is_omitted_full_vogk_kept() {
  // Photoshop refuses to OPEN a file whose vogk keyDescriptorList covers only
  // some vmsk subpath groups (July 2026 byte bisection of a polygon + live
  // ellipse layer). A partially-live layer writes NO vogk/vowv; a fully-live
  // one keeps them.
  const auto make_document = [](bool add_plain_subpath) {
    patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
    patchy::Layer shape(document.allocate_layer_id(), "Mixed Shape", patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    if (add_plain_subpath) {
      patchy::PathSubpath triangle;
      for (const auto& [x, y] : {std::pair{6.0, 6.0}, {30.0, 6.0}, {18.0, 26.0}}) {
        patchy::PathAnchor anchor;
        anchor.anchor_x = anchor.in_x = anchor.out_x = x;
        anchor.anchor_y = anchor.in_y = anchor.out_y = y;
        triangle.anchors.push_back(anchor);
      }
      triangle.shape_group = 0;
      content.path.subpaths.push_back(triangle);
    }
    patchy::LiveShapeParams ellipse;
    ellipse.kind = patchy::LiveShapeKind::Ellipse;
    ellipse.left = 32;
    ellipse.top = 32;
    ellipse.right = 56;
    ellipse.bottom = 52;
    ellipse.index = add_plain_subpath ? 1 : 0;
    for (auto& subpath : patchy::generate_live_shape_subpaths(ellipse)) {
      content.path.subpaths.push_back(std::move(subpath));
    }
    content.origination = {ellipse};
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{40, 180, 90};
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(64, 64), nullptr);
    document.add_layer(std::move(shape));
    return document;
  };

  const auto mixed_written = patchy::psd::DocumentIo::write_layered_rgb8(make_document(true));
  // Photoshop acceptance probe: dump the mixed-liveness bytes for a COM check.
  if (const auto dump_path = patchy::environment_variable("PATCHY_DUMP_MIXED_PSD")) {
    std::ofstream dump(*dump_path, std::ios::binary);
    dump.write(reinterpret_cast<const char*>(mixed_written.data()),
               static_cast<std::streamsize>(mixed_written.size()));
  }
  const auto mixed_extra = patchy::test::psd_layer_extra_data(mixed_written, 1);
  CHECK(!find_tagged_block(mixed_extra, "vogk").has_value());
  CHECK(!find_tagged_block(mixed_extra, "vowv").has_value());
  CHECK(find_tagged_block(mixed_extra, "vmsk").has_value());
  const auto mixed_reread = patchy::psd::DocumentIo::read(mixed_written, {});
  const auto* mixed_shape = mixed_reread.layers()[1].vector_shape();
  CHECK(mixed_shape != nullptr);
  CHECK(mixed_shape->origination.empty());
  CHECK(mixed_shape->path.subpaths.size() == 2);

  const auto live_written = patchy::psd::DocumentIo::write_layered_rgb8(make_document(false));
  const auto live_extra = patchy::test::psd_layer_extra_data(live_written, 1);
  CHECK(find_tagged_block(live_extra, "vogk").has_value());
  CHECK(find_tagged_block(live_extra, "vowv").has_value());
  const auto live_reread = patchy::psd::DocumentIo::read(live_written, {});
  const auto* live_shape = live_reread.layers()[1].vector_shape();
  CHECK(live_shape != nullptr);
  CHECK(live_shape->origination.size() == 1);
  CHECK(live_shape->origination[0].kind == patchy::LiveShapeKind::Ellipse);
}

void psd_damaged_partial_vogk_import_heals_on_resave() {
  // A file that already carries a partial vogk (only pre-fix Patchy could
  // write one; Photoshop refuses to open them) must not survive a Patchy
  // round trip: the reader keeps the raw vogk/vowv out of the preserved
  // blocks and the writer's coverage gate keeps regeneration out too.
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("bg", patchy::test::solid_rgba(64, 64, 255, 255, 255, 255));
  patchy::Layer shape(document.allocate_layer_id(), "Live Ellipse", patchy::PixelBuffer());
  patchy::VectorShapeContent content;
  patchy::LiveShapeParams ellipse;
  ellipse.kind = patchy::LiveShapeKind::Ellipse;
  ellipse.left = 10;
  ellipse.top = 10;
  ellipse.right = 50;
  ellipse.bottom = 40;
  content.path.subpaths = patchy::generate_live_shape_subpaths(ellipse);
  content.origination = {ellipse};
  content.fill.kind = patchy::VectorFillKind::Solid;
  content.fill.color = patchy::RgbColor{90, 40, 180};
  shape.set_vector_shape(content);
  shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
  patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(64, 64), nullptr);
  document.add_layer(std::move(shape));
  auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);

  // Byte-patch the vmsk subpath group index (0 -> 7) so the vogk entry
  // (keyOriginIndex 0) no longer covers it — the damaged-file shape.
  const std::array<std::uint8_t, 8> vmsk_magic{'8', 'B', 'I', 'M', 'v', 'm', 's', 'k'};
  const auto it = std::search(written.begin(), written.end(), vmsk_magic.begin(), vmsk_magic.end());
  CHECK(it != written.end());
  const auto payload_at = static_cast<std::size_t>(std::distance(written.begin(), it)) + 12U;
  // Payload: u32 version, u32 flags, then 26-byte records (sel 6, sel 8, then
  // the length record); the group index is at record offset 12.
  const auto length_record_at = payload_at + 8U + 2U * 26U;
  const auto index_at = length_record_at + 12U;
  CHECK(patchy::test::read_u32_be_at(written, index_at) == 0U);
  written[index_at + 3U] = 7U;

  const auto damaged = patchy::psd::DocumentIo::read(written, {});
  const auto& healed_layer = damaged.layers()[1];
  CHECK(healed_layer.vector_shape() != nullptr);
  for (const auto& block : healed_layer.unknown_psd_blocks()) {
    CHECK(block.key != "vogk");
    CHECK(block.key != "vowv");
  }
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(damaged);
  const auto resaved_extra = patchy::test::psd_layer_extra_data(resaved, 1);
  CHECK(!find_tagged_block(resaved_extra, "vogk").has_value());
  CHECK(!find_tagged_block(resaved_extra, "vowv").has_value());
  CHECK(find_tagged_block(resaved_extra, "vmsk").has_value());
}

void collect_referenced_pattern_resources_covers_vector_content() {
  // Cross-document layer copies resolve their pattern resources through
  // collect_referenced_pattern_resources; vector fill and stroke paints must
  // ride along like style overlays always did.
  constexpr const char* kFillId = "eeeeeeee-1111-2222-3333-444444444444";
  constexpr const char* kStrokeId = "ffffffff-5555-6666-7777-888888888888";
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  patchy::PatternResource fill_pattern;
  fill_pattern.id = kFillId;
  fill_pattern.tile = checker_tile(4, 1, 2, 3);
  document.metadata().patterns.adopt(fill_pattern);
  patchy::PatternResource stroke_pattern;
  stroke_pattern.id = kStrokeId;
  stroke_pattern.tile = checker_tile(4, 4, 5, 6);
  document.metadata().patterns.adopt(stroke_pattern);
  const auto shape = make_pattern_shape_layer(document, kFillId, kStrokeId);
  std::vector<patchy::PatternResource> resources;
  patchy::collect_referenced_pattern_resources(shape, document.metadata().patterns, resources);
  CHECK(resources.size() == 2);
  const auto has_id = [&resources](const char* id) {
    return std::any_of(resources.begin(), resources.end(),
                       [id](const patchy::PatternResource& resource) { return resource.id == id; });
  };
  CHECK(has_id(kFillId));
  CHECK(has_id(kStrokeId));
}

// CS4-era vmsk length records leave the combine op unset (0xFFFF, with 0 in the
// modern constant-1 field): legacy shapes fill by subpath parity, which the reader
// decodes as xor. Mirrors the Flat-filter-list.psd icons, where every nested
// cutout renders as a hole in Photoshop's own composite.
void psd_legacy_vmsk_unset_combine_op_fills_by_parity() {
  patchy::psd::BigEndianWriter soco;
  soco.write_u32(16);
  const auto double_value = [](double value) {
    patchy::psd::DescriptorValue result;
    result.type = patchy::psd::DescriptorValue::Type::Double;
    result.double_value = value;
    return result;
  };
  patchy::psd::DescriptorObject rgb;
  rgb.class_id = "RGBC";
  rgb.values["Rd  "] = double_value(210.0);
  rgb.values["Grn "] = double_value(40.0);
  rgb.values["Bl  "] = double_value(50.0);
  patchy::psd::DescriptorObject root;
  root.class_id = "null";
  patchy::psd::DescriptorValue color;
  color.type = patchy::psd::DescriptorValue::Type::Object;
  color.object_value = std::make_shared<patchy::psd::DescriptorObject>(rgb);
  root.values["Clr "] = color;
  patchy::psd::write_descriptor(soco, root);

  patchy::psd::BigEndianWriter vmsk;
  vmsk.write_u32(3);  // version
  vmsk.write_u32(0);  // flags
  const auto write_zeros = [&vmsk](std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      vmsk.write_u8(0);
    }
  };
  vmsk.write_u16(6);  // fill rule record
  write_zeros(24);
  vmsk.write_u16(8);  // initial fill record
  write_zeros(24);
  const auto fixed_fraction = [](double fraction) {
    return static_cast<std::uint32_t>(std::lround(fraction * 16777216.0));
  };
  const auto write_corner_knot = [&](double x_fraction, double y_fraction) {
    vmsk.write_u16(2);  // closed corner knot
    for (int pair = 0; pair < 3; ++pair) {
      vmsk.write_u32(fixed_fraction(y_fraction));
      vmsk.write_u32(fixed_fraction(x_fraction));
    }
  };
  const auto write_square = [&](std::uint16_t operation, std::uint16_t constant, double lo, double hi) {
    vmsk.write_u16(0);  // closed length record
    vmsk.write_u16(4);  // knot count
    vmsk.write_u16(operation);
    vmsk.write_u16(constant);
    write_zeros(18);
    write_corner_knot(lo, lo);
    write_corner_knot(hi, lo);
    write_corner_knot(hi, hi);
    write_corner_knot(lo, hi);
  };
  // The first subpath of the CS4 files carries op 1 / +6 field 2; the nested
  // cutouts carry the unset 0xFFFF / 0 form. Every record has group index 0,
  // so the cutout is a continuation contour of the lead's compound group.
  write_square(1, 2, 0.125, 0.875);
  write_square(0xFFFFU, 0, 0.375, 0.625);

  patchy::psd::BigEndianWriter layer_extra;
  layer_extra.write_u32(0);
  layer_extra.write_u32(0);
  patchy::test::write_pascal_padded(layer_extra, "Legacy Shape", 4);
  patchy::test::write_test_layer_block(layer_extra, "SoCo", soco.bytes());
  patchy::test::write_test_layer_block(layer_extra, "vmsk", vmsk.bytes());

  patchy::psd::BigEndianWriter layer_info;
  layer_info.write_u16(1);
  for (int i = 0; i < 4; ++i) {
    layer_info.write_u32(0);  // 0x0 bounds: shape layers rasterize from the path
  }
  layer_info.write_u16(4);
  for (const auto channel_id : {0xFFFFU, 0U, 1U, 2U}) {
    layer_info.write_u16(static_cast<std::uint16_t>(channel_id));
    layer_info.write_u32(2);  // compression marker only
  }
  patchy::test::write_ascii4(layer_info, "8BIM");
  patchy::test::write_ascii4(layer_info, "norm");
  layer_info.write_u8(255);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u32(static_cast<std::uint32_t>(layer_extra.bytes().size()));
  layer_info.write_bytes(layer_extra.bytes());
  for (int channel = 0; channel < 4; ++channel) {
    layer_info.write_u16(0);  // raw, zero pixels
  }
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  patchy::psd::BigEndianWriter writer;
  patchy::psd::write_header(writer, patchy::psd::Header{false, 3, 16, 16, 8, 3});
  writer.write_u32(0);
  writer.write_u32(0);
  patchy::psd::BigEndianWriter layer_mask;
  layer_mask.write_u32(static_cast<std::uint32_t>(layer_info.bytes().size()));
  layer_mask.write_bytes(layer_info.bytes());
  layer_mask.write_u32(0);
  writer.write_u32(static_cast<std::uint32_t>(layer_mask.bytes().size()));
  writer.write_bytes(layer_mask.bytes());
  writer.write_u16(0);
  for (int i = 0; i < 3 * 16 * 16; ++i) {
    writer.write_u8(255);
  }

  const auto document = patchy::psd::DocumentIo::read(writer.bytes());
  CHECK(document.layers().size() == 1);
  const auto& shape = std::as_const(document.layers()).front();
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  CHECK(content->fill.kind == VectorFillKind::Solid);
  CHECK(content->fill.color.red == 210);
  CHECK(content->path.subpaths.size() == 2);
  CHECK(content->path.subpaths[0].op == PathCombineOp::Add);
  // Same group as the lead: the continuation inherits its op (the renderer
  // fills the group even-odd, so the nested square is still a hole).
  CHECK(content->path.subpaths[1].op == PathCombineOp::Add);
  CHECK(content->path.subpaths[1].shape_group == content->path.subpaths[0].shape_group);
  CHECK(shape.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
  // Canvas 16x16: outer square 2..14, cutout 6..10. The ring fills, the nested
  // cutout and the outside stay empty.
  const auto bounds = shape.bounds();
  const auto& pixels = shape.pixels();
  CHECK(pixels.format() == patchy::PixelFormat::rgba8());
  const auto alpha_at = [&](int doc_x, int doc_y) -> int {
    const int local_x = doc_x - bounds.x;
    const int local_y = doc_y - bounds.y;
    if (local_x < 0 || local_y < 0 || local_x >= pixels.width() || local_y >= pixels.height()) {
      return 0;
    }
    return pixels.pixel(local_x, local_y)[3];
  };
  CHECK(alpha_at(4, 8) == 255);
  CHECK(alpha_at(8, 8) == 0);
  CHECK(alpha_at(1, 1) == 0);
}

// A shape layer the way Photoshop CS and ImageReady 8 store it (GitHub #783): a SoCo fill
// and a vmsk square over canvas 4..12 of 16, with the path's coverage baked into channel -2
// (mask flags bit 3) over the square's hull grown by a pixel (3..13). The baked column at
// x = 4 holds 128, which no redraw of the path would give, so a test can tell the plane from
// the path.
struct CsShapeFixtureOptions {
  // CS layout: the fill over the whole layer, opaque. Off: pixels already cut to the plane
  // over the plane's rectangle, as CS3 and later store them.
  bool uncut_pixels{true};
  bool stroke_block{false};
  bool path_disabled{false};
  // The plane sits wholly outside the canvas (its rectangle moved to -10..0).
  bool plane_off_canvas{false};
  // The square and its plane start 8 pixels further left, past the canvas edge (-4..12).
  bool shape_past_canvas{false};
  // A GdFl gradient fill instead of the SoCo color.
  bool gradient_fill{false};
};

std::uint8_t cs_shape_fixture_coverage(int document_x, int document_y, bool past_canvas = false) {
  if (document_x < (past_canvas ? -4 : 4) || document_x >= 12 || document_y < 4 || document_y >= 12) {
    return 0;
  }
  return document_x == 4 ? 128 : 255;
}

std::vector<std::uint8_t> cs_shape_layer_psd(CsShapeFixtureOptions options = {}) {
  const auto double_value = [](double value) {
    patchy::psd::DescriptorValue result;
    result.type = patchy::psd::DescriptorValue::Type::Double;
    result.double_value = value;
    return result;
  };
  const auto color_value = [&]() {
    patchy::psd::DescriptorObject rgb;
    rgb.class_id = "RGBC";
    rgb.values["Rd  "] = double_value(30.0);
    rgb.values["Grn "] = double_value(140.0);
    rgb.values["Bl  "] = double_value(200.0);
    patchy::psd::DescriptorValue color;
    color.type = patchy::psd::DescriptorValue::Type::Object;
    color.object_value = std::make_shared<patchy::psd::DescriptorObject>(rgb);
    return color;
  };
  patchy::psd::BigEndianWriter soco;
  soco.write_u32(16);
  patchy::psd::DescriptorObject root;
  root.class_id = "null";
  root.values["Clr "] = color_value();
  patchy::psd::write_descriptor(soco, root);
  std::vector<std::uint8_t> gradient_block;
  if (options.gradient_fill) {
    // A canonical GdFl payload, taken from a gradient fill Patchy writes.
    Document gradient_document(16, 16, patchy::PixelFormat::rgb8());
    Layer gradient_layer(gradient_document.allocate_layer_id(), "Gradient", patchy::PixelBuffer());
    patchy::VectorShapeContent gradient_shape;
    gradient_shape.fill.kind = VectorFillKind::Gradient;
    gradient_shape.fill.gradient.color_stops = {{0.0F, {255, 0, 0}}, {1.0F, {0, 0, 255}}};
    gradient_shape.fill.gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 1.0F}};
    gradient_layer.set_vector_shape(gradient_shape);
    gradient_layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    gradient_document.add_layer(std::move(gradient_layer));
    const auto gradient_bytes = patchy::psd::DocumentIo::write_layered_rgb8(gradient_document);
    const auto payload =
        patchy::test::psd_layer_block_payload(patchy::test::psd_first_layer_extra_data(gradient_bytes), "GdFl");
    CHECK(payload.has_value());
    gradient_block = *payload;
  }

  patchy::psd::BigEndianWriter vstk;
  vstk.write_u32(16);
  patchy::psd::DescriptorObject stroke;
  stroke.class_id = "strokeStyle";
  patchy::psd::DescriptorValue version;
  version.type = patchy::psd::DescriptorValue::Type::Integer;
  version.integer_value = 2;
  stroke.values["strokeStyleVersion"] = version;
  patchy::psd::DescriptorValue enabled;
  enabled.type = patchy::psd::DescriptorValue::Type::Bool;
  enabled.bool_value = true;
  stroke.values["strokeEnabled"] = enabled;
  stroke.values["fillEnabled"] = enabled;
  patchy::psd::DescriptorValue width;
  width.type = patchy::psd::DescriptorValue::Type::UnitFloat;
  width.unit = "#Pxl";
  width.double_value = 2.0;
  stroke.values["strokeStyleLineWidth"] = width;
  stroke.values["strokeStyleResolution"] = double_value(72.0);
  patchy::psd::DescriptorObject stroke_content;
  stroke_content.class_id = "solidColorLayer";
  stroke_content.values["Clr "] = color_value();
  patchy::psd::DescriptorValue stroke_content_value;
  stroke_content_value.type = patchy::psd::DescriptorValue::Type::Object;
  stroke_content_value.object_value = std::make_shared<patchy::psd::DescriptorObject>(stroke_content);
  stroke.values["strokeStyleContent"] = stroke_content_value;
  patchy::psd::write_descriptor(vstk, stroke);
  while ((vstk.bytes().size() % 4U) != 0U) {
    vstk.write_u8(0);
  }

  patchy::psd::BigEndianWriter vmsk;
  vmsk.write_u32(3);  // version
  vmsk.write_u32(options.path_disabled ? 4 : 0);  // flags: bit 2 disabled
  const auto write_zeros = [&vmsk](std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      vmsk.write_u8(0);
    }
  };
  vmsk.write_u16(6);  // fill rule record
  write_zeros(24);
  vmsk.write_u16(8);  // initial fill record
  write_zeros(24);
  const auto fixed_fraction = [](double fraction) {
    return static_cast<std::uint32_t>(std::lround(fraction * 16777216.0));
  };
  const auto write_corner_knot = [&](double x_fraction, double y_fraction) {
    vmsk.write_u16(2);  // closed corner knot
    for (int pair = 0; pair < 3; ++pair) {
      vmsk.write_u32(fixed_fraction(y_fraction));
      vmsk.write_u32(fixed_fraction(x_fraction));
    }
  };
  vmsk.write_u16(0);  // closed length record
  vmsk.write_u16(4);  // knot count
  vmsk.write_u16(1);  // op add
  vmsk.write_u16(1);  // constant
  write_zeros(18);
  const double left_fraction = options.shape_past_canvas ? -0.25 : 0.25;
  write_corner_knot(left_fraction, 0.25);
  write_corner_knot(0.75, 0.25);
  write_corner_knot(0.75, 0.75);
  write_corner_knot(left_fraction, 0.75);

  // The baked plane's rectangle (left, top, right, bottom) and the layer's own.
  const std::array<std::int32_t, 4> plane_rect =
      options.plane_off_canvas    ? std::array<std::int32_t, 4>{-10, -10, 0, 0}
      : options.shape_past_canvas ? std::array<std::int32_t, 4>{-5, 3, 13, 13}
                                  : std::array<std::int32_t, 4>{3, 3, 13, 13};
  const std::array<std::int32_t, 4> layer_rect =
      options.uncut_pixels ? std::array<std::int32_t, 4>{0, 0, 16, 16} : plane_rect;
  const auto layer_width = layer_rect[2] - layer_rect[0];
  const auto layer_height = layer_rect[3] - layer_rect[1];
  const auto plane_width = plane_rect[2] - plane_rect[0];
  const auto plane_height = plane_rect[3] - plane_rect[1];

  patchy::psd::BigEndianWriter layer_extra;
  layer_extra.write_u32(20);  // mask data: rectangle, default color, flags, 2 pad bytes
  for (const auto value : {plane_rect[1], plane_rect[0], plane_rect[3], plane_rect[2]}) {
    layer_extra.write_u32(static_cast<std::uint32_t>(value));
  }
  layer_extra.write_u8(0);
  layer_extra.write_u8(8);  // bit 3: rendered from other data
  layer_extra.write_u16(0);
  layer_extra.write_u32(0);  // blending ranges
  patchy::test::write_pascal_padded(layer_extra, "CS Shape", 4);
  if (options.gradient_fill) {
    patchy::test::write_test_layer_block(layer_extra, "GdFl", gradient_block);
  } else {
    patchy::test::write_test_layer_block(layer_extra, "SoCo", soco.bytes());
  }
  patchy::test::write_test_layer_block(layer_extra, "vmsk", vmsk.bytes());
  if (options.stroke_block) {
    patchy::test::write_test_layer_block(layer_extra, "vstk", vstk.bytes());
  }

  patchy::psd::BigEndianWriter layer_info;
  layer_info.write_u16(1);
  for (const auto value : {layer_rect[1], layer_rect[0], layer_rect[3], layer_rect[2]}) {
    layer_info.write_u32(static_cast<std::uint32_t>(value));
  }
  layer_info.write_u16(5);
  const auto layer_plane_bytes = static_cast<std::uint32_t>(2 + layer_width * layer_height);
  for (const auto channel_id : {0xFFFFU, 0U, 1U, 2U}) {
    layer_info.write_u16(static_cast<std::uint16_t>(channel_id));
    layer_info.write_u32(layer_plane_bytes);
  }
  layer_info.write_u16(0xFFFEU);
  layer_info.write_u32(static_cast<std::uint32_t>(2 + plane_width * plane_height));
  patchy::test::write_ascii4(layer_info, "8BIM");
  patchy::test::write_ascii4(layer_info, "norm");
  layer_info.write_u8(255);
  layer_info.write_u8(0);
  layer_info.write_u8(8);  // flags as Photoshop CS writes them: bit 3 alone
  layer_info.write_u8(0);
  layer_info.write_u32(static_cast<std::uint32_t>(layer_extra.bytes().size()));
  layer_info.write_bytes(layer_extra.bytes());
  // The coverage the fixture's plane holds at a document pixel.
  const auto plane_value = [&](int document_x, int document_y) {
    return options.plane_off_canvas ? std::uint8_t{255}
                                    : cs_shape_fixture_coverage(document_x, document_y, options.shape_past_canvas);
  };
  layer_info.write_u16(0);  // alpha, raw
  for (int y = 0; y < layer_height; ++y) {
    for (int x = 0; x < layer_width; ++x) {
      layer_info.write_u8(options.uncut_pixels ? std::uint8_t{255} : plane_value(layer_rect[0] + x, layer_rect[1] + y));
    }
  }
  for (const auto component : std::initializer_list<std::uint8_t>{30, 140, 200}) {
    layer_info.write_u16(0);
    for (int i = 0; i < layer_width * layer_height; ++i) {
      layer_info.write_u8(component);
    }
  }
  layer_info.write_u16(0);  // the baked plane, raw
  for (int y = 0; y < plane_height; ++y) {
    for (int x = 0; x < plane_width; ++x) {
      layer_info.write_u8(plane_value(plane_rect[0] + x, plane_rect[1] + y));
    }
  }
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  patchy::psd::BigEndianWriter writer;
  patchy::psd::write_header(writer, patchy::psd::Header{false, 3, 16, 16, 8, 3});
  writer.write_u32(0);
  writer.write_u32(0);
  patchy::psd::BigEndianWriter layer_mask;
  layer_mask.write_u32(static_cast<std::uint32_t>(layer_info.bytes().size()));
  layer_mask.write_bytes(layer_info.bytes());
  layer_mask.write_u32(0);
  writer.write_u32(static_cast<std::uint32_t>(layer_mask.bytes().size()));
  writer.write_bytes(layer_mask.bytes());
  writer.write_u16(0);
  for (int i = 0; i < 3 * 16 * 16; ++i) {
    writer.write_u8(255);
  }
  return writer.bytes();
}

int cs_shape_alpha_at(const Layer& layer, int document_x, int document_y) {
  const auto bounds = layer.bounds();
  const auto& pixels = layer.pixels();
  const int local_x = document_x - bounds.x;
  const int local_y = document_y - bounds.y;
  if (local_x < 0 || local_y < 0 || local_x >= pixels.width() || local_y >= pixels.height()) {
    return 0;
  }
  return pixels.pixel(local_x, local_y)[3];
}

std::string cs_shape_raster_status(const Layer& layer) {
  const auto found = layer.metadata().find(patchy::kLayerMetadataVectorRasterStatus);
  return found == layer.metadata().end() ? std::string() : found->second;
}

void psd_cs_shape_layer_pixels_are_cut_by_the_baked_plane() {
  const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd());
  CHECK(document.layers().size() == 1);
  const auto& shape = std::as_const(document.layers()).front();
  CHECK(shape.vector_shape() != nullptr);
  CHECK(shape.vector_shape()->fill.kind == VectorFillKind::Solid);
  CHECK(shape.vector_shape()->path.subpaths.size() == 1);
  CHECK(shape.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
  // Photoshop's own coverage, kept as its render: the layer is the plane's rectangle, and
  // the plane is not a raster mask on the shape.
  CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPhotoshop);
  CHECK(!shape.mask().has_value());
  CHECK(shape.bounds().x == 3);
  CHECK(shape.bounds().y == 3);
  CHECK(shape.bounds().width == 10);
  CHECK(shape.bounds().height == 10);
  CHECK(shape.pixels().format() == patchy::PixelFormat::rgba8());
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      CHECK(cs_shape_alpha_at(shape, x, y) == cs_shape_fixture_coverage(x, y));
    }
  }
  const auto* inside = shape.pixels().pixel(8 - shape.bounds().x, 8 - shape.bounds().y);
  CHECK(inside[0] == 30);
  CHECK(inside[1] == 140);
  CHECK(inside[2] == 200);

  // Saved, the shape is the modern record (no stored pixels, no plane) and draws from its path.
  const auto resaved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  CHECK(patchy::test::psd_layer_block_payload(patchy::test::psd_first_layer_extra_data(resaved), "vmsk").has_value());
  CHECK(patchy::test::psd_layer_block_payload(patchy::test::psd_first_layer_extra_data(resaved), "SoCo").has_value());
  const auto reread = patchy::psd::DocumentIo::read(resaved);
  CHECK(reread.layers().size() == 1);
  const auto& reread_shape = std::as_const(reread.layers()).front();
  CHECK(reread_shape.vector_shape() != nullptr);
  CHECK(!reread_shape.mask().has_value());
  CHECK(cs_shape_alpha_at(reread_shape, 8, 8) == 255);
  CHECK(cs_shape_alpha_at(reread_shape, 4, 8) == 255);
  CHECK(cs_shape_alpha_at(reread_shape, 1, 1) == 0);
  CHECK(cs_shape_alpha_at(reread_shape, 13, 8) == 0);
}

void psd_cs_shape_layer_cut_leaves_other_layouts_alone() {
  // Pixels already cut to the plane (CS3 and later): nothing is multiplied twice.
  {
    CsShapeFixtureOptions options;
    options.uncut_pixels = false;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPhotoshop);
    CHECK(shape.bounds().x == 3);
    CHECK(shape.bounds().width == 10);
    CHECK(cs_shape_alpha_at(shape, 4, 8) == 128);
    CHECK(cs_shape_alpha_at(shape, 8, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 3, 8) == 0);
  }
  // A stroke block: the stored pixels are the finished shape, stroke included, and reach
  // past the path's coverage. They stay as stored.
  {
    CsShapeFixtureOptions options;
    options.stroke_block = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(shape.vector_shape()->stroke.enabled);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPhotoshop);
    CHECK(shape.bounds().width == 16);
    CHECK(shape.bounds().height == 16);
    CHECK(cs_shape_alpha_at(shape, 1, 1) == 255);
  }
  // A disabled vector mask: the fill shows everywhere, as stored.
  {
    CsShapeFixtureOptions options;
    options.path_disabled = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(shape.vector_shape()->path_disabled);
    CHECK(shape.bounds().width == 16);
    CHECK(cs_shape_alpha_at(shape, 1, 1) == 255);
  }
  // A plane wholly off the canvas while the path lands on it is stale: the shape draws from
  // its path (the rule for stored pixels that lie off the canvas).
  {
    CsShapeFixtureOptions options;
    options.plane_off_canvas = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPatchy);
    CHECK(cs_shape_alpha_at(shape, 8, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 4, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 1, 1) == 0);
  }
}

// The stored pixels end at the canvas, but the baked plane holds the whole shape. A solid
// fill is completed over the plane's rectangle, so the part past the canvas is there when the
// layer is moved; a gradient is only known where it was stored, so the path draws that shape.
void psd_cs_shape_layer_past_the_canvas_keeps_its_whole_shape() {
  {
    CsShapeFixtureOptions options;
    options.shape_past_canvas = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPhotoshop);
    CHECK(shape.bounds().x == -5);
    CHECK(shape.bounds().y == 3);
    CHECK(shape.bounds().width == 18);
    CHECK(shape.bounds().height == 10);
    for (int y = 0; y < 16; ++y) {
      for (int x = -6; x < 16; ++x) {
        CHECK(cs_shape_alpha_at(shape, x, y) == cs_shape_fixture_coverage(x, y, true));
      }
    }
    // Stored color on the canvas, the fill's color past it: the same here.
    for (const int x : {-3, 8}) {
      const auto* px = shape.pixels().pixel(x - shape.bounds().x, 8 - shape.bounds().y);
      CHECK(px[0] == 30);
      CHECK(px[1] == 140);
      CHECK(px[2] == 200);
    }
  }
  {
    CsShapeFixtureOptions options;
    options.shape_past_canvas = true;
    options.gradient_fill = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(shape.vector_shape()->fill.kind == VectorFillKind::Gradient);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPatchy);
    CHECK(cs_shape_alpha_at(shape, 8, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 4, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 1, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 13, 8) == 0);
    CHECK(cs_shape_alpha_at(shape, 8, 1) == 0);
  }
  // A gradient whose plane lies inside the stored pixels keeps them, cut by the plane.
  {
    CsShapeFixtureOptions options;
    options.gradient_fill = true;
    const auto document = patchy::psd::DocumentIo::read(cs_shape_layer_psd(options));
    const auto& shape = std::as_const(document.layers()).front();
    CHECK(shape.vector_shape() != nullptr);
    CHECK(cs_shape_raster_status(shape) == patchy::kVectorRasterStatusPhotoshop);
    CHECK(shape.bounds().x == 3);
    CHECK(shape.bounds().width == 10);
    CHECK(cs_shape_alpha_at(shape, 4, 8) == 128);
    CHECK(cs_shape_alpha_at(shape, 8, 8) == 255);
    CHECK(cs_shape_alpha_at(shape, 1, 1) == 0);
  }
}


// CS6-era stroke-only shape layers (the September 2026 bath-controls PSD):
// vmsk + vstk with fillEnabled false + a 'vscg' stroke-content block, and NO
// fill block because the fill is none. The reader used to vector-lock them as
// "unparsed", which refused Free Transform for every folder or multi-selection
// holding one. They import as editable fill-kind-None shapes now; the vscg
// paint is the stroke fallback when vstk carries no strokeStyleContent, and a
// vscg without a vstk/vmsk pair still locks.
struct LegacyShapeFixtureOptions {
  bool gradient_fill{false};
  bool legacy_mask{false};
  bool large_document{false};
  bool malformed_paint{false};
  bool empty_real_mask{false};
  // The vstk descriptor class written as Photoshop's short "Strk" (psd-tools' issue397.psd).
  bool short_stroke_class{false};
};

std::vector<std::uint8_t> legacy_stroke_only_shape_psd(
    bool include_vstk, bool vstk_has_content, LegacyShapeFixtureOptions options = {}) {
  const auto double_value = [](double value) {
    patchy::psd::DescriptorValue result;
    result.type = patchy::psd::DescriptorValue::Type::Double;
    result.double_value = value;
    return result;
  };
  const auto bool_value = [](bool value) {
    patchy::psd::DescriptorValue result;
    result.type = patchy::psd::DescriptorValue::Type::Bool;
    result.bool_value = value;
    return result;
  };
  const auto red_color_object = [&]() {
    patchy::psd::DescriptorObject rgb;
    rgb.class_id = "RGBC";
    rgb.values["Rd  "] = double_value(255.0);
    rgb.values["Grn "] = double_value(0.0);
    rgb.values["Bl  "] = double_value(0.0);
    patchy::psd::DescriptorValue color;
    color.type = patchy::psd::DescriptorValue::Type::Object;
    color.object_value = std::make_shared<patchy::psd::DescriptorObject>(rgb);
    return color;
  };

  // vscg: content key + descriptorVersion + a solid-color paint descriptor.
  patchy::psd::BigEndianWriter vscg;
  if (options.gradient_fill) { patchy::test::write_ascii4(vscg, "GdFl"); }
  else { patchy::test::write_ascii4(vscg, "SoCo"); }
  vscg.write_u32(options.malformed_paint ? 99 : 16);
  patchy::psd::DescriptorObject paint;
  paint.class_id = "null";
  paint.values["Clr "] = red_color_object();
  if (options.gradient_fill) {
    // Reuse a canonical gradient descriptor; the legacy container and its
    // independent stroke/fill flags below are the behavior under test.
    Document gradient_document(16, 16, patchy::PixelFormat::rgb8());
    Layer gradient_layer(gradient_document.allocate_layer_id(), "Gradient", patchy::PixelBuffer());
    patchy::VectorShapeContent shape;
    shape.fill.kind = VectorFillKind::Gradient;
    shape.fill.gradient.angle_degrees = 90.0F;
    shape.fill.gradient.reverse = true;
    shape.fill.gradient.color_stops = {{0.0F, {255, 0, 0}}, {1.0F, {0, 0, 255}}};
    shape.fill.gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 1.0F}};
    gradient_layer.set_vector_shape(shape);
    gradient_layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    gradient_document.add_layer(std::move(gradient_layer));
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(gradient_document);
    const auto payload = patchy::test::psd_layer_block_payload(
        patchy::test::psd_first_layer_extra_data(bytes), "GdFl");
    CHECK(payload.has_value());
    vscg.write_bytes(std::span<const std::uint8_t>(*payload).subspan(4));
  } else {
    patchy::psd::write_descriptor(vscg, paint);
  }
  // Photoshop pads its vector blocks to 4 bytes; an odd-length payload would
  // legitimately re-emit even-padded and defeat the verbatim comparison.
  const auto pad_to_4 = [](patchy::psd::BigEndianWriter& block) {
    while ((block.bytes().size() % 4U) != 0U) {
      block.write_u8(0);
    }
  };
  pad_to_4(vscg);

  // vstk: stroke on, fill off, 2 px, optional strokeStyleContent.
  patchy::psd::BigEndianWriter vstk;
  vstk.write_u32(16);
  patchy::psd::DescriptorObject stroke;
  stroke.class_id = options.short_stroke_class ? "Strk" : "strokeStyle";
  patchy::psd::DescriptorValue version;
  version.type = patchy::psd::DescriptorValue::Type::Integer;
  version.integer_value = 2;
  stroke.values["strokeStyleVersion"] = version;
  stroke.values["strokeEnabled"] = bool_value(!options.gradient_fill);
  stroke.values["fillEnabled"] = bool_value(options.gradient_fill);
  patchy::psd::DescriptorValue width;
  width.type = patchy::psd::DescriptorValue::Type::UnitFloat;
  width.unit = "#Pxl";
  width.double_value = 2.0;
  stroke.values["strokeStyleLineWidth"] = width;
  stroke.values["strokeStyleResolution"] = double_value(72.0);
  if (vstk_has_content) {
    patchy::psd::DescriptorObject content;
    content.class_id = "solidColorLayer";
    content.values["Clr "] = red_color_object();
    patchy::psd::DescriptorValue content_value;
    content_value.type = patchy::psd::DescriptorValue::Type::Object;
    content_value.object_value = std::make_shared<patchy::psd::DescriptorObject>(content);
    stroke.values["strokeStyleContent"] = content_value;
  }
  patchy::psd::write_descriptor(vstk, stroke);
  pad_to_4(vstk);

  // vmsk: one closed square subpath (op add) covering canvas 2..14 of 16.
  patchy::psd::BigEndianWriter vmsk;
  vmsk.write_u32(3);  // version
  vmsk.write_u32(0);  // flags
  const auto write_zeros = [&vmsk](std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      vmsk.write_u8(0);
    }
  };
  vmsk.write_u16(6);  // fill rule record
  write_zeros(24);
  vmsk.write_u16(8);  // initial fill record
  write_zeros(24);
  const auto fixed_fraction = [](double fraction) {
    return static_cast<std::uint32_t>(std::lround(fraction * 16777216.0));
  };
  const auto write_corner_knot = [&](double x_fraction, double y_fraction) {
    vmsk.write_u16(2);  // closed corner knot
    for (int pair = 0; pair < 3; ++pair) {
      vmsk.write_u32(fixed_fraction(y_fraction));
      vmsk.write_u32(fixed_fraction(x_fraction));
    }
  };
  vmsk.write_u16(0);  // closed length record
  vmsk.write_u16(4);  // knot count
  vmsk.write_u16(1);  // op add
  vmsk.write_u16(1);  // constant
  write_zeros(18);
  write_corner_knot(0.125, 0.125);
  write_corner_knot(0.875, 0.125);
  write_corner_knot(0.875, 0.875);
  write_corner_knot(0.125, 0.875);

  patchy::psd::BigEndianWriter layer_extra;
  if (options.empty_real_mask) {
    layer_extra.write_u32(36);
    for (const auto value : {0U, 0U, 16U, 16U}) { layer_extra.write_u32(value); }
    layer_extra.write_u8(0);
    layer_extra.write_u8(8);  // -2 is derived vector coverage, not the user mask
    layer_extra.write_u8(3);  // real mask disabled and unlinked
    layer_extra.write_u8(255);
    for (const auto value : {3U, 4U, 3U, 4U}) { layer_extra.write_u32(value); }
  } else {
    layer_extra.write_u32(0);
  }
  layer_extra.write_u32(0);
  patchy::test::write_pascal_padded(layer_extra, "Stroke Only", 4);
  patchy::test::write_test_layer_block(layer_extra, "vscg", vscg.bytes());
  if (options.legacy_mask) { patchy::test::write_test_layer_block(layer_extra, "vsms", vmsk.bytes()); }
  else { patchy::test::write_test_layer_block(layer_extra, "vmsk", vmsk.bytes()); }
  if (include_vstk) {
    patchy::test::write_test_layer_block(layer_extra, "vstk", vstk.bytes());
  }

  patchy::psd::BigEndianWriter layer_info;
  const auto write_length = [&](patchy::psd::BigEndianWriter& target, std::size_t length) {
    if (options.large_document) { target.write_u64(length); }
    else { target.write_u32(static_cast<std::uint32_t>(length)); }
  };
  layer_info.write_u16(1);
  for (int i = 0; i < 4; ++i) {
    layer_info.write_u32(0);  // 0x0 bounds: shape layers rasterize from the path
  }
  layer_info.write_u16(options.empty_real_mask ? 6 : 4);
  for (const auto channel_id : {0xFFFFU, 0U, 1U, 2U}) {
    layer_info.write_u16(static_cast<std::uint16_t>(channel_id));
    write_length(layer_info, 2);  // compression marker only
  }
  if (options.empty_real_mask) {
    layer_info.write_u16(0xFFFEU);
    write_length(layer_info, 258);
    layer_info.write_u16(0xFFFDU);
    write_length(layer_info, 2);
  }
  patchy::test::write_ascii4(layer_info, "8BIM");
  patchy::test::write_ascii4(layer_info, "norm");
  layer_info.write_u8(255);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u8(0);
  layer_info.write_u32(static_cast<std::uint32_t>(layer_extra.bytes().size()));
  layer_info.write_bytes(layer_extra.bytes());
  for (int channel = 0; channel < 4; ++channel) {
    layer_info.write_u16(0);  // raw, zero pixels
  }
  if (options.empty_real_mask) {
    layer_info.write_u16(0);
    for (int i = 0; i < 256; ++i) { layer_info.write_u8(255); }
    layer_info.write_u16(0);
  }
  if ((layer_info.bytes().size() % 2U) != 0) {
    layer_info.write_u8(0);
  }

  patchy::psd::BigEndianWriter writer;
  patchy::psd::write_header(writer, patchy::psd::Header{options.large_document, 3, 16, 16, 8, 3});
  writer.write_u32(0);
  writer.write_u32(0);
  patchy::psd::BigEndianWriter layer_mask;
  write_length(layer_mask, layer_info.bytes().size());
  layer_mask.write_bytes(layer_info.bytes());
  layer_mask.write_u32(0);
  write_length(writer, layer_mask.bytes().size());
  writer.write_bytes(layer_mask.bytes());
  writer.write_u16(0);
  for (int i = 0; i < 3 * 16 * 16; ++i) {
    writer.write_u8(255);
  }
  return writer.bytes();
}

int shape_alpha_at(const Layer& shape, int doc_x, int doc_y) {
  const auto bounds = shape.bounds();
  const auto& pixels = shape.pixels();
  const int local_x = doc_x - bounds.x;
  const int local_y = doc_y - bounds.y;
  if (local_x < 0 || local_y < 0 || local_x >= pixels.width() || local_y >= pixels.height()) {
    return 0;
  }
  return pixels.pixel(local_x, local_y)[3];
}

void psd_legacy_vscg_stroke_only_shape_parses_unlocked() {
  const auto original = legacy_stroke_only_shape_psd(true, true);
  auto document = patchy::psd::DocumentIo::read(original, {});
  CHECK(document.layers().size() == 1);
  const auto& shape = std::as_const(document.layers()).front();
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  if (content == nullptr) {
    return;
  }
  CHECK(shape.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
  CHECK(content->fill.kind == VectorFillKind::None);
  CHECK(content->stroke.enabled);
  CHECK(!content->stroke.fill_enabled);
  CHECK(std::fabs(content->stroke.width - 2.0) < 1e-9);
  CHECK(content->stroke.content.kind == VectorFillKind::Solid);
  CHECK(content->stroke.content.color.red == 255 && content->stroke.content.color.green == 0 &&
        content->stroke.content.color.blue == 0);
  CHECK(content->path.subpaths.size() == 1);
  // Rasterized from the path (empty channels): a red 2 px ring on the square's
  // edge, nothing inside or outside.
  CHECK(shape.pixels().format() == patchy::PixelFormat::rgba8());
  CHECK(shape_alpha_at(shape, 2, 8) == 255);
  CHECK(shape_alpha_at(shape, 8, 8) == 0);
  CHECK(shape_alpha_at(shape, 0, 8) == 0);
  {
    const auto bounds = shape.bounds();
    const auto* edge = shape.pixels().pixel(2 - bounds.x, 8 - bounds.y);
    CHECK(edge[0] == 255 && edge[1] == 0 && edge[2] == 0);
  }

  // Untouched: the CS6 blocks re-emit verbatim and no fill block is invented.
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check_vector_blocks_byte_equal(original, written, 0, {"vscg", "vstk", "vmsk"});
  CHECK(!patchy::test::psd_layer_block_payload(patchy::test::psd_first_layer_extra_data(written), "SoCo")
             .has_value());

  // Edited (moved): the blocks regenerate the modern way, SoCo + vstk with
  // fillEnabled false, and the stale vscg is dropped, as PS's own resave does.
  auto* layer = document.find_layer(document.layers().front().id());
  CHECK(layer != nullptr);
  const auto original_anchor = content->path.subpaths[0].anchors[0];
  auto bounds = layer->bounds();
  bounds.x += 3;
  layer->set_bounds(bounds);
  patchy::translate_moved_layer_metadata(*layer, 3, 0, document.width(), document.height());
  const auto moved_bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto moved_extra = patchy::test::psd_first_layer_extra_data(moved_bytes);
  CHECK(patchy::test::psd_layer_block_payload(moved_extra, "SoCo").has_value());
  CHECK(patchy::test::psd_layer_block_payload(moved_extra, "vstk").has_value());
  CHECK(patchy::test::psd_layer_block_payload(moved_extra, "vmsk").has_value());
  CHECK(!patchy::test::psd_layer_block_payload(moved_extra, "vscg").has_value());
  const auto reread = patchy::psd::DocumentIo::read(moved_bytes, {});
  const auto& moved = std::as_const(reread.layers()).front();
  const auto* moved_content = moved.vector_shape();
  CHECK(moved_content != nullptr);
  if (moved_content == nullptr) {
    return;
  }
  CHECK(moved.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
  CHECK(moved_content->stroke.enabled && !moved_content->stroke.fill_enabled);
  CHECK(std::fabs(moved_content->path.subpaths[0].anchors[0].anchor_x - (original_anchor.anchor_x + 3.0)) <
        1e-5);
  CHECK(shape_alpha_at(moved, 5, 8) == 255);
  CHECK(shape_alpha_at(moved, 11, 8) == 0);
}

void psd_legacy_vscg_stroke_only_shape_paint_fallback_and_lock() {
  // vstk without strokeStyleContent: the stroke paint comes from vscg.
  const auto no_content = patchy::psd::DocumentIo::read(legacy_stroke_only_shape_psd(true, false), {});
  const auto& shape = std::as_const(no_content.layers()).front();
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  if (content != nullptr) {
    CHECK(shape.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
    CHECK(content->fill.kind == VectorFillKind::None);
    CHECK(content->stroke.enabled && !content->stroke.fill_enabled);
    CHECK(content->stroke.content.kind == VectorFillKind::Solid);
    CHECK(content->stroke.content.color.red == 255 && content->stroke.content.color.green == 0 &&
          content->stroke.content.color.blue == 0);
    CHECK(shape_alpha_at(shape, 2, 8) == 255);
    CHECK(shape_alpha_at(shape, 8, 8) == 0);
  }

  // vscg + vmsk with no vstk: nothing describes the stroke, so the layer keeps
  // the byte-preserving lock.
  const auto no_stroke = patchy::psd::DocumentIo::read(legacy_stroke_only_shape_psd(false, false), {});
  const auto& locked = std::as_const(no_stroke.layers()).front();
  CHECK(locked.vector_shape() == nullptr);
  CHECK(patchy::vector_lock_reason(locked) == "unparsed");
}

// A vstk whose descriptor class is "Strk" instead of "strokeStyle" (psd-tools'
// issues/issue397.psd) is the same stroke. Refused as unparsed, the layer kept its stale
// pixels; an unedited save still writes the original block byte for byte.
void psd_stroke_block_with_short_class_parses() {
  LegacyShapeFixtureOptions options;
  options.short_stroke_class = true;
  const auto original = legacy_stroke_only_shape_psd(true, true, options);
  auto document = patchy::psd::DocumentIo::read(original, {});
  CHECK(document.layers().size() == 1);
  const auto& shape = std::as_const(document.layers()).front();
  const auto* content = shape.vector_shape();
  CHECK(content != nullptr);
  if (content == nullptr) {
    return;
  }
  CHECK(shape.metadata().count(patchy::kLayerMetadataVectorLock) == 0);
  CHECK(content->stroke.enabled);
  CHECK(std::fabs(content->stroke.width - 2.0) < 1e-9);
  CHECK(content->stroke.content.color.red == 255 && content->stroke.content.color.green == 0);
  CHECK(shape_alpha_at(shape, 2, 8) == 255);
  CHECK(shape_alpha_at(shape, 8, 8) == 0);
  const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document);
  check_vector_blocks_byte_equal(original, written, 0, {"vscg", "vstk", "vmsk"});
}

// psd-tools' issues/issue397.psd: a 300 ppi shape with a "Strk" stroke block (10 pt, round
// joins, CMYK rich black) whose stored pixels sit far off the 240x186 canvas. Photoshop
// redraws it from the path: a near-black rounded box spanning x 141..192, y 97..153.
void psd_tools_issue397_short_stroke_class_shape_renders_if_available() {
  const auto path = patchy::test::local_fixtures_root() / "psd-tools" / "tests" /
                    "psd_files" / "issues" / "issue397.psd";
  patchy::test::skip_unless_exists(path);
  const auto document = patchy::psd::DocumentIo::read_file(path);
  const patchy::Layer* shape = nullptr;
  const std::function<void(const std::vector<patchy::Layer>&)> find = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      if (layer.vector_shape() != nullptr) shape = &layer;
      find(layer.children());
    }
  };
  find(document.layers());
  CHECK(shape != nullptr);
  if (shape == nullptr) {
    return;
  }
  CHECK(std::fabs(shape->vector_shape()->stroke.width - 10.0 * 300.0 / 72.0) < 0.01);
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  int left = flat.width(), top = flat.height(), right = -1, bottom = -1;
  for (std::int32_t y = 0; y < flat.height(); ++y) {
    for (std::int32_t x = 0; x < flat.width(); ++x) {
      const auto* pixel = flat.pixel(x, y);
      if (pixel[0] + pixel[1] + pixel[2] < 600) {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
      }
    }
  }
  std::cout << "[INFO] issue397 dark box " << left << "," << top << " to " << right << "," << bottom
            << " (Photoshop 141,97 to 192,153)" << '\n';
  CHECK(std::abs(left - 141) <= 2 && std::abs(top - 97) <= 2 && std::abs(right - 192) <= 2 &&
        std::abs(bottom - 153) <= 2);
  const auto* center = flat.pixel(166, 125);
  CHECK(center[0] < 40 && center[1] < 40 && center[2] < 40);
}

void psd_legacy_vscg_gradient_fill_preserves_and_edits_psd_and_psb() {
  for (const bool large : {false, true}) {
    const auto original = legacy_stroke_only_shape_psd(true, true, {true, true, large});
    auto document = patchy::psd::DocumentIo::read(original);
    const auto& layer = std::as_const(document).layers().front();
    const auto* shape = layer.vector_shape();
    CHECK(shape != nullptr);
    CHECK(patchy::vector_lock_reason(layer).empty());
    CHECK(shape->fill.kind == VectorFillKind::Gradient);
    CHECK(shape->stroke.fill_enabled && !shape->stroke.enabled);
    CHECK(shape->fill.gradient.reverse);
    CHECK(shape->fill.gradient.angle_degrees == 90.0F);
    CHECK(shape->fill.gradient.color_stops.size() == 2);
    CHECK(shape->fill.gradient.alpha_stops.size() == 2);
    CHECK(shape_alpha_at(layer, 8, 8) == 255);
    const auto& pixels = layer.pixels();
    const auto bounds = layer.bounds();
    CHECK(pixels.pixel(8 - bounds.x, 3 - bounds.y)[0] !=
          pixels.pixel(8 - bounds.x, 12 - bounds.y)[0]);
    const auto gradient = shape->fill.gradient;
    const auto written = patchy::psd::DocumentIo::write_layered_rgb8(document, {large});
    check_vector_blocks_byte_equal(original, written, 0, {"vscg", "vstk", "vsms"});

    auto* edited = document.find_layer(layer.id());
    patchy::translate_moved_layer_metadata(*edited, 1, 0, 16, 16);
    const auto moved = patchy::psd::DocumentIo::write_layered_rgb8(document, {large});
    const auto extra = patchy::test::psd_first_layer_extra_data(moved);
    CHECK(patchy::test::psd_layer_block_payload(extra, "GdFl").has_value());
    CHECK(patchy::test::psd_layer_block_payload(extra, "vmsk").has_value());
    CHECK(!patchy::test::psd_layer_block_payload(extra, "vscg").has_value());
    CHECK(!patchy::test::psd_layer_block_payload(extra, "SoCo").has_value());
    const auto reread = patchy::psd::DocumentIo::read(moved);
    const auto* moved_shape = reread.layers().front().vector_shape();
    CHECK(moved_shape != nullptr);
    CHECK(moved_shape->fill.kind == VectorFillKind::Gradient);
    CHECK(moved_shape->fill.gradient == gradient);
    CHECK(moved_shape->path.subpaths.front().anchors.front().anchor_x == 3.0);

    const auto malformed = legacy_stroke_only_shape_psd(true, true, {true, true, large, true});
    const auto locked = patchy::psd::DocumentIo::read(malformed);
    CHECK(locked.layers().front().vector_shape() == nullptr);
    CHECK(patchy::vector_lock_reason(locked.layers().front()) == "unparsed");
    const auto preserved = patchy::psd::DocumentIo::write_layered_rgb8(locked, {large});
    check_vector_blocks_byte_equal(malformed, preserved, 0, {"vscg", "vstk", "vsms"});
  }
}

void psd_empty_real_user_mask_preserves_presence_and_flags() {
  for (const bool large : {false, true}) {
    const auto original = legacy_stroke_only_shape_psd(true, true, {false, false, large, false, true});
    const auto check = [](const Document& document) {
      const auto& layer = document.layers().front();
      CHECK(layer.mask().has_value());
      const auto& mask = *layer.mask();
      CHECK(mask.pixels.empty() && mask.pixels.format() == patchy::PixelFormat::gray8());
      CHECK(mask.bounds.x == 4 && mask.bounds.y == 3);
      CHECK(mask.bounds.width == 0 && mask.bounds.height == 0);
      CHECK(mask.default_color == 255 && mask.disabled);
      CHECK(!patchy::layer_mask_linked(layer));
      CHECK(layer.vector_shape() != nullptr);
    };
    const auto document = patchy::psd::DocumentIo::read(original);
    check(document);
    check(patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document, {large})));
  }
}

void psd_empty_user_masks_round_trip_all_layer_kinds() {
  for (const bool large : {false, true}) {
    for (const auto default_color : {std::uint8_t{0}, std::uint8_t{255}}) {
      for (const bool disabled : {false, true}) {
        Document document(16, 16, patchy::PixelFormat::rgb8());
        Layer pixel(document.allocate_layer_id(), "Pixel", patchy::test::solid_rgba(16, 16, 80, 120, 200, 255));
        Layer adjustment(document.allocate_layer_id(), "Adjustment", patchy::LayerKind::Adjustment);
        patchy::configure_adjustment_layer(adjustment, patchy::AdjustmentSettings{});
        Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
        auto shape_document = patchy::psd::DocumentIo::read(legacy_stroke_only_shape_psd(true, true));
        const auto& imported_shape = std::as_const(shape_document).layers().front();
        Layer shape(document.allocate_layer_id(), "Shape", imported_shape.pixels());
        shape.set_bounds(imported_shape.bounds());
        shape.set_vector_shape(*imported_shape.vector_shape());
        shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
        const std::array<Layer*, 4> layers{&pixel, &adjustment, &group, &shape};
        for (std::size_t i = 0; i < layers.size(); ++i) {
          // Include zero-width and zero-height rectangles, with no allocation.
          const int width = i == 1 ? 4 : 0;
          const int height = i == 2 ? 4 : 0;
          patchy::LayerMask mask{{3, 5, width, height},
                                patchy::PixelBuffer(width, height, patchy::PixelFormat::gray8()),
                                default_color, disabled};
          mask.density = 153;
          mask.feather = 1.5;
          layers[i]->set_mask(std::move(mask));
          patchy::set_layer_mask_linked(*layers[i], false);
          if (i < 3) {
            patchy::LayerVectorMask vector_mask;
            vector_mask.path = shape.vector_shape()->path;
            vector_mask.density = 204;
            layers[i]->set_vector_mask(std::move(vector_mask));
            patchy::update_vector_mask_raster(*layers[i], {0, 0, 16, 16});
          }
        }
        for (auto* layer : layers) { document.add_layer(std::move(*layer)); }
        const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document, {large});
        const auto copy = patchy::psd::DocumentIo::read(bytes);
        CHECK(copy.layers().size() == 4);
        for (std::size_t i = 0; i < copy.layers().size(); ++i) {
          const auto& source = std::as_const(document).layers()[i];
          const auto& layer = copy.layers()[i];
          CHECK(layer.mask().has_value());
          const auto& mask = *layer.mask();
          CHECK(mask.pixels.empty());
          CHECK(mask.bounds.x == source.mask()->bounds.x && mask.bounds.y == source.mask()->bounds.y);
          CHECK(mask.bounds.width == source.mask()->bounds.width && mask.bounds.height == source.mask()->bounds.height);
          CHECK(mask.default_color == default_color && mask.disabled == disabled);
          CHECK(mask.density == 153 && mask.feather == 1.5);
          CHECK(!patchy::layer_mask_linked(layer));
          CHECK(std::fabs(patchy::layer_mask_alpha_at(layer, 8, 8) -
                          patchy::layer_mask_alpha_at(source, 8, 8)) < 1e-6F);
        }
      }
    }
  }
}

void psd_testy_legacy_fills_and_masks_round_trip_if_available() {
  int checked = 0;
  for (const auto* filename : {"APP_Icon_1024x1024.psd",
                              "C2Kyoto Nintendo NES Cartridge Label Template (Front).psd"}) {
    const auto path = patchy::test::local_psd_fixture_path(filename);
    if (!std::filesystem::exists(path)) {
      std::cout << "  note: optional fixture missing: " << filename << '\n';
      continue;
    }
    ++checked;
    const bool icon = std::string_view(filename).starts_with("APP_");
    const auto check = [icon](const Document& document) {
      std::size_t masks = 0;
      std::size_t bars = 0;
      const auto visit = [&](auto&& self, const std::vector<Layer>& layers) -> void {
        for (const auto& layer : layers) {
          if (layer.mask().has_value()) { ++masks; }
          if (!icon && (layer.name() == "Left Bar" || layer.name() == "Right Bar")) {
            ++bars;
            CHECK(layer.vector_shape() != nullptr);
            CHECK(layer.vector_shape()->fill.kind == VectorFillKind::Gradient);
          }
          self(self, layer.children());
        }
      };
      visit(visit, document.layers());
      CHECK(patchy::layer_tree_count(document.layers()) == (icon ? 66U : 415U));
      if (icon) { CHECK(masks == 8); }
      else { CHECK(bars == 4); }
    };
    std::cout << "[INFO] legacy preservation fixture: " << filename << '\n';
    std::vector<std::uint8_t> bytes;
    {
      const auto document = patchy::psd::DocumentIo::read_file(path);
      check(document);
      if constexpr (sizeof(void*) < 8) {
        if (!icon) {
          // Import fits, but this 415-layer fixture's decoded data plus the
          // writer's buffers exceed wasm32's 4 GB address-space limit.
          std::cout << "  note: C2Kyoto legacy preservation save/readback needs a 64-bit address space; "
                       "import checked\n";
          continue;
        }
      }
      bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    }  // Release decoded layers before decoding the saved bytes again.
    check(patchy::psd::DocumentIo::read(bytes));
  }
  if (checked == 0) {
    patchy::test::skip("no optional fixture present (APP_Icon_1024x1024.psd, C2Kyoto NES cartridge label template)");
  }
}

}  // namespace

std::vector<patchy::test::TestCase> psd_vector_fixtures_tests() {
  return {
      {"psd_shape_solid_fixture_parses_and_renders", psd_shape_solid_fixture_parses_and_renders},
      {"psd_aligned_double_stroke_rebuild_matches_photoshop_if_available",
       psd_aligned_double_stroke_rebuild_matches_photoshop_if_available},
      {"psd_shape_gradient_fixture_parses_and_renders", psd_shape_gradient_fixture_parses_and_renders},
      {"psd_shape_pattern_fixture_parses_and_renders", psd_shape_pattern_fixture_parses_and_renders},
      {"psd_shape_strokes_fixture_parses_and_renders", psd_shape_strokes_fixture_parses_and_renders},
      {"psd_shape_boolean_fixture_combines_and_renders", psd_shape_boolean_fixture_combines_and_renders},
      {"psd_legacy_vmsk_unset_combine_op_fills_by_parity", psd_legacy_vmsk_unset_combine_op_fills_by_parity},
      {"psd_cs_shape_layer_pixels_are_cut_by_the_baked_plane",
       psd_cs_shape_layer_pixels_are_cut_by_the_baked_plane},
      {"psd_cs_shape_layer_cut_leaves_other_layouts_alone", psd_cs_shape_layer_cut_leaves_other_layouts_alone},
      {"psd_cs_shape_layer_past_the_canvas_keeps_its_whole_shape",
       psd_cs_shape_layer_past_the_canvas_keeps_its_whole_shape},
      {"psd_legacy_vscg_stroke_only_shape_parses_unlocked", psd_legacy_vscg_stroke_only_shape_parses_unlocked},
      {"psd_legacy_vscg_stroke_only_shape_paint_fallback_and_lock",
       psd_legacy_vscg_stroke_only_shape_paint_fallback_and_lock},
      {"psd_shape_first_ops_fixture_renders", psd_shape_first_ops_fixture_renders},
      {"psd_shape_live_fixture_parses_origination", psd_shape_live_fixture_parses_origination},
      {"psd_line_arrowhead_size_round_trips", psd_line_arrowhead_size_round_trips},
      {"psd_vector_mask_fixture_masks_pixels", psd_vector_mask_fixture_masks_pixels},
      {"psd_both_masks_fixture_parses_parameters", psd_both_masks_fixture_parses_parameters},
      {"psd_both_masks_with_vector_parameters_keeps_real_user_mask",
       psd_both_masks_with_vector_parameters_keeps_real_user_mask},
      {"psd_vector_mask_feather_matches_photoshop_gaussian", psd_vector_mask_feather_matches_photoshop_gaussian},
      {"psd_shape_layer_feather_and_density_match_photoshop",
       psd_shape_layer_feather_and_density_match_photoshop},
      {"psd_photoshop_saved_shapes_keep_feather_and_density", psd_photoshop_saved_shapes_keep_feather_and_density},
      {"psd_user_mask_density_and_feather_render_and_round_trip",
       psd_user_mask_density_and_feather_render_and_round_trip},
      {"psd_saved_paths_fixture_populates_document_paths", psd_saved_paths_fixture_populates_document_paths},
      {"psd_shape_psb_fixture_parses_and_renders", psd_shape_psb_fixture_parses_and_renders},
      {"psd_vector_untouched_blocks_round_trip_bytes", psd_vector_untouched_blocks_round_trip_bytes},
      {"psd_vector_dirty_regeneration_reproduces_unchanged_bytes",
       psd_vector_dirty_regeneration_reproduces_unchanged_bytes},
      {"psd_vector_move_translates_model_and_round_trips", psd_vector_move_translates_model_and_round_trips},
      {"psd_vector_mask_and_params_write_round_trip", psd_vector_mask_and_params_write_round_trip},
      {"gradient_fill_from_drag_layers_round_trip_through_psd", gradient_fill_from_drag_layers_round_trip_through_psd},
      {"gradient_fill_handle_edits_round_trip_through_psd", gradient_fill_handle_edits_round_trip_through_psd},
      {"psd_vector_gradient_fill_without_alpha_stops_writes_opaque_stops",
       psd_vector_gradient_fill_without_alpha_stops_writes_opaque_stops},
      {"psd_vector_gradient_without_transparency_stops_heals_on_save",
       psd_vector_gradient_without_transparency_stops_heals_on_save},
      {"psd_authored_group_vector_mask_and_raster_parameters_round_trip", psd_authored_group_vector_mask_and_raster_parameters_round_trip},
      {"psd_saved_paths_write_round_trips_and_edits", psd_saved_paths_write_round_trips_and_edits},
      {"psd_saved_paths_reorder_round_trips", psd_saved_paths_reorder_round_trips},
      {"psd_work_path_saved_as_named_round_trips", psd_work_path_saved_as_named_round_trips},
      {"psd_authored_shape_layer_writes_native_blocks", psd_authored_shape_layer_writes_native_blocks},
      {"psd_fill_layer_type_switch_writes_new_fill_type", psd_fill_layer_type_switch_writes_new_fill_type},
      {"psd_authored_custom_and_dotted_dashes_round_trip", psd_authored_custom_and_dotted_dashes_round_trip},
      {"psd_authored_dash_presets_round_trip", psd_authored_dash_presets_round_trip},
      {"psd_authored_dash_offset_round_trip", psd_authored_dash_offset_round_trip},
      {"live_polygon_regenerates_resolves_and_writes_a_plain_path",
       live_polygon_regenerates_resolves_and_writes_a_plain_path},
      {"psd_reopened_polygons_are_recognized_as_live", psd_reopened_polygons_are_recognized_as_live},
      {"live_polygon_corner_radius_rounds_outer_corners_like_photoshop",
       live_polygon_corner_radius_rounds_outer_corners_like_photoshop},
      {"psd_photoshop_polygon_record_opens_live_and_round_trips",
       psd_photoshop_polygon_record_opens_live_and_round_trips},
      {"polygon_drag_angle_snaps_to_fifteen_degree_steps", polygon_drag_angle_snaps_to_fifteen_degree_steps},
      {"polygon_drag_angle_shift_also_stops_at_a_flat_bottom", polygon_drag_angle_shift_also_stops_at_a_flat_bottom},
      {"live_polygon_edit_radius_limit_keeps_a_straight_part_of_every_side",
       live_polygon_edit_radius_limit_keeps_a_straight_part_of_every_side},
      {"live_shape_drag_points_edit_polygon_and_line_parameters",
       live_shape_drag_points_edit_polygon_and_line_parameters},
      {"live_star_inner_radius_and_curves_shape_every_point_alike",
       live_star_inner_radius_and_curves_shape_every_point_alike},
      {"live_star_inner_radius_ceiling_and_curve_range_keep_the_outline_clean",
       live_star_inner_radius_ceiling_and_curve_range_keep_the_outline_clean},
      {"live_star_radius_limit_follows_a_curve_without_a_step",
       live_star_radius_limit_follows_a_curve_without_a_step},
      {"live_shape_rotation_keeps_what_its_parameters_can_say",
       live_shape_rotation_keeps_what_its_parameters_can_say},
      {"psd_compound_group_writes_continuation_records_and_round_trips",
       psd_compound_group_writes_continuation_records_and_round_trips},
      {"psd_compound_group_fixture_matches_photoshop_flatten", psd_compound_group_fixture_matches_photoshop_flatten},
      {"psd_photoshop_compound_text_fixture_reads_continuations",
       psd_photoshop_compound_text_fixture_reads_continuations},
      {"psd_open_path_strokes_legacy_export_preserves_shape", psd_open_path_strokes_legacy_export_preserves_shape},
      {"psd_shape_vector_masks_round_trip_as_clip_groups", psd_shape_vector_masks_round_trip_as_clip_groups},
      {"psd_open_path_strokes_preserve_opacity_and_foreign_edits", psd_open_path_strokes_preserve_opacity_and_foreign_edits},
      {"psd_open_path_strokes_group_opacity_without_fill", psd_open_path_strokes_group_opacity_without_fill},
      {"psd_authored_none_paints_preserve_rendering", psd_authored_none_paints_preserve_rendering},
      {"psd_pattern_fill_shape_embeds_patt_block", psd_pattern_fill_shape_embeds_patt_block},
      {"psd_pattern_preset_key_name_survives_a_save", psd_pattern_preset_key_name_survives_a_save},
      {"psd_pattern_fill_missing_tile_writes_placeholder", psd_pattern_fill_missing_tile_writes_placeholder},
      {"psd_partial_vogk_is_omitted_full_vogk_kept", psd_partial_vogk_is_omitted_full_vogk_kept},
      {"psd_damaged_partial_vogk_import_heals_on_resave", psd_damaged_partial_vogk_import_heals_on_resave},
      {"psd_pattern_params_probe_render_parity_if_available",
       psd_pattern_params_probe_render_parity_if_available},
      {"psd_stroke_block_with_short_class_parses", psd_stroke_block_with_short_class_parses},
      {"psd_tools_issue397_short_stroke_class_shape_renders_if_available",
       psd_tools_issue397_short_stroke_class_shape_renders_if_available},
      {"psd_interior_overlay_vs_stroke_probe_if_available",
       psd_interior_overlay_vs_stroke_probe_if_available},
      {"collect_referenced_pattern_resources_covers_vector_content",
       collect_referenced_pattern_resources_covers_vector_content},
      {"psd_legacy_vscg_gradient_fill_preserves_and_edits_psd_and_psb",
       psd_legacy_vscg_gradient_fill_preserves_and_edits_psd_and_psb},
      {"psd_empty_real_user_mask_preserves_presence_and_flags", psd_empty_real_user_mask_preserves_presence_and_flags},
      {"psd_empty_user_masks_round_trip_all_layer_kinds", psd_empty_user_masks_round_trip_all_layer_kinds},
      {"psd_testy_legacy_fills_and_masks_round_trip_if_available", psd_testy_legacy_fills_and_masks_round_trip_if_available},
  };
}
