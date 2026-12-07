#pragma once

#include "core/layer.hpp"
#include "formats/pdf_content.hpp"

#include <optional>
#include <string>
#include <vector>

// Draws a PDF soft mask (an ExtGState's /SMask: an Illustrator opacity mask, a gradient with
// an opacity stop) as the grayscale layer mask it is in Patchy's model. Qt-free: the group's
// paths, gradients and images are rasterized by core's vector rasterizer at the import's
// resolution (docs/pdf-import-soft-masks.md).

namespace patchy::pdf {

struct RenderedSoftMask {
  // Ready to hand to Layer::set_mask: gray8 pixels over `bounds` (document pixels, inside
  // the canvas) and the value everywhere else.
  LayerMask mask;
};

// Empty when the mask cannot be drawn faithfully (text or a mesh inside it, an image in a
// codec that cannot be decoded here, a transfer function): the caller then leaves the
// artwork unmasked and says so. `notices` receives what the group's own content reported.
[[nodiscard]] std::optional<RenderedSoftMask> render_soft_mask(const File& file, const SoftMask& mask, Rect canvas,
                                                               std::vector<std::string>& notices);

}  // namespace patchy::pdf
