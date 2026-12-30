#include "core/vector_live_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>

namespace patchy {

namespace {

PathAnchor corner_anchor(double x, double y) {
  PathAnchor anchor;
  anchor.anchor_x = anchor.in_x = anchor.out_x = x;
  anchor.anchor_y = anchor.in_y = anchor.out_y = y;
  anchor.smooth = false;
  return anchor;
}

// A smooth knot whose handles default to the anchor; callers move in/out.
PathAnchor smooth_anchor(double x, double y) {
  auto anchor = corner_anchor(x, y);
  anchor.smooth = true;
  return anchor;
}

std::vector<PathSubpath> rectangle_subpaths(const LiveShapeParams& params) {
  PathSubpath subpath;
  subpath.closed = true;
  subpath.op = PathCombineOp::Add;
  subpath.shape_group = params.index;
  subpath.anchors = {
      corner_anchor(params.left, params.top),
      corner_anchor(params.right, params.top),
      corner_anchor(params.right, params.bottom),
      corner_anchor(params.left, params.bottom),
  };
  return {std::move(subpath)};
}

std::vector<PathSubpath> rounded_rectangle_subpaths(const LiveShapeParams& params) {
  const double width = params.right - params.left;
  const double height = params.bottom - params.top;
  // Proportional clamp so opposing radii never overlap (per side).
  auto radii = params.corner_radii;  // TL, TR, BR, BL
  for (auto& radius : radii) {
    radius = std::max(0.0, radius);
  }
  double scale = 1.0;
  const auto limit = [&scale](double a, double b, double extent) {
    if (a + b > extent && a + b > 0.0) {
      scale = std::min(scale, extent / (a + b));
    }
  };
  limit(radii[0], radii[1], width);
  limit(radii[3], radii[2], width);
  limit(radii[0], radii[3], height);
  limit(radii[1], radii[2], height);
  for (auto& radius : radii) {
    radius *= scale;
  }
  const double rtl = radii[0];
  const double rtr = radii[1];
  const double rbr = radii[2];
  const double rbl = radii[3];
  if (rtl <= 0.0 && rtr <= 0.0 && rbr <= 0.0 && rbl <= 0.0) {
    return rectangle_subpaths(params);
  }

  PathSubpath subpath;
  subpath.closed = true;
  subpath.op = PathCombineOp::Add;
  subpath.shape_group = params.index;
  auto& anchors = subpath.anchors;

  // Photoshop's construction: knots run clockwise starting at the top-left
  // arc's end on the top edge; each rounded corner contributes its arc start
  // and end knots (smooth, one kappa handle each); the top-left arc's start
  // knot closes the loop. Zero-radius corners collapse to one corner knot.
  const double left = params.left;
  const double top = params.top;
  const double right = params.right;
  const double bottom = params.bottom;

  bool tl_pending_start = false;
  if (rtl > 0.0) {
    // Arc end on the top edge: in-handle reaches back toward the arc.
    auto arc_end = smooth_anchor(left + rtl, top);
    arc_end.in_x = left + rtl - kLiveShapeKappa * rtl;
    arc_end.in_y = top;
    anchors.push_back(arc_end);
    tl_pending_start = true;
  } else {
    anchors.push_back(corner_anchor(left, top));
  }
  if (rtr > 0.0) {
    auto arc_start = smooth_anchor(right - rtr, top);
    arc_start.out_x = right - rtr + kLiveShapeKappa * rtr;
    arc_start.out_y = top;
    anchors.push_back(arc_start);
    auto arc_end = smooth_anchor(right, top + rtr);
    arc_end.in_x = right;
    arc_end.in_y = top + rtr - kLiveShapeKappa * rtr;
    anchors.push_back(arc_end);
  } else {
    anchors.push_back(corner_anchor(right, top));
  }
  if (rbr > 0.0) {
    auto arc_start = smooth_anchor(right, bottom - rbr);
    arc_start.out_x = right;
    arc_start.out_y = bottom - rbr + kLiveShapeKappa * rbr;
    anchors.push_back(arc_start);
    auto arc_end = smooth_anchor(right - rbr, bottom);
    arc_end.in_x = right - rbr + kLiveShapeKappa * rbr;
    arc_end.in_y = bottom;
    anchors.push_back(arc_end);
  } else {
    anchors.push_back(corner_anchor(right, bottom));
  }
  if (rbl > 0.0) {
    auto arc_start = smooth_anchor(left + rbl, bottom);
    arc_start.out_x = left + rbl - kLiveShapeKappa * rbl;
    arc_start.out_y = bottom;
    anchors.push_back(arc_start);
    auto arc_end = smooth_anchor(left, bottom - rbl);
    arc_end.in_x = left;
    arc_end.in_y = bottom - rbl + kLiveShapeKappa * rbl;
    anchors.push_back(arc_end);
  } else {
    anchors.push_back(corner_anchor(left, bottom));
  }
  if (tl_pending_start) {
    auto arc_start = smooth_anchor(left, top + rtl);
    arc_start.out_x = left;
    arc_start.out_y = top + rtl - kLiveShapeKappa * rtl;
    anchors.push_back(arc_start);
  }
  return {std::move(subpath)};
}

std::vector<PathSubpath> ellipse_subpaths(const LiveShapeParams& params) {
  const double cx = (params.left + params.right) / 2.0;
  const double cy = (params.top + params.bottom) / 2.0;
  const double rx = (params.right - params.left) / 2.0;
  const double ry = (params.bottom - params.top) / 2.0;
  const double kx = kLiveShapeKappa * rx;
  const double ky = kLiveShapeKappa * ry;

  PathSubpath subpath;
  subpath.closed = true;
  subpath.op = PathCombineOp::Add;
  subpath.shape_group = params.index;

  auto top = smooth_anchor(cx, params.top);
  top.in_x = cx - kx;
  top.out_x = cx + kx;
  auto right = smooth_anchor(params.right, cy);
  right.in_y = cy - ky;
  right.out_y = cy + ky;
  auto bottom = smooth_anchor(cx, params.bottom);
  bottom.in_x = cx + kx;
  bottom.out_x = cx - kx;
  auto left = smooth_anchor(params.left, cy);
  left.in_y = cy + ky;
  left.out_y = cy - ky;
  subpath.anchors = {top, right, bottom, left};
  return {std::move(subpath)};
}

// Drops repeated points and there-and-back spikes from a closed corner outline: the heads
// of a short line can put two of its points on one spot.
void clean_closed_outline(std::vector<PathAnchor>& anchors) {
  constexpr double kSamePoint = 1e-7;
  const auto same = [](const PathAnchor& a, const PathAnchor& b) {
    return std::abs(a.anchor_x - b.anchor_x) <= kSamePoint && std::abs(a.anchor_y - b.anchor_y) <= kSamePoint;
  };
  bool changed = true;
  while (changed && anchors.size() > 3) {
    changed = false;
    for (std::size_t index = 0; index < anchors.size(); ++index) {
      const auto next = (index + 1) % anchors.size();
      const auto after = (index + 2) % anchors.size();
      // A, A: one of the pair. A, B, A: the spike's point B (the pair then goes as A, A).
      if (same(anchors[index], anchors[next]) || same(anchors[index], anchors[after])) {
        anchors.erase(anchors.begin() + static_cast<std::ptrdiff_t>(next));
        changed = true;
        break;
      }
    }
  }
}

std::vector<PathSubpath> line_subpaths(const LiveShapeParams& params) {
  const double dx = params.line_end_x - params.line_start_x;
  const double dy = params.line_end_y - params.line_start_y;
  const double length = std::sqrt(dx * dx + dy * dy);
  if (!(length > 0.0)) {
    return {};
  }
  const double dir_x = dx / length;
  const double dir_y = dy / length;
  const double half = std::max(params.line_weight, 0.0) / 2.0;
  // Photoshop's quad: [start+n, start-n, end-n, end+n], n = half * (-dy, dx).
  const double nx = -dir_y * half;
  const double ny = dir_x * half;

  std::vector<PathSubpath> subpaths;

  double head_length = params.arrow_length > 0.0 ? params.arrow_length : 0.0;
  const double head_half_width = std::max(params.arrow_width, 0.0) / 2.0;
  const bool start_head = params.arrow_start && head_length > 0.0;
  const bool end_head = params.arrow_end && head_length > 0.0;
  // A head wider than the shaft makes one outline with it (GitHub #622 follow-up): the
  // shaft's edges run to where they meet the head's back edges, then around the head. One
  // outline leaves no overlap, which the shape group's even-odd fill would punch out, and
  // no gap behind a concave head's notch.
  const bool merged = (start_head || end_head) && head_half_width > half;
  // Concavity pulls the middle of a head's back toward the tip (positive) or away
  // (negative); Photoshop stores percent, -50 to 50.
  const double concavity = std::clamp(static_cast<double>(params.arrow_concavity) / 100.0, -0.5, 0.5);
  const double reach = merged ? half / head_half_width : 1.0;  // along a back edge, notch to corner
  // Where a head's back meets the shaft's edge, as a share of the head's length from its tip.
  const double back = merged ? 1.0 - concavity * (1.0 - reach) : 1.0;

  // A head keeps its size on a line shorter than it (local-051): its tip stays on the
  // line's end and its back passes the other end. Two heads share the line instead: each is
  // at most as long as lets their backs meet in the middle, at its own width.
  bool heads_meet = false;
  if (start_head && end_head) {
    const double extent = std::max(1.0, back);  // the corners, or a convex head's meeting points
    if (2.0 * head_length * extent >= length) {
      head_length = length / (2.0 * extent);
      heads_meet = true;
    }
  }

  if (merged) {
    const double hx = -dir_y * head_half_width;
    const double hy = dir_x * head_half_width;
    PathSubpath outline;
    outline.closed = true;
    outline.op = PathCombineOp::Add;
    outline.shape_group = params.index;

    if (start_head != end_head && head_length * back >= length) {
      // One head, and no shaft left in front of its back: the head alone, plus what the
      // line still fills of a concave head's notch.
      const double tip_x = start_head ? params.line_start_x : params.line_end_x;
      const double tip_y = start_head ? params.line_start_y : params.line_end_y;
      const double toward_x = start_head ? dir_x : -dir_x;  // from the tip back along the line
      const double toward_y = start_head ? dir_y : -dir_y;
      const double first = start_head ? 1.0 : -1.0;
      const double base_x = tip_x + toward_x * head_length;
      const double base_y = tip_y + toward_y * head_length;
      const double notch = head_length * (1.0 - concavity);  // tip to the middle of the back
      std::vector<PathAnchor> head{corner_anchor(base_x + first * hx, base_y + first * hy),
                                   corner_anchor(tip_x, tip_y),
                                   corner_anchor(base_x - first * hx, base_y - first * hy)};
      std::vector<PathAnchor> rest;
      if (concavity > 0.0 && notch < length) {
        // The line's other end sits inside the notch: the back edges are cut off there.
        const double free_x = tip_x + toward_x * length;
        const double free_y = tip_y + toward_y * length;
        const double share = (length - notch) / (head_length * concavity);
        rest = {corner_anchor(free_x - first * hx * share, free_y - first * hy * share),
                corner_anchor(free_x + first * hx * share, free_y + first * hy * share)};
      } else {
        rest = {corner_anchor(tip_x + toward_x * notch, tip_y + toward_y * notch)};
      }
      // The same walk as below: the start's side of the outline first.
      auto& leading = start_head ? head : rest;
      auto& trailing = start_head ? rest : head;
      outline.anchors = std::move(leading);
      outline.anchors.insert(outline.anchors.end(), trailing.begin(), trailing.end());
      clean_closed_outline(outline.anchors);
      subpaths.push_back(std::move(outline));
      return subpaths;
    }

    // A head at (tip_x, tip_y) whose shaft runs along (toward_x, toward_y), listed from
    // the side `first` (+1: the +n side) to the other.
    const auto append_head = [&](double tip_x, double tip_y, double toward_x, double toward_y, double first) {
      const double base_x = tip_x + toward_x * head_length;
      const double base_y = tip_y + toward_y * head_length;
      const double mid_x = base_x - toward_x * head_length * concavity;
      const double mid_y = base_y - toward_y * head_length * concavity;
      for (const double side : {first, -first}) {
        const double corner_x = base_x + side * hx;
        const double corner_y = base_y + side * hy;
        const double join_x = mid_x + (corner_x - mid_x) * reach;
        const double join_y = mid_y + (corner_y - mid_y) * reach;
        if (side == first) {
          outline.anchors.push_back(corner_anchor(join_x, join_y));
          outline.anchors.push_back(corner_anchor(corner_x, corner_y));
          outline.anchors.push_back(corner_anchor(tip_x, tip_y));
        } else {
          outline.anchors.push_back(corner_anchor(corner_x, corner_y));
          outline.anchors.push_back(corner_anchor(join_x, join_y));
        }
      }
    };
    // The headless end of a line with one head: its two corners, with the point of a convex
    // head's back between them where that back passes the end.
    bool back_passes_end = false;
    const auto append_cap = [&](double x, double y, double toward_x, double toward_y, double first) {
      outline.anchors.push_back(corner_anchor(x + first * nx, y + first * ny));
      const double notch = head_length * (1.0 - concavity);
      if (concavity < 0.0 && notch > length) {
        const double share = (notch - length) / (notch - head_length * back);
        back_passes_end = true;
        outline.anchors.push_back(corner_anchor(x + first * nx * share, y + first * ny * share));
        outline.anchors.push_back(corner_anchor(x + toward_x * (notch - length), y + toward_y * (notch - length)));
        outline.anchors.push_back(corner_anchor(x - first * nx * share, y - first * ny * share));
      }
      outline.anchors.push_back(corner_anchor(x - first * nx, y - first * ny));
    };
    // Photoshop's quad order: start+n, start-n, end-n, end+n.
    if (start_head) {
      append_head(params.line_start_x, params.line_start_y, dir_x, dir_y, 1.0);
    } else {
      append_cap(params.line_start_x, params.line_start_y, -dir_x, -dir_y, 1.0);
    }
    if (end_head) {
      append_head(params.line_end_x, params.line_end_y, -dir_x, -dir_y, -1.0);
    } else {
      append_cap(params.line_end_x, params.line_end_y, dir_x, dir_y, -1.0);
    }
    if (heads_meet || back_passes_end) {
      clean_closed_outline(outline.anchors);
    }
    subpaths.push_back(std::move(outline));
    return subpaths;
  }

  // Heads no wider than the shaft: separate polygons. The shaft shortens so heads sit
  // tip-at-endpoint, and goes when the heads leave it no length.
  double start_x = params.line_start_x;
  double start_y = params.line_start_y;
  double end_x = params.line_end_x;
  double end_y = params.line_end_y;
  double shaft_length = length;
  if (start_head) {
    start_x += dir_x * head_length;
    start_y += dir_y * head_length;
    shaft_length -= head_length;
  }
  if (end_head) {
    end_x -= dir_x * head_length;
    end_y -= dir_y * head_length;
    shaft_length -= head_length;
  }

  if (!heads_meet && shaft_length > 0.0) {
    PathSubpath shaft;
    shaft.closed = true;
    shaft.op = PathCombineOp::Add;
    shaft.shape_group = params.index;
    shaft.anchors = {
        corner_anchor(start_x + nx, start_y + ny),
        corner_anchor(start_x - nx, start_y - ny),
        corner_anchor(end_x - nx, end_y - ny),
        corner_anchor(end_x + nx, end_y + ny),
    };
    subpaths.push_back(std::move(shaft));
  }

  const auto append_head = [&](double tip_x, double tip_y, double toward_x, double toward_y) {
    // toward = unit vector from tip back along the shaft.
    const double base_x = tip_x + toward_x * head_length;
    const double base_y = tip_y + toward_y * head_length;
    const double bx = -toward_y * head_half_width;
    const double by = toward_x * head_half_width;
    const double mid_x = base_x - toward_x * head_length * concavity;
    const double mid_y = base_y - toward_y * head_length * concavity;
    PathSubpath head;
    head.closed = true;
    head.op = PathCombineOp::Add;
    head.shape_group = params.index;
    head.anchors = {
        corner_anchor(tip_x, tip_y),
        corner_anchor(base_x + bx, base_y + by),
        corner_anchor(mid_x, mid_y),
        corner_anchor(base_x - bx, base_y - by),
    };
    subpaths.push_back(std::move(head));
  };
  if (start_head) {
    append_head(params.line_start_x, params.line_start_y, dir_x, dir_y);
  }
  if (end_head) {
    append_head(params.line_end_x, params.line_end_y, -dir_x, -dir_y);
  }
  return subpaths;
}

std::vector<PathSubpath> polygon_subpaths(const LiveShapeParams& params) {
  const double rx = (params.right - params.left) / 2.0;
  const double ry = (params.bottom - params.top) / 2.0;
  if (rx < 0.25 || ry < 0.25) {
    return {};
  }
  const double cx = params.left + rx;
  const double cy = params.top + ry;
  const int star_inset = std::clamp(params.polygon_star_inset, 0, 99);
  auto subpath = generate_polygon_subpath(0.0, 0.0, 1.0, params.polygon_angle, params.polygon_sides, star_inset);
  for (auto& anchor : subpath.anchors) {
    anchor.anchor_x = cx + anchor.anchor_x * rx;
    anchor.anchor_y = cy + anchor.anchor_y * ry;
    anchor.in_x = anchor.anchor_x;
    anchor.in_y = anchor.anchor_y;
    anchor.out_x = anchor.anchor_x;
    anchor.out_y = anchor.anchor_y;
  }
  // The corners round after the stretch: each is a circular arc in document space, as
  // Photoshop draws them (GitHub #797). A star with an Inner radius or curved sides takes
  // its own outline (GitHub #820); with those at 0 the path is the one it always was.
  if (live_polygon_star_shaping_active(params)) {
    shape_star_outline(subpath, params.polygon_corner_radius, params.polygon_inner_radius,
                       params.polygon_left_curve, params.polygon_right_curve);
  } else {
    round_polygon_corners(subpath, params.polygon_corner_radius, star_inset > 0);
  }
  subpath.closed = true;
  subpath.op = PathCombineOp::Add;
  subpath.shape_group = params.index;
  return {std::move(subpath)};
}

}  // namespace

std::vector<PathSubpath> generate_live_shape_subpaths(const LiveShapeParams& params) {
  switch (params.kind) {
    case LiveShapeKind::Polygon:
      return polygon_subpaths(params);
    case LiveShapeKind::Rectangle:
      return rectangle_subpaths(params);
    case LiveShapeKind::RoundedRectangle:
      return rounded_rectangle_subpaths(params);
    case LiveShapeKind::Ellipse:
      return ellipse_subpaths(params);
    case LiveShapeKind::Line:
      return line_subpaths(params);
    case LiveShapeKind::None:
    case LiveShapeKind::Custom:
      break;
  }
  return {};
}

void populate_live_shape_box_corners(LiveShapeParams& params) noexcept {
  params.box_corners = {params.left,  params.top,    params.right, params.top,
                        params.right, params.bottom, params.left,  params.bottom};
}

void scale_live_shape_params(LiveShapeParams& params, double sx, double sy, double tx, double ty) noexcept {
  const double uniform_scale = (sx + sy) / 2.0;
  params.left = params.left * sx + tx;
  params.right = params.right * sx + tx;
  params.top = params.top * sy + ty;
  params.bottom = params.bottom * sy + ty;
  for (std::size_t i = 0; i < params.box_corners.size(); i += 2) {
    params.box_corners[i] = params.box_corners[i] * sx + tx;
    params.box_corners[i + 1] = params.box_corners[i + 1] * sy + ty;
  }
  for (auto& radius : params.corner_radii) {
    radius *= uniform_scale;
  }
  params.polygon_corner_radius *= uniform_scale;
  params.polygon_inner_radius *= uniform_scale;
  params.line_start_x = params.line_start_x * sx + tx;
  params.line_end_x = params.line_end_x * sx + tx;
  params.line_start_y = params.line_start_y * sy + ty;
  params.line_end_y = params.line_end_y * sy + ty;
  params.line_weight *= uniform_scale;
  params.arrow_width *= uniform_scale;
  params.arrow_length *= uniform_scale;
  params.transform[4] = params.transform[4] * sx + tx;
  params.transform[5] = params.transform[5] * sy + ty;
}

void translate_live_shape_params(LiveShapeParams& params, double dx, double dy) noexcept {
  params.left += dx;
  params.right += dx;
  params.top += dy;
  params.bottom += dy;
  for (std::size_t i = 0; i < params.box_corners.size(); i += 2) {
    params.box_corners[i] += dx;
    params.box_corners[i + 1] += dy;
  }
  params.line_start_x += dx;
  params.line_end_x += dx;
  params.line_start_y += dy;
  params.line_end_y += dy;
  params.transform[4] += dx;
  params.transform[5] += dy;
}

RotationCosSin rotation_cos_sin(double degrees) noexcept {
  const double quarters = degrees / 90.0;
  const double nearest = std::round(quarters);
  if (std::abs(quarters - nearest) <= 1e-9) {
    // Exact at the quarter turns, so a shape turned by 90 degrees keeps whole coordinates.
    const auto quarter = static_cast<int>(std::fmod(nearest, 4.0));
    switch (((quarter % 4) + 4) % 4) {
      case 0:
        return {1.0, 0.0};
      case 1:
        return {0.0, 1.0};
      case 2:
        return {-1.0, 0.0};
      default:
        return {0.0, -1.0};
    }
  }
  const double radians = degrees * std::numbers::pi / 180.0;
  return {std::cos(radians), std::sin(radians)};
}

std::array<double, 6> rotation_matrix_about(double pivot_x, double pivot_y, double degrees) noexcept {
  const auto turn = rotation_cos_sin(degrees);
  return {turn.cos,
          turn.sin,
          -turn.sin,
          turn.cos,
          pivot_x - (turn.cos * pivot_x) + (turn.sin * pivot_y),
          pivot_y - (turn.sin * pivot_x) - (turn.cos * pivot_y)};
}

std::optional<LiveShapeParams> rotate_live_shape_params(const LiveShapeParams& params, double pivot_x,
                                                        double pivot_y, double degrees) {
  if (!params.raw_descriptor.empty()) {
    return std::nullopt;
  }
  const auto matrix = rotation_matrix_about(pivot_x, pivot_y, degrees);
  const auto turned = [&matrix](double x, double y) {
    return LiveShapePoint{(matrix[0] * x) + (matrix[2] * y) + matrix[4], (matrix[1] * x) + (matrix[3] * y) + matrix[5]};
  };
  const double quarters = degrees / 90.0;
  const bool quarter_turn = std::abs(quarters - std::round(quarters)) <= 1e-9;
  const int quarter = quarter_turn ? ((static_cast<int>(std::fmod(std::round(quarters), 4.0)) % 4) + 4) % 4 : 0;
  auto result = params;
  const auto anchor = turned(params.transform[4], params.transform[5]);
  result.transform[4] = anchor.x;
  result.transform[5] = anchor.y;
  // The box about its turned center; a quarter turn swaps its sides.
  const auto turn_box = [&](bool swap_sides) {
    const auto center = turned((params.left + params.right) / 2.0, (params.top + params.bottom) / 2.0);
    const double half_width = (swap_sides ? params.bottom - params.top : params.right - params.left) / 2.0;
    const double half_height = (swap_sides ? params.right - params.left : params.bottom - params.top) / 2.0;
    result.left = center.x - half_width;
    result.right = center.x + half_width;
    result.top = center.y - half_height;
    result.bottom = center.y + half_height;
    populate_live_shape_box_corners(result);
  };
  switch (params.kind) {
    case LiveShapeKind::Line: {
      const auto start = turned(params.line_start_x, params.line_start_y);
      const auto end = turned(params.line_end_x, params.line_end_y);
      result.line_start_x = start.x;
      result.line_start_y = start.y;
      result.line_end_x = end.x;
      result.line_end_y = end.y;
      // The box of a live line is the hull of what it generates.
      VectorPath generated;
      generated.subpaths = line_subpaths(result);
      const auto hull = generated.bounds();
      if (!hull.has_value()) {
        return std::nullopt;
      }
      result.left = hull->left;
      result.top = hull->top;
      result.right = hull->right;
      result.bottom = hull->bottom;
      populate_live_shape_box_corners(result);
      return result;
    }
    case LiveShapeKind::Polygon:
      if (!quarter_turn && !live_polygon_is_regular(params)) {
        return std::nullopt;
      }
      turn_box(quarter_turn && (quarter % 2) != 0);
      result.polygon_angle = params.polygon_angle + (degrees * std::numbers::pi / 180.0);
      return result;
    case LiveShapeKind::Rectangle:
    case LiveShapeKind::RoundedRectangle:
    case LiveShapeKind::Ellipse:
      if (!quarter_turn) {
        return std::nullopt;
      }
      turn_box((quarter % 2) != 0);
      // Clockwise: the top-left corner becomes the top-right one, and so on round.
      for (std::size_t corner = 0; corner < params.corner_radii.size(); ++corner) {
        result.corner_radii[(corner + static_cast<std::size_t>(quarter)) % 4U] = params.corner_radii[corner];
      }
      return result;
    case LiveShapeKind::None:
    case LiveShapeKind::Custom:
      break;
  }
  return std::nullopt;
}

std::optional<LiveShapeParams> resolve_live_shape_group(const VectorPath& path,
                                                        const std::vector<LiveShapeParams>& origination,
                                                        std::int32_t group) {
  const auto entry = std::find_if(origination.begin(), origination.end(), [group](const LiveShapeParams& params) {
    return params.index == group && params.raw_descriptor.empty();
  });
  if (entry == origination.end()) {
    return std::nullopt;
  }
  std::vector<const PathSubpath*> actual;
  for (const auto& subpath : path.subpaths) {
    if (subpath.shape_group == group) {
      actual.push_back(&subpath);
    }
  }
  const auto generated = generate_live_shape_subpaths(*entry);
  if (actual.empty() || generated.size() != actual.size()) {
    return std::nullopt;
  }
  if (generated.front().anchors.empty() || actual.front()->anchors.size() != generated.front().anchors.size()) {
    return std::nullopt;
  }
  const double dx = actual.front()->anchors.front().anchor_x - generated.front().anchors.front().anchor_x;
  const double dy = actual.front()->anchors.front().anchor_y - generated.front().anchors.front().anchor_y;
  constexpr double kTolerance = 0.01;
  const auto close = [dx, dy](double ax, double ay, double gx, double gy) {
    return std::abs(ax - gx - dx) <= kTolerance && std::abs(ay - gy - dy) <= kTolerance;
  };
  for (std::size_t s = 0; s < generated.size(); ++s) {
    const auto& want = generated[s].anchors;
    const auto& have = actual[s]->anchors;
    if (want.size() != have.size() || generated[s].closed != actual[s]->closed) {
      return std::nullopt;
    }
    for (std::size_t a = 0; a < want.size(); ++a) {
      if (!close(have[a].anchor_x, have[a].anchor_y, want[a].anchor_x, want[a].anchor_y) ||
          !close(have[a].in_x, have[a].in_y, want[a].in_x, want[a].in_y) ||
          !close(have[a].out_x, have[a].out_y, want[a].out_x, want[a].out_y)) {
        return std::nullopt;
      }
    }
  }
  auto result = *entry;
  translate_live_shape_params(result, dx, dy);
  return result;
}

void keep_or_drop_live_shapes_after_path_edit(VectorShapeContent& content,
                                              const std::vector<int>& touched_groups) {
  std::vector<int> invalidated = touched_groups;
  for (auto& params : content.origination) {
    if (params.kind == LiveShapeKind::None || !params.raw_descriptor.empty()) {
      continue;
    }
    auto moved = resolve_live_shape_group(content.path, {params}, params.index);
    if (!moved.has_value()) {
      continue;
    }
    std::erase(invalidated, params.index);
    // An untouched group that did not move keeps its parameters bit for bit.
    if (std::abs(moved->left - params.left) > 1e-9 || std::abs(moved->top - params.top) > 1e-9 ||
        std::abs(moved->line_start_x - params.line_start_x) > 1e-9 ||
        std::abs(moved->line_start_y - params.line_start_y) > 1e-9) {
      params = std::move(*moved);
    }
  }
  drop_live_shape_origination(content, invalidated);
}

bool replace_live_shape_group(VectorPath& path, const LiveShapeParams& params) {
  auto generated = generate_live_shape_subpaths(params);
  const auto first = std::find_if(path.subpaths.begin(), path.subpaths.end(), [&params](const PathSubpath& subpath) {
    return subpath.shape_group == params.index;
  });
  if (generated.empty() || first == path.subpaths.end()) {
    return false;
  }
  const auto op = first->op;
  const auto position = static_cast<std::size_t>(first - path.subpaths.begin());
  std::erase_if(path.subpaths, [&params](const PathSubpath& subpath) { return subpath.shape_group == params.index; });
  for (auto& subpath : generated) {
    subpath.op = op;
    subpath.shape_group = params.index;
  }
  path.subpaths.insert(path.subpaths.begin() + static_cast<std::ptrdiff_t>(position),
                       std::make_move_iterator(generated.begin()), std::make_move_iterator(generated.end()));
  return true;
}

bool live_polygon_is_regular(const LiveShapeParams& params) noexcept {
  if (params.kind != LiveShapeKind::Polygon) {
    return false;
  }
  const double width = params.right - params.left;
  const double height = params.bottom - params.top;
  // A hundredth of a pixel: a proportional W / H edit keeps the box square to rounding.
  return width >= 1.0 && height >= 1.0 && std::abs(width - height) <= 0.01;
}

LiveShapePoint live_polygon_center(const LiveShapeParams& params) noexcept {
  return {(params.left + params.right) / 2.0, (params.top + params.bottom) / 2.0};
}

LiveShapePoint live_polygon_first_vertex(const LiveShapeParams& params) noexcept {
  const auto center = live_polygon_center(params);
  return {center.x + (params.right - params.left) / 2.0 * std::cos(params.polygon_angle),
          center.y + (params.bottom - params.top) / 2.0 * std::sin(params.polygon_angle)};
}

double snap_polygon_angle(double radians) noexcept {
  const double degrees = radians * 180.0 / std::numbers::pi;
  return std::round(degrees / kPolygonAngleSnapDegrees) * kPolygonAngleSnapDegrees * std::numbers::pi / 180.0;
}

double snap_polygon_drag_angle(double radians, int sides) noexcept {
  const double stepped = snap_polygon_angle(radians);
  const int count = std::clamp(sides, 3, 100);
  // The bottom side is flat when a side's middle points straight down (y grows downward):
  // first vertex + half a side step = 90 degrees, or any whole side step from there.
  const double side_step = 2.0 * std::numbers::pi / count;
  const double flat_base = (std::numbers::pi / 2.0) - (side_step / 2.0);
  const double flat = flat_base + (std::round((radians - flat_base) / side_step) * side_step);
  return std::abs(flat - radians) < std::abs(stepped - radians) ? flat : stepped;
}

bool set_live_polygon_first_vertex(LiveShapeParams& params, double x, double y, bool snap_angle) noexcept {
  const auto center = live_polygon_center(params);
  const double dx = x - center.x;
  const double dy = y - center.y;
  const double radius = std::hypot(dx, dy);
  if (!(radius >= 1.0)) {
    return false;
  }
  // CanvasWidget::commit_polygon_drag's parameters for a drag from the center to (x, y).
  params.left = center.x - radius;
  params.top = center.y - radius;
  params.right = center.x + radius;
  params.bottom = center.y + radius;
  const double angle = std::atan2(dy, dx);
  params.polygon_angle = snap_angle ? snap_polygon_drag_angle(angle, params.polygon_sides) : angle;
  populate_live_shape_box_corners(params);
  return true;
}

bool set_live_line_point(LiveShapeParams& params, bool end, double x, double y) {
  auto moved = params;
  (end ? moved.line_end_x : moved.line_start_x) = x;
  (end ? moved.line_end_y : moved.line_start_y) = y;
  if (!(std::hypot(moved.line_end_x - moved.line_start_x, moved.line_end_y - moved.line_start_y) >= 1.0)) {
    return false;
  }
  // The box of a live line is the hull of what it generates (the ends sit on the
  // centerline, half a weight inside it), as when the line is drawn.
  VectorPath generated;
  generated.subpaths = line_subpaths(moved);
  const auto hull = generated.bounds();
  if (!hull.has_value()) {
    return false;
  }
  moved.left = hull->left;
  moved.top = hull->top;
  moved.right = hull->right;
  moved.bottom = hull->bottom;
  params = std::move(moved);
  return true;
}

namespace {

// One vertex of a corner-only polygon: unit vectors toward the previous and the next
// vertex, and cot(interior angle / 2), which is also tan(turn / 2). Only +, *, / and sqrt.
struct PolygonCorner {
  double to_previous_x{0.0};
  double to_previous_y{0.0};
  double to_next_x{0.0};
  double to_next_y{0.0};
  double cot_half{0.0};
  bool valid{false};
};

std::vector<PolygonCorner> polygon_corners(const std::vector<PathAnchor>& vertices) {
  const auto count = vertices.size();
  std::vector<PolygonCorner> corners(count);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& here = vertices[i];
    const auto& previous = vertices[(i + count - 1) % count];
    const auto& next = vertices[(i + 1) % count];
    const double px = previous.anchor_x - here.anchor_x;
    const double py = previous.anchor_y - here.anchor_y;
    const double nx = next.anchor_x - here.anchor_x;
    const double ny = next.anchor_y - here.anchor_y;
    const double previous_length = std::sqrt((px * px) + (py * py));
    const double next_length = std::sqrt((nx * nx) + (ny * ny));
    if (!(previous_length > 1e-9) || !(next_length > 1e-9)) {
      continue;
    }
    auto& corner = corners[i];
    corner.to_previous_x = px / previous_length;
    corner.to_previous_y = py / previous_length;
    corner.to_next_x = nx / next_length;
    corner.to_next_y = ny / next_length;
    const double cosine = std::clamp(
        (corner.to_previous_x * corner.to_next_x) + (corner.to_previous_y * corner.to_next_y), -1.0, 1.0);
    if (1.0 - cosine < 1e-12) {
      continue;  // a spike with no interior angle
    }
    corner.cot_half = std::sqrt((1.0 + cosine) / (1.0 - cosine));
    corner.valid = true;
  }
  return corners;
}

bool corner_only(const PathSubpath& subpath) {
  constexpr double kHandleTolerance = 1e-6;
  return std::all_of(subpath.anchors.begin(), subpath.anchors.end(), [](const PathAnchor& anchor) {
    return std::abs(anchor.in_x - anchor.anchor_x) <= kHandleTolerance &&
           std::abs(anchor.in_y - anchor.anchor_y) <= kHandleTolerance &&
           std::abs(anchor.out_x - anchor.anchor_x) <= kHandleTolerance &&
           std::abs(anchor.out_y - anchor.anchor_y) <= kHandleTolerance;
  });
}

double max_corner_radius(const std::vector<PathAnchor>& vertices, const std::vector<PolygonCorner>& corners,
                         bool star) {
  const auto count = vertices.size();
  double best = std::numeric_limits<double>::infinity();
  for (std::size_t i = 0; i < count; ++i) {
    const auto j = (i + 1) % count;
    if (!corners[i].valid || !corners[j].valid) {
      return 0.0;
    }
    const double dx = vertices[j].anchor_x - vertices[i].anchor_x;
    const double dy = vertices[j].anchor_y - vertices[i].anchor_y;
    const double length = std::sqrt((dx * dx) + (dy * dy));
    // A star rounds only its outer (even) corners, and each takes at most half a side.
    const double cot_sum = (!star || i % 2 == 0 ? corners[i].cot_half : 0.0) +
                           (!star || j % 2 == 0 ? corners[j].cot_half : 0.0);
    if (cot_sum > 0.0) {
      best = std::min(best, (star ? length / 2.0 : length) / cot_sum);
    }
  }
  return std::isfinite(best) ? best : 0.0;
}

// A star whose sides may bow (GitHub #820). Side i runs from vertex i to vertex i + 1;
// even vertices are the points, odd ones the indents, in the generator's order (clockwise
// on screen), so the side leaving a point is the one on its right when the point is up.
// A bowed side is the quadratic curve between its two vertices whose control point, the
// apex, sits over the side's middle, off the side by the bow (outward above 0); a straight
// side's apex is its middle. Each vertex then has two straight legs, toward the apex of
// the side coming in and of the side going out, which are the curves' tangents there. A
// corner rounds between its legs exactly as round_polygon_corners rounds between two
// sides, and may use at most the whole of both legs: a point's arc and an indent's arc
// never share a leg, so they cannot overlap. Only +, *, / and sqrt.
struct StarSide {
  double apex_x{0.0};
  double apex_y{0.0};
  // The bow the side has, as a share of half its length (0 = straight), after its limits.
  double bow_ratio{0.0};
  bool curved{false};
};

struct StarVertex {
  double to_previous_x{0.0};
  double to_previous_y{0.0};
  double to_next_x{0.0};
  double to_next_y{0.0};
  double previous_leg{0.0};
  double next_leg{0.0};
  double shorter_leg{0.0};
  double cot_half{0.0};
  bool roundable{false};
};

struct StarFrame {
  std::vector<StarSide> sides;
  std::vector<StarVertex> vertices;
  bool valid{false};
};

// How far a bow may go toward the place where two sides would touch: outward bows close
// the gap at an indent, inward ones the point itself. Each side takes at most this share
// of half that angle's tangent, so neighbouring sides never cross.
constexpr double kStarBowShare = 0.9;

// How far a bow may go along the side's perpendicular before its apex leaves the side's own
// sector about `center`, the region between the rays from the centre through the side's two
// vertices (GitHub #824); infinity when it never does. A side's curve stays inside the
// triangle of its vertices and its apex, so sides whose apexes stay in their own sectors
// cannot meet, however the box is stretched. (normal_x, normal_y) is the unit direction of
// the bow. Only +, * and /.
double star_sector_reach(const PathAnchor& from, const PathAnchor& to, double center_x, double center_y,
                         double normal_x, double normal_y) {
  const double middle_x = ((from.anchor_x + to.anchor_x) / 2.0) - center_x;
  const double middle_y = ((from.anchor_y + to.anchor_y) / 2.0) - center_y;
  double reach = std::numeric_limits<double>::infinity();
  for (const auto* end : {&from, &to}) {
    const double ray_x = end->anchor_x - center_x;
    const double ray_y = end->anchor_y - center_y;
    const double denominator = (normal_x * ray_y) - (normal_y * ray_x);
    if (std::abs(denominator) < 1e-12) {
      continue;  // the bow runs along this ray's direction
    }
    const double distance = -((middle_x * ray_y) - (middle_y * ray_x)) / denominator;
    if (!(distance > 0.0)) {
      continue;
    }
    // On the ray itself, not on its extension behind the centre.
    const double hit_x = middle_x + (distance * normal_x);
    const double hit_y = middle_y + (distance * normal_y);
    if ((hit_x * ray_x) + (hit_y * ray_y) > 0.0) {
      reach = std::min(reach, distance);
    }
  }
  return reach;
}

// The share of a leg the indent's arc leaves to a curved side when an edit sets the Inner
// radius (GitHub #824). `bow_ratio` is the side's bow over half its length. The arc ends on
// the leg and the rest of the side is a quadratic curve around the apex; the closer the arc
// comes to the apex, the tighter that curve turns, down to a corner at the apex itself. A
// straight side has no such curve, so the arc may take the whole leg (0). Otherwise this
// keeps the curve from bending tighter than an eighth of the leg's length, the bend a
// quarter of the leg left at a 100% curve: a quarter of sqrt(sin t) up to a right angle
// between the side's two legs and of 1 / sin t past it, where sin t = 2 b / (1 + b * b).
constexpr double kStarCurvedLegKeepShare = 0.25;

double star_curved_leg_keep_share(double bow_ratio) {
  const double ratio = std::abs(bow_ratio);
  if (!(ratio > 0.0)) {
    return 0.0;
  }
  const double sine = (2.0 * ratio) / (1.0 + (ratio * ratio));
  return kStarCurvedLegKeepShare * (ratio <= 1.0 ? std::sqrt(sine) : 1.0 / sine);
}

StarFrame star_frame(const std::vector<PathAnchor>& vertices, int left_curve, int right_curve) {
  StarFrame frame;
  const auto count = vertices.size();
  if (count < 6 || count % 2 != 0) {
    return frame;
  }
  const auto sharp = polygon_corners(vertices);
  if (!std::all_of(sharp.begin(), sharp.end(), [](const PolygonCorner& corner) { return corner.valid; })) {
    return frame;
  }
  frame.sides.resize(count);
  frame.vertices.resize(count);
  // The star's centre: its vertices are a regular star's, stretched, so their mean is it.
  double center_x = 0.0;
  double center_y = 0.0;
  for (const auto& vertex : vertices) {
    center_x += vertex.anchor_x;
    center_y += vertex.anchor_y;
  }
  center_x /= static_cast<double>(count);
  center_y /= static_cast<double>(count);
  for (std::size_t i = 0; i < count; ++i) {
    const auto j = (i + 1) % count;
    const double dx = vertices[j].anchor_x - vertices[i].anchor_x;
    const double dy = vertices[j].anchor_y - vertices[i].anchor_y;
    const double length = std::sqrt((dx * dx) + (dy * dy));
    if (!(length > 1e-9)) {
      return frame;
    }
    const bool leaves_point = i % 2 == 0;
    const int percent = std::clamp(leaves_point ? right_curve : left_curve, kPolygonCurveMin, kPolygonCurveMax);
    double bow = (percent / 100.0) * (length / 2.0);
    // Outward the limit is the indent's angle, inward the point's.
    const auto& limiting = (bow > 0.0) == leaves_point ? sharp[j] : sharp[i];
    if (limiting.cot_half > 1e-12) {
      const double limit = kStarBowShare * (length / 2.0) / limiting.cot_half;
      bow = std::clamp(bow, -limit, limit);
    }
    // In a square box those angles are also where the side's own sector ends. In a stretched
    // one they are not, and a long side's bow could reach across the star (GitHub #824), so
    // the apex also stops at the same share of the way to its sector's edge. The margin
    // leaves a square star's bow exactly what the angle made it.
    if (bow != 0.0) {
      const double sign = bow > 0.0 ? 1.0 : -1.0;
      const double sector_limit =
          kStarBowShare * star_sector_reach(vertices[i], vertices[j], center_x, center_y, sign * (dy / length),
                                            -sign * (dx / length));
      if (sector_limit < std::abs(bow) * (1.0 - 1e-9)) {
        bow = sign * sector_limit;
      }
    }
    auto& side = frame.sides[i];
    side.curved = percent != 0;
    side.bow_ratio = bow / (length / 2.0);
    // The outline runs clockwise on screen (y down), so (dy, -dx) points out of the shape.
    side.apex_x = ((vertices[i].anchor_x + vertices[j].anchor_x) / 2.0) + ((dy / length) * bow);
    side.apex_y = ((vertices[i].anchor_y + vertices[j].anchor_y) / 2.0) - ((dx / length) * bow);
  }
  for (std::size_t i = 0; i < count; ++i) {
    const auto& coming_in = frame.sides[(i + count - 1) % count];
    const auto& going_out = frame.sides[i];
    const double px = coming_in.apex_x - vertices[i].anchor_x;
    const double py = coming_in.apex_y - vertices[i].anchor_y;
    const double nx = going_out.apex_x - vertices[i].anchor_x;
    const double ny = going_out.apex_y - vertices[i].anchor_y;
    const double previous_leg = std::sqrt((px * px) + (py * py));
    const double next_leg = std::sqrt((nx * nx) + (ny * ny));
    if (!(previous_leg > 1e-9) || !(next_leg > 1e-9)) {
      return frame;
    }
    auto& vertex = frame.vertices[i];
    vertex.to_previous_x = px / previous_leg;
    vertex.to_previous_y = py / previous_leg;
    vertex.to_next_x = nx / next_leg;
    vertex.to_next_y = ny / next_leg;
    vertex.previous_leg = previous_leg;
    vertex.next_leg = next_leg;
    vertex.shorter_leg = std::min(previous_leg, next_leg);
    const double cosine = std::clamp(
        (vertex.to_previous_x * vertex.to_next_x) + (vertex.to_previous_y * vertex.to_next_y), -1.0, 1.0);
    if (1.0 - cosine < 1e-12) {
      continue;  // the two sides leave together: nothing to round
    }
    vertex.cot_half = std::sqrt((1.0 + cosine) / (1.0 - cosine));
    vertex.roundable = vertex.cot_half > 1e-9;  // a flat vertex is already smooth
  }
  frame.valid = true;
  return frame;
}

// The largest radius every point (`points`) or every indent of the frame can take.
double star_max_radius(const StarFrame& frame, bool points) {
  double best = std::numeric_limits<double>::infinity();
  for (std::size_t i = points ? 0 : 1; i < frame.vertices.size(); i += 2) {
    const auto& vertex = frame.vertices[i];
    if (vertex.roundable) {
      best = std::min(best, vertex.shorter_leg / vertex.cot_half);
    }
  }
  return std::isfinite(best) ? best : 0.0;
}

// The largest Inner radius an edit stores (GitHub #824): every indent's arc takes a straight
// side's whole leg, up to the side's middle, and leaves a curved side
// star_curved_leg_keep_share of its leg.
double star_edit_inner_radius(const StarFrame& frame) {
  const auto count = frame.vertices.size();
  double best = std::numeric_limits<double>::infinity();
  for (std::size_t i = 1; i < count; i += 2) {
    const auto& vertex = frame.vertices[i];
    if (!vertex.roundable) {
      continue;
    }
    const auto& coming_in = frame.sides[(i + count - 1) % count];
    const auto& going_out = frame.sides[i];
    const double reach = std::min(vertex.previous_leg * (1.0 - star_curved_leg_keep_share(coming_in.bow_ratio)),
                                  vertex.next_leg * (1.0 - star_curved_leg_keep_share(going_out.bow_ratio)));
    best = std::min(best, reach / vertex.cot_half);
  }
  return std::isfinite(best) ? best : 0.0;
}

// A live star's sharp, stretched outline (no radius, straight sides), or nothing.
std::optional<PathSubpath> live_star_skeleton(const LiveShapeParams& params) {
  if (params.kind != LiveShapeKind::Polygon || std::clamp(params.polygon_star_inset, 0, 99) <= 0) {
    return std::nullopt;
  }
  auto sharp = params;
  sharp.polygon_corner_radius = 0.0;
  sharp.polygon_inner_radius = 0.0;
  sharp.polygon_left_curve = 0;
  sharp.polygon_right_curve = 0;
  auto generated = generate_live_shape_subpaths(sharp);
  if (generated.size() != 1) {
    return std::nullopt;
  }
  return std::move(generated.front());
}

}  // namespace

