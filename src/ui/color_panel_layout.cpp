#include "ui/color_panel_layout.hpp"

#include <QPoint>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// Between the swatches, the control and the rows.
constexpr int kPartGap = 8;
constexpr int kWellColumn = kColorPanelWellWidth + kPartGap;
// The least room between the wheel's ring and the swatches in its corner.
constexpr int kWellClearance = 4;

// The cube's field and strip may get shorter than wide: with the hex and RGB row under them
// (GitHub issue 577) the cube still needs no more height than a slider view.
constexpr int kFieldMinimumWidth = 72;
constexpr int kFieldMinimumHeight = 40;
constexpr int kFieldOpeningHeight = 65;
constexpr int kFieldMaximumHeight = 175;
constexpr int kStripWidth = 16;
constexpr int kStripGap = 8;
constexpr int kCubeRowsGap = 6;
// The cube alone takes the height it has over its fields.
constexpr int kCubeAloneExtra = 31;

// The smallest wheel of the Wheel view, whose minimum height is usually its four rows'.
constexpr int kWheelViewMinimum = 64;
constexpr int kUsableWheel = 96;
constexpr int kWheelOpening = 206;
// The height a control beside the rows opens at (GitHub issue 870) and may reach.
constexpr int kBesideOpening = 156;
constexpr int kBesideMaximum = 206;

// Full rows: a letter, a track, a box with arrows.
constexpr int kFullRowSpacing = 6;
constexpr int kFullTrackMinimum = 48;
constexpr int kRowGap = 4;
constexpr int kClosedRowGap = 2;
constexpr int kGroupGap = 8;
constexpr int kClosedGroupGap = 4;

// Rows in the column beside the control.
constexpr int kLabelSpacing = 4;
constexpr int kBoxRowGap = 4;
constexpr int kSliderRowGap = 6;
constexpr int kSetExtraGap = 4;
constexpr int kBoxColumnMaximumWidth = 116;
constexpr int kSliderColumnMaximumWidth = 300;
constexpr int kTrackMinimumWidth = 60;
constexpr int kTrackSpacing = 6;
// A track under its box: the lowest it gets, and the gap to the box.
constexpr int kLowTrackHeight = 10;
constexpr int kTrackBelowBoxSpacing = 2;

// Vertical sliders (GitHub issue 872): wide, short tracks close together, so they take less height
// than the same sliders as rows. A track is as wide as its column and its number.
constexpr int kVerticalColumn = 28;
constexpr int kVerticalColumnGap = 6;
// On a panel without room for that the gaps close to kVerticalClosedGap, then the columns narrow
// to their numbers, then the gaps close to kVerticalLeastGap.
constexpr int kVerticalClosedGap = 3;
constexpr int kVerticalLeastGap = 2;
constexpr int kVerticalLetterGap = 1;
constexpr int kVerticalBoxGap = 3;
constexpr int kVerticalTrackMinimum = 28;
// Beside a control the panel opens with room for tracks this long.
constexpr int kVerticalTrackBeside = 36;
constexpr int kVerticalTrackOpening = 62;
constexpr int kVerticalTrackMaximum = 220;

// The R, G and B boxes on the hex line: 8 px from the hex field, 6 px from a box to the next letter.
constexpr int kRgbLead = 4;
constexpr int kRgbPairGap = 6;

// Sets sharing a line of vertical sliders, or one horizontal set.
using SetGroup = std::vector<int>;

int row_height(int full, int cut, const ColorPanelMetrics& m) { return std::max(std::min(full, m.row_minimum), full - cut); }

template <typename Value>
int widest(const Value& values, const SetGroup& sets) {
  int width = 0;
  for (const int set : sets) {
    for (int index = 0; index < kColorPanelSetSize[static_cast<std::size_t>(set)]; ++index) {
      width = std::max(width, values[static_cast<std::size_t>(kColorPanelSetFirst[static_cast<std::size_t>(set)] + index)]);
    }
  }
  return width;
}

SetGroup shown_sets(const ColorPanelParts& parts) {
  SetGroup sets;
  for (int set = 0; set < kColorPanelSetCount; ++set) {
    if (parts.sliders[static_cast<std::size_t>(set)]) {
      sets.push_back(set);
    }
  }
  return sets;
}

int slider_count(const SetGroup& sets) {
  return std::accumulate(sets.begin(), sets.end(), 0, [](int count, int set) {
    return count + kColorPanelSetSize[static_cast<std::size_t>(set)];
  });
}

bool is_vertical(const ColorPanelParts& parts) {
  return parts.orientation == ColorPanelOrientation::Vertical && parts.slider_sets() > 0;
}

// R, G and B have boxes of their own with the RGB sliders on.
bool has_rgb_boxes(const ColorPanelParts& parts) { return parts.fields && !parts.sliders[0]; }

int rgb_group_width(const ColorPanelMetrics& m) {
  int width = kRgbLead + 2 * kRgbPairGap;
  for (std::size_t index = 0; index < m.rgb_box_widths.size(); ++index) {
    width += m.rgb_label_widths[index] + kLabelSpacing + m.rgb_box_widths[index];
  }
  return width;
}

// How closely vertical sliders stand: the same for every one shown.
struct Pitch {
  int column{kVerticalColumn};
  int gap{kVerticalColumnGap};

  // Between two sets: 10 px at the ordinary gap, 7 at the least.
  [[nodiscard]] int set_gap() const { return 6 + gap * 2 / 3; }
};

// The narrowest column: its number and its letter are whole.
int least_column(const ColorPanelMetrics& m, const SetGroup& sets) {
  return std::max(widest(m.compact_box_widths, sets), widest(m.label_widths, sets));
}

Pitch closest_pitch(const ColorPanelMetrics& m, const SetGroup& sets) { return {least_column(m, sets), kVerticalLeastGap}; }

