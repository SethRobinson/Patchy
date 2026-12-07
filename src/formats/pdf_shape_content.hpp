#pragma once

#include "core/layer.hpp"
#include "core/vector_shape.hpp"
#include "formats/pdf_content.hpp"

#include <optional>

// What a painted PDF path or shading is as core vector content. Shared by the layer builder
// (pdf_document_io.cpp), which makes a shape layer of it, and the soft mask renderer
// (pdf_soft_mask.cpp), which rasterizes it, so both draw one thing the same way.

namespace patchy::pdf {

[[nodiscard]] bool paint_is_visible(const Paint& paint);

// An evaluated shading as a gradient fill placed against the CANVAS box, because PDF pattern
// space is page-anchored (align_with_layer stays false).
[[nodiscard]] VectorFill gradient_fill_from_shading(const ResolvedShading& shading, Rect canvas);

// The path with its fill and stroke; empty when neither is visible. A pattern or an
// unevaluated shading fills with the paint's flat colour (the caller reports it).
[[nodiscard]] std::optional<VectorShapeContent> shape_content_from_painted_path(const PaintedPath& painted,
                                                                                Rect canvas);

// The opacity of the object as a whole, which a shape layer carries as its layer opacity:
// the fill's constant alpha, or the stroke's when only the stroke shows. The content's own
// stroke opacity is relative to it, so a filled and stroked path keeps both alphas.
[[nodiscard]] double shape_layer_opacity(const PaintedPath& painted);

// `sh`: the shading across the clip region, or the whole canvas when nothing clips.
[[nodiscard]] VectorShapeContent shape_content_from_shading(const ResolvedShading& shading, const VectorPath& clip,
                                                            Rect canvas);

}  // namespace patchy::pdf
