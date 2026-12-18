#include "core/font_match.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace patchy {

namespace {

// Weights of an area resample from `in` samples to `out` samples: output sample o covers the
// input span [o * in / out, (o + 1) * in / out), each input sample weighted by its overlap.
struct AxisWeights {
  std::vector<int> first;        // first input sample of each output sample
  std::vector<int> count;        // how many input samples it reads
  std::vector<double> weights;   // count[o] weights per output sample, stored back to back
  std::vector<std::size_t> start;
};

AxisWeights axis_weights(int in, int out) {
  AxisWeights axis;
  axis.first.resize(static_cast<std::size_t>(out));
  axis.count.resize(static_cast<std::size_t>(out));
  axis.start.resize(static_cast<std::size_t>(out));
  const double scale = static_cast<double>(in) / static_cast<double>(out);
  for (int o = 0; o < out; ++o) {
    const double s0 = o * scale;
    const double s1 = (o + 1) * scale;
    const int i0 = std::clamp(static_cast<int>(std::floor(s0)), 0, in - 1);
    const int i1 = std::clamp(static_cast<int>(std::ceil(s1)), i0 + 1, in);
    axis.first[static_cast<std::size_t>(o)] = i0;
    axis.count[static_cast<std::size_t>(o)] = i1 - i0;
    axis.start[static_cast<std::size_t>(o)] = axis.weights.size();
    double total = 0.0;
    for (int i = i0; i < i1; ++i) {
      const double w = std::max(0.0, std::min(s1, static_cast<double>(i + 1)) - std::max(s0, static_cast<double>(i)));
      axis.weights.push_back(w);
      total += w;
    }
    // Normalize (an upscale's span lies inside one input sample).
    for (int k = 0; k < i1 - i0; ++k) {
      auto& w = axis.weights[axis.start[static_cast<std::size_t>(o)] + static_cast<std::size_t>(k)];
      w = total > 0.0 ? w / total : 1.0 / (i1 - i0);
    }
  }
  return axis;
}

std::vector<double> gaussian_kernel(double sigma) {
  if (!(sigma > 0.0)) {
    return {1.0};
  }
  const int radius = std::max(1, static_cast<int>(std::ceil(sigma * 3.0)));
  std::vector<double> kernel(static_cast<std::size_t>(2 * radius + 1));
  double total = 0.0;
  for (int k = -radius; k <= radius; ++k) {
    const double v = std::exp(-0.5 * (k / sigma) * (k / sigma));
    kernel[static_cast<std::size_t>(k + radius)] = v;
    total += v;
  }
  for (auto& v : kernel) {
    v /= total;
  }
  return kernel;
}

// Separable blur of a width x height grid with zero outside it.
void blur_grid(std::vector<double>& grid, int width, int height, double sigma) {
  const auto kernel = gaussian_kernel(sigma);
  const int radius = static_cast<int>(kernel.size() / 2);
  if (radius == 0) {
    return;
  }
  std::vector<double> temp(grid.size(), 0.0);
  for (int y = 0; y < height; ++y) {
    const double* row = grid.data() + static_cast<std::size_t>(y) * width;
    double* out = temp.data() + static_cast<std::size_t>(y) * width;
    for (int x = 0; x < width; ++x) {
      double sum = 0.0;
      for (int k = -radius; k <= radius; ++k) {
        const int sx = x + k;
        if (sx >= 0 && sx < width) {
          sum += row[sx] * kernel[static_cast<std::size_t>(k + radius)];
        }
      }
      out[x] = sum;
    }
  }
  for (int y = 0; y < height; ++y) {
    double* out = grid.data() + static_cast<std::size_t>(y) * width;
    for (int x = 0; x < width; ++x) {
      double sum = 0.0;
      for (int k = -radius; k <= radius; ++k) {
        const int sy = y + k;
        if (sy >= 0 && sy < height) {
          sum += temp[static_cast<std::size_t>(sy) * width + x] * kernel[static_cast<std::size_t>(k + radius)];
        }
      }
      out[x] = sum;
    }
  }
}

int blur_margin(double sigma) {
  return sigma > 0.0 ? static_cast<int>(std::ceil(sigma * 2.0)) + 1 : 0;
}

// A line on the grid, padded by `margin`, blurred, mean removed, scaled to unit length. Empty when
// the grid is flat.
std::vector<double> normalized_grid(const std::vector<double>& inner, int grid_width, int grid_height, int margin,
                                    double sigma) {
  const int width = grid_width + 2 * margin;
  const int height = grid_height + 2 * margin;
  std::vector<double> grid(static_cast<std::size_t>(width) * height, 0.0);
  for (int y = 0; y < grid_height; ++y) {
    std::copy_n(inner.data() + static_cast<std::size_t>(y) * grid_width, grid_width,
                grid.data() + static_cast<std::size_t>(y + margin) * width + margin);
  }
  blur_grid(grid, width, height, sigma);
  double mean = 0.0;
  for (const double v : grid) {
    mean += v;
  }
  mean /= static_cast<double>(grid.size());
  double norm = 0.0;
  for (auto& v : grid) {
    v -= mean;
    norm += v * v;
  }
  if (!(norm > 1e-12)) {
    return {};
  }
  const double scale = 1.0 / std::sqrt(norm);
  for (auto& v : grid) {
    v *= scale;
  }
  return grid;
}

// The same of the box resampled to the grid.
std::vector<double> comparison_grid(const FontMatchInk& ink, const FontMatchBox& box, int grid_width,
                                    int grid_height, int margin, double sigma) {
  return normalized_grid(font_match_resample(ink, box, grid_width, grid_height), grid_width, grid_height, margin, sigma);
}

// Families that draw no letters, lower case (docs/font-matching.md, "Fonts left out", lists them
// with what each one draws). A name here also covers "<name> <anything>".
constexpr std::array<std::string_view, 17> kFamiliesWithoutLetters{
    // Placeholders: every character is a bar, a blot, a scribble or nothing.
    "adobe blank",
    "adobe notdef",
    "blokk",
    "flow block",
    "flow circular",
    "flow rounded",
    "redacted",
    // Bars and waves for barcodes and charts.
    "libre barcode",
    "linefont",
    "wavefont",
    // Symbol sets on the letter keys.
    "bookshelf symbol 7",
    "marlett",
    "ms reference specialty",
    "mt extra",
    "webdings",
    "wingdings",
    "yarndings",
};

constexpr char ascii_lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

}  // namespace

