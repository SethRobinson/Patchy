#include "core/font_match_index.hpp"

#include <algorithm>
#include <cmath>

namespace patchy {

namespace {

// Bounds on what a file may ask for, well above what the index holds.
constexpr std::size_t kMaxBlocks = 4096;
constexpr std::size_t kMaxRawBlock = 64U * 1024U * 1024U;
constexpr double kInkUnitsPerEm = 96.0;

// Reads little-endian values and never past the end: after a failed read `ok` stays false.
class Reader {
public:
  explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

  [[nodiscard]] bool ok() const { return ok_; }
  [[nodiscard]] std::size_t position() const { return position_; }

  std::span<const std::uint8_t> take(std::size_t count) {
    if (!ok_ || count > bytes_.size() - position_) {
      ok_ = false;
      return {};
    }
    const auto part = bytes_.subspan(position_, count);
    position_ += count;
    return part;
  }
  std::uint32_t number(int size) {
    const auto part = take(static_cast<std::size_t>(size));
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < part.size(); ++i) {
      value |= static_cast<std::uint32_t>(part[i]) << (8U * i);
    }
    return value;
  }
  std::int16_t signed16() { return static_cast<std::int16_t>(static_cast<std::uint16_t>(number(2))); }
  std::string_view name() {
    const auto part = take(number(1));
    return {reinterpret_cast<const char*>(part.data()), part.size()};
  }

private:
  std::span<const std::uint8_t> bytes_;
  std::size_t position_ = 0;
  bool ok_ = true;
};

std::size_t character_index(char c) { return static_cast<std::size_t>(static_cast<unsigned char>(c) - 32U); }

// The typed line laid out in em units, y down from the baseline.
struct Line {
  std::vector<double> pens;
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
};

int kerning(const FontIndexStyle& style, std::size_t first, std::size_t second) {
  // The pairs are sorted by first, then second character.
  const auto begin = std::lower_bound(style.kern_first.begin(), style.kern_first.end(), first);
  for (auto i = static_cast<std::size_t>(begin - style.kern_first.begin());
       i < style.kern_first.size() && style.kern_first[i] == first; ++i) {
    if (style.kern_second[i] == second) {
      const auto low = static_cast<std::uint16_t>(style.kern_value[2 * i]);
      const auto high = static_cast<std::uint16_t>(style.kern_value[2 * i + 1]);
      return static_cast<std::int16_t>(static_cast<std::uint16_t>(low | (high << 8U)));
    }
  }
  return 0;
}

// Pens without letter spacing; empty when the style lacks a character.
std::optional<std::vector<double>> natural_pens(const FontIndexStyle& style, std::string_view text) {
  std::vector<double> pens;
  pens.reserve(text.size());
  double pen = 0.0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto index = character_index(text[i]);
    if (style.advance[index] == FontIndexStyle::kMissing) {
      return std::nullopt;
    }
    if (i > 0) {
      pen += kerning(style, character_index(text[i - 1]), index) / 1000.0;
    }
    pens.push_back(pen);
    pen += style.advance[index] / 1000.0;
  }
  return pens;
}

std::optional<Line> layout_line(const FontIndexStyle& style, std::string_view text, const std::vector<double>& natural,
                                double tracking) {
  Line line;
  line.pens.resize(text.size());
  bool any = false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    line.pens[i] = natural[i] + tracking * static_cast<double>(i);
    const auto& ink = style.ink[character_index(text[i])];
    if (ink[2] <= ink[0] || ink[3] <= ink[1]) {
      continue;  // a space
    }
    const double left = line.pens[i] + ink[0] / kInkUnitsPerEm;
    const double right = line.pens[i] + ink[2] / kInkUnitsPerEm;
    const double top = ink[1] / kInkUnitsPerEm;
    const double bottom = ink[3] / kInkUnitsPerEm;
    line.x0 = any ? std::min(line.x0, left) : left;
    line.y0 = any ? std::min(line.y0, top) : top;
    line.x1 = any ? std::max(line.x1, right) : right;
    line.y1 = any ? std::max(line.y1, bottom) : bottom;
    any = true;
  }
  if (!any || !(line.x1 - line.x0 > 0.01) || !(line.y1 - line.y0 > 0.01)) {
    return std::nullopt;
  }
  return line;
}

