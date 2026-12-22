#include "core/multiscale_inpaint.hpp"

#include "core/heal_membrane.hpp"
#include "core/masked_row_distance.hpp"
#include "core/worker_budget.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <future>
#include <limits>
#include <utility>
#include <vector>

namespace patchy {

// See the header for the method and for what must stay out of it.

namespace {

constexpr std::int32_t kPatch = 9;  // side of the compared patch
constexpr std::int32_t kHalf = kPatch / 2;
constexpr std::int32_t kChunks = (kPatch * 4 + kRowDistanceChunk - 1) / kRowDistanceChunk;
constexpr std::int32_t kRowBytes = kChunks * kRowDistanceChunk;
// Halve the picture until no hole cell is deeper than this.
constexpr std::int32_t kShallowHole = 16;
constexpr std::int32_t kMaxLevels = 9;
// Per full-size pixel of offset, so the same everywhere in the picture at every level.
constexpr std::int64_t kOffsetPenalty = 2;
// Pixels that were never in the hole count this many extra times: the fill has to fit the
// surroundings before it fits itself.
constexpr std::int64_t kKnownWeight = 6;
// Full size takes one round of anchors and sweeps; the smaller levels, which settle the
// layout and cost little, take three.
constexpr std::int32_t kCoarseRounds = 3;
constexpr std::int32_t kSweeps = 3;
// Patch comparisons the anchors of one round may cost; the lattice is as fine as fits.
// Past 131,072 hole cells the budget grows with the hole, or a huge one gets only a handful.
constexpr std::int64_t kAnchorBudget = std::int64_t{1} << 25U;
constexpr std::int64_t kAnchorBudgetPerCell = 256;
// The lattice is never coarser than the hole is deep (or this), so a long thin hole (a wire,
// a scratch) keeps an anchor every few pixels. When that costs more than the budget, each
// anchor scans a square around itself instead of the whole window, never smaller than this.
constexpr std::int32_t kFinestDepthStep = 8;
constexpr std::int32_t kMinimumReach = 96;
// The working window reaches at least half the hole's longer side past it, and up to
// three times that side while it stays under this many cells.
constexpr std::int64_t kWindowCells = 1'500'000;
constexpr std::int32_t kMinimumMargin = 96;
constexpr std::int32_t kMaximumBaseMargin = 768;
// The largest tone offset (0..255 per channel) the rim may carry inward.
constexpr std::int32_t kMaximumRimOffset = 48;

struct Level {
  std::int32_t width{0};
  std::int32_t height{0};
  std::vector<std::uint8_t> image;    // RGBA8, slack after the last row for padded reads
  std::vector<std::uint8_t> low;      // the next coarser result doubled; empty on the coarsest level
  std::vector<std::uint8_t> hole;
  std::vector<std::uint8_t> blocked;  // cells no source patch may touch (options.excluded)
  std::vector<std::uint8_t> valid;    // centres whose whole patch is known and allowed
  std::int64_t valid_count{0};
  std::vector<std::int32_t> source;   // per cell, the cell it copies; -1 for none
  std::vector<std::int32_t> cells;    // hole cells, nearest to the rim first
  std::vector<std::int32_t> depth;    // Chebyshev distance to the nearest known cell