bool live_polygon_star_shaping_active(const LiveShapeParams& params) noexcept {
  return params.kind == LiveShapeKind::Polygon && std::clamp(params.polygon_star_inset, 0, 99) > 0 &&
         (params.polygon_inner_radius > 0.0 || params.polygon_left_curve != 0 || params.polygon_right_curve != 0);
}

void shape_star_outline(PathSubpath& subpath, double corner_radius, double inner_radius, int left_curve,
                        int right_curve) {
  if (!corner_only(subpath)) {
    return;
  }
  const auto vertices = subpath.anchors;
  const auto frame = star_frame(vertices, left_curve, right_curve);
  if (!frame.valid) {
    round_polygon_corners(subpath, corner_radius, true);
    return;
  }
  const auto count = vertices.size();
  const double point_radius = std::min(std::max(corner_radius, 0.0), star_max_radius(frame, true));
  const double indent_radius = std::min(std::max(inner_radius, 0.0), star_max_radius(frame, false));
  // A curved side's cubic handle: two thirds of the way from the knot to the side's apex.
  const auto toward_apex = [](double from_x, double from_y, const StarSide& side, double& handle_x,
                              double& handle_y) {
    if (side.curved) {
      handle_x = from_x + ((2.0 / 3.0) * (side.apex_x - from_x));
      handle_y = from_y + ((2.0 / 3.0) * (side.apex_y - from_y));
    }
  };
  std::vector<PathAnchor> shaped;
  shaped.reserve(count * 2);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& here = vertices[i];
    const auto& vertex = frame.vertices[i];
    const auto& coming_in = frame.sides[(i + count - 1) % count];
    const auto& going_out = frame.sides[i];
    const double radius = i % 2 == 0 ? point_radius : indent_radius;
    if (!vertex.roundable || !(radius > 1e-9)) {
      auto knot = corner_anchor(here.anchor_x, here.anchor_y);
      toward_apex(knot.anchor_x, knot.anchor_y, coming_in, knot.in_x, knot.in_y);
      toward_apex(knot.anchor_x, knot.anchor_y, going_out, knot.out_x, knot.out_y);
      shaped.push_back(knot);
      continue;
    }
    // The arc of round_polygon_corners, between the vertex's two legs.
    const double tangent = radius * vertex.cot_half;
    const double handle =
        (4.0 / 3.0) * radius * vertex.cot_half / (1.0 + std::sqrt(1.0 + (vertex.cot_half * vertex.cot_half)));
    auto arc_start = smooth_anchor(here.anchor_x + (vertex.to_previous_x * tangent),
                                   here.anchor_y + (vertex.to_previous_y * tangent));
    arc_start.out_x = arc_start.anchor_x - (vertex.to_previous_x * handle);
    arc_start.out_y = arc_start.anchor_y - (vertex.to_previous_y * handle);
    toward_apex(arc_start.anchor_x, arc_start.anchor_y, coming_in, arc_start.in_x, arc_start.in_y);
    auto arc_end = smooth_anchor(here.anchor_x + (vertex.to_next_x * tangent),
                                 here.anchor_y + (vertex.to_next_y * tangent));
    arc_end.in_x = arc_end.anchor_x - (vertex.to_next_x * handle);
    arc_end.in_y = arc_end.anchor_y - (vertex.to_next_y * handle);
    toward_apex(arc_end.anchor_x, arc_end.anchor_y, going_out, arc_end.out_x, arc_end.out_y);
    shaped.push_back(arc_start);
    shaped.push_back(arc_end);
  }
  subpath.anchors = std::move(shaped);
}

