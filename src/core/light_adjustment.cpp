#include "core/light_adjustment.hpp"

#include "core/clarity.hpp"
#include "core/light_adjustment_tables.hpp"
#include "core/pixel_depth.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <numeric>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

#if defined(_MSC_VER)
#define PATCHY_LIGHT_INLINE __forceinline
#else
#define PATCHY_LIGHT_INLINE inline __attribute__((always_inline))
#endif

namespace patchy {
namespace {

using namespace light_tables;

constexpr double kLn2 = 0.6931471805599453;

// Linear sRGB (D65) to linear ProPhoto RGB (D50, Bradford), and back.
constexpr std::array<std::array<float, 3>, 3> kToWide{{{0.5293458F, 0.3300728F, 0.1405814F},
                                                       {0.0983366F, 0.8734691F, 0.0281943F},
                                                       {0.0168753F, 0.1176831F, 0.8654416F}}};
constexpr std::array<std::array<float, 3>, 3> kFromWide{{{2.0340134F, -0.7273046F, -0.3067089F},
                                                         {-0.2287163F, 1.2316898F, -0.0029735F},
                                                         {-0.0085604F, -0.1533039F, 1.1618643F}}};
// The mask and the statistics weigh the channels like broadcast luma; the two stages that
// choose a gain by luminance weigh them 1:2:1.
constexpr std::array<float, 3> kMaskWeights{0.30F, 0.59F, 0.11F};
constexpr std::array<float, 3> kGainWeights{0.25F, 0.50F, 0.25F};

std::uint64_t next_serial() noexcept {
  static std::atomic<std::uint64_t> serial{0};
  return serial.fetch_add(1, std::memory_order_relaxed) + 1U;
}

double decode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double encode(double y) {
  y = std::clamp(y, 0.0, 1.0);
  return y <= 0.0031308 ? y * 12.92 : 1.055 * std::pow(y, 1.0 / 2.4) - 0.055;
}

double lerp_table(std::span<const double> x, std::span<const double> y, double at) {
  if (at <= x.front()) {
    return y.front();
  }
  if (at >= x.back()) {
    return y.back();
  }
  const auto upper = static_cast<std::size_t>(std::upper_bound(x.begin(), x.end(), at) - x.begin());
  const auto span = x[upper] - x[upper - 1U];
  const auto t = span > 0.0 ? (at - x[upper - 1U]) / span : 0.0;
  return y[upper - 1U] + (y[upper] - y[upper - 1U]) * t;
}

// The monotone piecewise cubic of Fritsch and Carlson, with their three-point end slopes.
class MonotoneCubic {
public:
  MonotoneCubic(std::span<const double> x, std::span<const double> y)
      : x_(x.begin(), x.end()), y_(y.begin(), y.end()), slope_(x.size(), 0.0) {
    const auto count = x_.size();
    std::vector<double> h(count - 1U);
    std::vector<double> delta(count - 1U);
    for (std::size_t i = 0; i + 1U < count; ++i) {
      h[i] = x_[i + 1U] - x_[i];
      delta[i] = (y_[i + 1U] - y_[i]) / h[i];
    }
    for (std::size_t i = 1; i + 1U < count; ++i) {
      if (delta[i - 1U] * delta[i] > 0.0) {
        const auto w1 = 2.0 * h[i] + h[i - 1U];
        const auto w2 = h[i] + 2.0 * h[i - 1U];
        slope_[i] = (w1 + w2) / (w1 / delta[i - 1U] + w2 / delta[i]);
      }
    }
    const auto end_slope = [](double h0, double h1, double d0, double d1) {
      auto slope = ((2.0 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
      if (slope * d0 <= 0.0) {
        return 0.0;
      }
      if (d0 * d1 <= 0.0 && std::abs(slope) > 3.0 * std::abs(d0)) {
        slope = 3.0 * d0;
      }
      return slope;
    };
    slope_.front() = end_slope(h[0], h[1], delta[0], delta[1]);
    slope_.back() = end_slope(h[count - 2U], h[count - 3U], delta[count - 2U], delta[count - 3U]);
  }

  [[nodiscard]] double operator()(double at) const {
    at = std::clamp(at, x_.front(), x_.back());
    const auto upper = std::min(
        static_cast<std::size_t>(std::upper_bound(x_.begin(), x_.end(), at) - x_.begin()), x_.size() - 1U);
    const auto i = upper - 1U;
    const auto h = x_[upper] - x_[i];
    const auto t = (at - x_[i]) / h;
    const auto u = 1.0 - t;
    return u * u * (1.0 + 2.0 * t) * y_[i] + t * t * (3.0 - 2.0 * t) * y_[upper] +
           h * t * u * (u * slope_[i] - t * slope_[upper]);
  }

private:
  std::vector<double> x_;
  std::vector<double> y_;
  std::vector<double> slope_;
};

// Display gray against log exposure, 4,001 steps.
constexpr std::size_t kToneCount = 4001;
constexpr double kLowestTone = 0.0005;
struct ToneAxis {
  std::vector<double> tone = std::vector<double>(kToneCount);
  std::vector<double> up = std::vector<double>(kToneCount);
  std::vector<double> down = std::vector<double>(kToneCount);
  ToneAxis() {
    const MonotoneCubic upward(kToneLevels, kToneUp);
    const MonotoneCubic downward(kToneLevels, kToneDown);
    for (std::size_t i = 0; i < kToneCount; ++i) {
      tone[i] = i == 0 ? 0.0 : kLowestTone + (1.0 - kLowestTone) * static_cast<double>(i - 1U) / (kToneCount - 2U);
      const auto light = std::log(decode(std::max(tone[i], kLowestTone)));
      const auto nudge = static_cast<double>(i) * 1e-9;  // keeps both strictly rising
      up[i] = light + upward(tone[i]) + nudge;
      down[i] = light + downward(tone[i]) + nudge;
      if (i > 0) {
        up[i] = std::max(up[i], up[i - 1U]);
        down[i] = std::max(down[i], down[i - 1U]);
      }
    }
  }
};
const ToneAxis& tone_axis() {
  static const ToneAxis axis;
  return axis;
}
double level_of_tone(double tone) { return lerp_table(tone_axis().tone, tone_axis().up, tone); }
double tone_of_level(double level) { return lerp_table(tone_axis().up, tone_axis().tone, level); }

// The per-pixel tables. Levels run from -14 to 9 in steps of 1/128; linear light from 2^-20
// to 1 in 128 steps an octave.
constexpr double kLowLevel = -14.0;
constexpr double kLevelSteps = 128.0;
constexpr std::size_t kLevelCount = 2945;  // LightTransfer::kStageSize
constexpr int kOctaves = 20;
constexpr std::size_t kLightCount = static_cast<std::size_t>(kOctaves) * 128U + 1U;
constexpr float kLowestLight = 1.0F / static_cast<float>(1 << kOctaves);
constexpr float kBlackSlope = 12.92F;  // the straight start of the sRGB curve
constexpr double level_at(std::size_t index) { return kLowLevel + static_cast<double>(index) / kLevelSteps; }

struct PixelTables {
  std::array<float, 256> decode8{};
  std::array<float, 4097> decode_fine{};
  // Each by linear light, with its last entry twice: a read at 1 looks one further.
  std::array<float, kLightCount + 1U> level{};    // to log exposure
  std::array<float, kLightCount + 1U> encoded{};  // to display gray, less the gray of kLowestLight
  std::array<float, kLevelCount> light{};    // log exposure to linear light
  std::array<float, kLevelCount> exposure{}; // e^level
  std::array<float, 257> log_mantissa{};
  float lowest_level{0.0F};
  float highest_level{0.0F};
  PixelTables() {
    for (std::size_t i = 0; i < decode8.size(); ++i) {
      decode8[i] = static_cast<float>(decode(static_cast<double>(i) / 255.0));
    }
    for (std::size_t i = 0; i < decode_fine.size(); ++i) {
      decode_fine[i] = static_cast<float>(decode(static_cast<double>(i) / 4096.0));
    }
    const auto lowest_light = decode(kLowestTone);
    const auto lowest = tone_axis().up[1];
    lowest_level = static_cast<float>(lowest);
    highest_level = static_cast<float>(tone_axis().up.back());
    for (std::size_t i = 0; i < kLightCount; ++i) {
      const auto octave = static_cast<int>(i / 128U);
      const auto light_value =
          std::ldexp(1.0 + static_cast<double>(i % 128U) / 128.0, octave - kOctaves);
      level[i] = static_cast<float>(light_value < lowest_light ? lowest + std::log(light_value / lowest_light)
                                                               : level_of_tone(encode(light_value)));
      encoded[i] = static_cast<float>(encode(light_value) - encode(kLowestLight));
    }
    level.back() = level[kLightCount - 1U];
    encoded.back() = encoded[kLightCount - 1U];
    for (std::size_t i = 0; i < kLevelCount; ++i) {
      const auto at = level_at(i);
      // Black, which has the level of kLowestLight, comes back as 0.
      const auto floor = kLowestLight * std::exp(std::min(static_cast<double>(level.front()) - at, 0.0));
      light[i] = static_cast<float>(std::max(
          0.0, (at < lowest ? lowest_light * std::exp(at - lowest) : decode(tone_of_level(at))) - floor));
      exposure[i] = static_cast<float>(std::exp(at));
    }
    for (std::size_t i = 0; i < log_mantissa.size(); ++i) {
      log_mantissa[i] = static_cast<float>(std::log(1.0 + static_cast<double>(i) / 256.0));
    }
  }
};
const PixelTables& pixel_tables() {
  static const PixelTables tables;
  return tables;
}

// The per-pixel reads use 32-bit indices on purpose: a float becomes one in a single
// instruction, a std::size_t takes a branch and several (this halved the time of a render).
// Visual C++ compiles a float comparison to a jump, and where a photograph clips is not
// predictable, so the two instructions are spelled out.
PATCHY_LIGHT_INLINE float larger(float a, float b) noexcept {
#if defined(_M_X64) || defined(__SSE2__)
  return _mm_cvtss_f32(_mm_max_ss(_mm_set_ss(a), _mm_set_ss(b)));
#else
  return a > b ? a : b;
#endif
}
PATCHY_LIGHT_INLINE float smaller(float a, float b) noexcept {
#if defined(_M_X64) || defined(__SSE2__)
  return _mm_cvtss_f32(_mm_min_ss(_mm_set_ss(a), _mm_set_ss(b)));
#else
  return a < b ? a : b;
#endif
}
PATCHY_LIGHT_INLINE float held(float value, float lowest, float highest) noexcept {
  return smaller(larger(value, lowest), highest);
}
// Table value at `position` counted in entries, 0 to Count - 1.
template <std::size_t Count>
PATCHY_LIGHT_INLINE float at_position(const std::array<float, Count>& values, float position) noexcept {
  const auto index = std::min(static_cast<std::int32_t>(position), static_cast<std::int32_t>(Count) - 2);
  const auto* value = values.data() + index;
  return value[0] + (value[1] - value[0]) * (position - static_cast<float>(index));
}
template <std::size_t Count>
PATCHY_LIGHT_INLINE float at_level(const std::array<float, Count>& values, float level) noexcept {
  return at_position(values, held((level - static_cast<float>(kLowLevel)) * static_cast<float>(kLevelSteps), 0.0F,
                                  static_cast<float>(Count - 1U)));
}
PATCHY_LIGHT_INLINE float at_light(const std::array<float, kLightCount + 1U>& values, float light) noexcept {
  const auto bits = std::bit_cast<std::uint32_t>(held(light, kLowestLight, 1.0F));
  constexpr std::uint32_t kBase = static_cast<std::uint32_t>(127 - kOctaves) << 7U;
  const auto* value = values.data() + ((bits >> 16U) - kBase);
  return value[0] + (value[1] - value[0]) * (static_cast<float>(static_cast<std::int32_t>(bits & 0xFFFFU)) / 65536.0F);
}
PATCHY_LIGHT_INLINE float log_of(const PixelTables& tables, float value) noexcept {
  const auto bits = std::bit_cast<std::uint32_t>(value);
  const auto exponent = static_cast<int>(bits >> 23U) - 127;
  const auto* value_at = tables.log_mantissa.data() + ((bits >> 15U) & 0xFFU);
  const auto t = static_cast<float>(static_cast<std::int32_t>(bits & 0x7FFFU)) / 32768.0F;
  return static_cast<float>(exponent) * static_cast<float>(kLn2) + value_at[0] + (value_at[1] - value_at[0]) * t;
}
PATCHY_LIGHT_INLINE float decode_fine(const PixelTables& tables, float value) noexcept {
  return at_position(tables.decode_fine, held(value, 0.0F, 1.0F) * 4096.0F);
}
// Display gray of linear light. Without a branch: colors outside sRGB, which end at 0, lie
// scattered over a photograph.
PATCHY_LIGHT_INLINE float encode_fine(const PixelTables& tables, float light) noexcept {
  return at_light(tables.encoded, light) + held(light, 0.0F, kLowestLight) * kBlackSlope;
}

// A color's largest and smallest wide-gamut channel as log exposures, and where each channel
// sits between them in linear light: 1 for the largest, 0 for the smallest. Only the two ends
// move.
struct Ends {
  float high;
  float low;
  float red;
  float green;
  float blue;
};
// Three colors side by side, as plain numbers: an array written by element and read whole costs
// a pixel more than all its table reads.
struct Linear {
  float red;
  float green;
  float blue;
};
PATCHY_LIGHT_INLINE float weigh(const std::array<float, 3>& weights, float red, float green, float blue) noexcept {
  return weights[0] * red + weights[1] * green + weights[2] * blue;
}
PATCHY_LIGHT_INLINE Ends split_color(const PixelTables& tables, Linear linear) noexcept {
  const auto red = held(weigh(kToWide[0], linear.red, linear.green, linear.blue), 0.0F, 1.0F);
  const auto green = held(weigh(kToWide[1], linear.red, linear.green, linear.blue), 0.0F, 1.0F);
  const auto blue = held(weigh(kToWide[2], linear.red, linear.green, linear.blue), 0.0F, 1.0F);
  const auto high = larger(larger(red, green), blue);
  const auto low = smaller(smaller(red, green), blue);
  const auto span = high - low;
  const auto scale = span > 1e-7F ? 1.0F / span : 0.0F;
  return {at_light(tables.level, high), at_light(tables.level, low), (red - low) * scale, (green - low) * scale,
          (blue - low) * scale};
}
// `share`: the weighed place of the color's channels between its two ends.
PATCHY_LIGHT_INLINE float luminance_level(const PixelTables& tables, float high_level, float low_level,
                                          float share) noexcept {
  const auto high = at_level(tables.exposure, high_level);
  const auto low = at_level(tables.exposure, low_level);
  return log_of(tables, held(low + share * (high - low), 1e-9F, 1e9F));
}

// Where a fraction of a distribution lies: `share` over positions that rise.
double percentile(std::span<const double> share, std::span<const double> position, double fraction) {
  double before = 0.0;
  for (std::size_t i = 0; i < share.size(); ++i) {
    const auto after = before + share[i];
    if (after >= fraction) {
      if (i == 0) {
        return position[0];
      }
      return share[i] > 0.0 ? position[i - 1U] + (position[i] - position[i - 1U]) * (fraction - before) / share[i]
                            : position[i];
    }
    before = after;
  }
  return position.back();
}

double soft_ramp(double x, double width) {
  const auto t = x / width;
  return width * (t > 30.0 ? t : std::log1p(std::exp(t)));
}

// A value between the ends of the picture's darkest and lightest tones (kDarkEnds, kLightEnds).
double between_ends(std::span<const double> table, double dark, double light) {
  dark = std::clamp(dark, 0.0, kDarkEnds.back());
  light = std::clamp(light, kLightEnds.front(), 1.0);
  const auto place = [](std::span<const double> axis, double at) {
    const auto upper = std::clamp<std::size_t>(
        static_cast<std::size_t>(std::lower_bound(axis.begin(), axis.end(), at) - axis.begin()), 1U, axis.size() - 1U);
    return std::pair{upper - 1U, (at - axis[upper - 1U]) / (axis[upper] - axis[upper - 1U])};
  };
  const auto [i, f] = place(kDarkEnds, dark);
  const auto [j, g] = place(kLightEnds, light);
  const auto columns = kLightEnds.size();
  const auto at = [&](std::size_t row, std::size_t column) { return table[row * columns + column]; };
  return (at(i, j) * (1.0 - g) + at(i, j + 1U) * g) * (1.0 - f) + (at(i + 1U, j) * (1.0 - g) + at(i + 1U, j + 1U) * g) * f;
}
// The ends of an even ramp with these two percentiles (`q` and 1 - q).
std::pair<double, double> ramp_ends(double low, double high, double q) {
  return {(low * (1.0 - q) - q * high) / (1.0 - 2.0 * q), (high * (1.0 - q) - q * low) / (1.0 - 2.0 * q)};
}
MonotoneCubic shape_for_clip(double clip, std::span<const double> clips, std::span<const double> shapes) {
  clip = std::clamp(clip, clips.front(), clips.back());
  const auto upper = std::clamp<std::size_t>(
      static_cast<std::size_t>(std::lower_bound(clips.begin(), clips.end(), clip) - clips.begin()), 1U, clips.size() - 1U);
  const auto t = (clip - clips[upper - 1U]) / (clips[upper] - clips[upper - 1U]);
  const auto columns = kShapeLevels.size();
  std::vector<double> row(columns);
  for (std::size_t c = 0; c < columns; ++c) {
    row[c] = shapes[(upper - 1U) * columns + c] * (1.0 - t) + shapes[upper * columns + c] * t;
  }
  return {kShapeLevels, row};
}

using LevelCurve = std::function<double(double)>;

LevelCurve exposure_curve(double stops) {
  // Two measured tone curves, one for a lift and one for a cut, cross over between 1 and 2
  // stops down.
  const auto share = std::clamp(-stops - 1.0, 0.0, 1.0);
  const auto& axis = tone_axis();
  std::vector<double> levels(kToneCount);
  for (std::size_t i = 0; i < kToneCount; ++i) {
    levels[i] = (1.0 - share) * axis.up[i] + share * axis.down[i];
  }
  return [levels = std::move(levels), stops, &axis](double level) {
    const auto moved = lerp_table(axis.tone, levels, tone_of_level(level)) + stops * kLn2;
    return level_of_tone(lerp_table(levels, axis.tone, moved));
  };
}

LevelCurve whites_curve(double amount, std::span<const double> share, std::span<const double> levels) {
  const auto low = tone_of_level(percentile(share, levels, 0.01));
  const auto high = tone_of_level(percentile(share, levels, 0.99));
  double reach = std::max(0.2, high);
  if (high >= 0.3) {
    const auto [dark, light] = ramp_ends(low, high, 0.01);
    reach = between_ends(kWhiteReach, dark, light);
  }
  // A picture whose lightest tones are already clipped keeps a little more of its range.
  const auto clipped = std::clamp((high - 0.985) / 0.015, 0.0, 1.0);
  const auto strength = lerp_table(kReachLevels, kReachStrength, reach) *
                        std::pow(amount, lerp_table(kReachLevels, kReachPower, reach)) * (1.0 - 0.29 * clipped);
  const auto clip = encode(std::exp(-strength));
  return [clip, shape = shape_for_clip(clip, kWhiteClips, kWhiteShapes)](double level) {
    return level_of_tone(shape(std::clamp(tone_of_level(level) / clip, 0.0, 1.0)));
  };
}

LevelCurve blacks_curve(double amount, std::span<const double> share, std::span<const double> levels) {
  const auto low = tone_of_level(percentile(share, levels, 0.001));
  const auto high = tone_of_level(percentile(share, levels, 0.99));
  const auto [dark, light] = ramp_ends(low, high, 0.001);
  const auto picture = between_ends(kBlackReach, dark, light);
  double strength = kBlackStrength[0] + 1.3 * std::log(amount / kBlackSliders[0]);
  if (amount > kBlackSliders[0]) {
    std::array<double, kBlackSliders.size()> sliders{};
    std::transform(kBlackSliders.begin(), kBlackSliders.end(), sliders.begin(), [](double s) { return std::log(s); });
    strength = lerp_table(sliders, kBlackStrength, std::log(amount));
  }
  const auto clip = std::min(0.75, encode(std::exp(strength + amount * picture)));
  return [clip, shape = shape_for_clip(clip, kBlackClips, kBlackShapes)](double level) {
    const auto tone = tone_of_level(level);
    return tone <= clip ? kLowLevel : level_of_tone(shape(std::clamp((tone - clip) / (1.0 - clip), 0.0, 1.0)));
  };
}

// a P(u) + a^2 Q(u), the two halves of `values`.
LevelCurve slider_polynomial(std::span<const double> at, std::span<const double> values, double amount) {
  return [linear = MonotoneCubic(at, values.first(at.size())), square = MonotoneCubic(at, values.last(at.size())),
          amount](double u) { return amount * linear(u) + amount * amount * square(u); };
}

// The gray level from which only kContrastTop counts.
constexpr double kContrastTopFull = 0.92;

LevelCurve contrast_curve(double amount, std::span<const double> share, std::span<const double> levels) {
  // The pivot follows the picture's key: where its mean sits between its darkest and lightest
  // tones (Reinhard et al.'s key, on a scale of our own).
  const MonotoneCubic scale(kKeyLevels, kKeyScale);
  double mean = 0.0;
  for (std::size_t i = 0; i < share.size(); ++i) {
    if (share[i] > 0.0) {
      mean += share[i] * scale(tone_of_level(levels[i]));
    }
  }
  const auto low = scale(tone_of_level(percentile(share, levels, 0.001)));
  const auto high = scale(tone_of_level(percentile(share, levels, 0.999)));
  const auto key = (mean - low) / (high - low + 1e-6);
  const auto pivot = kPivot[0] + key * (kPivot[1] + key * (kPivot[2] + key * kPivot[3]));
  const auto size = std::abs(amount);
  auto shift = slider_polynomial(
      kContrastDistance, amount > 0.0 ? std::span<const double>(kContrastUp) : kContrastDown, size);
  auto room = slider_polynomial(
      kContrastTop, amount > 0.0 ? std::span<const double>(kContrastTopUp) : kContrastTopDown, size);
  return [shift = std::move(shift), room = std::move(room), pivot](double level) {
    const auto moved = level + shift(level - pivot);
    const auto tone = tone_of_level(level);
    const auto t = std::clamp((tone - kContrastTop.front()) / (kContrastTopFull - kContrastTop.front()), 0.0, 1.0);
    if (t <= 0.0) {
      return moved;
    }
    const auto top = 1.0 - (1.0 - tone) * (1.0 + room(tone));
    return level_of_tone(std::lerp(tone_of_level(moved), top, t * t * (3.0 - 2.0 * t)));
  };
}

constexpr double kMaskLow = -6.0;
constexpr double kMaskStep = 0.05;
constexpr std::size_t kMaskCount = 210;
constexpr double detail_level(std::size_t index) { return -5.95 + 0.1 * static_cast<double>(index); }

// The change of level against the mask for Highlights and Shadows (-1 to 1 each).
std::array<double, kMaskCount> mask_curve(double highlights, double shadows, const LightPicture::Statistics& s) {
  std::array<double, 8> h_terms{};
  const auto& hk = kHighlights;
  const auto h_knee = hk[0] + hk[1] * (s.mean_tone - kHighlightsMeans[0]) + hk[2] * (s.mean_light - kHighlightsMeans[1]);
  double above = 0.0;
  double up = 0.0;
  double down = 0.0;
  for (std::size_t i = 0; i < s.detail.size(); ++i) {
    const auto d = detail_level(i) - h_knee;
    const auto rise = soft_ramp(d, 0.15);
    above += s.detail[i] / (1.0 + std::exp(-d / 0.15));
    up += s.detail[i] * rise;
    down += s.detail[i] * (rise - d);
  }
  h_terms = {1.0, up, down, up / (above + 0.03), down / (1.0 - above + 0.03), h_knee, s.plain[4] - h_knee,
             h_knee - s.plain[0]};
  const auto weigh = [](std::span<const double> terms, std::span<const double> weights, double low, double high) {
    return std::exp(std::clamp(std::inner_product(terms.begin(), terms.end(), weights.begin(), 0.0), low, high));
  };
  const std::span<const double> h_numbers(kHighlights);
  const auto h_slope = weigh(h_terms, h_numbers.subspan(3, 8), -3.0, 0.5);
  const auto h_base = weigh(h_terms, h_numbers.subspan(11, 8), -3.0, 0.5);

  const auto& sk = kShadows;
  const auto s_knee = sk[0] + sk[1] * (s.mean_tone - kShadowsKneeMeans[0]) + sk[2] * (s.mean_light - kShadowsKneeMeans[1]) +
                      sk[3] * (s.mean_detail - kShadowsKneeMeans[2]);
  const auto limit = [](double x) { return std::clamp(x, -3.0, 3.0); };
  std::array<double, 10> s_terms{1.0};
  for (std::size_t i = 0; i < 5U; ++i) {
    s_terms[1U + i] = limit((s.plain[i] - kShadowsMeans[i]) / kShadowsSpreads[i]);
  }
  s_terms[6] = limit((s.edge_amount - kShadowsMeans[10]) / kShadowsSpreads[5]);
  for (std::size_t i = 1; i < 4U; ++i) {
    s_terms[6U + i] = limit((s.edges[i] - s.plain[i] - (kShadowsMeans[5U + i] - kShadowsMeans[i])) / kShadowsEdgeSpreads[i]);
  }
  const std::span<const double> s_numbers(kShadows);
  const auto s_slope = weigh(s_terms, s_numbers.subspan(4, 10), -3.5, 0.7);
  const auto s_base = weigh(s_terms, s_numbers.subspan(14, 10), -3.5, 0.7);
  const auto s_width = sk[24];
  const auto s_reach = sk[25];
  const auto s_deep = sk[26];

  // How much of each curve is used. With both sliders set, two that darken or two that
  // brighten strengthen each other and two that pull apart weaken each other.
  auto h_amount = -highlights * (highlights > 0.0 ? 1.09 : 1.0);
  auto s_amount = shadows * (shadows < 0.0 ? 1.02 : 1.0);
  if (highlights != 0.0 && shadows != 0.0) {
    const bool apart = h_amount * s_amount > 0.0;
    const auto on_h = apart ? 0.19 : h_amount > 0.0 ? 0.52 : 0.73;
    const auto on_s = apart ? 0.11 : h_amount > 0.0 ? 0.50 : 0.28;
    h_amount -= on_h * shadows * std::min(1.0, 4.0 * std::abs(highlights));
    s_amount += on_s * highlights * std::min(1.0, 4.0 * std::abs(shadows));
  }
  std::array<double, kMaskCount> curve{};
  for (std::size_t i = 0; i < kMaskCount; ++i) {
    const auto mask = kMaskLow + kMaskStep * static_cast<double>(i);
    const auto h = h_slope * soft_ramp(mask - h_knee, hk[19]) +
                   h_base * 0.4 * std::pow(std::clamp((mask + 4.0) / 4.5, 0.0, 1.15), 0.6);
    const auto dark = soft_ramp(s_knee - mask, s_width);
    const auto lift = s_slope * s_reach * (1.0 - std::exp(-dark / s_reach)) +
                      s_base * 0.5 * std::clamp((3.2 - mask) / 2.9, 0.0, 1.0) + s_deep * std::max(0.0, -mask - 3.0);
    curve[i] = -h_amount * h + s_amount * lift;
  }
  return curve;
}

// Sums over any rectangle of cells in four reads.
class CellSums {
public:
  CellSums(std::int32_t columns, std::int32_t rows)
      : columns_(columns), rows_(rows),
        sums_((static_cast<std::size_t>(columns) + 1U) * (static_cast<std::size_t>(rows) + 1U), 0) {}
  template <typename Value>
  void fill(Value&& value) {
    for (std::int32_t y = 0; y < rows_; ++y) {
      std::int64_t line = 0;
      for (std::int32_t x = 0; x < columns_; ++x) {
        line += value(static_cast<std::size_t>(y) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(x));
        sums_[index(x + 1, y + 1)] = sums_[index(x + 1, y)] + line;
      }
    }
  }
  [[nodiscard]] std::int64_t around(std::int32_t x, std::int32_t y, std::int32_t radius) const {
    const auto left = std::max(0, x - radius);
    const auto top = std::max(0, y - radius);
    const auto right = std::min(columns_, x + radius + 1);
    const auto bottom = std::min(rows_, y + radius + 1);
    return sums_[index(right, bottom)] - sums_[index(left, bottom)] - sums_[index(right, top)] + sums_[index(left, top)];
  }
  // How many cells that rectangle has.
  [[nodiscard]] double cells_around(std::int32_t x, std::int32_t y, std::int32_t radius) const {
    return static_cast<double>(std::min(columns_, x + radius + 1) - std::max(0, x - radius)) *
           static_cast<double>(std::min(rows_, y + radius + 1) - std::max(0, y - radius));
  }

private:
  [[nodiscard]] std::size_t index(std::int32_t x, std::int32_t y) const {
    return static_cast<std::size_t>(y) * (static_cast<std::size_t>(columns_) + 1U) + static_cast<std::size_t>(x);
  }
  std::int32_t columns_;
  std::int32_t rows_;
  std::vector<std::int64_t> sums_;
};

constexpr double kLevelUnit = 4096.0;
constexpr double kLineUnit = 1048576.0;

}  // namespace

LightGrid::LightGrid(std::int32_t picture_width, std::int32_t picture_height) noexcept
    : width(std::max(1, picture_width)), height(std::max(1, picture_height)),
      cell((std::max(width, height) + kCells - 1) / kCells), step(std::max(1, cell / 4)),
      columns((width + cell - 1) / cell), rows((height + cell - 1) / cell) {}

LightPictureBuilder::LightPictureBuilder(std::int32_t width, std::int32_t height, std::int32_t canvas_side)
    : grid_(width, height), canvas_side_(canvas_side > 0 ? canvas_side : std::max(grid_.width, grid_.height)),
      cells_(static_cast<std::size_t>(grid_.columns) * static_cast<std::size_t>(grid_.rows)) {}

void LightPictureBuilder::add(std::int32_t x, std::int32_t y, const std::array<float, 3>& color, float alpha) noexcept {
  // Nearest whole number of a value of either sign, in two instructions (std::lround is a call).
  const auto whole = [](float value) { return static_cast<std::int32_t>(value < 0.0F ? value - 0.5F : value + 0.5F); };
  const auto weight = static_cast<std::int64_t>(whole(held(alpha, 0.0F, 1.0F) * 255.0F));
  if (weight <= 0 || x < 0 || y < 0 || x >= grid_.width || y >= grid_.height) {
    return;
  }
  const auto& tables = pixel_tables();
  const auto ends = split_color(
      tables, {decode_fine(tables, color[0]), decode_fine(tables, color[1]), decode_fine(tables, color[2])});
  const auto level =
      held(luminance_level(tables, ends.high, ends.low, weigh(kMaskWeights, ends.red, ends.green, ends.blue)),
           tables.lowest_level, tables.highest_level);
  const auto tone = encode_fine(tables, at_level(tables.light, level));
  const auto luma = 0.299F * held(color[0], 0.0F, 1.0F) + 0.587F * held(color[1], 0.0F, 1.0F) +
                    0.114F * held(color[2], 0.0F, 1.0F);
  const auto fixed_level = static_cast<std::int64_t>(whole(level * static_cast<float>(kLevelUnit)));
  auto& cell = cells_[static_cast<std::size_t>(y / grid_.cell) * static_cast<std::size_t>(grid_.columns) +
                      static_cast<std::size_t>(x / grid_.cell)];
  cell.weight += weight;
  cell.tone += weight * whole(tone * 65535.0F);
  cell.luma += weight * whole(luma * 65535.0F);
  cell.level += weight * fixed_level;
  cell.level_squared += weight * fixed_level * fixed_level;
  cell.light += weight * whole(decode_fine(tables, luma) * static_cast<float>(kClarityLightUnit));
}

std::shared_ptr<const LightPicture> LightPictureBuilder::finish() const {
  return std::make_shared<const LightPicture>(*this);
}

LightPicture::LightPicture(const LightPictureBuilder& builder) : serial_(next_serial()), grid_(builder.grid_) {
  const auto& cells = builder.cells_;
  const auto count = cells.size();
  std::vector<ClarityCell> light(count);
  std::transform(cells.begin(), cells.end(), light.begin(),
                 [](const auto& cell) { return ClarityCell{cell.weight, cell.light}; });
  surround_ = clarity_surround(grid_, builder.canvas_side_, light);
  mask_.resize(count);
  std::int64_t total = 0;
  std::int64_t total_level = 0;
  for (const auto& cell : cells) {
    total += cell.weight;
    total_level += cell.level;
  }
  if (total == 0) {
    // Nothing under the layer: an even middle gray, so every table still has a picture to read.
    statistics_.tones[kTones / 2U] = 1.0;
    statistics_.luma[kTones / 2U] = 1.0;
    statistics_.detail[60] = 1.0;
    statistics_.mean_tone = statistics_.mean_light = statistics_.mean_detail = level_of_tone(0.5);
    statistics_.plain.fill(statistics_.mean_tone);
    statistics_.edges = statistics_.plain;
    statistics_.edge_amount = std::log(0.0011);
    return;
  }

  // The statistics. Every cell counts by how much of it is there.
  const auto share_unit = 1.0 / static_cast<double>(total);
  std::vector<double> tones(count, 0.0);
  std::vector<double> levels(count, 0.0);
  std::vector<double> edges(count, 0.0);
  double mean_tone = 0.0;
  double mean_light = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const auto& cell = cells[i];
    if (cell.weight == 0) {
      continue;
    }
    const auto share = static_cast<double>(cell.weight) * share_unit;
    const auto tone = static_cast<double>(cell.tone) / static_cast<double>(cell.weight) / 65535.0;
    const auto luma = static_cast<double>(cell.luma) / static_cast<double>(cell.weight) / 65535.0;
    const auto bin = [](double value) { return std::min(kTones - 1U, static_cast<std::size_t>(value * kTones)); };
    statistics_.tones[bin(tone)] += share;
    statistics_.luma[bin(luma)] += share;
    tones[i] = tone;
    levels[i] = std::clamp(level_of_tone(std::clamp(tone, 0.004, 0.9985)), -5.9, 4.3);
    mean_tone += share * tone;
    mean_light += share * decode(tone);
  }
  // An edge is the step of tone to the neighboring cells, capped so one hard border does not
  // outweigh the rest of the picture.
  const auto columns = grid_.columns;
  const auto rows = grid_.rows;
  const auto per_cell = static_cast<double>(std::max(columns, rows)) / 233.0;
  double edge_sum = 0.0;
  double edge_tone = 0.0;
  for (std::int32_t y = 0; y < rows; ++y) {
    for (std::int32_t x = 0; x < columns; ++x) {
      const auto here = static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x);
      if (cells[here].weight == 0) {
        continue;
      }
      const auto step = [&](bool has_before, std::size_t before, bool has_after, std::size_t after) {
        has_before = has_before && cells[before].weight != 0;
        has_after = has_after && cells[after].weight != 0;
        const auto distance = static_cast<int>(has_before) + static_cast<int>(has_after);
        return distance == 0 ? 0.0
                             : ((has_after ? tones[after] : tones[here]) - (has_before ? tones[before] : tones[here])) /
                                   distance;
      };
      const auto across = step(x > 0, here - 1U, x + 1 < columns, here + 1U);
      const auto down = step(y > 0, here - static_cast<std::size_t>(columns), y + 1 < rows,
                             here + static_cast<std::size_t>(columns));
      const auto edge = (std::min(std::sqrt(across * across + down * down) * per_cell, 0.03) + 1e-4) *
                        static_cast<double>(cells[here].weight) * share_unit;
      edges[here] = edge;
      edge_sum += edge;
      edge_tone += edge * tones[here];
      const auto level_bin = std::clamp(static_cast<int>((levels[here] + 6.0) / 0.1), 0, static_cast<int>(kLevels) - 1);
      statistics_.detail[static_cast<std::size_t>(level_bin)] += edge;
    }
  }
  for (auto& value : statistics_.detail) {
    value /= edge_sum;
  }
  statistics_.mean_tone = level_of_tone(mean_tone);
  statistics_.mean_light = level_of_tone(encode(mean_light));
  statistics_.mean_detail = level_of_tone(edge_tone / edge_sum);
  statistics_.edge_amount = std::log(edge_sum + 0.001);
  std::vector<std::uint32_t> order;
  order.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    if (cells[i].weight != 0) {
      order.push_back(static_cast<std::uint32_t>(i));
    }
  }
  std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return levels[a] < levels[b]; });
  const auto percentiles = [&](auto&& weight, std::array<double, 5>& out) {
    constexpr std::array<double, 5> kFractions{0.01, 0.15, 0.50, 0.85, 0.99};
    double sum = 0.0;
    for (const auto i : order) {
      sum += weight(i);
    }
    std::size_t next = 0;
    double before = 0.0;
    double before_level = levels[order.front()];
    for (const auto i : order) {
      const auto after = before + weight(i);
      while (next < 5U && after >= kFractions[next] * sum) {
        const auto t = after > before ? (kFractions[next] * sum - before) / (after - before) : 1.0;
        out[next++] = before_level + (levels[i] - before_level) * t;
      }
      before = after;
      before_level = levels[i];
    }
    while (next < 5U) {
      out[next++] = before_level;
    }
  };
  percentiles([&](std::uint32_t i) { return static_cast<double>(cells[i].weight); }, statistics_.plain);
  percentiles([&](std::uint32_t i) { return edges[i]; }, statistics_.edges);

  // The mask: He, Sun and Tang's guided filter of the log luminance with itself as the guide,
  // at one scale. Over each window the picture is fitted with a straight line, flat where it
  // is even and the picture itself across a strong edge; the lines are averaged over the same
  // window and read at each pixel. Reach: 3 % of the longer side.
  // Every cell counts the same in every window, with no weight or confidence of its own
  // (docs/legal-constraints-adjustments.md): one with nothing in it takes the picture's mean.
  const auto radius = std::max(1, static_cast<int>(std::lround(0.03 * std::max(grid_.width, grid_.height) / grid_.cell)));
  constexpr double kMeanUnit = kLevelUnit * 16.0;
  const auto whole_mean = static_cast<double>(total_level) * share_unit / kLevelUnit;
  CellSums level_sums(columns, rows);
  CellSums square_sums(columns, rows);
  level_sums.fill([&](std::size_t i) {
    const auto& cell = cells[i];
    return std::llround((cell.weight != 0 ? static_cast<double>(cell.level) / static_cast<double>(cell.weight) / kLevelUnit
                                          : whole_mean) * kMeanUnit);
  });
  square_sums.fill([&](std::size_t i) {
    const auto& cell = cells[i];
    return std::llround(cell.weight != 0 ? static_cast<double>(cell.level_squared) / static_cast<double>(cell.weight)
                                         : whole_mean * whole_mean * kLevelUnit * kLevelUnit);
  });
  std::vector<std::int64_t> slopes(count, 0);
  std::vector<std::int64_t> offsets(count, 0);
  for (std::int32_t y = 0; y < rows; ++y) {
    for (std::int32_t x = 0; x < columns; ++x) {
      const auto here = static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x);
      const auto window = level_sums.cells_around(x, y, radius);
      const auto mean = static_cast<double>(level_sums.around(x, y, radius)) / window / kMeanUnit;
      const auto variance = std::max(
          0.0, static_cast<double>(square_sums.around(x, y, radius)) / window / (kLevelUnit * kLevelUnit) - mean * mean);
      const auto slope = variance / (variance + 0.5);
      slopes[here] = std::llround(slope * kLineUnit);
      offsets[here] = std::llround(mean * (1.0 - slope) * kLineUnit);
    }
  }
  CellSums slope_sums(columns, rows);
  CellSums offset_sums(columns, rows);
  slope_sums.fill([&](std::size_t i) { return slopes[i]; });
  offset_sums.fill([&](std::size_t i) { return offsets[i]; });
  for (std::int32_t y = 0; y < rows; ++y) {
    for (std::int32_t x = 0; x < columns; ++x) {
      const auto window = slope_sums.cells_around(x, y, radius);
      mask_[static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x)] = {
          static_cast<float>(static_cast<double>(slope_sums.around(x, y, radius)) / window / kLineUnit),
          static_cast<float>(static_cast<double>(offset_sums.around(x, y, radius)) / window / kLineUnit)};
    }
  }
}

