#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace patchy {

class Layer;

// "Fit lines to width" (docs/text-fit-lines.md): every line of a text box is as wide as the box. It is a
// setting of an ordinary box text layer, whose runs hold the size each line came to, so a program that
// does not know the setting shows the same text. docs/legal-constraints-interface.md ("Lines sized to one
// width") is binding: a line's size comes from its own width and the box's width alone.
struct TextFitLines {
  // Off keeps the two gaps for the next time, and the line sizes the setting left stay exact.
  bool on{false};
  double word_gap{1.0};   // times the width of a space
  double line_gap{0.25};  // between two lines, as a share of the lines' average height

  [[nodiscard]] bool operator==(const TextFitLines&) const = default;
};

inline constexpr double kTextFitLargestWordGap = 3.0;
inline constexpr double kTextFitLargestLineGap = 2.0;

// Both gaps in their range; a number that is none becomes the default.
[[nodiscard]] TextFitLines normalized_text_fit_lines(TextFitLines fit) noexcept;

// "v1 on 1 0.25", the value of kLayerMetadataTextFitLines. Every finite gap comes back exactly.
[[nodiscard]] std::string serialize_text_fit_lines(const TextFitLines& fit);
[[nodiscard]] std::optional<TextFitLines> parse_text_fit_lines(std::string_view text);

// The layer's setting. Empty without one, and on a layer it cannot apply to: anything but horizontal
// text in a rectangular box.
[[nodiscard]] std::optional<TextFitLines> text_fit_lines_for_layer(const Layer& layer);

}  // namespace patchy
