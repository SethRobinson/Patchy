#include "core/builtin_color_lookups.hpp"

#include "support/translate_noop.hpp"

#include <cstddef>
#include <cstdint>

// Built from CMakeLists.txt with -ffp-contract=off on GCC and clang: a fused multiply-add
// would change the shipped table bytes on some toolchains (docs/platform.md).

namespace patchy {
namespace {

using Rgb = std::array<double, 3>;

double clamp01(double value) {
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

// Rec. 709 luma weights on the encoded values.
double luma(const Rgb& c) {
  return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
}

// A midtone push that keeps 0 and 1: x + 4a x (1 - x), monotonic for |a| <= 0.25.
double bend(double x, double amount) {
  return x + 4.0 * amount * x * (1.0 - x);
}

// Contrast: a blend of x toward smoothstep(x); k = 1 is the full smoothstep, a negative k
// flattens. Keeps 0, 0.5 and 1; monotonic for -1 <= k <= 1.
double scurve(double x, double k) {
  const double smooth = x * x * (3.0 - 2.0 * x);
  return x + k * (smooth - x);
}

// Output levels: 0 maps to `low`, 1 to `high`.
double remap(double x, double low, double high) {
  return low + (high - low) * x;
}

Rgb each(const Rgb& c, double (*f)(double, double), double parameter) {
  return {f(c[0], parameter), f(c[1], parameter), f(c[2], parameter)};
}

Rgb balance(const Rgb& c, double red, double green, double blue) {
  return {bend(c[0], red), bend(c[1], green), bend(c[2], blue)};
}

Rgb contrast(const Rgb& c, double k) {
  return each(c, scurve, k);
}

Rgb levels(const Rgb& c, const Rgb& low, double high) {
  return {remap(c[0], low[0], high), remap(c[1], low[1], high), remap(c[2], low[2], high)};
}

// Saturation about the pixel's own luma, clipped to the cube.
Rgb saturation(const Rgb& c, double amount) {
  const double l = luma(c);
  return {clamp01(l + amount * (c[0] - l)), clamp01(l + amount * (c[1] - l)), clamp01(l + amount * (c[2] - l))};
}

Rgb gray(const Rgb& c, double red, double green, double blue) {
  const double g = clamp01(red * c[0] + green * c[1] + blue * c[2]);
  return {g, g, g};
}

// Split toning by luma: `highlight` is added with the weight 6.75 l^2 (1 - l) (1 at
// l = 2/3), `shadow` with 6.75 l (1 - l)^2 (1 at l = 1/3), so black and white stay
// neutral. A positive offset moves a channel toward 1 by that share of its headroom and a
// negative one toward 0 by that share of its value, so nothing clips.
Rgb split_tone(const Rgb& c, const Rgb& highlight, const Rgb& shadow) {
  const double l = luma(c);
  const double shadow_weight = 6.75 * l * (1.0 - l) * (1.0 - l);
  const double highlight_weight = 6.75 * l * l * (1.0 - l);
  Rgb out{};
  for (std::size_t i = 0; i < 3; ++i) {
    const double offset = highlight_weight * highlight[i] + shadow_weight * shadow[i];
    out[i] = offset > 0.0 ? c[i] + offset * (1.0 - c[i]) : c[i] + offset * c[i];
  }
  return out;
}

Rgb warm(const Rgb& c) {
  return balance(c, 0.045, 0.012, -0.05);
}

Rgb cool(const Rgb& c) {
  return balance(c, -0.045, 0.0, 0.05);
}

Rgb warm_fade(const Rgb& c) {
  const auto toned = contrast(balance(c, 0.04, 0.012, -0.04), 0.15);
  return saturation(levels(toned, {0.07, 0.07, 0.07}, 0.97), 0.9);
}

Rgb cool_fade(const Rgb& c) {
  const auto toned = contrast(balance(c, -0.035, 0.0, 0.04), 0.15);
  return saturation(levels(toned, {0.05, 0.065, 0.085}, 0.97), 0.88);
}

Rgb matte(const Rgb& c) {
  return saturation(levels(contrast(c, 0.3), {0.09, 0.09, 0.09}, 0.93), 0.92);
}

Rgb split_tone_warm_cool(const Rgb& c) {
  return split_tone(c, {0.07, 0.03, -0.06}, {-0.04, 0.005, 0.06});
}

Rgb split_tone_gold_teal(const Rgb& c) {
  return split_tone(contrast(c, 0.2), {0.08, 0.035, -0.07}, {-0.06, 0.01, 0.045});
}

Rgb soft_contrast(const Rgb& c) {
  return contrast(c, 0.35);
}

Rgb strong_contrast(const Rgb& c) {
  return contrast(c, 0.8);
}

Rgb muted(const Rgb& c) {
  return contrast(saturation(c, 0.6), 0.1);
}

Rgb vivid(const Rgb& c) {
  return contrast(saturation(c, 1.25), 0.15);
}

Rgb black_white_neutral(const Rgb& c) {
  return contrast(gray(c, 0.30, 0.59, 0.11), 0.15);
}

Rgb black_white_red_filter(const Rgb& c) {
  return contrast(gray(c, 0.68, 0.32, 0.0), 0.25);
}

Rgb black_white_green_filter(const Rgb& c) {
  return contrast(gray(c, 0.22, 0.70, 0.08), 0.15);
}

Rgb sepia(const Rgb& c) {
  return balance(gray(c, 0.30, 0.59, 0.11), 0.07, 0.025, -0.06);
}

Rgb blue_tone(const Rgb& c) {
  return balance(gray(c, 0.30, 0.59, 0.11), -0.06, -0.005, 0.06);
}

// Each channel its own curve: steeper red, a gentle green, flattened and narrowed blue
// (yellow highlights, blue shadows).
Rgb cross_process(const Rgb& c) {
  return {remap(scurve(c[0], 0.5), 0.02, 1.0), scurve(c[1], 0.25), remap(scurve(c[2], -0.4), 0.10, 0.88)};
}

// Darker, less color, blue.
Rgb day_for_night(const Rgb& c) {
  const auto s = saturation(c, 0.4);
  const auto dark = [](double x) { return x * (0.15 + 0.5 * x); };
  return {dark(s[0]) * 0.80, dark(s[1]) * 0.95, dark(s[2]) * 1.2 + 0.02};
}

struct Entry {
  BuiltinColorLookup look;
  Rgb (*formula)(const Rgb&);
};

// Order is the dialog's. Ids are permanent; append new looks, never rename or reuse one.
constexpr std::array<Entry, 18> kEntries{{
    {{"patchy-warm", PATCHY_TRANSLATE_NOOP("QObject", "Warm")}, warm},
    {{"patchy-cool", PATCHY_TRANSLATE_NOOP("QObject", "Cool")}, cool},
    {{"patchy-warm-fade", PATCHY_TRANSLATE_NOOP("QObject", "Warm Fade")}, warm_fade},
    {{"patchy-cool-fade", PATCHY_TRANSLATE_NOOP("QObject", "Cool Fade")}, cool_fade},
    {{"patchy-matte", PATCHY_TRANSLATE_NOOP("QObject", "Matte")}, matte},
    {{"patchy-split-tone-warm-cool", PATCHY_TRANSLATE_NOOP("QObject", "Split Tone Warm/Cool")},
     split_tone_warm_cool},
    {{"patchy-split-tone-gold-teal", PATCHY_TRANSLATE_NOOP("QObject", "Split Tone Gold/Teal")},
     split_tone_gold_teal},
    {{"patchy-soft-contrast", PATCHY_TRANSLATE_NOOP("QObject", "Soft Contrast")}, soft_contrast},
    {{"patchy-strong-contrast", PATCHY_TRANSLATE_NOOP("QObject", "Strong Contrast")}, strong_contrast},
    {{"patchy-muted", PATCHY_TRANSLATE_NOOP("QObject", "Muted")}, muted},
    {{"patchy-vivid", PATCHY_TRANSLATE_NOOP("QObject", "Vivid")}, vivid},
    {{"patchy-bw-neutral", PATCHY_TRANSLATE_NOOP("QObject", "Black & White Neutral")}, black_white_neutral},
    {{"patchy-bw-red-filter", PATCHY_TRANSLATE_NOOP("QObject", "Black & White Red Filter")},
     black_white_red_filter},
    {{"patchy-bw-green-filter", PATCHY_TRANSLATE_NOOP("QObject", "Black & White Green Filter")},
     black_white_green_filter},
    {{"patchy-sepia", PATCHY_TRANSLATE_NOOP("QObject", "Sepia")}, sepia},
    {{"patchy-blue-tone", PATCHY_TRANSLATE_NOOP("QObject", "Blue Tone")}, blue_tone},
    {{"patchy-cross-process", PATCHY_TRANSLATE_NOOP("QObject", "Cross Process")}, cross_process},
    {{"patchy-day-for-night", PATCHY_TRANSLATE_NOOP("QObject", "Day for Night")}, day_for_night},
}};

constexpr std::array<BuiltinColorLookup, kEntries.size()> make_looks() {
  std::array<BuiltinColorLookup, kEntries.size()> looks{};
  for (std::size_t i = 0; i < kEntries.size(); ++i) {
    looks[i] = kEntries[i].look;
  }
  return looks;
}

constexpr auto kLooks = make_looks();

const Entry* entry_for(const BuiltinColorLookup& look) {
  for (const auto& entry : kEntries) {
    if (std::string_view(entry.look.id) == look.id) {
      return &entry;
    }
  }
  return nullptr;
}

// Five decimals, rounded half up, from the integer value: no locale, no printf.
void append_fixed(std::string& out, double value) {
  auto scaled = static_cast<std::int64_t>(clamp01(value) * 100000.0 + 0.5);
  if (scaled > 100000) {
    scaled = 100000;
  }
  out += static_cast<char>('0' + scaled / 100000);
  out += '.';
  auto fraction = scaled % 100000;
  char digits[5];
  for (int i = 4; i >= 0; --i) {
    digits[i] = static_cast<char>('0' + fraction % 10);
    fraction /= 10;
  }
  out.append(digits, 5);
}

}  // namespace

std::span<const BuiltinColorLookup> builtin_color_lookups() noexcept {
  return kLooks;
}

const BuiltinColorLookup* find_builtin_color_lookup(std::string_view id) noexcept {
  for (const auto& look : kLooks) {
    if (id == look.id) {
      return &look;
    }
  }
  return nullptr;
}

std::string builtin_color_lookup_file_name(const BuiltinColorLookup& look) {
  return std::string(look.id) + ".cube";
}

std::array<double, 3> builtin_color_lookup_color(const BuiltinColorLookup& look, double red, double green,
                                                 double blue) {
  const auto* entry = entry_for(look);
  if (entry == nullptr) {
    return {red, green, blue};
  }
  const auto out = entry->formula(Rgb{red, green, blue});
  return {clamp01(out[0]), clamp01(out[1]), clamp01(out[2])};
}

std::string builtin_color_lookup_cube_text(const BuiltinColorLookup& look) {
  constexpr int n = kBuiltinColorLookupGridSize;
  std::string out;
  out.reserve(static_cast<std::size_t>(n) * n * n * 24U + 256U);
  out += "# Patchy built-in look ";
  out += look.id;
  out += ", sampled from its formula (docs/builtin-luts.md). MIT License.\n";
  out += "# Regenerate with scripts/dev/generate-builtin-luts.ps1; never edit by hand.\n";
  out += "TITLE \"";
  out += look.name;
  out += "\"\nLUT_3D_SIZE ";
  out += std::to_string(n);
  out += '\n';
  const double last = static_cast<double>(n - 1);
  for (int b = 0; b < n; ++b) {
    for (int g = 0; g < n; ++g) {
      for (int r = 0; r < n; ++r) {
        const auto color = builtin_color_lookup_color(look, r / last, g / last, b / last);
        append_fixed(out, color[0]);
        out += ' ';
        append_fixed(out, color[1]);
        out += ' ';
        append_fixed(out, color[2]);
        out += '\n';
      }
    }
  }
  return out;
}

}  // namespace patchy