void LightPicture::read_row(const std::vector<LightMaskAt>& values, double x0, double step, double y,
                            std::span<LightMaskAt> out) const {
  if (values.empty()) {
    std::fill(out.begin(), out.end(), LightMaskAt{});
    return;
  }
  const auto columns = static_cast<std::size_t>(grid_.columns);
  const auto cell = static_cast<double>(grid_.cell);
  const auto place = [cell](double position, std::int32_t cells) {
    const auto at = std::clamp(position / cell - 0.5, 0.0, static_cast<double>(cells - 1));
    const auto index = std::min(static_cast<std::int32_t>(at), std::max(0, cells - 2));
    return std::pair{static_cast<std::size_t>(index), static_cast<float>(at - index)};
  };
  const auto [row, down] = place(y, grid_.rows);
  const auto* upper = values.data() + row * columns;
  const auto* lower = grid_.rows > 1 ? upper + columns : upper;
  const auto blend = [](LightMaskAt a, LightMaskAt b, float t) {
    return LightMaskAt{a.slope + (b.slope - a.slope) * t, a.offset + (b.offset - a.offset) * t};
  };
  // Runs of pixels between the same two cell centers, so the inner loop has no lookups.
  for (std::size_t i = 0; i < out.size();) {
    const auto position = x0 + step * static_cast<double>(i);
    const auto column = place(position, grid_.columns).first;
    const auto next = std::min(column + 1U, columns - 1U);
    const auto left = blend(upper[column], lower[column], down);
    const auto right = blend(upper[next], lower[next], down);
    // The run ends at the next center; past the last one it takes the rest of the row.
    const auto center = (static_cast<double>(column) + 1.5) * cell;
    const auto remaining = static_cast<double>(out.size() - i);
    const auto count = next == columns - 1U
                           ? out.size() - i
                           : static_cast<std::size_t>(std::clamp(std::ceil((center - position) / step), 1.0, remaining));
    const LightMaskAt rise{right.slope - left.slope, right.offset - left.offset};
    const auto start = (static_cast<double>(column) + 0.5) * cell;
    const auto inverse = 1.0 / cell;
    for (const auto end = i + count; i < end; ++i) {
      const auto across = held(static_cast<float>((x0 + step * static_cast<double>(static_cast<std::int32_t>(i)) - start) * inverse),
                               0.0F, 1.0F);
      out[i] = {left.slope + rise.slope * across, left.offset + rise.offset * across};
    }
  }
}

