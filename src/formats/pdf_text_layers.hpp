#pragma once

#include "formats/pdf_content.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

// What the editable PDF import makes of the interpreter's text runs before they become
// layers (docs/pdf-import-text.md): runs that carry on along one baseline are one line, lines
// that follow each other evenly are one block, and a page's text layers list from the top of
// the page down where that changes nothing that is drawn. Qt-free.

namespace patchy::pdf {

// An upright box in document pixels.
struct InkBox {
  double left{0.0};
  double top{0.0};
  double right{0.0};
  double bottom{0.0};

  [[nodiscard]] bool overlaps(const InkBox& other) const noexcept {
    return left < other.right && other.left < right && top < other.bottom && other.top < bottom;
  }
  void unite(const InkBox& other) noexcept;
};

// Where a run can put ink: its advance, the heights of its letters and the font's ascent and
// descent, with room for a letter that reaches past its advance.
[[nodiscard]] InkBox text_run_box(const TextRun& run);

// True when a clip cannot cut anything inside `box`: it is made of upright rectangles that
// each hold the whole box, give or take `slack` pixels. No clip at all is true as well.
[[nodiscard]] bool clip_contains(const VectorPath& clip, const InkBox& box, double slack);

// A run in a line. `start` is where it begins along the line's baseline and `scale` is its em,
// both in ems of the line's first run.
struct RunPiece {
  TextRun run;
  double start{0.0};
  double scale{1.0};
};

struct RunLine {
  std::vector<RunPiece> pieces;
  // Where the last run's advance ends, in ems of the first run.
  [[nodiscard]] double end() const;
  // Spaces alone: nothing to see or to edit.
  [[nodiscard]] bool blank() const;
};

// What the lines of a block have in common: their left edge, their center or their right edge.
enum class LineAlign { Left, Center, Right };

// One text layer: lines under each other. `leading` is the distance from baseline to baseline
// in ems of the first run, zero for a single line. `anchor` is where the shared edge or center
// lies along the first line's baseline, in ems of the first run from its start: zero for a left
// edge. The lines of a centered or right aligned block end at their last letter, without the
// spaces after it.
struct TextBlock {
  std::vector<RunLine> lines;
  double leading{0.0};
  LineAlign align{LineAlign::Left};
  double anchor{0.0};
};

// Gathers the runs painted one straight after the other and splits them into text layers, in
// the order they were painted. The caller takes the blocks before anything else is painted.
// A line of spaces (a word processor's empty paragraph) is no block.
class TextBlockBuilder {
public:
  void add(const TextRun& run);
  [[nodiscard]] std::vector<TextBlock> take();

private:
  std::vector<RunLine> lines_;
};

// A layer as the ordering sees it, bottom of the stack first.
struct StackedLayer {
  InkBox box;
  // Set for a text layer: the start of its first baseline.
  struct Text {
    double x{0.0};
    double y{0.0};
    double em{0.0};  // its size in document pixels
    std::size_t characters{0};
    // Vertical writing and lettering along a path arrive as one layer per character: such
    // neighbours keep their reading order instead of sorting by height.
    bool one_character{false};
    // The color of plain opaque text; two such layers of one color can change places even
    // where their boxes touch.
    std::optional<RgbColor> plain_color;
  };
  std::optional<Text> text;
};

// The order (indices into `layers`, bottom of the stack first) that lists the text layers from
// the top of the page down, as far as that is possible without moving a layer past something
// its box overlaps. Artwork with some text in it keeps the order it was painted in: there the
// text belongs with the shapes around it.
[[nodiscard]] std::vector<std::size_t> text_layers_top_down(std::span<const StackedLayer> layers);

}  // namespace patchy::pdf
