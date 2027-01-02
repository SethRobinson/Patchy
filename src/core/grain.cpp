// The Grain adjustment (core/grain.hpp; docs/adjustment-kinds-photoshop-27.md, "Grain"). Every
// number below is Patchy's own fit to statistics of Photoshop 2027's output; the noise itself
// is a splitmix64 lattice and shares nothing with Photoshop's.
//
// The arithmetic is plain double +, -, *, / and sqrt without fused multiply-add
// (CMakeLists.txt), so every toolchain computes the same offsets.

#include "core/grain.hpp"

#include "core/splitmix64.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace patchy {
namespace {

// The lattices are turned 31.7 degrees to either side (the golden ratio's angle) so their
// rows never line up with the pixel grid or with each other.
constexpr double kCos = 0.85065080835203993;
constexpr double kSin = 0.52573111211913361;
// One over the standard deviation of a sum of eight uniform bytes.
constexpr double kUnitScale = 0.004784196154532612;
constexpr std::int32_t kTile = 32;

// One lattice's fit: how its spacing (pixels) and its strength (levels at Amount 1) follow
// the spread, the single number Size and the picture's size come down to.
struct LatticeFit {
  double spacing;
  double spacing_slope;
  std::array<double, 4> numerator;    // in powers of spread / 100
  std::array<double, 4> denominator;
};
constexpr LatticeFit kFine{0.4153, 0.002953, {0.791126, 0.809249, 0.262322, 0.109253}, {1.0, 1.117915, 1.918008, 0.860522}};
constexpr LatticeFit kCoarse{0.6487, 0.005650, {0.450671, 1.20405, 0.804834, 0.210223}, {1.0, 3.0266, 4.202073, 1.213587}};

// std::floor for values that fit an int32, without the library call it costs on MSVC.
std::int32_t floor_to_int(double value) {
  const auto truncated = static_cast<std::int32_t>(value);
  return truncated - (static_cast<double>(truncated) > value ? 1 : 0);
}

double cubic(const std::array<double, 4>& c, double x) {
  return c[0] + x * (c[1] + x * (c[2] + x * c[3]));
}

// How far Size opens the lattices on this picture. Pictures up to 420 pixels (by their
// diagonal over root two) keep the finest grain at every Size, as in Photoshop.
double grain_spread(int size, const GrainCanvas& canvas) {
  const double width = std::max(0, canvas.width);
  const double height = std::max(0, canvas.height);
  return size * std::max(0.0, std::sqrt((width * width + height * height) / 2.0) - 420.0) / 604.0;
}

// The lattice value at one lattice point: eight hash bytes summed, near enough to a normal
// distribution. Zero mean; kUnitScale makes its deviation 1.
int lattice_value(std::uint64_t key, std::int64_t u, std::int64_t v) {
  const auto packed = static_cast<std::uint64_t>(static_cast<std::uint32_t>(u)) |
                      (static_cast<std::uint64_t>(static_cast<std::uint32_t>(v)) << 32U);
  const auto hash = splitmix64(key ^ packed);
  constexpr std::uint64_t kBytes = 0x00FF00FF00FF00FFULL;
  const auto pairs = (hash & kBytes) + ((hash >> 8U) & kBytes);
  return static_cast<int>((pairs * 0x0001000100010001ULL) >> 48U) - 1020;
}

// Quadratic weights of the three lattice points around a position t (-0.5..0.5) from the
// middle one. They are never negative: the lattice is read, not sharpened.
struct LatticeWeights {
  double before;
  double middle;
  double after;
  explicit LatticeWeights(double t)
      : before(0.5 * (0.5 - t) * (0.5 - t)), middle(0.75 - t * t), after(0.5 * (0.5 + t) * (0.5 + t)) {}
  [[nodiscard]] double read(const double* points) const {
    return before * points[0] + middle * points[1] + after * points[2];
  }
  // The sum of their squares.
  [[nodiscard]] double power() const { return before * before + middle * middle + after * after; }
};

}  // namespace