  [[nodiscard]] std::size_t at(std::int32_t x, std::int32_t y) const noexcept {
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
  }
  [[nodiscard]] std::size_t cell_count() const noexcept {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  }
};

void find_valid_sources(Level& level) {
  level.valid.assign(level.cell_count(), 0U);
  level.valid_count = 0;
  const auto stride = static_cast<std::size_t>(level.width) + 1U;
  std::vector<std::int32_t> integral((static_cast<std::size_t>(level.height) + 1U) * stride, 0);
  for (std::int32_t y = 0; y < level.height; ++y) {
    std::int32_t row_sum = 0;
    const auto above = static_cast<std::size_t>(y) * stride;
    for (std::int32_t x = 0; x < level.width; ++x) {
      const auto cell = level.at(x, y);
      row_sum += (level.hole[cell] != 0U || level.blocked[cell] != 0U) ? 1 : 0;
      integral[above + stride + static_cast<std::size_t>(x) + 1U] =
          integral[above + static_cast<std::size_t>(x) + 1U] + row_sum;
    }
  }
  for (std::int32_t y = kHalf; y < level.height - kHalf; ++y) {
    const auto top = static_cast<std::size_t>(y - kHalf) * stride;
    const auto bottom = static_cast<std::size_t>(y + kHalf + 1) * stride;
    for (std::int32_t x = kHalf; x < level.width - kHalf; ++x) {
      const auto left = static_cast<std::size_t>(x - kHalf);
      const auto right = static_cast<std::size_t>(x + kHalf + 1);
      if (integral[bottom + right] - integral[top + right] - integral[bottom + left] + integral[top + left] == 0) {
        level.valid[level.at(x, y)] = 1U;
        ++level.valid_count;
      }
    }
  }
}

// Fills `depth` and `cells`, and resets the sources.
void measure_hole(Level& level) {
  level.depth.assign(level.cell_count(), -1);
  level.source.assign(level.cell_count(), -1);
  level.cells.clear();
  std::vector<std::int32_t> queue;
  queue.reserve(level.cell_count());
  for (std::size_t cell = 0; cell < level.cell_count(); ++cell) {
    if (level.hole[cell] == 0U) {
      level.depth[cell] = 0;
      queue.push_back(static_cast<std::int32_t>(cell));
    }
  }
  for (std::size_t head = 0; head < queue.size(); ++head) {
    const auto cell = queue[head];
    const auto cx = cell % level.width;
    const auto cy = cell / level.width;
    if (level.hole[static_cast<std::size_t>(cell)] != 0U) {
      level.cells.push_back(cell);
    }
    for (std::int32_t y = std::max(0, cy - 1); y <= std::min(level.height - 1, cy + 1); ++y) {
      for (std::int32_t x = std::max(0, cx - 1); x <= std::min(level.width - 1, cx + 1); ++x) {
        const auto neighbour = level.at(x, y);
        if (level.depth[neighbour] < 0) {
          level.depth[neighbour] = level.depth[static_cast<std::size_t>(cell)] + 1;
          queue.push_back(static_cast<std::int32_t>(neighbour));
        }
      }
    }
  }
}

// Half size: the mean of the known pixels (color weighted by alpha, so transparent pixels
// lend no color). A cell touching the hole or an excluded pixel is itself hole or excluded.
Level halved(const Level& fine) {
  Level coarse;
  coarse.width = (fine.width + 1) / 2;
  coarse.height = (fine.height + 1) / 2;
  const auto count = coarse.cell_count();
  coarse.image.assign(count * 4U + static_cast<std::size_t>(kRowBytes), 0U);
  coarse.hole.assign(count, 0U);
  coarse.blocked.assign(count, 0U);
  for (std::int32_t y = 0; y < coarse.height; ++y) {
    for (std::int32_t x = 0; x < coarse.width; ++x) {
      const auto out = coarse.at(x, y);
      std::array<std::int32_t, 3> color{};
      std::int32_t alpha = 0;
      std::int32_t known = 0;
      for (std::int32_t j = 0; j < 2; ++j) {
        for (std::int32_t i = 0; i < 2; ++i) {
          const auto in = fine.at(std::min(fine.width - 1, x * 2 + i), std::min(fine.height - 1, y * 2 + j));
          if (fine.blocked[in] != 0U) {
            coarse.blocked[out] = 1U;
          }
          if (fine.hole[in] != 0U) {
            coarse.hole[out] = 1U;
            continue;
          }
          const auto* pixel = fine.image.data() + in * 4U;
          for (std::size_t c = 0; c < 3U; ++c) {
            color[c] += static_cast<std::int32_t>(pixel[c]) * pixel[3];
          }
          alpha += pixel[3];
          ++known;
        }
      }
      auto* pixel = coarse.image.data() + out * 4U;
      if (alpha > 0) {
        for (std::size_t c = 0; c < 3U; ++c) {
          pixel[c] = static_cast<std::uint8_t>((color[c] + alpha / 2) / alpha);
        }
        pixel[3] = static_cast<std::uint8_t>((alpha + known / 2) / known);
      }
    }
  }
  return coarse;
}

// The coarse picture at twice its size (bilinear, weights 9 3 3 1): colors only.
void double_into(const Level& coarse, Level& fine) {
  fine.low.assign(fine.cell_count() * 4U + static_cast<std::size_t>(kRowBytes), 0U);
  for (std::int32_t y = 0; y < fine.height; ++y) {
    const auto y0 = y / 2;
    const auto y1 = std::clamp(y0 + ((y & 1) != 0 ? 1 : -1), 0, coarse.height - 1);
    for (std::int32_t x = 0; x < fine.width; ++x) {
      const auto x0 = x / 2;
      const auto x1 = std::clamp(x0 + ((x & 1) != 0 ? 1 : -1), 0, coarse.width - 1);
      const auto* a = coarse.image.data() + coarse.at(x0, y0) * 4U;
      const auto* b = coarse.image.data() + coarse.at(x1, y0) * 4U;
      const auto* c = coarse.image.data() + coarse.at(x0, y1) * 4U;
      const auto* d = coarse.image.data() + coarse.at(x1, y1) * 4U;
      auto* out = fine.low.data() + fine.at(x, y) * 4U;
      for (std::size_t k = 0; k < 4U; ++k) {
        out[k] = static_cast<std::uint8_t>((9 * a[k] + 3 * b[k] + 3 * c[k] + d[k] + 8) >> 4);
      }
    }
  }
}

// One patch around a target cell, clipped to the level: what a source is compared with.
struct Target {
  using Rows = std::array<std::uint8_t, static_cast<std::size_t>(kPatch) * kRowBytes>;
  std::int32_t x{0};
  std::int32_t y{0};
  std::int32_t left{0};  // first patch column and row relative to the cell
  std::int32_t top{0};
  std::int32_t rows{0};
  bool any_known{false};
  bool any_low{false};
  Rows now, now_mask;      // pixels in place so far
  Rows known, known_mask;  // of those, the ones that were never in the hole
  Rows low, low_mask;      // the coarser result
};

// `placed` marks the cells whose full-size color counts already.
void load_target(const Level& level, const std::vector<std::uint8_t>& placed, std::int32_t x, std::int32_t y,
                 Target& target) {
  target.x = x;
  target.y = y;
  target.left = std::max(0, x - kHalf) - x;
  target.top = std::max(0, y - kHalf) - y;
  target.rows = std::min(level.height - 1, y + kHalf) - (y + target.top) + 1;
  const auto columns = std::min(level.width - 1, x + kHalf) - (x + target.left) + 1;
  target.any_known = false;
  target.any_low = !level.low.empty();
  target.now.fill(0U);
  target.now_mask.fill(0U);
  target.known.fill(0U);
  target.known_mask.fill(0U);
  if (target.any_low) {
    target.low.fill(0U);
    target.low_mask.fill(0U);
  }
  for (std::int32_t row = 0; row < target.rows; ++row) {
    const auto first = level.at(x + target.left, y + target.top + row);
    const auto offset = static_cast<std::size_t>(row) * kRowBytes;
    for (std::int32_t column = 0; column < columns; ++column) {
      const auto cell = first + static_cast<std::size_t>(column);
      const auto byte = offset + static_cast<std::size_t>(column) * 4U;
      const auto* pixel = level.image.data() + cell * 4U;
      if (placed[cell] != 0U) {
        std::memcpy(target.now.data() + byte, pixel, 4U);
        std::memset(target.now_mask.data() + byte, 0xFF, 4U);
      }
      if (level.hole[cell] == 0U) {
        std::memcpy(target.known.data() + byte, pixel, 4U);
        std::memset(target.known_mask.data() + byte, 0xFF, 4U);
        target.any_known = true;
      }
    }
    if (target.any_low) {
      std::memcpy(target.low.data() + offset, level.low.data() + first * 4U, static_cast<std::size_t>(columns) * 4U);
      std::memset(target.low_mask.data() + offset, 0xFF, static_cast<std::size_t>(columns) * 4U);
    }
  }
}

// Stops early once the sum passes `stop`; the returned value is then only "more than stop".
std::int64_t patch_distance(const Level& level, const Target& target, std::int32_t sx, std::int32_t sy,
                            std::int64_t penalty, std::int64_t stop) {
  auto distance = static_cast<std::int64_t>(std::abs(sx - target.x) + std::abs(sy - target.y)) * penalty;
  for (std::int32_t row = 0; row < target.rows; ++row) {
    const auto source = level.at(sx + target.left, sy + target.top + row) * 4U;
    const auto offset = static_cast<std::size_t>(row) * kRowBytes;
    distance += masked_row_distance(level.image.data() + source, target.now.data() + offset,
                                    target.now_mask.data() + offset, kChunks);
    if (target.any_low) {
      distance += masked_row_distance(level.low.data() + source, target.low.data() + offset,
                                      target.low_mask.data() + offset, kChunks);
    }
    if (target.any_known) {
      distance += kKnownWeight * static_cast<std::int64_t>(masked_row_distance(
                                     level.image.data() + source, target.known.data() + offset,
                                     target.known_mask.data() + offset, kChunks));
    }
    if (distance > stop) {
      return distance;
    }
  }
  return distance;
}

// Every valid place within `reach` of the target, in row-major order; the first smallest wins.
std::int32_t best_source(const Level& level, const Target& target, std::int64_t penalty, std::int32_t reach) {
  auto best = std::numeric_limits<std::int64_t>::max();
  std::int32_t found = -1;
  const auto x0 = std::max(kHalf, target.x - reach);
  const auto x1 = std::min(level.width - kHalf, target.x + reach + 1);
  const auto y1 = std::min(level.height - kHalf, target.y + reach + 1);
  for (std::int32_t sy = std::max(kHalf, target.y - reach); sy < y1; ++sy) {
    for (std::int32_t sx = x0; sx < x1; ++sx) {
      const auto cell = level.at(sx, sy);
      if (level.valid[cell] == 0U) {
        continue;
      }
      const auto distance = patch_distance(level, target, sx, sy, penalty, best - 1);
      if (distance < best) {
        best = distance;
        found = static_cast<std::int32_t>(cell);
      }
    }
  }
  return found;
}

class Filler {
public:
  Filler(const MultiscaleInpaintOptions& options, const std::function<void(std::int64_t, std::int64_t)>& progress)
      : options_(options), progress_(progress) {
    const auto workers = max_blocking_fanout_workers(multiscale_inpaint_workers(hardware_worker_threads()));
    workers_ = options.single_threaded ? 1 : std::max(1, workers);
  }

