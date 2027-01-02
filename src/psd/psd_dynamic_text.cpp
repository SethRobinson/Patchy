#include "psd/psd_dynamic_text.hpp"

#include "core/layer_metadata.hpp"
#include "psd/psd_io_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iomanip>
#include <iterator>
#include <locale>
#include <sstream>
#include <utility>

namespace patchy::psd {

namespace {

// The text settings a re-layout would read; the layer's place and pixels are not among them.
constexpr std::array<const char*, 6> kDynamicTextContentKeys = {
    kLayerMetadataText,          kLayerMetadataTextRuns,        kLayerMetadataTextParagraphRuns,
    kLayerMetadataTextAntiAlias, kLayerMetadataTextOrientation, kLayerMetadataTextWarp,
};

constexpr int kMaximumLayoutDepth = 64;

std::string dynamic_text_content_digest(const Layer& layer) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto add = [&hash](unsigned char byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  };
  for (const auto* key : kDynamicTextContentKeys) {
    if (const auto found = layer.metadata().find(key); found != layer.metadata().end()) {
      for (const char ch : found->second) {
        add(static_cast<unsigned char>(ch));
      }
    }
    add(0xFFU);  // never part of UTF-8 text
  }
  std::array<char, 17> text{};
  std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(hash));
  return std::string(text.data());
}

struct DynamicTextMark {
  std::array<double, 2> anchor{};
  std::string digest;
  std::optional<std::array<double, 2>> gaps;  // of lines that were read
};

std::optional<DynamicTextMark> dynamic_text_mark(const Layer& layer) {
  const auto found = layer.metadata().find(kLayerMetadataPsdTextDynamic);
  if (found == layer.metadata().end()) {
    return std::nullopt;
  }
  std::istringstream stream(found->second);
  stream.imbue(std::locale::classic());
  std::string shape;
  std::string layout;
  DynamicTextMark mark;
  if (!(stream >> shape >> layout >> mark.anchor[0] >> mark.anchor[1] >> mark.digest) ||
      !std::isfinite(mark.anchor[0]) || !std::isfinite(mark.anchor[1])) {
    return std::nullopt;
  }
  if (std::array<double, 2> gaps{}; layout == kPsdTextDynamicLinesRead && stream >> gaps[0] >> gaps[1] &&
                                    std::isfinite(gaps[0]) && std::isfinite(gaps[1])) {
    mark.gaps = gaps;
  }
  return mark;
}

bool node_has_class(const EngineNode& node, std::string_view name) {
  const auto* tag = node.find("99");
  return tag != nullptr && tag->name() == name;
}

template <typename Visitor>
void visit_nodes_of_class(const EngineNode& node, std::string_view name, const Visitor& visitor, int depth = 0) {
  if (depth > kMaximumLayoutDepth) {
    return;
  }
  if (node.is_dict()) {
    if (node_has_class(node, name)) {
      visitor(node);
      return;
    }
    for (const auto& entry : node.dict) {
      visit_nodes_of_class(entry.value, name, visitor, depth + 1);
    }
  } else if (node.is_list()) {
    for (const auto& child : node.list) {
      visit_nodes_of_class(child, name, visitor, depth + 1);
    }
  }
}

double node_number(const EngineNode& node, std::initializer_list<std::string_view> path, double fallback) {
  const auto* child = node.at_path(path);
  const auto value = child != nullptr ? child->number() : std::nullopt;
  return value && std::isfinite(*value) ? *value : fallback;
}

// A glyph group's advance: its glyph runs end in the width they have together.
double glyph_group_advance(const EngineNode& group) {
  const auto* runs = group.find("6");
  if (runs == nullptr || !runs->is_list()) {
    return 0.0;
  }
  double advance = 0.0;
  for (const auto& run : runs->list) {
    const auto* positions = run.at_path({"21", "1"});
    if (positions != nullptr && positions->is_list() && !positions->list.empty()) {
      const auto value = positions->list.back().number();
      advance += value && std::isfinite(*value) ? *value : 0.0;
    }
  }
  return advance;
}

bool is_line_end_space(std::uint16_t unit) {
  return unit == 0x0020U || unit == 0x0009U || unit == 0x3000U;
}