double polygon_max_corner_radius(const PathSubpath& subpath, bool star) {
  const auto count = subpath.anchors.size();
  if (count < 3 || (star && count % 2 != 0) || !corner_only(subpath)) {
    return 0.0;
  }
  return max_corner_radius(subpath.anchors, polygon_corners(subpath.anchors), star);
}

double live_polygon_max_corner_radius(const LiveShapeParams& params) {
  if (params.kind != LiveShapeKind::Polygon) {
    return 0.0;
  }
  const bool star = std::clamp(params.polygon_star_inset, 0, 99) > 0;
  if (star && (params.polygon_left_curve != 0 || params.polygon_right_curve != 0)) {
    // Curved sides (GitHub #820): a point's arc sits between the tangents of its two sides.
    const auto skeleton = live_star_skeleton(params);
    if (!skeleton.has_value()) {
      return 0.0;
    }
    const auto frame = star_frame(skeleton->anchors, params.polygon_left_curve, params.polygon_right_curve);
    return frame.valid ? star_max_radius(frame, true) : polygon_max_corner_radius(*skeleton, true);
  }
  auto sharp = params;
  sharp.polygon_corner_radius = 0.0;
  sharp.polygon_inner_radius = 0.0;
  const auto generated = generate_live_shape_subpaths(sharp);
  if (generated.size() != 1) {
    return 0.0;
  }
  return polygon_max_corner_radius(generated.front(), star);
}