bool operator==(const LightPicture& left, const LightPicture& right) noexcept {
  const auto same = [](const std::vector<LightMaskAt>& a, const std::vector<LightMaskAt>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](LightMaskAt one, LightMaskAt two) { return one.slope == two.slope && one.offset == two.offset; });
  };
  return left.grid_.width == right.grid_.width && left.grid_.height == right.grid_.height &&
         left.statistics_ == right.statistics_ && same(left.mask_, right.mask_) && same(left.surround_, right.surround_);
}

bool light_reads_picture(const LightAdjustment& settings) noexcept {
  return settings.contrast != 0 || settings.highlights != 0 || settings.shadows != 0 || settings.whites > 0 ||
         settings.blacks < 0;
}

LightTransfer::LightTransfer(const LightAdjustment& requested, const LightPicture* picture) {
  static_assert(kStageSize == kLevelCount && kMaskCount == 210);
  const auto settings = clamp_light(requested);
  // The tones of the picture as they stand before each stage, which the next one reads.
  std::vector<double> tones(LightPicture::kTones);
  for (std::size_t i = 0; i < tones.size(); ++i) {
    tones[i] = level_of_tone((static_cast<double>(i) + 0.5) / LightPicture::kTones);
  }
  const auto add = [&](bool gain, const LevelCurve& curve) {
    for (auto& tone : tones) {
      tone = gain ? tone + curve(tone) : curve(tone);
    }
    const auto keep = [](double level) { return static_cast<float>(std::clamp(level, kLowLevel, level_at(kLevelCount - 1U))); };
    if (!gain && !stages_.empty() && !stages_.back().gain) {
      for (auto& value : stages_.back().values) {
        value = keep(curve(value));
      }
    } else {
      auto& stage = stages_.emplace_back();
      stage.gain = gain;
      for (std::size_t i = 0; i < kStageSize; ++i) {
        stage.values[i] = keep(curve(level_at(i)));
      }
    }
    if (!gain) {
      // A curve never lets a lighter level end below a darker one.
      auto& values = stages_.back().values;
      std::partial_sum(values.begin(), values.end(), values.begin(), [](float below, float value) { return std::max(below, value); });
    }
  };
  const auto stops = static_cast<double>(settings.exposure_hundredths) / 100.0;
  const auto share = [](int slider) { return static_cast<double>(slider) / 100.0; };
  if (picture != nullptr && (settings.highlights != 0 || settings.shadows != 0)) {
    uses_mask_ = true;
    const auto curve = mask_curve(share(settings.highlights), share(settings.shadows), picture->statistics());
    std::transform(curve.begin(), curve.end(), mask_gain_.begin(), [](double value) { return static_cast<float>(value); });
    for (auto& tone : tones) {
      const auto at = std::clamp((tone - kMaskLow) / kMaskStep, 0.0, static_cast<double>(kMaskCount - 1U));
      const auto index = std::min(static_cast<std::size_t>(at), kMaskCount - 2U);
      tone += curve[index] + (curve[index + 1U] - curve[index]) * (at - static_cast<double>(index));
    }
  }
  if (stops > 0.0) {
    add(false, exposure_curve(stops));
  }
  if (settings.whites > 0 && picture != nullptr) {
    add(false, whites_curve(share(settings.whites), picture->statistics().luma, tones));
  } else if (settings.whites < 0) {
    add(true, slider_polynomial(kGainLevels, kWhitesDown, share(-settings.whites)));
  }
  if (settings.blacks > 0) {
    add(true, slider_polynomial(kGainLevels, kBlacksUp, share(settings.blacks)));
  } else if (settings.blacks < 0 && picture != nullptr) {
    add(false, blacks_curve(share(-settings.blacks), picture->statistics().luma, tones));
  }
  if (stops < 0.0) {
    add(false, exposure_curve(stops));
  }
  if (settings.contrast != 0 && picture != nullptr) {
    add(false, contrast_curve(share(settings.contrast), picture->statistics().tones, tones));
  }
}

