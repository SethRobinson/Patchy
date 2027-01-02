#include "core/text_fit_lines.hpp"

#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace patchy {

TextFitLines normalized_text_fit_lines(TextFitLines fit) noexcept {
  const TextFitLines standard;
  fit.word_gap = std::isfinite(fit.word_gap) ? std::clamp(fit.word_gap, 0.0, kTextFitLargestWordGap) : standard.word_gap;
  fit.line_gap = std::isfinite(fit.line_gap) ? std::clamp(fit.line_gap, 0.0, kTextFitLargestLineGap) : standard.line_gap;
  return fit;
}

std::string serialize_text_fit_lines(const TextFitLines& fit) {
  const auto value = normalized_text_fit_lines(fit);
  std::array<char, 96> buffer{};
  // %.17g round-trips every finite double exactly.
  std::snprintf(buffer.data(), buffer.size(), "v1 %s %.17g %.17g", value.on ? "on" : "off", value.word_gap,
                value.line_gap);
  return std::string(buffer.data());
}

std::optional<TextFitLines> parse_text_fit_lines(std::string_view text) {
  const std::string copy(text);
  TextFitLines fit;
  const char* cursor = nullptr;
  if (copy.starts_with("v1 on ")) {
    fit.on = true;
    cursor = copy.c_str() + 6;
  } else if (copy.starts_with("v1 off ")) {
    cursor = copy.c_str() + 7;
  } else {
    return std::nullopt;
  }
  for (auto* gap : {&fit.word_gap, &fit.line_gap}) {
    char* end = nullptr;
    *gap = std::strtod(cursor, &end);
    if (end == cursor || !std::isfinite(*gap)) {
      return std::nullopt;
    }
    cursor = end;
  }
  return normalized_text_fit_lines(fit);
}

std::optional<TextFitLines> text_fit_lines_for_layer(const Layer& layer) {
  const auto& metadata = layer.metadata();
  const auto stored = metadata.find(kLayerMetadataTextFitLines);
  if (stored == metadata.end()) {
    return std::nullopt;
  }
  const auto flow = metadata.find(kLayerMetadataTextFlow);
  const auto orientation = metadata.find(kLayerMetadataTextOrientation);
  if (flow == metadata.end() || flow->second != "box" ||
      (orientation != metadata.end() && orientation->second == kTextOrientationVertical) ||
      text_layer_has_contour(layer)) {
    return std::nullopt;
  }
  return parse_text_fit_lines(stored->second);
}

}  // namespace patchy