double live_polygon_max_inner_radius(const LiveShapeParams& params) {
  const auto skeleton = live_star_skeleton(params);
  if (!skeleton.has_value()) {
    return 0.0;
  }
  const auto frame = star_frame(skeleton->anchors, params.polygon_left_curve, params.polygon_right_curve);
  return frame.valid ? star_max_radius(frame, false) : 0.0;
}

double live_polygon_edit_inner_radius_limit(const LiveShapeParams& params) {
  const auto skeleton = live_star_skeleton(params);
  if (!skeleton.has_value()) {
    return 0.0;
  }
  const auto frame = star_frame(skeleton->anchors, params.polygon_left_curve, params.polygon_right_curve);
  return frame.valid ? star_edit_inner_radius(frame) : 0.0;
}

double live_polygon_used_corner_radius(const LiveShapeParams& params) {
  if (params.kind != LiveShapeKind::Polygon) {
    return 0.0;
  }
  return std::clamp(params.polygon_corner_radius, 0.0, live_polygon_max_corner_radius(params));
}

double live_polygon_used_inner_radius(const LiveShapeParams& params) {
  if (params.kind != LiveShapeKind::Polygon) {
    return 0.0;
  }
  // A plain polygon has no indents: the value it keeps waits for a star, as typed.
  if (std::clamp(params.polygon_star_inset, 0, 99) <= 0) {
    return std::max(params.polygon_inner_radius, 0.0);
  }
  return std::clamp(params.polygon_inner_radius, 0.0, live_polygon_max_inner_radius(params));
}

