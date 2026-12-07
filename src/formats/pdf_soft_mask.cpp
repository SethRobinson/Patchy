#include "formats/pdf_soft_mask.hpp"

#include "core/vector_raster.hpp"
#include "formats/affine.hpp"
#include "formats/pdf_shape_content.hpp"
#include "formats/stb/stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace patchy::pdf {

namespace {

using formats::Affine;

Rect intersect(Rect a, Rect b) {
  const std::int64_t left = std::max<std::int64_t>(a.x, b.x);
  const std::int64_t top = std::max<std::int64_t>(a.y, b.y);
  const std::int64_t right = std::min<std::int64_t>(static_cast<std::int64_t>(a.x) + a.width,
                                                    static_cast<std::int64_t>(b.x) + b.width);
  const std::int64_t bottom = std::min<std::int64_t>(static_cast<std::int64_t>(a.y) + a.height,
                                                     static_cast<std::int64_t>(b.y) + b.height);
  if (right <= left || bottom <= top) {
    return Rect{};
  }
  return Rect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
              static_cast<std::int32_t>(right - left), static_cast<std::int32_t>(bottom - top)};
}

// The pixels a quad of four document-space points can touch, clamped so the conversion to
// integers cannot overflow whatever the file says.
Rect pixel_box(const std::array<std::array<double, 2>, 4>& points) {
  double left = points[0][0];
  double right = points[0][0];
  double top = points[0][1];
  double bottom = points[0][1];
  for (const auto& point : points) {
    left = std::min(left, point[0]);
    right = std::max(right, point[0]);
    top = std::min(top, point[1]);
    bottom = std::max(bottom, point[1]);
  }
  constexpr double kLimit = 1.0e6;
  if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(top) || !std::isfinite(bottom)) {
    return Rect{};
  }
  left = std::clamp(std::floor(left), -kLimit, kLimit);
  top = std::clamp(std::floor(top), -kLimit, kLimit);
  right = std::clamp(std::ceil(right), -kLimit, kLimit);
  bottom = std::clamp(std::ceil(bottom), -kLimit, kLimit);
  if (right <= left || bottom <= top) {
    return Rect{};
  }
  return Rect{static_cast<std::int32_t>(left), static_cast<std::int32_t>(top), static_cast<std::int32_t>(right - left),
              static_cast<std::int32_t>(bottom - top)};
}

// Paints the mask group. Only its luminosity and its alpha matter, and Normal compositing is
// linear in the colour, so one luminosity plane (premultiplied by the alpha) and one alpha
// plane hold everything: no colour buffer is needed.
class MaskSink final : public ContentSink {
public:
  MaskSink(Rect canvas, Rect area, std::vector<std::string>& notices)
      : canvas_(canvas), area_(area), notices_(notices) {
    const auto pixels = static_cast<std::size_t>(area.width) * static_cast<std::size_t>(area.height);
    luminosity_.assign(pixels, 0.0F);
    alpha_.assign(pixels, 0.0F);
  }

  void on_path(const PaintedPath& painted) override {
    if (painted.fill.kind == Paint::Kind::Tiling || painted.fill.kind == Paint::Kind::Unknown ||
        (painted.fill.kind == Paint::Kind::Shading && painted.fill.shading == nullptr)) {
      faithful_ = false;  // a pattern or a mesh would be a flat colour here
      return;
    }
    const auto content = shape_content_from_painted_path(painted, canvas_);
    if (!content.has_value()) {
      return;
    }
    paint_shape(*content, shape_layer_opacity(painted), painted.clip);
  }

  void on_shading(std::shared_ptr<const ResolvedShading> shading, const VectorPath& clip) override {
    if (shading == nullptr) {
      faithful_ = false;
      return;
    }
    // The shading already covers exactly the clip, so nothing more clips it.
    paint_shape(shape_content_from_shading(*shading, clip, canvas_), 1.0, VectorPath{});
  }

  void on_text(const TextRun&) override {
    faithful_ = false;  // glyphs are drawn by the Qt side, which a mask cannot wait for
  }