// The line's ink box on a grid of out_width x out_height values. A grid finer than the pictures
// reads them by linear interpolation; a coarser one averages several such samples a value.
std::vector<double> compose_line(const FontIndexStyle& style, int pixels_per_em, std::string_view text, const Line& line,
                                 int out_width, int out_height) {
  std::vector<double> out(static_cast<std::size_t>(out_width) * static_cast<std::size_t>(out_height), 0.0);
  const double step_x = (line.x1 - line.x0) / out_width;
  const double step_y = (line.y1 - line.y0) / out_height;
  const int samples_x = static_cast<int>(std::clamp(std::ceil(step_x * pixels_per_em), 1.0, 8.0));
  const int samples_y = static_cast<int>(std::clamp(std::ceil(step_y * pixels_per_em), 1.0, 8.0));
  const double weight = 1.0 / (samples_x * samples_y);
  struct Sample {
    int at;       // the lower of the two picture pixels, possibly one outside
    double part;  // of the upper one
  };
  std::vector<Sample> columns;
  std::vector<double> picture;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto index = character_index(text[i]);
    const int width = style.width[index];
    const int height = style.height[index];
    if (width == 0 || height == 0) {
      continue;
    }
    // The picture with a blank border, so every interpolation reads inside it.
    const int wide = width + 2;
    picture.assign(static_cast<std::size_t>(wide) * static_cast<std::size_t>(height + 2), 0.0);
    const auto stride = static_cast<std::size_t>((width + 1) / 2);
    for (int y = 0; y < height; ++y) {
      const auto* row = style.pictures.data() + style.picture[index] + static_cast<std::size_t>(y) * stride;
      for (int x = 0; x < width; ++x) {
        const auto pair = row[x / 2];
        const int value = (x & 1) == 0 ? pair >> 4U : pair & 15U;
        picture[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(wide) + static_cast<std::size_t>(x + 1)] =
            value / 15.0;
      }
    }
    // Picture pixels from the line's left and top edge; a picture pixel's value sits at its middle.
    const double origin_x = (line.x0 - line.pens[i]) * pixels_per_em - style.left[index] - 0.5;
    const double origin_y = line.y0 * pixels_per_em - style.top[index] - 0.5;
    const double scale_x = step_x * pixels_per_em;
    const double scale_y = step_y * pixels_per_em;
    // Clamped before the conversion: a damaged file can put a letter anywhere.
    const auto place = [](double value, int most) {
      return static_cast<int>(std::clamp(value, 0.0, static_cast<double>(most)));
    };
    const int first_x = place(std::floor((-1.0 - origin_x) / scale_x), out_width);
    const int last_x = place(std::ceil((width - origin_x) / scale_x) + 1.0, out_width);
    const int first_y = place(std::floor((-1.0 - origin_y) / scale_y), out_height);
    const int last_y = place(std::ceil((height - origin_y) / scale_y) + 1.0, out_height);
    const auto sample = [](double position, int size) {
      const double floor = std::floor(position);
      const int at = static_cast<int>(floor) + 1;  // into the bordered picture
      return at < 0 || at > size ? Sample{-1, 0.0} : Sample{at, position - floor};
    };
    columns.clear();
    for (int x = first_x; x < last_x; ++x) {
      for (int s = 0; s < samples_x; ++s) {
        columns.push_back(sample(origin_x + (x + (s + 0.5) / samples_x) * scale_x, width));
      }
    }
    for (int y = first_y; y < last_y; ++y) {
      for (int x = first_x; x < last_x; ++x) {
        double sum = 0.0;
        for (int t = 0; t < samples_y; ++t) {
          const auto row = sample(origin_y + (y + (t + 0.5) / samples_y) * scale_y, height);
          if (row.at < 0) {
            continue;
          }
          const double* upper = picture.data() + static_cast<std::size_t>(row.at) * static_cast<std::size_t>(wide);
          const double* lower = upper + wide;
          for (int s = 0; s < samples_x; ++s) {
            const auto& column = columns[static_cast<std::size_t>((x - first_x) * samples_x + s)];
            if (column.at < 0) {
              continue;
            }
            const double above = upper[column.at] + (upper[column.at + 1] - upper[column.at]) * column.part;
            const double below = lower[column.at] + (lower[column.at + 1] - lower[column.at]) * column.part;
            sum += above + (below - above) * row.part;
          }
        }
        // Letters that overlap cover like two layers of the same ink.
        auto& value = out[static_cast<std::size_t>(y) * static_cast<std::size_t>(out_width) + static_cast<std::size_t>(x)];
        value = 1.0 - (1.0 - value) * (1.0 - std::min(1.0, sum * weight));
      }
    }
  }
  return out;
}

}  // namespace

std::optional<FontIndexHeader> read_font_index_header(std::span<const std::uint8_t> file) {
  Reader reader(file);
  const auto magic = reader.take(4);
  if (!reader.ok() || magic[0] != 'P' || magic[1] != 'F' || magic[2] != 'I' || magic[3] != 'X' ||
      reader.number(2) != static_cast<std::uint32_t>(kFontIndexVersion)) {
    return std::nullopt;
  }
  FontIndexHeader header;
  header.pixels_per_em = static_cast<int>(reader.number(2));
  header.families = static_cast<int>(reader.number(4) & 0x7fffffffU);
  header.styles = static_cast<int>(reader.number(4) & 0x7fffffffU);
  const auto commit = reader.take(40);
  header.commit.assign(reinterpret_cast<const char*>(commit.data()), commit.size());
  const auto blocks = reader.number(4);
  if (!reader.ok() || header.pixels_per_em < 4 || header.pixels_per_em > 256 || blocks == 0 || blocks > kMaxBlocks) {
    return std::nullopt;
  }
  for (std::uint32_t i = 0; i < blocks; ++i) {
    FontIndexBlock block;
    block.packed_size = reader.number(4);
    block.raw_size = reader.number(4);
    if (!reader.ok() || block.packed_size == 0 || block.raw_size == 0 || block.raw_size > kMaxRawBlock) {
      return std::nullopt;
    }
    header.blocks.push_back(block);
  }
  std::size_t offset = reader.position();
  for (auto& block : header.blocks) {
    if (block.packed_size > file.size() - offset) {
      return std::nullopt;
    }
    block.offset = offset;
    offset += block.packed_size;
  }
  return offset == file.size() ? std::optional(std::move(header)) : std::nullopt;
}