int line_width(const Pitch& pitch, const SetGroup& sets) {
  const int count = slider_count(sets);
  const int breaks = std::max(0, static_cast<int>(sets.size()) - 1);
  return count * pitch.column + (count - 1 - breaks) * pitch.gap + breaks * pitch.set_gap();
}

int widest_line(const Pitch& pitch, const std::vector<SetGroup>& lines) {
  int width = 0;
  for (const auto& line : lines) {
    width = std::max(width, line_width(pitch, line));
  }
  return width;
}

// The widest pitch at which every line fits `width`, or the closest.
Pitch fit_pitch(const ColorPanelMetrics& m, const SetGroup& sets, const std::vector<SetGroup>& lines, int width) {
  const auto closest = closest_pitch(m, sets);
  Pitch pitch{std::max(kVerticalColumn, closest.column), kVerticalColumnGap};
  while (widest_line(pitch, lines) > width) {
    if (pitch.gap > kVerticalClosedGap) {
      --pitch.gap;
    } else if (pitch.column > closest.column) {
      --pitch.column;
    } else {
      return closest;
    }
  }
  return pitch;
}

// Whole sets on one line or more, in order: every way to break them, the fewest lines first and
// then the fullest first line.
std::vector<std::vector<SetGroup>> line_breaks(const SetGroup& sets) {
  std::vector<std::vector<SetGroup>> all;
  const auto gaps = static_cast<unsigned>(std::max<std::size_t>(1, sets.size()) - 1);
  for (unsigned mask = 0; mask < (1U << gaps); ++mask) {
    std::vector<SetGroup> lines(1);
    for (std::size_t index = 0; index < sets.size(); ++index) {
      // The highest bit breaks before the second set, so a lower mask breaks later.
      if (index > 0 && (mask & (1U << (gaps - index))) != 0) {
        lines.emplace_back();
      }
      lines.back().push_back(sets[index]);
    }
    all.push_back(std::move(lines));
  }
  std::stable_sort(all.begin(), all.end(), [](const auto& left, const auto& right) { return left.size() < right.size(); });
  return all;
}

std::vector<SetGroup> wrapped_lines(const ColorPanelMetrics& m, const SetGroup& sets, int width) {
  const auto all = line_breaks(sets);
  for (const auto& lines : all) {
    if (widest_line(closest_pitch(m, sets), lines) <= width) {
      return lines;
    }
  }
  return all.back();
}

// The fields' line and the slider sets as they stack above or below the control, or alone.
struct Block {
  bool fields{false};
  bool vertical{false};
  // One horizontal set each, or one line of vertical sliders each.
  std::vector<SetGroup> groups;
  // The gap under the fields; the other groups' gap where it is less.
  int fields_gap{kGroupGap};
  // The gaps may close: beside or against a wheel, or with more than one group.
  bool closes{false};

  [[nodiscard]] bool empty() const { return !fields && groups.empty(); }
};

// How far a block's gaps and rows have closed up on a short panel.
struct Squeeze {
  int row_gap{kRowGap};
  int group_gap{kGroupGap};
  int cut{0};
};

struct BlockFit {
  Squeeze squeeze;
  int track{0};
};

int fields_gap(const Block& block, const Squeeze& squeeze) {
  return block.groups.empty() ? 0 : std::min(block.fields_gap, squeeze.group_gap);
}

int group_height(const Block& block, const SetGroup& group, const ColorPanelMetrics& m, const Squeeze& squeeze, int track) {
  if (block.vertical) {
    return m.letter_height + kVerticalLetterGap + track + kVerticalBoxGap + m.compact_box_height;
  }
  const int rows = slider_count(group);
  return rows * row_height(m.full_row_height, squeeze.cut, m) + (rows - 1) * squeeze.row_gap;
}

int block_height(const Block& block, const ColorPanelMetrics& m, const Squeeze& squeeze, int track) {
  int height = block.fields ? row_height(m.fields_row_height, squeeze.cut, m) + fields_gap(block, squeeze) : 0;
  for (const auto& group : block.groups) {
    height += group_height(block, group, m, squeeze, track);
  }
  return height + squeeze.group_gap * std::max(0, static_cast<int>(block.groups.size()) - 1);
}

// From the ordinary gaps and rows to the closest: the gaps first, then the rows.
std::vector<Squeeze> squeezes(const Block& block, const ColorPanelMetrics& m) {
  std::vector<Squeeze> steps{Squeeze{}};
  if (block.closes) {
    steps.push_back({3, 6, 0});
    steps.push_back({kClosedRowGap, 5, 0});
    steps.push_back({kClosedRowGap, kClosedGroupGap, 0});
  }
  const int deepest = std::max({m.fields_row_height, m.full_row_height, m.plain_row_height}) - m.row_minimum;
  const auto closed = steps.back();
  for (int cut = 1; cut <= deepest; ++cut) {
    steps.push_back({closed.row_gap, closed.group_gap, cut});
  }
  return steps;
}

// The length vertical tracks open at: kVerticalTrackOpening, or less where the same sets as rows are
// lower, so that turning the sliders upright never makes the panel taller.
int opening_track(const Block& block, const ColorPanelMetrics& m) {
  if (!block.vertical || block.groups.empty()) {
    return 0;
  }
  auto rows = block;
  rows.vertical = false;
  rows.groups.clear();
  for (const auto& line : block.groups) {
    for (const int set : line) {
      rows.groups.push_back({set});
    }
  }
  const int spare = block_height(rows, m, Squeeze{}, 0) - block_height(block, m, Squeeze{}, 0);
  return std::clamp(spare / static_cast<int>(block.groups.size()), kVerticalTrackMinimum, kVerticalTrackOpening);
}

int block_minimum(const Block& block, const ColorPanelMetrics& m) {
  return block.empty() ? 0 : block_height(block, m, squeezes(block, m).back(), kVerticalTrackMinimum);
}