  void on_image(const PlacedImage& image) override {
    const std::uint8_t* rgba = image.rgba.data();
    std::size_t rgba_size = image.rgba.size();
    int width = image.width;
    int height = image.height;
    stbi_uc* decoded = nullptr;
    if (image.codec == FilterKind::Dct && !image.encoded.empty()) {
      int components = 0;
      decoded = stbi_load_from_memory(image.encoded.data(), static_cast<int>(image.encoded.size()), &width, &height,
                                      &components, 4);
      if (decoded == nullptr || width <= 0 || height <= 0) {
        stbi_image_free(decoded);
        faithful_ = false;
        return;
      }
      rgba = decoded;
      rgba_size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
    } else if (image.codec != FilterKind::None) {
      faithful_ = false;
      return;
    }
    if (width > 0 && height > 0 &&
        rgba_size >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U) {
      paint_image(image, rgba, width, height);
    }
    stbi_image_free(decoded);
  }

  // A group inside the mask: its alpha scales what it holds. Its blend mode is taken as
  // Normal, which is what mask artwork uses.
  void on_group_begin(const GroupStyle& style) override {
    group_alpha_.push_back(group_alpha() * std::clamp(style.alpha, 0.0, 1.0));
  }
  void on_group_end() override {
    if (!group_alpha_.empty()) {
      group_alpha_.pop_back();
    }
  }

  // A mask inside the mask is not drawn: say the result is not faithful rather than guess.
  void on_soft_mask_begin(const SoftMask&) override { faithful_ = false; }

  void on_notice(const std::string& text) override {
    if (std::find(notices_.begin(), notices_.end(), text) == notices_.end()) {
      notices_.push_back(text);
    }
  }

  [[nodiscard]] bool faithful() const noexcept { return faithful_; }
  [[nodiscard]] const std::vector<float>& luminosity() const noexcept { return luminosity_; }
  [[nodiscard]] const std::vector<float>& alpha() const noexcept { return alpha_; }

private:
  [[nodiscard]] double group_alpha() const { return group_alpha_.empty() ? 1.0 : group_alpha_.back(); }

  // Coverage of a clip path over area_; `clipped` false when nothing clips.
  struct Clip {
    bool clipped{false};
    CoverageBuffer coverage;
  };
  [[nodiscard]] Clip clip_coverage(const VectorPath& clip) const {
    Clip result;
    if (clip.subpaths.empty()) {
      return result;
    }
    result.clipped = true;
    VectorRasterOptions options;
    options.clip = area_;
    result.coverage = rasterize_vector_path(clip, options);
    return result;
  }

  // Source-over of one sample: straight colour luminosity 0..1 and alpha 0..1.
  void blend(std::size_t index, float luminosity, float alpha) {
    luminosity_[index] = luminosity * alpha + luminosity_[index] * (1.0F - alpha);
    alpha_[index] = alpha + alpha_[index] * (1.0F - alpha);
  }

  void paint_shape(const VectorShapeContent& content, double opacity, const VectorPath& clip_path) {
    const float strength = static_cast<float>(opacity * group_alpha());
    if (strength <= 0.0F) {
      return;
    }
    const auto raster = rasterize_vector_shape(content, canvas_, nullptr, nullptr);
    if (raster.pixels.empty()) {
      return;
    }
    const auto clip = clip_coverage(clip_path);
    Rect region = intersect(raster.bounds, area_);
    if (clip.clipped) {
      region = clip.coverage.pixels.empty() ? Rect{} : intersect(region, clip.coverage.bounds);
    }
    for (std::int32_t y = region.y; y < region.y + region.height; ++y) {
      const auto source_row = raster.pixels.row(y - raster.bounds.y);
      const std::uint8_t* source = source_row.data() + static_cast<std::size_t>(region.x - raster.bounds.x) * 4U;
      const std::uint8_t* coverage = nullptr;
      if (clip.clipped) {
        coverage = clip.coverage.pixels.row(y - clip.coverage.bounds.y).data() + (region.x - clip.coverage.bounds.x);
      }
      std::size_t index = static_cast<std::size_t>(y - area_.y) * static_cast<std::size_t>(area_.width) +
                          static_cast<std::size_t>(region.x - area_.x);
      for (std::int32_t x = 0; x < region.width; ++x, source += 4, ++index) {
        float alpha = static_cast<float>(source[3]) / 255.0F * strength;
        if (coverage != nullptr) {
          alpha *= static_cast<float>(coverage[x]) / 255.0F;
        }
        if (alpha <= 0.0F) {
          continue;
        }
        blend(index, (0.30F * source[0] + 0.59F * source[1] + 0.11F * source[2]) / 255.0F, alpha);
      }
    }
  }