  [[nodiscard]] bool cancelled() const {
    return options_.cancel != nullptr && options_.cancel->load(std::memory_order_relaxed);
  }

  // Which hole cells of a level are searched in full.
  struct Lattice {
    std::int32_t step{1};
    std::int32_t reach{0};  // how far from its cell a search looks
    std::int32_t columns{0};
    std::int32_t rows{0};
    std::vector<std::int32_t> anchor;  // per step x step block, its hole cell; -1 for none
    std::vector<std::int32_t> anchors;
    std::int64_t places{0};  // compared per search, at most
  };

  // The finest lattice whose searches fit the budget.
  [[nodiscard]] Lattice plan_lattice(const Level& level) const {
    Lattice lattice;
    const auto hole_cells = static_cast<std::int64_t>(level.cells.size());
    const auto budget = std::max(kAnchorBudget, kAnchorBudgetPerCell * hole_cells);
    const auto deepest = level.cells.empty() ? 1 : level.depth[static_cast<std::size_t>(level.cells.back())];
    const auto coarsest = std::max(kFinestDepthStep, deepest);
    while (lattice.step < coarsest &&
           hole_cells / (static_cast<std::int64_t>(lattice.step) * lattice.step) * level.valid_count > budget) {
      ++lattice.step;
    }
    for (;;) {
      choose_anchors(level, lattice);
      if (lattice.step >= coarsest ||
          static_cast<std::int64_t>(lattice.anchors.size()) * level.valid_count <= budget) {
        break;
      }
      // Each try walks the whole hole, so a coarse lattice grows by eighths.
      lattice.step = std::min(coarsest, lattice.step + std::max(1, lattice.step / 8));
    }
    lattice.reach = std::max(level.width, level.height);
    lattice.places = level.valid_count;
    const auto affordable = budget / std::max<std::int64_t>(1, static_cast<std::int64_t>(lattice.anchors.size()));
    if (affordable < level.valid_count) {
      std::int64_t reach = kMinimumReach;
      while ((2 * reach + 17) * (2 * reach + 17) <= affordable) {
        reach += 8;
      }
      lattice.reach = static_cast<std::int32_t>(std::min<std::int64_t>(reach, lattice.reach));
      lattice.places = std::min(level.valid_count, (2 * reach + 1) * (2 * reach + 1));
    }
    return lattice;
  }