GrainAdjustment clamp_grain(GrainAdjustment settings) noexcept {
  settings.amount = std::clamp(settings.amount, 0, 100);
  settings.size = std::clamp(settings.size, 0, 100);
  settings.roughness = std::clamp(settings.roughness, 0, 100);
  return settings;
}

std::int32_t grain_seed_from_bits(std::uint64_t bits) noexcept {
  const auto seed = static_cast<std::int32_t>(splitmix64(bits) >> 33U);
  return seed == 0 ? 1 : seed;
}

GrainField::GrainField(const GrainAdjustment& settings, const GrainCanvas& canvas) noexcept : canvas_(canvas) {
  const auto clamped = clamp_grain(settings);
  const double spread = grain_spread(clamped.size, canvas);
  const double roughness = clamped.roughness / 100.0;
  const auto lattice = [&](const LatticeFit& fit, double share, double turn, std::uint64_t index) {
    const double spacing = fit.spacing + fit.spacing_slope * spread;
    const double x = spread / 100.0;
    Lattice result;
    result.step_cos = kCos / spacing;
    result.step_sin = turn * kSin / spacing;
    result.strength = clamped.amount * share * (cubic(fit.numerator, x) / cubic(fit.denominator, x));
    result.key = splitmix64(static_cast<std::uint64_t>(static_cast<std::uint32_t>(clamped.seed)) | (index << 32U));
    return result;
  };
  lattices_[0] = lattice(kFine, 1.0 - roughness, 1.0, 0U);
  lattices_[1] = lattice(kCoarse, roughness, -1.0, 1U);
}

void GrainField::fill_document_tile(Rect tile, std::int32_t stride, float* out) const {
  std::array<double, static_cast<std::size_t>(kTile) * kTile> sums{};
  for (const auto& lattice : lattices_) {
    if (lattice.strength == 0.0) {
      continue;
    }
    const auto u_at = [&lattice](double x, double y) { return x * lattice.step_cos + y * lattice.step_sin; };
    const auto v_at = [&lattice](double x, double y) { return y * lattice.step_cos - x * lattice.step_sin; };
    const auto nearest = [](double value) { return static_cast<std::int64_t>(std::floor(value + 0.5)); };
    // Each position reads nine lattice points. Where the tile covers fewer points than that
    // adds up to, they are computed once.
    const double x0 = tile.x + 0.5;
    const double y0 = tile.y + 0.5;
    const double x1 = x0 + (tile.width - 1);
    const double y1 = y0 + (tile.height - 1);
    const auto [u_low, u_high] = std::minmax({u_at(x0, y0), u_at(x1, y0), u_at(x0, y1), u_at(x1, y1)});
    const auto [v_low, v_high] = std::minmax({v_at(x0, y0), v_at(x1, y0), v_at(x0, y1), v_at(x1, y1)});
    const auto first_u = nearest(u_low) - 1;
    const auto first_v = nearest(v_low) - 1;
    const auto columns = nearest(u_high) + 2 - first_u;
    const auto rows = nearest(v_high) + 2 - first_v;
    std::array<double, static_cast<std::size_t>(kTile) * kTile * 9U> values;
    const bool tabled = columns * rows <= static_cast<std::int64_t>(tile.width) * tile.height * 9;
    if (tabled) {
      auto* value = values.data();
      for (std::int64_t v = 0; v < rows; ++v) {
        for (std::int64_t u = 0; u < columns; ++u) {
          *value++ = lattice_value(lattice.key, first_u + u, first_v + v);
        }
      }
    }
    const double scale = lattice.strength * kUnitScale;
    std::array<double, 9> direct{};
    for (std::int32_t row = 0; row < tile.height; ++row) {
      const double y = static_cast<double>(tile.y + row) + 0.5;
      auto* sum_line = sums.data() + static_cast<std::size_t>(row) * kTile;
      for (std::int32_t column = 0; column < tile.width; ++column) {
        const double x = static_cast<double>(tile.x + column) + 0.5;
        const double u = u_at(x, y);
        const double v = v_at(x, y);
        const auto middle_u = floor_to_int(u + 0.5);
        const auto middle_v = floor_to_int(v + 0.5);
        const LatticeWeights weights_u(u - middle_u);
        const LatticeWeights weights_v(v - middle_v);
        const double* points = direct.data();
        std::ptrdiff_t line = 3;
        if (tabled) {
          points = values.data() + (middle_v - 1 - first_v) * columns + (middle_u - 1 - first_u);
          line = static_cast<std::ptrdiff_t>(columns);
        } else {
          for (std::int32_t point = 0; point < 9; ++point) {
            direct[static_cast<std::size_t>(point)] =
                lattice_value(lattice.key, middle_u - 1 + point % 3, middle_v - 1 + point / 3);
          }
        }
        const double sum = weights_v.before * weights_u.read(points) + weights_v.middle * weights_u.read(points + line) +
                           weights_v.after * weights_u.read(points + 2 * line);
        // Divided by the weights' own length, so the grain is as strong between lattice
        // points as on them.
        sum_line[column] += scale * sum / std::sqrt(weights_u.power() * weights_v.power());
      }
    }
  }
  for (std::int32_t row = 0; row < tile.height; ++row) {
    auto* line = out + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride);
    for (std::int32_t column = 0; column < tile.width; ++column) {
      line[column] = static_cast<float>(sums[static_cast<std::size_t>(row) * kTile + static_cast<std::size_t>(column)]);
    }
  }
}

