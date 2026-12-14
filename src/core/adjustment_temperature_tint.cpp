// Temperature and Tint of the Vibrance adjustment (docs/adjustment-kinds-photoshop-27.md,
// "Temperature and Tint"): a white balance of the finished picture. The two sliders set one
// white point; each pixel goes to linear ProPhoto RGB, through a tone curve to exposure terms
// in a hue-keeping way, through a scale of its Bradford cone signals, and back. A fixed map
// of the pixel's own color and the two slider values: nothing is read from the image
// (docs/legal-constraints.md, "Adjustment layers"). The matrices and Robertson's lines are
// published color data; the tone curve and the slider curves are Patchy's own numbers,
// fitted to Photoshop 2027's output. Photoshop 27's newer Vibrance and Saturation ("Newer
// Vibrance and Saturation" there) work the same way on exposure terms of a curve of their
// own, and the White Balance eyedropper picks the two slider values for one clicked color.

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

// Newer Vibrance and Saturation (useLegacy false) work on exposure terms of their own curve,
// given the same way as kToneBell (bell spline values at s = 0, 1/12, ..., 1; h(1) = 1).
constexpr std::array<double, 13> kColorVibranceBell{
    6.797991807612167,   1.352850666553729,  -0.09436328450390041, -0.35486282538517555, -0.6155823687458037,
    -0.7426543509216044, -0.7922800343988655, -0.7975318817503769, -0.955849373774016,   -1.145561567312421,
    -1.3800267128743693, -1.6702451689629605, -2.390063277312592};
// Saturation scales each color about this gray of its exposure values (ProPhoto order).
constexpr Vec3 kColorVibranceGray{0.2890702995924573, 0.7319583713938235, -0.021028670986280647};
// Vibrance, one set for each direction. With m the largest exposure value (0..1), s = 1 - smallest / m,
// v = |Vibrance| / 100 and W a fixed smooth weight of the color's own hue (three harmonics):
//   boost  k = 1 + scale v^power W (1 - muted s)^muted_power m^-bright
//   reduce k = max(0, 1 - v^power (1 - scale W s^muted_power m^bright))
// and the color is scaled by k about the point `pivot` of the way from its smallest exposure
// value to its largest: pivot = p0 + p1 s + p2 v + p3 s v + p4 m + p5 m v (clamped to 0..1.5).
struct ColorVibranceCurve {
  double scale, power, muted, muted_power, bright;
  std::array<double, 6> pivot;
  std::array<double, 6> hue;  // cos and sin of 1, 2 and 3 times the hue angle
};
constexpr ColorVibranceCurve kColorVibranceBoost{
    1.2820625022246528,
    1.2146397112765037,
    0.9586197194145059,
    1.1003123005257827,
    0.09254536038799596,
    {-0.1682660873978998, 1.1387018805625333, 0.9507891752595037, -1.1186564556017442, 0.008344828293627541,
     -0.3152984362306286},
    {-0.1692798384127235, 0.003344692412693826, -0.16382144961683767, -0.0030191310061004058,
     -0.04220030988686816, 0.0017141813193615235}};
