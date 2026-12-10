// Temperature and Tint of the Vibrance adjustment (docs/adjustment-kinds-photoshop-27.md,
// "Temperature and Tint"): a white balance of the finished picture. The two sliders set one
// white point; each pixel goes to linear ProPhoto RGB, through a tone curve to exposure terms
// in a hue-keeping way, through a scale of its Bradford cone signals, and back. A fixed map
// of the pixel's own color and the two slider values: nothing is read from the image
// (docs/legal-constraints.md, "Adjustment layers"). The matrices and Robertson's lines are
// published color data; the tone curve and the slider curves are Patchy's own numbers,
// fitted to Photoshop 2027's output.

#include "core/adjustment_layer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace patchy {
namespace {

using Vec3 = std::array<double, 3>;
using Mat3 = std::array<Vec3, 3>;

// Linear sRGB (D65) to linear ProPhoto RGB (D50, Bradford), ProPhoto to CIE XYZ (D50), and
// the Bradford cone matrix (from XYZ).
constexpr Mat3 kSrgbToProPhoto{{{0.5293458, 0.3300728, 0.1405814},
                                {0.0983366, 0.8734691, 0.0281943},
                                {0.0168753, 0.1176831, 0.8654416}}};
constexpr Mat3 kProPhotoToXyz{{{0.7976749, 0.1351917, 0.0313534},
                               {0.2880402, 0.7118741, 0.0000857},
                               {0.0, 0.0, 0.8252100}}};
constexpr Mat3 kBradford{{{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}}};
constexpr Vec3 kWhiteD50{0.96422, 1.0, 0.82521};

// Robertson's isotemperature lines (1968): reciprocal megakelvin, CIE 1960 u and v of the
// blackbody locus there, and the slope of the isotherm.
struct IsothermLine {
  double mired, u, v, slope;
};
constexpr std::array<IsothermLine, 31> kIsotherms{{
    {0, 0.18006, 0.26352, -0.24341},   {10, 0.18066, 0.26589, -0.25479},  {20, 0.18133, 0.26846, -0.26876},
    {30, 0.18208, 0.27119, -0.28539},  {40, 0.18293, 0.27407, -0.30470},  {50, 0.18388, 0.27709, -0.32675},
    {60, 0.18494, 0.28021, -0.35156},  {70, 0.18611, 0.28342, -0.37915},  {80, 0.18740, 0.28668, -0.40955},
    {90, 0.18880, 0.28997, -0.44278},  {100, 0.19032, 0.29326, -0.47888}, {125, 0.19462, 0.30141, -0.58204},
    {150, 0.19962, 0.30921, -0.70471}, {175, 0.20525, 0.31647, -0.84901}, {200, 0.21142, 0.32312, -1.0182},
    {225, 0.21807, 0.32909, -1.2168},  {250, 0.22511, 0.33439, -1.4512},  {275, 0.23247, 0.33904, -1.7298},
    {300, 0.24010, 0.34308, -2.0637},  {325, 0.24792, 0.34655, -2.4681},  {350, 0.25591, 0.34951, -2.9641},
    {375, 0.26400, 0.35200, -3.5814},  {400, 0.27218, 0.35407, -4.3633},  {425, 0.28039, 0.35577, -5.3762},
    {450, 0.28863, 0.35714, -6.7262},  {475, 0.29685, 0.35823, -8.5955},  {500, 0.30505, 0.35907, -11.324},
    {525, 0.31320, 0.35968, -15.628},  {550, 0.32129, 0.36011, -23.325},  {575, 0.32931, 0.36038, -40.770},
    {600, 0.33724, 0.36051, -116.45},
}};

// D50 itself by Robertson's method on that table: its reciprocal temperature and its
// distance from the locus (positive above it, toward green). Both sliders at zero land here.
constexpr double kNeutralMired = 199.92727951374866;
constexpr double kNeutralDistance = 0.0031987906398355803;
// The slider curves: mired = neutral + a T + b T^2; distance = neutral + a t + b t^2, with
// one b for each sign of Tint.
constexpr double kTemperatureLinear = -2.4290312530637617;
constexpr double kTemperatureSquare = 0.005975031364931989;
constexpr double kTintLinear = 0.00024200285369945692;
constexpr double kTintSquarePositive = 2.318997060741949e-06;
constexpr double kTintSquareNegative = -2.8074727726355747e-06;

// The tone curve h (display value to exposure, h(1) = 1) through its "bell"
// B(s) = h / (dh/ds) on s = value^(1/3): B(s) = s exp(spline(s)), the spline piecewise
// linear through these values at s = 0, 1/12, ..., 1.
constexpr std::array<double, 13> kToneBell{0.4403046616148427,  -1.1895941153284866, -0.9457330941646255,
                                           -0.6313276285342653, -0.6795195327256774, -0.762867716281833,
                                           -0.7967873124730003, -0.8167027582864865, -0.9633036404561699,
                                           -1.1569354404824033, -1.4932722002161656, -1.8610159200815861,
                                           -3.623191054992553};

constexpr Vec3 multiply(const Mat3& matrix, const Vec3& vector) {
  return {matrix[0][0] * vector[0] + matrix[0][1] * vector[1] + matrix[0][2] * vector[2],
          matrix[1][0] * vector[0] + matrix[1][1] * vector[1] + matrix[1][2] * vector[2],
          matrix[2][0] * vector[0] + matrix[2][1] * vector[1] + matrix[2][2] * vector[2]};
}

constexpr Mat3 multiply(const Mat3& left, const Mat3& right) {
  Mat3 out{};
  for (std::size_t row = 0; row < 3U; ++row) {
    for (std::size_t column = 0; column < 3U; ++column) {
      out[row][column] =
          left[row][0] * right[0][column] + left[row][1] * right[1][column] + left[row][2] * right[2][column];
    }
  }
  return out;
}

constexpr Mat3 inverse(const Mat3& m) {
  const double a = m[1][1] * m[2][2] - m[1][2] * m[2][1];
  const double b = m[1][2] * m[2][0] - m[1][0] * m[2][2];
  const double c = m[1][0] * m[2][1] - m[1][1] * m[2][0];
  const double determinant = m[0][0] * a + m[0][1] * b + m[0][2] * c;
  return {{{a / determinant, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / determinant,
            (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / determinant},
           {b / determinant, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / determinant,
            (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / determinant},
           {c / determinant, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / determinant,
            (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / determinant}}};
}

constexpr Mat3 kProPhotoToSrgb = inverse(kSrgbToProPhoto);
constexpr Mat3 kXyzToProPhoto = inverse(kProPhotoToXyz);
// Cone signals of a ProPhoto color, and back.
constexpr Mat3 kProPhotoToCone = multiply(kBradford, kProPhotoToXyz);
constexpr Mat3 kConeToProPhoto = inverse(kProPhotoToCone);
constexpr Vec3 kConeD50 = multiply(kBradford, kWhiteD50);

// ln h sampled on an even grid of s from kToneFirst to 1, by the trapezoid rule.
class ToneCurve {
 public:
  ToneCurve() {
    double previous = 0.0;
    double sum = 0.0;
    for (std::size_t index = 0; index < kSamples; ++index) {
      const double s = sample(index);
      const double knot = s * static_cast<double>(kToneBell.size() - 1U);
      const auto lower = std::min(static_cast<std::size_t>(knot), kToneBell.size() - 2U);
      const double spline =
          kToneBell[lower] + (kToneBell[lower + 1U] - kToneBell[lower]) * (knot - static_cast<double>(lower));
      const double slope = 1.0 / (s * std::exp(spline));
      if (index > 0U) {
        sum += 0.5 * (slope + previous) * kStep;
      }
      previous = slope;
      ln_h_[index] = sum;
    }
    for (auto& value : ln_h_) {
      value -= sum;
    }
  }

  // Display value (0..1) to exposure (display white is 1).
  [[nodiscard]] double exposure(double value) const {
    if (value <= 0.0) {
      return 0.0;
    }
    const double position = (std::cbrt(std::min(value, 1.0)) - kFirst) / kStep;
    if (position <= 0.0) {
      return std::exp(ln_h_.front());
    }
    const auto lower = std::min(static_cast<std::size_t>(position), kSamples - 2U);
    return std::exp(ln_h_[lower] + (ln_h_[lower + 1U] - ln_h_[lower]) * (position - static_cast<double>(lower)));
  }

  // Exposure back to a display value; exposures above display white give 1.
  [[nodiscard]] double display(double exposure) const {
    if (exposure <= 0.0) {
      return 0.0;
    }
    const double ln = std::log(exposure);
    double s = 1.0;
    if (ln <= ln_h_.front()) {
      s = kFirst;
    } else if (ln < ln_h_.back()) {
      const auto upper = static_cast<std::size_t>(std::upper_bound(ln_h_.begin(), ln_h_.end(), ln) - ln_h_.begin());
      const double span = ln_h_[upper] - ln_h_[upper - 1U];
      s = sample(upper - 1U) + kStep * (ln - ln_h_[upper - 1U]) / span;
    }
    return s * s * s;
  }

 private:
  static constexpr std::size_t kSamples = 6000;
  static constexpr double kFirst = 1.0e-4;
  static constexpr double kStep = (1.0 - kFirst) / static_cast<double>(kSamples - 1U);
  [[nodiscard]] static constexpr double sample(std::size_t index) {
    return index + 1U == kSamples ? 1.0 : kFirst + kStep * static_cast<double>(index);
  }
  std::array<double, kSamples> ln_h_{};
};

const ToneCurve& tone_curve() {
  static const ToneCurve curve;
  return curve;
}

// The curve on the largest and the smallest channel; the middle one keeps its place between
// them (linear in the values on each side), which keeps the hue.
template <typename Curve>
Vec3 keep_hue(const Vec3& color, Curve curve) {
  std::array<std::size_t, 3> order{0U, 1U, 2U};
  if (color[order[1]] < color[order[0]]) std::swap(order[0], order[1]);
  if (color[order[2]] < color[order[1]]) std::swap(order[1], order[2]);
  if (color[order[1]] < color[order[0]]) std::swap(order[0], order[1]);
  const double low = color[order[0]];
  const double high = color[order[2]];
  const double span = high - low;
  const double fraction = span > 1.0e-12 ? (color[order[1]] - low) / span : 0.0;
  const double mapped_low = curve(low);
  const double mapped_high = curve(high);
  Vec3 out{};
  out[order[0]] = mapped_low;
  out[order[1]] = mapped_low + (mapped_high - mapped_low) * fraction;
  out[order[2]] = mapped_high;
  return out;
}

// What one pair of slider values needs per pixel: the white balance as one matrix on
// exposure values in ProPhoto, and the level each channel clips at before it.
struct WhiteBalance {
  Mat3 matrix{};
  Vec3 clip{};
};

WhiteBalance make_white_balance(int temperature, int tint) {
  // The white point: along the blackbody locus by Temperature, across it by Tint.
  const double t = static_cast<double>(temperature);
  const double n = static_cast<double>(tint);
  const double mired = std::clamp(kNeutralMired + kTemperatureLinear * t + kTemperatureSquare * t * t,
                                  kIsotherms.front().mired, kIsotherms.back().mired);
  const double distance =
      kNeutralDistance + kTintLinear * n + (tint >= 0 ? kTintSquarePositive : kTintSquareNegative) * n * n;
  std::size_t lower = 0;
  while (lower + 2U < kIsotherms.size() && kIsotherms[lower + 1U].mired <= mired) {
    ++lower;
  }
  const auto& first = kIsotherms[lower];
  const auto& second = kIsotherms[lower + 1U];
  const double fraction = (mired - first.mired) / (second.mired - first.mired);
  const double first_length = std::sqrt(1.0 + first.slope * first.slope);
  const double second_length = std::sqrt(1.0 + second.slope * second.slope);
  double along_u = 1.0 / first_length + (1.0 / second_length - 1.0 / first_length) * fraction;
  double along_v = first.slope / first_length + (second.slope / second_length - first.slope / first_length) * fraction;
  const double length = std::sqrt(along_u * along_u + along_v * along_v);
  // The isotherm's direction, pointing above the locus.
  const double sign = along_v < 0.0 ? -1.0 : 1.0;
  along_u = sign * along_u / length;
  along_v = sign * along_v / length;
  const double u = first.u + (second.u - first.u) * fraction + distance * along_u;
  const double v = first.v + (second.v - first.v) * fraction + distance * along_v;

  // That white with Y = 1, its cone signals, and its ProPhoto components. The factors take
  // D50's cone signals over the white's, scaled so that the white's largest ProPhoto
  // component is display white; the other components are where their channels clip.
  const double denominator = 2.0 * u - 8.0 * v + 4.0;
  const double x = 3.0 * u / denominator;
  const double y = 2.0 * v / denominator;
  const Vec3 white{x / y, 1.0, (1.0 - x - y) / y};
  const Vec3 cone = multiply(kBradford, white);
  const Vec3 neutral = multiply(kXyzToProPhoto, white);
  const double peak = std::max({neutral[0], neutral[1], neutral[2]});
  WhiteBalance balance;
  Mat3 scaled = kProPhotoToCone;
  for (std::size_t c = 0; c < 3U; ++c) {
    // A white outside the cone space has a negative signal: that signal then drops to zero.
    const double signal = std::abs(cone[c]) < 1.0e-9 ? 1.0e-9 : cone[c];
    const double factor = std::max(kConeD50[c] / signal * peak, 0.0);
    for (auto& entry : scaled[c]) {
      entry *= factor;
    }
    balance.clip[c] = std::max(neutral[c] / peak, 0.0);
  }
  balance.matrix = multiply(kConeToProPhoto, scaled);
  return balance;
}

// The compositor asks per pixel with one layer's values: keep the last pair per thread.
const WhiteBalance& white_balance_for(int temperature, int tint) {
  struct Cached {
    int temperature{0};
    int tint{0};
    bool valid{false};
    WhiteBalance balance{};
  };
  thread_local Cached cached;
  if (!cached.valid || cached.temperature != temperature || cached.tint != tint) {
    cached.balance = make_white_balance(temperature, tint);
    cached.temperature = temperature;
    cached.tint = tint;
    cached.valid = true;
  }
  return cached.balance;
}

}  // namespace

std::array<double, 3> temperature_tint_transfer(int temperature, int tint, const std::array<double, 3>& linear_rgb) {
  temperature = std::clamp(temperature, -100, 100);
  tint = std::clamp(tint, -100, 100);
  if (temperature == 0 && tint == 0) {
    return {std::clamp(linear_rgb[0], 0.0, 1.0), std::clamp(linear_rgb[1], 0.0, 1.0),
            std::clamp(linear_rgb[2], 0.0, 1.0)};
  }
  const auto& balance = white_balance_for(temperature, tint);
  const auto& curve = tone_curve();
  Vec3 tone = multiply(kSrgbToProPhoto, linear_rgb);
  for (auto& value : tone) {
    value = std::clamp(value, 0.0, 1.0);
  }
  Vec3 exposure = keep_hue(tone, [&curve](double value) { return curve.exposure(value); });
  for (std::size_t c = 0; c < 3U; ++c) {
    exposure[c] = std::clamp(exposure[c], 0.0, balance.clip[c]);
  }
  Vec3 balanced = multiply(balance.matrix, exposure);
  for (auto& value : balanced) {
    value = std::max(value, 0.0);
  }
  const Vec3 display = keep_hue(balanced, [&curve](double value) { return curve.display(value); });
  Vec3 out = multiply(kProPhotoToSrgb, display);
  for (auto& value : out) {
    value = std::clamp(value, 0.0, 1.0);
  }
  return out;
}

}  // namespace patchy