void set_live_polygon_inner_radius(LiveShapeParams& params, double radius) {
  if (params.kind != LiveShapeKind::Polygon || !std::isfinite(radius)) {
    return;
  }
  // A plain polygon has no indents to measure: the value waits, as typed, for a star.
  const bool star = std::clamp(params.polygon_star_inset, 0, 99) > 0;
  params.polygon_inner_radius =
      star ? std::clamp(radius, 0.0, live_polygon_edit_inner_radius_limit(params)) : std::clamp(radius, 0.0, 30000.0);
}

double polygon_edit_corner_radius_limit(const PathSubpath& subpath, bool star) {
  return polygon_max_corner_radius(subpath, star) * kPolygonEditCornerRadiusShare;
}

double live_polygon_edit_corner_radius_limit(const LiveShapeParams& params) {
  return live_polygon_max_corner_radius(params) * kPolygonEditCornerRadiusShare;
}

void round_polygon_corners(PathSubpath& subpath, double corner_radius, bool star) {
  const auto count = subpath.anchors.size();
  if (!(corner_radius > 0.0) || count < 3 || (star && count % 2 != 0) || !corner_only(subpath)) {
    return;
  }
  const auto& vertices = subpath.anchors;
  const auto corners = polygon_corners(vertices);
  const double radius = std::min(corner_radius, max_corner_radius(vertices, corners, star));
  if (!(radius > 1e-9)) {
    return;
  }
  std::vector<PathAnchor> rounded;
  rounded.reserve(star ? count + (count / 2) : count * 2);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& vertex = vertices[i];
    if (star && i % 2 != 0) {
      rounded.push_back(corner_anchor(vertex.anchor_x, vertex.anchor_y));
      continue;
    }
    const auto& corner = corners[i];
    // Tangent length r cot(interior / 2); a circular arc's cubic handle (4/3) tan(turn / 4) r,
    // with tan(turn / 4) = tan(turn / 2) / (1 + sqrt(1 + tan^2(turn / 2))).
    const double tangent = radius * corner.cot_half;
    const double handle =
        (4.0 / 3.0) * radius * corner.cot_half / (1.0 + std::sqrt(1.0 + (corner.cot_half * corner.cot_half)));
    auto arc_start = smooth_anchor(vertex.anchor_x + (corner.to_previous_x * tangent),
                                   vertex.anchor_y + (corner.to_previous_y * tangent));
    arc_start.out_x = arc_start.anchor_x - (corner.to_previous_x * handle);
    arc_start.out_y = arc_start.anchor_y - (corner.to_previous_y * handle);
    auto arc_end = smooth_anchor(vertex.anchor_x + (corner.to_next_x * tangent),
                                 vertex.anchor_y + (corner.to_next_y * tangent));
    arc_end.in_x = arc_end.anchor_x - (corner.to_next_x * handle);
    arc_end.in_y = arc_end.anchor_y - (corner.to_next_y * handle);
    rounded.push_back(arc_start);
    rounded.push_back(arc_end);
  }
  subpath.anchors = std::move(rounded);
}