template <typename Encoded>
PATCHY_LIGHT_INLINE Encoded LightTransfer::transform(float red, float green, float blue, LightMaskAt mask,
                                                     float scale) const noexcept {
  const auto& tables = pixel_tables();
  const auto ends = split_color(tables, {red, green, blue});
  auto high_level = ends.high;
  auto low_level = ends.low;
  if (uses_mask_) {
    const auto level =
        held(luminance_level(tables, high_level, low_level, weigh(kMaskWeights, ends.red, ends.green, ends.blue)),
             tables.lowest_level, tables.highest_level);
    const auto gain = at_position(
        mask_gain_, held((mask.slope * level + mask.offset - static_cast<float>(kMaskLow)) * static_cast<float>(1.0 / kMaskStep),
                         0.0F, static_cast<float>(kMaskCount - 1U)));
    high_level += gain;
    low_level += gain;
  }
  for (const auto& stage : stages_) {
    if (stage.gain) {
      const auto gain = at_level(stage.values, luminance_level(tables, high_level, low_level,
                                                               weigh(kGainWeights, ends.red, ends.green, ends.blue)));
      high_level += gain;
      low_level += gain;
    } else {
      high_level = at_level(stage.values, high_level);
      low_level = at_level(stage.values, low_level);
    }
  }
  const auto low = at_level(tables.light, low_level);
  const auto span = at_level(tables.light, high_level) - low;
  const auto wide_red = low + ends.red * span;
  const auto wide_green = low + ends.green * span;
  const auto wide_blue = low + ends.blue * span;
  const auto encoded = [&](const std::array<float, 3>& row) {
    return smaller(encode_fine(tables, weigh(row, wide_red, wide_green, wide_blue)), 1.0F) * scale;
  };
  return Encoded{encoded(kFromWide[0]), encoded(kFromWide[1]), encoded(kFromWide[2])};
}