void GrainField::fill_document(Rect rect, std::span<float> out) const {
  for (std::int32_t y = 0; y < rect.height; y += kTile) {
    for (std::int32_t x = 0; x < rect.width; x += kTile) {
      const Rect tile{rect.x + x, rect.y + y, std::min(kTile, rect.width - x), std::min(kTile, rect.height - y)};
      fill_document_tile(tile, rect.width,
                         out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rect.width) +
                             static_cast<std::size_t>(x));
    }
  }
}

void GrainField::fill(Rect rect, std::span<float> out) const {
  if (rect.empty()) {
    return;
  }
  if (canvas_.level <= 0) {
    fill_document(rect, out);
    return;
  }
  // A preview pixel covers block x block document pixels and takes their mean. Past 16 a
  // side, 16 x 16 of them, evenly spread, stand for the block.
  const auto block = std::int32_t{1} << std::min(canvas_.level, 20);
  const auto samples = std::min(block, 16);
  const auto step = block / samples;
  std::vector<float> row(static_cast<std::size_t>(rect.width) * static_cast<std::size_t>(samples) *
                         static_cast<std::size_t>(samples));
  const auto row_width = static_cast<std::size_t>(rect.width) * static_cast<std::size_t>(samples);
  for (std::int32_t y = 0; y < rect.height; ++y) {
    if (step == 1) {
      fill_document(Rect{rect.x * block, (rect.y + y) * block, rect.width * block, block}, row);
    } else {
      for (std::int32_t sample_y = 0; sample_y < samples; ++sample_y) {
        for (std::size_t column = 0; column < row_width; ++column) {
          const Rect pixel{rect.x * block + static_cast<std::int32_t>(column) * step + step / 2,
                           (rect.y + y) * block + sample_y * step + step / 2, 1, 1};
          fill_document_tile(pixel, 1, row.data() + static_cast<std::size_t>(sample_y) * row_width + column);
        }
      }
    }
    for (std::int32_t x = 0; x < rect.width; ++x) {
      double sum = 0.0;
      for (std::int32_t sample_y = 0; sample_y < samples; ++sample_y) {
        const auto* line = row.data() + static_cast<std::size_t>(sample_y) * row_width +
                           static_cast<std::size_t>(x) * static_cast<std::size_t>(samples);
        for (std::int32_t sample_x = 0; sample_x < samples; ++sample_x) {
          sum += static_cast<double>(line[sample_x]);
        }
      }
      out[static_cast<std::size_t>(y) * static_cast<std::size_t>(rect.width) + static_cast<std::size_t>(x)] =
          static_cast<float>(sum / (static_cast<double>(samples) * samples));
    }
  }
}