BlockFit fit_block(const Block& block, const ColorPanelMetrics& m, int room, int longest_track) {
  BlockFit fit;
  if (block.vertical && !block.groups.empty()) {
    const int lines = static_cast<int>(block.groups.size());
    fit.track = std::clamp((room - block_height(block, m, fit.squeeze, 0)) / lines, kVerticalTrackMinimum, longest_track);
  }
  for (const auto& squeeze : squeezes(block, m)) {
    fit.squeeze = squeeze;
    if (block_height(block, m, squeeze, fit.track) <= room) {
      break;
    }
  }
  return fit;
}

// Everything but a control beside the rows: the control, the block and where they start.
struct Stack {
  Block block;
  bool below{false};
  // The swatches share the wheel's area instead of having a column.
  bool shared_well{false};
  int rows_x{0};
  int gap{0};
};

Stack make_stack(const ColorPanelParts& parts, const ColorPanelMetrics& m, int width) {
  Stack stack;
  const bool wheel = parts.control == ColorPanelControl::Wheel;
  stack.below = parts.control != ColorPanelControl::None && parts.has_rows() &&
                parts.position() == ColorPanelPosition::Below;
  stack.shared_well = parts.swatches && wheel;
  // On top the wheel leaves the swatches its empty corner; under the rows they sit beside those.
  stack.rows_x = parts.swatches && !(wheel && !stack.below) ? kWellColumn : 0;
  stack.block.fields = parts.fields;
  stack.block.vertical = is_vertical(parts);
  const auto sets = shown_sets(parts);
  if (stack.block.vertical) {
    stack.block.groups = wrapped_lines(m, sets, width - stack.rows_x);
  } else {
    for (const int set : sets) {
      stack.block.groups.push_back({set});
    }
  }
  stack.block.closes = wheel || (parts.fields ? 1 : 0) + static_cast<int>(sets.size()) > 1;
  if (parts.control != ColorPanelControl::None && !stack.block.empty()) {
    stack.gap = wheel ? kPartGap : kCubeRowsGap;
  }
  return stack;
}

// The left edge of a wheel `side` px wide whose top is at `top`: centered, or as far right as the
// swatches in the corner need.
int wheel_left(int width, int side, int top, bool swatches) {
  const int centered = (width - side) / 2;
  if (!swatches) {
    return centered;
  }
  const double radius = side / 2.0;
  const double reach = radius + kWellClearance;
  const double down = std::max(0.0, top + radius - kColorPanelWellHeight);
  if (down >= reach) {
    return centered;
  }
  const double across = std::sqrt(reach * reach - down * down);
  return std::max(centered, static_cast<int>(std::ceil(kColorPanelWellWidth + across - radius)));
}

int largest_wheel(int width, int top, bool swatches) {
  int side = std::max(0, width);
  while (side > 0 && wheel_left(width, side, top, swatches) + side > width) {
    --side;
  }
  return side;
}

ColorPanelHeights stack_heights(const ColorPanelParts& parts, const ColorPanelMetrics& m, int width, int extent) {
  const auto stack = make_stack(parts, m, width);
  const int least = block_minimum(stack.block, m);
  ColorPanelHeights heights;
  if (parts.control == ColorPanelControl::None) {
    const int well = parts.swatches ? kColorPanelWellHeight : 0;
    const auto full = [&](int track) {
      return stack.block.empty() ? well : std::max(well, block_height(stack.block, m, Squeeze{}, track));
    };
    heights.minimum = std::max(well, least);
    heights.opening = full(std::clamp(extent > 0 ? extent : opening_track(stack.block, m), kVerticalTrackMinimum,
                                      kVerticalTrackMaximum));
    heights.maximum = stack.block.vertical ? full(kVerticalTrackMaximum) : heights.opening;
    heights.ordinary_cap = !stack.block.vertical;
    return heights;
  }
  const int full = stack.block.empty() ? 0 : block_height(stack.block, m, Squeeze{}, opening_track(stack.block, m));
  if (parts.control == ColorPanelControl::Wheel) {
    const auto largest = [&](int rows) {
      return largest_wheel(width, stack.below ? rows + stack.gap : 0, stack.shared_well);
    };
    const int smallest = std::min(kUsableWheel, largest(least));
    const int tallest = std::max(smallest, largest(full));
    heights.minimum = smallest + stack.gap + least;
    heights.opening = std::clamp(extent > 0 ? extent : kWheelOpening, smallest, tallest) + stack.gap + full;
    heights.maximum = tallest + stack.gap + full;
    return heights;
  }
  const int alone = stack.block.empty() ? kCubeAloneExtra : 0;
  heights.minimum = kFieldMinimumHeight + stack.gap + least;
  heights.opening = std::clamp(extent > 0 ? extent : kFieldOpeningHeight + alone, kFieldMinimumHeight,
                               kFieldMaximumHeight + alone) + stack.gap + full;
  heights.maximum = kFieldMaximumHeight + alone + stack.gap + full;
  if (parts.swatches) {
    heights.minimum = std::max(heights.minimum, kColorPanelWellHeight);
  }
  return heights;
}

// The fields' line in `line`: "#" `label_width` wide (0: hidden), the hex field, and R, G and B at
// the right end when `rgb`.
void place_fields(ColorPanelGeometry& g, const ColorPanelMetrics& m, const QRect& line, int label_width, bool rgb) {
  g.hex_row = line;
  int left = line.x();
  if (label_width > 0) {
    g.hex_label = QRect(left, line.y(), label_width, line.height());
    left += label_width + kLabelSpacing;
  }
  const auto centered = [&line](int x, int width, int height) {
    const int fitted = std::min(height, line.height());
    return QRect(x, line.y() + (line.height() - fitted) / 2, width, fitted);
  };
  int right = line.x() + line.width();
  if (rgb) {
    int x = right - rgb_group_width(m) + kRgbLead;
    right = x - kRgbLead - kLabelSpacing;
    for (std::size_t index = 0; index < g.rgb_boxes.size(); ++index) {
      g.rgb_labels[index] = QRect(x, line.y(), m.rgb_label_widths[index], line.height());
      x += m.rgb_label_widths[index] + kLabelSpacing;
      g.rgb_boxes[index] = centered(x, m.rgb_box_widths[index], m.fields_row_height);
      x += m.rgb_box_widths[index] + kRgbPairGap;
    }
  }
  g.hex_field = centered(left, std::max(0, right - left), m.hex_field_height);
}