PathSubpath generate_polygon_subpath(double cx, double cy, double radius, double angle_radians,
                                      int requested_sides, int star_inset, double corner_radius) {
  PathSubpath subpath;
  if (radius < 0.5) {
    return subpath;
  }
  const int sides = std::clamp(requested_sides, 3, 100);
  const bool star = star_inset > 0;
  const double inner_radius = radius * (100 - star_inset) / 100.0;
  const int point_count = star ? sides * 2 : sides;
  for (int i = 0; i < point_count; ++i) {
    const double point_radius = star && (i % 2) != 0 ? inner_radius : radius;
    const double angle =
        angle_radians + i * 2.0 * std::numbers::pi / point_count;
    PathAnchor anchor;
    anchor.anchor_x = cx + point_radius * std::cos(angle);
    anchor.anchor_y = cy + point_radius * std::sin(angle);
    anchor.in_x = anchor.anchor_x;
    anchor.in_y = anchor.anchor_y;
    anchor.out_x = anchor.anchor_x;
    anchor.out_y = anchor.anchor_y;
    subpath.anchors.push_back(anchor);
  }
  round_polygon_corners(subpath, corner_radius, star);
  return subpath;
}

namespace {

std::optional<LiveShapeParams> recognize_sharp_polygon(const PathSubpath& subpath) {
  const auto& anchors = subpath.anchors;
  const auto count = anchors.size();
  if (!subpath.closed || count < 3 || count > 200) {
    return std::nullopt;
  }
  constexpr double kHandleTolerance = 1e-6;
  double sum_x = 0.0;
  double sum_y = 0.0;
  for (const auto& anchor : anchors) {
    if (std::abs(anchor.in_x - anchor.anchor_x) > kHandleTolerance ||
        std::abs(anchor.in_y - anchor.anchor_y) > kHandleTolerance ||
        std::abs(anchor.out_x - anchor.anchor_x) > kHandleTolerance ||
        std::abs(anchor.out_y - anchor.anchor_y) > kHandleTolerance) {
      return std::nullopt;  // a curve: never a polygon
    }
    sum_x += anchor.anchor_x;
    sum_y += anchor.anchor_y;
  }
  // The vertices of a regular polygon (and of a star's inner ring) average to its center.
  const double cx = sum_x / static_cast<double>(count);
  const double cy = sum_y / static_cast<double>(count);
  const auto fit = [&](int sides, bool star) -> std::optional<LiveShapeParams> {
    // Outer vertex k sits at (cx + rx cos(a + k t), cy + ry sin(a + k t)), t = 2 pi / sides;
    // its Fourier sums against cos(k t) and sin(k t) give rx, ry and a directly.
    const int step = star ? 2 : 1;
    const double turn = 2.0 * std::numbers::pi / sides;
    double ucos = 0.0, usin = 0.0, vcos = 0.0, vsin = 0.0;
    for (int k = 0; k < sides; ++k) {
      const auto& vertex = anchors[static_cast<std::size_t>(k * step)];
      const double u = vertex.anchor_x - cx;
      const double v = vertex.anchor_y - cy;
      ucos += u * std::cos(k * turn);
      usin += u * std::sin(k * turn);
      vcos += v * std::cos(k * turn);
      vsin += v * std::sin(k * turn);
    }
    const double rx = 2.0 / sides * std::hypot(ucos, usin);
    const double ry = 2.0 / sides * std::hypot(vcos, vsin);
    if (rx < 0.25 || ry < 0.25) {
      return std::nullopt;
    }
    LiveShapeParams params;
    params.kind = LiveShapeKind::Polygon;
    params.left = cx - rx;
    params.top = cy - ry;
    params.right = cx + rx;
    params.bottom = cy + ry;
    params.polygon_sides = sides;
    params.polygon_angle = std::atan2(-usin, ucos);
    params.index = subpath.shape_group;
    if (star) {
      const auto& inner = anchors[1];
      const double ratio = std::hypot((inner.anchor_x - cx) / rx, (inner.anchor_y - cy) / ry);
      params.polygon_star_inset = static_cast<std::int32_t>(std::lround(100.0 * (1.0 - ratio)));
      if (params.polygon_star_inset < 1 || params.polygon_star_inset > 99) {
        return std::nullopt;
      }
    }
    populate_live_shape_box_corners(params);
    // Accept only what the generator reproduces: PSD path records hold 1/2^24 of the
    // canvas, so a real polygon comes back within a small fraction of a pixel.
    const auto generated = generate_live_shape_subpaths(params);
    if (generated.size() != 1 || generated.front().anchors.size() != count) {
      return std::nullopt;
    }
    const double tolerance = 0.02 + 1e-5 * std::max(rx, ry);
    for (std::size_t i = 0; i < count; ++i) {
      const auto& made = generated.front().anchors[i];
      if (std::abs(made.anchor_x - anchors[i].anchor_x) > tolerance ||
          std::abs(made.anchor_y - anchors[i].anchor_y) > tolerance) {
        return std::nullopt;
      }
    }
    return params;
  };
  if (count <= 100) {
    if (count == 4) {
      // An axis-aligned rectangle fits a 4-sided polygon too; leave it a plain path.
      bool axis_aligned = true;
      for (std::size_t i = 0; i < 4; ++i) {
        const auto& from = anchors[i];
        const auto& to = anchors[(i + 1) % 4];
        if (std::abs(from.anchor_x - to.anchor_x) > 1e-3 && std::abs(from.anchor_y - to.anchor_y) > 1e-3) {
          axis_aligned = false;
        }
      }
      if (axis_aligned) {
        return std::nullopt;
      }
    }
    if (auto plain = fit(static_cast<int>(count), false)) {
      return plain;
    }
  }
  if (count % 2 == 0 && count >= 6) {
    return fit(static_cast<int>(count / 2), true);
  }
  return std::nullopt;
}

// Where the lines through two points along two directions cross; nullopt when parallel.
std::optional<LiveShapePoint> line_crossing(double ax, double ay, double adx, double ady, double bx, double by,
                                            double bdx, double bdy) {
  const double denominator = (adx * bdy) - (ady * bdx);
  if (std::abs(denominator) < 1e-12) {
    return std::nullopt;
  }
  const double t = (((bx - ax) * bdy) - ((by - ay) * bdx)) / denominator;
  return LiveShapePoint{ax + (adx * t), ay + (ady * t)};
}

// A polygon whose outer corners round_polygon_corners rounded (GitHub #798): each arc's
// start and end handles point along the two sides at their sharp vertex, which gives the
// sharp outline back; its fit is then checked against the whole rounded path.
std::optional<LiveShapeParams> recognize_rounded_polygon(const PathSubpath& subpath, bool star) {
  const auto& anchors = subpath.anchors;
  const auto count = anchors.size();
  const std::size_t per_corner = star ? 3 : 2;
  if (!subpath.closed || count % per_corner != 0 || count / per_corner < 3 || count / per_corner > 100) {
    return std::nullopt;
  }
  PathSubpath sharp;
  sharp.closed = true;
  sharp.op = subpath.op;
  sharp.shape_group = subpath.shape_group;
  for (std::size_t i = 0; i < count; i += per_corner) {
    const auto& arc_start = anchors[i];
    const auto& arc_end = anchors[i + 1];
    const auto vertex = line_crossing(arc_start.anchor_x, arc_start.anchor_y, arc_start.out_x - arc_start.anchor_x,
                                      arc_start.out_y - arc_start.anchor_y, arc_end.anchor_x, arc_end.anchor_y,
                                      arc_end.in_x - arc_end.anchor_x, arc_end.in_y - arc_end.anchor_y);
    if (!vertex.has_value()) {
      return std::nullopt;
    }
    sharp.anchors.push_back(corner_anchor(vertex->x, vertex->y));
    if (star) {
      sharp.anchors.push_back(corner_anchor(anchors[i + 2].anchor_x, anchors[i + 2].anchor_y));
    }
  }
  auto params = recognize_sharp_polygon(sharp);
  if (!params.has_value() || (params->polygon_star_inset > 0) != star) {
    return std::nullopt;
  }
  // The radius from the first arc's tangent length on the fitted outline.
  const auto outline = generate_live_shape_subpaths(*params);
  if (outline.size() != 1 || outline.front().anchors.size() != sharp.anchors.size()) {
    return std::nullopt;
  }
  const auto corners = polygon_corners(outline.front().anchors);
  if (!corners.front().valid) {
    return std::nullopt;
  }
  const auto& first_vertex = outline.front().anchors.front();
  const double tangent =
      std::hypot(anchors.front().anchor_x - first_vertex.anchor_x, anchors.front().anchor_y - first_vertex.anchor_y);
  params->polygon_corner_radius = tangent / corners.front().cot_half;
  if (!(params->polygon_corner_radius > 0.0)) {
    return std::nullopt;
  }
  const auto generated = generate_live_shape_subpaths(*params);
  if (generated.size() != 1 || generated.front().anchors.size() != count) {
    return std::nullopt;
  }
  const double tolerance =
      0.02 + 1e-5 * std::max(params->right - params->left, params->bottom - params->top);
  const auto near = [tolerance](double a, double b) { return std::abs(a - b) <= tolerance; };
  for (std::size_t i = 0; i < count; ++i) {
    const auto& made = generated.front().anchors[i];
    const auto& have = anchors[i];
    if (!near(made.anchor_x, have.anchor_x) || !near(made.anchor_y, have.anchor_y) || !near(made.in_x, have.in_x) ||
        !near(made.in_y, have.in_y) || !near(made.out_x, have.out_x) || !near(made.out_y, have.out_y)) {
      return std::nullopt;
    }
  }
  return params;
}

}  // namespace

