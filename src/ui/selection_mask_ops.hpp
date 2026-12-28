#pragma once

// Whole-mask selection work, written so its cost follows what changed rather than the canvas
// (GitHub issue 801 follow-up; docs/selection-tools-regions.md, "Large selections"): the row
// spans of a gray8 selection mask, the partial-alpha test, the combine of a new shape with
// the selection before the gesture, and the pixels of a mask or Quick Mask overlay.
//
// Every function here has a `_reference` twin: the plain per-pixel walk the fast one replaced.
// The two must return the same bytes and the same rectangles in the same order, for every
// input; tests/ui/selection_mask_ops_tests.cpp compares them on random and edge cases, and
// CanvasWidget::set_selection_fast_paths_for_testing(false) runs a whole canvas on the
// reference twins. A change to one side is a change to both.

#include "core/pixel_buffer.hpp"
#include "ui/canvas_types.hpp"

#include <QImage>
#include <QRect>
#include <QRegion>
#include <QRgb>

#include <array>
#include <cstdint>

namespace patchy::ui {

// The row spans of `mask` (Format_Grayscale8, bounds.size()) whose value is at least
// `minimum_alpha`, as one-pixel-high rectangles in row order, offset by bounds.topLeft().
// Empty for a null mask, another format or a size that is not the bounds'.
[[nodiscard]] QRegion region_from_alpha_mask(const QImage& mask, QRect bounds, std::uint8_t minimum_alpha = 1U);
[[nodiscard]] QRegion region_from_alpha_mask_reference(const QImage& mask, QRect bounds,
                                                       std::uint8_t minimum_alpha = 1U);

// True when some pixel of `mask` (Format_Grayscale8) is neither 0 nor 255.
[[nodiscard]] bool mask_has_partial_alpha(const QImage& mask);
[[nodiscard]] bool mask_has_partial_alpha_reference(const QImage& mask);

// The value of `mask` (Format_Grayscale8, placed at `bounds`) at a document point; 0 outside
// the bounds, outside the image, and for a null mask or another format.
[[nodiscard]] std::uint8_t selection_mask_alpha_at(const QImage& mask, QRect bounds, QPoint document_point);

// The selection a gesture started from: a hard region when `alpha` is null, otherwise the
// soft mask `alpha` placed at `alpha_bounds` (the region is then not read).
struct SelectionMaskBase {
  const QRegion& region;
  const QImage& alpha;
  QRect alpha_bounds;
};

// `candidate_alpha` (placed at `candidate_bounds`) combined with `base` over `bounds`, one
// byte per pixel: Add takes the larger value, Subtract scales the base by what the candidate
// left (base * (255 - candidate) / 255), Intersect takes the smaller, Replace the candidate.
// Outside the candidate an Add or a Subtract leaves the base as it is, so the fast twin
// copies the base's rows and combines only the candidate's own rect.
[[nodiscard]] QImage combine_selection_alpha(const SelectionMaskBase& base, const QImage& candidate_alpha,
                                             QRect candidate_bounds, QRect bounds, SelectionMode operation);
[[nodiscard]] QImage combine_selection_alpha_reference(const SelectionMaskBase& base, const QImage& candidate_alpha,
                                                       QRect candidate_bounds, QRect bounds,
                                                       SelectionMode operation);

// A gray8 buffer of the document's size as a selection mask image (a row copy).
[[nodiscard]] QImage selection_alpha_from_gray8(const PixelBuffer& pixels);

// A mask value (0..255) to the pixel a mask overlay shows for it (premultiplied ARGB).
using MaskOverlayTable = std::array<QRgb, 256>;

// The pixel a layer mask's red overlay shows for a mask value: red at half strength where the
// mask hides, none where it shows. The integer division maps a fully hidden pixel to alpha 127,
// kept byte for byte.
[[nodiscard]] constexpr QRgb layer_mask_overlay_pixel(std::uint8_t value) noexcept {
  const auto alpha = static_cast<QRgb>(255 - value) / 2U;
  return (alpha << 24U) | (alpha << 16U);
}

// Writes the overlay pixels of `document_region` into `image` (document-sized,
// Format_ARGB32_Premultiplied): table[value], where value is the coverage of `pixels`
// (a one-channel buffer of any depth, placed at `bounds`) and `default_value` outside it or
// when there is no usable buffer. Large regions fan their rows out over worker threads; each
// pixel depends only on its own source byte, so the bytes equal the one-thread walk.
void fill_mask_overlay(QImage& image, const QRegion& document_region, const PixelBuffer* pixels, QRect bounds,
                       std::uint8_t default_value, const MaskOverlayTable& table);
void fill_mask_overlay_reference(QImage& image, const QRegion& document_region, const PixelBuffer* pixels,
                                 QRect bounds, std::uint8_t default_value, const MaskOverlayTable& table);

}  // namespace patchy::ui