  // The image's unit square under its transform, sampled with bilinear filtering at every
  // pixel centre it covers. PDF image space has its first row at the top (v = 1).
  void paint_image(const PlacedImage& image, const std::uint8_t* rgba, int width, int height) {
    const Affine& matrix = image.transform;
    const double det = formats::determinant(matrix);
    const float strength = static_cast<float>(std::clamp(image.alpha, 0.0, 1.0) * group_alpha());
    if (!(std::abs(det) > 1e-12) || strength <= 0.0F) {
      return;
    }
    const auto clip = clip_coverage(image.clip);
    Rect region = intersect(pixel_box({formats::map_point(matrix, 0.0, 0.0), formats::map_point(matrix, 1.0, 0.0),
                                       formats::map_point(matrix, 1.0, 1.0), formats::map_point(matrix, 0.0, 1.0)}),
                            area_);
    if (clip.clipped) {
      region = clip.coverage.pixels.empty() ? Rect{} : intersect(region, clip.coverage.bounds);
    }
    const auto sample = [&](int x, int y, int channel) {
      x = std::clamp(x, 0, width - 1);
      y = std::clamp(y, 0, height - 1);
      return static_cast<float>(rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                      static_cast<std::size_t>(x)) * 4U + static_cast<std::size_t>(channel)]);
    };
    for (std::int32_t y = region.y; y < region.y + region.height; ++y) {
      const std::uint8_t* coverage = nullptr;
      if (clip.clipped) {
        coverage = clip.coverage.pixels.row(y - clip.coverage.bounds.y).data() + (region.x - clip.coverage.bounds.x);
      }
      std::size_t index = static_cast<std::size_t>(y - area_.y) * static_cast<std::size_t>(area_.width) +
                          static_cast<std::size_t>(region.x - area_.x);
      for (std::int32_t x = 0; x < region.width; ++x, ++index) {
        const double px = static_cast<double>(region.x + x) + 0.5 - matrix.e;
        const double py = static_cast<double>(y) + 0.5 - matrix.f;
        const double u = (matrix.d * px - matrix.c * py) / det;
        const double v = (matrix.a * py - matrix.b * px) / det;
        if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
          continue;
        }
        const double source_x = u * width - 0.5;
        const double source_y = (1.0 - v) * height - 0.5;
        const int x0 = static_cast<int>(std::floor(source_x));
        const int y0 = static_cast<int>(std::floor(source_y));
        const float fx = static_cast<float>(source_x - x0);
        const float fy = static_cast<float>(source_y - y0);
        std::array<float, 4> value{};
        for (int channel = 0; channel < 4; ++channel) {
          const float top = sample(x0, y0, channel) * (1.0F - fx) + sample(x0 + 1, y0, channel) * fx;
          const float bottom = sample(x0, y0 + 1, channel) * (1.0F - fx) + sample(x0 + 1, y0 + 1, channel) * fx;
          value[static_cast<std::size_t>(channel)] = top * (1.0F - fy) + bottom * fy;
        }
        float alpha = value[3] / 255.0F * strength;
        if (coverage != nullptr) {
          alpha *= static_cast<float>(coverage[x]) / 255.0F;
        }
        if (alpha <= 0.0F) {
          continue;
        }
        blend(index, (0.30F * value[0] + 0.59F * value[1] + 0.11F * value[2]) / 255.0F, alpha);
      }
    }
  }

  Rect canvas_;
  Rect area_;
  std::vector<std::string>& notices_;
  std::vector<float> luminosity_;
  std::vector<float> alpha_;
  std::vector<double> group_alpha_;
  bool faithful_{true};
};

}  // namespace

