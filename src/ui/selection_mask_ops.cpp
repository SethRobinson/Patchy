#include "ui/selection_mask_ops.hpp"

#include "core/worker_budget.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/edit_conversions.hpp"

#include <QtGlobal>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <future>
#include <vector>

namespace patchy::ui {

namespace {

constexpr std::uint64_t kLowBits = 0x0101010101010101ULL;
constexpr std::uint64_t kHighBits = 0x8080808080808080ULL;

[[nodiscard]] std::uint64_t load_word(const std::uint8_t* bytes) noexcept {
  std::uint64_t word = 0;
  std::memcpy(&word, bytes, sizeof(word));
  return word;
}

// Whether no byte of `word`, or every byte of it, is at least `minimum`. Only the two
// thresholds the selection uses have a whole-word test (1: any coverage; 128: the half that
// draws the outline); any other threshold answers "neither", which sends the caller to its
// byte loop. The tests are symmetric in the bytes, so the byte order does not matter.
struct WordSpan {
  bool none{false};
  bool all{false};
};
[[nodiscard]] WordSpan classify_word(std::uint64_t word, std::uint8_t minimum) noexcept {
  if (minimum == 1U) {
    // A zero byte exists exactly when this is non-zero (the carry-free "has zero byte" test).
    const bool has_zero = ((word - kLowBits) & ~word & kHighBits) != 0ULL;
    return {word == 0ULL, !has_zero};
  }
  if (minimum == 128U) {
    const auto high = word & kHighBits;
    return {high == 0ULL, high == kHighBits};
  }
  return {};
}

[[nodiscard]] bool usable_gray8(const QImage& mask) noexcept {
  return !mask.isNull() && mask.format() == QImage::Format_Grayscale8;
}

// The part of `bounds` the image really has pixels for (alpha_at reads nothing past either).
[[nodiscard]] QRect image_rect_at(const QImage& mask, QRect bounds) {
  if (!usable_gray8(mask)) {
    return {};
  }
  return bounds.intersected(QRect(bounds.topLeft(), mask.size()));
}

[[nodiscard]] std::uint8_t combine_value(std::uint8_t base, std::uint8_t candidate, SelectionMode operation) noexcept {
  switch (operation) {
    case SelectionMode::Replace:
      return candidate;
    case SelectionMode::Add:
      return std::max(base, candidate);
    case SelectionMode::Intersect:
      return std::min(base, candidate);
    case SelectionMode::Subtract:
      return static_cast<std::uint8_t>((static_cast<int>(base) * (255 - candidate)) / 255);
  }
  return candidate;
}

[[nodiscard]] QRegion region_from_runs(std::vector<QRect>& runs) {
  QRegion region;
  if (!runs.empty()) {
    region.setRects(runs.data(), static_cast<int>(runs.size()));
  }
  return region;
}

}  // namespace

QRegion region_from_alpha_mask_reference(const QImage& mask, QRect bounds, std::uint8_t minimum_alpha) {
  if (mask.isNull() || bounds.isEmpty() || mask.format() != QImage::Format_Grayscale8 ||
      mask.size() != bounds.size()) {
    return {};
  }

  std::vector<QRect> runs;
  runs.reserve(static_cast<std::size_t>(std::max(1, bounds.height())));
  for (int y = 0; y < mask.height(); ++y) {
    const auto* row = mask.constScanLine(y);
    int run_start = -1;
    for (int x = 0; x <= mask.width(); ++x) {
      const bool selected = x < mask.width() && row[x] >= minimum_alpha;
      if (selected && run_start < 0) {
        run_start = x;
      } else if (!selected && run_start >= 0) {
        runs.emplace_back(bounds.x() + run_start, bounds.y() + y, x - run_start, 1);
        run_start = -1;
      }
    }
  }
  return region_from_runs(runs);
}

QRegion region_from_alpha_mask(const QImage& mask, QRect bounds, std::uint8_t minimum_alpha) {
  if (mask.isNull() || bounds.isEmpty() || mask.format() != QImage::Format_Grayscale8 ||
      mask.size() != bounds.size()) {
    return {};
  }

  const int width = mask.width();
  std::vector<QRect> runs;
  runs.reserve(static_cast<std::size_t>(std::max(1, bounds.height())));
  for (int y = 0; y < mask.height(); ++y) {
    const auto* row = mask.constScanLine(y);
    int run_start = -1;
    int x = 0;
    while (x < width) {
      // Eight pixels at once while they cannot change the state: all below the threshold
      // outside a run, all at or above it inside one.
      if (x + 8 <= width) {
        const auto span = classify_word(load_word(row + x), minimum_alpha);
        if (run_start < 0 ? span.none : span.all) {
          x += 8;
          continue;
        }
      }
      const int end = std::min(width, x + 8);
      for (; x < end; ++x) {
        const bool selected = row[x] >= minimum_alpha;
        if (selected && run_start < 0) {
          run_start = x;
        } else if (!selected && run_start >= 0) {
          runs.emplace_back(bounds.x() + run_start, bounds.y() + y, x - run_start, 1);
          run_start = -1;
        }
      }
    }
    if (run_start >= 0) {
      runs.emplace_back(bounds.x() + run_start, bounds.y() + y, width - run_start, 1);
    }
  }
  return region_from_runs(runs);
}

bool mask_has_partial_alpha_reference(const QImage& mask) {
  if (mask.isNull() || mask.format() != QImage::Format_Grayscale8) {
    return false;
  }
  for (int y = 0; y < mask.height(); ++y) {
    const auto* row = mask.constScanLine(y);
    for (int x = 0; x < mask.width(); ++x) {
      if (row[x] != 0U && row[x] != 255U) {
        return true;
      }
    }
  }
  return false;
}

bool mask_has_partial_alpha(const QImage& mask) {
  if (mask.isNull() || mask.format() != QImage::Format_Grayscale8) {
    return false;
  }
  const int width = mask.width();
  for (int y = 0; y < mask.height(); ++y) {
    const auto* row = mask.constScanLine(y);
    int x = 0;
    for (; x + 8 <= width; x += 8) {
      // Each byte flipped when its high bit is set: 0 and 255 both become 0, anything else
      // stays non-zero (0xFF times a 0-or-1 byte never carries into the next byte).
      const auto word = load_word(row + x);
      const auto flip = ((word >> 7U) & kLowBits) * 0xFFULL;
      if ((word ^ flip) != 0ULL) {
        return true;
      }
    }
    for (; x < width; ++x) {
      if (row[x] != 0U && row[x] != 255U) {
        return true;
      }
    }
  }
  return false;
}

std::uint8_t selection_mask_alpha_at(const QImage& mask, QRect bounds, QPoint document_point) {
  if (mask.isNull() || mask.format() != QImage::Format_Grayscale8 || !bounds.contains(document_point)) {
    return 0;
  }
  const auto local = document_point - bounds.topLeft();
  if (local.x() < 0 || local.y() < 0 || local.x() >= mask.width() || local.y() >= mask.height()) {
    return 0;
  }
  return mask.constScanLine(local.y())[local.x()];
}

QImage combine_selection_alpha_reference(const SelectionMaskBase& base, const QImage& candidate_alpha,
                                         QRect candidate_bounds, QRect bounds, SelectionMode operation) {
  // A noncontiguous wand can have hundreds of thousands of region spans. QRegion::contains
  // scans those spans, so a hard base is rasterized once into the destination and combined
  // in place; a soft base already provides constant-time coverage.
  const bool hard_base = base.alpha.isNull();
  QImage combined = hard_base ? hard_mask_from_region(base.region, bounds)
                              : QImage(bounds.size(), QImage::Format_Grayscale8);
  if (combined.isNull()) {
    return combined;
  }
  if (!hard_base) {
    combined.fill(0);
  }
  for (int y = 0; y < bounds.height(); ++y) {
    auto* dst = combined.scanLine(y);
    const auto document_y = bounds.y() + y;
    for (int x = 0; x < bounds.width(); ++x) {
      const QPoint point(bounds.x() + x, document_y);
      const auto base_alpha = hard_base ? dst[x] : selection_mask_alpha_at(base.alpha, base.alpha_bounds, point);
      const auto candidate_value = selection_mask_alpha_at(candidate_alpha, candidate_bounds, point);
      dst[x] = combine_value(base_alpha, candidate_value, operation);
    }
  }
  return combined;
}

QImage combine_selection_alpha(const SelectionMaskBase& base, const QImage& candidate_alpha, QRect candidate_bounds,
                               QRect bounds, SelectionMode operation) {
  const bool hard_base = base.alpha.isNull();
  if (hard_base && base.region.isEmpty()) {
    return {};  // as the reference: a hard base with no region has no mask to combine with
  }
  // Outside the candidate's rect the candidate is 0: Add and Subtract give the base there,
  // Intersect and Replace give 0. So the base (or nothing) fills the image first, and only
  // the candidate's own rect is combined pixel by pixel.
  const bool keeps_base = operation == SelectionMode::Add || operation == SelectionMode::Subtract;
  QImage combined;
  if (hard_base && keeps_base) {
    combined = hard_mask_from_region(base.region, bounds);
  } else {
    combined = QImage(bounds.size(), QImage::Format_Grayscale8);
  }
  if (combined.isNull()) {
    return combined;
  }
  const auto base_rect = hard_base ? QRect() : image_rect_at(base.alpha, base.alpha_bounds).intersected(bounds);
  if (!(hard_base && keeps_base)) {
    combined.fill(0);
    if (keeps_base) {
      for (int y = base_rect.top(); y <= base_rect.bottom(); ++y) {
        std::memcpy(combined.scanLine(y - bounds.y()) + (base_rect.x() - bounds.x()),
                    base.alpha.constScanLine(y - base.alpha_bounds.y()) + (base_rect.x() - base.alpha_bounds.x()),
                    static_cast<std::size_t>(base_rect.width()));
      }
    }
  }

  const auto candidate_rect = image_rect_at(candidate_alpha, candidate_bounds).intersected(bounds);
  if (candidate_rect.isEmpty()) {
    return combined;
  }
  // Intersect reads the base only where the candidate is: a hard base is rasterized over
  // that rect alone.
  QImage hard_patch;
  if (operation == SelectionMode::Intersect && hard_base) {
    hard_patch = hard_mask_from_region(base.region, candidate_rect);
  }
  for (int y = candidate_rect.top(); y <= candidate_rect.bottom(); ++y) {
    auto* dst = combined.scanLine(y - bounds.y()) + (candidate_rect.x() - bounds.x());
    const auto* candidate =
        candidate_alpha.constScanLine(y - candidate_bounds.y()) + (candidate_rect.x() - candidate_bounds.x());
    const int width = candidate_rect.width();
    switch (operation) {
      case SelectionMode::Replace:
        std::memcpy(dst, candidate, static_cast<std::size_t>(width));
        break;
      case SelectionMode::Add:
        for (int x = 0; x < width; ++x) {
          dst[x] = std::max(dst[x], candidate[x]);
        }
        break;
      case SelectionMode::Subtract:
        for (int x = 0; x < width; ++x) {
          dst[x] = static_cast<std::uint8_t>((static_cast<int>(dst[x]) * (255 - candidate[x])) / 255);
        }
        break;
      case SelectionMode::Intersect: {
        if (hard_base) {
          if (hard_patch.isNull()) {
            break;  // nothing of the base here: the row stays 0
          }
          const auto* patch = hard_patch.constScanLine(y - candidate_rect.y());
          for (int x = 0; x < width; ++x) {
            dst[x] = std::min(patch[x], candidate[x]);
          }
          break;
        }
        if (y < base_rect.top() || y > base_rect.bottom()) {
          break;
        }
        const auto* base_row = base.alpha.constScanLine(y - base.alpha_bounds.y());
        const int first = std::max(candidate_rect.left(), base_rect.left());
        const int last = std::min(candidate_rect.right(), base_rect.right());
        for (int document_x = first; document_x <= last; ++document_x) {
          const auto x = document_x - candidate_rect.x();
          dst[x] = std::min(base_row[document_x - base.alpha_bounds.x()], candidate[x]);
        }
        break;
      }
    }
  }
  return combined;
}

QImage selection_alpha_from_gray8(const PixelBuffer& pixels) {
  QImage alpha(pixels.width(), pixels.height(), QImage::Format_Grayscale8);
  if (alpha.isNull()) {
    return alpha;
  }
  for (int y = 0; y < pixels.height(); ++y) {
    const auto source = pixels.row(y);
    std::memcpy(alpha.scanLine(y), source.data(), source.size());
  }
  return alpha;
}

void fill_mask_overlay(QImage& image, const QRegion& document_region, const PixelBuffer* pixels, QRect bounds,
                       std::uint8_t default_value, const MaskOverlayTable& table) {
  if (image.isNull() || image.format() != QImage::Format_ARGB32_Premultiplied) {
    return;
  }
  const bool usable = pixels != nullptr && is_coverage_buffer(*pixels);
  const bool direct = usable && pixels->format().bit_depth == BitDepth::UInt8;
  const QRect source_rect =
      usable ? bounds.intersected(QRect(bounds.topLeft(), QSize(pixels->width(), pixels->height()))) : QRect();
  // One detach here, on the calling thread; the bands below write disjoint rows through it.
  auto* bits = image.bits();
  const auto stride = static_cast<std::size_t>(image.bytesPerLine());
  const auto default_pixel = table[default_value];
  const QRect image_rect = image.rect();

  const auto rows = [&](QRect rect, int first_row, int end_row) {
    const int inside_first = std::max(rect.left(), source_rect.left());
    const int inside_last = std::min(rect.right(), source_rect.right());
    for (int y = first_row; y < end_row; ++y) {
      auto* out = reinterpret_cast<QRgb*>(bits + static_cast<std::size_t>(y) * stride);
      if (source_rect.isEmpty() || y < source_rect.top() || y > source_rect.bottom() || inside_first > inside_last) {
        std::fill(out + rect.left(), out + rect.right() + 1, default_pixel);
        continue;
      }
      std::fill(out + rect.left(), out + inside_first, default_pixel);
      if (direct) {
        const auto* source = pixels->pixel(inside_first - bounds.x(), y - bounds.y());
        for (int x = inside_first; x <= inside_last; ++x) {
          out[x] = table[*source++];
        }
      } else {
        for (int x = inside_first; x <= inside_last; ++x) {
          out[x] = table[coverage8_at(*pixels, x - bounds.x(), y - bounds.y())];
        }
      }
      std::fill(out + inside_last + 1, out + rect.right() + 1, default_pixel);
    }
  };

  constexpr std::int64_t kParallelPixels = 1 << 20;
  constexpr int kMinRowsPerBand = 64;
  for (const auto& region_rect : document_region) {
    const auto rect = region_rect.intersected(image_rect);
    if (rect.isEmpty()) {
      continue;
    }
    auto workers = 1;
    if (static_cast<std::int64_t>(rect.width()) * rect.height() >= kParallelPixels &&
        rect.height() >= 2 * kMinRowsPerBand && !qEnvironmentVariableIsSet("PATCHY_RENDER_SINGLE_THREADED")) {
      workers = patchy::max_blocking_fanout_workers(
          std::clamp(std::min(rect.height() / kMinRowsPerBand, patchy::hardware_worker_threads()), 1, 16));
    }
    if (workers < 2) {
      rows(rect, rect.top(), rect.bottom() + 1);
      continue;
    }
    const auto rows_per_band = (rect.height() + workers - 1) / workers;
    std::vector<std::future<void>> bands;
    bands.reserve(static_cast<std::size_t>(workers));
    for (auto first = rect.top(); first <= rect.bottom(); first += rows_per_band) {
      const auto end = std::min(first + rows_per_band, rect.bottom() + 1);
      bands.push_back(std::async(std::launch::async, [&rows, rect, first, end] { rows(rect, first, end); }));
    }
    for (auto& band : bands) {
      band.get();
    }
  }
}

}  // namespace patchy::ui