constexpr ColorVibranceCurve kColorVibranceReduce{
    0.7364437644246519,
    0.8006285840863984,
    0.0,
    1.9822757435824145,
    0.1689755149039355,
    {0.21093121810500512, 0.42169575781329743, -0.6348923318088344, 0.539440559756502, 0.17831479420493476,
     0.3002412386596326},
    {0.021319773586832378, -0.006143988957085687, -0.006615437460642005, 0.016328188700508832,
     -0.0603949395472421, -0.020488765412647908}};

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
  explicit ToneCurve(const std::array<double, 13>& bell) {
    double previous = 0.0;
    double sum = 0.0;
    for (std::size_t index = 0; index < kSamples; ++index) {
      const double s = sample(index);
      const double knot = s * static_cast<double>(bell.size() - 1U);
      const auto lower = std::min(static_cast<std::size_t>(knot), bell.size() - 2U);
      const double spline = bell[lower] + (bell[lower + 1U] - bell[lower]) * (knot - static_cast<double>(lower));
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
  static const ToneCurve curve(kToneBell);
  return curve;
}

const ToneCurve& color_vibrance_curve() {
  static const ToneCurve curve(kColorVibranceBell);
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

// Linear sRGB to the exposure terms the white balance works in, balanced (still in the
// Temperature and Tint curve's terms, exposures above display white kept).
Vec3 balanced_exposure(const WhiteBalance& balance, const std::array<double, 3>& linear_rgb) {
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
  return balanced;
}

// Linear ProPhoto display values back to linear sRGB, clipped.
std::array<double, 3> prophoto_display_to_srgb(const Vec3& display) {
  Vec3 out = multiply(kProPhotoToSrgb, display);
  for (auto& value : out) {
    value = std::clamp(value, 0.0, 1.0);
  }
  return out;
}

// The hue of exposure values as a fraction of the color circle in 0..6 (red 0, yellow 1,
// green 2, cyan 3, blue 4, magenta 5).
double hexagon_hue(const Vec3& color, double high, double low) {
  const double span = high - low;
  if (span <= 1.0e-12) {
    return 0.0;
  }
  if (color[0] == high) {
    const double hue = (color[1] - color[2]) / span;
    return hue < 0.0 ? hue + 6.0 : hue;
  }
  if (color[1] == high) {
    return (color[2] - color[0]) / span + 2.0;
  }
  return (color[0] - color[1]) / span + 4.0;
}

void apply_color_vibrance(Vec3& exposure, int vibrance) {
  const double high = std::max({exposure[0], exposure[1], exposure[2]});
  const double low = std::min({exposure[0], exposure[1], exposure[2]});
  if (high <= low) {
    return;
  }
  const auto& curve = vibrance > 0 ? kColorVibranceBoost : kColorVibranceReduce;
  const double amount = std::abs(static_cast<double>(vibrance)) / 100.0;
  const double s = high > 0.0 ? 1.0 - low / high : 0.0;
  const double m = std::clamp(high, 1.0e-4, 1.0);
  const double angle = hexagon_hue(exposure, high, low) * (3.14159265358979323846 / 3.0);
  double weight = 1.0;
  for (std::size_t harmonic = 0; harmonic < 3U; ++harmonic) {
    const double turns = static_cast<double>(harmonic + 1U) * angle;
    weight += curve.hue[2U * harmonic] * std::cos(turns) + curve.hue[2U * harmonic + 1U] * std::sin(turns);
  }
  const double gain =
      vibrance > 0
          ? 1.0 + curve.scale * std::pow(amount, curve.power) * weight *
                      std::pow(std::max(1.0 - curve.muted * s, 1.0e-6), curve.muted_power) *
                      std::pow(m, -curve.bright)
          : std::max(1.0 - std::pow(amount, curve.power) *
                               (1.0 - curve.scale * weight * std::pow(s, curve.muted_power) * std::pow(m, curve.bright)),
                     0.0);
  const auto& p = curve.pivot;
  const double place =
      std::clamp(p[0] + p[1] * s + p[2] * amount + p[3] * s * amount + p[4] * m + p[5] * m * amount, 0.0, 1.5);
  const double pivot = low + place * (high - low);
  for (auto& value : exposure) {
    value = std::max(pivot + gain * (value - pivot), 0.0);
  }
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
  const Vec3 balanced = balanced_exposure(balance, linear_rgb);
  return prophoto_display_to_srgb(keep_hue(balanced, [&curve](double value) { return curve.display(value); }));
}

std::array<double, 3> color_vibrance_transfer(const VibranceAdjustment& settings,
                                              const std::array<double, 3>& linear_rgb) {
  const auto clamped = clamp_vibrance(settings);
  const auto& curve = color_vibrance_curve();
  Vec3 exposure{};
  if (clamped.temperature != 0 || clamped.tint != 0) {
    // The white balance's exposures move to this curve's terms; above display white they stay
    // as they are, so a color the balance pushed past white keeps its hue.
    const auto& white = tone_curve();
    const Vec3 balanced = balanced_exposure(white_balance_for(clamped.temperature, clamped.tint), linear_rgb);
    exposure = keep_hue(balanced, [&white, &curve](double value) {
      return value <= 1.0 ? curve.exposure(white.display(value)) : value;
    });
  } else {
    Vec3 tone = multiply(kSrgbToProPhoto, linear_rgb);
    for (auto& value : tone) {
      value = std::clamp(value, 0.0, 1.0);
    }
    exposure = keep_hue(tone, [&curve](double value) { return curve.exposure(value); });
  }
  // Saturation, then Vibrance (measured on Photoshop 2027: the other order is about three
  // times as far off when both are set).
  if (clamped.saturation != 0) {
    const double gray = kColorVibranceGray[0] * exposure[0] + kColorVibranceGray[1] * exposure[1] +
                        kColorVibranceGray[2] * exposure[2];
    const double scale = 1.0 + static_cast<double>(clamped.saturation) / 100.0;
    for (auto& value : exposure) {
      value = std::max(gray + scale * (value - gray), 0.0);
    }
  }
  if (clamped.vibrance != 0) {
    apply_color_vibrance(exposure, clamped.vibrance);
  }
  return prophoto_display_to_srgb(keep_hue(exposure, [&curve](double value) { return curve.display(value); }));
}

namespace {

// How far a color is from gray: the spread of its channels over their mean (linear light).
double color_cast(const std::array<double, 3>& color) {
  const double high = std::max({color[0], color[1], color[2]});
  const double low = std::min({color[0], color[1], color[2]});
  const double mean = (color[0] + color[1] + color[2]) / 3.0;
  return (high - low) / std::max(mean, 1.0e-6);
}

}  // namespace

std::array<int, 2> neutral_temperature_tint(double red, double green, double blue) {
  const auto linear = [](double value) {
    const double v = std::clamp(value, 0.0, 255.0) / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  const std::array<double, 3> color{linear(red), linear(green), linear(blue)};
  const double input_high = std::max({color[0], color[1], color[2]});
  if (input_high <= 0.0 || color_cast(color) < 1.0e-9) {
    return {0, 0};
  }
  // A pair that only reaches gray by pushing the color to white is no answer (strong cooling
  // with strong magenta blows the whole picture out); a slight preference for small values
  // breaks ties the same way everywhere.
  const bool input_clipped = input_high >= 0.999;
  const auto score = [&color, input_clipped](int temperature, int tint) {
    const auto out = temperature_tint_transfer(temperature, tint, color);
    if (!input_clipped && std::max({out[0], out[1], out[2]}) >= 0.999) {
      return 1.0e9;
    }
    return color_cast(out) + 1.0e-5 * static_cast<double>(std::abs(temperature) + std::abs(tint));
  };
  int best_temperature = 0;
  int best_tint = 0;
  double best = score(0, 0);
  const auto consider = [&](int temperature, int tint) {
    const double value = score(temperature, tint);
    if (value < best) {
      best = value;
      best_temperature = temperature;
      best_tint = tint;
    }
  };
  for (int temperature = -100; temperature <= 100; temperature += 4) {
    for (int tint = -100; tint <= 100; tint += 4) {
      consider(temperature, tint);
    }
  }
  for (int pass = 0; pass < 2; ++pass) {
    const int center_temperature = best_temperature;
    const int center_tint = best_tint;
    for (int temperature = std::max(-100, center_temperature - 4); temperature <= std::min(100, center_temperature + 4);
         ++temperature) {
      for (int tint = std::max(-100, center_tint - 4); tint <= std::min(100, center_tint + 4); ++tint) {
        consider(temperature, tint);
      }
    }
  }
  return {best_temperature, best_tint};
}

}  // namespace patchy
