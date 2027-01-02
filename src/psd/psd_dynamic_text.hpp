#pragma once

// Photoshop 2027's Dynamic Text (docs/txt2-dynamic-text.md): a type layer that keeps its words at one
// nominal size and lets Photoshop size every line to a shape. Patchy has no such layout. It reads the
// line layout Photoshop cached in the Txt2 object of a Block layer and turns the layer into ordinary
// point text that draws the same picture, and it writes the layer's own records back as long as only
// its transform changed.

#include "core/layer.hpp"
#include "psd/engine_data.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_text_runs.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace patchy::psd {

inline constexpr std::string_view kDynamicTextBlockShape = "TxBT";

// One line of the layout Photoshop cached for a Block layer, in the layer's text-local units.
struct DynamicTextLine {
  // UTF-16 units of the engine text, the line's own break (a space or '\r') included.
  int start{0};
  int length{0};
  // The advance box of the line's words, without the spaces at its end.
  double left{0.0};
  double right{0.0};
  double baseline{0.0};
  // The factor every size of the line is drawn at.
  double scale{1.0};
};

// What a Txt2 object and its frame say about a Dynamic Text layer.
struct DynamicTextLayout {
  // Every line has the same width (Photoshop's Block), against text along a circle or a curve.
  bool block{false};
  // The width of a space in natural spaces (1 by default, 0 for none).
  double word_gap{1.0};
  // The space between lines, as a share of their height.
  double line_gap{0.25};
  // The cached layout's lines; empty when the object has none.
  std::vector<DynamicTextLine> lines;
};

// The shape the TySh text descriptor names (`TxMg`: "TxBT" for Block, "TxCR", "TxSU" and "TxSD" for the
// curves). Empty for any other value: Photoshop 2025 writes "TxNM" on ordinary text, and text wrongly taken
// for Dynamic would no longer be drawn from its letters. Photoshop drops the key from a layer turned back
// into ordinary text, whose Txt2 frame it leaves dynamic, so the frame says how the layer is laid out.
[[nodiscard]] std::string dynamic_text_descriptor_shape(const DescriptorObject& text_descriptor);
// Whether a Txt2 text frame (`/0/8/0[i]`) is laid out as Dynamic Text.
[[nodiscard]] bool text_frame_is_dynamic(const EngineNode& frame);
[[nodiscard]] DynamicTextLayout dynamic_text_layout(const EngineNode& object, const EngineNode& frame);

// A Block layer as ordinary point text.
struct DynamicTextAsPointText {
  std::string text;
  std::vector<PsdTextStyleRun> runs;
  std::vector<PsdTextParagraphRun> paragraphs;
  // The new text's anchor on the first baseline, in the Block's text-local units.
  std::array<double, 2> anchor{};
};
// One paragraph per cached line, each at the size, place and baseline Photoshop gave it. nullopt when the
// lines do not cover the text or hold impossible values.
[[nodiscard]] std::optional<DynamicTextAsPointText> dynamic_block_as_point_text(
    std::string_view text, const std::vector<PsdTextStyleRun>& runs, const std::vector<PsdTextParagraphRun>& paragraphs,
    const std::vector<DynamicTextLine>& lines, double word_gap);

// Marks an imported layer as Dynamic Text (kLayerMetadataPsdTextDynamic), once its other text metadata is
// in place: `anchor` is where its text-local origin sits in the file's own text space, and `lines_read`
// says whether the metadata describes Photoshop's line layout or only the words at their nominal size. `gaps`
// are a Block's word and line gap.
void mark_layer_dynamic_text(Layer& layer, std::string_view shape, bool lines_read, std::array<double, 2> anchor,
                             std::array<double, 2> gaps);
// The word and line gap of a Block whose lines were read, which is what "Fit lines to width" starts from.
[[nodiscard]] std::optional<std::array<double, 2>> dynamic_text_gaps(const Layer& layer);
// True while the layer's text is the text it was read with, so the file's own records still describe it.
[[nodiscard]] bool layer_keeps_dynamic_text(const Layer& layer);
// Whether a Txt2 object holding `object_text` is the one the layer's TySh was written with.
[[nodiscard]] bool dynamic_text_object_is_of_layer(const Layer& layer, std::string_view object_text);
// The TySh such a layer is saved with: the file's bytes with the layer's present transform in them.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> dynamic_type_tool_payload_for_layer(const Layer& layer);

}  // namespace patchy::psd
