#pragma once

// The Clarity adjustment (docs/adjustment-kinds-photoshop-27-clarity.md): one local contrast
// term. A pixel's tone is compared with its surround, one blur of the picture under the layer,
// and the difference is scaled by the slider and a fixed tone weight and added back once, the
// same amount on red, green and blue.
//
// docs/legal-constraints-adjustments.md limits the form: one blur at one scale that knows
// nothing of edges, nothing read from the picture but that blur, no change to the blurred
// picture itself and no second pass. Read it before changing anything here.
//
// The blur is worked out on the coarse grid of LightPicture (core/light_adjustment.hpp), which
// also hands out its rows; render/light_render.hpp makes the picture while compositing.

#include "core/adjustment_layer.hpp"
#include "core/blend_math_deep.hpp"
#include "core/light_adjustment.hpp"
#include "core/pixel_depth.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace patchy {

// The blur's standard deviation as a share of the picture's longer side, fitted to Photoshop
// 2027 (0.0131 to 0.0156 over pictures of 400 to 1024 px).
inline constexpr double kClarityBlur = 0.014;
// What a whole cell of linear light counts as in ClarityCell::light, per unit of weight.
inline constexpr double kClarityLightUnit = 4194304.0;

// What one grid cell holds of the picture: the coverage of its samples and their linear light
// times that coverage.
struct ClarityCell {
  std::int64_t weight{0};
  std::int64_t light{0};
};

// The surround of every cell: the blurred light as a display-encoded tone, 0 to 1, in `offset`.
// A cell with nothing of the picture in reach holds the line slope 1, offset 0 instead, which
// reads as the pixel's own tone. `side` is the longer side of the whole picture in pixels.
[[nodiscard]] std::vector<LightMaskAt> clarity_surround(const LightGrid& grid, std::int32_t side,
                                                        std::span<const ClarityCell> cells);

// How far, in pixels, a change to the picture can reach through the layer.
[[nodiscard]] std::int32_t clarity_reach(std::int32_t width, std::int32_t height) noexcept;

// The slider worked out.
class ClarityTransfer {
public:
  explicit ClarityTransfer(const ClarityAdjustment& settings) noexcept;
  [[nodiscard]] RgbColor apply(RgbColor color, LightMaskAt surround) const noexcept;
  // The same unrounded, on the 0 to 255 scale of `domain`. In linear documents the value is
  // encoded, changed and decoded; white and brighter stay as they are.
  [[nodiscard]] DeepChannels apply_deep(DeepChannels color, LightMaskAt surround, DeepDomain domain) const noexcept;

private:
  [[nodiscard]] float change(float tone, LightMaskAt surround) const noexcept;
  // The tone weight times the slider, in levels, at every sixteenth of the range.
  std::array<float, 17> weight_{};
};

}  // namespace patchy