// A line of vertical sliders across the middle of `width` at `at`.
void place_vertical_line(ColorPanelGeometry& g, const ColorPanelMetrics& m, const Pitch& pitch, const SetGroup& sets,
                         QPoint at, int width, int track) {
  int x = at.x() + (width - line_width(pitch, sets)) / 2;
  const int track_y = at.y() + m.letter_height + kVerticalLetterGap;
  for (const int set : sets) {
    for (int index = 0; index < kColorPanelSetSize[static_cast<std::size_t>(set)]; ++index) {
      g.rows[static_cast<std::size_t>(kColorPanelSetFirst[static_cast<std::size_t>(set)] + index)] = {
          .label = QRect(x, at.y(), pitch.column, m.letter_height),
          .track = QRect(x, track_y, pitch.column, track),
          .box = QRect(x, track_y + track + kVerticalBoxGap, pitch.column, m.compact_box_height)};
      x += pitch.column + pitch.gap;
    }
    x += pitch.set_gap() - pitch.gap;
  }
}

void place_block(ColorPanelGeometry& g, const Block& block, const ColorPanelParts& parts, const ColorPanelMetrics& m,
                 const BlockFit& fit, QPoint at, int width) {
  const auto sets = shown_sets(parts);
  const int label_width = std::max(widest(m.label_widths, sets), block.fields ? m.hex_label_width : 0);
  const int box_width = widest(m.full_box_widths, sets);
  int y = at.y();
  if (block.fields) {
    const int height = row_height(m.fields_row_height, fit.squeeze.cut, m);
    // The hex field starts where the tracks do.
    const int hash = block.vertical || sets.empty() ? m.hex_label_width : label_width + kFullRowSpacing - kLabelSpacing;
    place_fields(g, m, QRect(at.x(), y, width, height), hash, has_rgb_boxes(parts));
    y += height + fields_gap(block, fit.squeeze);
  }
  const auto pitch = block.vertical ? fit_pitch(m, sets, block.groups, width) : Pitch{};
  for (const auto& group : block.groups) {
    if (block.vertical) {
      place_vertical_line(g, m, pitch, group, QPoint(at.x(), y), width, fit.track);
    } else {
      const int height = row_height(m.full_row_height, fit.squeeze.cut, m);
      const int first = kColorPanelSetFirst[static_cast<std::size_t>(group.front())];
      for (int index = 0; index < slider_count(group); ++index) {
        const int top = y + index * (height + fit.squeeze.row_gap);
        const int track_x = at.x() + label_width + kFullRowSpacing;
        const int box_x = at.x() + width - box_width;
        g.rows[static_cast<std::size_t>(first + index)] = {
            .label = QRect(at.x(), top, label_width, height),
            .track = QRect(track_x, top + (height - kColorPanelTrackHeight) / 2, box_x - kFullRowSpacing - track_x,
                           kColorPanelTrackHeight),
            .box = QRect(box_x, top, box_width, height)};
      }
    }
    y += group_height(block, group, m, fit.squeeze, fit.track) + fit.squeeze.group_gap;
  }
}

ColorPanelGeometry stack_geometry(const ColorPanelParts& parts, const ColorPanelMetrics& m, QSize size) {
  ColorPanelGeometry g;
  const auto stack = make_stack(parts, m, size.width());
  g.vertical = g.plain_rows = stack.block.vertical;
  if (parts.swatches) {
    g.well = QRect(0, 0, kColorPanelWellWidth, kColorPanelWellHeight);
  }
  const int content_x = parts.swatches && !stack.shared_well ? kWellColumn : 0;
  g.content = QRect(content_x, 0, size.width() - content_x, size.height());
  const int rows_width = size.width() - stack.rows_x;
  if (parts.control == ColorPanelControl::None) {
    const auto fit = fit_block(stack.block, m, size.height(), kVerticalTrackMaximum);
    place_block(g, stack.block, parts, m, fit, QPoint(stack.rows_x, 0), rows_width);
    g.extent = fit.track;
    return g;
  }
  const bool wheel = parts.control == ColorPanelControl::Wheel;
  const int track = opening_track(stack.block, m);
  const int full = stack.block.empty() ? 0 : block_height(stack.block, m, Squeeze{}, track);
  // The control gives way first, down to its smallest, then the rows close up.
  const int smallest = wheel ? kUsableWheel : kFieldMinimumHeight;
  int extent = std::max(smallest, size.height() - stack.gap - full);
  BlockFit fit;
  int rows_height = 0;
  if (!stack.block.empty()) {
    if (wheel) {
      extent = std::min(extent, std::max(1, largest_wheel(size.width(), stack.below ? full + stack.gap : 0, stack.shared_well)));
    }
    fit = fit_block(stack.block, m, size.height() - stack.gap - extent, track);
    rows_height = block_height(stack.block, m, fit.squeeze, fit.track);
  }
  const int control_y = stack.below ? rows_height + stack.gap : 0;
  if (wheel) {
    extent = std::clamp(extent, 0, largest_wheel(size.width(), control_y, stack.shared_well));
    g.wheel = QRect(wheel_left(size.width(), extent, control_y, stack.shared_well), control_y, extent, extent);
  } else {
    g.field = QRect(content_x, control_y, size.width() - content_x - kStripGap - kStripWidth, extent);
    g.hue_strip = QRect(size.width() - kStripWidth, control_y, kStripWidth, extent);
  }
  g.extent = extent;
  if (!stack.block.empty()) {
    place_block(g, stack.block, parts, m, fit, QPoint(stack.rows_x, stack.below ? 0 : extent + stack.gap), rows_width);
  }
  return g;
}