  static std::int32_t rounds(std::size_t level_index) { return level_index == 0U ? 1 : kCoarseRounds; }

  void plan(const std::vector<Level>& levels) {
    for (std::size_t k = 0; k < levels.size(); ++k) {
      lattices_.push_back(plan_lattice(levels[k]));
      const auto& lattice = lattices_.back();
      const auto searches = (lattice.step <= 2 ? rounds(k) : 1) * static_cast<std::int64_t>(lattice.anchors.size());
      total_ += searches * (lattice.places / kPlacesPerUnit);
      total_ += static_cast<std::int64_t>(levels[k].cells.size()) * (kSweeps + rounds(k) - 1) / kCellsPerUnit;
    }
    total_ = std::max<std::int64_t>(1, total_);
  }

  // False when cancelled.
  bool fill_level(Level& level, std::size_t level_index, bool prefilled) {
    std::vector<std::uint8_t> placed(level.cell_count());
    for (std::size_t cell = 0; cell < placed.size(); ++cell) {
      placed[cell] = (prefilled || level.hole[cell] == 0U) ? 1U : 0U;
    }
    const auto& lattice = lattices_[level_index];
    const auto penalty = kOffsetPenalty << level_index;
    for (std::int32_t round = 0; round < rounds(level_index); ++round) {
      if ((round == 0 || lattice.step <= 2) && !place_anchors(level, placed, lattice, penalty)) {
        return false;
      }
      const auto sweeps = round == 0 ? kSweeps : 1;
      for (std::int32_t pass = 0; pass < sweeps; ++pass) {
        const bool ask_anchors = round == 0 && pass == 0 && lattice.step > 1;
        if (!sweep(level, placed, ((pass + round) & 1) != 0, lattice, ask_anchors, penalty)) {
          return false;
        }
      }
    }
    return true;
  }