bool font_match_family_draws_no_letters(std::string_view family) {
  while (!family.empty() && family.front() == ' ') {
    family.remove_prefix(1);
  }
  while (!family.empty() && family.back() == ' ') {
    family.remove_suffix(1);
  }
  return std::any_of(kFamiliesWithoutLetters.begin(), kFamiliesWithoutLetters.end(), [family](std::string_view listed) {
    if (family.size() < listed.size() || (family.size() > listed.size() && family[listed.size()] != ' ')) {
      return false;
    }
    return std::equal(listed.begin(), listed.end(), family.begin(),
                      [](char a, char b) { return a == ascii_lower(b); });
  });
}

FontMatchInk font_match_ink_from_rgba(const std::uint8_t* rgba, int width, int height, std::size_t stride) {
  FontMatchInk ink;
  if (rgba == nullptr || width <= 0 || height <= 0) {
    return ink;
  }
  ink.width = width;
  ink.height = height;
  ink.values.assign(static_cast<std::size_t>(width) * height, 0.0f);
  const auto pixel = [&](int x, int y) { return rgba + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4; };

  // The border ring.
  std::vector<int> border_r;
  std::vector<int> border_g;
  std::vector<int> border_b;
  int transparent = 0;
  int border_count = 0;
  const auto visit_border = [&](int x, int y) {
    const auto* p = pixel(x, y);
    ++border_count;
    if (p[3] < 128) {
      ++transparent;
      return;
    }
    border_r.push_back(p[0]);
    border_g.push_back(p[1]);
    border_b.push_back(p[2]);
  };
  for (int x = 0; x < width; ++x) {
    visit_border(x, 0);
    if (height > 1) {
      visit_border(x, height - 1);
    }
  }
  for (int y = 1; y + 1 < height; ++y) {
    visit_border(0, y);
    if (width > 1) {
      visit_border(width - 1, y);
    }
  }

  std::vector<double> distance(ink.values.size(), 0.0);
  if (transparent * 4 > border_count) {
    // Text on a transparent layer (a quarter of the border is clear, which a crop tight around the
    // text still shows between the letters): the coverage is the alpha.
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        distance[static_cast<std::size_t>(y) * width + x] = pixel(x, y)[3];
      }
    }
  } else {
    const auto median = [](std::vector<int>& values) {
      const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
      std::nth_element(values.begin(), middle, values.end());
      return static_cast<double>(*middle);
    };
    const double bg_r = median(border_r);
    const double bg_g = median(border_g);
    const double bg_b = median(border_b);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const auto* p = pixel(x, y);
        const double alpha = p[3] / 255.0;  // a translucent pixel lies over the background color
        const double dr = (p[0] - bg_r) * alpha;
        const double dg = (p[1] - bg_g) * alpha;
        const double db = (p[2] - bg_b) * alpha;
        distance[static_cast<std::size_t>(y) * width + x] = std::sqrt(dr * dr + dg * dg + db * db);
      }
    }
  }

  // Full ink is the typical distance of the strong pixels: the 90th percentile of the pixels at
  // least half as far from the background as the farthest one. A sparse line (thin script in a
  // loose selection) and a dense one scale alike.
  const double farthest = *std::max_element(distance.begin(), distance.end());
  if (!(farthest >= 8.0)) {
    return ink;  // no ink: all zero
  }
  std::vector<double> strong;
  for (const double d : distance) {
    if (d >= farthest * 0.5) {
      strong.push_back(d);
    }
  }
  const auto rank = static_cast<std::size_t>(std::floor(0.9 * static_cast<double>(strong.size() - 1)));
  std::nth_element(strong.begin(), strong.begin() + static_cast<std::ptrdiff_t>(rank), strong.end());
  const double full = std::max(strong[rank], 1.0);
  for (std::size_t i = 0; i < distance.size(); ++i) {
    ink.values[i] = static_cast<float>(std::min(1.0, distance[i] / full));
  }
  return ink;
}

