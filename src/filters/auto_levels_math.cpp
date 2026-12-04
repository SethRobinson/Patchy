#include "filters/auto_levels_math.hpp"

#include <algorithm>
#include <cmath>

namespace patchy {

namespace {

constexpr std::uint64_t kClipDivisor = 1000;  // 0.1% of samples per histogram end

// Auto Color constants (docs/adjustments-calibration.md, "Auto Color").
// Dark and light colors: pixels from the extreme through kExtremeReach levels past the
// 0.1% clip level of their ranking channel, at full weight up to the clip level and
// kExtremeFalloff / (kExtremeFalloff + distance) past it, taken from the extreme inward
// until they amount to a tenth of the image.
constexpr int kExtremeReach = 12;
constexpr double kExtremeFalloff = 5.0;
constexpr std::uint64_t kExtremeBudgetDivisor = 10;
// The neutral-midtone diamond, on the stretched 8-bit values: lightness (max + min) / 2
// within 52 levels of middle gray, half chroma (max - min) / 2 under 32 levels at the
// center, tapering linearly to nothing at both lightness ends. With a = |max + min - 255|
// and d = max - min that is a * 32 + d * 52 < 2 * 52 * 32.
constexpr int kNeutralLightnessReach = 52;
constexpr int kNeutralChromaReach = 32;
constexpr int kNeutralScoreLimit = 2 * kNeutralLightnessReach * kNeutralChromaReach;
constexpr int kNeutralScoreBinWidth = kNeutralScoreLimit / 256;
constexpr std::uint64_t kNeutralShareDivisor = 10;       // the nearest tenth of the image sets the gammas
constexpr std::uint64_t kNeutralMinimumDivisor = 1000;   // fewer neutral pixels than 0.1% set none

// The auto adjustments' instance of the levels transfer. The formula is
// deliberately per-consumer (see the note above clamp_levels_record in
// core/adjustment_layer.hpp); this copy matches core's levels_channel, float
// round-trip included, so applying Auto Tone equals committing the Levels
// dialog's Auto scan on every channel.
std::uint8_t levels_transfer(std::uint8_t value, const LevelsRecord& record) {
  const auto input_range = static_cast<double>(record.white_input - record.black_input);
  const auto gamma = static_cast<double>(record.gamma_percent) / 100.0;
  const auto normalized = std::clamp(
      (static_cast<double>(value) - static_cast<double>(record.black_input)) / input_range, 0.0, 1.0);
  const auto leveled = gamma <= 0.0 ? normalized : levels_gamma_curve(normalized, gamma);
  const auto output = static_cast<double>(record.black_output) +
                      leveled * static_cast<double>(record.white_output - record.black_output);
  return static_cast<std::uint8_t>(std::clamp(std::lround(static_cast<float>(output)), 0L, 255L));
}

}  // namespace

std::optional<LevelsRecord> auto_levels_clip_scan(const AutoLevelsHistogram& histogram,
                                                  std::uint64_t total_samples) {
  const auto threshold = std::max<std::uint64_t>(1, total_samples / kClipDivisor);
  std::uint64_t cumulative = 0;
  int black = 0;
  bool black_found = false;
  for (; black < 255; ++black) {
    cumulative += histogram[static_cast<std::size_t>(black)];
    if (cumulative > threshold) {
      black_found = true;
      break;
    }
  }
  cumulative = 0;
  int white = 255;
  bool white_found = false;
  for (; white > black + 1; --white) {
    cumulative += histogram[static_cast<std::size_t>(white)];
    if (cumulative > threshold) {
      white_found = true;
      break;
    }
  }
  if (!black_found || !white_found) {
    return std::nullopt;
  }
  return LevelsRecord{black, white, 100, 0, 255};
}

std::array<std::uint8_t, 256> auto_levels_lut(LevelsRecord record) {
  record = clamp_levels_record(record);
  std::array<std::uint8_t, 256> lut{};
  for (int value = 0; value < 256; ++value) {
    lut[static_cast<std::size_t>(value)] = levels_transfer(static_cast<std::uint8_t>(value), record);
  }
  return lut;
}

std::array<std::uint8_t, 256> auto_levels_identity_lut() {
  std::array<std::uint8_t, 256> lut{};
  for (int value = 0; value < 256; ++value) {
    lut[static_cast<std::size_t>(value)] = static_cast<std::uint8_t>(value);
  }
  return lut;
}

void AutoColorAnalysis::add_extreme_sample(const std::uint8_t* rgb) {
  const auto smallest = std::min({rgb[0], rgb[1], rgb[2]});
  const auto largest = std::max({rgb[0], rgb[1], rgb[2]});
  ++by_smallest_channel_.count[smallest];
  ++by_largest_channel_.count[largest];
  for (std::size_t channel = 0; channel < 3; ++channel) {
    ++histograms_[channel][rgb[channel]];
    by_smallest_channel_.sum[smallest][channel] += rgb[channel];
    by_largest_channel_.sum[largest][channel] += rgb[channel];
  }
  ++total_;
}

namespace {

// Mean color of the first `quota` samples of the bins walked from `first` in direction
// `step`; the bin that crosses the quota contributes the needed share of its own mean.
template <typename Bins>
std::optional<std::array<double, 3>> leading_mean(const Bins& bins, int first, int step, std::uint64_t quota) {
  std::array<double, 3> sum{};
  std::uint64_t taken = 0;
  for (int index = first; index >= 0 && index < 256 && taken < quota; index += step) {
    const auto count = bins.count[static_cast<std::size_t>(index)];
    if (count == 0) {
      continue;
    }
    const auto take = std::min(count, quota - taken);
    for (std::size_t channel = 0; channel < 3; ++channel) {
      sum[channel] += static_cast<double>(bins.sum[static_cast<std::size_t>(index)][channel]) *
                      static_cast<double>(take) / static_cast<double>(count);
    }
    taken += take;
  }
  if (taken == 0) {
    return std::nullopt;
  }
  for (auto& value : sum) {
    value /= static_cast<double>(taken);
  }
  return sum;
}

// The dark (first 0, step 1) or light (first 255, step -1) color: see kExtremeReach.
template <typename Bins>
std::optional<std::array<double, 3>> extreme_color(const Bins& bins, int first, int step, std::uint64_t total) {
  const auto clip = std::max<std::uint64_t>(1, total / kClipDivisor);
  int clip_level = -1;
  std::uint64_t cumulative = 0;
  for (int index = first; index >= 0 && index < 256; index += step) {
    cumulative += bins.count[static_cast<std::size_t>(index)];
    if (cumulative >= clip) {
      clip_level = index;
      break;
    }
  }
  if (clip_level < 0) {
    return std::nullopt;
  }
  const auto budget = std::max(clip, total / kExtremeBudgetDivisor);
  std::array<double, 3> sum{};
  double weight_sum = 0.0;
  std::uint64_t used = 0;
  for (int index = first; index >= 0 && index < 256 && used < budget; index += step) {
    const auto past_clip = (index - clip_level) * step;
    if (past_clip > kExtremeReach) {
      break;
    }
    const auto count = bins.count[static_cast<std::size_t>(index)];
    if (count == 0) {
      continue;
    }
    const auto take = std::min(count, budget - used);
    const auto weight = past_clip <= 0 ? 1.0 : kExtremeFalloff / (kExtremeFalloff + static_cast<double>(past_clip));
    const auto share = static_cast<double>(take) / static_cast<double>(count) * weight;
    for (std::size_t channel = 0; channel < 3; ++channel) {
      sum[channel] += static_cast<double>(bins.sum[static_cast<std::size_t>(index)][channel]) * share;
    }
    weight_sum += static_cast<double>(take) * weight;
    used += take;
  }
  if (!(weight_sum > 0.0)) {
    return std::nullopt;
  }
  for (auto& value : sum) {
    value /= weight_sum;
  }
  return sum;
}

}  // namespace

bool AutoColorAnalysis::resolve_points() {
  active_ = {};
  neutral_ = {};
  if (total_ == 0) {
    return false;
  }
  const auto light = extreme_color(by_smallest_channel_, 255, -1, total_);
  const auto dark = extreme_color(by_largest_channel_, 0, 1, total_);
  if (!light.has_value() || !dark.has_value()) {
    return false;
  }

  // A channel takes part when its dark and light colors are at least a level apart; the
  // rest pass through unchanged, as a constant channel does under Auto Tone.
  bool any_active = false;
  for (std::size_t channel = 0; channel < 3; ++channel) {
    active_[channel] = (*light)[channel] - (*dark)[channel] >= 1.0;
    any_active = any_active || active_[channel];
  }
  if (!any_active) {
    return false;
  }

  std::array<std::optional<LevelsRecord>, 3> clips;
  for (std::size_t channel = 0; channel < 3; ++channel) {
    clips[channel] = auto_levels_clip_scan(histograms_[channel], total_);
  }

  // White points: the light color goes neutral, spread about the dark color until every
  // channel reaches its own clip point.
  double white_spread = 1.0;
  for (std::size_t channel = 0; channel < 3; ++channel) {
    if (active_[channel] && clips[channel].has_value()) {
      white_spread = std::max(white_spread, (static_cast<double>(clips[channel]->white_input) - (*dark)[channel]) /
                                                ((*light)[channel] - (*dark)[channel]));
    }
  }
  for (std::size_t channel = 0; channel < 3; ++channel) {
    white_[channel] = (*dark)[channel] + white_spread * ((*light)[channel] - (*dark)[channel]);
  }
  // Black points: the same about the white points.
  double black_spread = 1.0;
  for (std::size_t channel = 0; channel < 3; ++channel) {
    if (active_[channel] && clips[channel].has_value()) {
      black_spread = std::max(black_spread, (white_[channel] - static_cast<double>(clips[channel]->black_input)) /
                                                (white_[channel] - (*dark)[channel]));
    }
  }
  for (std::size_t channel = 0; channel < 3; ++channel) {
    black_[channel] = white_[channel] - black_spread * (white_[channel] - (*dark)[channel]);
  }

  for (std::size_t channel = 0; channel < 3; ++channel) {
    for (int value = 0; value < 256; ++value) {
      const auto normalized =
          active_[channel]
              ? std::clamp((static_cast<double>(value) - black_[channel]) / (white_[channel] - black_[channel]), 0.0,
                           1.0)
              : static_cast<double>(value) / 255.0;
      stretched_[channel][static_cast<std::size_t>(value)] =
          static_cast<std::uint8_t>(std::clamp(std::lround(normalized * 255.0), 0L, 255L));
    }
  }
  return true;
}

void AutoColorAnalysis::add_midtone_sample(const std::uint8_t* rgb) {
  const std::array<int, 3> stretched{stretched_[0][rgb[0]], stretched_[1][rgb[1]], stretched_[2][rgb[2]]};
  const auto largest = std::max({stretched[0], stretched[1], stretched[2]});
  const auto smallest = std::min({stretched[0], stretched[1], stretched[2]});
  const auto off_center = largest + smallest - 255;
  const auto score = (off_center < 0 ? -off_center : off_center) * kNeutralChromaReach +
                     (largest - smallest) * kNeutralLightnessReach;
  if (score >= kNeutralScoreLimit) {
    return;
  }
  const auto bin = static_cast<std::size_t>(score / kNeutralScoreBinWidth);
  ++neutral_.count[bin];
  for (std::size_t channel = 0; channel < 3; ++channel) {
    neutral_.sum[bin][channel] += static_cast<std::uint64_t>(stretched[channel]);
  }
}

std::array<AutoColorAnalysis::ChannelCurve, 3> AutoColorAnalysis::curves() const {
  std::array<ChannelCurve, 3> result{};
  for (std::size_t channel = 0; channel < 3; ++channel) {
    result[channel].active = active_[channel];
    if (active_[channel]) {
      result[channel].black = black_[channel];
      result[channel].white = white_[channel];
    }
  }
  // The snap needs all three channels: a gamma on two of them would tint the third.
  if (!(active_[0] && active_[1] && active_[2])) {
    return result;
  }
  std::uint64_t neutral_pixels = 0;
  for (const auto count : neutral_.count) {
    neutral_pixels += count;
  }
  if (neutral_pixels < std::max<std::uint64_t>(1, total_ / kNeutralMinimumDivisor)) {
    return result;
  }
  const auto neutral =
      leading_mean(neutral_, 0, 1, std::max<std::uint64_t>(1, total_ / kNeutralShareDivisor));
  if (!neutral.has_value()) {
    return result;
  }
  std::array<double, 3> logs{};
  for (std::size_t channel = 0; channel < 3; ++channel) {
    const auto normalized = (*neutral)[channel] / 255.0;
    if (!(normalized > 0.0) || !(normalized < 1.0)) {
      return result;
    }
    logs[channel] = std::log(normalized);
  }
  // Each gamma is log(channel) / log(target); the target whose three gammas multiply
  // to 1 is the geometric mean of the three logs.
  const auto target = -std::cbrt(-logs[0] * logs[1] * logs[2]);
  for (std::size_t channel = 0; channel < 3; ++channel) {
    result[channel].gamma_percent =
        std::clamp(static_cast<int>(std::lround(logs[channel] / target * 100.0)), 10, 999);
  }
  return result;
}

std::array<std::array<std::uint8_t, 256>, 3> AutoColorAnalysis::luts() const {
  const auto resolved = curves();
  std::array<std::array<std::uint8_t, 256>, 3> tables{};
  for (std::size_t channel = 0; channel < 3; ++channel) {
    const auto& curve = resolved[channel];
    if (!curve.active) {
      tables[channel] = auto_levels_identity_lut();
      continue;
    }
    const auto gamma = static_cast<double>(curve.gamma_percent) / 100.0;
    for (int value = 0; value < 256; ++value) {
      const auto normalized =
          std::clamp((static_cast<double>(value) - curve.black) / (curve.white - curve.black), 0.0, 1.0);
      const auto output = levels_gamma_curve(normalized, gamma) * 255.0;
      tables[channel][static_cast<std::size_t>(value)] =
          static_cast<std::uint8_t>(std::clamp(std::lround(static_cast<float>(output)), 0L, 255L));
    }
  }
  return tables;
}

}  // namespace patchy
