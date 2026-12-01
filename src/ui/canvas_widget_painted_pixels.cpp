// CanvasWidget's View > Show > Painted Pixel Outline (GitHub discussion 745,
// docs/painted-pixel-outline.md): an outline on screen around everything on the active
// layer that is not fully transparent, down to one pixel at the smallest alpha its bit
// depth has. Two caches keep repaints cheap: the layer's presence bits (rebuilt when its
// pixels change) and the drawn frame (rebuilt when the view or the style changes).
//
// Legal boundary (docs/legal-constraints-interface.md, "Painted Pixel Outline"): one
// outline of the active layer, the same for every layer, never in the Trace Image dialog
// or while it is open, never on a hidden layer, and nothing animated behind the image.

#include "ui/canvas_widget.hpp"

#include "core/layer_tree.hpp"
#include "core/worker_budget.hpp"
#include "render/pixel_presence.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/painted_pixel_outline.hpp"
#include "ui/qt_geometry.hpp"

#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <future>
#include <numbers>
#include <utility>

namespace patchy::ui {

namespace {

// Runs body(begin, end) over [0, rows) in contiguous bands, on workers when there is
// enough to do. A band writes only its own rows.
template <typename Body>
void for_each_row_band(int rows, std::int64_t pixels, Body&& body) {
  constexpr int kMinRows = 32;
  constexpr std::int64_t kMinParallelPixels = 256 * 1024;
  const int workers =
      pixels < kMinParallelPixels
          ? 1
          : max_blocking_fanout_workers(std::clamp(std::min(hardware_worker_threads(), rows / kMinRows), 1, 16));
  if (workers < 2) {
    body(0, rows);
    return;
  }
  const int per_band = (rows + workers - 1) / workers;
  std::vector<std::future<void>> jobs;
  jobs.reserve(static_cast<std::size_t>(workers));
  for (int begin = 0; begin < rows; begin += per_band) {
    const int end = std::min(rows, begin + per_band);
    jobs.push_back(std::async(std::launch::async, [&body, begin, end] { body(begin, end); }));
  }
  for (auto& job : jobs) {
    job.get();
  }
}

// Rows of one bit per device pixel.
struct DeviceBits {
  DeviceBits(int bit_width, int bit_height)
      : width(bit_width),
        height(bit_height),
        stride((static_cast<std::size_t>(bit_width) + 63U) / 64U),
        words(stride * static_cast<std::size_t>(bit_height), 0) {}

  std::uint64_t* row(int y) noexcept { return words.data() + static_cast<std::size_t>(y) * stride; }
  const std::uint64_t* row(int y) const noexcept { return words.data() + static_cast<std::size_t>(y) * stride; }