float GrainField::at(std::int32_t x, std::int32_t y) const {
  float value = 0.0F;
  fill(Rect{x, y, 1, 1}, std::span<float>(&value, 1U));
  return value;
}

namespace {

struct Vec3 {
  double x;
  double y;
  double z;
};
struct Mat3 {
  Vec3 x;
  Vec3 y;
  Vec3 z;
};

// Linear sRGB (D65) to linear ProPhoto RGB (D50, Bradford), published color data, and its
// inverse. Each row sums to 1, so grays pass through unchanged.
constexpr Mat3 kToWide{{0.5293458, 0.3300728, 0.1405814}, {0.0983366, 0.8734691, 0.0281943}, {0.0168753, 0.1176831, 0.8654416}};
constexpr Mat3 kFromWide{{2.0340134203185496, -0.7273045546456676, -0.3067088656728816},
                         {-0.22871628659929885, 1.2316897686593016, -0.0029734820600029826},
                         {-0.008560421690392131, -0.15330391751805947, 1.1618643392084516}};
// The tone weight's fade: from nothing at black (and white) to full strength at 5% from it.
constexpr double kToneFade = 0.05;

double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 multiply(const Mat3& m, const Vec3& v) { return {dot(m.x, v), dot(m.y, v), dot(m.z, v)}; }

double exact_encode(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055; }
double exact_decode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

// The sRGB curve both ways on 0..1, read with linear interpolation: within 0.1 of a 16-bit
// level of the exact curve, without a pow per channel.
struct CurveTables {
  static constexpr std::int32_t kEncodeSteps = 16384;
  static constexpr std::int32_t kDecodeSteps = 4096;
  std::array<float, kEncodeSteps + 2U> encode{};
  std::array<double, kDecodeSteps + 2U> decode{};
  std::array<double, 256> decode_byte{};
  CurveTables() {
    for (std::size_t i = 0; i < encode.size(); ++i) {
      encode[i] = static_cast<float>(exact_encode(static_cast<double>(i) / kEncodeSteps));
    }
    for (std::size_t i = 0; i < decode.size(); ++i) {
      decode[i] = exact_decode(static_cast<double>(i) / kDecodeSteps);
    }
    for (std::size_t i = 0; i < decode_byte.size(); ++i) {
      decode_byte[i] = exact_decode(static_cast<double>(i) / 255.0);
    }
  }
};

const CurveTables& curve_tables() {
  static const CurveTables tables;
  return tables;
}

// One of the tables at v, which is in 0..1.
template <typename Value>
double read_curve(const Value* table, std::int32_t steps, double v) {
  const double position = v * steps;
  const auto index = static_cast<std::int32_t>(position);
  const double low = table[index];
  return low + (position - index) * (table[index + 1] - low);
}
double encode_unit(const CurveTables& tables, double v) {
  return read_curve(tables.encode.data(), CurveTables::kEncodeSteps, v);
}
double decode_unit(const CurveTables& tables, double v) {
  return read_curve(tables.decode.data(), CurveTables::kDecodeSteps, v);
}

// Any value: the tables inside 0..1, the curve mirrored below black and continued above white.
double encode(const CurveTables& tables, double v) {
  const double size = std::abs(v);
  const double curve = size <= 1.0 ? encode_unit(tables, size) : exact_encode(size);
  return v < 0.0 ? -curve : curve;
}
double decode(const CurveTables& tables, double v) {
  const double size = std::abs(v);
  const double curve = size <= 1.0 ? decode_unit(tables, size) : exact_decode(size);
  return v < 0.0 ? -curve : curve;
}

// By value: std::min and its kin take references, and MSVC then sends every value through memory.
double lesser(double a, double b) { return a < b ? a : b; }
double greater(double a, double b) { return a > b ? a : b; }
double bounded_to(double v, double low, double high) { return lesser(greater(v, low), high); }
double unit(double v) { return bounded_to(v, 0.0, 1.0); }

double tone_weight(double lightness) { return unit(lesser(lightness, 1.0 - lightness) / kToneFade); }

// Adds offset (0..1 scale) to the lightness of one linear sRGB color and returns it linear;
// false when the tone weight leaves the color as it is. Bounded keeps to the 0..1 range of 8
// and 16-bit documents.
template <bool Bounded>
bool add_grain(const CurveTables& tables, Vec3& linear, double offset) {
  const auto mixed = multiply(kToWide, linear);
  const auto to_wide = [&tables](double v) { return Bounded ? encode_unit(tables, unit(v)) : encode(tables, v); };
  const Vec3 wide{to_wide(mixed.x), to_wide(mixed.y), to_wide(mixed.z)};
  const double lightness =
      (greater(greater(wide.x, wide.y), wide.z) + lesser(lesser(wide.x, wide.y), wide.z)) / 2.0;
  const double added = offset * tone_weight(lightness);
  if (added == 0.0) {
    return false;
  }
  const auto from_wide = [&tables, added](double v) {
    if (Bounded) {
      return decode_unit(tables, unit(v + added));
    }
    // Grain never takes a channel past black or white; one already past them stays on its side.
    return decode(tables, bounded_to(v + added, lesser(v, 0.0), greater(v, 1.0)));
  };
  linear = multiply(kFromWide, {from_wide(wide.x), from_wide(wide.y), from_wide(wide.z)});
  if (Bounded) {
    linear = {unit(linear.x), unit(linear.y), unit(linear.z)};
  }
  return true;
}

}  // namespace