// The column beside the control, in one of its forms.
enum class ColumnForm {
  // A letter and a box in each row.
  Boxes,
  // Letter, track and box in line.
  Inline,
  // The track under its box.
  Under,
  // Lines of vertical sliders.
  Vertical,
};

struct Column {
  int rows{0};
  int tracks{0};
  // The gap between two sets is wider than the one between their rows.
  int set_gaps{0};
  int label_width{0};
  int box_width{0};
};

Column make_column(const ColorPanelParts& parts, const ColorPanelMetrics& m) {
  Column column;
  const auto sets = shown_sets(parts);
  column.tracks = slider_count(sets);
  // R, G and B take a row each under the hex field when no sliders do.
  column.rows = column.tracks + (parts.fields ? (sets.empty() ? 4 : 1) : 0);
  column.set_gaps = kSetExtraGap * std::max(0, static_cast<int>(sets.size()) - 1);
  column.label_width = std::max(widest(m.label_widths, sets), parts.fields ? m.hex_label_width : 0);
  column.box_width = widest(m.plain_box_widths, sets);
  if (parts.fields && sets.empty()) {
    for (std::size_t index = 0; index < m.rgb_box_widths.size(); ++index) {
      column.label_width = std::max(column.label_width, m.rgb_label_widths[index]);
      column.box_width = std::max(column.box_width, m.rgb_box_widths[index]);
    }
  }
  return column;
}

struct ColumnPlan {
  ColumnForm form{ColumnForm::Boxes};
  std::vector<SetGroup> lines{};
  int width{0};
  int least_height{0};
  int full_height{0};
  int most_height{0};
};

Block vertical_column_block(const ColorPanelParts& parts, std::vector<SetGroup> lines) {
  Block block;
  block.fields = parts.fields;
  block.vertical = true;
  block.groups = std::move(lines);
  block.fields_gap = kLabelSpacing;
  block.closes = true;
  return block;
}

// Every form the column can take, the one preferred first.
std::vector<ColumnPlan> column_plans(const ColorPanelParts& parts, const ColorPanelMetrics& m) {
  const auto column = make_column(parts, m);
  const int lead = column.label_width + kLabelSpacing;
  const int hex_width = parts.fields ? m.hex_field_minimum : 0;
  std::vector<ColumnPlan> plans;
  if (is_vertical(parts)) {
    const auto closest = closest_pitch(m, shown_sets(parts));
    for (auto& lines : line_breaks(shown_sets(parts))) {
      const auto block = vertical_column_block(parts, lines);
      plans.push_back({.form = ColumnForm::Vertical,
                       .lines = std::move(lines),
                       .width = std::max(widest_line(closest, block.groups),
                                         parts.fields ? m.hex_label_width + kLabelSpacing + hex_width : 0),
                       .least_height = block_minimum(block, m),
                       .full_height = block_height(block, m, Squeeze{}, kVerticalTrackBeside)});
    }
    return plans;
  }
  const int least = std::min(m.row_minimum, m.plain_row_height);
  const int least_gaps = (column.rows - 1) * kClosedRowGap + column.set_gaps;
  const int full = column.rows * m.plain_row_height + (column.rows - 1) * kBoxRowGap + column.set_gaps;
  if (column.tracks == 0) {
    plans.push_back({.form = ColumnForm::Boxes,
                     .width = lead + std::max(column.box_width, hex_width),
                     .least_height = column.rows * least + least_gaps,
                     .full_height = full,
                     .most_height = full});
    return plans;
  }
  plans.push_back({.form = ColumnForm::Inline,
                   .width = lead + std::max(kTrackMinimumWidth + kTrackSpacing + column.box_width, hex_width),
                   .least_height = column.rows * least + least_gaps,
                   .full_height = full,
                   .most_height = full});
  const int under_full = full + column.tracks * (kTrackBelowBoxSpacing + kLowTrackHeight);
  plans.push_back({.form = ColumnForm::Under,
                   .width = lead + std::max({kTrackMinimumWidth, column.box_width, hex_width}),
                   .least_height = column.rows * least + least_gaps +
                                   column.tracks * (kTrackBelowBoxSpacing + kLowTrackHeight),
                   .full_height = under_full,
                   .most_height = under_full});
  return plans;
}

// The control's width beside a column at its narrowest.
int control_room(int width, const ColumnPlan& plan) { return width - kPartGap - plan.width; }

// The forms that leave the control a usable width.
std::vector<ColumnPlan> fitting_plans(const ColorPanelParts& parts, const ColorPanelMetrics& m, int width) {
  auto plans = column_plans(parts, m);
  std::erase_if(plans, [width](const ColumnPlan& plan) { return control_room(width, plan) < kUsableWheel; });
  return plans;
}

int beside_width(const ColorPanelParts& parts, int width) { return width - (parts.swatches ? kWellColumn : 0); }

int wheel_view_minimum(const ColorPanelMetrics& m) {
  constexpr int kRows = 4;
  return std::max(kWheelViewMinimum, kRows * m.row_minimum + (kRows - 1) * kClosedRowGap);
}

// A column's form with the control sized: what place_column needs.
struct BesideFit {
  ColumnForm form{ColumnForm::Boxes};
  std::vector<SetGroup> lines;
  // The wheel's side; a cube fills what the column leaves.
  int side{0};
  bool letters{true};
  bool rgb{false};
  int widest{0};
};

