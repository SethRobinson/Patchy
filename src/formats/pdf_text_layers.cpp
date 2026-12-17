#include "formats/pdf_text_layers.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <string_view>
#include <utility>

namespace patchy::pdf {

namespace {

// How far off a line's baseline the next run may start, in ems: the rounding of the file's
// numbers (LibreOffice writes twentieths of a point).
constexpr double kBaselineSlackEm = 0.02;
// The space between two runs of one line, in ems: kerning as the interpreter joins it
// (kRunJoinAlongEm), then up to a word gap. A wider gap is a tab or a column.
constexpr double kKerningEm = 0.15;
constexpr double kWordGapEm = 0.5;
// Lines of one block: their edges (or centers) and their steps agree this closely, and a step lies
// between overprinting and the space between paragraphs (one and a half line spacing is 1.7
// to 1.85 em).
constexpr double kLineSlackEm = 0.02;
constexpr double kMinimumStepEm = 0.8;
constexpr double kMaximumStepEm = 1.85;
// Ink beyond a font's declared ascent and descent, for a clip that stops exactly there.
constexpr double kClipSlackEm = 0.02;
// Text a page needs for every object that is no thin rule to count as a page of text: below
// that it is a drawing with words in it.
constexpr std::size_t kCharactersPerObject = 4;
// A cap on a quadratic walk; a page is far below it.
constexpr std::size_t kMaximumOrderedLayers = 20000;

char32_t next_code_point(std::string_view utf8, std::size_t& index) {
  const auto lead = static_cast<unsigned char>(utf8[index]);
  const std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
  char32_t code = length == 1 ? lead : lead & (0xFFU >> (length + 1));
  for (std::size_t offset = 1; offset < length && index + offset < utf8.size(); ++offset) {
    code = (code << 6) | (static_cast<unsigned char>(utf8[index + offset]) & 0x3FU);
  }
  index += length;
  return code;
}

bool is_space(char32_t code) {
  return code == U' ' || code == 0xA0 || code == 0x3000;
}

// Letters written from right to left: the file places them in the order they are drawn, which
// is not the order a joined text would read in.
bool is_right_to_left(char32_t code) {
  return (code >= 0x0590 && code <= 0x08FF) || (code >= 0xFB1D && code <= 0xFDFF) ||
         (code >= 0xFE70 && code <= 0xFEFF) || (code >= 0x10800 && code <= 0x10FFF) ||
         (code >= 0x1E800 && code <= 0x1EFFF);
}

struct TextFacts {
  std::size_t characters{0};
  std::size_t visible{0};
  bool ascii{true};
  bool right_to_left{false};
};

TextFacts text_facts(std::string_view utf8) {
  TextFacts facts;
  for (std::size_t index = 0; index < utf8.size();) {
    const char32_t code = next_code_point(utf8, index);
    ++facts.characters;
    facts.visible += is_space(code) ? 0U : 1U;
    facts.ascii = facts.ascii && code < 0x80;
    facts.right_to_left = facts.right_to_left || is_right_to_left(code);
  }
  return facts;
}

const Paint& text_paint(const TextRun& run) {
  return run.render_mode == 1 ? run.stroke : run.fill;
}

bool same_color(const RgbColor& a, const RgbColor& b) {
  return a.red == b.red && a.green == b.green && a.blue == b.blue;
}

// Text-space units per em along the baseline (TextRun::intended_width and character_starts).
double em_units(const TextRun& run) {
  return run.font_size * run.horizontal_scale;
}

double width_in_ems(const TextRun& run) {
  return run.intended_width / em_units(run);
}

// The run's em in document pixels, up the page.
double em_pixels(const TextRun& run) {
  return std::hypot(run.transform.c, run.transform.d);
}

// A run that says where each of its characters starts, in a plain colour: what a joined layer
// needs to keep them there.
bool can_join(const TextRun& run) {
  return run.width_is_known && !run.character_starts.empty() && run.font_size > 0.0 && run.horizontal_scale > 0.0 &&
         text_paint(run).kind == Paint::Kind::Solid && em_pixels(run) > 0.0 && !text_facts(run.utf8).right_to_left;
}

// Everything a layer has once for all its text. Font, size, style, colour and character
// spacing are left out: those are style runs.
bool same_layer_look(const TextRun& a, const TextRun& b) {
  return a.render_mode == b.render_mode && a.blend == b.blend && a.horizontal_scale == b.horizontal_scale &&
         text_paint(a).alpha == text_paint(b).alpha && a.clip == b.clip;
}

// Where `run` sits in the glyph space of `base`: its origin, and its em as a multiple of the
// base's. Nothing when the two are turned, slanted or stretched differently.
struct Placement {
  double along{0.0};
  double across{0.0};
  double scale{1.0};
};

std::optional<Placement> placement_in(const TextRun& base, const TextRun& run) {
  const Affine& from = base.transform;
  const Affine& to = run.transform;
  const double det = formats::determinant(from);
  const double size = std::max({std::abs(from.a), std::abs(from.b), std::abs(from.c), std::abs(from.d)});
  if (!(size > 0.0) || !(std::abs(det) > size * size * 1e-12)) {
    return std::nullopt;
  }
  const double a = (from.d * to.a - from.c * to.b) / det;
  const double b = (from.a * to.b - from.b * to.a) / det;
  const double c = (from.d * to.c - from.c * to.d) / det;
  const double d = (from.a * to.d - from.b * to.c) / det;
  const double slack = std::abs(d) * 1e-3;
  if (!(d > 1e-6) || std::abs(b) > slack || std::abs(c) > slack || std::abs(a - d) > slack) {
    return std::nullopt;
  }
  const double dx = to.e - from.e;
  const double dy = to.f - from.f;
  // Sizes that only differ by rounding are one size.
  const double scale = std::abs(d - 1.0) < 1e-6 ? 1.0 : d;
  return Placement{(from.d * dx - from.c * dy) / det, (from.a * dy - from.b * dx) / det, scale};
}

bool ends_in_space(const TextRun& run) {
  return !run.utf8.empty() && run.utf8.back() == ' ';
}

bool starts_with_space(const TextRun& run) {
  return !run.utf8.empty() && run.utf8.front() == ' ';
}

// Continues `line` with `run` when the run starts where the line's pen is, or a word gap
// further, on the same baseline.
bool continue_line(RunLine& line, const TextRun& run) {
  const TextRun& first = line.pieces.front().run;
  if (!can_join(run) || !can_join(first) || !same_layer_look(first, run)) {
    return false;
  }
  const auto place = placement_in(first, run);
  if (!place.has_value()) {
    return false;
  }
  auto& last = line.pieces.back();
  const double em = std::max(last.scale, place->scale);
  const double pen = line.end();
  const double gap = place->along - pen;
  if (std::abs(place->across) > kBaselineSlackEm * em || gap < -kKerningEm * em || gap > (kWordGapEm + 1e-6) * em) {
    return false;
  }
  if (gap > kKerningEm * em && !ends_in_space(last.run) && !starts_with_space(run)) {
    // A word gap the file writes as a move: the joined text needs the space itself. Letters
    // spaced out one by one are lettering, not words.
    if (text_facts(last.run.utf8).characters < 2 && text_facts(run.utf8).characters < 2) {
      return false;
    }
    last.run.utf8.push_back(' ');
    last.run.character_starts.push_back(last.run.intended_width);
    last.run.intended_width += gap / last.scale * em_units(last.run);
  }
  line.pieces.push_back({run, place->along, place->scale});
  return true;
}

bool same_font(const TextRun& a, const TextRun& b) {
  return a.family == b.family && a.style == b.style && a.bold == b.bold && a.italic == b.italic &&
         same_color(text_paint(a).color, text_paint(b).color) &&
         std::abs(em_pixels(a) - em_pixels(b)) <= 1e-3 * em_pixels(a);
}

// The run whose font, size and colour most of the line is set in.
const TextRun& dominant_run(const RunLine& line) {
  const TextRun* best = &line.pieces.front().run;
  std::size_t best_count = 0;
  for (const auto& piece : line.pieces) {
    std::size_t count = 0;
    for (const auto& other : line.pieces) {
      count += same_font(piece.run, other.run) ? text_facts(other.run.utf8).visible : 0U;
    }
    if (count > best_count) {
      best = &piece.run;
      best_count = count;
    }
  }
  return *best;
}

std::size_t visible_characters(const RunLine& line) {
  std::size_t count = 0;
  for (const auto& piece : line.pieces) {
    count += text_facts(piece.run.utf8).visible;
  }
  return count;
}

// The last letter of a line that can_join: its piece, the byte after it and its place among the
// piece's characters. Nothing for a line of spaces.
struct LastLetter {
  std::size_t piece{0};
  std::size_t bytes{0};
  std::size_t characters{0};
};

std::optional<LastLetter> last_letter(const RunLine& line) {
  for (std::size_t piece = line.pieces.size(); piece > 0; --piece) {
    const auto& utf8 = line.pieces[piece - 1].run.utf8;
    std::optional<LastLetter> found;
    std::size_t characters = 0;
    for (std::size_t index = 0; index < utf8.size();) {
      const bool space = is_space(next_code_point(utf8, index));
      ++characters;
      if (!space) {
        found = LastLetter{piece - 1, index, characters};
      }
    }
    if (found.has_value()) {
      return found;
    }
  }
  return std::nullopt;
}

// Where a line's last letter ends, in text-space units of the piece it is in.
double letter_end(const TextRun& run, const LastLetter& letter) {
  return letter.characters < run.character_starts.size() ? run.character_starts[letter.characters]
                                                         : run.intended_width;
}

// Where a line has the point its block lines up on, along its baseline in ems of its first run.
// The spaces at its end do not count: a word processor leaves them out of the alignment.
double alignment_point(const RunLine& line, LineAlign align) {
  if (align == LineAlign::Left) {
    return 0.0;
  }
  const auto letter = last_letter(line);
  if (!letter.has_value()) {
    return 0.0;
  }
  const auto& piece = line.pieces[letter->piece];
  const double end = piece.start + letter_end(piece.run, *letter) / em_units(piece.run) * piece.scale;
  return align == LineAlign::Center ? end / 2.0 : end;
}

void drop_spaces_at_end(RunLine& line) {
  const auto letter = last_letter(line);
  if (!letter.has_value()) {
    return;
  }
  line.pieces.resize(letter->piece + 1);
  auto& run = line.pieces.back().run;
  run.intended_width = letter_end(run, *letter);
  run.utf8.resize(letter->bytes);
  run.character_starts.resize(std::min(run.character_starts.size(), letter->characters));
  std::erase_if(run.steps, [&run](const TextRun::Step& step) { return step.utf8_start >= run.utf8.size(); });
}

// How far `line` stands off the alignment of `first`, in ems of the first one's first run;
// `place` is where it sits in the first one's glyph space.
double off_alignment(const RunLine& first, const RunLine& line, const Placement& place, LineAlign align) {
  return place.along + alignment_point(line, align) * place.scale - alignment_point(first, align);
}

// The distance from a line's baseline to the next one's in document pixels, when the two could
// be lines of one paragraph: the same font and size, the same left edge, center or right edge,
// a line apart. A line of one character is a mark of its own (a column of numbers, vertical
// writing).
std::optional<double> line_step(const RunLine& line, const RunLine& next, LineAlign align) {
  const TextRun& first = line.pieces.front().run;
  const TextRun& other = next.pieces.front().run;
  if (!can_join(first) || !can_join(other) || !same_layer_look(first, other)) {
    return std::nullopt;
  }
  const TextRun& font = dominant_run(line);
  if (!same_font(font, dominant_run(next)) || visible_characters(line) < 2 || visible_characters(next) < 2) {
    return std::nullopt;
  }
  const auto place = placement_in(first, other);
  if (!place.has_value()) {
    return std::nullopt;
  }
  const double em = em_pixels(font);
  const double to_pixels = em_pixels(first);
  const double step = -place->across * to_pixels;
  if (std::abs(off_alignment(line, next, *place, align)) * to_pixels > kLineSlackEm * em ||
      step < kMinimumStepEm * em || step > kMaximumStepEm * em) {
    return std::nullopt;
  }
  // Two lines with one left edge are left aligned, whatever else they share.
  if (align != LineAlign::Left && std::abs(place->along) * to_pixels <= kLineSlackEm * em) {
    return std::nullopt;
  }
  return step;
}

// Whether lines [from, to] stand evenly under the first: none further than the slack from
// where one leading puts it.
bool evenly_spaced(std::span<const RunLine> lines, std::size_t from, std::size_t to, double slack_pixels,
                   LineAlign align) {
  const TextRun& first = lines[from].pieces.front().run;
  const double to_pixels = em_pixels(first);
  const auto last = placement_in(first, lines[to].pieces.front().run);
  if (!last.has_value()) {
    return false;
  }
  const double leading = last->across / static_cast<double>(to - from);
  for (std::size_t index = from + 1; index <= to; ++index) {
    const auto place = placement_in(first, lines[index].pieces.front().run);
    if (!place.has_value() ||
        std::abs(off_alignment(lines[from], lines[index], *place, align)) * to_pixels > slack_pixels ||
        std::abs(place->across - leading * static_cast<double>(index - from)) * to_pixels > slack_pixels) {
      return false;
    }
  }
  return true;
}

// Lines [from, to] of the page, and what they line up on where there are several.
struct LineRange {
  std::size_t from{0};
  std::size_t to{0};
  LineAlign align{LineAlign::Left};
};

// Joins the single lines among `ranges` that follow each other evenly and share `align`. Lines
// an earlier pass joined stay as they are.
std::vector<LineRange> join_lines(std::span<const RunLine> lines, const std::vector<LineRange>& ranges,
                                  LineAlign align) {
  const auto single = [&ranges](std::size_t index) { return ranges[index].from == ranges[index].to; };
  // steps[i] is the step from range i to the next, where the two could be one paragraph.
  std::vector<std::optional<double>> steps(ranges.size());
  for (std::size_t index = 0; index + 1 < ranges.size(); ++index) {
    if (single(index) && single(index + 1)) {
      steps[index] = line_step(lines[ranges[index].from], lines[ranges[index + 1].from], align);
    }
  }
  std::vector<LineRange> joined;
  for (std::size_t from = 0; from < ranges.size();) {
    // A stretch of such lines can hold several paragraphs: the space between them is wider
    // than the one between their lines, so only the stretch's smallest step joins.
    std::size_t stretch_end = from;
    double smallest = 0.0;
    while (stretch_end < ranges.size() && steps[stretch_end].has_value()) {
      smallest = stretch_end == from ? *steps[stretch_end] : std::min(smallest, *steps[stretch_end]);
      ++stretch_end;
    }
    while (from <= stretch_end && from < ranges.size()) {
      const double slack = kLineSlackEm * em_pixels(dominant_run(lines[ranges[from].from]));
      std::size_t to = from;
      while (to < stretch_end && *steps[to] <= smallest + slack &&
             evenly_spaced(lines, ranges[from].from, ranges[to + 1].to, slack, align)) {
        ++to;
      }
      joined.push_back(to > from ? LineRange{ranges[from].from, ranges[to].to, align} : ranges[from]);
      from = to + 1;
    }
  }
  return joined;
}

TextBlock make_block(std::span<RunLine> lines, LineAlign align) {
  TextBlock block;
  block.align = align;
  if (align != LineAlign::Left) {
    for (auto& line : lines) {
      drop_spaces_at_end(line);
    }
    block.anchor = alignment_point(lines.front(), align);
  }
  if (lines.size() > 1) {
    const auto last = placement_in(lines.front().pieces.front().run, lines.back().pieces.front().run);
    block.leading = -last->across / static_cast<double>(lines.size() - 1);
  }
  block.lines.assign(std::make_move_iterator(lines.begin()), std::make_move_iterator(lines.end()));
  return block;
}

bool conflicts(const StackedLayer& a, const StackedLayer& b) {
  if (!a.box.overlaps(b.box)) {
    return false;
  }
  return !(a.text.has_value() && b.text.has_value() && a.text->plain_color.has_value() &&
           b.text->plain_color.has_value() && same_color(*a.text->plain_color, *b.text->plain_color));
}

// The text layers in reading order, top of the page first; layers on one baseline run from
// left to right.
std::vector<std::size_t> text_by_height(std::span<const StackedLayer> layers) {
  struct Unit {
    std::vector<std::size_t> members;
    double x{0.0};
    double y{0.0};
    double em{0.0};
  };
  std::vector<Unit> units;
  bool in_characters = false;
  for (std::size_t index = 0; index < layers.size(); ++index) {
    const auto& text = layers[index].text;
    if (!text.has_value()) {
      in_characters = false;
      continue;
    }
    if (text->one_character && in_characters) {
      units.back().members.push_back(index);
      continue;
    }
    units.push_back({{index}, text->x, text->y, text->em});
    in_characters = text->one_character;
  }
  std::stable_sort(units.begin(), units.end(), [](const Unit& a, const Unit& b) { return a.y < b.y; });
  for (auto row = units.begin(); row != units.end();) {
    const double reach = row->y + 0.3 * row->em;
    const auto end = std::find_if(row, units.end(), [reach](const Unit& unit) { return unit.y > reach; });
    std::stable_sort(row, end, [](const Unit& a, const Unit& b) { return a.x < b.x; });
    row = end;
  }
  std::vector<std::size_t> order;
  for (const auto& unit : units) {
    order.insert(order.end(), unit.members.begin(), unit.members.end());
  }
  return order;
}

// Whether the layers are a page of text rather than a drawing with words in it. Rules and
// underlines, thin against the text, do not count.
bool is_page_of_text(std::span<const StackedLayer> layers) {
  std::size_t characters = 0;
  std::size_t texts = 0;
  double em = 0.0;
  for (const auto& layer : layers) {
    if (layer.text.has_value()) {
      characters += layer.text->characters;
      em += layer.text->em;
      ++texts;
    }
  }
  if (texts < 2) {
    return false;
  }
  em /= static_cast<double>(texts);
  const auto objects = std::count_if(layers.begin(), layers.end(), [em](const StackedLayer& layer) {
    return !layer.text.has_value() &&
           std::min(layer.box.right - layer.box.left, layer.box.bottom - layer.box.top) > 0.4 * em;
  });
  return characters >= kCharactersPerObject * static_cast<std::size_t>(objects);
}

}  // namespace

void InkBox::unite(const InkBox& other) noexcept {
  left = std::min(left, other.left);
  top = std::min(top, other.top);
  right = std::max(right, other.right);
  bottom = std::max(bottom, other.bottom);
}

InkBox text_run_box(const TextRun& run) {
  const auto facts = text_facts(run.utf8);
  // Heights in ems. Accents reach above the ascent many files declare; a file without metrics
  // gets the usual ones.
  double top = std::max(run.ascent, facts.ascii ? 0.75 : 0.95);
  double bottom = -std::max(run.descent, 0.22);
  if (run.font_size > 0.0) {
    double highest = 0.0;
    double lowest = 0.0;
    for (const auto& step : run.steps) {
      highest = std::max(highest, step.rise / run.font_size);
      lowest = std::min(lowest, step.rise / run.font_size);
    }
    top += highest;
    bottom += lowest;
  }
  const double width = run.width_is_known && em_units(run) != 0.0 ? width_in_ems(run)
                                                                  : static_cast<double>(facts.characters);
  const double overhang = run.italic ? 0.2 : 0.05;
  const std::array<std::array<double, 2>, 4> corners{{{-overhang, top},
                                                      {width + overhang, top},
                                                      {width + overhang, bottom},
                                                      {-overhang, bottom}}};
  InkBox box;
  for (std::size_t index = 0; index < corners.size(); ++index) {
    const auto point = formats::map_point(run.transform, corners[index][0], corners[index][1]);
    const InkBox corner{point[0], point[1], point[0], point[1]};
    if (index == 0) {
      box = corner;
    } else {
      box.unite(corner);
    }
  }
  return box;
}

bool clip_contains(const VectorPath& clip, const InkBox& box, double slack) {
  for (std::size_t index = 0; index < clip.subpaths.size(); ++index) {
    const auto& subpath = clip.subpaths[index];
    if (index > 0 && subpath.shape_group == clip.subpaths[index - 1].shape_group) {
      return false;  // two outlines in one clip path: the second may cut a hole in the first
    }
    if (subpath.anchors.size() != 4U) {
      return false;
    }
    InkBox outline{subpath.anchors[0].anchor_x, subpath.anchors[0].anchor_y, subpath.anchors[0].anchor_x,
                   subpath.anchors[0].anchor_y};
    for (const auto& anchor : subpath.anchors) {
      if (anchor.in_x != anchor.anchor_x || anchor.in_y != anchor.anchor_y || anchor.out_x != anchor.anchor_x ||
          anchor.out_y != anchor.anchor_y) {
        return false;  // a curve
      }
      outline.unite({anchor.anchor_x, anchor.anchor_y, anchor.anchor_x, anchor.anchor_y});
    }
    for (const auto& anchor : subpath.anchors) {
      const bool on_x = anchor.anchor_x == outline.left || anchor.anchor_x == outline.right;
      const bool on_y = anchor.anchor_y == outline.top || anchor.anchor_y == outline.bottom;
      if (!on_x || !on_y) {
        return false;  // not an upright rectangle
      }
    }
    if (outline.left > box.left + slack || outline.top > box.top + slack || outline.right < box.right - slack ||
        outline.bottom < box.bottom - slack) {
      return false;
    }
  }
  return true;
}

double RunLine::end() const {
  const auto& last = pieces.back();
  return last.start + width_in_ems(last.run) * last.scale;
}

bool RunLine::blank() const {
  return visible_characters(*this) == 0;
}

void TextBlockBuilder::add(const TextRun& run) {
  TextRun shown = run;
  // A clip that leaves the whole run alone is no clip: Word and LibreOffice wrap every page
  // and every row in one, and a run goes on across a change from one such clip to another.
  if (run.width_is_known && clip_contains(run.clip, text_run_box(run), kClipSlackEm * em_pixels(run))) {
    shown.clip = {};
  }
  if (!lines_.empty() && continue_line(lines_.back(), shown)) {
    return;
  }
  RunLine line;
  line.pieces.push_back({std::move(shown), 0.0, 1.0});
  lines_.push_back(std::move(line));
}

std::vector<TextBlock> TextBlockBuilder::take() {
  std::vector<RunLine> lines = std::exchange(lines_, {});
  const std::span<RunLine> all(lines);
  std::vector<LineRange> ranges;
  ranges.reserve(lines.size());
  for (std::size_t index = 0; index < lines.size(); ++index) {
    ranges.push_back({index, index, LineAlign::Left});
  }
  // Left edges first: centers and right edges only join lines that are still on their own, so
  // the full lines of a justified paragraph never pull its indented first line in.
  for (const auto align : {LineAlign::Left, LineAlign::Center, LineAlign::Right}) {
    ranges = join_lines(all, ranges, align);
  }
  std::vector<TextBlock> blocks;
  for (const auto& range : ranges) {
    if (range.to > range.from || !lines[range.from].blank()) {
      blocks.push_back(make_block(all.subspan(range.from, range.to - range.from + 1), range.align));
    }
  }
  return blocks;
}

std::vector<std::size_t> text_layers_top_down(std::span<const StackedLayer> layers) {
  std::vector<std::size_t> painted(layers.size());
  std::iota(painted.begin(), painted.end(), std::size_t{0});
  if (layers.size() > kMaximumOrderedLayers || !is_page_of_text(layers)) {
    return painted;
  }
  const auto wanted = text_by_height(layers);
  if (std::is_sorted(wanted.rbegin(), wanted.rend())) {
    return painted;  // painted from the bottom up: already in order
  }
  // From the top of the stack down: each text layer in turn, after whatever was painted over
  // it, and what is left at the end in the order it was painted.
  std::vector<std::size_t> order;
  order.reserve(layers.size());
  std::vector<bool> placed(layers.size(), false);
  struct Visit {
    std::size_t layer{0};
    std::size_t next{0};  // one past the layer to look at next, going down
  };
  std::vector<Visit> open;
  const auto place = [&](std::size_t layer) {
    if (placed[layer]) {
      return;
    }
    open.push_back({layer, layers.size()});
    while (!open.empty()) {
      auto& visit = open.back();
      std::size_t above = visit.next;
      while (above > visit.layer + 1 &&
             (placed[above - 1] || !conflicts(layers[visit.layer], layers[above - 1]))) {
        --above;
      }
      visit.next = above;
      if (above > visit.layer + 1) {
        open.push_back({above - 1, layers.size()});
        continue;
      }
      placed[visit.layer] = true;
      order.push_back(visit.layer);
      open.pop_back();
    }
  };
  for (const auto text : wanted) {
    place(text);
  }
  for (std::size_t index = layers.size(); index > 0; --index) {
    place(index - 1);
  }
  std::reverse(order.begin(), order.end());
  return order;
}

}  // namespace patchy::pdf