RgbColor apply_grain(RgbColor color, float offset) noexcept {
  const auto byte = [](double value) { return static_cast<std::uint8_t>(static_cast<std::int32_t>(value + 0.5)); };
  if (color.red == color.green && color.green == color.blue) {
    const double value = color.red + static_cast<double>(offset) * tone_weight(color.red / 255.0);
    const auto gray = byte(bounded_to(value, 0.0, 255.0));
    return RgbColor{gray, gray, gray};
  }
  const auto& tables = curve_tables();
  Vec3 linear{tables.decode_byte[color.red], tables.decode_byte[color.green], tables.decode_byte[color.blue]};
  if (!add_grain<true>(tables, linear, static_cast<double>(offset) / 255.0)) {
    return color;
  }
  return RgbColor{byte(encode_unit(tables, linear.x) * 255.0), byte(encode_unit(tables, linear.y) * 255.0),
                  byte(encode_unit(tables, linear.z) * 255.0)};
}

DeepChannels apply_grain_deep(DeepChannels color, float offset, DeepDomain domain) noexcept {
  const auto& tables = curve_tables();
  const bool bounded = domain == DeepDomain::Encoded;
  if (color[0] == color[1] && color[1] == color[2]) {
    const double encoded = bounded ? color[0] / 255.0 : encode(tables, color[0] / 255.0);
    const double added = static_cast<double>(offset) / 255.0 * tone_weight(encoded);
    if (added == 0.0) {
      return color;
    }
    const double value = unit(encoded + added);
    const auto gray = static_cast<float>((bounded ? value : decode(tables, value)) * 255.0);
    return {gray, gray, gray};
  }
  const double scaled = static_cast<double>(offset) / 255.0;
  Vec3 linear{color[0] / 255.0, color[1] / 255.0, color[2] / 255.0};
  if (bounded) {
    linear = {decode_unit(tables, unit(linear.x)), decode_unit(tables, unit(linear.y)),
              decode_unit(tables, unit(linear.z))};
  }
  if (!(bounded ? add_grain<true>(tables, linear, scaled) : add_grain<false>(tables, linear, scaled))) {
    return color;
  }
  if (bounded) {
    linear = {encode_unit(tables, linear.x), encode_unit(tables, linear.y), encode_unit(tables, linear.z)};
  }
  return {static_cast<float>(linear.x * 255.0), static_cast<float>(linear.y * 255.0),
          static_cast<float>(linear.z * 255.0)};
}

}  // namespace patchy
