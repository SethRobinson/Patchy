#pragma once

#include "core/adjustment_layer.hpp"
#include "core/blend_math.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pattern_resource.hpp"
#include "core/pattern_sampler.hpp"
#include "core/splitmix64.hpp"
#include "core/style_contour.hpp"
#include "render/layer_render_types.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// Non-template layer-style mask machinery used by the reference compositor's
// render templates (render/layer_compositor.hpp includes this header) and
// called directly by the mask-focused core tests. Definitions live in
// layer_style_mask_ops.cpp. All mask math and iteration order are byte-pinned
// by the compositor canaries; keep bodies verbatim when reorganizing.
namespace patchy::render_detail {

inline float layer_mask_alpha_for_render(const Layer& layer, std::int32_t x, std::int32_t y,
                                         std::optional<Rect> mask_bounds) {
  return mask_bounds.has_value() ? layer_mask_alpha_at(layer, x, y, *mask_bounds) : layer_mask_alpha_at(layer, x, y);
}

// The masks that shape an effect's contour: those whose "Hides Effects"
// option is off (layer_effect_source_masks).
inline float effect_source_mask_alpha_for_render(const Layer& layer, std::int32_t x, std::int32_t y,
                                                 std::optional<Rect> mask_bounds) {
  const auto parts = layer_effect_source_masks(layer);
  return mask_bounds.has_value() ? layer_mask_alpha_at(layer, x, y, *mask_bounds, parts)
                                 : layer_mask_alpha_at(layer, x, y, parts);
}

// The masks that hide effect output where it lands: those whose "Hides
// Effects" option is on. Applied only where layer_mask_clips_effect_output.
inline float effect_output_mask_alpha_for_render(const Layer& layer, std::int32_t x, std::int32_t y,
                                                 std::optional<Rect> mask_bounds) {
  const auto parts = layer_effect_output_masks(layer);
  return mask_bounds.has_value() ? layer_mask_alpha_at(layer, x, y, *mask_bounds, parts)
                                 : layer_mask_alpha_at(layer, x, y, parts);
}

// The extra planes stroke_alpha_mask produces beside its over-draw mask when asked.
struct StrokeMaskPlanes {
  std::vector<float>* shape_burst_positions{nullptr};
  std::vector<float>* underlay{nullptr};
  std::vector<float>* inside{nullptr};
  std::vector<float>* knockout{nullptr};
  bool overprint{false};
  bool partial_content{false};
};

std::vector<float> stroke_alpha_mask(const PixelBuffer& source, const Layer& layer, Rect bounds,
                                            Rect mask_bounds, float size, LayerStrokePosition position,
                                            std::optional<Rect> layer_mask_bounds, bool mask_shapes_source,
                                            std::vector<float>* shape_burst_positions = nullptr,
                                            StrokeMaskPlanes* planes = nullptr);


void max_filter_row(const std::vector<float>& input, std::vector<float>& output,
                    std::vector<int>& candidates, int width, int source_y, int radius);

std::vector<float> dilate_mask(const std::vector<float>& input, int width, int height, int radius);

// `arg` (optional, size n) receives the index of the sample each output's distance
// came from: the EDT's nearest source along this axis.
void squared_distance_transform_1d(const float* f, float* d, int* v, double* z, int n, int* arg = nullptr);

// Exact squared Euclidean distance transform. On entry `field` holds 0 at source
// pixels and a large sentinel (>= kEdtUnreached) elsewhere; on return every pixel
// holds the exact squared distance to its nearest source (sentinel-sized where no
// source exists at all).
constexpr float kEdtUnreached = 1.0e20F;

void exact_squared_distance_transform(std::vector<float>& field, int width, int height);
// The same transform that also reports, per pixel, the linear index of the nearest
// source pixel (-1 where no source exists). Ties resolve through the lower envelope's
// parabola order, deterministically across toolchains.
void exact_squared_distance_transform(std::vector<float>& field, int width, int height,
                                      std::vector<int>* sources);

std::vector<float> stroke_distance_field(const std::vector<float>& base, int width, int height,
                                         bool sources_are_painted);

// The Stroke band's distance field (docs/layer-effects-render-stroke.md "Stroke"). On entry
// `field` holds how far each edge pixel sits from the edge (0 to 1) and 1 or more on every pixel
// that is no edge; on return every pixel holds the smallest "that offset plus the way to it" over
// the edge pixels. The way is a chamfer distance with steps of 1, sqrt(2) and sqrt(5) (a knight's
// move), which is how Photoshop measures it: along rows, columns, diagonals and knight's moves it
// is the Euclidean distance, in between it runs up to 0.25 px long at 8 px. A shortest path stays
// inside the rectangle its ends span, so a window holding everything within a radius gives the
// same distances up to that radius as the whole layer.
void stroke_edge_distance_in_place(std::vector<float>& field, int width, int height);

// Shape Burst ramp distance fields anchored at the matte's SUBPIXEL half-coverage
// crossing (the band itself measures from pixel centers, stroke_alpha_mask): the matte is supersampled
// 3x (bilinear; the odd scale keeps every coarse pixel center exactly on a
// fine center), thresholded at 0.5 in the fine grid, EDT'd exactly, and read
// back at the coarse centers with a +1/3 px compensation chosen so a BINARY
// matte reproduces the calibrated pixel-center convention exactly on straight
// edges. Anti-aliased edges gain a continuous contour anchor (quantized at
// 1/3 px) instead of the whole-pixel staircase a 0.5 threshold produces.
// Painted-side pixels (matte >= 0.5 at the coarse center) read 0 in `outside`
// and vice versa, like the binary fields. Pinned by the
// photoshop-stroke-aa-matte fixtures (July 2026).
void stroke_subpixel_distance_fields(const std::vector<float>& matte, int width, int height,
                                     bool need_outside, bool need_inside,
                                     std::vector<float>& outside, std::vector<float>& inside);

// The binary contour sits half a pixel past the last source pixel center, and the
// 1px anti-aliasing ramp is centered on the band edge, so a band reaching `band`
// pixels from the contour fully covers center distances d <= band and fades out by
// d = band + 1. Calibrated against Photoshop 2026: integer sizes on axis-aligned
// edges reproduce the legacy binary dilation exactly.
constexpr float kStrokeContourOffset = 1.0F;

float stroke_band_coverage(float distance, float band) noexcept;

void box_blur_mask_into(const std::vector<float>& input, std::vector<float>& horizontal,
                        std::vector<float>& output, int width, int height, int radius);

// Long ("continuous") drop shadow sweep: every pixel takes the maximum of the
// matte samples on the digital line behind it, from its own position back to
// the full offset, so the matte is extruded along (offset_x, offset_y). The
// grid is partitioned into digital lines along the major axis (each pixel is
// visited exactly once) and each line runs a monotone-deque trailing maximum
// of max(|offset_x|, |offset_y|) + 1 samples, so the cost is O(width * height)
// and independent of the offset length. `fade_percent` (0..100) scales the
// swept value by 1 - fade * t / L, where t is the distance along the line since
// the last matte sample above zero: 0 keeps the sweep uniform, 100 fades it to
// nothing by the far end. Integer bookkeeping only; a zero offset is a no-op.
void sweep_layer_style_mask_in_place(std::vector<float>& mask, int width, int height, int offset_x,
                                     int offset_y, float fade_percent);

void blur_mask_in_place(std::vector<float>& mask, int width, int height, int radius, int passes);

int layer_style_falloff_radius(float size) noexcept;

void blur_layer_style_mask_in_place(std::vector<float>& mask, int width, int height, float size);

// `source_strengths` (here and below): the component strengths of the matte's pixels when
// the caller has them from more of the layer than this buffer holds (see
// layer_style_source_strengths); null computes them from the buffer.
void expand_layer_style_mask_in_place(std::vector<float>& mask, int width, int height, float radius,
                                      float pixels_per_unit, const std::vector<float>* source_strengths = nullptr);

int layer_style_mask_supersample_scale(int width, int height, float size) noexcept;

float mask_sample_or_zero(const std::vector<float>& mask, int width, int height, int x, int y) noexcept;

float bilinear_mask_sample(const std::vector<float>& mask, int width, int height, float x, float y) noexcept;

std::vector<float> supersampled_layer_style_mask(const std::vector<float>& mask, int width, int height,
                                                 int scale);

void downsample_layer_style_mask(const std::vector<float>& scaled, std::vector<float>& mask, int width,
                                 int height, int scale);

void prepare_layer_style_soft_mask(std::vector<float>& mask, int width, int height, float size, float spread,
                                   const std::vector<float>* source_strengths = nullptr);

void prepare_outer_glow_softer_mask(std::vector<float>& mask, int width, int height, float size, float spread,
                                    float range, const std::vector<float>* source_strengths = nullptr);

// True when the soft exterior mask at this size and spread expands its matte with the
// component-strength band (a spread radius past the exact dilation's limit), the one step
// of that pipeline that reads more than its neighborhood.
[[nodiscard]] bool soft_effect_mask_reads_source_strengths(float size, float spread) noexcept;

void prepare_photoshop_interior_soft_mask(std::vector<float>& mask, int width, int height, float size,
                                          float choke);

void prepare_inner_glow_softer_mask(std::vector<float>& mask, int width, int height, float size,
                                    float choke, float range, bool center_source);

void prepare_inner_glow_precise_mask(std::vector<float>& mask, int width, int height, float size,
                                     float choke, float range, bool center_source);

float smoothstep_unit(float value) noexcept;

float layer_style_falloff_alpha(float distance, float size, float spread) noexcept;

void relax_distance(float& distance, float& strength, float candidate_distance,
                    float candidate_strength) noexcept;

// Per painted pixel, the largest alpha of its 8-connected component. A component is as
// large as the shape it belongs to, so the answer for a pixel depends on the whole matte:
// a buffer that holds only a window of the layer sees a different component (a wide grid
// that fades along its length gave each render window its own glow, up to 36/255 apart).
// Callers that window the matte pass strengths computed from the whole layer instead.
std::vector<float> layer_style_source_strengths(const std::vector<float>& input, int width, int height);

void chamfer_distance_and_strengths(const std::vector<float>& input, int width, int height,
                                    std::vector<float>& distances, std::vector<float>& strengths,
                                    const std::vector<float>* source_strengths = nullptr);

std::vector<float> distance_falloff_mask(const std::vector<float>& input, int width, int height,
                                         float size, float spread,
                                         const std::vector<float>* source_strengths = nullptr);

std::vector<float> bevel_technique_height_mask(const std::vector<float>& alpha_mask, int width, int height,
                                               const LayerBevelEmboss& bevel);

// The Bevel and Emboss Contour sub-option (docs/layer-effects-render.md,
// "Bevel and Emboss"; GitHub issue 770). A curve that changes nothing but the
// slope (Linear, or any straight curve) is a plain gain on the surface normals:
// bevel_contour_slope_gain. Every other case reshapes the technique height
// field: bevel_contour_remaps_height says so and
// apply_bevel_contour_to_height_mask does it in place, with the gain then 1.
bool bevel_contour_remaps_height(const LayerBevelEmboss& bevel) noexcept;
float bevel_contour_slope_gain(const LayerBevelEmboss& bevel) noexcept;
void apply_bevel_contour_to_height_mask(std::vector<float>& height_mask, int width, int height,
                                        const LayerBevelEmboss& bevel);

// Bevel and Emboss Soften blurs the finished shading with Satin's exact tent
// (N - |k|) / N^2. This is N for a Soften value: max(2, Soften) capped at 16
// (Photoshop renders Soften 1 and 2 alike), or 0 for no blur
// (docs/layer-effects-render.md, "Bevel and Emboss").
int bevel_soften_tent_peak(float soften) noexcept;

// Tent-blurs a signed shading plane that carries `peak - 1` extra pixels on
// every side and returns the inner (plane_width - 2 * (peak - 1)) wide part.
// Empty when the plane is too small for the kernel.
std::vector<float> blur_bevel_shading_plane(const std::vector<float>& plane, int plane_width, int plane_height,
                                            int peak);

int satin_tent_peak(float size) noexcept;

void blur_satin_tent_mask_in_place(std::vector<float>& mask, int width, int height, float size);

// Photoshop's white contour and constant-opacity gradient controls both reach
// their requested opacity at 12% coverage of the unscaled exterior matte.
inline float exterior_glow_opacity(float requested, float coverage) {
  return std::min(requested, coverage / 0.12F);
}

// Quality > Noise of a shadow or glow (descriptor 'Nose'; GitHub issue 742, calibration in
// docs/layer-effects-render-shadows-glows.md, "Noise"): each pixel offsets the effect's
// coverage by noise x v before Opacity and clamps to 0..1, with v spread evenly over -1..1
// in 256 steps. v depends only on the pixel's document position, so a strip, a tile and a
// whole render agree and the pattern stays put when the layer moves. Zero coverage stays
// zero. Patchy's own splitmix64 pattern: Photoshop's statistics, not its pixels.
[[nodiscard]] inline float effect_noise_coverage(float coverage, float noise_percent, std::int32_t x,
                                                 std::int32_t y) noexcept {
  if (noise_percent <= 0.0F || coverage <= 0.0F) {
    return coverage;
  }
  const auto hash = splitmix64((static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32U) |
                               static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)));
  const auto offset = (static_cast<float>(hash >> 56U) - 127.5F) / 127.5F;
  return std::clamp(coverage + offset * std::min(noise_percent, 100.0F) / 100.0F, 0.0F, 1.0F);
}

void apply_effect_contour(std::vector<float>& mask, int width, const StyleContour& contour, bool anti_aliased,
                          float gain = 1.0F, bool exterior_glow = false);

std::vector<float> satin_alpha_mask(const PixelBuffer& source, const Layer& layer, Rect bounds,
                                    Rect mask_bounds, int offset_x, int offset_y, const LayerSatin& satin,
                                    std::optional<Rect> layer_mask_bounds);

struct PreparedSatin {
  const LayerSatin* effect{nullptr};
  std::shared_ptr<const StyleMaskEntry> entry;
  Rect mask_bounds{};
};

PreparedSatin prepare_satin(const Layer& layer, const PixelBuffer& source, Rect draw_rect, Rect bounds,
                            const LayerSatin& satin, std::optional<Rect> layer_mask_bounds,
                            StyleMaskProvider* masks, std::uint32_t effect_index);

}  // namespace patchy::render_detail