RgbColor LightTransfer::apply(RgbColor color, LightMaskAt mask) const noexcept {
  if (!uses_mask_ && stages_.empty()) {
    return color;
  }
  const auto& tables = pixel_tables();
  const auto out = transform<Linear>(tables.decode8[color.red], tables.decode8[color.green], tables.decode8[color.blue],
                                     mask, 255.0F);
  const auto byte = [](float value) { return static_cast<std::uint8_t>(static_cast<std::int32_t>(value + 0.5F)); };
  return {byte(out.red), byte(out.green), byte(out.blue)};
}

DeepChannels LightTransfer::apply_deep(DeepChannels color, LightMaskAt mask) const noexcept {
  if (!uses_mask_ && stages_.empty()) {
    return color;
  }
  const auto& tables = pixel_tables();
  constexpr float kUnit = 1.0F / 255.0F;
  return transform<DeepChannels>(decode_fine(tables, color[0] * kUnit), decode_fine(tables, color[1] * kUnit),
                                 decode_fine(tables, color[2] * kUnit), mask, 255.0F);
}

namespace {

bool light_takes(const PixelBuffer& pixels) {
  const auto format = pixels.format();
  return !pixels.empty() && format.color_mode == ColorMode::RGB && format.channels >= 3 &&
         (format.bit_depth == BitDepth::UInt8 || format.bit_depth == BitDepth::UInt16);
}

}  // namespace

