#pragma once

// Where a Light layer (Brightness/Contrast's Photoshop 2027 version, core/light_adjustment.hpp)
// or a Clarity layer (core/clarity.hpp) gets its picture while the compositor runs. What is
// named after Light here serves both.
//
// The picture is the composite directly below the layer, over the whole canvas. It is made by
// one function, in strips that depend on the document's size alone, and summed in integers, so
// the whole render, a strip, a patch, a preview and an export of one document state read the
// same picture at any thread count. Pictures are kept by the render revisions of everything
// below the layer: the sliders of the layer itself never ask for a new one.
//
// A document may hold pictures (Document::hold_light_pictures): every render of it then uses
// those. The canvas holds the pictures of the frame on screen while a stroke or a drag runs,
// so a patch always fits the frame around it; reduced previews hold the full-size ones.

#include "core/clarity.hpp"
#include "core/document.hpp"
#include "core/light_adjustment.hpp"
#include "core/pixel_depth.hpp"
#include "core/rect_utils.hpp"
#include "render/grain_render.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace patchy {

// The pictures of a document's Light and Clarity layers, those that need one: nullptr when none does. What
// the document holds, or the kept or newly made ones (then this composites what lies below).
[[nodiscard]] std::shared_ptr<const LightPictureSet> light_pictures(const Document& document);
// Names the state the pictures come from without making any: 0 when no layer needs one, and a
// new value whenever something below such a layer changed.
[[nodiscard]] std::uint64_t light_picture_state(const Document& document);
// Whether this document draws Light at all: 8 and 16-bit RGB only, as in Photoshop. Elsewhere
// such a layer changes nothing and keeps its settings. Clarity works in every document.
[[nodiscard]] bool document_draws_light(const Document& document) noexcept;
// Whether any layer is a Light adjustment, hidden ones included.
[[nodiscard]] bool document_has_light_layer(const Document& document);

namespace render_detail {

// Set while a picture is being made: the compositor stops at `layer` and reads the target.
struct LightCapture {
  LayerId layer{0};
  LightPictureBuilder* picture{nullptr};
  Rect rows;
  // The target holds linear light (a 32-bit document).
  bool linear{false};
  bool done{false};
  // Above 0 inside a pass that is not the picture itself (a styled group's silhouette).
  int paused{0};
};
inline thread_local LightCapture* light_capture = nullptr;
// The layer was reached: nothing above it matters to this render.
[[nodiscard]] inline bool light_capture_done() noexcept { return light_capture != nullptr && light_capture->done; }

class LightCapturePause {
public:
  LightCapturePause() noexcept : capture_(light_capture) {
    if (capture_ != nullptr) ++capture_->paused;
  }
  ~LightCapturePause() {
    if (capture_ != nullptr) --capture_->paused;
  }
  LightCapturePause(const LightCapturePause&) = delete;
  LightCapturePause& operator=(const LightCapturePause&) = delete;
private:
  LightCapture* capture_;
};

// Whether the picture being made on this thread will be read inside `group`, in the pass that
// runs now.
[[nodiscard]] bool light_capture_inside(const Layer& group);

// Names the pictures the Light and Clarity layers inside `group` read, for a cache of its rendered
// children: 0 without any.
[[nodiscard]] std::uint64_t light_pictures_inside(const Layer& group);

// True when `layer` is the one a picture is being made for; the target was read (or the pass is
// paused) and the layer itself must not be drawn.
template <typename Target>
bool capture_light_picture(Target& destination, const Layer& layer, Rect clip) {
  auto* capture = light_capture;
  if (capture == nullptr || capture->layer != layer.id()) {
    return false;
  }
  if (capture->paused > 0 || capture->done) {
    return true;
  }
  capture->done = true;
  const auto& grid = capture->picture->grid();
  const auto area = intersect_rect(clip, capture->rows);
  for (auto y = area.y; y < area.y + area.height; ++y) {
    if (!grid.samples(y)) {
      continue;
    }
    for (auto x = area.x; x < area.x + area.width; ++x) {
      if (!grid.samples(x)) {
        continue;
      }
      const auto sample = destination.sample_color(x, y);
      std::array<float, 3> color{static_cast<float>(sample.color.red) / 255.0F,
                                 static_cast<float>(sample.color.green) / 255.0F,
                                 static_cast<float>(sample.color.blue) / 255.0F};
      if (capture->linear) {
        for (auto& channel : color) {
          channel = static_cast<float>(srgb_encode(channel));
        }
      }
      capture->picture->add(x, y, color, sample.alpha);
    }
  }
  return true;
}

// The picture of one layer, and where the pixels of this thread's render stand on it: pixel
// (x, y) has its center at ((x + 0.5) * scale + offset_x, (y + 0.5) * scale + offset_y).
struct PicturePlace {
  explicit PicturePlace(LayerId layer);
  [[nodiscard]] double x(std::int32_t at) const noexcept { return (static_cast<double>(at) + 0.5) * scale + offset_x; }
  [[nodiscard]] double y(std::int32_t at) const noexcept { return (static_cast<double>(at) + 0.5) * scale + offset_y; }
  std::shared_ptr<const LightPicture> picture;
  double scale{1.0};
  double offset_x{0.0};
  double offset_y{0.0};
};

// One Light layer's work over `rect`, a row at a time.
class LightRows {
public:
  LightRows(const LightAdjustment& settings, LayerId layer, Rect rect);
  // False where Light does not exist (document_draws_light) or has nothing to do.
  [[nodiscard]] bool draws() const noexcept { return transfer_ != nullptr; }
  [[nodiscard]] std::span<const LightMaskAt> row(std::int32_t y);
  [[nodiscard]] const LightTransfer* transfer() const noexcept { return transfer_.get(); }

private:
  Rect rect_;
  std::optional<PicturePlace> place_;
  std::shared_ptr<const LightTransfer> transfer_;
  std::vector<LightMaskAt> values_;
};

// The same for one Clarity layer.
class ClarityRows {
public:
  ClarityRows(const ClarityAdjustment& settings, LayerId layer, Rect rect);
  // False outside the render of a document, where there is no picture to read.
  [[nodiscard]] bool draws() const noexcept { return place_.picture != nullptr; }
  [[nodiscard]] std::span<const LightMaskAt> row(std::int32_t y);
  [[nodiscard]] const ClarityTransfer* transfer() const noexcept { return &transfer_; }

private:
  Rect rect_;
  PicturePlace place_;
  ClarityTransfer transfer_;
  std::vector<LightMaskAt> values_;
};

}  // namespace render_detail
}  // namespace patchy
