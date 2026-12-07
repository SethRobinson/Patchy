#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <string>

namespace patchy::pdf {

// Text whose font does not say which characters its codes are: no /ToUnicode, no encoding
// with glyph names. Illustrator writes Kozuka Gothic, Adobe Song and its other CJK fonts
// that way, because their CIDs follow one of Adobe's character collections, whose meaning
// this reader does not carry (docs/pdf-import-fonts.md). A span is the glyphs between two
// points of the page, in the order the content stream shows them.
struct UnmappedTextSpan {
  // A point inside the first glyph and one inside the last, in the page's user space (PDF
  // units, y up, as the file writes them). The second sits in the right half of its glyph.
  std::array<double, 2> first{};
  std::array<double, 2> last{};
  // How many glyphs the span holds, both ends included.
  std::size_t glyphs{0};
};
// What a reader of the page would get for the span, as UTF-8; empty when it cannot say.
// The app asks the PDF library it already draws flattened pages with.
using UnmappedTextResolver = std::function<std::string(const UnmappedTextSpan&)>;

}  // namespace patchy::pdf