bool live_polygon_matches_group(const VectorPath& path, const LiveShapeParams& params) {
  if (params.kind != LiveShapeKind::Polygon) {
    return false;
  }
  std::vector<const PathSubpath*> actual;
  for (const auto& subpath : path.subpaths) {
    if (subpath.shape_group == params.index) {
      actual.push_back(&subpath);
    }
  }
  const auto generated = generate_live_shape_subpaths(params);
  if (generated.size() != 1 || actual.size() != 1 || !actual.front()->closed ||
      actual.front()->anchors.size() != generated.front().anchors.size()) {
    return false;
  }
  const double tolerance = 0.02 + 1e-5 * std::max(params.right - params.left, params.bottom - params.top);
  const auto near = [tolerance](double a, double b) { return std::abs(a - b) <= tolerance; };
  const auto& want = generated.front().anchors;
  const auto& have = actual.front()->anchors;
  for (std::size_t i = 0; i < want.size(); ++i) {
    if (!near(want[i].anchor_x, have[i].anchor_x) || !near(want[i].anchor_y, have[i].anchor_y) ||
        !near(want[i].in_x, have[i].in_x) || !near(want[i].in_y, have[i].in_y) ||
        !near(want[i].out_x, have[i].out_x) || !near(want[i].out_y, have[i].out_y)) {
      return false;
    }
  }
  return true;
}

