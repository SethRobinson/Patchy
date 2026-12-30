#pragma once

#include "core/vector_shape.hpp"

#include <array>
#include <optional>
#include <vector>

// Live-shape parameter -> path regeneration. The generated subpaths reproduce
// Photoshop 27.8's own knot constructions (docs/vector-psd-encodings.md):
// - sharp rectangle: 4 corner knots TL/TR/BR/BL clockwise;
// - rounded rectangle: per rounded corner two smooth knots (arc start/end)
//   with kappa handles, starting at the top-left arc's top-edge end;
//   zero-radius corners collapse to one corner knot;
// - ellipse: 4 smooth knots top/right/bottom/left with kappa handles;
// - line: the width-w quad [start+n, start-n, end-n, end+n] with
//   n = (w/2) * (-dy, dx)/|d|; arrowheads (Patchy-authored; Photoshop renders
//   the path regardless) wider than the line make one outline with it (start
//   cap, -n side, end cap, +n side), narrower ones separate head polygons in
//   the same shape group. A head longer than the line keeps its size (its back
//   passes the line's other end); two heads share the line, each at most as long
//   as lets their backs meet (docs/vector-tools-lines.md, "A head longer than its line").
// All arithmetic is +,*,sqrt on doubles (no trig), deterministic across
// toolchains.
namespace patchy {

inline constexpr double kLiveShapeKappa = 0.5522847498307936;

// The largest arrowhead width or length Patchy sets on a line, in pixels: one ceiling for
// Shape Appearance, the appearance properties, weight changes and scripts.
inline constexpr double kLiveLineArrowMaxSize = 30000.0;

// Regenerates the subpaths for one live-shape group. Every returned subpath is
// closed, op Add, shape_group = params.index. Returns an empty vector for
// kinds without a generator (None/Custom).
[[nodiscard]] std::vector<PathSubpath> generate_live_shape_subpaths(const LiveShapeParams& params);

// Shared center-out Polygon/Star tool geometry, angle in radians; a corner radius above 0
// rounds the outer corners as round_polygon_corners does.
[[nodiscard]] PathSubpath generate_polygon_subpath(double cx, double cy, double radius,
                                                  double angle_radians, int sides, int star_inset,
                                                  double corner_radius = 0.0);

// Rounds the outer corners of a closed corner-only polygon (every vertex, or with `star`
// the even ones; the inner ones stay sharp) into circular arcs of `corner_radius`, at most
// polygon_max_corner_radius: each corner becomes two smooth knots, the arc's start on the
// side coming in and its end on the side going out, with the cubic handles of a circular
// arc ((4/3) tan(turn / 4) r). Photoshop's rounded polygon is the same construction
// (GitHub #797 calibration). No-op at 0 or on a subpath that has curves.
void round_polygon_corners(PathSubpath& subpath, double corner_radius, bool star);
// The largest corner radius whose arcs still fit `subpath`'s sides: on a plain polygon two
// arcs may meet at a side's middle, on a star an arc takes at most half of a side.
[[nodiscard]] double polygon_max_corner_radius(const PathSubpath& subpath, bool star);
// The same for a live polygon (its sharp outline); 0 for other kinds.
[[nodiscard]] double live_polygon_max_corner_radius(const LiveShapeParams& params);
// The share of polygon_max_corner_radius an edit may store (GitHub #798 follow-up): at the
// whole of it a plain polygon's arcs meet and it is a circle or an oval, so a new radius stops
// where each side still has a quarter of its length straight (a star's outer arcs take at most
// three eighths of a side). Only what an edit stores is held to it: the generator still rounds
// a stored radius as far as polygon_max_corner_radius, so older documents and Photoshop's
// polygons draw as they did.
inline constexpr double kPolygonEditCornerRadiusShare = 0.75;
// The largest Corner radius an edit stores for `subpath` (a sharp polygon) or for a live
// polygon: kPolygonEditCornerRadiusShare of the generator's limit. Every place that sets the
// radius (the drawing drag, the options bar, Properties, Shape Appearance, scripts) clamps to it.
[[nodiscard]] double polygon_edit_corner_radius_limit(const PathSubpath& subpath, bool star);
[[nodiscard]] double live_polygon_edit_corner_radius_limit(const LiveShapeParams& params);

// A star's Inner radius and curved sides (GitHub #820, docs/vector-tools-polygons.md):
// generator values that apply to every point alike, set in fields only.
// The range of polygon_left_curve / polygon_right_curve, in percent of half a side's length.
// At 200 the middle of a side stands off it by half the side's length, a half-round scallop
// (GitHub #824; 100 until then). Further out the lobes of a shallow star swell past their
// own points toward their neighbours, so the range ends there.
inline constexpr int kPolygonCurveMin = -200;
inline constexpr int kPolygonCurveMax = 200;
// True when `params` is a star (Star inset above 0) with an Inner radius or a curved side:
// the generator then calls shape_star_outline. False leaves the path exactly what
// round_polygon_corners makes, the outline every earlier build wrote.
[[nodiscard]] bool live_polygon_star_shaping_active(const LiveShapeParams& params) noexcept;
// Shapes a closed corner-only star (even vertices the points, odd ones the indents, in the
// generator's clockwise order). Each side leaving a point bows by `right_curve`, each side
// arriving at one by `left_curve`: a quadratic curve whose apex sits over the side's middle,
// off the side by that percent of half its length (outward above 0), held back before the
// sides of neighbouring points would touch and inside the side's own sector about the star's
// centre, so no two sides meet in a stretched box either (GitHub #824). Then every point rounds by `corner_radius` and
// every indent by `inner_radius`, each a circular arc between the tangents of its two
// sides, at most as far as the shorter of those tangents reaches its side's apex. With
// straight sides and no inner radius the outline is round_polygon_corners' own.
void shape_star_outline(PathSubpath& subpath, double corner_radius, double inner_radius, int left_curve,
                        int right_curve);
// The largest Inner radius a live star's indents can take with its curves (0 for a plain
// polygon and other kinds): each indent's arc reaches the apex of the nearer of its two
// sides. With curved sides live_polygon_max_corner_radius measures the points the same way.
[[nodiscard]] double live_polygon_max_inner_radius(const LiveShapeParams& params);
// What an edit may store (GitHub #824; three quarters of the above until then). On straight
// sides it is all of it: the arc ends at the side's middle and the outline stays smooth. A
// curved side keeps a part of its leg, more the further it bows (a quarter at 100%), so the
// rest of the side never bends tighter than an eighth of the leg's length; at the whole leg
// the side would be a straight line that meets the arc in a corner.
[[nodiscard]] double live_polygon_edit_inner_radius_limit(const LiveShapeParams& params);
// The radii the outline is drawn with: the stored value, at most what the generator rounds
// (live_polygon_max_corner_radius, live_polygon_max_inner_radius). The fields show these, so
// a number never stands for more than the shape has (GitHub #824). A plain polygon's Inner
// radius is the value it keeps for a star.
[[nodiscard]] double live_polygon_used_corner_radius(const LiveShapeParams& params);
[[nodiscard]] double live_polygon_used_inner_radius(const LiveShapeParams& params);
// Stores a new Inner radius on a live polygon, held to live_polygon_edit_inner_radius_limit
// for a star; a plain polygon keeps the value as typed (it shapes nothing until Star inset
// is above 0). Every place that sets the Inner radius goes through it (Properties, Shape
// Appearance, the appearance properties, the tool's new polygons, scripts). Set the curves
// first: the limit follows them.
void set_live_polygon_inner_radius(LiveShapeParams& params, double radius);

// The live polygon whose generate_live_shape_subpaths output `path` is (within a
// fraction of a pixel), or nullopt. Only a path of exactly one closed subpath qualifies:
// corner-only, or with rounded corners as round_polygon_corners makes them (GitHub #798);
// an axis-aligned rectangle never does (it may be a rectangle whose live data is gone).
// The PSD reader uses it to give a reopened polygon back its Sides, Star inset, Corner
// radius and box, since the writer leaves polygon origination out (GitHub #643). It fits
// the generator's parameters; it never measures corners of arbitrary paths
// (docs/legal-constraints-interface.md, "Shape drag points").
[[nodiscard]] std::optional<LiveShapeParams> recognize_live_polygon(const VectorPath& path);

// True when the subpaths of `params.index` in `path` are what `params` generates, anchors and
// handles within a fraction of a pixel (the tolerance recognize_live_polygon uses). The PSD
// reader checks Photoshop's polygon record against the stored path with it (GitHub #797).
[[nodiscard]] bool live_polygon_matches_group(const VectorPath& path, const LiveShapeParams& params);

// The live sharp Rectangle or Ellipse whose generate_live_shape_subpaths output `path` is
// (one closed subpath of 4 knots, within a fraction of a pixel), or nullopt. With
// `any_start`, the same outline started at another knot or run the other way also counts:
// the caller then puts the generated path in its place (replace_live_shape_group), which
// fills the same and strokes the same unless the stroke is dashed. The XCF reader uses it
// for GIMP's vector layers, which keep no shape settings (GitHub #788).
[[nodiscard]] std::optional<LiveShapeParams> recognize_live_box_shape(const VectorPath& path, bool any_start);

// Fills box_corners (A..D clockwise from top-left) from the bbox.
void populate_live_shape_box_corners(LiveShapeParams& params) noexcept;

// Maps the parameters through a positive axis-aligned scale + translate (a, 0, 0, d, tx, ty),
// the one matrix family live shapes survive; radii and weights take the mean scale.
void scale_live_shape_params(LiveShapeParams& params, double sx, double sy, double tx, double ty) noexcept;

// Moves every position in the parameters by (dx, dy).
void translate_live_shape_params(LiveShapeParams& params, double dx, double dy) noexcept;

// The cosine and sine of an angle in degrees, exact (0, 1, -1) at every multiple of 90.
struct RotationCosSin {
  double cos{1.0};
  double sin{0.0};
};
[[nodiscard]] RotationCosSin rotation_cos_sin(double degrees) noexcept;

// The affine (a, b, c, d, tx, ty as transform_vector_path takes it) that turns points by
// `degrees` about (pivot_x, pivot_y): clockwise on screen (y down) for a positive angle.
[[nodiscard]] std::array<double, 6> rotation_matrix_about(double pivot_x, double pivot_y, double degrees) noexcept;

// `params` turned by `degrees` about (pivot_x, pivot_y), when its kind can say that: a
// line at any angle, a polygon with a square box at any angle, and a rectangle, rounded
// rectangle, ellipse or stretched polygon at a multiple of 90 degrees (the box turns and
// the corner radii go round with it). nullopt otherwise: the path is turned instead and
// stops being a live shape (the shape tools' rotate, GitHub issue 716).
[[nodiscard]] std::optional<LiveShapeParams> rotate_live_shape_params(const LiveShapeParams& params, double pivot_x,
                                                                      double pivot_y, double degrees);

// The live parameters of `group` while its subpaths are still exactly what they generate,
// up to a translation (a Path Select move, which keeps no annotation of its own): the
// result is translated to match. nullopt once a point edit changed the shape, or when no
// entry covers the group (GitHub #521: work and saved paths keep their parameters this way).
[[nodiscard]] std::optional<LiveShapeParams> resolve_live_shape_group(
    const VectorPath& path, const std::vector<LiveShapeParams>& origination, std::int32_t group);

// After a direct edit of a shape layer's path: each live-shape annotation whose group is
// still the shape it generates, up to a translation (a Path Select or Ctrl+shape-tool drag,
// a nudge, an align), moves with it; a touched group that no longer matches loses its
// annotation (drop_live_shape_origination, Photoshop's keyShapeInvalidated). A moved polygon
// stays a live polygon this way (GitHub #643).
void keep_or_drop_live_shapes_after_path_edit(VectorShapeContent& content,
                                              const std::vector<int>& touched_groups);

// Regenerates `params.index`'s subpaths from `params` in place: the first subpath's
// position and combine op are kept. False when the group is missing or nothing generates.
bool replace_live_shape_group(VectorPath& path, const LiveShapeParams& params);

// The two points of the drag that drew a live Polygon or Line, which the shape tools show
// on the canvas to edit it (GitHub #690 follow-up). A polygon has them only while its box
// is square, what the center-out drag makes: a W / H edit that stretched it has no single
// radius to drag. docs/vector-tools-shape-handles.md, "Drag points on a live Polygon and Line".
struct LiveShapePoint {
  double x{0.0};
  double y{0.0};
};
[[nodiscard]] bool live_polygon_is_regular(const LiveShapeParams& params) noexcept;
[[nodiscard]] LiveShapePoint live_polygon_center(const LiveShapeParams& params) noexcept;
[[nodiscard]] LiveShapePoint live_polygon_first_vertex(const LiveShapeParams& params) noexcept;
// The step Shift snaps the first vertex direction of a Polygon drawing drag to, in degrees:
// the step Rotate View, the Crop rotate and the shape tools' rotate use (GitHub #754).
inline constexpr double kPolygonAngleSnapDegrees = 15.0;
// `radians` at the nearest whole step of kPolygonAngleSnapDegrees (a tie goes away from 0).
[[nodiscard]] double snap_polygon_angle(double radians) noexcept;
// What Shift snaps the first vertex direction to, in a Polygon drawing drag and in a drag of a
// finished polygon's vertex point (GitHub #815): the nearest of the kPolygonAngleSnapDegrees
// steps and the directions that lay the bottom side of a polygon of `sides` flat (a star's two
// lowest points level), which are 90 - 180 / sides degrees plus whole turns of 360 / sides.
// Eight and ten sides have no flat-bottom direction on a 15 degree step. A tie goes to the 15
// degree step.
[[nodiscard]] double snap_polygon_drag_angle(double radians, int sides) noexcept;
// Puts the first vertex at (x, y) about the unchanged center: the radius and polygon_angle
// follow exactly as in the Polygon tool's center-out drag; Sides and Star inset stay. With
// `snap_angle` (Shift) the angle is snap_polygon_drag_angle's for the polygon's own sides and
// the radius still the distance to (x, y). False (params untouched) when the point is under a
// pixel from the center.
bool set_live_polygon_first_vertex(LiveShapeParams& params, double x, double y, bool snap_angle = false) noexcept;
// Moves one end of a live line (`end`: the end point, else the start); the other end, the
// weight and the arrowheads stay, and the box is refitted to the line the parameters
// generate. False (params untouched) when the line would be under a pixel long.
bool set_live_line_point(LiveShapeParams& params, bool end, double x, double y);

}  // namespace patchy