std::shared_ptr<const LightPicture> light_picture_from_pixels(const PixelBuffer& pixels, std::int32_t canvas_side) {
  LightPictureBuilder builder(pixels.width(), pixels.height(), canvas_side);
  const bool linear = pixels.format().bit_depth == BitDepth::Float32;
  if (linear ? !pixels.empty() && pixels.format().color_mode == ColorMode::RGB && pixels.format().channels >= 3
             : light_takes(pixels)) {
    const auto& grid = builder.grid();
    const auto channels = static_cast<std::size_t>(pixels.format().channels);
    const bool deep = pixels.format().bit_depth == BitDepth::UInt16;
    for (std::int32_t y = grid.step / 2; y < pixels.height(); y += grid.step) {
      const auto* row = pixels.row(y).data();
      for (std::int32_t x = grid.step / 2; x < pixels.width(); x += grid.step) {
        std::array<float, 4> value{0.0F, 0.0F, 0.0F, 1.0F};
        for (std::size_t c = 0; c < std::min<std::size_t>(channels, 4U); ++c) {
          const auto index = static_cast<std::size_t>(x) * channels + c;
          if (linear) {
            std::memcpy(&value[c], row + index * 4U, 4U);
            if (c < 3U) {
              value[c] = static_cast<float>(srgb_encode(value[c]));
            }
          } else if (deep) {
            std::uint16_t sample = 0;
            std::memcpy(&sample, row + index * 2U, 2U);
            value[c] = static_cast<float>(sample) / 65535.0F;
          } else {
            value[c] = static_cast<float>(row[index]) / 255.0F;
          }
        }
        builder.add(x, y, {value[0], value[1], value[2]}, value[3]);
      }
    }
  }
  return builder.finish();
}