std::optional<LiveShapeParams> recognize_live_polygon(const VectorPath& path) {
  if (path.subpaths.size() != 1) {
    return std::nullopt;
  }
  const auto& subpath = path.subpaths.front();
  if (corner_only(subpath)) {
    return recognize_sharp_polygon(subpath);
  }
  if (auto plain = recognize_rounded_polygon(subpath, false)) {
    return plain;
  }
  return recognize_rounded_polygon(subpath, true);
}

std::optional<LiveShapeParams> recognize_live_box_shape(const VectorPath& path, bool any_start) {
  if (path.subpaths.size() != 1) {
    return std::nullopt;
  }
  const auto& subpath = path.subpaths.front();
  const auto& anchors = subpath.anchors;
  if (!subpath.closed || anchors.size() != 4) {
    return std::nullopt;
  }
  LiveShapeParams params;
  params.left = params.right = anchors.front().anchor_x;
  params.top = params.bottom = anchors.front().anchor_y;
  for (const auto& anchor : anchors) {
    params.left = std::min(params.left, anchor.anchor_x);
    params.right = std::max(params.right, anchor.anchor_x);
    params.top = std::min(params.top, anchor.anchor_y);
    params.bottom = std::max(params.bottom, anchor.anchor_y);
  }
  if (!(params.right - params.left >= 0.5) || !(params.bottom - params.top >= 0.5)) {
    return std::nullopt;
  }
  params.index = subpath.shape_group;
  populate_live_shape_box_corners(params);
  const double tolerance = 0.02 + 1e-5 * std::max(params.right - params.left, params.bottom - params.top);
  const auto close_to = [tolerance](double ax, double ay, double bx, double by) {
    return std::abs(ax - bx) <= tolerance && std::abs(ay - by) <= tolerance;
  };
  // Knot i of `have` against knot (i + shift) of `want`, run backward (in and out handles
  // trading places) when `reversed`.
  const auto matches = [&](const std::vector<PathAnchor>& want, std::size_t shift, bool reversed) {
    for (std::size_t i = 0; i < 4; ++i) {
      const auto& have = anchors[i];
      const auto& made = want[(reversed ? shift + 4 - i : shift + i) % 4];
      const double in_x = reversed ? made.out_x : made.in_x;
      const double in_y = reversed ? made.out_y : made.in_y;
      const double out_x = reversed ? made.in_x : made.out_x;
      const double out_y = reversed ? made.in_y : made.out_y;
      if (!close_to(have.anchor_x, have.anchor_y, made.anchor_x, made.anchor_y) ||
          !close_to(have.in_x, have.in_y, in_x, in_y) || !close_to(have.out_x, have.out_y, out_x, out_y)) {
        return false;
      }
    }
    return true;
  };
  for (const auto kind : {LiveShapeKind::Rectangle, LiveShapeKind::Ellipse}) {
    params.kind = kind;
    const auto generated = generate_live_shape_subpaths(params);
    if (generated.size() != 1 || generated.front().anchors.size() != 4) {
      continue;
    }
    const auto& want = generated.front().anchors;
    for (std::size_t shift = 0; shift < (any_start ? 4U : 1U); ++shift) {
      for (const bool reversed : {false, true}) {
        if ((!reversed || any_start) && matches(want, shift, reversed)) {
          return params;
        }
      }
    }
  }
  return std::nullopt;
}

}  // namespace patchy