const PsdTextParagraphRun* paragraph_at(const std::vector<PsdTextParagraphRun>& paragraphs, int position) {
  for (const auto& paragraph : paragraphs) {
    if (position < paragraph.start + paragraph.length) {
      return &paragraph;
    }
  }
  return paragraphs.empty() ? nullptr : &paragraphs.back();
}

enum class Side { Left, Center, Right };

// /Justification is relative to the paragraph's direction (GitHub issue 683).
Side paragraph_side(const PsdTextParagraphRun& paragraph) {
  const auto aligned = paragraph.justification >= 3 ? (paragraph.justification - 3) % 3 : paragraph.justification;
  if (aligned == 2) {
    return Side::Center;
  }
  return (aligned == 1) != (paragraph.direction == "rtl") ? Side::Right : Side::Left;
}

int justification_for_side(Side side, const PsdTextParagraphRun& paragraph) {
  if (side == Side::Center) {
    return 2;
  }
  return (side == Side::Right) != (paragraph.direction == "rtl") ? 1 : 0;
}

std::vector<DynamicTextLine> cached_dynamic_text_lines(const EngineNode& object) {
  std::vector<DynamicTextLine> lines;
  const auto* cache = object.at_path({"1", "2"});
  if (cache == nullptr) {
    return lines;
  }
  visit_nodes_of_class(*cache, "L", [&lines](const EngineNode& node) {
    DynamicTextLine line;
    line.baseline = node_number(node, {"10"}, 0.0);
    bool any_segment = false;
    if (const auto* segments = node.find("6"); segments != nullptr && segments->is_list()) {
      for (const auto& segment : segments->list) {
        const auto* start = segment.find("16");
        const auto* length = segment.at_path({"15", "0"});
        const auto start_value = start != nullptr ? start->integer() : std::nullopt;
        const auto length_value = length != nullptr ? length->integer() : std::nullopt;
        if (!start_value || !length_value || *start_value < 0 || *length_value < 0 || *start_value > (1 << 28) ||
            *length_value > (1 << 28)) {
          continue;
        }
        const auto first = static_cast<int>(*start_value);
        line.start = any_segment ? std::min(line.start, first) : first;
        line.length += static_cast<int>(*length_value);
        any_segment = true;
      }
    }
    bool any_words = false;
    bool any_group = false;
    visit_nodes_of_class(node, "GG", [&](const EngineNode& group) {
      const auto scale = node_number(group, {"11", "2"}, 1.0);
      // Only letters have a cap height (/11/7), and only an empty line's group has no origin.
      const auto* origin = group.at_path({"0", "0"});
      const bool words = origin != nullptr && origin->is_list() && !origin->list.empty() &&
                         group.at_path({"11", "7"}) != nullptr;
      if (!any_group || (words && !any_words)) {
        line.scale = scale;
      }
      any_group = true;
      if (!words) {
        return;
      }
      const auto left = origin->list.front().number().value_or(0.0);
      const auto right = left + glyph_group_advance(group);
      line.left = any_words ? std::min(line.left, left) : left;
      line.right = any_words ? std::max(line.right, right) : right;
      any_words = true;
    });
    if (any_segment) {
      lines.push_back(line);
    }
  });
  return lines;
}

}  // namespace

std::string dynamic_text_descriptor_shape(const DescriptorObject& text_descriptor) {
  // Photoshop 2025 names a shape on every text it writes: `TxNM`, none, on text that has no such layout.
  constexpr std::array<std::string_view, 4> kShapes{kDynamicTextBlockShape, "TxCR", "TxSU", "TxSD"};
  const auto* shape = descriptor_value(text_descriptor, "TxMg");
  const bool named = shape != nullptr && shape->type == DescriptorValue::Type::Enum &&
                     std::find(kShapes.begin(), kShapes.end(), shape->enum_value) != kShapes.end();
  return named ? shape->enum_value : std::string{};
}

bool text_frame_is_dynamic(const EngineNode& frame) {
  const auto* flag = frame.at_path({"0", "2", "15"});
  return flag != nullptr && flag->boolean().value_or(false);
}