  int width;
  int height;
  std::size_t stride;
  std::vector<std::uint64_t> words;
};

// The presence level a frame samples, and how far layer coordinates shift to reach it.
// Every device pixel looks up the block under its center, so a block must span at least
// one device pixel (the square root of two when the view is turned: the side a square
// needs to hold a pixel center at any angle) or a center could miss it and a lone pixel
// would vanish. Blocks past the last level are that level's single block.
struct SampledLevel {
  const PixelPresenceLevel* level{nullptr};
  int shift{0};
};

SampledLevel sampled_level(const PixelPresence& presence, double device_pixels_per_pixel, bool upright) {
  constexpr double kTolerance = 1e-9;
  const double needed = (upright ? 1.0 : std::numbers::sqrt2) - kTolerance;
  int shift = 0;
  for (double block = device_pixels_per_pixel; block < needed && shift < 30; block *= 2.0) {
    ++shift;
  }
  const auto index = std::min(static_cast<std::size_t>(shift), presence.levels.size() - 1U);
  return {&presence.levels[index], shift};
}

// The block index under each device column or row, or -1 outside the layer.
std::vector<int> block_indices(const std::vector<int>& document_positions, int origin, int shift, int blocks) {
  std::vector<int> result(document_positions.size(), -1);
  for (std::size_t i = 0; i < result.size(); ++i) {
    const auto local = static_cast<std::int64_t>(document_positions[i]) - origin;
    if (local >= 0 && (local >> shift) < blocks) {
      result[i] = static_cast<int>(local >> shift);
    }
  }
  return result;
}

DeviceBits upright_coverage(const PixelPresenceLevel& level, const std::vector<int>& columns,
                            const std::vector<int>& rows) {
  DeviceBits bits(static_cast<int>(columns.size()), static_cast<int>(rows.size()));
  const auto inside = [](int block) { return block >= 0; };
  const auto first = static_cast<int>(std::find_if(columns.begin(), columns.end(), inside) - columns.begin());
  auto last = bits.width;
  while (last > first && !inside(columns[static_cast<std::size_t>(last - 1)])) {
    --last;
  }
  for_each_row_band(bits.height, static_cast<std::int64_t>(bits.width) * bits.height, [&](int begin, int end) {
    for (int y = begin; y < end; ++y) {
      const auto block_row = rows[static_cast<std::size_t>(y)];
      if (block_row < 0) {
        continue;
      }
      auto* out = bits.row(y);
      if (y > begin && rows[static_cast<std::size_t>(y - 1)] == block_row) {
        std::copy_n(bits.row(y - 1), bits.stride, out);
        continue;
      }
      const auto in = level.row(block_row);
      if (std::all_of(in.begin(), in.end(), [](std::uint64_t word) { return word == 0; })) {
        continue;
      }
      for (int x = first; x < last; ++x) {
        const auto block = columns[static_cast<std::size_t>(x)];
        if (block >= 0) {
          const auto set = (in[static_cast<std::size_t>(block) / 64U] >> (static_cast<unsigned>(block) % 64U)) & 1U;
          out[static_cast<std::size_t>(x) / 64U] |= set << (static_cast<unsigned>(x) % 64U);
        }
      }
    }
  });
  return bits;
}

DeviceBits turned_coverage(const SampledLevel& sampled, QPoint document_origin, const QRect& area,
                           const QTransform& device_to_document) {
  DeviceBits bits(area.width(), area.height());
  for_each_row_band(bits.height, static_cast<std::int64_t>(bits.width) * bits.height, [&](int begin, int end) {
    for (int y = begin; y < end; ++y) {
      auto* out = bits.row(y);
      for (int x = 0; x < bits.width; ++x) {
        const auto point = device_to_document.map(QPointF(area.x() + x + 0.5, area.y() + y + 0.5));
        const auto local_x = std::floor(point.x()) - document_origin.x();
        const auto local_y = std::floor(point.y()) - document_origin.y();
        if (local_x < 0.0 || local_y < 0.0 || local_x > 1.0e9 || local_y > 1.0e9) {
          continue;
        }
        if (sampled.level->test(static_cast<int>(local_x) >> sampled.shift,
                                static_cast<int>(local_y) >> sampled.shift)) {
          out[static_cast<std::size_t>(x) / 64U] |= std::uint64_t{1} << (static_cast<unsigned>(x) % 64U);
        }
      }
    }
  });
  return bits;
}

// One more pixel to the left and to the right of every set bit.
void widen_row_by_one(std::vector<std::uint64_t>& row) {
  std::uint64_t previous = 0;
  for (std::size_t i = 0; i < row.size(); ++i) {
    const auto word = row[i];
    const auto next = i + 1 < row.size() ? row[i + 1] : 0;
    row[i] = word | (word << 1U) | (previous >> 63U) | (word >> 1U) | (next << 63U);
    previous = word;
  }
}

// The device pixels within `width` of the coverage but not in it. `coverage` has a
// margin of `width` on every side of the returned image.
QImage outline_image(const DeviceBits& coverage, int width, QRgb color) {
  const QSize size(coverage.width - 2 * width, coverage.height - 2 * width);
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  if (image.isNull()) {
    return {};
  }
  image.fill(Qt::transparent);
  // A round brush: how far it reaches sideways on each row away from its center.
  std::vector<int> reach(static_cast<std::size_t>(width) + 1U);
  for (int dy = 0; dy <= width; ++dy) {
    reach[static_cast<std::size_t>(dy)] =
        static_cast<int>(std::sqrt((width + 0.5) * (width + 0.5) - static_cast<double>(dy) * dy));
  }
  auto* const pixels = image.bits();  // detached here, before the workers
  const auto bytes_per_line = image.bytesPerLine();
  for_each_row_band(size.height(), static_cast<std::int64_t>(size.width()) * size.height(), [&](int begin, int end) {
    DeviceBits grown(coverage.width, end - begin);
    std::vector<std::uint64_t> wide(coverage.stride);
    // Source rows in coverage coordinates; output row y is coverage row y + width.
    for (int source = begin; source < end + 2 * width; ++source) {
      const auto* in = coverage.row(source);
      if (std::all_of(in, in + coverage.stride, [](std::uint64_t word) { return word == 0; })) {
        continue;
      }
      std::copy_n(in, coverage.stride, wide.begin());
      for (int sideways = 0; sideways <= width; ++sideways) {
        if (sideways > 0) {
          widen_row_by_one(wide);
        }
        for (int dy = 0; dy <= width; ++dy) {
          if (reach[static_cast<std::size_t>(dy)] != sideways) {
            continue;
          }
          for (const int y : {source - width - dy, source - width + dy}) {
            if (y >= begin && y < end) {
              auto* out = grown.row(y - begin);
              for (std::size_t i = 0; i < wide.size(); ++i) {
                out[i] |= wide[i];
              }
            }
            if (dy == 0) {
              break;
            }
          }
        }
      }
    }
    for (int y = begin; y < end; ++y) {
      const auto* outer = grown.row(y - begin);
      const auto* inner = coverage.row(y + width);
      auto* out = reinterpret_cast<QRgb*>(pixels + static_cast<qsizetype>(y) * bytes_per_line);
      for (std::size_t i = 0; i < coverage.stride; ++i) {
        for (auto word = outer[i] & ~inner[i]; word != 0; word &= word - 1U) {
          const auto x = static_cast<int>(i * 64U) + std::countr_zero(word) - width;
          if (x >= 0 && x < size.width()) {
            out[x] = color;
          }
        }
      }
    }
  });
  return image;
}

}  // namespace

void CanvasWidget::set_painted_pixel_outline_visible(bool visible) {
  if (painted_pixel_outline_visible_ == visible) {
    return;
  }
  painted_pixel_outline_visible_ = visible;
  if (!visible) {
    painted_pixels_ = {};  // the bits and the frame can be large
    painted_pixel_frame_ = {};
  }
  update();
}

bool CanvasWidget::painted_pixel_outline_visible() const noexcept {
  return painted_pixel_outline_visible_;
}

void CanvasWidget::set_painted_pixel_outline_style(const PaintedPixelOutlineStyle& style) {
  if (painted_pixel_outline_style_ == style) {
    return;
  }
  painted_pixel_outline_style_ = style;
  if (painted_pixel_outline_visible_) {
    update();
  }
}

const PaintedPixelOutlineStyle& CanvasWidget::painted_pixel_outline_style() const noexcept {
  return painted_pixel_outline_style_;
}

void CanvasWidget::set_painted_pixel_outline_suspended(bool suspended) {
  if (painted_pixel_outline_suspended_ == suspended) {
    return;
  }
  painted_pixel_outline_suspended_ = suspended;
  update();
}

void CanvasWidget::refresh_painted_pixel_outline() {
  if (painted_pixel_outline_visible_) {
    update();
  }
}

const Layer* CanvasWidget::painted_pixel_outline_layer() const {
  if (!painted_pixel_outline_visible_ || painted_pixel_outline_suspended_ || document_ == nullptr ||
      !extra_shown(ViewExtra::PaintedPixelOutline)) {
    return nullptr;
  }
  // The layer's stored pixels are not where the preview shows them until the release.
  if (moving_layer_ || warping_layer_ || (transforming_layer_ && !transform_selection_only_)) {
    return nullptr;
  }
  const auto& document = std::as_const(*document_);
  const auto active = document.active_layer_id();
  const auto* layer = active.has_value() ? document.find_layer(*active) : nullptr;
  if (layer == nullptr || !layer->visible() || !layer_has_pixel_presence(*layer)) {
    return nullptr;
  }
  std::vector<LayerId> ancestors;
  (void)collect_layer_ancestor_groups(document.layers(), layer->id(), ancestors);
  const bool shown = std::all_of(ancestors.begin(), ancestors.end(), [&document](LayerId id) {
    const auto* group = document.find_layer(id);
    return group == nullptr || group->visible();
  });
  return shown ? layer : nullptr;
}

bool CanvasWidget::sync_painted_pixels(const Layer& layer) {
  const auto bounds = to_qrect(layer.bounds());
  // Content beyond the canvas counts only while Content Outside Canvas shows it.
  const auto scanned = show_outside_canvas_ && !tiling_preview_enabled_
                           ? bounds
                           : bounds.intersected(QRect(0, 0, document_->width(), document_->height()));
  PaintedPixelsKey key;
  key.layer = layer.id();
  key.pixel_revision = layer.pixel_revision();
  key.local_rect = scanned.translated(-bounds.topLeft());
  const auto& mask = layer.mask();
  const auto* vector_mask = layer.vector_mask();
  if (mask.has_value() || vector_mask != nullptr) {
    // Moving a mask without its layer changes no content revision, so its place counts too.
    key.mask_revision = layer.content_revision();
    if (mask.has_value()) {
      key.mask_offset = to_qrect(mask->bounds).topLeft() - bounds.topLeft();
    }
    if (vector_mask != nullptr) {
      key.vector_mask_offset = to_qrect(vector_mask->cache_bounds).topLeft() - bounds.topLeft();
    }
  }
  if (painted_pixels_.key == key) {
    // The same pixels, moved or not: no scan.
    const bool moved = painted_pixels_.document_origin != scanned.topLeft();
    painted_pixels_.document_origin = scanned.topLeft();
    return moved;
  }
  if (painting_ && painted_pixels_.key.has_value() && painted_pixels_.key->layer == layer.id()) {
    // A stroke on this layer keeps the outline it started with; its end repaints.
    return false;
  }
  painted_pixels_.key = key;
  painted_pixels_.document_origin = scanned.topLeft();
  painted_pixels_.presence = std::make_shared<const PixelPresence>(build_pixel_presence(layer, to_core_rect(key.local_rect)));
  painted_pixel_frame_ = {};
  ++render_cache_diagnostics_.painted_pixel_scans;
  return true;
}

void CanvasWidget::draw_painted_pixel_outline(QPainter& painter, const QRectF& target_rect) {
  const auto* layer = painted_pixel_outline_layer();
  bool changed = (layer != nullptr) != painted_pixel_outline_shown_;
  painted_pixel_outline_shown_ = layer != nullptr;
  if (layer != nullptr) {
    changed = sync_painted_pixels(*layer) || changed;
  }
  if (changed) {
    // This paint may cover only part of the view (a dab, an undo patch), and the outline
    // can change anywhere in it.
    QTimer::singleShot(0, this, [this] { update(); });
  }
  if (layer == nullptr || painted_pixels_.presence == nullptr || painted_pixels_.presence->empty()) {
    return;
  }

  const auto ratio = devicePixelRatioF();
  const auto width = std::max(1, qRound(painted_pixel_outline_style_.width * ratio));
  const auto color = painted_pixel_outline_color(painted_pixel_outline_style_);
  PaintedPixelFrameKey frame_key{painted_pixels_.document_origin, target_rect, view_transform().to_widget(), size(),
                                 ratio, width, color.rgb(), deep_zoom_pixels_active()};
  if (painted_pixel_frame_.key != frame_key) {
    painted_pixel_frame_.image = render_painted_pixel_outline(frame_key, painted_pixel_frame_.device_origin);
    painted_pixel_frame_.key = std::move(frame_key);
    ++render_cache_diagnostics_.painted_pixel_frames;
  }
  if (painted_pixel_frame_.image.isNull()) {
    return;
  }
  painter.save();
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  painter.drawImage(QPointF(painted_pixel_frame_.device_origin) / ratio, painted_pixel_frame_.image);
  painter.restore();
}

QImage CanvasWidget::render_painted_pixel_outline(const PaintedPixelFrameKey& frame, QPoint& device_origin) const {
  const auto& presence = *painted_pixels_.presence;
  const auto& full = presence.levels.front();
  const QRect layer_rect(frame.document_origin, QSize(full.width, full.height));
  const bool upright = view_axis_aligned();
  const QSizeF document_size(document_->width(), document_->height());
  const double scale_x = upright ? frame.target_rect.width() / document_size.width() : zoom_;
  const double scale_y = upright ? frame.target_rect.height() / document_size.height() : zoom_;
  if (!(scale_x > 0.0) || !(scale_y > 0.0)) {
    return {};
  }
  const auto sampled =
      sampled_level(presence, frame.device_pixel_ratio * std::min(scale_x, scale_y), upright);

  // Where the layer lands on screen, in device pixels; blocks may reach up to three
  // device pixels past its right and bottom edges.
  const QRectF on_screen =
      upright ? QRectF(frame.target_rect.x() + layer_rect.x() * scale_x, frame.target_rect.y() + layer_rect.y() * scale_y,
                       layer_rect.width() * scale_x, layer_rect.height() * scale_y)
              : frame.view.mapRect(QRectF(layer_rect));
  constexpr double kBlockReach = 4.0;
  const double margin = frame.width + kBlockReach;
  const QRectF view_area(QPointF(0.0, 0.0), QSizeF(frame.size) * frame.device_pixel_ratio);
  const auto area = QRectF(on_screen.topLeft() * frame.device_pixel_ratio, on_screen.size() * frame.device_pixel_ratio)
                        .adjusted(-margin, -margin, margin, margin)
                        .intersected(view_area)
                        .toAlignedRect();
  if (area.isEmpty()) {
    return {};
  }
  // Pixels just off screen outline the ones at its edge.
  const auto sampled_area = area.adjusted(-frame.width, -frame.width, frame.width, frame.width);

  const auto coverage = [&] {
    if (!upright) {
      const auto device_to_document =
          (frame.view * QTransform::fromScale(frame.device_pixel_ratio, frame.device_pixel_ratio)).inverted();
      return turned_coverage(sampled, frame.document_origin, sampled_area, device_to_document);
    }
    // The document position each device column or row shows, as the composite maps it.
    const auto positions = [&](int start, int count, double target_start, double scale, int first, int last, bool x_axis) {
      std::vector<int> result(static_cast<std::size_t>(count), first - 1);
      if (!frame.deep_zoom) {
        for (int i = 0; i < count; ++i) {
          const auto position = ((start + i + 0.5) / frame.device_pixel_ratio - target_start) / scale;
          result[static_cast<std::size_t>(i)] =
              static_cast<int>(std::floor(std::clamp(position, first - 1.0, last + 1.0e6)));
        }
        return result;
      }
      // The deep-zoom raster's cells (deep_zoom_raster): each edge rounds to a device pixel.
      const auto edge = [&](int position) {
        const auto widget = x_axis ? widget_position(QPoint(position, 0)).x() : widget_position(QPoint(0, position)).y();
        return qRound(widget * frame.device_pixel_ratio);
      };
      const auto visible_first = static_cast<int>(
          std::floor(std::clamp((start / frame.device_pixel_ratio - target_start) / scale - 2.0, first - 1.0, last + 1.0)));
      for (auto position = std::max(first, visible_first); position < last; ++position) {
        const auto from = edge(position) - start;
        if (from >= count) {
          break;
        }
        for (auto i = std::max(0, from); i < std::min(count, edge(position + 1) - start); ++i) {
          result[static_cast<std::size_t>(i)] = position;
        }
      }
      return result;
    };
    const auto columns =
        block_indices(positions(sampled_area.x(), sampled_area.width(), frame.target_rect.x(), scale_x, layer_rect.x(),
                                layer_rect.x() + layer_rect.width(), true),
                      layer_rect.x(), sampled.shift, sampled.level->width);
    const auto rows =
        block_indices(positions(sampled_area.y(), sampled_area.height(), frame.target_rect.y(), scale_y, layer_rect.y(),
                                layer_rect.y() + layer_rect.height(), false),
                      layer_rect.y(), sampled.shift, sampled.level->height);
    return upright_coverage(*sampled.level, columns, rows);
  }();

  auto image = outline_image(coverage, frame.width, frame.color);
  image.setDevicePixelRatio(frame.device_pixel_ratio);
  device_origin = area.topLeft();
  return image;
}

}  // namespace patchy::ui
