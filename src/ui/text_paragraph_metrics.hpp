#pragma once

#include "core/text_lists.hpp"

#include <optional>

namespace patchy::ui {

// Photoshop's Paragraph panel metrics in DOCUMENT pixels (the unit the paragraph runs and the
// TySh EngineData store), and the list. An unset field leaves the paragraph's current value alone.
struct TextParagraphMetrics {
  std::optional<double> first_line_indent;
  std::optional<double> start_indent;  // Photoshop's left indent
  std::optional<double> end_indent;    // Photoshop's right indent
  std::optional<double> space_before;
  std::optional<double> space_after;
  // Bullets and numbering (docs/text-lists.md). A style given to a paragraph without a list starts at
  // level 0; a level given to one does nothing.
  std::optional<TextListStyle> list_style;
  std::optional<int> list_level;
  // A start number (TextList::start) goes to the first numbered item of the paragraphs alone: every item
  // with the same one is no list. 0 takes it off all of them.
  std::optional<int> list_start;

  [[nodiscard]] bool has_list() const noexcept {
    return list_style.has_value() || list_level.has_value() || list_start.has_value();
  }
  [[nodiscard]] bool empty() const noexcept {
    return !first_line_indent && !start_indent && !end_indent && !space_before && !space_after && !has_list();
  }
};

}  // namespace patchy::ui
