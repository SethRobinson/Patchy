#pragma once

// GitHub #797 / #798: an equivalent of the reporter's Photoshop file (two 5-sided polygons made
// in Photoshop 2027, plain and with a 25 px corner radius, each carrying Photoshop's own polygon
// record, keyOriginType 8), for the core and UI suites. The knots are Photoshop's as stored.

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_buffer.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_document_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace patchy::test::photoshop_polygon {

// GitHub #797 / #798 calibration: Photoshop's rounded pentagon from the reporter's file (canvas
// 400 x 400, keyOriginPolyTrueRectCorners 146,138 to 299,306, keyOriginPolyCornerRadius 25),
// every anchor and handle as Photoshop stored it (path records, 1/2^24 of the canvas).
struct PolygonKnot {
  double in_x, in_y, x, y, out_x, out_y;
};
constexpr std::array<PolygonKnot, 10> kPhotoshopRoundedPentagon{{
    {206.433, 151.477, 206.433, 151.477, 215.726, 143.682},
    {229.274, 143.682, 238.567, 151.477, 238.567, 151.477},
    {286.626, 191.791, 286.626, 191.791, 294.158, 198.109},
    {297.288, 208.254, 294.625, 217.717, 294.625, 217.717},
    {274.909, 287.773, 274.909, 287.773, 271.875, 298.553},
    {262.043, 306.000, 250.844, 306.000, 250.844, 306.000},
    {194.156, 306.000, 194.156, 306.000, 182.957, 306.000},
    {173.125, 298.553, 170.091, 287.773, 170.091, 287.773},
    {150.375, 217.717, 150.375, 217.717, 147.712, 208.254},
    {150.842, 198.109, 158.374, 191.791, 158.374, 191.791},
}};
constexpr std::array<PolygonKnot, 5> kPhotoshopPlainPentagon{{
    {107.5, 37.0, 107.5, 37.0, 107.5, 37.0},
    {172.0, 84.364, 172.0, 84.364, 172.0, 84.364},
    {147.363, 161.0, 147.363, 161.0, 147.363, 161.0},
    {67.637, 161.0, 67.637, 161.0, 67.637, 161.0},
    {43.0, 84.364, 43.0, 84.364, 43.0, 84.364},
}};

template <std::size_t N>
patchy::PathSubpath photoshop_polygon_subpath(const std::array<PolygonKnot, N>& knots) {
  patchy::PathSubpath subpath;
  subpath.closed = true;
  subpath.op = patchy::PathCombineOp::Add;
  for (const auto& knot : knots) {
    patchy::PathAnchor anchor;
    anchor.in_x = knot.in_x;
    anchor.in_y = knot.in_y;
    anchor.anchor_x = knot.x;
    anchor.anchor_y = knot.y;
    anchor.out_x = knot.out_x;
    anchor.out_y = knot.out_y;
    subpath.anchors.push_back(anchor);
  }
  return subpath;
}

template <std::size_t N>
bool subpath_matches_knots(const patchy::PathSubpath& subpath, const std::array<PolygonKnot, N>& knots,
                           double tolerance) {
  if (subpath.anchors.size() != N) {
    return false;
  }
  for (std::size_t i = 0; i < N; ++i) {
    const auto& a = subpath.anchors[i];
    const auto& k = knots[i];
    if (std::fabs(a.in_x - k.in_x) > tolerance || std::fabs(a.in_y - k.in_y) > tolerance ||
        std::fabs(a.anchor_x - k.x) > tolerance || std::fabs(a.anchor_y - k.y) > tolerance ||
        std::fabs(a.out_x - k.out_x) > tolerance || std::fabs(a.out_y - k.out_y) > tolerance) {
      return false;
    }
  }
  return true;
}

// Photoshop's polygon record (keyOriginType 8) in the key order Photoshop 2027 writes it.
inline std::vector<std::uint8_t> photoshop_polygon_record(int sides, double left, double top, double right, double bottom,
                                                   double corner_radius, int index) {
  using patchy::psd::DescriptorObject;
  using patchy::psd::DescriptorValue;
  const auto number = [](double value) {
    DescriptorValue result;
    result.type = DescriptorValue::Type::Double;
    result.double_value = value;
    return result;
  };
  const auto integer = [](int value) {
    DescriptorValue result;
    result.type = DescriptorValue::Type::Integer;
    result.integer_value = value;
    return result;
  };
  const auto put = [](DescriptorObject& object, const std::string& key, DescriptorValue value) {
    object.values[key] = std::move(value);
    object.key_order.push_back({key, key.size() != 4});
  };
  const auto object_value = [](DescriptorObject object) {
    DescriptorValue result;
    result.type = DescriptorValue::Type::Object;
    result.object_value = std::make_shared<DescriptorObject>(std::move(object));
    return result;
  };
  const auto corners = [&](double l, double t, double r, double b) {
    DescriptorObject box;
    box.class_id = "null";
    const std::array<std::pair<double, double>, 4> points{{{l, t}, {r, t}, {r, b}, {l, b}}};
    const std::array<const char*, 4> names{"rectangleCornerA", "rectangleCornerB", "rectangleCornerC",
                                           "rectangleCornerD"};
    for (std::size_t i = 0; i < 4; ++i) {
      DescriptorObject point;
      point.class_id = "Pnt ";
      put(point, "Hrzn", number(points[i].first));
      put(point, "Vrtc", number(points[i].second));
      put(box, names[i], object_value(std::move(point)));
    }
    return object_value(std::move(box));
  };
  DescriptorObject entry;
  entry.class_id = "null";
  put(entry, "keyOriginType", integer(8));
  put(entry, "keyOriginBoxCorners", corners(left, top, right, bottom));
  put(entry, "keyOriginPolySides", integer(sides));
  if (corner_radius > 0.0) {
    put(entry, "keyOriginPolyCornerRadius", number(corner_radius));
  }
  DescriptorObject bbox;
  bbox.class_id = "classFloatRect";
  put(bbox, "Top ", number(top));
  put(bbox, "Left", number(left));
  put(bbox, "Btom", number(bottom));
  put(bbox, "Rght", number(right));
  put(entry, "keyOriginShapeBBox", object_value(std::move(bbox)));
  put(entry, "keyOriginPolyPreviousTightBoxCorners", corners(left, top, right, bottom));
  put(entry, "keyOriginPolyTrueRectCorners", corners(left, top, right, bottom));
  put(entry, "keyOriginPolyPixelHSF", number(1.0));
  DescriptorObject transform;
  transform.class_id = "Trnf";
  for (const auto& [key, value] : std::array<std::pair<const char*, double>, 6>{
           {{"xx", 1.0}, {"xy", 0.0}, {"yx", 0.0}, {"yy", 1.0}, {"tx", 0.0}, {"ty", 0.0}}}) {
    put(transform, key, number(value));
  }
  put(entry, "Trnf", object_value(std::move(transform)));
  put(entry, "keyOriginIndex", integer(index));
  put(entry, "keyOriginResolution", number(300.0));
  patchy::psd::BigEndianWriter writer;
  patchy::psd::write_descriptor(writer, entry);
  return writer.bytes();
}

// The fixture document: a white background, then "Polygon - Radius 0px" and "Polygon -
// Radius 25px" with Photoshop's records, as Patchy writes it (the records go back verbatim).
inline std::vector<std::uint8_t> fixture_psd() {
  patchy::Document document(400, 400, patchy::PixelFormat::rgb8());
  patchy::PixelBuffer white(400, 400, patchy::PixelFormat::rgba8());
  std::fill(white.data().begin(), white.data().end(), std::uint8_t{255});
  document.add_pixel_layer("Background", std::move(white));
  const auto add_shape = [&document](const char* name, patchy::PathSubpath subpath, std::vector<std::uint8_t> record,
                                     patchy::RgbColor color) {
    patchy::Layer shape(document.allocate_layer_id(), name, patchy::PixelBuffer());
    patchy::VectorShapeContent content;
    content.path.subpaths.push_back(std::move(subpath));
    patchy::LiveShapeParams custom;
    custom.kind = patchy::LiveShapeKind::Custom;
    custom.raw_descriptor = std::move(record);
    content.origination = {custom};
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = color;
    shape.set_vector_shape(content);
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(400, 400), nullptr);
    document.add_layer(std::move(shape));
  };
  add_shape("Polygon - Radius 0px", photoshop_polygon_subpath(kPhotoshopPlainPentagon),
            photoshop_polygon_record(5, 43.0, 37.0, 172.0, 161.0, 0.0, 0), patchy::RgbColor{214, 80, 60});
  add_shape("Polygon - Radius 25px", photoshop_polygon_subpath(kPhotoshopRoundedPentagon),
            photoshop_polygon_record(5, 146.0, 138.0, 299.0, 306.0, 25.0, 0), patchy::RgbColor{60, 110, 214});
  return patchy::psd::DocumentIo::write_layered_rgb8(document);
}

}  // namespace patchy::test::photoshop_polygon