std::optional<FontMatchBox> font_match_ink_box(const FontMatchInk& ink, float threshold) {
  FontMatchBox box{ink.width, ink.height, -1, -1};
  for (int y = 0; y < ink.height; ++y) {
    for (int x = 0; x < ink.width; ++x) {
      if (ink.at(x, y) >= threshold) {
        box.x0 = std::min(box.x0, x);
        box.y0 = std::min(box.y0, y);
        box.x1 = std::max(box.x1, x + 1);
        box.y1 = std::max(box.y1, y + 1);
      }
    }
  }
  if (box.x1 <= box.x0 || box.y1 <= box.y0) {
    return std::nullopt;
  }
  return box;
}

std::vector<double> font_match_resample(const FontMatchInk& ink, const FontMatchBox& box, int out_width,
                                        int out_height) {
  std::vector<double> out(static_cast<std::size_t>(std::max(0, out_width)) * std::max(0, out_height), 0.0);
  if (out_width <= 0 || out_height <= 0 || box.width() <= 0 || box.height() <= 0) {
    return out;
  }
  const auto columns = axis_weights(box.width(), out_width);
  const auto rows = axis_weights(box.height(), out_height);
  // Horizontal pass over the box's rows, then vertical.
  std::vector<double> temp(static_cast<std::size_t>(box.height()) * out_width, 0.0);
  for (int y = 0; y < box.height(); ++y) {
    const float* row = ink.values.data() + static_cast<std::size_t>(box.y0 + y) * ink.width + box.x0;
    double* dst = temp.data() + static_cast<std::size_t>(y) * out_width;
    for (int o = 0; o < out_width; ++o) {
      const auto at = static_cast<std::size_t>(o);
      double sum = 0.0;
      for (int k = 0; k < columns.count[at]; ++k) {
        sum += row[columns.first[at] + k] * columns.weights[columns.start[at] + static_cast<std::size_t>(k)];
      }
      dst[o] = sum;
    }
  }
  for (int o = 0; o < out_height; ++o) {
    const auto at = static_cast<std::size_t>(o);
    double* dst = out.data() + static_cast<std::size_t>(o) * out_width;
    for (int k = 0; k < rows.count[at]; ++k) {
      const double w = rows.weights[rows.start[at] + static_cast<std::size_t>(k)];
      const double* src = temp.data() + static_cast<std::size_t>(rows.first[at] + k) * out_width;
      for (int x = 0; x < out_width; ++x) {
        dst[x] += src[x] * w;
      }
    }
  }
  return out;
}

