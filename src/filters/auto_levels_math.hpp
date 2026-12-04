#pragma once

#include "core/adjustment_layer.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace patchy {

using AutoLevelsHistogram = std::array<std::uint32_t, 256>;

// Shared math for the Image > Adjustments auto commands (Auto Tone,
// Auto Contrast, Auto Color). Both filter execution paths (the legacy
// registry wrapper and the invocation engine) must call these helpers so
// their outputs stay byte-identical.
//
// Legal boundary (docs/legal-constraints-filters.md, Filters): the auto adjustments
// derive only whole-image statistics with fixed constants: tonal histograms
// (0.1% clip per end), and for Auto Color the mean color of the darkest, the
// lightest and the most neutral midtone pixels. No spatial windows, no
// content classification, no content-driven algorithm selection.

// Black/white clip points for one histogram at the fixed 0.1% clip, as a
// LevelsRecord with gamma 100 and full output range. Matches the Levels
// dialog Auto button scan (threshold max(1, total/1000), upward black scan,
// downward white scan bounded by white > black + 1). Returns nullopt when
// either scan exhausts without tripping the threshold; callers treat that
// as identity so constant channels and tiny images pass through unchanged.
[[nodiscard]] std::optional<LevelsRecord> auto_levels_clip_scan(const AutoLevelsHistogram& histogram,
                                                                std::uint64_t total_samples);

// 256-entry lookup table for the levels transfer over the given record. The
// transfer is this file's own copy of the deliberately-unshared per-channel
// formula (see the clamp_levels_record note in core/adjustment_layer.hpp),
// matching core's levels_channel rounding.
[[nodiscard]] std::array<std::uint8_t, 256> auto_levels_lut(LevelsRecord record);

// Exact pass-through table for degenerate scans; built by hand rather than
// through levels_channel so identity never depends on floating-point
// round-tripping.
[[nodiscard]] std::array<std::uint8_t, 256> auto_levels_identity_lut();

// Auto Color, calibrated against Photoshop 2027 (docs/adjustments-calibration.md,
// "Auto Color"). One Levels-shaped curve per channel, from two passes over the image:
//
//   1. Dark and light colors. The dark color is the mean color of the darkest pixels
//      ranked by their largest channel, the light color that of the lightest ranked by
//      their smallest channel: everything from the extreme through 12 levels past the
//      0.1% clip level, the part past it at a falling weight, at most a tenth of the
//      image. Each channel's black and white points map those two colors to neutral,
//      then spread about the opposite end by one common factor until no channel clips
//      past its own 0.1% clip point. Points may lie below 0 or above 255.
//   2. Neutral midtones. After that stretch, the pixels inside a diamond around middle
//      gray in (lightness, chroma) are ranked by how near its center they sit, and the
//      mean color of the nearest tenth of the image sets one gamma per channel that
//      makes it neutral. The three gammas multiply to 1, so the snap moves color, not
//      brightness. Fewer neutral pixels than 0.1% of the image set no gamma.
//
// Usage: add_extreme_sample for every pixel, resolve_points, and when that returns true
// add_midtone_sample for every pixel again; luts() is valid either way (identity tables
// when the image has no usable range).
class AutoColorAnalysis {
 public:
  void add_extreme_sample(const std::uint8_t* rgb);
  [[nodiscard]] bool resolve_points();
  void add_midtone_sample(const std::uint8_t* rgb);
  [[nodiscard]] std::array<std::array<std::uint8_t, 256>, 3> luts() const;

  // The resolved curve of one channel, for tests and the calibration record.
  struct ChannelCurve {
    bool active{false};
    double black{0.0};
    double white{255.0};
    int gamma_percent{100};
  };
  [[nodiscard]] std::array<ChannelCurve, 3> curves() const;

 private:
  struct ColorBins {
    std::array<std::uint64_t, 256> count{};
    std::array<std::array<std::uint64_t, 3>, 256> sum{};
  };

  std::array<AutoLevelsHistogram, 3> histograms_{};
  ColorBins by_smallest_channel_{};
  ColorBins by_largest_channel_{};
  std::uint64_t total_{0};

  std::array<bool, 3> active_{};
  std::array<double, 3> black_{};
  std::array<double, 3> white_{};
  std::array<std::array<std::uint8_t, 256>, 3> stretched_{};
  ColorBins neutral_{};
};

}  // namespace patchy