// The Wheel view (GitHub issue 870). The wheel is sized first; the room left beside it, never a
// fixed width, picks the column's form: slider rows once a track gets kTrackMinimumWidth, with
// R, G and B on the hex line once it has room for them; with less room the tracks under the boxes
// when the page is tall enough; on a page too narrow and too short for either, letters and boxes.
// When the page is too narrow for those, the wheel first shrinks toward kUsableWheel with the
// boxes at their minimum width, then the letters hide, then the column is clipped at its right
// edge; the wheel never goes below min(page height, kUsableWheel) for it. The sliders never go
// away as the page gets wider or taller.
BesideFit fit_wheel_view(const ColorPanelParts& parts, const ColorPanelMetrics& m, int w, int h) {
  const auto column = make_column(parts, m);
  const auto sets = shown_sets(parts);
  const int box_minimum = std::max(m.hex_field_minimum, widest(m.plain_box_minimums, sets));
  const int lead = column.label_width + kLabelSpacing;
  BesideFit fit;
  const int usable = std::min(h, kUsableWheel);
  int side = std::min(h, w - kPartGap - (lead + box_minimum));
  fit.letters = side >= usable;
  if (!fit.letters) {
    side = std::max(std::min(h, w - kPartGap - box_minimum), usable);
  }
  fit.side = std::clamp(side, 0, std::max(0, std::min(w, h)));
  const int room = std::max(0, w - fit.side - kPartGap);
  // The tracks under the boxes are as wide as the boxes, so that form needs only the height.
  const int under_height = column.rows * std::min(m.row_minimum, m.plain_row_height) +
                           column.tracks * (kTrackBelowBoxSpacing + kLowTrackHeight + kClosedRowGap);
  const int sliders_need = lead + kTrackMinimumWidth + kTrackSpacing + column.box_width;
  const int rgb_needs = lead + m.hex_field_minimum + kLabelSpacing + rgb_group_width(m);
  // Slider rows only on a page wide enough to keep them until it is tall enough for tracks
  // under the boxes: on a narrower one they would go and come back as it gets taller.
  const bool sliders = fit.letters && room >= sliders_need && w >= under_height + kPartGap + sliders_need;
  const bool under = fit.letters && !sliders && h >= under_height;
  fit.form = sliders ? ColumnForm::Inline : (under ? ColumnForm::Under : ColumnForm::Boxes);
  fit.rgb = sliders && room >= rgb_needs;
  fit.widest = sliders ? std::max({kSliderColumnMaximumWidth, sliders_need, fit.rgb ? rgb_needs : 0})
               : under ? sliders_need
                       : kBoxColumnMaximumWidth;
  return fit;
}

// What a control needs beside vertical sliders over its side: a cube has its hue strip there. Without
// it a line of sliders that leaves the cube as wide as it is high would win over two that leave its
// field square.
int upright_strip(const ColorPanelParts& parts) {
  return is_vertical(parts) && parts.control == ColorPanelControl::Cube ? kStripGap + kStripWidth : 0;
}

BesideFit fit_beside(const ColorPanelParts& parts, const ColorPanelMetrics& m, int w, int h) {
  if (is_color_panel_wheel_view(parts)) {
    return fit_wheel_view(parts, m, w, h);
  }
  const auto plans = fitting_plans(parts, m, w);
  // The form that leaves the largest control, among those the height has room for.
  const ColumnPlan* best = nullptr;
  const int wanted = h + upright_strip(parts);
  int side = 0;
  for (const auto& plan : plans) {
    const int candidate = std::min(wanted, control_room(w, plan));
    if (plan.least_height <= h && candidate > side) {
      best = &plan;
      side = candidate;
    }
  }
  side = std::min(side, h);
  if (best == nullptr) {
    // Shorter than the minimum height: the lowest form.
    best = &*std::min_element(plans.begin(), plans.end(), [](const ColumnPlan& left, const ColumnPlan& right) {
      return left.least_height < right.least_height;
    });
    side = std::min(h, control_room(w, *best));
  }
  BesideFit fit;
  fit.form = best->form;
  fit.lines = best->lines;
  fit.side = side;
  const auto column = make_column(parts, m);
  const int lead = column.label_width + kLabelSpacing;
  const int hash = fit.form == ColumnForm::Vertical ? m.hex_label_width + kLabelSpacing : lead;
  const int rgb_needs = hash + m.hex_field_minimum + kLabelSpacing + rgb_group_width(m);
  // A cube shares the width it does not need with the column.
  const int spare = control_room(w, *best) - side;
  const int room = parts.control == ColorPanelControl::Cube ? best->width + spare / 2 : best->width + spare;
  fit.rgb = has_rgb_boxes(parts) && (fit.form == ColumnForm::Inline || fit.form == ColumnForm::Vertical) && room >= rgb_needs;
  switch (fit.form) {
    case ColumnForm::Inline:
      fit.widest = std::max({kSliderColumnMaximumWidth, best->width, fit.rgb ? rgb_needs : 0});
      break;
    case ColumnForm::Under:
      fit.widest = std::max(best->width, lead + kTrackMinimumWidth + kTrackSpacing + column.box_width);
      break;
    case ColumnForm::Vertical:
      fit.widest = std::max({best->width, widest_line(Pitch{std::max(kVerticalColumn, least_column(m, shown_sets(parts)))}, fit.lines),
                             fit.rgb ? rgb_needs : 0});
      break;
    case ColumnForm::Boxes:
      fit.widest = std::max(best->width, kBoxColumnMaximumWidth);
      break;
  }
  return fit;
}