std::optional<FontMatchTarget> font_match_prepare_target(const FontMatchInk& selection,
                                                         const FontMatchSettings& settings) {
  const auto box = font_match_ink_box(selection, settings.ink_threshold);
  if (!box.has_value() || box->width() < 2 || box->height() < 2) {
    return std::nullopt;
  }
  FontMatchTarget target;
  target.box = *box;
  target.grid_height = std::min(std::max(2, settings.compare_height), box->height());
  target.grid_width = static_cast<int>(
      std::lround(static_cast<double>(box->width()) * target.grid_height / static_cast<double>(box->height())));
  target.grid_width = std::clamp(target.grid_width, 2, 4096);
  target.margin = blur_margin(settings.blur_sigma);
  target.grid = comparison_grid(selection, *box, target.grid_width, target.grid_height, target.margin,
                                settings.blur_sigma);
  if (target.grid.empty()) {
    return std::nullopt;
  }
  target.ratio = static_cast<double>(box->width()) / static_cast<double>(box->height());
  return target;
}

std::optional<double> font_match_grid_cost(const FontMatchTarget& target, const std::vector<double>& inner,
                                           double ratio, const FontMatchSettings& settings) {
  if (inner.size() != static_cast<std::size_t>(target.grid_width) * target.grid_height || !(ratio > 0.0)) {
    return std::nullopt;
  }
  const auto grid = normalized_grid(inner, target.grid_width, target.grid_height, target.margin, settings.blur_sigma);
  if (grid.empty() || grid.size() != target.grid.size()) {
    return std::nullopt;
  }
  double correlation = 0.0;
  for (std::size_t i = 0; i < grid.size(); ++i) {
    correlation += grid[i] * target.grid[i];
  }
  const double stretch = std::log(ratio / target.ratio);
  return (1.0 - correlation) + settings.aspect_weight * stretch * stretch;
}

std::optional<FontMatchScore> font_match_score(const FontMatchTarget& target, const FontMatchInk& candidate,
                                               const FontMatchSettings& settings) {
  const auto box = font_match_ink_box(candidate, settings.ink_threshold);
  if (!box.has_value() || box->width() < 1 || box->height() < 1) {
    return std::nullopt;
  }
  const auto grid = comparison_grid(candidate, *box, target.grid_width, target.grid_height, target.margin,
                                    settings.blur_sigma);
  if (grid.empty() || grid.size() != target.grid.size()) {
    return std::nullopt;
  }
  double correlation = 0.0;
  for (std::size_t i = 0; i < grid.size(); ++i) {
    correlation += grid[i] * target.grid[i];
  }
  const double ratio = static_cast<double>(box->width()) / static_cast<double>(box->height());
  const double stretch = std::log(ratio / target.ratio);
  FontMatchScore score;
  score.cost = (1.0 - correlation) + settings.aspect_weight * stretch * stretch;
  score.box = *box;
  return score;
}

}  // namespace patchy