std::optional<RenderedSoftMask> render_soft_mask(const File& file, const SoftMask& mask, Rect canvas,
                                                 std::vector<std::string>& notices) {
  if (mask.has_transfer || mask.group.stream() == nullptr || canvas.empty()) {
    return std::nullopt;
  }
  // What the group can touch: its /BBox under the mask's transform, inside the canvas.
  Rect area = canvas;
  if (const auto box = file.numbers(mask.group.get("BBox")); box.size() >= 4) {
    area = intersect(pixel_box({formats::map_point(mask.transform, box[0], box[1]),
                                formats::map_point(mask.transform, box[2], box[1]),
                                formats::map_point(mask.transform, box[2], box[3]),
                                formats::map_point(mask.transform, box[0], box[3])}),
                     canvas);
  }
  RenderedSoftMask rendered;
  // Outside the group nothing is painted: the backdrop's luminosity, or no alpha at all.
  rendered.mask.default_color =
      mask.luminosity ? static_cast<std::uint8_t>(std::lround(std::clamp(mask.backdrop, 0.0, 1.0) * 255.0)) : 0;
  if (area.empty()) {
    rendered.mask.bounds = Rect{canvas.x, canvas.y, 1, 1};
    rendered.mask.pixels = PixelBuffer(1, 1, PixelFormat::gray8());
    rendered.mask.pixels.clear(rendered.mask.default_color);
    return rendered;
  }

  MaskSink sink(canvas, area, notices);
  execute_soft_mask_group(file, mask, sink);
  if (!sink.faithful()) {
    return std::nullopt;
  }

  PixelBuffer pixels(area.width, area.height, PixelFormat::gray8());
  const auto& luminosity = sink.luminosity();
  const auto& alpha = sink.alpha();
  const float backdrop = static_cast<float>(std::clamp(mask.backdrop, 0.0, 1.0));
  // Rows and columns that only repeat the default value are trimmed: the mask says the same
  // without them, and a page-sized gradient group would otherwise store the whole page.
  std::int32_t left = area.width;
  std::int32_t right = -1;
  std::int32_t top = area.height;
  std::int32_t bottom = -1;
  for (std::int32_t y = 0; y < area.height; ++y) {
    auto row = pixels.row(y);
    std::size_t index = static_cast<std::size_t>(y) * static_cast<std::size_t>(area.width);
    for (std::int32_t x = 0; x < area.width; ++x, ++index) {
      const float value = mask.luminosity ? luminosity[index] + backdrop * (1.0F - alpha[index]) : alpha[index];
      const auto byte = static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
      row[static_cast<std::size_t>(x)] = byte;
      if (byte != rendered.mask.default_color) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  if (right < left || bottom < top) {
    rendered.mask.bounds = Rect{area.x, area.y, 1, 1};
    rendered.mask.pixels = PixelBuffer(1, 1, PixelFormat::gray8());
    rendered.mask.pixels.clear(rendered.mask.default_color);
    return rendered;
  }
  const Rect kept{left, top, right - left + 1, bottom - top + 1};
  PixelBuffer trimmed(kept.width, kept.height, PixelFormat::gray8());
  for (std::int32_t y = 0; y < kept.height; ++y) {
    const auto source = pixels.row(kept.y + y);
    auto target = trimmed.row(y);
    std::copy_n(source.begin() + kept.x, kept.width, target.begin());
  }
  rendered.mask.bounds = Rect{area.x + kept.x, area.y + kept.y, kept.width, kept.height};
  rendered.mask.pixels = std::move(trimmed);
  return rendered;
}

}  // namespace patchy::pdf
