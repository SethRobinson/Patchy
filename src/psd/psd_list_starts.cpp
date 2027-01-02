// Image resource 4218: the start numbers of numbered list items (docs/text-lists.md, "Start numbers").
// Photoshop's records hold a paragraph's list style and level and no number of its own, so a layer's numbers
// stand here beside the style and level of every paragraph. They come back only while the layer's paragraphs
// are still those: another program may have put the lists somewhere else.
#include "psd/psd_io_internal.hpp"

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_lists.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_text_runs.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace patchy::psd {

namespace {

constexpr std::uint32_t kMaximumEntries = 32767;
constexpr std::uint32_t kMaximumParagraphs = 1U << 20U;
constexpr std::size_t kParagraphBytes = 4;
constexpr std::uint8_t kNoList = 0xFF;

bool starts_anywhere(const std::vector<TextList>& lists) {
  return std::any_of(lists.begin(), lists.end(), [](const TextList& list) { return list.start > 0; });
}

// Where each paragraph of the layer's text starts, in UTF-16 units.
std::vector<int> paragraph_starts(const Layer& layer) {
  std::vector<int> starts{0};
  const auto text = utf8_to_utf16(layer.metadata().at(kLayerMetadataText));
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] == '\n' || text[index] == '\r') {
      starts.push_back(static_cast<int>(index) + 1);
    }
  }
  return starts;
}

// The list of every paragraph; one that no run covers has none.
std::vector<TextList> paragraph_lists(const Layer& layer) {
  const auto starts = paragraph_starts(layer);
  const auto runs = text_paragraph_runs_from_layer(layer);
  std::vector<TextList> lists(starts.size());
  auto run = runs.begin();
  for (std::size_t index = 0; index < starts.size(); ++index) {
    while (run != runs.end() && run->start + run->length <= starts[index] && run->start != starts[index]) {
      ++run;
    }
    if (run != runs.end() && run->start <= starts[index]) {
      lists[index] = normalized_text_list(run->list);
    }
  }
  return lists;
}

template <typename Visitor>
void visit_layers(const std::vector<Layer>& layers, const Visitor& visitor) {
  for (const auto& layer : layers) {
    visitor(layer);
    visit_layers(layer.children(), visitor);
  }
}

}  // namespace

bool layer_has_list_starts_resource(const Layer& layer) {
  const auto& metadata = layer.metadata();
  const auto runs = metadata.find(kLayerMetadataTextParagraphRuns);
  return runs != metadata.end() && runs->second.find("liststart:") != std::string::npos &&
         metadata.contains(kLayerMetadataText) && layer_is_text(layer) && starts_anywhere(paragraph_lists(layer));
}

std::vector<std::uint8_t> list_starts_resource(const Document& document) {
  BigEndianWriter entries;
  std::uint32_t count = 0;
  visit_layers(document.layers(), [&](const Layer& layer) {
    const auto id = photoshop_layer_id(layer);
    if (!id.has_value() || count >= kMaximumEntries || !layer_has_list_starts_resource(layer)) {
      return;
    }
    const auto lists = paragraph_lists(layer);
    if (lists.size() > kMaximumParagraphs) {
      return;
    }
    entries.write_u32(*id);
    entries.write_u32(static_cast<std::uint32_t>(lists.size()));
    for (const auto& list : lists) {
      entries.write_u8(list.none() ? kNoList : static_cast<std::uint8_t>(list.style));
      entries.write_u8(static_cast<std::uint8_t>(list.level));
      entries.write_u16(static_cast<std::uint16_t>(list.start));
    }
    ++count;
  });
  if (count == 0) {
    return {};
  }
  BigEndianWriter payload;
  payload.write_u32(kPatchyListStartsMagic);
  payload.write_u16(1);
  payload.write_u16(0);
  payload.write_u32(count);
  payload.write_bytes(entries.bytes());
  return payload.bytes();
}

void apply_list_starts_resource(Document& document, std::span<const std::uint8_t> payload) {
  if (payload.size() < 12) {
    return;
  }
  BigEndianReader reader(payload);
  if (reader.read_u32() != kPatchyListStartsMagic || reader.read_u16() != 1 || reader.read_u16() != 0) {
    return;
  }
  const auto count = reader.read_u32();
  if (count > kMaximumEntries) {
    return;
  }
  // The whole record is validated before any layer changes.
  std::map<std::uint32_t, std::vector<TextList>> entries;
  for (std::uint32_t index = 0; index < count; ++index) {
    if (reader.remaining() < 8) {
      return;
    }
    const auto id = reader.read_u32();
    const auto paragraphs = reader.read_u32();
    if (id == 0 || paragraphs > kMaximumParagraphs ||
        reader.remaining() < static_cast<std::size_t>(paragraphs) * kParagraphBytes) {
      return;
    }
    std::vector<TextList> lists;
    lists.reserve(paragraphs);
    for (std::uint32_t paragraph = 0; paragraph < paragraphs; ++paragraph) {
      const auto style = reader.read_u8();
      const int level = reader.read_u8();
      const int start = reader.read_u16();
      const TextList list{style == kNoList ? TextListStyle::None : text_list_style_from_index(style), level, start};
      if ((list.none() && style != kNoList) || list != normalized_text_list(list)) {
        return;
      }
      lists.push_back(list);
    }
    if (!starts_anywhere(lists) || !entries.emplace(id, std::move(lists)).second) {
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
  for (const auto& [id, saved] : entries) {
    const auto found = layers_by_native_id.find(id);
    if (found == layers_by_native_id.end() || found->second.size() != 1) {
      continue;
    }
    const auto* layer = std::as_const(document).find_layer(found->second.front());
    // Dynamic text is known by a digest that covers the paragraph runs (psd_dynamic_text.cpp).
    if (layer == nullptr || !layer_is_text(*layer) || !layer->metadata().contains(kLayerMetadataText) ||
        layer_is_photoshop_dynamic_text(*layer)) {
      continue;
    }
    auto now = paragraph_lists(*layer);
    const auto same_list = [](const TextList& left, const TextList& right) {
      return left.style == right.style && left.level == right.level;
    };
    if (!std::equal(now.begin(), now.end(), saved.begin(), saved.end(), same_list)) {
      continue;
    }
    const auto starts = paragraph_starts(*layer);
    auto runs = text_paragraph_runs_from_layer(*layer);
    bool placed = true;
    for (std::size_t paragraph = 0; paragraph < saved.size(); ++paragraph) {
      if (saved[paragraph].start == 0) {
        continue;
      }
      const auto run = std::find_if(runs.begin(), runs.end(),
                                    [at = starts[paragraph]](const auto& candidate) { return candidate.start == at; });
      // One run a paragraph is how every text layer is read.
      placed = placed && run != runs.end() &&
               (paragraph + 1U == saved.size() || run->start + run->length <= starts[paragraph + 1U]);
      if (placed) {
        run->list.start = saved[paragraph].start;
      }
    }
    if (placed) {
      auto text = serialize_patchy_paragraph_runs(runs);
      document.find_layer(found->second.front())->metadata()[kLayerMetadataTextParagraphRuns] = std::move(text);
    }
  }
}

}  // namespace patchy::psd