  [[nodiscard]] std::int64_t searches() const noexcept { return searches_; }

private:
  static constexpr std::int64_t kPlacesPerUnit = 4096;
  static constexpr std::int64_t kCellsPerUnit = 32;

  void report(std::int64_t units) {
    done_ += units;
    if (progress_) {
      progress_(std::min(done_, total_), total_);
    }
  }

  // One anchor per step x step block that touches the hole: the hole cell nearest the
  // block's lattice point (the lowest cell on a tie). A variation shifts the lattice points.
  void choose_anchors(const Level& level, Lattice& lattice) const {
    const auto step = lattice.step;
    const auto origin =
        static_cast<std::int32_t>((step / 2 + static_cast<std::int64_t>(std::max(0, options_.attempt))) % step);
    lattice.columns = (level.width + step - 1) / step;
    lattice.rows = (level.height + step - 1) / step;
    lattice.anchor.assign(static_cast<std::size_t>(lattice.columns) * static_cast<std::size_t>(lattice.rows), -1);
    const auto distance = [&](std::int32_t cell) {
      return std::abs(cell % level.width % step - origin) + std::abs(cell / level.width % step - origin);
    };
    for (const auto cell : level.cells) {
      auto& anchor = lattice.anchor[static_cast<std::size_t>(cell / level.width / step) *
                                        static_cast<std::size_t>(lattice.columns) +
                                    static_cast<std::size_t>(cell % level.width / step)];
      if (anchor < 0) {
        anchor = cell;
        continue;
      }
      const auto mine = distance(cell);
      const auto theirs = distance(anchor);
      if (mine < theirs || (mine == theirs && cell < anchor)) {
        anchor = cell;
      }
    }
    lattice.anchors.clear();
    for (const auto anchor : lattice.anchor) {
      if (anchor >= 0) {
        lattice.anchors.push_back(anchor);
      }
    }
  }

  bool place_anchors(Level& level, const std::vector<std::uint8_t>& placed, const Lattice& lattice,
                     std::int64_t penalty) {
    const auto& anchors = lattice.anchors;
    searches_ += static_cast<std::int64_t>(anchors.size());
    // Each anchor writes only its own source and reads only what no anchor changes, so
    // the split between threads cannot show in the result.
    std::atomic<std::size_t> next{0};
    std::atomic<bool> stopped{false};
    const auto units = lattice.places / kPlacesPerUnit;
    auto* sources = level.source.data();
    const auto work = [&](bool reports) {
      Target target;
      std::size_t reported = 0;
      for (auto index = next.fetch_add(1); index < anchors.size(); index = next.fetch_add(1)) {
        if (stopped.load(std::memory_order_relaxed) || cancelled()) {
          stopped.store(true, std::memory_order_relaxed);
          return;
        }
        const auto cell = anchors[index];
        load_target(level, placed, cell % level.width, cell / level.width, target);
        sources[cell] = best_source(level, target, penalty, lattice.reach);
        if (reports) {
          report(static_cast<std::int64_t>(index + 1U - reported) * units);
          reported = index + 1U;
        }
      }
      if (reports) {
        report(static_cast<std::int64_t>(anchors.size() - reported) * units);
      }
    };
    const auto helpers = std::min<std::size_t>(static_cast<std::size_t>(workers_ - 1),
                                               anchors.empty() ? 0U : anchors.size() - 1U);
    std::vector<std::future<void>> running;
    running.reserve(helpers);
    for (std::size_t k = 0; k < helpers; ++k) {
      running.push_back(std::async(std::launch::async, work, false));
    }
    work(true);
    for (auto& helper : running) {
      helper.get();
    }
    return !stopped.load();
  }

