#include "core/layer_mask_fill.hpp"

#include "core/pixel_depth.hpp"
#include "core/rect_utils.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace patchy {
namespace {

PixelBuffer eight_bit_coverage(const PixelBuffer& picture) {
  PixelBuffer coverage(picture.width(), picture.height(), PixelFormat::gray8());
  const auto channels = static_cast<std::size_t>(picture.format().channels);
  for (std::int32_t y = 0; y < picture.height(); ++y) {
    const auto source = picture.row(y);
    auto target = coverage.row(y);
    for (std::size_t x = 0; x < target.size(); ++x) {
      const auto* pixel = source.data() + x * channels;
      const int brightness =
          channels < 3U ? static_cast<int>(pixel[0])
                        : (static_cast<int>(pixel[0]) * 30 + static_cast<int>(pixel[1]) * 59 +
                           static_cast<int>(pixel[2]) * 11) /
                              100;
      const int alpha = channels >= 4U ? static_cast<int>(pixel[3]) : 255;
      target[x] = static_cast<std::uint8_t>((brightness * alpha + 127) / 255);
    }
  }
  return coverage;
}

// `width` mask values of document row `y` from document column `x`, `outside` beyond `bounds`.
void load_document_row(const PixelBuffer& pixels, Rect bounds, float outside, std::int32_t x, std::int32_t y,
                       std::span<float> out) {
  std::fill(out.begin(), out.end(), outside);
  const auto covered = intersect_rect(bounds, Rect{x, y, static_cast<std::int32_t>(out.size()), 1});
  if (pixels.empty() || covered.empty()) {
    return;
  }
  load_coverage_row(pixels, y - bounds.y, covered.x - bounds.x, covered.width,
                    out.subspan(static_cast<std::size_t>(covered.x - x), static_cast<std::size_t>(covered.width)));
}

}  // namespace

PixelBuffer coverage_from_picture(const PixelBuffer& picture, BitDepth depth) {
  const auto channels = picture.format().channels;
  if (picture.format().bit_depth == BitDepth::UInt8) {
    return convert_pixel_buffer_depth(eight_bit_coverage(picture), depth, SampleKind::Coverage);
  }
  PixelBuffer coverage(picture.width(), picture.height(), with_bit_depth(PixelFormat::gray8(), depth));
  const auto width = static_cast<std::size_t>(picture.width());
  std::vector<float> colors(width * 4U);
  std::vector<float> values(width);
  for (std::int32_t y = 0; y < picture.height(); ++y) {
    if (channels < 3U) {
      load_coverage_row(picture, y, 0, picture.width(), values);
    } else {
      load_rgba_row(picture, y, 0, picture.width(), DeepDomain::Encoded, colors);
      for (std::size_t x = 0; x < width; ++x) {
        const auto channel = [&colors, x](std::size_t index) {
          return std::clamp(colors[x * 4U + index], 0.0F, 255.0F);
        };
        const auto brightness = (channel(0) * 30.0F + channel(1) * 59.0F + channel(2) * 11.0F) / 100.0F;
        values[x] = brightness * channel(3) / 255.0F;
      }
    }
    store_coverage_row(coverage, y, 0, picture.width(), values);
  }
  return coverage;
}

bool picture_is_visible_within(const PixelBuffer& picture, Rect area) {
  area = intersect_rect(area, Rect::from_size(picture.width(), picture.height()));
  for (std::int32_t y = area.y; y < area.y + area.height; ++y) {
    for (std::int32_t x = area.x; x < area.x + area.width; ++x) {
      if (pixel_alpha_at(picture, x, y) > 0.0F) {
        return true;
      }
    }
  }
  return false;
}

LayerMask mask_replaced_by_coverage(const LayerMask& mask, const PixelBuffer& coverage, std::int32_t x,
                                    std::int32_t y, Rect canvas) {
  auto result = mask;
  const Rect source{x, y, coverage.width(), coverage.height()};
  const auto bounds = intersect_rect(source, canvas);
  PixelBuffer pixels(bounds.width, bounds.height, coverage.format());
  std::vector<float> row(static_cast<std::size_t>(bounds.width));
  for (std::int32_t line = 0; line < bounds.height; ++line) {
    load_document_row(coverage, source, 0.0F, bounds.x, bounds.y + line, row);
    store_coverage_row(pixels, line, 0, bounds.width, row);
  }
  result.bounds = bounds;
  result.pixels = std::move(pixels);
  result.default_color = 0;
  return result;
}

LayerMask mask_blended_with_coverage(const LayerMask& mask, const PixelBuffer& coverage, std::int32_t x,
                                     std::int32_t y, const PixelBuffer& selection, Rect selection_rect) {
  auto result = mask;
  if (selection_rect.empty()) {
    return result;
  }
  const auto outside = static_cast<float>(mask.default_color);
  const Rect source{x, y, coverage.width(), coverage.height()};
  const auto bounds = mask.pixels.empty() ? selection_rect : unite_rect(mask.bounds, selection_rect);
  PixelBuffer pixels(bounds.width, bounds.height, coverage.format());
  std::vector<float> row(static_cast<std::size_t>(bounds.width));
  std::vector<float> incoming(static_cast<std::size_t>(selection_rect.width));
  std::vector<float> strength(static_cast<std::size_t>(selection_rect.width));
  for (std::int32_t line = 0; line < bounds.height; ++line) {
    const auto document_y = bounds.y + line;
    load_document_row(mask.pixels, mask.bounds, outside, bounds.x, document_y, row);
    if (document_y >= selection_rect.y && document_y < selection_rect.y + selection_rect.height) {
      load_document_row(coverage, source, 0.0F, selection_rect.x, document_y, incoming);
      load_coverage_row(selection, document_y - selection_rect.y, 0, selection_rect.width, strength);
      auto* target = row.data() + static_cast<std::size_t>(selection_rect.x - bounds.x);
      for (std::size_t i = 0; i < incoming.size(); ++i) {
        const auto amount = strength[i] / 255.0F;
        target[i] = incoming[i] * amount + target[i] * (1.0F - amount);
      }
    }
    store_coverage_row(pixels, line, 0, bounds.width, row);
  }
  result.bounds = bounds;
  result.pixels = std::move(pixels);
  return result;
}

}  // namespace patchy