std::vector<FontIndexStyle> read_font_index_block(std::span<const std::uint8_t> raw) {
  Reader reader(raw);
  std::vector<FontIndexStyle> styles;
  const auto families = reader.number(2);
  for (std::uint32_t f = 0; f < families && reader.ok(); ++f) {
    const auto family = reader.name();
    const auto count = reader.number(2);
    for (std::uint32_t s = 0; s < count && reader.ok(); ++s) {
      FontIndexStyle style;
      style.family = family;
      style.name = reader.name();
      style.weight = static_cast<int>(reader.number(2));
      style.italic = reader.number(1) != 0;
      for (auto& advance : style.advance) {
        advance = reader.signed16();
      }
      for (std::size_t side = 0; side < 4; ++side) {
        for (auto& ink : style.ink) {
          ink[side] = reader.signed16();
        }
      }
      for (auto* side : {&style.left, &style.top}) {
        for (auto& value : *side) {
          value = static_cast<std::int8_t>(static_cast<std::uint8_t>(reader.number(1)));
        }
      }
      for (auto* side : {&style.width, &style.height}) {
        for (auto& value : *side) {
          value = static_cast<std::uint8_t>(reader.number(1));
        }
      }
      const auto pairs = reader.number(2);
      style.kern_first = reader.take(pairs);
      style.kern_second = reader.take(pairs);
      style.kern_value = reader.take(static_cast<std::size_t>(pairs) * 2U);
      style.pictures = reader.take(reader.number(4));
      std::size_t at = 0;
      for (std::size_t c = 0; c < style.picture.size(); ++c) {
        style.picture[c] = static_cast<std::uint32_t>(at);
        at += static_cast<std::size_t>((style.width[c] + 1) / 2) * style.height[c];
      }
      if (!reader.ok() || at != style.pictures.size()) {
        return {};
      }
      styles.push_back(style);
    }
  }
  return reader.ok() && reader.position() == raw.size() ? styles : std::vector<FontIndexStyle>{};
}

bool font_index_can_compose(std::string_view text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= 32 && c < 127; });
}

std::optional<FontIndexMatch> score_font_index_style(const FontIndexStyle& style, int pixels_per_em,
                                                     std::string_view text, const FontMatchTarget& target,
                                                     const FontMatchSettings& settings,
                                                     std::span<const double> trackings) {
  if (!font_index_can_compose(text)) {
    return std::nullopt;
  }
  const auto natural = natural_pens(style, text);
  if (!natural.has_value()) {
    return std::nullopt;
  }
  std::optional<FontIndexMatch> best;
  for (const double tracking : trackings) {
    const auto line = layout_line(style, text, *natural, tracking);
    if (!line.has_value()) {
      continue;
    }
    const double ratio = (line->x1 - line->x0) / (line->y1 - line->y0);
    // The ratio alone can already cost more than the best line so far.
    const double stretch = std::log(ratio / target.ratio);
    if (best.has_value() && settings.aspect_weight * stretch * stretch >= best->cost) {
      continue;
    }
    const auto inner = compose_line(style, pixels_per_em, text, *line, target.grid_width, target.grid_height);
    const auto cost = font_match_grid_cost(target, inner, ratio, settings);
    if (cost.has_value() && (!best.has_value() || *cost < best->cost)) {
      best = FontIndexMatch{*cost, tracking, target.box.height() / (line->y1 - line->y0)};
    }
  }
  return best;
}

std::optional<FontMatchInk> draw_font_index_line(const FontIndexStyle& style, int pixels_per_em, std::string_view text,
                                                 double tracking, int height) {
  if (!font_index_can_compose(text) || height < 1) {
    return std::nullopt;
  }
  const auto natural = natural_pens(style, text);
  const auto line = natural.has_value() ? layout_line(style, text, *natural, tracking) : std::nullopt;
  if (!line.has_value()) {
    return std::nullopt;
  }
  const double ratio = (line->x1 - line->x0) / (line->y1 - line->y0);
  const int width = static_cast<int>(std::lround(std::clamp(height * ratio, 1.0, 32768.0)));
  const auto values = compose_line(style, pixels_per_em, text, *line, width, height);
  FontMatchInk ink;
  ink.width = width;
  ink.height = height;
  ink.values.reserve(values.size());
  for (const double value : values) {
    ink.values.push_back(static_cast<float>(value));
  }
  return ink;
}

}  // namespace patchy