  // One pass over the hole. The first pass of a level also asks the nearest anchors, so
  // every cell has a source from the start.
  bool sweep(Level& level, std::vector<std::uint8_t>& placed, bool inward_last, const Lattice& lattice,
             bool ask_anchors, std::int64_t penalty) {
    Target target;
    std::array<std::int32_t, 18> candidates{};
    const auto count = level.cells.size();
    for (std::size_t k = 0; k < count; ++k) {
      if ((k & 511U) == 511U) {
        if (cancelled()) {
          return false;
        }
        report(512 / kCellsPerUnit);
      }
      const auto cell = level.cells[inward_last ? count - 1U - k : k];
      const auto x = cell % level.width;
      const auto y = cell / level.width;
      std::size_t found = 0;
      if (level.source[static_cast<std::size_t>(cell)] >= 0) {
        candidates[found++] = level.source[static_cast<std::size_t>(cell)];
      }
      // The place that continues the source of (nx, ny) at this cell.
      const auto continue_from = [&](std::int32_t nx, std::int32_t ny) {
        if (nx < 0 || ny < 0 || nx >= level.width || ny >= level.height) {
          return;
        }
        const auto source = level.source[level.at(nx, ny)];
        if (source < 0) {
          return;
        }
        const auto sx = source % level.width + x - nx;
        const auto sy = source / level.width + y - ny;
        if (sx < 0 || sy < 0 || sx >= level.width || sy >= level.height || level.valid[level.at(sx, sy)] == 0U) {
          return;
        }
        const auto candidate = static_cast<std::int32_t>(level.at(sx, sy));
        const auto end = candidates.begin() + static_cast<std::ptrdiff_t>(found);
        if (std::find(candidates.begin(), end, candidate) == end) {
          candidates[found++] = candidate;
        }
      };
      for (std::int32_t dy = -1; dy <= 1; ++dy) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
          if (dx != 0 || dy != 0) {
            continue_from(x + dx, y + dy);
          }
        }
      }
      if (ask_anchors) {
        const auto column = x / lattice.step;
        const auto row = y / lattice.step;
        for (auto j = std::max(0, row - 1); j <= std::min(lattice.rows - 1, row + 1); ++j) {
          for (auto i = std::max(0, column - 1); i <= std::min(lattice.columns - 1, column + 1); ++i) {
            const auto anchor = lattice.anchor[static_cast<std::size_t>(j) * static_cast<std::size_t>(lattice.columns) +
                                               static_cast<std::size_t>(i)];
            if (anchor >= 0) {
              continue_from(anchor % level.width, anchor / level.width);
            }
          }
        }
      }
      if (found == 0U) {
        // Every neighbour's source runs off the picture or into the hole here: search anew.
        if (cancelled()) {
          return false;
        }
        load_target(level, placed, x, y, target);
        auto fresh = best_source(level, target, penalty, lattice.reach);
        if (fresh < 0) {
          fresh = best_source(level, target, penalty, std::max(level.width, level.height));
        }
        candidates[found++] = fresh;
        ++searches_;
      }
      auto best_cell = candidates[0];
      if (found > 1U) {
        load_target(level, placed, x, y, target);
        auto best = std::numeric_limits<std::int64_t>::max();
        for (std::size_t c = 0; c < found; ++c) {
          const auto distance = patch_distance(level, target, candidates[c] % level.width,
                                               candidates[c] / level.width, penalty, best - 1);
          if (distance < best) {
            best = distance;
            best_cell = candidates[c];
          }
        }
      }
      level.source[static_cast<std::size_t>(cell)] = best_cell;
      std::memcpy(level.image.data() + static_cast<std::size_t>(cell) * 4U,
                  level.image.data() + static_cast<std::size_t>(best_cell) * 4U, 4U);
      placed[static_cast<std::size_t>(cell)] = 1U;
    }
    return true;
  }

  const MultiscaleInpaintOptions& options_;
  const std::function<void(std::int64_t, std::int64_t)>& progress_;
  std::vector<Lattice> lattices_;  // per level
  std::int32_t workers_{1};
  std::int64_t searches_{0};
  std::int64_t done_{0};
  std::int64_t total_{0};
};