DynamicTextLayout dynamic_text_layout(const EngineNode& object, const EngineNode& frame) {
  DynamicTextLayout layout;
  const auto* shape = frame.at_path({"0", "2", "16"});
  layout.block = shape != nullptr && shape->integer() == 1;
  // The gaps are there only when they are not the defaults.
  layout.word_gap = node_number(frame, {"0", "2", "18", "1"}, layout.word_gap);
  layout.line_gap = node_number(frame, {"0", "2", "18", "0"}, layout.line_gap);
  layout.lines = cached_dynamic_text_lines(object);
  return layout;
}

std::optional<DynamicTextAsPointText> dynamic_block_as_point_text(
    std::string_view text, const std::vector<PsdTextStyleRun>& runs, const std::vector<PsdTextParagraphRun>& paragraphs,
    const std::vector<DynamicTextLine>& cached_lines, double word_gap) {
  auto units = utf8_to_utf16(text);
  std::replace(units.begin(), units.end(), std::uint16_t{0x2028U}, std::uint16_t{u'\n'});  // kTextListLineBreak
  const auto text_length = static_cast<int>(units.size());
  if (text_length == 0 || runs.empty() || cached_lines.empty() || !std::isfinite(word_gap)) {
    return std::nullopt;
  }
  // The engine text ends in a paragraph end, and may end in empty paragraphs, which the layer's text drops.
  std::vector<DynamicTextLine> lines;
  int covered = 0;
  for (const auto& line : cached_lines) {
    if (line.start >= text_length) {
      break;
    }
    if (line.start != covered || line.length <= 0 || !std::isfinite(line.left) || !std::isfinite(line.right) ||
        !std::isfinite(line.baseline) || !(line.scale > 0.001) || !(line.scale < 10000.0) ||
        (!lines.empty() && !(line.baseline > lines.back().baseline))) {
      return std::nullopt;
    }
    covered = line.start + line.length;
    lines.push_back(line);
  }
  if (covered < text_length) {
    return std::nullopt;
  }

  DynamicTextAsPointText result;
  std::vector<std::uint16_t> new_units;
  new_units.reserve(units.size() + lines.size());
  // Photoshop draws every space `word_gap` times as wide. The scale of a run cannot be zero.
  const auto space_scale = std::clamp(word_gap, 0.02, 10.0);
  const bool scales_spaces = std::abs(space_scale - 1.0) > 0.0005;
  const auto run_at = [&runs](int position) {
    std::size_t index = 0;
    while (index + 1U < runs.size() && position >= runs[index].start + runs[index].length) {
      ++index;
    }
    return index;
  };
  const auto* first_paragraph = paragraph_at(paragraphs, 0);
  // Every line fills the same width, so the alignment of a Block never shows. One anchor serves every line of
  // point text: they all take the first paragraph's side.
  const auto side = first_paragraph != nullptr ? paragraph_side(*first_paragraph) : Side::Left;
  const auto reference = [side](const DynamicTextLine& line) {
    return side == Side::Left ? line.left : side == Side::Right ? line.right : (line.left + line.right) / 2.0;
  };
  double lowest = reference(lines.front());
  double highest = lowest;
  for (const auto& line : lines) {
    lowest = std::min(lowest, reference(line));
    highest = std::max(highest, reference(line));
  }
  const double anchor_x = side == Side::Left ? lowest : side == Side::Right ? highest : (lowest + highest) / 2.0;
  result.anchor = {anchor_x, lines.front().baseline};

  for (std::size_t index = 0; index < lines.size(); ++index) {
    const auto& line = lines[index];
    const bool last = index + 1U == lines.size();
    const auto line_begin = static_cast<int>(new_units.size());
    std::size_t current_run = runs.size();
    std::size_t current_line = lines.size();
    bool current_space = false;
    // `styled` is the line whose size and leading the character has.
    const auto append = [&](std::uint16_t unit, int source, std::size_t styled) {
      const auto run_index = run_at(source);
      const bool space = scales_spaces && unit == 0x0020U;
      if (run_index != current_run || styled != current_line || space != current_space) {
        auto run = runs[run_index];
        run.start = static_cast<int>(new_units.size());
        run.length = 0;
        run.size *= lines[styled].scale;
        run.baseline_shift *= lines[styled].scale;
        if (styled == 0U) {
          run.leading.reset();
          run.auto_leading = true;
        } else {
          run.leading = lines[styled].baseline - lines[styled - 1U].baseline;
          run.auto_leading = false;
        }
        if (space) {
          run.horizontal_scale = std::clamp(run.horizontal_scale * space_scale, 0.02, 10.0);
        }
        result.runs.push_back(std::move(run));
        current_run = run_index;
        current_line = styled;
        current_space = space;
      }
      new_units.push_back(unit);
      ++result.runs.back().length;
    };
    // Patchy's text has an empty line's size and leading in the line break before it.
    const bool before_empty = !last && lines[index + 1U].length == 1 &&
                              units[static_cast<std::size_t>(lines[index + 1U].start)] == u'\n';
    const auto append_break = [&](int source) {
      append(u'\n', before_empty ? lines[index + 1U].start : source, before_empty ? index + 1U : index);
    };
    const auto line_end = std::min(line.start + line.length, text_length);
    for (int position = line.start; position < line_end; ++position) {
      const auto unit = units[static_cast<std::size_t>(position)];
      // A line Photoshop broke itself ends in the space it broke at.
      if (!last && position + 1 == line_end && (unit == u'\n' || is_line_end_space(unit))) {
        append_break(position);
      } else {
        append(unit, position, index);
      }
    }
    if (!last && new_units.back() != u'\n') {
      append_break(line_end - 1);
    }
    const auto* source_paragraph = paragraph_at(paragraphs, line.start);
    auto paragraph = source_paragraph != nullptr ? *source_paragraph : PsdTextParagraphRun{};
    paragraph.start = line_begin;
    paragraph.length = static_cast<int>(new_units.size()) - line_begin;
    paragraph.justification = justification_for_side(side, paragraph);
    paragraph.list = {};  // Photoshop keeps a list's setting here, but draws no markers
    paragraph.first_line_indent = 0.0;
    paragraph.space_before = 0.0;
    paragraph.space_after = 0.0;
    // Photoshop lines up the ink, not the advance boxes: the difference is each line's own indent. Centered
    // point text takes no indents there, so its lines miss by a pixel or so, half the spread of their middles.
    const auto inset = std::abs(reference(line) - anchor_x);
    paragraph.start_indent = side == Side::Left ? inset : 0.0;
    paragraph.end_indent = side == Side::Right ? inset : 0.0;
    result.paragraphs.push_back(std::move(paragraph));
  }
  result.text = utf16_units_to_utf8(new_units);
  return result;
}

