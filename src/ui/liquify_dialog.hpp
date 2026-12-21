#pragma once

#include "core/liquify.hpp"
#include "core/layer.hpp"
#include "ui/zoomable_image_preview.hpp"

#include <QRegion>

#include <cstddef>
#include <optional>

class QWidget;

namespace patchy::ui {

// The grid the workspace edits for a layer of this size, in layer pixels (fine enough
// for the smallest brush, bounded for the largest layers; docs/liquify.md).
[[nodiscard]] LiquifyMesh liquify_workspace_mesh(int layer_width, int layer_height);

// The workspace's own undo history: at most this many steps, and at most this many bytes
// of saved node values (a whole-field step on a fine grid is megabytes).
inline constexpr std::size_t kLiquifyHistoryLimit = 100;
inline constexpr std::size_t kLiquifyHistoryByteBudget = std::size_t{256} << 20;

// Runs the manual Liquify workspace. The returned mesh is normalized
// and can be rendered against the original full-resolution layer. `document_ppi`
// lets the Size field convert a typed physical unit ("5 mm") at the document's
// resolution. `navigation` carries the canvas's wheel and zoom settings, which the
// preview's zoom and pan follow.
[[nodiscard]] std::optional<LiquifyMesh> request_liquify(
    QWidget* parent, const PixelBuffer& source, Rect bounds,
    const QRegion& selection, double document_ppi = 300.0, const CanvasNavigation& navigation = {});

}  // namespace patchy::ui
