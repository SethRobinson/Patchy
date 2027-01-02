#include "ui/text_find_replace.hpp"

#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/text_area.hpp"
#include "ui/text_list_markers.hpp"

#include <QChar>
#include <QTextCursor>
#include <QTextDocument>

#include <algorithm>
#include <functional>
#include <unordered_set>
#include <utility>

namespace patchy::ui {

namespace {

bool is_break_character(QChar ch) {
  return ch == QLatin1Char('\n') || ch == QLatin1Char('\r') || ch == QChar(0x2028) || ch == QChar(0x2029) ||
         ch == QChar(0x0003);
}

// Every break spelled as one '\n', position for position.
QString with_plain_breaks(QString text) {
  for (auto& ch : text) {
    if (is_break_character(ch)) {
      ch = QLatin1Char('\n');
    }
  }
  return text;
}

// The needle as it is compared: "\r\n" is one break.
QString normalized_needle(QString needle) {
  needle.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  return with_plain_breaks(std::move(needle));
}

bool is_word_code_point(char32_t code_point) {
  if (code_point == U'_') {
    return true;
  }
  return QChar::isLetterOrNumber(code_point) || QChar::isMark(code_point);
}

// The code point that ends just before `index`, or 0 at the start of the text.
char32_t code_point_before(const QString& text, int index) {
  if (index <= 0) {
    return 0;
  }
  const auto low = text.at(index - 1);
  if (low.isLowSurrogate() && index >= 2 && text.at(index - 2).isHighSurrogate()) {
    return QChar::surrogateToUcs4(text.at(index - 2), low);
  }
  return low.unicode();
}

// The code point that starts at `index`, or 0 at the end of the text.
char32_t code_point_at(const QString& text, int index) {
  if (index < 0 || index >= text.size()) {
    return 0;
  }
  const auto high = text.at(index);
  if (high.isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate()) {
    return QChar::surrogateToUcs4(high, text.at(index + 1));
  }
  return high.unicode();
}

bool match_is_whole_word(const QString& text, int start, int length) {
  const int end = start + length;
  // An end of the match that is itself a word character must sit on a word boundary; an end
  // that is punctuation or a space is one already.
  if (is_word_code_point(code_point_at(text, start)) && is_word_code_point(code_point_before(text, start))) {
    return false;
  }
  if (is_word_code_point(code_point_before(text, end)) && is_word_code_point(code_point_at(text, end))) {
    return false;
  }
  return true;
}

}  // namespace

std::vector<TextFindMatch> find_text_matches(const QString& text, const QString& needle,
                                             const TextFindOptions& options) {
  std::vector<TextFindMatch> matches;
  const auto wanted = normalized_needle(needle);
  if (wanted.isEmpty() || text.isEmpty()) {
    return matches;
  }
  const auto haystack = with_plain_breaks(text);
  const auto sensitivity = options.match_case ? Qt::CaseSensitive : Qt::CaseInsensitive;
  const int length = static_cast<int>(wanted.size());
  int from = 0;
  while (from <= haystack.size() - length) {
    const int found = static_cast<int>(haystack.indexOf(wanted, from, sensitivity));
    if (found < 0) {
      break;
    }
    if (options.whole_words && !match_is_whole_word(haystack, found, length)) {
      from = found + 1;
      continue;
    }
    matches.push_back(TextFindMatch{found, length});
    from = found + length;
  }
  return matches;
}

QString text_document_search_text(const QTextDocument& document) {
  // toRawText keeps one character per position: U+2029 between blocks, U+2028 for a line
  // break inside one. The last block has no separator after it.
  return document.toRawText();
}

std::vector<TextFindMatch> find_text_matches(const QTextDocument& document, const QString& needle,
                                             const TextFindOptions& options) {
  return find_text_matches(text_document_search_text(document), needle, options);
}

void replace_text_range(QTextDocument& document, int start, int length, const QString& replacement) {
  const int last = std::max(0, document.characterCount() - 1);
  start = std::clamp(start, 0, last);
  length = std::clamp(length, 0, last - start);
  if (length <= 0) {
    return;
  }
  // charFormat() answers for the character before the cursor: the first one replaced.
  QTextCursor first(&document);
  first.setPosition(start + 1);
  const auto format = first.charFormat();
  QTextCursor cursor(&document);
  cursor.beginEditBlock();
  cursor.setPosition(start);
  cursor.setPosition(start + length, QTextCursor::KeepAnchor);
  if (replacement.isEmpty()) {
    cursor.removeSelectedText();
  } else {
    cursor.insertText(replacement, format);
    keep_list_start_with_first_paragraph(document, start, cursor.position());
  }
  cursor.endEditBlock();
}

int replace_text_matches(QTextDocument& document, const QString& needle, const QString& replacement,
                         const TextFindOptions& options) {
  const auto matches = find_text_matches(document, needle, options);
  if (matches.empty()) {
    return 0;
  }
  QTextCursor block(&document);
  block.beginEditBlock();
  for (auto match = matches.rbegin(); match != matches.rend(); ++match) {
    replace_text_range(document, match->start, match->length, replacement);
  }
  block.endEditBlock();
  return static_cast<int>(matches.size());
}

QString stored_layer_text(const Layer& layer) {
  if (!layer_is_text(layer)) {
    return {};
  }
  const auto found = layer.metadata().find(kLayerMetadataText);
  return found == layer.metadata().end() ? QString() : QString::fromStdString(found->second);
}

std::vector<LayerId> text_layers_for_search(const Document& document, const std::vector<LayerId>* within) {
  std::vector<LayerId> ids;
  std::unordered_set<LayerId> wanted;
  if (within != nullptr) {
    wanted.insert(within->begin(), within->end());
  }
  // The Layers panel lists the last layer of each list first.
  const std::function<void(const std::vector<Layer>&, bool)> visit = [&](const std::vector<Layer>& layers,
                                                                         bool inside_wanted_group) {
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
      const bool included = within == nullptr || inside_wanted_group || wanted.contains(layer->id());
      if (included && layer_is_text(*layer)) {
        ids.push_back(layer->id());
      }
      if (!layer->children().empty()) {
        visit(layer->children(), within != nullptr && included);
      }
    }
  };
  visit(document.layers(), false);
  return ids;
}

bool text_layer_refuses_text_edits(const Document& document, LayerId id) {
  const auto* layer = document.find_layer(id);
  return layer == nullptr || text_geometry_is_protected(*layer) ||
         (layer_effective_lock_flags(document.layers(), id) & kLayerLockImagePixels) != kLayerLockNone;
}

TextFindCounts count_text_in_layers(const Document& document, const QString& find, const TextFindOptions& options,
                                    const std::vector<LayerId>& layers) {
  TextFindCounts counts;
  if (find.isEmpty()) {
    return counts;
  }
  std::unordered_set<LayerId> seen;
  for (const auto id : layers) {
    const auto* layer = document.find_layer(id);
    if (layer == nullptr || !layer_is_text(*layer) || !seen.insert(id).second) {
      continue;
    }
    const auto matches = static_cast<int>(find_text_matches(stored_layer_text(*layer), find, options).size());
    if (matches == 0) {
      continue;
    }
    if (text_layer_refuses_text_edits(document, id)) {
      counts.locked_matches += matches;
      ++counts.locked_layers;
    } else {
      counts.matches += matches;
      ++counts.layers;
    }
  }
  return counts;
}

}  // namespace patchy::ui