void apply_dynamic_block_layout(LayerRecord& record, const std::vector<PsdTextStyleRun>& runs,
                                const std::vector<PsdTextParagraphRun>& paragraphs,
                                const DynamicTextLayout& layout) {
  if (!record.text.has_value() || !record.text_geometry.has_value()) {
    return;
  }
  if (record.text_geometry->dynamic_shape.empty()) {
    record.text_geometry->dynamic_shape = layout.block ? kDynamicTextBlockShape : std::string_view("frame");
  }
  if (!layout.block || record.text_geometry->vertical) {
    return;
  }
  auto converted = dynamic_block_as_point_text(*record.text, runs, paragraphs, layout.lines, layout.word_gap);
  if (!converted.has_value()) {
    return;
  }
  record.text = std::move(converted->text);
  record.text_runs = serialize_patchy_text_runs(converted->runs);
  record.text_paragraph_runs = serialize_patchy_paragraph_runs(converted->paragraphs);
  record.text_html = html_from_text_runs(*record.text, converted->runs, converted->paragraphs);
  record.text_size = std::clamp(static_cast<int>(std::lround(converted->runs.front().size)), 1, kMaxTextSizePixels);
  record.text_box.reset();
  record.text_dynamic_anchor = converted->anchor;
  record.text_dynamic_gaps = {layout.word_gap, layout.line_gap};
  // Point text has its origin on the first baseline, a Block at its corner.
  const auto [dx, dy] = converted->anchor;
  auto& geometry = *record.text_geometry;
  geometry.transform[4] += geometry.transform[0] * dx + geometry.transform[2] * dy;
  geometry.transform[5] += geometry.transform[1] * dx + geometry.transform[3] * dy;
  for (auto* bounds : {&geometry.bounds, &geometry.bounding_box, &geometry.box_bounds}) {
    bounds->left -= dx;
    bounds->right -= dx;
    bounds->top -= dy;
    bounds->bottom -= dy;
  }
  if (geometry.warp.has_value()) {
    geometry.warp->bounds_left -= dx;
    geometry.warp->bounds_right -= dx;
    geometry.warp->bounds_top -= dy;
    geometry.warp->bounds_bottom -= dy;
  }
}

