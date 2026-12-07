#pragma once

#include "core/layer.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace patchy {

// True when the contour is the identity mapping Photoshop calls "Linear":
// either no points or exactly the (0,0)-(255,255) ramp (corner flags ignored —
// a two-point curve has no interior to shape).
[[nodiscard]] bool style_contour_is_linear(const StyleContour& contour) noexcept;

// True when the contour maps every input to itself whatever its point count:
// Linear, or a curve whose points all sit on the diagonal and reach (0,0) and
// (255,255). Smooth and corner points give the same straight line there, so a
// renderer may treat such a curve exactly like Linear.
[[nodiscard]] bool style_contour_is_identity(const StyleContour& contour) noexcept;

// 256-entry lookup table for a layer-effect contour. Same interpolation family
// as Curves 2.0's build_curve_lut (natural cubic through the control points,
// zero second derivative at run ends, clamped outside the first/last input,
// nearest-byte rounding), generalized for contours: coordinates are doubles and
// corner points split the curve into independent smooth runs (a two-point run
// degenerates to a straight line, which is how the polyline presets like Cone
// work). The Curves builder itself stays untouched — its output is pinned
// byte-exactly against Photoshop and its integer point model rejects the
// corner/duplicate shapes contours allow.
[[nodiscard]] std::array<std::uint8_t, 256> build_style_contour_lut(const StyleContour& contour);

// Samples a contour LUT at t in [0,1], returning [0,1]. Anti-aliased evaluation
// interpolates linearly between adjacent LUT entries; non-anti-aliased uses the
// quantized nearest entry (visible banding on stepped curves, matching the
// Photoshop checkbox).
[[nodiscard]] float sample_style_contour_lut(const std::array<std::uint8_t, 256>& lut, float t,
                                             bool anti_aliased) noexcept;

// The same curve as floats, for a caller that differentiates the result (the
// Bevel and Emboss Contour: a slope scaled by 100/Range turns the 256-entry
// table's byte steps into visible bands). alues holds kSubdivisions samples
// per unit of the 0..255 input, outputs in 0..1 without byte rounding.
struct StyleContourCurve {
  static constexpr int kSubdivisions = 16;
  std::vector<float> values;

  // The curve at t in [0,1] (clamped), linear between samples.
  [[nodiscard]] float sample(float t) const noexcept;
  // Output change per unit of t over the first 1/255 of the input: the slope a
  // caller continues the curve with below its start.
  [[nodiscard]] float start_slope() const noexcept;
};

[[nodiscard]] StyleContourCurve build_style_contour_curve(const StyleContour& contour);

}  // namespace patchy
