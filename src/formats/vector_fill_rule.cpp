#include "formats/vector_fill_rule.hpp"

#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

namespace patchy::formats {
namespace {

constexpr double kEpsilon = 1e-9;

}  // namespace

std::vector<std::array<double, 2>> subpath_polyline(const PathSubpath& subpath) {
  std::vector<std::array<double, 2>> points;
  const auto count = subpath.anchors.size();
  if (count == 0) {
    return points;
  }
  points.reserve(count * 3);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& from = subpath.anchors[i];
    points.push_back({from.anchor_x, from.anchor_y});
    const auto& to = subpath.anchors[(i + 1) % count];
    if (i + 1 == count && !subpath.closed) {
      break;
    }
    const bool straight = std::abs(from.out_x - from.anchor_x) < kEpsilon &&
                          std::abs(from.out_y - from.anchor_y) < kEpsilon &&
                          std::abs(to.in_x - to.anchor_x) < kEpsilon && std::abs(to.in_y - to.anchor_y) < kEpsilon;
    if (straight) {
      continue;
    }
    for (const double t : {1.0 / 3.0, 2.0 / 3.0}) {
      const double u = 1.0 - t;
      const double bx = u * u * u * from.anchor_x + 3.0 * u * u * t * from.out_x + 3.0 * u * t * t * to.in_x +
                        t * t * t * to.anchor_x;
      const double by = u * u * u * from.anchor_y + 3.0 * u * u * t * from.out_y + 3.0 * u * t * t * to.in_y +
                        t * t * t * to.anchor_y;
      points.push_back({bx, by});
    }
  }
  return points;
}

double polyline_signed_area(const std::vector<std::array<double, 2>>& points) {
  if (points.size() < 3) {
    return 0.0;
  }
  double area = 0.0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto& a = points[i];
    const auto& b = points[(i + 1) % points.size()];
    area += a[0] * b[1] - b[0] * a[1];
  }
  return area / 2.0;
}

bool polyline_contains(const std::vector<std::array<double, 2>>& points, double x, double y) {
  if (points.empty()) {
    return false;
  }
  bool inside = false;
  for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
    const auto& a = points[i];
    const auto& b = points[j];
    if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) {
      inside = !inside;
    }
  }
  return inside;
}

void apply_even_odd(VectorPath& path) {
  for (auto& subpath : path.subpaths) {
    subpath.shape_group = 0;
    subpath.op = PathCombineOp::Add;
  }
}

void decompose_nonzero(VectorPath& path) {
  if (path.subpaths.size() < 2) {
    if (!path.subpaths.empty()) {
      path.subpaths.front().shape_group = 0;
      path.subpaths.front().op = PathCombineOp::Add;
    }
    return;
  }
  const std::size_t count = path.subpaths.size();
  std::vector<std::vector<std::array<double, 2>>> polylines;
  std::vector<double> areas;
  polylines.reserve(count);
  areas.reserve(count);
  for (const auto& subpath : path.subpaths) {
    polylines.push_back(subpath_polyline(subpath));
    areas.push_back(polyline_signed_area(polylines.back()));
  }
  const auto direction = [&areas](std::size_t index) { return areas[index] < 0.0 ? -1 : 1; };

  // For each subpath: the innermost strictly-larger subpath around it, and the winding
  // number of its inside (its own direction plus every container's). Nonzero fills where
  // that number is not zero, so a subpath is a hole exactly when its inside is zero and
  // the region around it is filled; a subpath inside a hole fills again (the R in a
  // registered mark, an island in a lake).
  std::vector<int> parents(count, -1);
  std::vector<int> windings(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    windings[i] = direction(i);
    if (polylines[i].empty()) {
      continue;
    }
    double parent_area = std::numeric_limits<double>::infinity();
    const auto& probe = polylines[i].front();
    for (std::size_t j = 0; j < count; ++j) {
      if (i == j || std::abs(areas[j]) <= std::abs(areas[i])) {
        continue;
      }
      if (!polyline_contains(polylines[j], probe[0], probe[1])) {
        continue;
      }
      windings[i] += direction(j);
      if (std::abs(areas[j]) < parent_area) {
        parents[i] = static_cast<int>(j);
        parent_area = std::abs(areas[j]);
      }
    }
  }

  // The groups combine in order, so a hole has to come after the subpath it cuts: a
  // glyph written counter first would otherwise START with a Subtract, which the
  // rasterizer reads as "the whole canvas minus this" (issue 778: such letters became
  // page-sized layers). The file's order is kept wherever it already is outside-in; a
  // subpath that comes before one of its containers moves to just after them.
  std::vector<std::size_t> order;
  order.reserve(count);
  std::vector<char> placed(count, 0);
  std::vector<std::size_t> chain;
  for (std::size_t i = 0; i < count; ++i) {
    chain.clear();
    // A parent is strictly larger than its child, so this walk cannot loop.
    for (int at = static_cast<int>(i); at >= 0 && placed[static_cast<std::size_t>(at)] == 0;
         at = parents[static_cast<std::size_t>(at)]) {
      chain.push_back(static_cast<std::size_t>(at));
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
      placed[*it] = 1;
      order.push_back(*it);
    }
  }

  std::vector<PathSubpath> ordered;
  ordered.reserve(count);
  for (const auto index : order) {
    auto& subpath = path.subpaths[index];
    subpath.shape_group = static_cast<std::int32_t>(ordered.size());
    const int parent = parents[index];
    const bool hole = parent >= 0 && windings[static_cast<std::size_t>(parent)] != 0 && windings[index] == 0;
    subpath.op = hole ? PathCombineOp::Subtract : PathCombineOp::Add;
    ordered.push_back(std::move(subpath));
  }
  path.subpaths = std::move(ordered);
}

}  // namespace patchy::formats