std::optional<std::array<double, 2>> dynamic_text_gaps(const Layer& layer) {
  const auto mark = dynamic_text_mark(layer);
  return mark.has_value() ? mark->gaps : std::nullopt;
}

void mark_layer_dynamic_text(Layer& layer, std::string_view shape, bool lines_read, std::array<double, 2> anchor,
                             std::array<double, 2> gaps) {
  std::ostringstream stream;
  stream.imbue(std::locale::classic());
  stream << shape << ' ' << (lines_read ? kPsdTextDynamicLinesRead : kPsdTextDynamicLinesUnread) << ' '
         << std::setprecision(17) << anchor[0] << ' ' << anchor[1] << ' ' << dynamic_text_content_digest(layer)
         << ' ' << gaps[0] << ' ' << gaps[1];
  layer.metadata()[kLayerMetadataPsdTextDynamic] = stream.str();
}

bool layer_keeps_dynamic_text(const Layer& layer) {
  // A text edit drops the file's transform with the rest of its source.
  if (!layer.metadata().contains(kLayerMetadataPsdTextTransform)) {
    return false;
  }
  const auto mark = dynamic_text_mark(layer);
  return mark.has_value() && mark->digest == dynamic_text_content_digest(layer) &&
         std::any_of(layer.unknown_psd_blocks().begin(), layer.unknown_psd_blocks().end(),
                     [](const UnknownPsdBlock& block) { return block.key == "TySh"; });
}

bool dynamic_text_object_is_of_layer(const Layer& layer, std::string_view object_text) {
  const auto& blocks = layer.unknown_psd_blocks();
  const auto block = std::find_if(blocks.begin(), blocks.end(),
                                  [](const UnknownPsdBlock& candidate) { return candidate.key == "TySh"; });
  const auto text = block != blocks.end() ? extract_engine_data_text(block->payload) : std::nullopt;
  // The two spell line ends their own ways.
  const auto letters = [](std::string_view value) {
    std::string result;
    std::copy_if(value.begin(), value.end(), std::back_inserter(result),
                 [](char ch) { return ch != '\r' && ch != '\n' && ch != '\x03'; });
    return result;
  };
  return text.has_value() && letters(*text) == letters(object_text);
}

std::optional<std::vector<std::uint8_t>> dynamic_type_tool_payload_for_layer(const Layer& layer) {
  if (!layer_keeps_dynamic_text(layer)) {
    return std::nullopt;
  }
  std::optional<LayerAffineTransform> transform;
  for (const auto* key : {kLayerMetadataTextTransform, kLayerMetadataPsdTextTransform}) {
    if (const auto stored = layer.metadata().find(key); stored != layer.metadata().end()) {
      transform = parse_layer_affine_transform(stored->second);
      break;
    }
  }
  const auto& blocks = layer.unknown_psd_blocks();
  const auto block = std::find_if(blocks.begin(), blocks.end(),
                                  [](const UnknownPsdBlock& candidate) { return candidate.key == "TySh"; });
  constexpr std::size_t kTransformOffset = 2U;
  if (!transform.has_value() || block->payload.size() < kTransformOffset + 6U * 8U) {
    return std::nullopt;
  }
  // The file's text space has its origin at the Block's corner, the layer's at the first line's anchor.
  const auto anchor = dynamic_text_mark(layer)->anchor;
  auto values = *transform;
  values[4] -= values[0] * anchor[0] + values[2] * anchor[1];
  values[5] -= values[1] * anchor[0] + values[3] * anchor[1];
  auto payload = block->payload;
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (!std::isfinite(values[index])) {
      return std::nullopt;
    }
    const auto bits = std::bit_cast<std::uint64_t>(values[index]);
    for (std::size_t byte = 0; byte < 8U; ++byte) {
      payload[kTransformOffset + index * 8U + byte] = static_cast<std::uint8_t>(bits >> (56U - byte * 8U));
    }
  }
  return payload;
}

}  // namespace patchy::psd
