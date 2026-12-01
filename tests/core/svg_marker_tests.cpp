// SVG markers (GitHub #760): what a marker-start/-mid/-end imports as. Geometry is checked
// on the imported paths; docs/svg.md "Markers" describes the rules. Where the SVG 2 text
// leaves a case open, the expectation is what headless Chrome draws.
#include "core/layer.hpp"
#include "core/vector_shape.hpp"
#include "formats/svg_document_io.hpp"
#include "render/compositor.hpp"
#include "test_harness.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using patchy::Document;
using patchy::Layer;
using patchy::LayerKind;
using patchy::VectorFillKind;

Document read_svg(const std::string& text, std::vector<std::string>* notices = nullptr) {
  return patchy::svg::DocumentIo::read({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, notices);
}

std::string svg(const std::string& body) {
  return "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"100\">" + body + "</svg>";
}

// A marker whose one triangle points along its x axis, with its reference point in the
// middle of the triangle's base: pointer_of() reads its place and direction back.
std::string pointer_marker(const std::string& id, const std::string& attributes = "orient=\"auto\"",
                           const std::string& fill = "red") {
  return "<marker id=\"" + id + "\" markerUnits=\"userSpaceOnUse\" markerWidth=\"10\" markerHeight=\"10\" refY=\"5\" " +
         attributes + "><path d=\"M0 0L10 5L0 10Z\" fill=\"" + fill + "\"/></marker>";
}

struct Pointer {
  double x{0.0};
  double y{0.0};
  double degrees{0.0};
};

Pointer pointer_of(const Layer& layer) {
  CHECK(layer.vector_shape() != nullptr);
  const auto& subpaths = layer.vector_shape()->path.subpaths;
  CHECK(subpaths.size() == 1 && subpaths.front().anchors.size() >= 3);
  const auto& anchors = subpaths.front().anchors;
  const double x = (anchors[0].anchor_x + anchors[2].anchor_x) / 2.0;
  const double y = (anchors[0].anchor_y + anchors[2].anchor_y) / 2.0;
  return {x, y,
          std::atan2(anchors[1].anchor_y - y, anchors[1].anchor_x - x) * 180.0 / std::numbers::pi};
}

void check_pointer(const Layer& layer, double x, double y, double degrees) {
  const auto pointer = pointer_of(layer);
  const double turn = std::remainder(pointer.degrees - degrees, 360.0);
  if (std::abs(pointer.x - x) > 1e-6 || std::abs(pointer.y - y) > 1e-6 || std::abs(turn) > 1e-6) {
    std::fprintf(stderr, "[svg marker] %s is at %g, %g facing %g, not %g, %g facing %g\n", layer.name().c_str(),
                 pointer.x, pointer.y, pointer.degrees, x, y, degrees);
    CHECK(false);
  }
}

const Layer* child_named(const Layer& folder, std::string_view name) {
  for (const auto& child : folder.children()) {
    if (child.name() == name) {
      return &child;
    }
  }
  return nullptr;
}

std::size_t count_layers(const std::vector<Layer>& layers) {
  std::size_t count = layers.size();
  for (const auto& layer : layers) {
    count += count_layers(layer.children());
  }
  return count;
}

bool mentions(const std::vector<std::string>& notices, std::string_view text) {
  return std::any_of(notices.begin(), notices.end(),
                     [&](const std::string& notice) { return notice.find(text) != std::string::npos; });
}

std::array<int, 3> rendered(const Document& document, int x, int y) {
  const auto pixels = patchy::Compositor().flatten_rgb8(document);
  const auto* pixel = std::as_const(pixels).pixel(x, y);
  return {pixel[0], pixel[1], pixel[2]};
}

// The issue's own construction, and what the folder carries instead of its children.
void svg_marker_line_becomes_a_folder() {
  std::vector<std::string> notices;
  const auto document = read_svg(
      svg("<defs><marker id=\"red\" markerWidth=\"8\" markerHeight=\"8\" refX=\"7\" refY=\"4\" orient=\"auto\">"
          "<path d=\"M0 0 L8 4 L0 8Z\" fill=\"#d92323\"/></marker>"
          "<clipPath id=\"cut\"><rect width=\"200\" height=\"100\"/></clipPath></defs>"
          "<path d=\"M20 80 L20 40\" fill=\"none\" stroke=\"#142b70\" stroke-width=\"4\" stroke-opacity=\".5\" "
          "opacity=\".25\" style=\"mix-blend-mode:multiply\" clip-path=\"url(#cut)\" marker-end=\"url(#red)\"/>"
          "<rect id=\"After\" width=\"5\" height=\"5\"/>"
          "<path d=\"M60 10H90\" stroke=\"black\"/>"
          "<line id=\"Live\" x1=\"60\" y1=\"50\" x2=\"90\" y2=\"50\" stroke=\"black\" stroke-width=\"2\" "
          "display=\"none\" marker-start=\"url(#red)\"/>"),
      &notices);
  CHECK(notices.empty());
  CHECK(document.layers().size() == 4);
  const auto& folder = document.layers()[0];
  CHECK(folder.kind() == LayerKind::Group && folder.name() == "Shape 1");
  CHECK(std::abs(folder.opacity() - 0.25F) < 1e-6F);
  CHECK(folder.blend_mode() == patchy::BlendMode::Multiply);
  CHECK(folder.vector_mask() != nullptr);
  CHECK(folder.children().size() == 2);
  const auto& path = folder.children()[0];
  CHECK(path.name() == "Shape 1 Path" && path.vector_mask() == nullptr);
  CHECK(path.blend_mode() == patchy::BlendMode::Normal && std::abs(path.opacity() - 1.0F) < 1e-6F);
  CHECK(std::abs(path.vector_shape()->stroke.opacity - 0.5) < 1e-9);
  const auto& head = folder.children()[1];
  CHECK(head.name() == "End Marker" && std::abs(head.opacity() - 1.0F) < 1e-6F);
  // Its viewport cuts nothing off, so no mask is added.
  CHECK(head.vector_mask() == nullptr);
  CHECK(head.vector_shape()->fill.color.red == 0xD9);
  const auto& anchors = head.vector_shape()->path.subpaths.front().anchors;
  // Four times the size, pointing up, (7, 4) on the line's end at (20, 40).
  CHECK(std::abs(anchors[0].anchor_x - 4.0) < 1e-9 && std::abs(anchors[0].anchor_y - 68.0) < 1e-9);
  CHECK(std::abs(anchors[1].anchor_x - 20.0) < 1e-9 && std::abs(anchors[1].anchor_y - 36.0) < 1e-9);
  CHECK(std::abs(anchors[2].anchor_x - 36.0) < 1e-9 && std::abs(anchors[2].anchor_y - 68.0) < 1e-9);
  // Marker content does not use up the document's own names.
  CHECK(document.layers()[2].name() == "Shape 2" && document.layers()[2].kind() != LayerKind::Group);
  // A plain line stays the live Line inside its folder; the folder is what is hidden.
  const auto& live = document.layers()[3];
  CHECK(live.name() == "Live" && !live.visible() && live.children().size() == 2);
  CHECK(live.children()[0].visible() && live.children()[1].visible());
  CHECK(live.children()[0].vector_shape()->origination.size() == 1);
  CHECK(live.children()[0].vector_shape()->origination.front().kind == patchy::LiveShapeKind::Line);
  CHECK(live.children()[1].name() == "Start Marker");
}

void svg_marker_properties_cascade_and_inherit() {
  const auto markers = pointer_marker("a", "", "#ff0000") + pointer_marker("b", "", "#0000ff");
  // Which of start/mid/end draws, by the fill of each: 'a', 'b' or '-'.
  const auto drawn = [&](const std::string& body, std::vector<std::string>* notices = nullptr) {
    const auto document = read_svg(svg(markers + body), notices);
    std::string result;
    const Layer* folder = nullptr;
    const auto find = [&](auto&& self, const std::vector<Layer>& layers) -> void {
      for (const auto& layer : layers) {
        if (child_named(layer, "Start Marker") != nullptr || child_named(layer, "Mid Marker 1") != nullptr ||
            child_named(layer, "End Marker") != nullptr) {
          folder = &layer;
        }
        self(self, layer.children());
      }
    };
    find(find, document.layers());
    for (const auto* name : {"Start Marker", "Mid Marker 1", "End Marker"}) {
      const auto* child = folder != nullptr ? child_named(*folder, name) : nullptr;
      result += child == nullptr ? '-' : child->vector_shape()->fill.color.red == 255 ? 'a' : 'b';
    }
    return result;
  };
  const auto path = [](const std::string& attributes) {
    return "<path id=\"p\" class=\"c\" d=\"M10 10H50V50\" stroke=\"black\" fill=\"none\" " + attributes + "/>";
  };
  CHECK(drawn(path("marker-start=\"url(#a)\" marker-mid=\"url(#b)\"")) == "ab-");
  CHECK(drawn(path("style=\"marker:url(#a)\"")) == "aaa");
  CHECK(drawn(path("style=\"marker:url('#a') !important\"")) == "aaa");
  // The shorthand is no presentation attribute.
  CHECK(drawn(path("marker=\"url(#a)\"")) == "---");
  // Sheet rules beat attributes, the inline style beats the sheet, invalid values count for nothing.
  CHECK(drawn("<style>.c{marker-end:url(#b)}</style>" + path("marker-end=\"url(#a)\"")) == "--b");
  CHECK(drawn("<style>#p{marker:url(#b)}</style>" + path("style=\"marker-end:none\"")) == "bb-");
  CHECK(drawn(path("marker-end=\"url(#a)\" style=\"marker-end:bogus\"")) == "--a");
  CHECK(drawn(path("marker-end=\"bogus\"")) == "---");
  // Within one block the later declaration wins, shorthand or not.
  CHECK(drawn(path("style=\"marker-end:url(#a);marker:url(#b)\"")) == "bbb");
  CHECK(drawn(path("style=\"marker:url(#b);marker-end:url(#a)\"")) == "bba");
  CHECK(drawn(path("style=\"marker-end:url(#a);marker:none\"")) == "---");
  // Inheritance, through <use> as well, and the CSS-wide keywords.
  CHECK(drawn("<g marker-end=\"url(#a)\">" + path("") + "</g>") == "--a");
  CHECK(drawn("<g marker-end=\"url(#a)\">" + path("marker-end=\"none\"") + "</g>") == "---");
  CHECK(drawn("<g marker-end=\"url(#a)\">" + path("marker-end=\"url(#b)\" style=\"marker-end:inherit\"") + "</g>") ==
        "--a");
  CHECK(drawn("<g marker-end=\"url(#a)\">" + path("style=\"marker-end:initial\"") + "</g>") == "---");
  CHECK(drawn("<defs>" + path("") + "</defs><use href=\"#p\" style=\"marker-start:url(#b)\"/>") == "b--");
  // A reference that names no marker draws nothing, and does not fall back to the inherited one.
  std::vector<std::string> notices;
  CHECK(drawn("<g marker-end=\"url(#a)\">" + path("marker-end=\"url(#p)\"") + "</g>", &notices) == "---");
  CHECK(drawn(path("marker-end=\"url(#nothing)\""), &notices) == "---");
  CHECK(notices.empty());
  CHECK(drawn(path("marker-end=\"url(other.svg#a)\""), &notices) == "---");
  CHECK(mentions(notices, "marker from another file"));

  // Only outlines made of vertices take markers; elements that draw none keep one plain layer.
  const auto plain = read_svg(
      svg(markers + "<g style=\"marker:url(#a)\"><rect width=\"9\" height=\"9\"/><circle r=\"9\"/></g>"
                    "<marker id=\"empty\"/><marker id=\"flat\" markerWidth=\"0\"><rect width=\"9\" height=\"9\"/></marker>"
                    "<g visibility=\"hidden\"><marker id=\"unseen\"><rect width=\"9\" height=\"9\"/></marker></g>"
                    "<marker id=\"bare\"><rect width=\"9\" height=\"9\" fill=\"none\"/></marker>" +
          path("marker-end=\"url(#empty)\"") + path("marker-end=\"url(#flat)\"") +
          path("marker-end=\"url(#unseen)\"") + path("marker-end=\"url(#bare)\"") +
          path("stroke-width=\"0\" marker-end=\"url(#scaled)\"") +
          "<marker id=\"scaled\"><rect width=\"9\" height=\"9\"/></marker>"));
  CHECK(count_layers(plain.layers()) == 9);  // two folders, two shapes, five paths
}

void svg_marker_size_reference_and_clip() {
  // One 10 x 10 square per file; returns the box its path covers.
  struct Placed {
    patchy::VectorPathBounds box;
    bool clipped{false};
    patchy::VectorPathBounds clip;
  };
  const auto place = [](const std::string& attributes, const std::string& line = "stroke-width=\"2\"") {
    const auto document = read_svg(
        svg("<marker id=\"m\" " + attributes + "><path d=\"M0 0H10V10H0Z\"/></marker><path d=\"M10 50H100\" stroke=\"black\" " +
            line + " marker-end=\"url(#m)\"/>"));
    CHECK(document.layers().size() == 1 && document.layers()[0].children().size() == 2);
    const auto& marker = document.layers()[0].children()[1];
    Placed placed;
    placed.box = *marker.vector_shape()->path.bounds();
    if (const auto* mask = marker.vector_mask(); mask != nullptr) {
      placed.clipped = true;
      placed.clip = *mask->path.bounds();
    }
    return placed;
  };
  const auto is_box = [](const patchy::VectorPathBounds& box, double left, double top, double right, double bottom) {
    return std::abs(box.left - left) < 1e-6 && std::abs(box.top - top) < 1e-6 && std::abs(box.right - right) < 1e-6 &&
           std::abs(box.bottom - bottom) < 1e-6;
  };
  // The defaults: 3 x 3 stroke widths, reference at the origin, clipped.
  auto placed = place("");
  CHECK(is_box(placed.box, 100, 50, 120, 70));
  CHECK(placed.clipped && is_box(placed.clip, 100, 50, 106, 56));
  // The stroke width counts even when no stroke is painted.
  placed = place("markerWidth=\"10\" markerHeight=\"10\" refX=\"10\" refY=\"5\"", "style=\"stroke:none;stroke-width:3\"");
  CHECK(is_box(placed.box, 70, 35, 100, 65) && !placed.clipped);
  const std::string user = "markerUnits=\"userSpaceOnUse\" ";
  placed = place(user + "markerWidth=\"1em\" markerHeight=\"10%\" refX=\"5\" refY=\"5\"");
  CHECK(is_box(placed.box, 95, 45, 105, 55) && !placed.clipped);  // a 16 x 10 viewport
  placed = place(user + "markerWidth=\"4px\" markerHeight=\"1in\"");
  CHECK(placed.clipped && is_box(placed.clip, 100, 50, 104, 146));
  // The reference point is in viewBox units; keywords and percentages are shares of it.
  const std::string view = user + "markerWidth=\"20\" markerHeight=\"20\" viewBox=\"0 0 10 10\" ";
  CHECK(is_box(place(view + "refX=\"10\" refY=\"5\"").box, 80, 40, 100, 60));
  CHECK(is_box(place(view + "refX=\"right\" refY=\"center\"").box, 80, 40, 100, 60));
  CHECK(is_box(place(view + "refX=\"100%\" refY=\"50%\"").box, 80, 40, 100, 60));
  // preserveAspectRatio: centered by default, then stretched, then sliced to the lower left.
  const std::string wide = user + "markerWidth=\"20\" markerHeight=\"10\" viewBox=\"0 0 10 10\" refX=\"0\" refY=\"0\" ";
  placed = place(wide);
  CHECK(is_box(placed.box, 100, 50, 110, 60) && !placed.clipped);
  placed = place(wide + "preserveAspectRatio=\"none\"");
  CHECK(is_box(placed.box, 100, 50, 120, 60) && !placed.clipped);
  placed = place(wide + "preserveAspectRatio=\"xMinYMax slice\" ");
  CHECK(is_box(placed.box, 100, 50, 120, 70));
  CHECK(placed.clipped && is_box(placed.clip, 100, 60, 120, 70));
  // overflow: visible and auto do not clip, and a rule can say so.
  CHECK(!place("overflow=\"visible\"").clipped);
  CHECK(!place("style=\"overflow:auto\"").clipped);
  CHECK(place("overflow=\"scroll\"").clipped);

  // The element's whole transform carries the marker, unevenly too.
  const auto turned = read_svg(
      svg("<g transform=\"translate(100 0)\">" + pointer_marker("m") +
          "<path transform=\"scale(1 .5)\" d=\"M0 20V60\" stroke=\"black\" marker-end=\"url(#m)\"/></g>"));
  const auto& head = turned.layers()[0].children()[0].children()[1];
  const auto& anchors = head.vector_shape()->path.subpaths.front().anchors;
  CHECK(std::abs(anchors[1].anchor_x - 100.0) < 1e-9 && std::abs(anchors[1].anchor_y - 35.0) < 1e-9);
  CHECK(std::abs(anchors[0].anchor_x - 105.0) < 1e-9 && std::abs(anchors[0].anchor_y - 30.0) < 1e-9);

  // A stroked chevron that fits keeps no mask; one whose mitered tip leaves the viewport does.
  const auto chevron = [](const std::string& width) {
    const auto document = read_svg(
        svg("<marker id=\"m\" markerUnits=\"userSpaceOnUse\" markerWidth=\"10\" markerHeight=\"10\">"
            "<path d=\"M1 1L8 5L1 9\" fill=\"none\" stroke=\"black\" stroke-width=\"" + width +
            "\"/></marker><path d=\"M10 50H100\" stroke=\"black\" marker-end=\"url(#m)\"/>"));
    return document.layers()[0].children()[1].vector_mask() != nullptr;
  };
  CHECK(!chevron("1.5"));
  CHECK(chevron("2"));  // its tip ends at x = 10.016
}

void svg_marker_vertices_and_directions() {
  struct Expected {
    double x;
    double y;
    double degrees;
  };
  const auto check = [](const std::string& element, const std::vector<Expected>& expected) {
    const auto document = read_svg(svg(pointer_marker("m") + "<g style=\"marker:url(#m)\">" + element + "</g>"));
    const auto& folder = document.layers()[0].children()[0];
    std::vector<const Layer*> markers;
    for (const auto& child : folder.children()) {
      if (child.name().ends_with("Marker") || child.name().starts_with("Mid Marker")) {
        markers.push_back(&child);
      }
    }
    CHECK(markers.size() == expected.size());
    for (std::size_t i = 0; i < markers.size(); ++i) {
      check_pointer(*markers[i], expected[i].x, expected[i].y, expected[i].degrees);
    }
  };
  const auto path = [](const std::string& data) { return "<path d=\"" + data + "\"/>"; };
  check(path("M10 10H50V50"), {{10, 10, 0}, {50, 10, 45}, {50, 50, 90}});
  check("<line x1=\"10\" y1=\"50\" x2=\"10\" y2=\"20\"/>", {{10, 50, -90}, {10, 20, -90}});
  check("<line x1=\"10\" y1=\"10\" x2=\"50\" y2=\"10\" stroke=\"black\" stroke-width=\"4\"/>",
        {{10, 10, 0}, {50, 10, 0}});
  check("<polyline points=\"10,10 50,10 50,50\"/>", {{10, 10, 0}, {50, 10, 45}, {50, 50, 90}});
  // Closed outlines have a marker at both ends of the join, turned half way between its segments.
  check("<polygon points=\"10,10 50,10 50,50\"/>",
        {{10, 10, -67.5}, {50, 10, 45}, {50, 50, 157.5}, {10, 10, -67.5}});
  check(path("M10 10H50V50z"), {{10, 10, -67.5}, {50, 10, 45}, {50, 50, 157.5}, {10, 10, -67.5}});
  // Closed by hand first: the closing segment has no length and takes its neighbor's direction.
  check(path("M10 10H50V50L10 10Z"),
        {{10, 10, -67.5}, {50, 10, 45}, {50, 50, 157.5}, {10, 10, -135}, {10, 10, -67.5}});
  // One set for the whole path: the ends of the inner subpaths are mid vertices.
  check(path("M10 10H50M10 50V20"), {{10, 10, 0}, {50, 10, 0}, {10, 50, -90}, {10, 20, -90}});
  check(path("M10 10H50V50ZM90 50V20"),
        {{10, 10, -67.5}, {50, 10, 45}, {50, 50, 157.5}, {10, 10, -67.5}, {90, 50, -90}, {90, 20, -90}});
  // Drawing on after a closepath adds no vertex where the new subpath starts.
  check(path("M10 10H50V50ZL90 10"),
        {{10, 10, -67.5}, {50, 10, 45}, {50, 50, 157.5}, {10, 10, -67.5}, {90, 10, 0}});
  // Curves use their control points, or the next one when a point sits on the end.
  check(path("M10 50C10 30 50 10 90 10"), {{10, 50, -90}, {90, 10, 0}});
  check(path("M10 50C10 50 50 10 90 10"), {{10, 50, -45}, {90, 10, 0}});
  check(path("M10 50C10 30 90 10 90 10"), {{10, 50, -90}, {90, 10, -std::atan2(20.0, 80.0) * 180.0 / std::numbers::pi}});
  check(path("M10 50Q50 10 90 50T170 50"), {{10, 50, -45}, {90, 50, 45}, {170, 50, -45}});
  // An arc is one segment, however many cubics it becomes.
  check(path("M10 50A20 20 0 0 1 50 50"), {{10, 50, -90}, {50, 50, 90}});
  check(path("M10 50A20 20 0 1 0 30 30"), {{10, 50, 90}, {30, 30, 180}});
  check(path("M10 50A0 0 0 0 1 50 50"), {{10, 50, 0}, {50, 50, 0}});
  // Zero-length segments borrow a direction from their own subpath (the SVG 2 rule).
  check(path("M30 30L30 30L30 50"), {{30, 30, 90}, {30, 30, 90}, {30, 50, 90}});
  check(path("M30 10L30 30L30 30"), {{30, 10, 90}, {30, 30, 90}, {30, 30, 90}});
  check(path("M30 30H50V30V60"), {{30, 30, 0}, {50, 30, 0}, {50, 30, 90}, {50, 60, 90}});
  check(path("M30 30L30 30M50 50V60"), {{30, 30, 0}, {30, 30, 0}, {50, 50, 90}, {50, 60, 90}});
  check(path("M30 30"), {{30, 30, 0}, {30, 30, 0}});
  // Turning straight back: a quarter turn counterclockwise from the way in.
  check(path("M10 30H40H20"), {{10, 30, 0}, {40, 30, -90}, {20, 30, 180}});
  check(path("M30 40V10V30"), {{30, 40, -90}, {30, 10, 180}, {30, 30, 90}});

  const auto facing = [](const std::string& orient) {
    const auto document = read_svg(svg(pointer_marker("m", "orient=\"" + orient + "\"") +
                                       "<path d=\"M10 10V50\" style=\"marker:url(#m)\"/>"));
    const auto& children = document.layers()[0].children();
    return std::pair{pointer_of(children[1]).degrees, pointer_of(children[2]).degrees};
  };
  const auto is = [](const std::pair<double, double>& angles, double start, double end) {
    return std::abs(std::remainder(angles.first - start, 360.0)) < 1e-6 &&
           std::abs(std::remainder(angles.second - end, 360.0)) < 1e-6;
  };
  CHECK(is(facing("auto-start-reverse"), -90, 90));
  CHECK(is(facing("30"), 30, 30) && is(facing("30deg"), 30, 30) && is(facing("0.25turn"), 90, 90));
  CHECK(is(facing("50grad"), 45, 45) && is(facing("3.141592653589793rad"), 180, 180));
  CHECK(is(facing("sideways"), 0, 0));
}

void svg_marker_content_inherits_nests_and_takes_context_paint() {
  // Content inherits from the marker's ancestors, not from the line.
  const auto inherited = read_svg(
      svg("<g fill=\"#00ff00\"><marker id=\"m\" markerWidth=\"9\" markerHeight=\"9\"><path d=\"M0 0H5V5Z\"/></marker></g>"
          "<g fill=\"#0000ff\"><path d=\"M10 50H50\" stroke=\"red\" marker-end=\"url(#m)\"/></g>"));
  const auto* head = child_named(inherited.layers()[1].children()[0], "End Marker");
  CHECK(head != nullptr && head->vector_shape()->fill.color.green == 255 && head->vector_shape()->fill.color.blue == 0);

  // Several shapes, or a marker that is see-through as a whole, stay together in a folder.
  const auto grouped = read_svg(
      svg("<marker id=\"m\" opacity=\".5\" display=\"none\" markerWidth=\"9\" markerHeight=\"9\">"
          "<path d=\"M0 0H5V5Z\"/><circle cx=\"5\" cy=\"5\" r=\"9\"/></marker>"
          "<path d=\"M10 50H50\" stroke=\"red\" marker-end=\"url(#m)\"/>"));
  head = child_named(grouped.layers()[0], "End Marker");
  CHECK(head != nullptr && head->kind() == LayerKind::Group && head->visible());
  CHECK(std::abs(head->opacity() - 0.5F) < 1e-6F && head->children().size() == 2);
  CHECK(head->vector_mask() != nullptr);  // the circle is cut

  // Markers in marker content draw; one that reaches itself does not.
  std::vector<std::string> notices;
  const auto big = [](const std::string& id, const std::string& inner) {
    return "<marker id=\"" + id + "\" markerUnits=\"userSpaceOnUse\" markerWidth=\"60\" markerHeight=\"60\">"
           "<path d=\"M2 15H28\" stroke=\"blue\" marker-end=\"url(#" + inner + ")\"/></marker>";
  };
  const auto nested = read_svg(svg(pointer_marker("tip") + big("outer", "tip") +
                                   "<path d=\"M10 30H50\" stroke=\"black\" marker-end=\"url(#outer)\"/>"),
                               &notices);
  CHECK(notices.empty());
  head = child_named(nested.layers()[0], "End Marker");
  CHECK(head != nullptr && head->kind() == LayerKind::Group && head->children().size() == 2);
  check_pointer(head->children()[1], 78, 45, 0);
  const auto cyclic = read_svg(svg(big("x", "y") + big("y", "x") +
                                   "<path d=\"M10 30H50\" stroke=\"black\" marker-end=\"url(#x)\"/>"),
                               &notices);
  CHECK(mentions(notices, "cyclic SVG marker"));
  CHECK(count_layers(cyclic.layers()) == 5);  // line folder, line, x's folder, x's line, y's line

  // context-fill and context-stroke are the line's paints, without its opacities.
  notices.clear();
  const auto context = read_svg(
      svg("<marker id=\"m\" markerWidth=\"9\" markerHeight=\"9\" overflow=\"visible\">"
          "<circle cx=\"5\" cy=\"5\" r=\"4\" fill=\"context-stroke\" stroke=\"context-fill\"/></marker>"
          "<marker id=\"n\" markerWidth=\"9\" markerHeight=\"9\" overflow=\"visible\"><defs>"
          "<path id=\"u\" d=\"M0 0H5V5Z\" fill=\"context-fill\"/></defs><use href=\"#u\" fill=\"#0000ff\"/>"
          "<use href=\"#u\" fill=\"context-stroke\"/></marker>"
          "<path d=\"M10 30H50\" color=\"#00ff00\" stroke=\"currentColor\" fill=\"#ffa500\" fill-opacity=\".2\" "
          "stroke-opacity=\".3\" marker-start=\"url(#n)\" marker-end=\"url(#m)\"/>"),
      &notices);
  CHECK(notices.empty());
  head = child_named(context.layers()[0], "End Marker");
  CHECK(head != nullptr && std::abs(head->opacity() - 1.0F) < 1e-6F);
  CHECK(head->vector_shape()->fill.color.green == 255 && head->vector_shape()->fill.color.red == 0);
  CHECK(head->vector_shape()->stroke.content.color.red == 255 && head->vector_shape()->stroke.content.color.blue == 0);
  head = child_named(context.layers()[0], "Start Marker");
  CHECK(head != nullptr && head->children().size() == 2);
  CHECK(head->children()[0].vector_shape()->fill.color.blue == 255);
  CHECK(head->children()[1].vector_shape()->fill.color.green == 255);
  // A context gradient runs on across the line and its markers, over the line's own box.
  const auto gradient = read_svg(
      svg("<linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"red\"/><stop offset=\"1\" stop-color=\"blue\"/>"
          "</linearGradient><marker id=\"m\" markerUnits=\"userSpaceOnUse\" markerWidth=\"20\" markerHeight=\"20\" "
          "refX=\"10\" refY=\"10\"><circle cx=\"10\" cy=\"10\" r=\"9\" fill=\"context-fill\"/></marker>"
          "<path d=\"M20 20L100 90L180 20\" fill=\"url(#g)\" style=\"marker:url(#m)\"/>"));
  const auto left = rendered(gradient, 14, 20);
  const auto middle = rendered(gradient, 100, 94);
  const auto right = rendered(gradient, 186, 20);
  // The line's own fill straight above the middle marker: the same point of the ramp.
  const auto line = rendered(gradient, 100, 60);
  if (std::abs(middle[0] - line[0]) > 2 || std::abs(middle[2] - line[2]) > 2) {
    std::fprintf(stderr, "[svg marker] context gradient: marker %d %d %d, line %d %d %d\n", middle[0], middle[1],
                 middle[2], line[0], line[1], line[2]);
  }
  CHECK(left[0] > 250 && left[2] < 5 && right[2] > 250 && right[0] < 5);
  CHECK(std::abs(middle[0] - line[0]) <= 2 && std::abs(middle[2] - line[2]) <= 2);
  CHECK(line[0] > 100 && line[0] < 200 && std::abs(line[0] - line[2]) <= 4);

  // What the importer leaves out or approximates, it says.
  notices.clear();
  (void)read_svg(svg(pointer_marker("m") +
                     "<mask id=\"k\"><path d=\"M0 0H90V90Z\" fill=\"white\" marker-end=\"url(#m)\"/></mask>"
                     "<marker id=\"t\" orient=\"45\" markerWidth=\"9vw\"><text>Hi</text></marker>"
                     "<rect width=\"90\" height=\"90\" mask=\"url(#k)\"/>"
                     "<path d=\"M10 30H50\" stroke=\"black\" marker-end=\"url(#t)\"/>"),
                 &notices);
  CHECK(mentions(notices, "inside a mask or a pattern"));
  CHECK(mentions(notices, "unsupported unit"));
  CHECK(mentions(notices, "without turning it"));
}

void svg_marker_follows_paint_order() {
  const auto names = [](const std::string& paint_order, const std::string& fill = "gold") {
    const auto document = read_svg(svg(pointer_marker("m") + "<path id=\"P\" d=\"M10 20H40V50\" stroke=\"black\" fill=\"" +
                                       fill + "\" stroke-width=\"8\" style=\"paint-order:" + paint_order +
                                       "\" marker-mid=\"url(#m)\"/>"));
    std::string result;
    for (const auto& child : document.layers()[0].children()) {
      result += child.name() == "P Path" ? 'p' : child.name() == "P Path Stroke" ? 's' : 'm';
    }
    return result;
  };
  CHECK(names("normal") == "pm");
  CHECK(names("fill") == "pm");
  CHECK(names("markers") == "mp");
  CHECK(names("stroke") == "spm");
  CHECK(names("markers stroke") == "msp");
  CHECK(names("fill markers") == "pms");
  CHECK(names("stroke markers") == "smp");
  // With only a stroke to draw, nothing needs splitting.
  CHECK(names("fill markers", "none") == "mp");
  CHECK(names("stroke markers", "none") == "pm");
}

void svg_marker_limits_keep_the_file_as_layers() {
  const std::string arrow = pointer_marker("m");
  const std::string line = "<path d=\"M10 10H50\" stroke=\"black\" marker-end=\"url(#m)\"/>";
  const auto repeat = [](const std::string& text, int count) {
    std::string result;
    for (int i = 0; i < count; ++i) {
      result += text;
    }
    return result;
  };
  // As many lines as a file may have, each with an arrowhead: none of it counts as drawables.
  std::vector<std::string> notices;
  const auto full = read_svg(svg(arrow + repeat(line, 2000)), &notices);
  CHECK(notices.empty());
  CHECK(full.layers().size() == 2000 && count_layers(full.layers()) == 6000);

  // Past the marker limit the rest of the lines stay, without markers.
  const std::string pair =
      "<marker id=\"m\" markerWidth=\"9\" markerHeight=\"9\"><path d=\"M0 0H5V5Z\"/><path d=\"M0 0V5H5Z\"/></marker>";
  const auto over = read_svg(svg(pair + repeat(line, 1000)), &notices);
  CHECK(mentions(notices, "too many markers"));
  CHECK(over.layers().size() == 1000);
  CHECK(over.layers().front().kind() == LayerKind::Group && over.layers().back().kind() != LayerKind::Group);
  CHECK(count_layers(over.layers()) <= 1000 + 666 + 2000);

  // One long outline, and markers that multiply inside each other.
  notices.clear();
  std::string points;
  for (int i = 0; i < 5000; ++i) {
    points += std::to_string(i % 200) + "," + std::to_string(i % 90) + " ";
  }
  const auto longest =
      read_svg(svg(arrow + "<polyline points=\"" + points + "\" stroke=\"black\" marker-mid=\"url(#m)\"/>"), &notices);
  CHECK(mentions(notices, "too many markers"));
  CHECK(longest.layers().size() == 1 && longest.layers()[0].children().size() == 2001);
  notices.clear();
  std::string tree;
  for (int i = 0; i < 12; ++i) {
    tree += "<marker id=\"t" + std::to_string(i) + "\" overflow=\"visible\"><g><path d=\"" + repeat("M0 0H1", 8) +
            "\" marker-mid=\"url(#t" + std::to_string(i + 1) + ")\"/></g></marker>";
  }
  const auto explosive =
      read_svg(svg(tree + "<path d=\"M10 10H50\" stroke=\"black\" marker-end=\"url(#t0)\"/><rect width=\"5\" height=\"5\"/>"),
               &notices);
  CHECK(mentions(notices, "too many markers"));
  CHECK(count_layers(explosive.layers()) == 2);

  // Large content runs out of budget before it runs out of layers.
  notices.clear();
  std::string heavy = "<marker id=\"m\"><path d=\"M0 0" + repeat("L3 3L0 3", 100000) + "Z\"/></marker>";
  const auto weighed = read_svg(svg(heavy + repeat("<path d=\"M1 1H9\" marker-end=\"url(#m)\"/>", 30)), &notices);
  CHECK(mentions(notices, "too many markers"));
  CHECK(weighed.layers().size() == 30 && weighed.layers().back().kind() != LayerKind::Group);

  // Nesting stops at a depth of its own, and <use> inside markers leaves the document's alone.
  notices.clear();
  std::string chain;
  for (int i = 0; i < 60; ++i) {
    chain += "<marker id=\"c" + std::to_string(i) +
             "\" overflow=\"visible\"><path d=\"M0 0H1\" stroke=\"red\" marker-end=\"url(#c" +
             std::to_string(i + 1) + ")\"/></marker>";
  }
  (void)read_svg(svg(chain + "<path d=\"M10 10H50\" stroke=\"black\" marker-end=\"url(#c0)\"/>"), &notices);
  CHECK(mentions(notices, "nesting is too deep"));
}

void svg_marker_saves_as_shapes_and_reopens() {
  const auto document = read_svg(
      svg("<rect width=\"200\" height=\"100\" fill=\"white\"/>" + pointer_marker("tip", "orient=\"auto\" refX=\"8\"") +
          "<marker id=\"dot\" markerUnits=\"userSpaceOnUse\" markerWidth=\"14\" markerHeight=\"14\" refX=\"7\" "
          "refY=\"7\" orient=\"30\"><circle cx=\"7\" cy=\"7\" r=\"9\" fill=\"#0060c0\"/>"
          "<path d=\"M3 3L11 11\" stroke=\"white\" stroke-width=\"2\"/></marker>"
          "<marker id=\"cut\" markerUnits=\"userSpaceOnUse\" markerWidth=\"12\" markerHeight=\"12\" refX=\"6\" "
          "refY=\"6\"><circle cx=\"6\" cy=\"6\" r=\"8\" fill=\"green\"/></marker>"
          "<path d=\"M20 80L60 20L100 80\" fill=\"none\" stroke=\"black\" stroke-width=\"3\" opacity=\".6\" "
          "marker-start=\"url(#dot)\" marker-mid=\"url(#cut)\" marker-end=\"url(#tip)\"/>"
          "<line x1=\"120\" y1=\"80\" x2=\"180\" y2=\"30\" stroke=\"purple\" stroke-width=\"4\" "
          "marker-end=\"url(#tip)\"/>"));
  // The dry run agrees with the writer: nothing has to become an image.
  CHECK(patchy::svg::DocumentIo::baked_content(document).empty());
  std::vector<std::string> notices;
  const auto bytes = patchy::svg::DocumentIo::write(document, &notices);
  CHECK(notices.empty());
  const std::string text(bytes.begin(), bytes.end());
  CHECK(text.find("<marker") == std::string::npos && text.find("marker-") == std::string::npos);
  CHECK(text.find("<image") == std::string::npos && text.find("<clipPath") != std::string::npos);
  CHECK(text.find("<line ") != std::string::npos);

  const auto reopened = read_svg(text, &notices);
  CHECK(notices.empty());
  CHECK(count_layers(reopened.layers()) == count_layers(document.layers()));
  const auto& folder = reopened.layers()[1];
  CHECK(folder.kind() == LayerKind::Group && std::abs(folder.opacity() - 0.6F) < 1e-5F);
  CHECK(folder.children().size() == 4);
  const auto before = patchy::Compositor().flatten_rgb8(document);
  const auto after = patchy::Compositor().flatten_rgb8(reopened);
  int worst = 0;
  for (std::size_t i = 0; i < std::as_const(before).data().size(); ++i) {
    worst = std::max(worst, std::abs(int{std::as_const(before).data()[i]} - int{std::as_const(after).data()[i]}));
  }
  CHECK(worst <= 2);
  // Inside the clipped marker, and just past its corner where only the paper shows.
  CHECK(rendered(document, 60, 24)[1] > rendered(document, 60, 24)[0]);
  CHECK((rendered(document, 60, 13) == std::array<int, 3>{255, 255, 255}));
}

}  // namespace

std::vector<patchy::test::TestCase> svg_marker_tests() {
  return {
      {"svg_marker_line_becomes_a_folder", svg_marker_line_becomes_a_folder},
      {"svg_marker_properties_cascade_and_inherit", svg_marker_properties_cascade_and_inherit},
      {"svg_marker_size_reference_and_clip", svg_marker_size_reference_and_clip},
      {"svg_marker_vertices_and_directions", svg_marker_vertices_and_directions},
      {"svg_marker_content_inherits_nests_and_takes_context_paint",
       svg_marker_content_inherits_nests_and_takes_context_paint},
      {"svg_marker_follows_paint_order", svg_marker_follows_paint_order},
      {"svg_marker_limits_keep_the_file_as_layers", svg_marker_limits_keep_the_file_as_layers},
      {"svg_marker_saves_as_shapes_and_reopens", svg_marker_saves_as_shapes_and_reopens},
  };
}