ColorPanelHeights beside_heights(const ColorPanelParts& parts, const ColorPanelMetrics& m, int width, int extent) {
  ColorPanelHeights heights;
  heights.ordinary_cap = true;
  heights.maximum = kBesideMaximum;
  const int wanted = extent > 0 ? extent : kBesideOpening;
  if (is_color_panel_wheel_view(parts)) {
    heights.minimum = wheel_view_minimum(m);
    heights.opening = std::max(heights.minimum, wanted);
    return heights;
  }
  const int room = beside_width(parts, width);
  const auto plans = fitting_plans(parts, m, room);
  int least = plans.front().least_height;
  for (const auto& plan : plans) {
    least = std::min(least, plan.least_height);
  }
  heights.minimum = std::max(kUsableWheel, least);
  if (!is_vertical(parts)) {
    heights.maximum = std::max({heights.minimum, heights.maximum, plans.front().most_height});
    heights.opening = std::clamp(std::max(wanted, plans.front().full_height), heights.minimum, heights.maximum);
    return heights;
  }
  // Vertical sliders open no taller than the same ones as rows, with the control at least as large.
  auto rows = parts;
  rows.orientation = ColorPanelOrientation::Horizontal;
  ColorPanelHeights rows_heights;
  int side = kUsableWheel;
  if (is_color_panel_wheel_view(rows) || !fitting_plans(rows, m, room).empty()) {
    rows_heights = beside_heights(rows, m, width, 0);
    side = fit_beside(rows, m, room, rows_heights.opening).side;
  }
  int most = 0;
  for (const auto& plan : plans) {
    most = std::max(most, control_room(room, plan));
  }
  const int needed = std::max(side, std::min(side + upright_strip(parts), most));
  int opening = 0;
  for (const auto& plan : plans) {
    // Shorter tracks before a taller panel.
    const int height = std::max(side, rows_heights.opening > 0 ? std::clamp(rows_heights.opening, plan.least_height, plan.full_height)
                                                               : plan.full_height);
    if (control_room(room, plan) >= needed && (opening == 0 || height < opening)) {
      opening = height;
    }
  }
  if (opening == 0) {
    opening = rows_heights.opening;
  }
  heights.maximum = std::max({heights.minimum, heights.maximum, opening, rows_heights.maximum});
  heights.opening = std::clamp(std::max(wanted, opening), heights.minimum, heights.maximum);
  return heights;
}

void place_column(ColorPanelGeometry& g, const ColorPanelParts& parts, const ColorPanelMetrics& m, const BesideFit& fit,
                  int column_x, int column_width, int h) {
  if (fit.form == ColumnForm::Vertical) {
    const auto block = vertical_column_block(parts, fit.lines);
    const auto rows = fit_block(block, m, h, kVerticalTrackMaximum);
    const int y = std::max(0, h - block_height(block, m, rows.squeeze, rows.track)) / 2;
    place_block(g, block, parts, m, rows, QPoint(column_x, y), column_width);
    if (!fit.rgb && parts.fields) {
      g.rgb_labels = {};
      g.rgb_boxes = {};
      place_fields(g, m, g.hex_row, m.hex_label_width, false);
    }
    return;
  }
  const auto column = make_column(parts, m);
  const bool under = fit.form == ColumnForm::Under;
  const bool sliders = fit.form == ColumnForm::Inline;
  const int lead = column.label_width + kLabelSpacing;
  const int field_x = column_x + (fit.letters ? lead : 0);
  const int field_width = std::max(0, column_x + column_width - field_x);
  // The rows close up, then get lower, before they would leave a short page. Tracks under the
  // boxes get lower before the gap to the next box does, so each reads as its own box's.
  const int smallest_gaps = (column.rows - 1) * kClosedRowGap + column.set_gaps;
  const int below_boxes = under ? column.tracks * (kTrackBelowBoxSpacing + kLowTrackHeight) : 0;
  const int height = std::clamp((h - below_boxes - smallest_gaps) / column.rows, 0, m.plain_row_height);
  const int track_height =
      under ? std::clamp((h - column.rows * height - column.set_gaps) / column.tracks - kBoxRowGap - kTrackBelowBoxSpacing,
                         kLowTrackHeight, kColorPanelTrackHeight)
            : kColorPanelTrackHeight;
  const int track_step = under ? kTrackBelowBoxSpacing + track_height : 0;
  const int lines_height = column.rows * height + column.tracks * track_step + column.set_gaps;
  const int gap = std::clamp((h - lines_height) / std::max(1, column.rows - 1), kClosedRowGap,
                             sliders || under ? kSliderRowGap : kBoxRowGap);
  int y = std::max(0, h - (lines_height + (column.rows - 1) * gap)) / 2;
  if (parts.fields) {
    // "#" takes the letters' width, so the hex field starts where the other rows' fields do.
    place_fields(g, m, QRect(column_x, y, column_width, height), fit.letters ? column.label_width : 0, fit.rgb);
    y += height + gap;
    if (column.tracks == 0) {
      for (std::size_t index = 0; index < g.rgb_boxes.size(); ++index) {
        g.rgb_labels[index] = QRect(column_x, y, column.label_width, height);
        g.rgb_boxes[index] = QRect(field_x, y, field_width, height);
        g.hex_row.setBottom(y + height - 1);
        y += height + gap;
      }
    }
  }
  for (const int set : shown_sets(parts)) {
    for (int index = 0; index < kColorPanelSetSize[static_cast<std::size_t>(set)]; ++index) {
      auto& row = g.rows[static_cast<std::size_t>(kColorPanelSetFirst[static_cast<std::size_t>(set)] + index)];
      if (fit.letters) {
        row.label = QRect(column_x, y, column.label_width, height);
      }
      if (sliders) {
        row.track = QRect(field_x, y + (height - track_height) / 2, field_width - kTrackSpacing - column.box_width, track_height);
        row.box = QRect(column_x + column_width - column.box_width, y, column.box_width, height);
      } else {
        row.box = QRect(field_x, y, field_width, height);
        if (under) {
          row.track = QRect(field_x, y + height + kTrackBelowBoxSpacing, field_width, track_height);
        }
      }
      y += height + track_step + gap;
    }
    y += kSetExtraGap;
  }
}

