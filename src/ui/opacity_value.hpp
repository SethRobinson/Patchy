#pragma once

#include <algorithm>
#include <cmath>

namespace patchy::ui {

// An Opacity setting (GitHub issue 891): a whole percentage, or an exact 8-bit alpha that no whole
// percentage gives. 99% is alpha 252 and 100% is 255, so 253 and 254 need the second form, which
// the Opacity fields take as hex (#FE, OpacitySpinBox).
//
// Always canonical: an alpha some whole percentage gives is that percentage, so equal settings
// compare equal and is_exact() alone says whether a field shows hex. Whole percentages compute
// what the integer percent did before this type existed: keep percent / 100 in unit().
class OpacityValue {
public:
  constexpr OpacityValue() noexcept = default;  // 100%

  [[nodiscard]] static constexpr OpacityValue from_percent(int percent) noexcept {
    OpacityValue value;
    value.percent_ = std::clamp(percent, 0, 100);
    return value;
  }

  [[nodiscard]] static constexpr OpacityValue from_alpha(int alpha) noexcept {
    const int bounded = std::clamp(alpha, 0, 255);
    auto value = from_percent((bounded * 200 + 255) / 510);  // the nearest percentage: no ties
    if (value.alpha() != bounded) {
      value.exact_alpha_ = bounded;
    }
    return value;
  }

  // A percentage with a fraction names the alpha nearest to it.
  [[nodiscard]] static OpacityValue from_fractional_percent(double percent) noexcept {
    const double bounded = std::clamp(percent, 0.0, 100.0);
    const double whole = std::round(bounded);
    return std::abs(bounded - whole) < 1e-6 ? from_percent(static_cast<int>(whole))
                                            : from_alpha(static_cast<int>(std::lround(bounded * 2.55)));
  }

  // A layer's opacity (0 to 1) as the byte a PSD layer record stores.
  [[nodiscard]] static OpacityValue from_unit(float unit) noexcept {
    return from_alpha(static_cast<int>(std::lround(std::clamp(unit, 0.0F, 1.0F) * 255.0F)));
  }

  // No whole percentage gives this alpha.
  [[nodiscard]] constexpr bool is_exact() const noexcept { return exact_alpha_ >= 0; }
  // The percentage, or the one nearest to an exact alpha.
  [[nodiscard]] constexpr int percent() const noexcept { return percent_; }
  [[nodiscard]] constexpr double fractional_percent() const noexcept {
    return is_exact() ? exact_alpha_ * 100.0 / 255.0 : static_cast<double>(percent_);
  }
  // 0 to 255, halves up: the byte the edit options and a PSD layer record take.
  [[nodiscard]] constexpr int alpha() const noexcept {
    return is_exact() ? exact_alpha_ : (percent_ * 510 + 100) / 200;
  }
  [[nodiscard]] constexpr float unit() const noexcept {
    return is_exact() ? static_cast<float>(exact_alpha_) / 255.0F : static_cast<float>(percent_) / 100.0F;
  }
  // Test these, never percent(): #FE is 100% rounded but not opaque, and #01 is 0% rounded but paints.
  [[nodiscard]] constexpr bool is_zero() const noexcept { return alpha() == 0; }
  [[nodiscard]] constexpr bool is_opaque() const noexcept { return alpha() == 255; }

  // `steps` whole percentages up or down. An exact alpha first goes to the percentage beside it
  // in that direction.
  [[nodiscard]] constexpr OpacityValue stepped(int steps) const noexcept {
    const int bounded = std::clamp(steps, -100, 100);
    if (!is_exact()) {
      return from_percent(percent_ + bounded);
    }
    const int below = exact_alpha_ * 100 / 255;
    return bounded == 0 ? *this : from_percent(bounded > 0 ? below + bounded : below + 1 + bounded);
  }

  // Pen pressure: `scale` of the setting, never down to nothing.
  [[nodiscard]] OpacityValue scaled(double scale) const noexcept {
    return is_exact() ? from_alpha(std::clamp(static_cast<int>(std::lround(exact_alpha_ * scale)), 1, 255))
                      : from_percent(std::clamp(static_cast<int>(std::lround(static_cast<double>(percent_) * scale)),
                                                percent_ > 0 ? 1 : 0, 100));
  }

  // `byte` at this opacity.
  [[nodiscard]] constexpr int apply_to_byte(int byte) const noexcept {
    return is_exact() ? (byte * exact_alpha_ + 127) / 255 : (byte * percent_ + 50) / 100;
  }

  friend constexpr bool operator==(const OpacityValue&, const OpacityValue&) noexcept = default;

private:
  int percent_{100};
  int exact_alpha_{-1};
};

}  // namespace patchy::ui