// At the hole's rim, how far the known pixels sit from the ones that continue the chosen
// source there, carried inward by the healing membrane. The median over the patch's known
// pixels measures a change of light and passes over a different object; a larger step than
// kMaximumRimOffset is an edge in the picture, not a tone, and lends nothing. Excluded
// cells lend none either: Content-Aware Move is about to cover them. The copied detail is
// not touched, only its tone.
void match_rim_tone(Level& level) {
  if (level.cells.empty()) {
    return;
  }
  auto x0 = level.width;
  auto y0 = level.height;
  std::int32_t x1 = 0;
  std::int32_t y1 = 0;
  for (const auto cell : level.cells) {
    x0 = std::min(x0, cell % level.width);
    x1 = std::max(x1, cell % level.width);
    y0 = std::min(y0, cell / level.width);
    y1 = std::max(y1, cell / level.width);
  }
  --x0;
  --y0;
  const auto width = x1 - x0 + 2;
  const auto height = y1 - y0 + 2;
  const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  const auto grid_cell = [&](std::int32_t x, std::int32_t y) {
    return static_cast<std::size_t>(y - y0) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x - x0);
  };
  const auto known = [&](std::int32_t x, std::int32_t y) {
    return x >= 0 && y >= 0 && x < level.width && y < level.height && level.hole[level.at(x, y)] == 0U;
  };
  std::vector<std::uint8_t> interior(count, 0U);
  std::vector<std::int16_t> offsets(count * 3U, 0);
  std::vector<std::int32_t> sums(count * 3U, 0);
  std::vector<std::int32_t> votes(count, 0);
  for (const auto cell : level.cells) {
    const auto x = cell % level.width;
    const auto y = cell / level.width;
    interior[grid_cell(x, y)] = 1U;
    const auto source = level.source[static_cast<std::size_t>(cell)];
    if (level.depth[static_cast<std::size_t>(cell)] != 1 || source < 0) {
      continue;
    }
    std::array<std::array<std::int16_t, static_cast<std::size_t>(kPatch) * kPatch>, 3> differences;
    std::size_t compared = 0;
    for (std::int32_t dy = -kHalf; dy <= kHalf; ++dy) {
      for (std::int32_t dx = -kHalf; dx <= kHalf; ++dx) {
        if (!known(x + dx, y + dy) || level.blocked[level.at(x + dx, y + dy)] != 0U) {
          continue;
        }
        const auto* here = level.image.data() + level.at(x + dx, y + dy) * 4U;
        const auto* there = level.image.data() + level.at(source % level.width + dx, source / level.width + dy) * 4U;
        if (here[3] == 0U || here[3] != there[3]) {
          continue;  // no tone to compare across an alpha edge
        }
        for (std::size_t c = 0; c < 3U; ++c) {
          differences[c][compared] = static_cast<std::int16_t>(here[c] - there[c]);
        }
        ++compared;
      }
    }
    if (compared == 0U) {
      continue;
    }
    std::array<std::int32_t, 3> tone{};
    bool edge = false;
    for (std::size_t c = 0; c < 3U; ++c) {
      const auto first = differences[c].begin();
      const auto middle = first + static_cast<std::ptrdiff_t>(compared / 2U);
      std::nth_element(first, middle, first + static_cast<std::ptrdiff_t>(compared));
      tone[c] = *middle;
      edge = edge || std::abs(tone[c]) > kMaximumRimOffset;
    }
    if (edge) {
      continue;
    }
    for (std::int32_t dy = -1; dy <= 1; ++dy) {
      for (std::int32_t dx = -1; dx <= 1; ++dx) {
        if (!known(x + dx, y + dy)) {
          continue;
        }
        const auto rim = grid_cell(x + dx, y + dy);
        for (std::size_t c = 0; c < 3U; ++c) {
          sums[rim * 3U + c] += tone[c];
        }
        ++votes[rim];
      }
    }
  }
  for (std::size_t cell = 0; cell < count; ++cell) {
    if (votes[cell] > 0) {
      for (std::size_t c = 0; c < 3U; ++c) {
        offsets[cell * 3U + c] = static_cast<std::int16_t>(sums[cell * 3U + c] / votes[cell]);
      }
    }
  }
  solve_heal_membrane(interior.data(), width, height, offsets.data());
  for (const auto cell : level.cells) {
    const auto grid = grid_cell(cell % level.width, cell / level.width);
    auto* pixel = level.image.data() + static_cast<std::size_t>(cell) * 4U;
    for (std::size_t c = 0; c < 3U; ++c) {
      pixel[c] = static_cast<std::uint8_t>(std::clamp(pixel[c] + offsets[grid * 3U + c], 0, 255));
    }
  }
}

}  // namespace

