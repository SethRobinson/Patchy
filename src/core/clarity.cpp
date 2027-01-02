#include "core/clarity.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace patchy {
namespace {

// How much of the difference a tone takes at 100, at every sixteenth from black to white.
// Patchy's own fit to Photoshop 2027 at -100 over 27 photographs, rounded.
constexpr std::array<double, 17> kToneWeight{0.0,   0.003, 0.04, 0.13,  0.25, 0.38, 0.515, 0.635, 0.725,
                                             0.76,  0.76,  0.73, 0.685, 0.64, 0.60, 0.37,  0.0};

// The grid's own softness, which the blur leaves out: a cell averages a square of pixels and
// its neighbors are read along straight lines.
double blur_in_cells(const LightGrid& grid, std::int32_t side) {
  const auto wanted = kClarityBlur * side / grid.cell;
  const auto cell = static_cast<double>(grid.cell);
  return std::sqrt(std::max(wanted * wanted - 0.25 * (1.0 - 1.0 / (cell * cell)), 0.01));
}

std::int32_t blur_radius(double sigma) { return static_cast<std::int32_t>(std::ceil(3.0 * sigma)); }

// The sRGB curve, continued below black and above white.
double encode(double light) {
  return light <= 0.0031308 ? light * 12.92 : 1.055 * std::pow(light, 1.0 / 2.4) - 0.055;
}
double decode(double tone) { return tone <= 0.04045 ? tone / 12.92 : std::pow((tone + 0.055) / 1.055, 2.4); }
float held(float value) noexcept { return value <= 0.0F ? 0.0F : value >= 255.0F ? 255.0F : value; }
// The luma of display-encoded values, 0 to 1.
float tone_of(float red, float green, float blue) noexcept {
  return (0.299F * red + 0.587F * green + 0.114F * blue) * (1.0F / 255.0F);
}

}  // namespace

std::vector<LightMaskAt> clarity_surround(const LightGrid& grid, std::int32_t side, std::span<const ClarityCell> cells) {
  const auto sigma = blur_in_cells(grid, side);
  const auto radius = blur_radius(sigma);
  // Whole-number shares: every toolchain rounds them alike.
  std::vector<std::int64_t> kernel(static_cast<std::size_t>(radius) + 1U);
  for (std::int32_t i = 0; i <= radius; ++i) {
    kernel[static_cast<std::size_t>(i)] = std::llround(1024.0 * std::exp(-0.5 * i * i / (sigma * sigma)));
  }
  const auto columns = grid.columns;
  const auto rows = grid.rows;
  const auto at = [columns](std::int32_t x, std::int32_t y) {
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x);
  };
  struct Sum {
    std::int64_t weight{0};
    double light{0.0};
  };
  // Columns are added up in one fixed order, so a double is as good as a whole number there.
  std::vector<Sum> across(cells.size());
  for (std::int32_t y = 0; y < rows; ++y) {
    for (std::int32_t x = 0; x < columns; ++x) {
      std::int64_t weight = 0;
      std::int64_t light = 0;
      for (auto i = std::max(0, x - radius); i <= std::min(columns - 1, x + radius); ++i) {
        const auto& cell = cells[at(i, y)];
        const auto share = kernel[static_cast<std::size_t>(std::abs(i - x))];
        weight += cell.weight * share;
        light += cell.light / 256 * share;
      }
      across[at(x, y)] = {weight, static_cast<double>(light)};
    }
  }
  std::vector<LightMaskAt> surround(cells.size());
  for (std::int32_t y = 0; y < rows; ++y) {
    for (std::int32_t x = 0; x < columns; ++x) {
      double weight = 0.0;
      double light = 0.0;
      for (auto i = std::max(0, y - radius); i <= std::min(rows - 1, y + radius); ++i) {
        const auto& sum = across[at(x, i)];
        const auto share = static_cast<double>(kernel[static_cast<std::size_t>(std::abs(i - y))]);
        weight += static_cast<double>(sum.weight) * share;
        light += sum.light * share;
      }
      if (weight > 0.0) {
        const auto tone = encode(std::min(light * 256.0 / weight / kClarityLightUnit, 1.0));
        surround[at(x, y)] = {0.0F, static_cast<float>(static_cast<double>(std::llround(tone * 16777216.0)) / 16777216.0)};
      } else {
        surround[at(x, y)] = {1.0F, 0.0F};
      }
    }
  }
  return surround;
}

std::int32_t clarity_reach(std::int32_t width, std::int32_t height) noexcept {
  const LightGrid grid(width, height);
  // The blur, half a cell to the cell's far side on each end, and the neighbor a pixel reads.
  return (blur_radius(blur_in_cells(grid, std::max(grid.width, grid.height))) + 2) * grid.cell;
}

ClarityTransfer::ClarityTransfer(const ClarityAdjustment& settings) noexcept {
  const auto slider = static_cast<double>(std::clamp(settings.clarity, -kClarityRange, kClarityRange)) / kClarityRange;
  // Photoshop's Clarity grows evenly above 0 and, below it, faster at first.
  const auto strength = slider >= 0.0 ? slider : slider * (1.36 + 0.36 * slider);
  for (std::size_t i = 0; i < weight_.size(); ++i) {
    weight_[i] = static_cast<float>(255.0 * strength * kToneWeight[i]);
  }
}

// In levels. `tone` runs from 0 to 1.
inline float ClarityTransfer::change(float tone, LightMaskAt surround) const noexcept {
  const auto place = tone * 16.0F;
  const auto knot = static_cast<std::int32_t>(place);
  const auto* weight = weight_.data() + (knot < 15 ? knot : 15);
  const auto here = weight[0] + (weight[1] - weight[0]) * (place - static_cast<float>(knot < 15 ? knot : 15));
  return here * (tone - (surround.slope * tone + surround.offset));
}

RgbColor ClarityTransfer::apply(RgbColor color, LightMaskAt surround) const noexcept {
  const auto tone = static_cast<float>(299 * color.red + 587 * color.green + 114 * color.blue) * (1.0F / 255000.0F);
  const auto added = change(tone, surround) + 0.5F;
  const auto byte = [added](std::uint8_t channel) {
    const auto value = static_cast<float>(channel) + added;
    return value <= 0.0F ? std::uint8_t{0}
                         : value >= 255.0F ? std::uint8_t{255} : static_cast<std::uint8_t>(static_cast<std::int32_t>(value));
  };
  return {byte(color.red), byte(color.green), byte(color.blue)};
}

DeepChannels ClarityTransfer::apply_deep(DeepChannels color, LightMaskAt surround, DeepDomain domain) const noexcept {
  if (domain == DeepDomain::Encoded) {
    const auto added = change(tone_of(color[0], color[1], color[2]), surround);
    return {held(color[0] + added), held(color[1] + added), held(color[2] + added)};
  }
  std::array<double, 3> encoded{};
  for (std::size_t i = 0; i < 3U; ++i) {
    encoded[i] = encode(color[i] / 255.0) * 255.0;
  }
  const auto bounded = [&encoded](std::size_t i) { return held(static_cast<float>(encoded[i])); };
  const auto added = change(tone_of(bounded(0), bounded(1), bounded(2)), surround);
  if (added == 0.0F) {
    return color;
  }
  for (std::size_t i = 0; i < 3U; ++i) {
    // A value already below black or above white may stay there, never move further out.
    const auto value = std::clamp(encoded[i] + added, std::min(encoded[i], 0.0), std::max(encoded[i], 255.0));
    color[i] = static_cast<float>(decode(value / 255.0) * 255.0);
  }
  return color;
}

}  // namespace patchy
