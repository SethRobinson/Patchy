#pragma once

// A picture as a layer mask (GitHub issue 893, docs/layer-mask-fill.md): Paste with a layer mask
// selected and a layer dropped on a mask thumbnail both go through here, so they make the same mask.

#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"

#include <cstdint>

namespace patchy {

// What `picture` (gray, RGB or RGBA, any depth) shows as mask coverage at `depth`: brightness
// times alpha, so white reveals, black and transparent hide. Brightness is the display-encoded
// 30/59/11 gray that loading the Composite channel as a selection uses.
[[nodiscard]] PixelBuffer coverage_from_picture(const PixelBuffer& picture, BitDepth depth);

// Whether any pixel of `picture` inside `area` (in its own pixels) has some alpha.
[[nodiscard]] bool picture_is_visible_within(const PixelBuffer& picture, Rect area);

// `mask` showing `coverage`, whose top-left lies at (x, y) in document pixels, and hiding
// everything else. Coverage outside `canvas` is dropped. Disabled state, density and feather stay.
[[nodiscard]] LayerMask mask_replaced_by_coverage(const LayerMask& mask, const PixelBuffer& coverage, std::int32_t x,
                                                  std::int32_t y, Rect canvas);

// The same through a selection: only `selection_rect` changes, each pixel by `selection` (gray8,
// the size of that rect). The mask grows to hold the rect; its value outside its bounds stays.
[[nodiscard]] LayerMask mask_blended_with_coverage(const LayerMask& mask, const PixelBuffer& coverage, std::int32_t x,
                                                   std::int32_t y, const PixelBuffer& selection, Rect selection_rect);

}  // namespace patchy