ExemplarInpaintResult multiscale_inpaint(std::uint8_t* image, std::int32_t width, std::int32_t height,
                                         const std::uint8_t* hole, Rect bounds,
                                         const MultiscaleInpaintOptions& options,
                                         const std::function<void(std::int64_t, std::int64_t)>& progress) {
  ExemplarInpaintResult result;
  if (image == nullptr || hole == nullptr || width <= 0 || height <= 0 || bounds.width <= 0 || bounds.height <= 0) {
    return result;
  }
  // The working window: a private copy of the picture around the hole.
  const auto side = std::max(bounds.width, bounds.height);
  auto margin = std::clamp(side / 2, kMinimumMargin, kMaximumBaseMargin);
  const auto widest = std::max(kMinimumMargin, 3 * side);
  while (margin < widest && static_cast<std::int64_t>(bounds.width + 2 * margin + 32) *
                                    static_cast<std::int64_t>(bounds.height + 2 * margin + 32) <=
                                kWindowCells) {
    margin += 16;
  }
  const auto wx0 = std::max(0, bounds.x - margin);
  const auto wy0 = std::max(0, bounds.y - margin);
  const auto wx1 = std::min(width, bounds.x + bounds.width + margin);
  const auto wy1 = std::min(height, bounds.y + bounds.height + margin);
  if (wx0 >= wx1 || wy0 >= wy1) {
    return result;
  }
  std::vector<Level> levels;
  levels.reserve(static_cast<std::size_t>(kMaxLevels));
  levels.emplace_back();
  auto& full = levels.front();
  full.width = wx1 - wx0;
  full.height = wy1 - wy0;
  full.image.assign(full.cell_count() * 4U + static_cast<std::size_t>(kRowBytes), 0U);
  full.hole.assign(full.cell_count(), 0U);
  full.blocked.assign(full.cell_count(), 0U);
  const auto image_byte = [&](std::int32_t x, std::int32_t y) {
    return (static_cast<std::size_t>(wy0 + y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(wx0 + x)) *
           4U;
  };
  for (std::int32_t y = 0; y < full.height; ++y) {
    std::memcpy(full.image.data() + full.at(0, y) * 4U, image + image_byte(0, y),
                static_cast<std::size_t>(full.width) * 4U);
  }
  const auto mark = [&](std::vector<std::uint8_t>& plane, const std::uint8_t* mask, const Rect& area) {
    for (std::int32_t y = 0; y < area.height; ++y) {
      const auto ly = area.y + y - wy0;
      if (ly < 0 || ly >= full.height) {
        continue;
      }
      const auto* row = mask + static_cast<std::size_t>(y) * static_cast<std::size_t>(area.width);
      for (std::int32_t x = 0; x < area.width; ++x) {
        const auto lx = area.x + x - wx0;
        if (row[x] != 0U && lx >= 0 && lx < full.width) {
          plane[full.at(lx, ly)] = 1U;
        }
      }
    }
  };
  mark(full.hole, hole, bounds);
  if (options.excluded != nullptr && options.excluded_bounds.width > 0 && options.excluded_bounds.height > 0) {
    mark(full.blocked, options.excluded, options.excluded_bounds);
  }
  measure_hole(full);
  find_valid_sources(full);
  if (full.cells.empty()) {
    result.filled = true;
    return result;
  }
  if (full.valid_count == 0) {
    return result;
  }
  // Halve while the hole is deep and the half still holds a fair number of sources.
  while (static_cast<std::int32_t>(levels.size()) < kMaxLevels) {
    const auto& last = levels.back();
    if (last.cells.empty() || last.depth[static_cast<std::size_t>(last.cells.back())] <= kShallowHole ||
        std::min(last.width, last.height) < kPatch * 4) {
      break;
    }
    auto next = halved(last);
    find_valid_sources(next);
    if (next.valid_count < 4 * kPatch * kPatch) {
      break;
    }
    measure_hole(next);
    levels.push_back(std::move(next));
  }
  Filler filler(options, progress);
  if (filler.cancelled()) {
    result.cancelled = true;
    return result;
  }
  // The smallest level starts from the single-scale fill. When a cell there finds no
  // source at all, the next finer level takes its place.
  for (;;) {
    auto& smallest = levels.back();
    ExemplarInpaintOptions start;
    start.patch_size = kPatch;
    start.search_radius = levels.size() > 1U ? std::max(smallest.width, smallest.height)
                                             : std::clamp(side / 2 + 32, 48, kMinimumMargin);
    start.attempt = std::max(0, options.attempt);
    start.avoid_strays = true;  // a stray object copied this early would be worked out as if it belonged
    // Small scans finish before threads for them would start.
    start.single_threaded = options.single_threaded || smallest.valid_count < 65536;
    start.cancel = options.cancel;
    start.excluded = options.excluded != nullptr ? smallest.blocked.data() : nullptr;
    start.excluded_bounds = Rect{0, 0, smallest.width, smallest.height};
    const auto started =
        exemplar_inpaint(smallest.image.data(), smallest.width, smallest.height, smallest.hole.data(),
                         Rect{0, 0, smallest.width, smallest.height}, start);
    if (started.cancelled) {
      result.cancelled = true;
      return result;
    }
    if (started.filled) {
      result.patches = started.patches;
      break;
    }
    if (levels.size() == 1U) {
      return result;
    }
    levels.pop_back();
  }
  filler.plan(levels);
  for (auto k = levels.size(); k-- > 0U;) {
    const bool smallest = k + 1U == levels.size();
    if (!smallest) {
      double_into(levels[k + 1U], levels[k]);
      levels.pop_back();  // its colors are in `low` now; nothing else passes down
    }
    if (!filler.fill_level(levels[k], k, smallest)) {
      result.cancelled = true;
      return result;
    }
  }
  match_rim_tone(full);
  for (const auto cell : full.cells) {
    std::memcpy(image + image_byte(cell % full.width, cell / full.width),
                full.image.data() + static_cast<std::size_t>(cell) * 4U, 4U);
  }
  if (progress) {
    progress(1, 1);
  }
  result.patches += filler.searches();
  result.filled = true;
  return result;
}

}  // namespace patchy
