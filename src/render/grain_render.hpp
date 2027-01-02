#pragma once

// Where a Grain adjustment layer gets its values while the compositor runs (core/grain.hpp).
// The grain belongs to the document's pixels, so a render needs two things its clip does not
// tell it: the size of the picture, and, in a scaled preview, which document pixels a
// preview pixel stands for. It reads them from the document being drawn
// (render/render_document_scope.hpp); the sharp vector view adds its own mapping through
// RasterViewContext::grain_view.

#include "core/adjustment_layer.hpp"
#include "core/clarity.hpp"
#include "core/document.hpp"
#include "core/grain.hpp"
#include "core/light_adjustment.hpp"
#include "render/render_document_scope.hpp"

#include <concepts>
#include <cstdint>
#include <span>
#include <vector>

namespace patchy::render_detail {

// One pixel's grain, handed to a target's adjust_color in place of the settings every other
// kind passes.
struct GrainOffset {
  float value{0.0F};
};
// One pixel of a layer that reads the picture below it (render/light_render.hpp), handed over
// the same way: the settings worked out, and what the picture says at this pixel.
template <typename Transfer>
struct PicturePixel {
  const Transfer* transfer{nullptr};
  LightMaskAt at;
};
using LightPixel = PicturePixel<LightTransfer>;
using ClarityPixel = PicturePixel<ClarityTransfer>;
template <typename Adjustment>
concept ColorAdjustment = std::same_as<Adjustment, AdjustmentSettings> || std::same_as<Adjustment, GrainOffset> ||
                          std::same_as<Adjustment, LightPixel> || std::same_as<Adjustment, ClarityPixel>;

[[nodiscard]] inline RgbColor adjusted_color(RgbColor color, const AdjustmentSettings& settings) {
  return apply_adjustment_to_color(color, settings);
}
[[nodiscard]] inline RgbColor adjusted_color(RgbColor color, GrainOffset grain) {
  return apply_grain(color, grain.value);
}
template <typename Transfer>
[[nodiscard]] RgbColor adjusted_color(RgbColor color, PicturePixel<Transfer> pixel) {
  return pixel.transfer->apply(color, pixel.at);
}
[[nodiscard]] inline DeepChannels adjusted_deep(DeepChannels color, LightPixel light, DeepDomain /*domain*/) {
  return light.transfer->apply_deep(color, light.at);
}
[[nodiscard]] inline DeepChannels adjusted_deep(DeepChannels color, ClarityPixel clarity, DeepDomain domain) {
  return clarity.transfer->apply_deep(color, clarity.at, domain);
}

// The picture `document` stands for: its own canvas, or the full-size one a preview copy
// (Document::preview_reduction) was made from.
[[nodiscard]] GrainCanvas grain_canvas_for(const Document& document) noexcept;

// One Grain layer's values over `rect`, handed out a row at a time from the top down.
class GrainRows {
public:
  GrainRows(const GrainAdjustment& settings, Rect rect);
  // The offsets of row y (rect.width of them, for apply_grain and apply_grain_deep).
  [[nodiscard]] std::span<const float> row(std::int32_t y);

private:
  void fill_view(Rect rows);

  Rect rect_;
  GrainCanvas canvas_;
  GrainField field_;
  GrainAdjustment settings_;
  std::int32_t first_row_{0};
  std::int32_t row_count_{0};
  std::vector<float> values_;
  std::vector<float> view_source_;
};

}  // namespace patchy::render_detail
