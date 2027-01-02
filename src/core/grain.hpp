#pragma once

// The Grain adjustment (Photoshop 2027's 'grnA'; docs/adjustment-kinds-photoshop-27.md,
// "Grain"). Grain is the one adjustment that depends on where a pixel is: its value comes
// from the pixel's document position, the stored seed and the picture's size, so every
// render of one document pixel (whole picture, strip, patch, any depth) gives the same
// value. It is fitted to Photoshop's look by statistics, never dot for dot.
//
// Two lattices of splitmix64 values, each at its own spacing, are read at the pixel's
// position; Roughness mixes the two, Size sets the spacings, and Amount and a fixed tone
// weight scale the sum, which is added to the color once. The binding limits on this design
// (controls, construction, a single addition) are in docs/legal-constraints.md, "Adjustment
// layers": read them before changing anything here.

#include "core/adjustment_layer.hpp"
#include "core/blend_math_deep.hpp"
#include "core/layer.hpp"
#include "core/pixel_depth.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace patchy {

// The picture the grain is laid on. Photoshop's grain grows with the picture (its diagonal),
// so the document's width and height take part; `level` is set for a preview composited at
// 1/2^level size, whose pixels get the mean of the document pixels each one covers.
struct GrainCanvas {
  std::int32_t width{0};
  std::int32_t height{0};
  int level{0};
  friend bool operator==(const GrainCanvas&, const GrainCanvas&) = default;
};

// The grain of one layer: signed offsets in 8-bit levels, before the tone weight.
class GrainField {
public:
  GrainField(const GrainAdjustment& settings, const GrainCanvas& canvas) noexcept;
  // The offset at one pixel (of the canvas's preview level).
  [[nodiscard]] float at(std::int32_t x, std::int32_t y) const;
  // The same values for a whole rectangle, row by row: out holds width * height floats.
  void fill(Rect rect, std::span<float> out) const;

private:
  struct Lattice {
    double step_cos{0.0};
    double step_sin{0.0};
    double strength{0.0};  // levels; 0 when the lattice takes no part
    std::uint64_t key{0};
  };
  void fill_document_tile(Rect tile, std::int32_t stride, float* out) const;
  void fill_document(Rect rect, std::span<float> out) const;

  GrainCanvas canvas_;
  std::array<Lattice, 2> lattices_{};
};

// Adds `offset` (GrainField's levels) to one color: to its lightness in display-encoded
// wide-gamut RGB, the same amount on each channel, scaled by a tone weight that is 1 from 5%
// to 95% lightness and falls to 0 at black and white. Grays stay gray.
[[nodiscard]] RgbColor apply_grain(RgbColor color, float offset) noexcept;
// The same unrounded on the deep scale. In the Linear domain (32-bit documents) values above
// white keep their headroom: nothing at or beyond black or white changes.
[[nodiscard]] DeepChannels apply_grain_deep(DeepChannels color, float offset, DeepDomain domain) noexcept;

}  // namespace patchy
