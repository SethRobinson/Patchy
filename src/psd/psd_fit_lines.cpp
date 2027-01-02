// Image resource 4216: "Fit lines to width" (docs/text-fit-lines.md) of the text layers that have it on. The
// layer itself is ordinary text with the size every line came to. The setting comes back only while the text,
// the box and those sizes are still the ones Patchy saved: text another program changed is what the file says.
#include "psd/psd_io_internal.hpp"

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_fit_lines.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace patchy::psd {

namespace {

constexpr std::uint32_t kMaximumEntries = 32767;
constexpr std::uint32_t kMaximumLines = 1U << 20U;

// What a change outside Patchy is recognized by.
struct FittedTextState {
  std::uint64_t text_digest{0};
  std::int32_t box_width{0};
  std::vector<double> line_sizes;  // the largest size in each line
};

std::string metadata_text(const Layer& layer, const char* key) {
  const auto found = layer.metadata().find(key);
  return found != layer.metadata().end() ? found->second : std::string();
}

std::uint64_t text_digest(const std::vector<std::uint16_t>& text) {
  std::uint64_t hash = 14695981039346656037ULL;  // FNV-1a
  for (const auto unit : text) {
    for (const auto byte : {static_cast<std::uint8_t>(unit >> 8U), static_cast<std::uint8_t>(unit & 0xFFU)}) {
      hash ^= byte;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

FittedTextState fitted_text_state(const Layer& layer) {
  auto text = utf8_to_utf16(metadata_text(layer, kLayerMetadataText));
  std::replace(text.begin(), text.end(), std::uint16_t{'\r'}, std::uint16_t{'\n'});
  FittedTextState state;
  state.text_digest = text_digest(text);
  state.box_width = static_cast<std::int32_t>(
      std::strtol(metadata_text(layer, kLayerMetadataTextBoxWidth).c_str(), nullptr, 10));
  std::vector<std::size_t> line_of(text.size());
  std::size_t line = 0;
  for (std::size_t index = 0; index < text.size(); ++index) {
    line_of[index] = line;
    line += text[index] == '\n' ? 1U : 0U;
  }
  state.line_sizes.assign(line + 1U, 0.0);
  // One run a line: start, length, size and more columns; the first line is the version.
  const auto runs = metadata_text(layer, kLayerMetadataTextRuns);
  for (std::size_t from = 0; from < runs.size();) {
    const auto end = std::min(runs.find('\n', from), runs.size());
    const auto row = runs.substr(from, end - from);
    from = end + 1U;
    char* cursor = nullptr;
    const auto start = std::strtol(row.c_str(), &cursor, 10);
    if (cursor == row.c_str() || *cursor != '\t') {
      continue;
    }
    const auto length = std::strtol(cursor + 1, &cursor, 10);
    if (*cursor != '\t') {
      continue;
    }
    const auto size = std::strtod(cursor + 1, nullptr);
    if (start < 0 || length <= 0 || !std::isfinite(size)) {
      continue;
    }
    const auto last = std::min<std::size_t>(static_cast<std::size_t>(start) + static_cast<std::size_t>(length), text.size());
    for (auto index = static_cast<std::size_t>(start); index < last; ++index) {
      if (text[index] != '\n') {  // a paragraph break keeps whatever size it had
        auto& largest = state.line_sizes[line_of[index]];
        largest = std::max(largest, size);
      }
    }
  }
  return state;
}

// The file holds the sizes as short decimals, and Photoshop writes them again in its own.
bool same_line_size(double left, double right) {
  return std::abs(left - right) <= std::max(0.02, 0.001 * std::max(left, right));
}

bool same_text_state(const FittedTextState& left, const FittedTextState& right) {
  return left.text_digest == right.text_digest && std::abs(left.box_width - right.box_width) <= 1 &&
         std::equal(left.line_sizes.begin(), left.line_sizes.end(), right.line_sizes.begin(), right.line_sizes.end(),
                    same_line_size);
}

template <typename Visitor>
void visit_layers(const std::vector<Layer>& layers, const Visitor& visitor) {
  for (const auto& layer : layers) {
    visitor(layer);
    visit_layers(layer.children(), visitor);
  }
}

}  // namespace

bool layer_has_fit_lines_resource(const Layer& layer) {
  const auto fit = text_fit_lines_for_layer(layer);
  return fit.has_value() && fit->on;
}

std::vector<std::uint8_t> fit_lines_resource(const Document& document) {
  BigEndianWriter entries;
  std::uint32_t count = 0;
  visit_layers(document.layers(), [&](const Layer& layer) {
    const auto id = photoshop_layer_id(layer);
    if (!id.has_value() || !layer_has_fit_lines_resource(layer) || count >= kMaximumEntries) {
      return;
    }
    const auto fit = *text_fit_lines_for_layer(layer);
    const auto state = fitted_text_state(layer);
    entries.write_u32(*id);
    write_f64(entries, fit.word_gap);
    write_f64(entries, fit.line_gap);
    entries.write_u32(static_cast<std::uint32_t>(std::max(0, state.box_width)));
    entries.write_u32(static_cast<std::uint32_t>(state.text_digest >> 32U));
    entries.write_u32(static_cast<std::uint32_t>(state.text_digest & 0xFFFFFFFFU));
    entries.write_u32(static_cast<std::uint32_t>(state.line_sizes.size()));
    for (const auto size : state.line_sizes) {
      write_f64(entries, size);
    }
    ++count;
  });
  if (count == 0) {
    return {};
  }
  BigEndianWriter payload;
  payload.write_u32(kPatchyFitLinesMagic);
  payload.write_u16(1);
  payload.write_u16(0);
  payload.write_u32(count);
  payload.write_bytes(entries.bytes());
  return payload.bytes();
}

void apply_fit_lines_resource(Document& document, std::span<const std::uint8_t> payload) {
  constexpr std::size_t kEntryBytes = 36;  // without its line sizes
  if (payload.size() < 12) {
    return;
  }
  BigEndianReader reader(payload);
  if (reader.read_u32() != kPatchyFitLinesMagic || reader.read_u16() != 1 || reader.read_u16() != 0) {
    return;
  }
  const auto count = reader.read_u32();
  if (count > kMaximumEntries) {
    return;
  }
  // The whole record is validated before any layer changes.
  std::map<std::uint32_t, std::pair<TextFitLines, FittedTextState>> entries;
  for (std::uint32_t index = 0; index < count; ++index) {
    if (reader.remaining() < kEntryBytes) {
      return;
    }
    const auto id = reader.read_u32();
    TextFitLines fit{.on = true};
    fit.word_gap = read_f64(reader);
    fit.line_gap = read_f64(reader);
    FittedTextState state;
    const auto box_width = reader.read_u32();
    state.text_digest = static_cast<std::uint64_t>(reader.read_u32()) << 32U;
    state.text_digest |= reader.read_u32();
    const auto lines = reader.read_u32();
    if (id == 0 || fit != normalized_text_fit_lines(fit) || box_width > 0x7FFFFFFFU || lines > kMaximumLines ||
        reader.remaining() < static_cast<std::size_t>(lines) * 8U) {
      return;
    }
    state.box_width = static_cast<std::int32_t>(box_width);
    state.line_sizes.reserve(lines);
    for (std::uint32_t line = 0; line < lines; ++line) {
      const auto size = read_f64(reader);
      if (!std::isfinite(size) || size < 0.0) {
        return;
      }
      state.line_sizes.push_back(size);
    }
    if (!entries.emplace(id, std::pair(fit, std::move(state))).second) {
      return;
    }
  }
  if (reader.remaining() != 0) {
    return;
  }
  std::map<std::uint32_t, std::vector<LayerId>> layers_by_native_id;
  visit_layers(std::as_const(document).layers(), [&](const Layer& layer) {
    if (const auto id = photoshop_layer_id(layer); id.has_value() && entries.contains(*id)) {
      layers_by_native_id[*id].push_back(layer.id());
    }
  });
  for (const auto& [id, entry] : entries) {
    const auto found = layers_by_native_id.find(id);
    if (found == layers_by_native_id.end() || found->second.size() != 1) {
      continue;
    }
    const auto* layer = std::as_const(document).find_layer(found->second.front());
    if (layer == nullptr || !layer_is_text(*layer) || !same_text_state(entry.second, fitted_text_state(*layer))) {
      continue;
    }
    auto& metadata = document.find_layer(found->second.front())->metadata();
    metadata[kLayerMetadataTextFitLines] = serialize_text_fit_lines(entry.first);
    if (!text_fit_lines_for_layer(*layer).has_value()) {
      metadata.erase(kLayerMetadataTextFitLines);  // the text is on a path, in a shape or vertical now
    }
  }
}

}  // namespace patchy::psd
