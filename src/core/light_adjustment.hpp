#pragma once

// Brightness/Contrast's Light version (Photoshop 2027; docs/adjustment-kinds-photoshop-27-light.md).
// Each pixel goes to linear ProPhoto RGB and to the log of scene exposure, where its largest
// and smallest channel move and the middle one keeps its place between them. The stages run in
// Photoshop's order: Highlights and Shadows, Exposure above 0, Whites, Blacks, Exposure below
// 0, Contrast.
//
// Four of the sliders depend on the picture, so a render needs two things: a LightPicture (a
// coarse copy of what the layer sees: its tones and one edge-keeping luminance mask) and a
// LightTransfer (the settings worked out for that picture). render/light_render.hpp makes the
// picture from the composite under the layer. The binding limits on this design (one mask at
// one scale, one gain per pixel, no tiles of curves, no pyramid, no Auto) are in
// docs/legal-constraints-adjustments.md: read them before changing anything here.

#include "core/adjustment_layer.hpp"
#include "core/blend_math_deep.hpp"
#include "core/layer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace patchy {

// The mask at one pixel, as a straight line in the pixel's own log luminance.
struct LightMaskAt {
  float slope{0.0F};
  float offset{0.0F};
};

// Where the picture is sampled: square cells, at most 256 along its longer side, and in each
// cell every `step`th pixel both ways.
struct LightGrid {
  static constexpr std::int32_t kCells = 256;
  LightGrid(std::int32_t picture_width, std::int32_t picture_height) noexcept;
  [[nodiscard]] bool samples(std::int32_t coordinate) const noexcept { return coordinate % step == step / 2; }
  std::int32_t width;
  std::int32_t height;
  std::int32_t cell;
  std::int32_t step;
  std::int32_t columns;
  std::int32_t rows;
};

class LightPicture;

// Collects the samples. Every sum is an integer, so the picture is the same whatever order,
// strips or threads they came in. Two threads may add at once when their rows belong to
// different rows of cells. `canvas_side` is the longer side of the document when the picture is
// only a part of it (one layer's pixels): Clarity's blur goes by it.
class LightPictureBuilder {
public:
  LightPictureBuilder(std::int32_t width, std::int32_t height, std::int32_t canvas_side = 0);
  [[nodiscard]] const LightGrid& grid() const noexcept { return grid_; }
  // One sample of the picture: display-encoded RGB and alpha, each 0 to 1.
  void add(std::int32_t x, std::int32_t y, const std::array<float, 3>& color, float alpha) noexcept;
  [[nodiscard]] std::shared_ptr<const LightPicture> finish() const;

private:
  friend class LightPicture;
  struct Cell {
    std::int64_t weight{0};
    std::int64_t tone{0};
    std::int64_t luma{0};
    std::int64_t level{0};
    std::int64_t level_squared{0};
    std::int64_t light{0};
  };
  LightGrid grid_;
  std::int32_t canvas_side_;
  std::vector<Cell> cells_;
};

// What the sliders need to know about the picture. None of it depends on the slider values, so
// one picture serves a whole slider drag. A Clarity layer reads the same picture and only its
// surround (core/clarity.hpp).
class LightPicture {
public:
  static constexpr std::size_t kTones = 1024;
  static constexpr std::size_t kLevels = 104;
  struct Statistics {
    std::array<double, kTones> tones{};       // share of the picture at each display gray
    std::array<double, kTones> luma{};        // the same for the luma of the sRGB values
    std::array<double, kLevels> detail{};     // share of its edges at each log exposure
    double mean_tone{0.0};                    // log exposures of three means
    double mean_light{0.0};
    double mean_detail{0.0};
    std::array<double, 5> plain{};            // percentiles 1, 15, 50, 85, 99 of log exposure
    std::array<double, 5> edges{};            // the same, counting edges
    double edge_amount{0.0};
    friend bool operator==(const Statistics&, const Statistics&) = default;
  };
  explicit LightPicture(const LightPictureBuilder& builder);

  [[nodiscard]] const LightGrid& grid() const noexcept { return grid_; }
  [[nodiscard]] const Statistics& statistics() const noexcept { return statistics_; }
  // The mask over one row of `out.size()` pixels: pixel i's center lies at document position
  // (x0 + i * step, y).
  void mask_row(double x0, double step, double y, std::span<LightMaskAt> out) const { read_row(mask_, x0, step, y, out); }
  // Clarity's blurred surround the same way, a line in the pixel's own tone (0 to 1).
  void surround_row(double x0, double step, double y, std::span<LightMaskAt> out) const {
    read_row(surround_, x0, step, y, out);
  }
  // A number no other picture of this run has.
  [[nodiscard]] std::uint64_t serial() const noexcept { return serial_; }
  // Whether both hold the same values.
  friend bool operator==(const LightPicture& left, const LightPicture& right) noexcept;

private:
  void read_row(const std::vector<LightMaskAt>& values, double x0, double step, double y,
                std::span<LightMaskAt> out) const;

  std::uint64_t serial_;
  LightGrid grid_;
  Statistics statistics_{};
  std::vector<LightMaskAt> mask_;
  std::vector<LightMaskAt> surround_;
};

// The pictures of a document's Light and Clarity layers.
struct LightPictureSet {
  std::vector<std::pair<LayerId, std::shared_ptr<const LightPicture>>> pictures;
};

// The settings worked out for one picture; building one costs about a millisecond.
class LightTransfer {
public:
  // Without a picture the sliders that read one do nothing.
  LightTransfer(const LightAdjustment& settings, const LightPicture* picture);
  [[nodiscard]] bool uses_mask() const noexcept { return uses_mask_; }
  [[nodiscard]] RgbColor apply(RgbColor color, LightMaskAt mask) const noexcept;
  // The same unrounded, on the display-encoded 0 to 255 scale of 16-bit documents.
  [[nodiscard]] DeepChannels apply_deep(DeepChannels color, LightMaskAt mask) const noexcept;

private:
  static constexpr std::size_t kStageSize = 2945;
  struct Stage {
    bool gain{false};  // a change chosen by the pixel's luminance, else each channel's new level
    std::array<float, kStageSize> values{};
  };
  void add_curve(const std::vector<double>& levels);
  template <typename Encoded>
  [[nodiscard]] Encoded transform(float red, float green, float blue, LightMaskAt mask, float scale) const noexcept;

  bool uses_mask_{false};
  std::array<float, 210> mask_gain_{};
  std::vector<Stage> stages_;
};

// Whether any slider that is set reads the picture.
[[nodiscard]] bool light_reads_picture(const LightAdjustment& settings) noexcept;

// The whole adjustment on a plain pixel buffer (Image > Adjustments, Smart Filters): the buffer
// itself is the picture, its alpha and any further channels stay as they are. 8-bit and 16-bit
// RGB(A) only; anything else is left alone.
void apply_light_to_pixels(PixelBuffer& pixels, const LightAdjustment& settings);
// Of a buffer at any depth; `canvas_side` as in LightPictureBuilder.
[[nodiscard]] std::shared_ptr<const LightPicture> light_picture_from_pixels(const PixelBuffer& pixels,
                                                                            std::int32_t canvas_side = 0);

}  // namespace patchy