ColorPanelGeometry beside_geometry(const ColorPanelParts& parts, const ColorPanelMetrics& m, QSize size) {
  ColorPanelGeometry g;
  g.plain_rows = true;
  g.vertical = is_vertical(parts);
  if (parts.swatches) {
    g.well = QRect(0, 0, kColorPanelWellWidth, kColorPanelWellHeight);
  }
  const int w = std::max(0, beside_width(parts, size.width()));
  const int h = size.height();
  const int x = size.width() - w;
  g.content = QRect(x, 0, w, h);
  g.extent = h;
  const auto fit = fit_beside(parts, m, w, h);
  if (parts.control == ColorPanelControl::Cube) {
    int least = 0;
    for (const auto& plan : fitting_plans(parts, m, w)) {
      if (plan.form == fit.form && plan.lines == fit.lines) {
        least = plan.width;
      }
    }
    const int spare = std::max(0, w - kPartGap - least - fit.side);
    const int column_width = std::min(fit.widest, least + spare / 2);
    const int cube_width = w - kPartGap - column_width;
    g.field = QRect(x, 0, cube_width - kStripGap - kStripWidth, h);
    g.hue_strip = QRect(x + cube_width - kStripWidth, 0, kStripWidth, h);
    place_column(g, parts, m, fit, x + cube_width + kPartGap, column_width, h);
    return g;
  }
  const int column_width = std::min(std::max(0, w - fit.side - kPartGap), fit.widest);
  // Width the block does not need is split evenly on both sides (the #865 follow-up).
  const int left = x + std::max(0, w - (fit.side + kPartGap + column_width)) / 2;
  g.wheel = QRect(left, (h - fit.side) / 2, fit.side, fit.side);
  place_column(g, parts, m, fit, left + fit.side + kPartGap, column_width, h);
  return g;
}

}  // namespace

int ColorPanelParts::slider_sets() const noexcept {
  return static_cast<int>(std::count(sliders.begin(), sliders.end(), true));
}

int ColorPanelParts::count() const noexcept {
  return slider_sets() + (control != ColorPanelControl::None ? 1 : 0) + (fields ? 1 : 0) + (swatches ? 1 : 0);
}

ColorPanelPosition ColorPanelParts::position() const noexcept {
  return control == ColorPanelControl::Wheel ? wheel_position : cube_position;
}

void ColorPanelParts::set_position(ColorPanelPosition position) noexcept {
  (control == ColorPanelControl::Wheel ? wheel_position : cube_position) = position;
}

ColorPanelParts ColorPanelParts::normalized() const noexcept {
  auto parts = *this;
  const ColorPanelParts defaults;
  if (control != ColorPanelControl::Cube || !has_rows()) {
    parts.cube_position = defaults.cube_position;
  }
  if (control != ColorPanelControl::Wheel || !has_rows()) {
    parts.wheel_position = defaults.wheel_position;
  }
  if (slider_sets() == 0) {
    parts.orientation = defaults.orientation;
  }
  return parts;
}

bool is_color_panel_wheel_view(const ColorPanelParts& parts) noexcept {
  return parts.control == ColorPanelControl::Wheel && parts.wheel_position == ColorPanelPosition::Beside && parts.fields &&
         parts.swatches && parts.orientation == ColorPanelOrientation::Horizontal &&
         parts.sliders == std::array<bool, kColorPanelSetCount>{false, true, false};
}

ColorPanelPosition color_panel_position(const ColorPanelParts& parts, const ColorPanelMetrics& metrics, int width) {
  if (parts.control == ColorPanelControl::None || !parts.has_rows()) {
    return ColorPanelPosition::Above;
  }
  if (parts.position() == ColorPanelPosition::Beside && !is_color_panel_wheel_view(parts) &&
      fitting_plans(parts, metrics, beside_width(parts, width)).empty()) {
    return ColorPanelPosition::Above;
  }
  return parts.position();
}

int color_panel_minimum_width(const ColorPanelParts& parts, const ColorPanelMetrics& m) {
  if (is_color_panel_wheel_view(parts)) {
    return kWellColumn + kWheelViewMinimum;
  }
  // Beside gives way to Above, whose rows are the narrowest.
  const bool wheel = parts.control == ColorPanelControl::Wheel;
  const bool below = parts.has_rows() && parts.position() == ColorPanelPosition::Below;
  const int rows_x = parts.swatches && !(wheel && !below) ? kWellColumn : 0;
  const auto sets = shown_sets(parts);
  int rows = 0;
  if (is_vertical(parts)) {
    for (const int set : sets) {
      rows = std::max(rows, line_width(closest_pitch(m, sets), {set}));
    }
  } else if (!sets.empty()) {
    rows = std::max(widest(m.label_widths, sets), parts.fields ? m.hex_label_width : 0) + 2 * kFullRowSpacing +
           kFullTrackMinimum + widest(m.full_box_widths, sets);
  }
  if (parts.fields) {
    const int hash = sets.empty() || is_vertical(parts)
                         ? m.hex_label_width
                         : std::max(widest(m.label_widths, sets), m.hex_label_width) + kFullRowSpacing - kLabelSpacing;
    rows = std::max(rows, hash + kLabelSpacing + m.hex_field_minimum +
                              (has_rgb_boxes(parts) ? kLabelSpacing + rgb_group_width(m) : 0));
  }
  int width = std::max(rows_x + rows, parts.swatches ? kColorPanelWellWidth : 0);
  if (parts.control == ColorPanelControl::Cube) {
    width = std::max(width, rows_x + kFieldMinimumWidth + kStripGap + kStripWidth);
  } else if (wheel) {
    width = std::max(width, (parts.swatches ? kWellColumn : 0) + kUsableWheel);
  }
  return width;
}

ColorPanelHeights color_panel_heights(const ColorPanelParts& parts, const ColorPanelMetrics& metrics, int width, int extent) {
  if (color_panel_position(parts, metrics, width) == ColorPanelPosition::Beside) {
    return beside_heights(parts, metrics, width, extent);
  }
  return stack_heights(parts, metrics, width, extent);
}

ColorPanelGeometry color_panel_geometry(const ColorPanelParts& parts, const ColorPanelMetrics& metrics, QSize size) {
  if (color_panel_position(parts, metrics, size.width()) == ColorPanelPosition::Beside) {
    return beside_geometry(parts, metrics, size);
  }
  return stack_geometry(parts, metrics, size);
}

}  // namespace patchy::ui