void apply_light_to_pixels(PixelBuffer& pixels, const LightAdjustment& settings) {
  if (!light_takes(pixels) || !settings.has_effect()) {
    return;
  }
  const auto picture = light_reads_picture(settings) ? light_picture_from_pixels(pixels) : nullptr;
  const LightTransfer transfer(settings, picture.get());
  const auto channels = static_cast<std::size_t>(pixels.format().channels);
  const bool deep = pixels.format().bit_depth == BitDepth::UInt16;
  std::vector<LightMaskAt> mask(static_cast<std::size_t>(pixels.width()));
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    if (transfer.uses_mask()) {
      picture->mask_row(0.5, 1.0, static_cast<double>(y) + 0.5, mask);
    }
    auto* row = pixels.row(y).data();
    for (std::size_t x = 0; x < mask.size(); ++x) {
      if (deep) {
        std::array<std::uint16_t, 3> samples{};
        auto* at = row + x * channels * 2U;
        std::memcpy(samples.data(), at, 6U);
        const auto out = transfer.apply_deep({static_cast<float>(samples[0]) / 257.0F, static_cast<float>(samples[1]) / 257.0F,
                                              static_cast<float>(samples[2]) / 257.0F},
                                             mask[x]);
        for (std::size_t c = 0; c < 3U; ++c) {
          samples[c] = static_cast<std::uint16_t>(out[c] * 257.0F + 0.5F);
        }
        std::memcpy(at, samples.data(), 6U);
      } else {
        auto* at = row + x * channels;
        const auto out = transfer.apply({at[0], at[1], at[2]}, mask[x]);
        at[0] = out.red;
        at[1] = out.green;
        at[2] = out.blue;
      }
    }
  }
}

}  // namespace patchy

#undef PATCHY_LIGHT_INLINE
