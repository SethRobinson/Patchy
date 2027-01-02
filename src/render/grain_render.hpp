#pragma once

// Where a Grain adjustment layer gets its values while the compositor runs (core/grain.hpp).
// The grain belongs to the document's pixels, so a render needs two things its clip does not
// tell it: the size of the picture, and, in a scaled preview, which document pixels a
// preview pixel stands for. Every function that starts a composite of a document opens a
// ScopedGrainCanvas on the thread that renders; the sharp vector view adds its own mapping
// through RasterViewContext::grain_view.

#include "core/adjustment_layer.hpp"
#include "core/document.hpp"
#include "core/grain.hpp"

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
template <typename Adjustment>
concept ColorAdjustment = std::same_as<Adjustment, AdjustmentSettings> || std::same_as<Adjustment, GrainOffset>;

[[nodiscard]] inline RgbColor adjusted_color(RgbColor color, const AdjustmentSettings& settings) {
  return apply_adjustment_to_color(color, settings);
}
[[nodiscard]] inline RgbColor adjusted_color(RgbColor color, GrainOffset grain) {
  return apply_grain(color, grain.value);
}

// The picture `document` stands for: its own canvas, or the full-size one a preview copy
// (Document::preview_reduction) was made from.
[[nodiscard]] GrainCanvas grain_canvas_for(const Document& document) noexcept;

class ScopedGrainCanvas {
public:
  explicit ScopedGrainCanvas(const Document& document) noexcept;
  ~ScopedGrainCanvas();
  ScopedGrainCanvas(const ScopedGrainCanvas&) = delete;
  ScopedGrainCanvas& operator=(const ScopedGrainCanvas&) = delete;
private:
  const GrainCanvas* previous_;
  GrainCanvas canvas_;
};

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
